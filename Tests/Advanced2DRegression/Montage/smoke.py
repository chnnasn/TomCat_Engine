"""Run against a staged Windows player with the current executable, shaders, host and runtime."""
from pathlib import Path
import argparse
import os
import re
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument("output", type=Path, help="New test directory")
parser.add_argument("player", type=Path, help="Staged TomCatPlayer.exe")
parser.add_argument("--cli", type=Path, default=Path("build/windows/bin/Release/TomCatCLI/TomCatCLI.exe"))
args = parser.parse_args()
folder = args.output.resolve()
folder.mkdir(parents=True, exist_ok=False)
subprocess.run([sys.executable, Path(__file__).with_name("make_samples.py"), folder], check=True)


def run(label, command, backend="opengl", reject=False):
    path = folder / (label + ".log")
    with path.open("wb") as log:
        result = subprocess.run(command, env=dict(os.environ, TC_RENDERER=backend),
                                stdout=log, stderr=subprocess.STDOUT, timeout=150)
    if bool(result.returncode) != reject:
        raise RuntimeError(f"Unexpected exit {result.returncode}. See {path}")
    return path.read_text(encoding="utf-8", errors="replace")


for sample in ("Production3D", "NightStation"):
    package = folder / (sample + ".tcpak")
    cook = [args.cli.resolve(), "cook", "--project", folder / sample / "Project.tcproj", "--output"]
    run(sample + "-cook", [*cook, package])
    for backend, fps in (("opengl", 60), ("vulkan", 60), ("opengl", 30), ("vulkan", 144)):
        label = f"{sample}-{backend}-{fps}"
        screenshot = folder / (label + ".png")
        log = run(label, [args.player.resolve(), "--package", package, "--headless",
                          "--fixed-delta", str(1 / fps), "--frames", str(4 * fps),
                          "--screenshot", screenshot], backend)
        expected = ("pass=0 exit=Completed swings=2 windows=0",
                    "pass=1 exit=Stopped swings=3 windows=0",
                    "pass=2 exit=Completed swings=4 windows=0", "MONTAGE_PLAYER_PASS")
        marks = re.findall(r"MONTAGE_MARK ([^\r\n]+)", log)
        if marks != [
            "1 1 9600 Point Swing", "1 1 10800 Begin Hit", "1 1 18000 End Hit",
            "1 1 19200 Begin Combo", "1 1 30000 End Combo",
            "2 2 9600 Point Swing", "2 2 10800 Begin Hit", "2 2 18000 End Hit",
            "3 3 18000 Ended Recover"
        ] or log.count("MONTAGE_HIT crossing=") != 1:
            raise RuntimeError(f"Unexpected event timing. See {label}.log")
        if (not screenshot.is_file() or f"renderer: {backend}" not in log.lower()
                or any(log.count(s) != 1 for s in expected) or "Exception" in log):
            raise RuntimeError(f"Unexpected playback. See {label}.log")
        print(label, "PASS", flush=True)

    # Only change the generated fixture, and leave it usable for the editor.
    source = folder / sample / "Assets/Combo.tcmontage"
    original = source.read_bytes()
    try:
        source.write_bytes(original.replace(b"Out: 54000", b"Out: 66000"))
        result = run(sample + "-invalid", [*cook, folder / (sample + "-invalid.tcpak")], reject=True)
        if "trim exceeds duration" not in result:
            raise RuntimeError(f"Missing trim diagnostic for {sample}")
        print(sample, "invalid trim rejected", flush=True)
    finally:
        source.write_bytes(original)
