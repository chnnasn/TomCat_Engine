"""Cook and exercise four Windows samples in a new folder. Run after building Release."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SAMPLES = ROOT / "Samples"
CLI = ROOT / "build/windows/bin/Release/TomCatCLI/TomCatCLI.exe"


def verify(out, template):
    out.mkdir(parents=True, exist_ok=False)
    player = out / "Player"
    shutil.copytree(template, player)
    if (player / "Game.tcpak").exists():
        raise ValueError("Expected an empty Player Template")
    results = {}

    def run(name, cmd, headless=False):
        print(name, flush=True)
        env = os.environ.copy()
        if headless:
            env["TOMCAT_E2E_PLAYER_HEADLESS"] = "1"
        log = out / (name + ".log")
        with log.open("wb") as f:
            proc = subprocess.run(cmd, cwd=player if headless else ROOT, env=env,
                                  stdout=f, stderr=subprocess.STDOUT, timeout=480)
        data = log.read_text(encoding="utf-8", errors="replace")
        if proc.returncode or re.search("script exception|unhandled exception|device lost", data, re.I):
            raise RuntimeError(f"{name} failed. See {log}\n{data[-1000:]}")
        return data

    def cook(sample):
        project = out / sample
        if not project.exists():
            project.mkdir()
            for part in ("Assets", "ProjectSettings"):
                shutil.copytree(SAMPLES / sample / part, project / part)
            shutil.copyfile(SAMPLES / sample / "Project.tcproj", project / "Project.tcproj")
        pack = out / (sample + ".tcpak")
        run(sample + "-cook", [CLI, "cook", "--project", project / "Project.tcproj", "--output", pack])
        shutil.copyfile(pack, player / "Game.tcpak")

    def play(name, *args):
        cmd = [player / "TomCatPlayer.exe", "--headless", "--frames", "3000", "--fixed-delta", "0.016666667"]
        for arg in args:
            cmd.extend(["--test-arg", arg])
        return run(name, cmd, True)

    cook("PathVillage")
    route_log = play("route", "nav-qa")
    if "[Village] crossings=1" not in route_log:
        raise RuntimeError("PathVillage did not cross the authored navigation portal exactly once")
    point = re.search(r"\[Village\] reached (.*)", route_log)
    if not point:
        raise RuntimeError("PathVillage did not reach the waypoint")
    results["villageXZ"] = point[1]
    if "[Village] streamed rooms=True crossings=2" not in play("rooms","room-qa"):
        raise RuntimeError("Streamed rooms failed to open, traverse or unload")
    results["streamedRooms"] = True

    cook("NightStation")
    clips = re.findall(r"\[Station\] selected clip=(\d+)", play("gait", "motion-qa"))
    if clips != [str(820000000000000004 + i) for i in range(3)]:
        raise RuntimeError(f"Unexpected gait selection {clips}")
    results["gaitClips"] = clips

    python = [sys.executable, "-B"]
    run("terrain", python + [SAMPLES / "BeaconValley/Generate.py", out / "BeaconValley",
                             "--single-terrain", "--pcg"])
    cook("BeaconValley")
    signatures = []
    for i in (1, 2):
        data = play(f"tour{i}", "tour", "single-terrain", "pcg")
        match = re.search(r"PCG tiles=49 accepted=(\d+) signature=([0-9A-F]+)", data)
        tiles = set(re.findall(r"\[Beacon\] arrival (-?\d+/-?\d+)", data))
        if not match or len(tiles) != 49:
            raise RuntimeError(f"Missing PCG tiles on tour {i}")
        signatures.append(match.groups())
    if signatures[0] != signatures[1]:
        raise RuntimeError(f"Non-repeatable placements {signatures}")
    results["pcg"] = dict(tiles=49, accepted=int(signatures[0][0]), signature=signatures[0][1])

    project = out / "EmberPass"
    run("ember", python + [SAMPLES / "EmberPass/Build.py", project])
    cook("EmberPass")
    run("story", python + [SAMPLES / "EmberPass/Verify.py", player, out / "QA", "--backend", "none",
                           "--survival", "--actions", "--ai", "--project", project])
    results["ember"] = json.loads((out / "QA/result.json").read_text(encoding="utf-8"))
    (out / "result.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(results))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("template", type=Path)
    args = parser.parse_args()
    verify(args.output.resolve(), args.template.resolve())
