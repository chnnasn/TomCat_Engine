"""Read-only field and dependency checks for freshly generated Beacon Valley projects."""
import argparse
from collections import Counter
import json
from pathlib import Path
import yaml

HERE = Path(__file__).resolve().parent
FOCUS = {"TomCat." + n for n in ("Terrain", "TerrainCollider", "DistantProxy", "MeshRenderer",
                                  "SkinnedMesh", "Animator3D", "Environment3D", "Foliage")}
EXPECTED = {"SkinnedMesh.Mesh": "Mesh", "SkinnedMesh.Skeleton": "Skeleton", "DistantProxy.SourceScene": "Scene", "Terrain.LayerColors": "Texture2D",
            "Terrain.LayerNormalsRoughness": "Texture2D", "Terrain.Weights0": "Texture2D", "Terrain.Weights1": "Texture2D",
            "Terrain.Data": "Mesh", "Terrain.Albedo": "Texture2D", "DistantProxy.ProxyMesh": "Mesh",
            "DistantProxy.ProxyMaterial": "Material", "MeshRenderer.Mesh": "Mesh",
            "MeshRenderer.Albedo": "Texture2D", "Environment3D.Panorama": "Texture2D"}


YAML_LOADER = getattr(yaml, "CSafeLoader", yaml.SafeLoader)


def read(path):
    return yaml.load(path.read_text(encoding="utf-8-sig"), Loader=YAML_LOADER)


