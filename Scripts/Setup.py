import os
import shutil
import subprocess
import sys


def resolve_cmake():
    env_cmake = os.environ.get("CMAKE")
    if env_cmake and os.path.isfile(env_cmake):
        return env_cmake
    found = shutil.which("cmake")
    if found:
        return found
    for candidate in (
        r"C:\Program Files\CMake\bin\cmake.exe",
        r"D:\CMake\bin\cmake.exe",
    ):
        if os.path.isfile(candidate):
            return candidate
    raise RuntimeError("CMake 3.22+ was not found on PATH. Install CMake first.")


def main():
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    if os.name == "nt":
        ps_command = (
            f". '{os.path.join(repo_root, 'Scripts', 'CMakeTools.ps1')}'; "
            f"Invoke-TomCatCMakeConfigure -RepositoryRoot '{repo_root}' -Force"
        )
        print("Configuring TomCat Engine with CMake (Visual Studio 2022 x64)...")
        sys.exit(subprocess.call(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", ps_command]))

    cmake = resolve_cmake()
    build_dir = os.path.join(repo_root, "build", "linux")
    print(f"Configuring TomCat Engine with CMake -> {build_dir}")
    sys.exit(subprocess.call([cmake, "-S", repo_root, "-B", build_dir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"]))


if __name__ == "__main__":
    main()
