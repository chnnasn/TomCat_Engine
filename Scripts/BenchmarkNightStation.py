"""Cook reproducible 1080p Night Station workloads without modifying the source project."""
import argparse
import contextlib
import csv
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "Samples/NightStation"


def guarded_run(command, *, timeout, env=None, metrics=None, log=None):
    """Stop this invocation on failure. Never retry the next case automatically."""
    start = progress = time.monotonic()
    previous = None
    output = log.open("xb") if log else contextlib.nullcontext()
    with output as stream, subprocess.Popen(command, env=env, stdout=stream,
                                            stderr=subprocess.STDOUT if stream else None) as child:
        try:
            while child.poll() is None:
                now = time.monotonic()
                if metrics and metrics.is_file():
                    size = metrics.stat().st_size
                    if size and size != previous:
                        previous = size
                        progress = now
                if now-start > timeout or (metrics and now-progress > 60):
                    raise TimeoutError(f"No timely completion or metrics from {command[0]}")
                time.sleep(.5)
            if child.returncode:
                raise subprocess.CalledProcessError(child.returncode, command)
        finally:
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()


def guarded_session(action, marker):
    marker.parent.mkdir(parents=True, exist_ok=True)
    try:
        handle = marker.open("x", encoding="utf8")
    except FileExistsError:
        raise SystemExit(f"Active or interrupted benchmark. Inspect {marker} before manually clearing it.")
    with handle:
        handle.write(f"pid={os.getpid()} started={time.time()}\n")
        handle.flush()
        os.fsync(handle.fileno())
    # Keep the marker after a nonzero exit, timeout, malformed result or reboot.
    action()
    marker.unlink()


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
        guarded_run([cli, "cook", "--project", project / "Project.tcproj", "--output", package], timeout=180)
    return package


def verify_device(log, backend, expected):
    text = log.read_text(encoding="utf8", errors="replace")
    if "Vulkan validation ERROR" in text or "VK_ERROR_DEVICE_LOST" in text:
        raise RuntimeError(f"GPU error in {log}")
    prefix = "Vulkan device: " if backend == "vulkan" else "Renderer: "
    adapters = [line.split(prefix, 1)[1] for line in text.splitlines() if prefix in line
                and "(TC_RENDERER=" not in line]
    if expected and not any(expected.casefold() in name.casefold() for name in adapters):
        raise RuntimeError(f"Expected {expected} on {backend}, got {adapters}. Inspect {log}")
    print(f"{backend} device: {adapters[-1] if adapters else 'unreported'}")


def pose_samples(trace, frames, warmup):
    """FrameProfiler writes each frame's CPU scopes before its Frame record."""
    names = ("Prepare root motion", "Advance skeletal poses")
    times = {}
    samples = []
    for event in json.loads(trace.read_bytes())["traceEvents"]:
        name = event["name"]
        if name in names:
            duration = float(event["dur"]) / 1000
            if not math.isfinite(duration) or duration < 0:
                raise ValueError(f"Invalid {name} duration in {trace}")
            times[name] = times.get(name, 0) + duration
        elif name == "Frame" and "args" in event:
            args = event["args"]
            if (warmup < args["frame"] <= frames - 4 and not args["droppedScopes"]
                    and len(times) == len(names)):
                samples.append(sum(times.values()))
            times.clear()
    return samples


def print_times(key, samples):
    values = sorted(samples)
    if values:
        print(f"{key} n={len(values)} median={statistics.median(values):.3f} "
              f"P95={values[math.ceil(.95 * len(values)) - 1]:.3f}", end=" ")
    else:
        print(key, "unavailable", end=" ")


def trace_gpu_and_grid_stats(trace, frames, warmup):
    passes = {}
    grid = None
    frame_passes = {}
    for event in json.loads(trace.read_bytes())["traceEvents"]:
        if event.get("cat") == "GPU":
            duration = float(event["dur"]) / 1000
            if math.isfinite(duration) and duration >= 0:
                name = event["name"]
                frame_passes[name] = frame_passes.get(name, 0.0) + duration
        elif event.get("name") == "Frame" and "args" in event:
            args = event["args"]
            if warmup < args["frame"] <= frames - 4:
                for name, dur in frame_passes.items():
                    passes.setdefault(name, []).append(dur)
                if "lightGrid" in args:
                    lg = args["lightGrid"]
                    if grid is None:
                        grid = {"frames": 0, "overflowFrames": 0, "maxOverflowTiles": 0,
                                "maxDenseTiles": 0, "maxLightsPerCluster": 0,
                                "maxPoolUsed": 0, "poolCapacity": 0, "tiles": 0, "clusters": 0}
                    grid["frames"] += 1
                    if lg.get("overflowTiles", 0) > 0:
                        grid["overflowFrames"] += 1
                    grid["maxOverflowTiles"] = max(grid["maxOverflowTiles"], lg.get("overflowTiles", 0))
                    grid["maxDenseTiles"] = max(grid["maxDenseTiles"], lg.get("denseTiles", 0))
                    grid["maxLightsPerCluster"] = max(grid["maxLightsPerCluster"], lg.get("maxLightsPerCluster", 0))
                    grid["maxPoolUsed"] = max(grid["maxPoolUsed"], lg.get("poolUsed", 0))
                    grid["poolCapacity"] = max(grid["poolCapacity"], lg.get("poolCapacity", 0))
                    grid["tiles"] = max(grid["tiles"], lg.get("tiles", 0))
                    grid["clusters"] = max(grid["clusters"], lg.get("clusters", 0))
            frame_passes.clear()
    return passes, grid


