"""Cook a fresh copy of the FBX studio, then exercise the packaged material slots."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent


def run(cmd, cwd, log, backend=None):
    env = os.environ.copy()
    env.pop("TOMCAT_E2E_PLAYER_HEADLESS", None)
    if backend:
        env["TC_RENDERER"] = backend
    with log.open("xb") as stream:
        result = subprocess.run(cmd, cwd=cwd, env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=360)
    text = log.read_text(encoding="utf-8", errors="replace")
    if result.returncode or any(marker in text.lower() for marker in
            ("unhandled exception", "script exception", "device lost", "sync-hazard", "vulkan validation error")):
        raise RuntimeError(f"Studio regression failed. Inspect {log}")
    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("template", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--backend", action="append", choices=("opengl", "vulkan"))
    args = parser.parse_args()
    out = args.out.resolve()
    if out.is_relative_to(args.template.resolve()) or out.is_relative_to(HERE):
        parser.error("Choose an output directory outside the source and template.")
    out.mkdir(parents=True, exist_ok=False)
    project, player = out/"project", out/"player"
    project.mkdir()
    for name in ("Assets", "ProjectSettings"):
        shutil.copytree(HERE/name, project/name)
    shutil.copy2(HERE/"Project.tcproj", project)
    shutil.copytree(args.template, player, ignore=shutil.ignore_patterns("Game.tcpak"))
    exe = player/("TomCatPlayer.exe" if os.name == "nt" else "TomCatPlayer")
    package = player/"Game.tcpak"
    run([args.cli.resolve(), "cook", "--project", project/"Project.tcproj", "--output", package], out, out/"cook.log")
    report = {"packageBytes": package.stat().st_size, "backends": []}
    for backend in args.backend or ["vulkan", "opengl"]:
        shot = out/f"{backend}.png"
        log = out/f"{backend}.log"
        text = run([exe, "--headless", "--frames", "280", "--fixed-delta", "0.016666667",
                    "--screenshot", shot], player, log, backend)
        start = text.find("[StudioShowcase] Normal Maps: ON")
        off = text.find("[StudioShowcase] Normal Maps: OFF", start+1)
        end = text.find("[StudioShowcase] Normal Maps: ON", off+1)
        if ("renderer: "+backend not in text.lower() or not 0 <= start < off < end
                or "[StudioShowcase] Ready" not in text or not shot.is_file() or shot.stat().st_size < 100):
            raise RuntimeError(f"Missing backend, normal map transition or screenshot. Inspect {log}")
        report["backends"].append(backend)
    (out/"result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(report)


if __name__ == "__main__":
    main()
