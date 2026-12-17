"""Run destructive fixture checks in a temporary copy. The input project stays untouched."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import yaml

from Audit import audit, read
from Generate import BIN


def check(project, log, cli):
    with tempfile.TemporaryDirectory(prefix="BeaconTest-", dir=project.parent) as temp:
        root = Path(temp)
        assets = root / "Assets"
        shutil.copytree(project / "Assets", assets)
        shutil.copytree(project / "ProjectSettings", root / "ProjectSettings")
        shutil.copyfile(project / "Project.tcproj", root / "Project.tcproj")
        world = root / "Pass.tcworld"
        shutil.copyfile(project / world.name, world)

        def bake(rebuilt, reused):
            cmd = [cli, "build-hlod", "--project", root / "Project.tcproj", "--scene", world]
            if reused:
                cmd.append("--incremental")
            result = subprocess.run(cmd, capture_output=True, encoding="utf-8", errors="replace")
            if result.returncode or f"{rebuilt} rebuilt, {reused} reused" not in result.stdout:
                raise RuntimeError(result.stdout + result.stderr)
            print(result.stdout.splitlines()[-1])
            handles = {c["hlodProxy"] for c in read(world)["cells"]}
            if len(handles) != 4 or 0 in handles:
                raise ValueError("Missing or duplicate proxy handles")
            return handles

        initial = bake(4, 0)
        if bake(0, 4) != initial:
            raise ValueError("Unchanged bake replaced handles")
        proxy = assets / "HLOD/Pass/hlod_1_1.obj"
        digest = hashlib.sha256(proxy.read_bytes()).digest()
        proxy.unlink()
        if bake(1, 3) != initial or hashlib.sha256(proxy.read_bytes()).digest() != digest:
            raise ValueError("Lost proxy not recovered with identical contents and handle")

        scene = assets / "Root.tomcat"
        doc = read(scene)
        for obj in doc["Entities"]:
            for comp in obj["Components"]:
                if comp["StableName"] == "TomCat.Terrain":
                    comp["Properties"] = [p for p in comp["Properties"] if p["StableName"] != "Data"]
        scene.write_text(yaml.safe_dump(doc), encoding="utf-8")
        (assets / "Terrain/Pass.png").unlink()
        issues = audit(root, log)["blockers"]
        if len(issues) != 2 or not all(any(key in issue for issue in issues) for key in
                ("TomCat.Terrain.Data missing property", "TomCat.Terrain.Albedo -> unresolved")):
            raise ValueError(f"Unexpected audit findings: {issues}")
        print("PASS negative audit", *issues, sep="\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("--cli", type=Path, default=BIN / "TomCatCLI/TomCatCLI.exe")
    args = parser.parse_args()
    check(args.project.resolve(), args.log, args.cli)
