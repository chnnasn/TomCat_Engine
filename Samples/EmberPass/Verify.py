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


if args.backend!="none":
    if "[Ember] checkpoint 1 " not in run("encounter","encounter",900,True):
        raise RuntimeError("scene did not become ready before capture")
if args.survival and "[Ember] revived hp=130 step=1" not in run("survival","survival",3600):
    raise RuntimeError("death and checkpoint revive failed")
story = run("story","test",6000)
points = [tuple(map(int,p)) for p in re.findall(r"\[Ember\] checkpoint (\d+) kills=(\d+) hits=(\d+) hp=(\d+)",story)]
if [p[0] for p in points]!=list(range(1,9)) or [p[1] for p in points]!=[0,1,3,4,4,7,8,8]:
    raise RuntimeError(f"unexpected checkpoints: {points}")
if points[-1][2]<=8 or min(p[3] for p in points)<=0:
    raise RuntimeError("invalid combat trace")
if "[Ember] restore check 8 / 8" not in run("restore","restore",1800):
    raise RuntimeError("save was not recovered")
if args.project:
    subprocess.run([sys.executable,"-B",Path(__file__).resolve().parents[2]/"Scripts/Audit-Projects.py",
                    out/"story.log",out/"audit.json",args.project],check=True)
result = dict(backend=args.backend, validation=args.validate, checkpoints=points, restored=True)
(out/"result.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
print(result)
