"""Create a new editable project. The native fixture writer owns terrain and scene serialization."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
BIN = HERE.parents[1] / "build/windows/bin/Release"
BASE = 840000000000000000


def generate(folder, tool, world=False, single_terrain=False, full_hd=False, pcg=False):
    if world and single_terrain:
        raise ValueError("Choose either --world or --single-terrain, not both")
    if pcg and not (world or single_terrain):
        raise ValueError("--pcg needs --single-terrain or --world")
    folder.mkdir(parents=True, exist_ok=False)
    assets = folder / "Assets"
    settings = folder / "ProjectSettings"
    settings.mkdir()
    demo = HERE.parent / "Cinematics"
    for filename in ("Project.tcproj", "ProjectSettings/ProjectSettings.json", "ProjectSettings/PlayerSettings.json"):
        text = (demo / filename).read_text(encoding="utf-8")
        (folder / filename).write_text(text.replace("Cinematics", "BeaconValley").replace(
            "Six Second Sprint", "Beacon Valley"), encoding="utf-8")
    if full_hd:
        player = settings / "PlayerSettings.json"
        config = json.loads(player.read_text(encoding="utf-8"))
        config["display"].update(width=1920, height=1080, defaultIsNativeResolution=False)
        player.write_text(json.dumps(config, indent=2), encoding="utf-8")
    flag = "--write-beacon-single" if single_terrain else ("--write-beacon-world" if world else "--write-beacon")
    subprocess.run([tool.resolve(), flag, assets.resolve()], check=True)
    if full_hd:
        # Preserve the 720p preset's angular error at 1.5x the vertical resolution.
        root = assets / "Root.tomcat"
        scene = root.read_text(encoding="utf-8")
        old = "StableName: PixelError\n            Value: 2\n"
        if scene.count(old) != 1:
            raise ValueError("Missing or ambiguous default terrain pixel error")
        root.write_text(scene.replace(old, old.replace("Value: 2", "Value: 3")), encoding="utf-8")
    shutil.copyfile(HERE / "BeaconValley.cs", assets / "BeaconValley.cs")

    def meta(path, handle, kind, options=None):
        (assets / (path + ".tcmeta")).write_text(
            f"SchemaVersion: 2\nAsset:\n  Handle: {handle}\n  Type: {kind}\n  ImportSettings: {json.dumps(options or {})}\n  SubAssets: []\n",
            encoding="utf-8")

    eight_layer = world or single_terrain
    meta("BeaconValley.cs", BASE + 2, "CSharpScript")
    if pcg:
        rule = dict(Version=1, Seed=98761, Side=8, CellSize=32, Prototypes=3)
        (assets/"Meadow.tcpcg").write_text(json.dumps(rule, indent=2), encoding="utf-8")
        meta("Meadow.tcpcg", BASE + 71, "ProceduralGraph", dict(AlwaysPackage="true"))
    meta("Terrain/Pass.obj", BASE + 10, "Mesh")
    meta("Terrain/Pass.png", BASE + 11, "Texture2D")
    for i, name in enumerate(["Colors", "Detail", "Weights0"] + (["Weights1"] if eight_layer else [])):
        meta("Terrain/" + name + ".png", BASE + 12 + i, "Texture2D",
             dict(colorSpace="sRGB" if i==0 else "Linear", compression="RGBA8",
                  wrapU="Clamp", wrapV="Clamp", generateMipmaps="true" if i<2 else "false"))
    if single_terrain:
        from Ranger import write_ranger
        write_ranger(assets, BASE)
        meta("Root.tomcat", BASE + 1, "Scene")
        scenes = [dict(handle=BASE + 1, enabled=True, pathHint="Root.tomcat")]
        (settings / "BuildSettings.json").write_text(json.dumps(
            dict(schemaVersion=1, entrySceneHandle=BASE + 1, scenes=scenes), indent=2), encoding="utf-8")
    else:
        coords = [(0,0),(1,0),(0,1),(1,1)]
        if world:
            from Ranger import write_ranger
            write_ranger(assets, BASE)
            coords += [(x,z) for z in range(-3,4) for x in range(-3,4) if (x,z) not in coords]
        scenes = []
        for i, name in enumerate(["Root"] + [f"Cell{i}" for i in range(len(coords))]):
            handle = BASE + (1 if i == 0 else 99 + i)
            meta(name + ".tomcat", handle, "Scene")
            scenes.append(dict(handle=handle, enabled=True, pathHint=name + ".tomcat"))
        (settings / "BuildSettings.json").write_text(json.dumps(
            dict(schemaVersion=1, entrySceneHandle=BASE + 1, scenes=scenes), indent=2), encoding="utf-8")
        cells = []
        for i, (x,z) in enumerate(coords):
            s = scenes[i+1]
            proxy = BASE + 300 + i if world else 0
            if world:
                meta(f"HLOD/hlod_{x}_{z}.obj", proxy, "Mesh")
            cells.append(dict(x=x, z=z, sceneHandle=s["handle"], scenePath=s["pathHint"], hlodProxy=proxy))
        (folder / "Pass.tcworld").write_text(json.dumps(dict(schema=1, worldName="Pass", cellSize=256,
            activeRadius=1, retainRadius=2, cells=cells), indent=2), encoding="utf-8")
    hashes = {p.relative_to(folder).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
              for p in sorted(assets.rglob("*")) if p.is_file()}
    (folder / "baseline.json").write_text(json.dumps(hashes, indent=2), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--tool", type=Path, default=BIN / "Physics3DRegression/Physics3DRegression.exe")
    parser.add_argument("--world", action="store_true", help="Generate all 49 cells and their HLOD proxies")
    parser.add_argument("--single-terrain", action="store_true", help="Generate a single 49-tile Terrain in Root.tomcat")
    parser.add_argument("--pcg", action="store_true", help="Include the deterministic tour placement rule")
    parser.add_argument("--1080p", dest="full_hd", action="store_true")
    args = parser.parse_args()
    generate(args.output, args.tool, args.world, args.single_terrain, args.full_hd, args.pcg)
