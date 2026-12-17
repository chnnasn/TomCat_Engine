"""Run a detached Player. Only the BeaconValleyReplay test slot is reset."""
import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess


def check_run(log, metrics, expected, restore, graphics, frames, delayed=False, world=False):
    text = log.read_text(encoding="utf-8", errors="replace")
    checkpoints = re.findall(r"\[Beacon\] checkpoint (\d+) ground=([.\d]+) cell=(\d/\d) time=([.\d]+) frame=(\d+)", text)
    if [int(v[0]) for v in checkpoints] != expected:
        raise ValueError(f"{log}: missed or repeated checkpoints: {checkpoints}")
    for step, y, cell, _, frame in checkpoints:
        if not 0 < int(frame) <= frames:
            raise ValueError(f"{log}: invalid checkpoint frame {frame}")
        height = {2: 18.8, 4: 14}.get(int(step), 20)
        if abs(float(y) - height) > .12:
            raise ValueError(f"{log}: unexpected ground in {cell} at checkpoint {step}")
    if re.findall(r"\[Beacon\] restored (\d+)", text) != ([str(restore)] if restore else []):
        raise ValueError(f"{log}: incorrect restore")
    initial = f"gate={restore < 3} battery={restore < 4} lit={restore >= 7}"
    ready = text.find(f"[Beacon] ready cells={9 if world else 4} " + initial)
    if world and graphics and ("Terrain GPU layers ready: 8" not in text or "proxy=0 detail=1" not in text):
        raise ValueError(f"{log}: GPU terrain or near HLOD unavailable")
    if ready < 0 or (delayed and not 0 <= text.find("[Beacon] collision released") < ready):
        raise ValueError(f"{log}: unsafe entry or incorrect quest state")
    if re.search(r"SaveData .*failed|Unhandled exception|\[Beacon\] blocked|script exception", text, re.I):
        raise ValueError(f"{log}: Player diagnostics")
    with metrics.open(encoding="utf-8-sig") as source:
        rows = list(csv.DictReader(source))
    if len(rows) != frames or any(int(row["Frame"]) != i or int(row["Graphics"]) != graphics
                                  or int(row["Failed"]) for i, row in enumerate(rows, 1)):
        raise ValueError(f"{metrics}: bad frame sequence, graphics mode or streaming error")
    if int(rows[-1]["Scenes"]) not in (range(10,18) if world else (5,)) or any(int(rows[-1][key]) for key in ("Pending", "Queued", "Running")):
        raise ValueError(f"{metrics}: incomplete scene activation")
    costs = sorted(float(row["UpdateMs"]) for row in rows)
    if not all(math.isfinite(ms) and ms >= 0 for ms in costs):
        raise ValueError(f"{metrics}: invalid update timings")
    return dict(name=metrics.stem, frames=frames, checkpoints=checkpoints,
                peakPrivateMiB=round(max(int(row["PrivateBytes"]) for row in rows) / 2**20, 2),
                slowFrames=[int(row["Frame"]) for row in rows if float(row["UpdateMs"]) > 50],
                **{f"updateP{q}Ms": costs[math.ceil(frames*q/100)-1] for q in (95, 99, 100)})


def replay(player, output, backend, rounds, world=False):
    player, output = player.resolve(), output.resolve()
    package = player / "Game.tcpak"
    if not package.is_file() or any((player / p).exists() for p in ("Assets", "Library")):
        raise ValueError("Expected a detached Player directory with Game.tcpak")
    output.mkdir(parents=True, exist_ok=False)
    graphics = backend != "none"
    env = os.environ.copy()
    env.pop("TC_PLAYER_FRAME_CSV", None)
    if graphics:
        env.pop("TOMCAT_E2E_PLAYER_HEADLESS", None)
        env["TC_RENDERER"] = backend
    else:
        env["TOMCAT_E2E_PLAYER_HEADLESS"] = "1"

    def run(name, start, end, *options):
        frames = (4200 if graphics else 18000) if world else (3000 if graphics else 6000)
        log, metrics = output / (name + ".log"), output / (name + ".csv")
        env["TC_WORLD_CSV"] = str(metrics)
        cmd = [player / "TomCatPlayer.exe", "--headless", "--frames", str(frames), "--fixed-delta", "0.016666667",
               "--test-arg", "beacon=resume" if start else "beacon=new"]
        if graphics:
            env["TC_PLAYER_FRAME_CSV"] = str(output / (name + "-frames.csv"))
            cmd.extend(["--screenshot", output / (name + ".png")])
        else:
            cmd.extend(["--test-arg", "no-graphics"])
        for opt in options:
            cmd.extend(["--test-arg", opt])
        with log.open("wb") as dest:
            subprocess.run(cmd, cwd=player, env=env, stdout=dest, stderr=subprocess.STDOUT, check=True, timeout=300)
        result = check_run(log, metrics, list(range(start+1, end+1)), start, graphics,
                           frames, "delay-collision" in options, world)
        print(name, result["updateP95Ms"], result["updateP99Ms"], flush=True)
        return result

    partial = run("vault", 0, 4, "pause-in-vault", "delay-collision", "audit")
    resume = run("return", 4, 8)
    complete = run("restored", 8, 8)
    runs = [run(f"route-{i+1}", 0, 8) for i in range(rounds)]
    result = dict(backend=backend, packageSHA256=hashlib.sha256(package.read_bytes()).hexdigest(),
                  scope="Player UpdateMs including startup, streaming and idle frames. Not Present time.",
                  recovery=[partial, resume, complete], runs=runs,
                  median={k: statistics.median(r[k] for r in runs) for k in ("updateP95Ms", "updateP99Ms")})
    (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("player", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--backend", default="none", choices=("none", "opengl", "vulkan"))
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--world", action="store_true")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("At least one round required")
    replay(args.player, args.output, args.backend, args.rounds, args.world)
