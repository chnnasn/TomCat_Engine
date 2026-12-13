"""Cook reproducible 1080p Night Station workloads without modifying the source project."""
import argparse
import csv
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "Samples/NightStation"


def populate(assets, actors, lamps):
    scene = assets / "NightStation.tomcat"
    text = scene.read_text(encoding="utf8")
    if not lamps:
        prefix, lights = text.split("  - Entity: 2000\n", 1)
        switch = "PropertyId: 1700\n            StableName: Enabled\n            Value: "
        if lights.count(switch + "true") != 256:
            raise ValueError("Expected the 256 local lights after entity 2000")
        text = prefix + "  - Entity: 2000\n" + lights.replace(switch + "true", switch + "false")
    if actors:
        model = assets / "Sprinter.gltf"
        rig = json.loads(model.read_bytes())
        # Animated accessory nodes participate in sampling and hierarchy evaluation.
        # They have no additional vertex influences. The base mesh stays identical.
        for i in range(len(rig["nodes"]), 100):
            rig["nodes"].append({"name": f"Accessory{i}"})
            rig["nodes"][2]["children"].append(i)
            for clip in rig["animations"]:
                sampler = next(c["sampler"] for c in clip["channels"]
                               if c["target"]["path"] == "rotation")
                clip["channels"].append({"sampler": sampler, "target": {"node": i, "path": "rotation"}})
        model.write_text(json.dumps(rig), encoding="utf8")
        start = text.index("  - Entity: 904\n")
        end = text.index("  - Entity: 905\n", start)
        actor = text[start:end]
        origin = "[-1, 0.0299999993, -3]"
        if actor.count(origin) != 4 or "AlwaysUpdate: true" not in actor:
            raise ValueError("Unexpected runner transform or update policy")
        text = text.rstrip() + "\n"
        for n in range(31):
            other = actor.replace("Entity: 904\n", f"Entity: {5000+n}\n")
            other = other.replace("Value: 904\n", f"Value: {5000+n}\n")
            other = other.replace("Sprinter", f"Extra {n}")
            text += other.replace(origin, f"[{n%8-3.5}, 0.0299999993, {-4-n//8}]")
    scene.write_text(text, encoding="utf8")


def cook(cli, output, case):
    package = output / (case + ".tcpak")
    with tempfile.TemporaryDirectory(dir=output) as temp:
        project = Path(temp)
        shutil.copyfile(SOURCE / "Project.tcproj", project / "Project.tcproj")
        for name in ("Assets", "ProjectSettings"):
            shutil.copytree(SOURCE / name, project / name)
        settings = project / "ProjectSettings/PlayerSettings.json"
        config = json.loads(settings.read_bytes())
        config["productName"] = "NightStationBenchmark" + case
        config["display"].update(width=1920, height=1080, vSync=False, renderQuality=2)
        settings.write_text(json.dumps(config), encoding="utf8")
        populate(project / "Assets", case != "station", case != "actors")
        subprocess.run([cli, "cook", "--project", project / "Project.tcproj", "--output", package], check=True)
    return package


def summarize(path):
    with path.open(encoding="utf8") as stream:
        rows = list(csv.DictReader(stream))[300:1500]
    if [int(row["Frame"]) for row in rows] != list(range(301, 1501)):
        raise ValueError(f"Incomplete frame sequence in {path}")
    print(path.name, end=" ")
    for key in ("CpuMs", "GpuMs"):
        values = sorted(float(row[key]) for row in rows if float(row[key]) >= 0)
        if values:
            print(f"{key} n={len(values)} median={statistics.median(values):.3f} "
                  f"P95={values[math.ceil(.95 * len(values)) - 1]:.3f}", end=" ")
        else:
            print(key, "unavailable", end=" ")
    print(f"peak tracked MiB={max(int(r['TrackedBytes']) for r in rows)/2**20:.2f}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--player", type=Path, required=True, help="Staged Release Player with its managed runtime")
    parser.add_argument("--output", type=Path, default=ROOT / "build/NightStationMetrics")
    parser.add_argument("--cases", nargs="+", choices=["station", "actors", "combined"],
                        default=["station", "actors", "combined"])
    parser.add_argument("--backends", nargs="+", choices=["opengl", "vulkan"], default=["opengl", "vulkan"])
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--cook-only", action="store_true")
    parser.add_argument("--reuse-packages", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    for case in args.cases:
        package = output / (case + ".tcpak") if args.reuse_packages else cook(args.cli.resolve(), output, case)
        if args.cook_only:
            continue
        for backend in args.backends:
            for i in range(1, args.runs+1):
                result = output / f"{case}-{backend}-{i}.csv"
                env = dict(os.environ, TC_RENDERER=backend, TC_PLAYER_FRAME_CSV=str(result))
                subprocess.run([args.player.resolve(), "--package", package, "--headless",
                                "--fixed-delta", "0.016666667", "--frames", "1504",
                                "--frame-trace", result.with_suffix(".json"),
                                "--screenshot", result.with_suffix(".png")], env=env, check=True)
                summarize(result)


if __name__ == "__main__":
    main()