def summarize(path, frames=1504, warmup=300):
    with path.open(encoding="utf8") as stream:
        all_rows = list(csv.DictReader(stream))
        if len(all_rows) != frames or any(int(r["Frame"]) != i for i, r in enumerate(all_rows, 1)):
            raise ValueError(f"Incomplete frame sequence in {path}")
        rows = all_rows[warmup:-4]
    for key in ("CpuMs", "GpuMs", "TrackedBytes", "WorkingSetBytes", "PrivateBytes",
                "AvailableBytes", "LocalGpuBytes", "LocalGpuBudgetBytes"):
        if any(not math.isfinite(float(row[key])) for row in all_rows):
            raise ValueError(f"Invalid {key} in {path}")
    print(path.name, end=" ")
    for key in ("CpuMs", "GpuMs"):
        print_times(key, (float(row[key]) for row in rows if float(row[key]) >= 0))
    trace = path.with_suffix(".json")
    if trace.is_file():
        print_times("RootAndPoseMs", pose_samples(trace, frames, warmup))
        gpu_passes, grid = trace_gpu_and_grid_stats(trace, frames, warmup)
        if gpu_passes:
            pass_summary = ", ".join(
                f"{name}={sorted(vals)[math.ceil(.95 * len(vals)) - 1]:.2f}ms"
                for name, vals in sorted(gpu_passes.items()) if vals)
            print(f"GpuPassesP95=[{pass_summary}]", end=" ")
        if grid and grid["frames"]:
            print(f"LightGrid(tiles={grid['tiles']},clusters={grid['clusters']},"
                  f"overflow={grid['maxOverflowTiles']},dense={grid['maxDenseTiles']},"
                  f"maxPerCluster={grid['maxLightsPerCluster']},"
                  f"pool={grid['maxPoolUsed']}/{grid['poolCapacity']})", end=" ")
    for key in ("TrackedBytes", "WorkingSetBytes", "PrivateBytes", "LocalGpuBytes"):
        values = [int(r[key]) for r in rows]
        if max(values) >= 0:
            print(f"{key} peak={max(values)/2**20:.2f} MiB", end=" ")
            if values[0] >= 0 and values[-1] >= 0:
                print(f"delta={(values[-1]-values[0])/2**20:+.2f} MiB", end=" ")
    ratios = [int(r["LocalGpuBytes"])/int(r["LocalGpuBudgetBytes"]) for r in rows
              if int(r["LocalGpuBytes"]) >= 0 and int(r["LocalGpuBudgetBytes"]) > 0]
    if ratios:
        print(f"MaxGpuBudgetUsage={max(ratios):.2%}", end=" ")
    print(flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--player", type=Path, help="Staged Release Player with its managed runtime")
    parser.add_argument("--analyze", type=Path, nargs="+", help="Read existing frame CSVs and matching traces offline")
    parser.add_argument("--output", type=Path, default=ROOT / "build/NightStationMetrics")
    parser.add_argument("--cases", nargs="+", choices=["station", "actors", "combined"],
                        default=["station"])
    parser.add_argument("--backends", nargs="+", choices=["opengl", "vulkan"], default=["opengl"])
    parser.add_argument("--runs", type=int, choices=range(1,4), default=1)
    parser.add_argument("--fps", type=int, choices=range(1,31), default=15)
    parser.add_argument("--frames", type=int, default=1504)
    parser.add_argument("--warmup", type=int, default=300)
    parser.add_argument("--expect-device", help="Require a matching GPU name in each Player log")
    parser.add_argument("--allow-gpu", action="store_true",
                        help="Explicitly allow GPU access, including CLI cooking")
    parser.add_argument("--cook-only", action="store_true")
    parser.add_argument("--reuse-packages", action="store_true")
    args = parser.parse_args()
    if not (0 <= args.warmup < args.frames - 4 and args.frames <= 1800):
        parser.error("Use 5..1800 frames and leave at least five frames after warmup")
    if args.analyze:
        if args.allow_gpu or args.cook_only or args.reuse_packages or args.expect_device:
            parser.error("--analyze reads metrics only, without launching or selecting a GPU")
        for path in args.analyze:
            summarize(path, args.frames, args.warmup)
        return
    if not args.allow_gpu:
        parser.error("GPU runs are disabled. Both Cook and Player require --allow-gpu")
    if not args.cli or not args.player:
        parser.error("GPU runs require --cli and --player")
    if args.cook_only and args.reuse_packages:
        parser.error("--cook-only and --reuse-packages are mutually exclusive")
    guarded_session(lambda: execute(args), ROOT / "build/NightStation.guard")


def execute(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    for case in args.cases:
        package = output / (case + ".tcpak") if args.reuse_packages else cook(args.cli.resolve(), output, case)
        if args.cook_only:
            continue
        for backend in args.backends:
            for i in range(1, args.runs+1):
                result = output / f"{case}-{backend}-{i}-{time.time_ns()}.csv"
                env = dict(os.environ, TC_RENDERER=backend, TC_PLAYER_FRAME_CSV=str(result))
                if args.expect_device:
                    env[f"TC_{backend.upper()}_DEVICE"] = args.expect_device
                log = result.with_suffix(".log")
                print(f"Starting {result.stem}, {args.frames} frames at up to {args.fps} FPS", flush=True)
                guarded_run([args.player.resolve(), "--package", package, "--headless",
                                "--benchmark-fps", str(args.fps),
                                "--fixed-delta", "0.016666667", "--frames", str(args.frames),
                                "--frame-trace", result.with_suffix(".json"),
                                "--screenshot", result.with_suffix(".png")], env=env,
                            timeout=120 + 2*args.frames/args.fps, metrics=result, log=log)
                verify_device(log, backend, args.expect_device)
                summarize(result, args.frames, args.warmup)


if __name__ == "__main__":
    main()
