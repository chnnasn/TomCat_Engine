"""Run a cooked 7x7 Beacon Valley tour in a hidden graphics window."""
import argparse
import csv
import hashlib
import json
import math
import os
from collections import Counter, deque
from pathlib import Path
import re
import statistics
import subprocess
import time


def percentile(hist, p):
    left = math.ceil(sum(hist.values()) * p)
    for value in sorted(hist):
        left -= hist[value]
        if left <= 0:
            return value / 100
    raise ValueError("no timing samples")


def analyze(out, seconds, backend, single_terrain=False, full_hd=False):
    sizes = set()
    arrivals, samples, errors = [], {}, []
    lod, high, low = set(), set(), set()
    complete = gpu = renderer = False
    last_arrival = max_interval = 0
    detail_missing = set()
    with (out / "player.log").open(encoding="utf-8", errors="replace") as log:
        for line in log:
            if match := re.search(r"Player render size: ([0-9]+x[0-9]+)", line):
                sizes.add(match[1])
            if match := re.search(r"arrival (-?\d+/-?\d+) resident=(\d+) frame=(\d+)", line):
                arrivals.append(match[1])
                frame = int(match[3])
                max_interval = max(max_interval,frame-last_arrival)
                last_arrival = frame
                if len(arrivals) % 49 == 0:
                    samples[int(match[3])] = int(match[2])
            if match := re.search(r"HLOD cell=(\d+) proxy=([01]) detail=([01])", line):
                if match[2] == "1":
                    low.add(match[1])
                elif match[3] == "1":
                    high.add(match[1])
                elif match[1] in low or match[1] in high:
                    detail_missing.add(match[1])
            if "Terrain LOD " in line:
                lod.add(line.split("Terrain LOD ")[1].strip())
            gpu |= "Terrain GPU layers ready: 8" in line
            renderer |= f"renderer: {backend}" in line.lower()
            if match := re.search(r"soak complete arrivals=(\d+) seconds=([\d.]+)",line):
                complete = int(match[1])==len(arrivals) and float(match[2])>=seconds
            if re.search(r"Unhandled exception|script exception|device lost|unsupported grid", line, re.I):
                errors.append(line.strip())
    expected = [f"{x}/{z}" for z in range(-3,4) for x in (range(-3,4) if z % 2 else range(3,-4,-1))]
    if len(arrivals) < 49 or any(a != expected[i % 49] for i,a in enumerate(arrivals)):
        errors.append("incomplete or incorrect tour")
    hlod_ok = True if single_terrain else len(low & high) >= 49
    if not (gpu and renderer and complete and len(lod) >= 2 and hlod_ok):
        errors.append("missing backend, completion, terrain or HLOD transitions")
    if detail_missing:
        errors.append(f"{len(detail_missing)} cells reported neither proxy nor detail after becoming visible")
    if full_hd and sizes != {"1920x1080"}:
        errors.append(f"expected confirmed 1920x1080, got {sorted(sizes)}")
    timings = Counter()
    gpu_missing = slow = peak_local = peak_ratio = over_budget = 0
    gpu_mem = []
    frames = world_frames = 0
    window = deque(maxlen=60)
    memory = []
    with (out / "frame.csv").open(encoding="utf-8-sig") as trace:
        for row in csv.DictReader(trace):
            frames += 1
            if int(row["Frame"]) != frames:
                raise ValueError("missing or reordered CPU/GPU frame")
            window.append(int(row["PrivateBytes"]))
            frame = int(row["Frame"])
            if frame in samples:
                memory.append((samples[frame], statistics.median(window)))
            local, budget = int(row["LocalGpuBytes"]), int(row["LocalGpuBudgetBytes"])
            peak_local = max(local, peak_local)
            if budget:
                peak_ratio = max(peak_ratio, local / budget)
                over_budget += local > budget
            if frame in samples and local:
                gpu_mem.append((samples[frame], local))
            if frame > 120:
                cpu, gpu_ms = float(row["CpuMs"]), float(row["GpuMs"])
                if not math.isfinite(cpu) or not math.isfinite(gpu_ms) or cpu < 0:
                    raise ValueError("invalid CPU/GPU timing")
                gpu_missing += gpu_ms < 0
                ms = max(cpu, gpu_ms)
                slow += ms > 50
                if not math.isfinite(ms) or ms < 0:
                    raise ValueError("invalid frame timing")
                timings[round(ms * 100)] += 1
    peak = failed = 0
    with (out / "world.csv").open(encoding="utf-8-sig") as trace:
        for row in csv.DictReader(trace):
            world_frames += 1
            if int(row["Frame"]) != world_frames or row["Graphics"] != "1":
                raise ValueError("invalid world frame or no graphics")
            peak = max(peak, int(row["Scenes"]))
            failed = max(failed, int(row["Failed"]))
    if frames != world_frames:
        errors.append("CPU/GPU and world telemetry frame counts differ")
    if failed or not memory or len(memory) != len(samples):
        errors.append("failed resources or incomplete telemetry")
    # Compare the same end-of-lap position and resident count after warm-up.
    def trend(values):
        same = [v for n, v in values[2:] if n == values[-1][0]]
        if len(same) < 6 or not statistics.median(same[:3]):
            return len(same), None
        return len(same), round(100*(statistics.median(same[-3:])/statistics.median(same[:3])-1), 3)
    count, growth = trend(memory)
    gpu_count, gpu_growth = trend(gpu_mem)
    if seconds >= 7200 and (growth is None or gpu_growth is None or not peak_ratio):
        errors.append("insufficient comparable memory or GPU budget samples")
    if gpu_missing == sum(timings.values()):
        errors.append("no valid GPU timings")
    p95, p99 = percentile(timings,.95), percentile(timings,.99)
    return dict(seconds=seconds, backend=backend, frames=frames, arrivals=len(arrivals), maxArrivalIntervalFrames=max_interval,
                laps=len(samples), peakScenes=peak, handoffCells=len(low & high), lod=sorted(lod),
                maxCpuGpuP95Ms=p95, maxCpuGpuP99Ms=p99, timingAlert=p95 > 16.7 or p99 > 33.3,
                renderSizes=sorted(sizes), missingGpuFrames=gpu_missing, longFrames50ms=slow,
                peakGpuBytes=peak_local, peakBudgetPercent=round(100*peak_ratio, 2),
                overBudgetFrames=over_budget, gpuMatchedSamples=gpu_count, gpuGrowthPercent=gpu_growth,
                matchedSamples=count, privateGrowthPercent=growth,
                memoryAlert=bool(over_budget or (growth or 0) > 5 or (gpu_growth or 0) > 5), errors=errors)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("player", type=Path, help="directory containing TomCatPlayer.exe and Game.tcpak")
    parser.add_argument("out", type=Path)
    parser.add_argument("--backend", choices=["vulkan","opengl"], default="vulkan")
    parser.add_argument("--seconds", type=int, default=1800, help="1800, 7200, 28800 or custom wall time")
    parser.add_argument("--single-terrain", action="store_true", help="Single 49-tile Terrain mode (no HLOD handoff requirement)")
    parser.add_argument("--1080p", dest="full_hd", action="store_true")
    parser.add_argument("--strict", action="store_true", help="Fail on timing or memory regressions")
    args = parser.parse_args()
    if args.seconds <= 0:
        parser.error("positive seconds required")
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    hashes = {}
    start = time.monotonic()
    exit_code = None
    try:
        for name in ("TomCatPlayer.exe", "Game.tcpak"):
            with (args.player / name).open("rb") as source:
                digest = hashlib.sha256()
                for block in iter(lambda: source.read(1024*1024), b""):
                    digest.update(block)
                hashes[name] = digest.hexdigest()
        env = os.environ.copy()
        env.pop("TOMCAT_E2E_PLAYER_HEADLESS", None)
        cmd = [args.player.resolve()/"TomCatPlayer.exe", "--headless", "--fixed-delta",
               "0.016666667", "--test-arg", "tour", "--test-arg", f"soak={args.seconds}"]
        if args.single_terrain:
            cmd += ["--test-arg", "single-terrain"]
        with (out / "player.log").open("wb") as log:
            result = subprocess.run(
                cmd,
                cwd=args.player, timeout=args.seconds+180, stdout=log, stderr=subprocess.STDOUT,
                env=dict(env, TC_RENDERER=args.backend, TC_WORLD_CSV=str(out/"world.csv"),
                         TC_PLAYER_FRAME_CSV=str(out/"frame.csv")))
        exit_code = result.returncode
        elapsed = time.monotonic()-start
        report = analyze(out, args.seconds, args.backend, single_terrain=args.single_terrain, full_hd=args.full_hd)
        if args.strict and (report["timingAlert"] or report["memoryAlert"]):
            report["errors"].append("timing or memory regression")
        if elapsed < args.seconds or exit_code:
            report["errors"].append("Player exited early or failed")
    except (OSError, ValueError, KeyError, TypeError, csv.Error, subprocess.TimeoutExpired) as error:
        elapsed = time.monotonic()-start
        report = dict(seconds=args.seconds, backend=args.backend, errors=[str(error)])
    report.update(wallSeconds=round(elapsed,2), exitCode=exit_code, sha256=hashes)
    text = json.dumps(report, indent=2)
    (out/"summary.json").write_text(text, encoding="utf-8")
    print(text)
    raise SystemExit(int(bool(report["errors"])))
