"""Summarize raw PerformanceBaseline CSVs; no external packages required."""
import argparse
import csv
import json
import math
import statistics
from pathlib import Path


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[max(0, math.ceil(len(ordered) * fraction) - 1)]


def summarize(path):
    scenarios = {}
    for row in csv.DictReader(path.open(encoding="utf-8")):
        item = scenarios.setdefault(row["scenario"], {"frames": []})
        frame, ms = int(row["frame"]), float(row["wall_ms"])
        if frame >= 0:
            item["frames"].append(ms)
        else:
            item["drain_ms" if frame == -1 else "total_ms"] = ms
    for item in scenarios.values():
        values = item.pop("frames")
        item.update(count=len(values), median_ms=statistics.median(values),
                    p95_ms=percentile(values, .95), p99_ms=percentile(values, .99),
                    max_ms=max(values), mean_ms=statistics.mean(values))
        item["drained_mean_ms"] = item["total_ms"] / len(values)
    return scenarios


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    result = {path.stem: summarize(path) for path in sorted(args.directory.glob("*.csv"))}
    text = json.dumps(result, indent=2)
    if args.output:
        args.output.write_text(text + "\n", encoding="utf-8")
    else:
        print(text)