def audit(project, log):
    issues, fields, types, metadata = [], {}, {}, {}
    counts = Counter()
    assets = project / "Assets"
    manifest = json.loads((HERE.parents[1] / "Managed/TomCat.Managed/ComponentProxies.json").read_text(encoding="utf-8"))
    proxies = {c["stableName"]: c for c in manifest["components"]}
    raw_log = log.read_bytes()
    log_enc = "utf-16" if raw_log.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8"
    for line in raw_log.decode(log_enc, errors="replace").splitlines():
        if "[Schema] " not in line:
            continue
        tid, name, version, visible, pid, key, kind, asset = line.split("[Schema] ", 1)[1].split("|")
        if types.setdefault(tid, name) != name or (name, int(pid)) in fields:
            issues.append(f"Conflicting registry ID {tid}/{pid} for {name}.{key}")
        fields[name, int(pid)] = dict(typeId=tid, component=name, version=int(version), inspectorFlag=visible == "True",
                                      propertyId=int(pid), field=key, kind=kind, asset=asset == "True", occurrences=0)
    if not fields:
        raise ValueError("No runtime registry data. Use the vault.log created by Replay.py.")
    for name in sorted(FOCUS):
        if name not in types.values():
            issues.append(f"Missing registry component {name}")
        proxy = proxies.get(name, {})
        for p in proxy.get("properties", []):
            item = fields.get((name, int(p["propertyId"])))
            if (not item or int(proxy["typeId"], 0) != int(item["typeId"]) or item["field"] != p["name"]
                    or item["kind"] != {"Color": "Vector4"}.get(p["kind"], p["kind"])):
                issues.append(f"C# proxy mismatch {name}.{p['name']}")
            else:
                item["proxy"] = True

    for path in sorted(assets.rglob("*.tcmeta")):
        info = read(path)["Asset"]
        handle = info["Handle"]
        if handle in metadata:
            issues.append(f"Duplicate handle {handle} at {path}")
        metadata[handle] = (path.with_suffix(""), info["Type"])
        for child in info.get("SubAssets", []):
            if child["Handle"] in metadata:
                issues.append(f"Duplicate subasset at {path}")
            metadata[child["Handle"]] = (path.with_suffix(""), child["Type"])

    def dependency(where, handle, expected=None):
        entry = metadata.get(handle)
        if not entry or not entry[0].is_file() or (expected and entry[1] != expected):
            issues.append(f"{where} -> unresolved {expected or 'asset'} {handle}")

    build = read(project / "ProjectSettings/BuildSettings.json")
    enabled = [s["handle"] for s in build["scenes"] if s["enabled"]]
    single = len(enabled) == 1
    expected_handles = [840000000000000001] if single else [840000000000000001, *range(840000000000000100, 840000000000000099 + len(enabled))]
    if len(enabled) not in (1, 5, 50) or enabled != expected_handles or build["entrySceneHandle"] != enabled[0]:
        issues.append("Incorrect entry scene or cell build manifest")
    full = len(enabled) == 50
    eight_layer = full or single
    linked = {}
    meadow_boxes = 0
    for handle in enabled:
        dependency("BuildSettings", handle, "Scene")
        if handle not in metadata or not metadata[handle][0].is_file():
            continue
        path = metadata[handle][0]
        for obj in read(path)["Entities"]:
            if single and obj.get("Tag", {}).get("Tag") == "Meadow":
                scale = obj.get("Transform", {}).get("Scale", [0, 0, 0])
                comp_map = {c["StableName"]: {p["StableName"]: p["Value"] for p in c["Properties"]} if isinstance(c.get("Properties"), list) else {} for c in obj["Components"]}
                if (len(scale) == 3 and abs(scale[0] - 256) < 0.01 and abs(scale[1] - 1) < 0.01 and abs(scale[2] - 256) < 0.01
                        and comp_map.get("TomCat.MeshRenderer", {}).get("Primitive") == 1
                        and comp_map.get("TomCat.BoxCollider3D", {}).get("CollisionLayer") == 1
                        and "TomCat.CSharpScripts" not in comp_map and "TomCat.Rigidbody3D" not in comp_map):
                    meadow_boxes += 1
            for comp in obj["Components"]:
                name = comp["StableName"]
                where = f"{path.name}/{obj['Tag']['Tag']}#{obj['Entity']}/{name}"
                if name == "TomCat.CSharpScripts":
                    for script in comp["Properties"]["Scripts"]:
                        dependency(where + ".ScriptHandle", script["ScriptHandle"], "CSharpScript")
                if name not in FOCUS:
                    continue
                counts[name] += 1
                if types.get(str(comp["TypeId"])) != name:
                    issues.append(f"{where} type ID mismatch")
                values = {p["StableName"]: p["Value"] for p in comp["Properties"]}
                if name == "TomCat.DistantProxy":
                    source = values.get("SourceScene")
                    if not source or source in linked or not values.get("ProxyMesh"):
                        issues.append(f"{where} duplicate or empty HLOD binding")
                    linked[source] = values.get("ProxyMesh")
                if name == "TomCat.Terrain":
                    for channel in ("LayerColors", "LayerNormalsRoughness", "Weights0", "Weights1"):
                        asset = metadata.get(values.get(channel))
                        if not asset:
                            continue
                        options = read(Path(str(asset[0]) + ".tcmeta"))["Asset"]["ImportSettings"]
                        space = "sRGB" if channel == "LayerColors" else "Linear"
                        if options.get("colorSpace") != space or options.get("compression") != "RGBA8":
                            issues.append(f"{where}.{channel} requires {space} RGBA8")
                present = set()
                for prop in comp["Properties"]:
                    key, pid, value = prop["StableName"], prop["PropertyId"], prop["Value"]
                    if pid in present:
                        issues.append(f"{where}.{key} duplicate ID {pid}")
                    present.add(pid)
                    if key == "MaterialSlots":
                        for slot in value:
                            if slot:
                                dependency(where + ".MaterialSlots", slot, "Material")
                        continue
                    item = fields.get((name, pid))
                    if not item or item["field"] != key or item["version"] != comp["SchemaVersion"]:
                        issues.append(f"{where}.{key} registry mismatch")
                        continue
                    item["occurrences"] += 1
                    if item["asset"] and (value or (name == "TomCat.Terrain" and (key != "Weights1" or eight_layer))):
                        dependency(where + "." + key, value, EXPECTED.get(name[7:] + "." + key))
                # This is the current generator's fixture contract. Older scene versions can omit extensions.
                for (owner, pid), item in fields.items():
                    if owner == name and pid not in present:
                        issues.append(f"{where}.{item['field']} missing property {pid}")

    if full:
        cells = read(project / "Pass.tcworld")["cells"]
        coords = [(x,z) for z in range(-3,4) for x in range(-3,4)]
        if len(cells) != 49 or sorted((c["x"],c["z"]) for c in cells) != sorted(coords):
            issues.append("Expected all 49 distinct coordinates")
        if (linked != {c["sceneHandle"]: c["hlodProxy"] for c in cells}
                or set(linked) != set(enabled[1:]) or len(set(linked.values())) != 49):
            issues.append("Runtime HLOD bindings disagree with cell manifest")
        for cell in cells:
            handle = cell["hlodProxy"]
            expected = f"hlod_{cell['x']}_{cell['z']}.obj"
            if handle in metadata and metadata[handle][0].name != expected:
                issues.append(f"Wrong cell mesh for {expected}")
        if counts["TomCat.SkinnedMesh"] != 1 or counts["TomCat.Animator3D"] != 1:
            issues.append("Missing ranger animation components")
    if single:
        if counts["TomCat.DistantProxy"] != 0:
            issues.append(f"Single-terrain project must not contain DistantProxy (found {counts['TomCat.DistantProxy']})")
        if meadow_boxes != 0:
            issues.append(f"Single-terrain project must not contain generated Meadow ground boxes (found {meadow_boxes})")
        if counts["TomCat.SkinnedMesh"] != 1 or counts["TomCat.Animator3D"] != 1:
            issues.append("Missing ranger animation components")

    for name in ("TomCat.Terrain", "TomCat.TerrainCollider", "TomCat.Environment3D"):
        if counts[name] != 1:
            issues.append(f"Expected one {name}, found {counts[name]}")
    terrain = assets / "Terrain/Pass.tcterrain2/manifest.tcs2"
    if not terrain.is_file():
        issues.append("Missing terrain source manifest")
    else:
        surface = read(terrain)
        for i, layer in enumerate(surface["layers"]):
            for channel in ("albedo", "normal", "roughness"):
                if layer[channel]:
                    dependency(f"Pass.layers[{i}].{channel}", layer[channel], "Texture2D")
        for chunk in surface["chunks"]:
            file = terrain.parent / f"v{surface['manifestVersion']}/chunk_{chunk['x']}_{chunk['z']}.tcc2"
            if not file.is_file():
                issues.append(f"Missing terrain source {file.name}")
        if single:
            expected_coords = sorted((x, z) for z in range(-3, 4) for x in range(-3, 4))
            actual_coords = sorted((c["x"], c["z"]) for c in surface["chunks"])
            if actual_coords != expected_coords:
                issues.append(f"Single-terrain expected 49 chunks covering -3..3 x -3..3, found {len(actual_coords)}")
    return dict(blockers=issues, registryFieldCount=len(fields),
                fields=[v for v in fields.values() if v["component"] in FOCUS],
                unverified=["MeshRenderer.MorphWeights", "Shader Graph generated materials",
                            "Prefab overrides", "GPU residency and package contents", "Inspector interactions"])


def write_report(report, folder):
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "component-audit.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    lines = ["# Beacon Valley", "", f"阻断项 {len(report['blockers'])}", ""]
    lines += ["- " + issue for issue in report["blockers"]]
    lines += ["", "## 未验证", ""] + ["- " + issue for issue in report["unverified"]]
    lines += ["", "## 运行时字段与生成场景", "", "次数为场景字段出现次数。代理列仅核对 C# 清单。", "",
              "| 字段 | ID | 类型 | 次数 | 代理 |", "| --- | --- | --- | --- | --- |"]
    for item in report["fields"]:
        proxy = "匹配" if item.get("proxy") else "未覆盖"
        lines.append(f"| {item['component']}.{item['field']} | {item['propertyId']} | {item['kind']} | {item['occurrences']} | {proxy} |")
    (folder / "component-audit.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    report = audit(args.project, args.log)
    write_report(report, args.output)
    print(len(report["fields"]), "fields,", len(report["blockers"]), "blockers")
    raise SystemExit(bool(report["blockers"]))
