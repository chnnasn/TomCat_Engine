"""Scan and migrate a legacy 4-cell or 49-cell Beacon Valley project to single-Terrain 7x7."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
BIN = HERE.parents[1] / "build/windows/bin/Release"
BASE = 840000000000000000

ENTITY_SPLIT_RE = re.compile(r"(?m)^(?=  - Entity: )")
ENTITY_ID_RE = re.compile(r"^  - Entity:\s*(\d+)", re.M)
TAG_RE = re.compile(r"^    Tag:\r?\n      Tag:\s*(.+?)\r?$", re.M)
SCALE_RE = re.compile(r"^    Transform:\r?\n(?:      .*\r?\n)*?      Scale:\s*\[([^\]]+)\]", re.M)
COMP_NAME_RE = re.compile(r"^      - TypeId:.*\r?\n        StableName:\s*(\S+)", re.M)


def split_scene(text):
    """Split a .tomcat scene into (header, [raw_entity_blocks])."""
    parts = ENTITY_SPLIT_RE.split(text)
    header = parts[0]
    if not header.endswith("\n"):
        header += "\n"
    blocks = []
    for block in parts[1:]:
        blocks.append(block if block.endswith("\n") else block + "\n")
    return header, blocks


def parse_vec3(raw):
    try:
        vals = [float(x.strip()) for x in raw.split(",")]
        return vals if len(vals) == 3 else None
    except ValueError:
        return None


def extract_component_block(entity_text, stable_name):
    marker = f"StableName: {stable_name}"
    idx = entity_text.find(marker)
    if idx < 0:
        return ""
    nxt = entity_text.find("\n      - TypeId:", idx)
    end = nxt if nxt >= 0 else len(entity_text)
    return entity_text[idx:end]


def prop_int(comp_text, stable_name):
    m = re.search(rf"StableName:\s*{re.escape(stable_name)}\r?\n\s*Value:\s*(-?\d+)", comp_text)
    return int(m.group(1)) if m else None


def classify_entity(entity_text):
    """Return ('meadow' | 'proxy' | 'keep', entity_id, tag)."""
    id_m = ENTITY_ID_RE.search(entity_text)
    eid = int(id_m.group(1)) if id_m else 0
    tag_m = TAG_RE.search(entity_text)
    tag = tag_m.group(1).strip().strip('"').strip("'") if tag_m else ""
    comps = set(COMP_NAME_RE.findall(entity_text))

    if "TomCat.DistantProxy" in comps:
        return "proxy", eid, tag

    if (
        tag == "Meadow"
        and "TomCat.MeshRenderer" in comps
        and "TomCat.BoxCollider3D" in comps
        and "TomCat.CSharpScripts" not in comps
        and "TomCat.Rigidbody3D" not in comps
    ):
        scale_m = SCALE_RE.search(entity_text)
        scale = parse_vec3(scale_m.group(1)) if scale_m else None
        if scale and abs(scale[0] - 256.0) < 0.01 and abs(scale[1] - 1.0) < 0.01 and abs(scale[2] - 256.0) < 0.01:
            mr = extract_component_block(entity_text, "TomCat.MeshRenderer")
            bc = extract_component_block(entity_text, "TomCat.BoxCollider3D")
            if prop_int(mr, "Primitive") == 1 and prop_int(bc, "CollisionLayer") == 1:
                return "meadow", eid, tag

    return "keep", eid, tag


def upgrade_terrain_entity(entity_text):
    """Ensure TomCat.Terrain includes Weights1 (8-layer) and PixelError (property 5114)."""
    if "StableName: TomCat.Terrain\n" not in entity_text and "StableName: TomCat.Terrain\r\n" not in entity_text:
        return entity_text
    # Ensure Weights1 points to BASE + 15.
    entity_text = re.sub(
        r"(StableName:\s*Weights1\r?\n\s*Value:\s*)\d+",
        rf"\g<1>{BASE + 15}",
        entity_text,
        count=1,
    )
    if "PropertyId: 5114" not in entity_text:
        anchor = "StableName: DynamicLOD\n            Value: true"
        replacement = (
            "StableName: DynamicLOD\n            Value: true\n"
            "          - PropertyId: 5114\n            StableName: PixelError\n            Value: 2"
        )
        if anchor in entity_text:
            entity_text = entity_text.replace(anchor, replacement, 1)
        else:
            anchor_crlf = anchor.replace("\n", "\r\n")
            if anchor_crlf in entity_text:
                entity_text = entity_text.replace(anchor_crlf, replacement.replace("\n", "\r\n"), 1)
    return entity_text


def discover_cell_scenes(project):
    assets = project / "Assets"
    world_file = project / "Pass.tcworld"
    paths = []
    if world_file.is_file():
        data = json.loads(world_file.read_text(encoding="utf-8-sig"))
        for cell in data.get("cells", []):
            p = assets / cell["scenePath"]
            if p.is_file() and p not in paths:
                paths.append(p)
    for p in sorted(assets.glob("Cell*.tomcat")):
        if p not in paths:
            paths.append(p)
    return paths


def scan_project(project):
    assets = project / "Assets"
    root = assets / "Root.tomcat"
    if not root.is_file():
        raise FileNotFoundError(f"Missing {root}")
    scenes = [root] + discover_cell_scenes(project)
    meadows, proxies, kept = [], [], 0
    per_scene = {}
    for path in scenes:
        _, blocks = split_scene(path.read_text(encoding="utf-8-sig"))
        s_m = s_p = s_k = 0
        for b in blocks:
            kind, eid, tag = classify_entity(b)
            if kind == "meadow":
                s_m += 1
                meadows.append(dict(scene=path.name, entity=eid, tag=tag))
            elif kind == "proxy":
                s_p += 1
                proxies.append(dict(scene=path.name, entity=eid, tag=tag))
            else:
                s_k += 1
                kept += 1
        per_scene[path.name] = dict(total=len(blocks), kept=s_k, meadow=s_m, proxy=s_p)

    manifest = assets / "Terrain/Pass.tcterrain2/manifest.tcs2"
    return dict(
        project=str(project.resolve()),
        sceneCount=len(scenes),
        cellSceneCount=len(scenes) - 1,
        hasTerrainManifest=manifest.is_file(),
        hasRanger=(assets / "Ranger.gltf").is_file(),
        hasWorldFile=(project / "Pass.tcworld").is_file(),
        totals=dict(kept=kept, strippedMeadow=len(meadows), strippedProxy=len(proxies)),
        meadows=meadows,
        proxies=proxies,
        perScene=per_scene,
    )


def sha256_file(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def write_meta(assets, rel_path, handle, kind, options=None):
    (assets / (rel_path + ".tcmeta")).write_text(
        f"SchemaVersion: 2\nAsset:\n  Handle: {handle}\n  Type: {kind}\n  ImportSettings: {json.dumps(options or {})}\n  SubAssets: []\n",
        encoding="utf-8",
    )


def migrate_project(legacy, output, tool, keep_script=False):
    if output.exists():
        raise FileExistsError(f"Output directory already exists (refusing overwrite): {output}")
    legacy_assets = legacy / "Assets"
    if not (legacy_assets / "Root.tomcat").is_file():
        raise FileNotFoundError(f"Missing {legacy_assets / 'Root.tomcat'}")

    out_assets = output / "Assets"
    out_settings = output / "ProjectSettings"
    out_assets.mkdir(parents=True, exist_ok=False)
    out_settings.mkdir()

    # Copy project descriptors & settings.
    for filename in ("Project.tcproj",):
        src = legacy / filename
        if src.is_file():
            shutil.copyfile(src, output / filename)
    for src in sorted((legacy / "ProjectSettings").glob("*")):
        if src.is_file() and src.name != "BuildSettings.json":
            shutil.copyfile(src, out_settings / src.name)

    # Copy Ranger rig & metadata if present.
    for src in sorted(legacy_assets.glob("Ranger*")):
        if src.is_file():
            shutil.copyfile(src, out_assets / src.name)

    # Copy or update BeaconValley.cs.
    legacy_script = legacy_assets / "BeaconValley.cs"
    script_old_hash = sha256_file(legacy_script) if legacy_script.is_file() else None
    if keep_script and legacy_script.is_file():
        shutil.copyfile(legacy_script, out_assets / "BeaconValley.cs")
        script_updated = False
    else:
        shutil.copyfile(HERE / "BeaconValley.cs", out_assets / "BeaconValley.cs")
        script_updated = True
    write_meta(out_assets, "BeaconValley.cs", BASE + 2, "CSharpScript")

    # Expand terrain natively from legacy Pass.tcterrain2 -> 49-tile single-Terrain 7x7.
    subprocess.run(
        [str(tool.resolve()), "--migrate-beacon", str(legacy_assets.resolve()), str(out_assets.resolve())],
        check=True,
    )

    # Write terrain texture/mesh metadata (8-layer PBR).
    write_meta(out_assets, "Terrain/Pass.obj", BASE + 10, "Mesh")
    write_meta(out_assets, "Terrain/Pass.png", BASE + 11, "Texture2D")
    for i, name in enumerate(("Colors", "Detail", "Weights0", "Weights1")):
        write_meta(
            out_assets,
            "Terrain/" + name + ".png",
            BASE + 12 + i,
            "Texture2D",
            dict(
                colorSpace="sRGB" if i == 0 else "Linear",
                compression="RGBA8",
                wrapU="Clamp",
                wrapV="Clamp",
                generateMipmaps="true" if i < 2 else "false",
            ),
        )

    # Merge Root.tomcat + Cell*.tomcat, stripping only matched generated Meadow boxes & DistantProxy stubs.
    root_header, root_blocks = split_scene((legacy_assets / "Root.tomcat").read_text(encoding="utf-8-sig"))
    cell_paths = discover_cell_scenes(legacy)
    merged_blocks = []
    seen_ids = set()
    stripped_meadow = []
    stripped_proxy = []
    kept_from_root = 0
    kept_from_cells = 0

    for block in root_blocks:
        kind, eid, tag = classify_entity(block)
        if kind == "proxy":
            stripped_proxy.append(dict(scene="Root.tomcat", entity=eid, tag=tag))
            continue
        if kind == "meadow":
            stripped_meadow.append(dict(scene="Root.tomcat", entity=eid, tag=tag))
            continue
        block = upgrade_terrain_entity(block)
        seen_ids.add(eid)
        merged_blocks.append(block)
        kept_from_root += 1

    for path in cell_paths:
        _, blocks = split_scene(path.read_text(encoding="utf-8-sig"))
        for block in blocks:
            kind, eid, tag = classify_entity(block)
            if kind == "meadow":
                stripped_meadow.append(dict(scene=path.name, entity=eid, tag=tag))
                continue
            if kind == "proxy":
                stripped_proxy.append(dict(scene=path.name, entity=eid, tag=tag))
                continue
            if eid in seen_ids:
                raise RuntimeError(f"Duplicate entity ID {eid} ({tag}) while merging {path.name}")
            seen_ids.add(eid)
            merged_blocks.append(block)
            kept_from_cells += 1

    (out_assets / "Root.tomcat").write_text(root_header + "".join(merged_blocks), encoding="utf-8")
    write_meta(out_assets, "Root.tomcat", BASE + 1, "Scene")

    # Single-scene BuildSettings.json.
    build_settings = dict(
        schemaVersion=1,
        entrySceneHandle=BASE + 1,
        scenes=[dict(handle=BASE + 1, enabled=True, pathHint="Root.tomcat")],
    )
    (out_settings / "BuildSettings.json").write_text(json.dumps(build_settings, indent=2), encoding="utf-8")

    report = dict(
        legacyProject=str(legacy.resolve()),
        outputProject=str(output.resolve()),
        mergedCellScenes=len(cell_paths),
        keptFromRoot=kept_from_root,
        keptFromCells=kept_from_cells,
        totalEntities=len(merged_blocks),
        strippedMeadowCount=len(stripped_meadow),
        strippedProxyCount=len(stripped_proxy),
        scriptUpdated=script_updated,
        scriptSha256Before=script_old_hash,
        scriptSha256After=sha256_file(out_assets / "BeaconValley.cs"),
        rootSceneSha256=sha256_file(out_assets / "Root.tomcat"),
        terrainManifestSha256=sha256_file(out_assets / "Terrain/Pass.tcterrain2/manifest.tcs2"),
        strippedMeadows=stripped_meadow,
        strippedProxies=stripped_proxy,
    )
    (output / "migration-report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scan", type=Path, help="Read-only scan of a legacy project")
    parser.add_argument("--report", type=Path, help="Optional output path for scan JSON report")
    parser.add_argument("--tool", type=Path, default=BIN / "Physics3DRegression/Physics3DRegression.exe")
    parser.add_argument("--keep-script", action="store_true", help="Keep legacy BeaconValley.cs verbatim")
    parser.add_argument("legacy", nargs="?", type=Path, help="Legacy project directory")
    parser.add_argument("output", nargs="?", type=Path, help="New output project directory (must not exist)")
    args = parser.parse_args()

    if args.scan:
        result = scan_project(args.scan)
        text = json.dumps(result, indent=2)
        if args.report:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(text, encoding="utf-8")
        print(
            f"SCAN {args.scan}: scenes={result['sceneCount']}, kept={result['totals']['kept']}, "
            f"meadow={result['totals']['strippedMeadow']}, proxy={result['totals']['strippedProxy']}"
        )
        return

    if not args.legacy or not args.output:
        parser.error("Provide --scan <legacy> or <legacy> <output>")

    report = migrate_project(args.legacy, args.output, args.tool, keep_script=args.keep_script)
    print(
        f"MIGRATED {args.legacy} -> {args.output}: entities={report['totalEntities']} "
        f"(root={report['keptFromRoot']}, cells={report['keptFromCells']}), "
        f"stripped meadow={report['strippedMeadowCount']}, proxy={report['strippedProxyCount']}"
    )


if __name__ == "__main__":
    main()
