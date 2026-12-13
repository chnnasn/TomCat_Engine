"""Check the six-checkpoint smoke route and summarize actual Player update costs."""
import argparse
import csv
import math
from pathlib import Path
import re


def report(metrics, log, require_restore=False):
    with metrics.open(encoding="utf-8-sig") as f:
        rows = list(csv.DictReader(f))
    output = log.read_text(encoding="utf-8",errors="replace")
    if not rows or any(int(row["Frame"]) != i for i,row in enumerate(rows,1)):
        raise ValueError("missing frames")
    if [int(k) for k in re.findall(r"\[World\] arrived (\d+)", output)] != list(range(6)):
        raise ValueError("incomplete route")
    if not re.search(r"\[World\] settled 4 loaded=4\b", output):
        raise ValueError("old cells retained at far corner")
    if require_restore and "[World] restored checkpoint 5 at 0/0" not in output:
        raise ValueError("save did not survive restart")
    if any(s in output.lower() for s in ["transition error","failed:", "unhandled exception"]):
        raise ValueError("see Player diagnostics")
    # Root, nine active neighbours including the focus, and (2,2) inside retain radius.
    last = rows[-1]
    if any(int(last[k]) for k in ("Pending","Queued","Running","Failed")) or int(last["Scenes"]) != 11:
        raise ValueError("queues or ownership did not settle")
    costs = sorted(float(row["UpdateMs"]) for row in rows)
    if not all(math.isfinite(v) and v >= 0 for v in costs):
        raise ValueError("invalid timing")
    print(f"{len(rows)} updates, graphics={last['Graphics']}, scenes incl. root={last['Scenes']}")
    for q in (50,95,99,100):
        print(f"Update P{q}: {costs[math.ceil(len(costs)*q/100)-1]:.3f} ms")
    print("Peak private MiB:", round(max(int(r["PrivateBytes"]) for r in rows)/2**20,2))
    print("Slowest updates (frame, ms, scene commit ms, scenes, queued)")
    for row in sorted(rows,key=lambda r:float(r["UpdateMs"]),reverse=True)[:10]:
        print(*(row[k] for k in ("Frame","UpdateMs","CommitMs","Scenes","Queued")))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metrics",type=Path)
    parser.add_argument("log",type=Path)
    parser.add_argument("--require-restore",action="store_true")
    args = parser.parse_args()
    report(args.metrics,args.log,args.require_restore)
