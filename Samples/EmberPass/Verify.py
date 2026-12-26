"""Exercise the cooked story and independent QA checkpoint through a new process."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("player", type=Path)
parser.add_argument("out", type=Path)
parser.add_argument("--backend", default="none", choices=["none","opengl","vulkan"])
parser.add_argument("--attack-key",default="J",choices=["J","K"])
parser.add_argument("--ai", action="store_true", help="Run the data-driven guard tree replay")
parser.add_argument("--actions", action="store_true", help="Check synthetic attack and rebind across two independent players")
parser.add_argument("--validate", action="store_true")
parser.add_argument("--project", type=Path, help="Check source assets against the registry of this Player")
parser.add_argument("--survival", action="store_true", help="Also stand still after aggro and test death / revive")
args = parser.parse_args()
out, player = args.out.resolve(), args.player.resolve()
out.mkdir(parents=True, exist_ok=False)
env = os.environ.copy()
if args.backend == "none":
    env["TOMCAT_E2E_PLAYER_HEADLESS"] = "1"
else:
    env.pop("TOMCAT_E2E_PLAYER_HEADLESS", None)
    env["TC_RENDERER"] = args.backend
if args.validate:
    if args.backend != "vulkan":
        parser.error("validation requires Vulkan")
    # Omit implicitly installed third-party overlays only in this test process.
    (out/"no-overlays").mkdir()
    env.update(TC_VULKAN_VALIDATION="1", VK_IMPLICIT_LAYER_PATH=str(out/"no-overlays"))


def run(name, mode, frames, screenshot=False):
    cmd = [player/"TomCatPlayer.exe","--headless","--frames",str(frames),"--fixed-delta","0.016666667",
           "--test-arg","ember="+mode]
    if mode in ("bind", "rebind"):
        cmd.extend(["--test-arg", "input-qa","--test-arg","attack-key="+args.attack_key])
    if name == "story":
        cmd.extend(["--test-arg","audit"])
    if screenshot:
        cmd.extend(["--screenshot",out/(name+".png")])
    path = out/(name+".log")
    with path.open("wb") as log:
        subprocess.run(cmd, cwd=player, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=360, check=True)
    data = path.read_text(encoding="utf-8",errors="replace")
    if re.search(r"script exception|Unhandled exception|device lost|Vulkan validation ERROR|SYNC-HAZARD",data,re.I):
        raise RuntimeError(f"runtime error in {path}")
    if args.backend!="none" and "renderer: "+args.backend not in data.lower():
        raise RuntimeError("Unexpected backend")
    if screenshot and not (out/(name+".png")).is_file():
        raise RuntimeError("No screenshot")
    return data


def check_single_terrain(project):
    import yaml
    assets = project/"Assets"
    root = assets/"Root.tomcat"
    settings = json.loads((project/"ProjectSettings/BuildSettings.json").read_text(encoding="utf-8-sig"))
    if (list(assets.rglob("*.tomcat")) != [root] or len(settings["scenes"]) != 1
            or settings["scenes"][0].get("pathHint") != root.name
            or not settings["scenes"][0]["enabled"]
            or settings["scenes"][0]["handle"] != settings["entrySceneHandle"]
            or (assets/"HLOD").exists() or (project/"Pass.tcworld").exists()):
        raise RuntimeError("expected Root.tomcat only, without streamed scenes or proxy assets")
    loader = getattr(yaml, "CSafeLoader", yaml.SafeLoader)
    entities = yaml.load(root.read_text(encoding="utf-8-sig"), Loader=loader)["Entities"]
    def owners(name):
        return [e["Entity"] for e in entities for c in e["Components"] if c["StableName"] == "TomCat."+name]
    terrain = owners("Terrain")
    if (len(terrain) != 1 or terrain != owners("TerrainCollider") or owners("DistantProxy")
            or any(e["Tag"]["Tag"] == "Meadow" for e in entities)):
        raise RuntimeError("expected one Terrain with its collider and no proxy or Meadow geometry")
    source = assets/"Terrain/Pass.tcterrain2"
    manifest = yaml.load((source/"manifest.tcs2").read_text(encoding="utf-8-sig"), Loader=loader)
    coords = {(c["x"],c["z"]) for c in manifest["chunks"]}
    if len(manifest["chunks"]) != 49 or coords != {(x,z) for x in range(-3,4) for z in range(-3,4)}:
        raise RuntimeError("incomplete 7x7 terrain")
    for x,z in coords:
        if not (source/f"v{manifest['manifestVersion']}"/f"chunk_{x}_{z}.tcc2").is_file():
            raise RuntimeError(f"missing terrain tile {x}/{z}")


if args.actions:
    for mode in ("bind", "rebind"):
        if "[Ember] actions verified "+mode not in run(mode,mode,240):
            raise RuntimeError("input verification failed: "+mode)
if args.project:
    check_single_terrain(args.project)
if args.backend!="none":
    if "[Ember] checkpoint 1 " not in run("encounter","encounter",900,True):
        raise RuntimeError("scene did not become ready before capture")
if args.survival and "[Ember] revived hp=130 step=1" not in run("survival","survival",3600):
    raise RuntimeError("death and checkpoint revive failed")
if "[Ember] lock switch release OK" not in run("lock","lock",2400):
    raise RuntimeError("target acquisition, cycling or release failed")
story = run("story","test",6000)
voice = re.search(r"\[Ember\] audio bank=True voice=([1-9]\d*)",story)
if not voice:
    raise RuntimeError("Hit did not start a Sound Bank voice. See story.log")
decisions = []
if args.ai:
    ai = run("ai","ai",6000)
    decisions = sorted(set(re.findall(r"\[Ember\] guard=0 task=(\w+)",ai)))
    if "Chase" not in decisions or "[Ember] checkpoint 8 kills=8" not in ai:
        raise RuntimeError(f"Guard tree replay failed. Tasks observed: {decisions}")
points = [tuple(map(int,p)) for p in re.findall(r"\[Ember\] checkpoint (\d+) kills=(\d+) hits=(\d+) hp=(\d+)",story)]
if [p[0] for p in points]!=list(range(1,9)) or [p[1] for p in points]!=[0,1,3,4,4,7,8,8]:
    raise RuntimeError(f"unexpected checkpoints: {points}")
if points[-1][2]<=8 or min(p[3] for p in points)<=0:
    raise RuntimeError("invalid combat trace")
restore = run("restore","restore",1800)
if "[Ember] terrain tiles=49 collider=" not in restore:
    raise RuntimeError("expected a single terrain collider across all 49 tiles")
if "[Ember] restore check 8 / 8" not in restore:
    raise RuntimeError("save was not recovered")
if args.project:
    subprocess.run([sys.executable,"-B",Path(__file__).resolve().parents[2]/"Scripts/Audit-Projects.py",
                    out/"story.log",out/"audit.json",args.project],check=True)
result = dict(guardTasks=decisions, firstHitVoice=int(voice[1]), actions=args.actions, attackKey=args.attack_key if args.actions else None, ai=args.ai, backend=args.backend, validation=args.validate, checkpoints=points, restored=True, targetLock=True, terrainTiles=49)
(out/"result.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
print(result)
