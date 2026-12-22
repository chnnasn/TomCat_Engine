"""Test CLI preflight without loading native code and verify target texture formats."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def run(cli, *args, fail=False):
    process = subprocess.run([cli, *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    output = process.stdout.decode("utf-8", errors="replace")
    if (process.returncode != 0) != fail:
        raise RuntimeError(output)
    return output


def chunk(kind, data):
    return struct.pack(">I", len(data))+kind+data+struct.pack(">I", zlib.crc32(kind+data))


def check(cli, root):
    project = root/"Project.tcproj"
    project.touch()
    for name in ("Game", "Shared"):
        folder = root/"Modules"/name
        folder.mkdir(parents=True)
        # An inert fixture proves preflight does not depend on loading a native library.
        (folder/"module.dll").write_bytes(b"fixture")
        manifest = folder/"module.tomcat"
        manifest.write_text(f"ModuleVersion: 1\nName: {name}\nDisplayName: {name}\nVersion: 1.0.0\n"
                            "Library: module.dll\nRuntime: true\n"+
                            ("Dependencies: [Shared]\n" if name=="Game" else ""), encoding="utf-8")
    cmd = ["modules", "--project", project]
    result = run(cli, *cmd)
    assert "Editor order Shared Game" in result and "Player order Shared Game" in result, result
    (root/"ProjectSettings").mkdir()
    run(cli,*cmd,"--check-lock",fail=True)
    run(cli,*cmd,"--write-lock")
    run(cli,*cmd,"--check-lock")
    (folder/"module.dll").write_bytes(b"changed")
    run(cli,*cmd,"--check-lock",fail=True)
    (folder/"module.dll").write_bytes(b"fixture")
    run(cli,*cmd,"--check-lock")
    original = manifest.read_text()
    manifest.write_text(original+"Dependencies: [Game]\n")
    assert "cyclic" in run(cli, *cmd, fail=True)
    manifest.write_text(original.replace("Runtime: true", "Runtime: false"))
    assert "unavailable" in run(cli, *cmd, fail=True)
    manifest.write_text(original.replace("module.dll", "missing.dll"))
    assert "Missing file" in run(cli, *cmd, fail=True)

    image = root/"rgba.png"
    image.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",8,8,8,6,0,0,0))+
                      chunk(b"IDAT",zlib.compress((b"\0"+b"\x33\x66\x99\xff"*8)*8))+chunk(b"IEND",b""))
    for target, fmt in [("android-arm64","ETC2"),("ios-arm64","ASTC"),("macos-arm64","ASTC"),
                        ("macos-x64","RGBA8"),("linux-x64","RGBA8"),("windows-x64","BC3")]:
        out = root/(target+".tctex")
        args = ["texture","--input",image,"--output",out,"--linear","--platform",target]
        result = run(cli,*args)
        assert fmt in result and "8x8" in result and out.stat().st_size>0, result
        before = out.read_bytes()
        run(cli,*args,fail=True)
        assert out.read_bytes()==before
    run(cli,"texture","--input",image,"--output",root/"bad.tctex","--platform","unknown",fail=True)
    assert not (root/"bad.tctex").exists()
    print("PASS module lock, order, cycles, missing files, runtime dependencies and six texture targets")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        check(Path(sys.argv[1]).resolve(), Path(temp))
