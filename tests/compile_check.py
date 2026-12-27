#!/usr/bin/env python3
"""Checks that every engine file compiles for both targets on every ABI, at the oldest Android each supports.

Syntax only, nothing is built. A function newer than that Android is an error here, as in the real builds.
Files that passed and have not changed since, with all they include, are not compiled again.
    python3 tests/compile_check.py [text in the file's name]
"""
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from functools import lru_cache
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PROJECT = REPO / "module/project-config.json"
BCORE = REPO / "blackbox/Bcore/src/main/cpp"


def sysroot():
    sdk = os.environ.get("ANDROID_HOME")
    if not sdk:
        found = re.search(r"^sdk\.dir=(.+)$", (REPO / "local.properties").read_text(), re.M)
        sdk = found.group(1) if found else ""
    version = re.search(r'"ndkVer":\s*"([^"]+)"', PROJECT.read_text()).group(1)
    roots = sorted((Path(sdk) / "ndk" / version / "toolchains/llvm/prebuilt").glob("*/sysroot"))
    if not roots:
        sys.exit(f"compile_check: no NDK {version} under {sdk}")
    return roots[0]


def compiler(root):
    # The NDK's own compiler, or Termux's on a phone, where the NDK's may not run.
    own = root.parent / "bin/clang++"
    for path in (own, shutil.which("clang++")):
        if path and subprocess.run([path, "--version"], capture_output=True).returncode == 0:
            return str(path)
    sys.exit("compile_check: no clang++")


def main():
    if sys.argv[1:] in (["-h"], ["--help"]):
        print(__doc__)
        return 0
    wanted = sys.argv[1] if len(sys.argv) > 1 else ""
    root = sysroot()
    clang = compiler(root)
    application = (BCORE / "Application.mk").read_text()
    virtual_api = re.search(r"APP_PLATFORM\s*:=\s*android-(\d+)", application).group(1)
    module_api = re.search(r'"platform":\s*"android-(\d+)"', PROJECT.read_text()).group(1)
    targets = {
        "VIRTUAL": (virtual_api, [BCORE, BCORE / "Dobby", REPO]),
        "MAGISK": (module_api, [REPO / "dobby/include", REPO, REPO / "module/native", REPO / "module/native/src"]),
    }
    abis = {"arm64-v8a": "aarch64-linux-android", "armeabi-v7a": "armv7a-linux-androideabi",
            "x86_64": "x86_64-linux-android", "x86": "i686-linux-android"}
    files = [REPO / "engine" / name for name in (REPO / "engine/SOURCES.txt").read_text().split()]
    missing = [str(file) for file in files if not file.is_file()]
    if missing:
        sys.exit("compile_check: listed in SOURCES.txt but missing: " + ", ".join(missing))
    listed = set(files)
    unlisted = [str(file.relative_to(REPO)) for file in (REPO / "engine").rglob("*.cpp")
                if file not in listed and "art" not in file.relative_to(REPO / "engine").parts]
    if unlisted:
        sys.exit("compile_check: not in engine/SOURCES.txt: " + ", ".join(unlisted))

    state = REPO / "build/compile_check"
    state.mkdir(parents=True, exist_ok=True)
    script = Path(__file__).stat().st_mtime

    @lru_cache(None)
    def changed(name):
        return os.stat(name).st_mtime

    def passed_before(depends):
        # A make rule: "object: file file \\", its time that of the last pass.
        if not depends.is_file():
            return False
        since = depends.stat().st_mtime
        names = depends.read_text().split(":", 1)[-1].replace("\\\n", " ").split()
        try:
            return since > script and bool(names) and all(changed(name) < since for name in names)
        except OSError:
            return False

    def check(job):
        target, abi, file = job
        # As the module's CMakeLists.txt does.
        own = ["-include", str(REPO / "engine/gl_runtime.h")] if target == "MAGISK" else []
        if own and file.name == "gl_runtime.cpp":
            own.append("-DENGINE_GL_RUNTIME_IMPL=1")
        depends = state / f"{target}-{abi}-{str(file.relative_to(REPO)).replace('/', '-')}.d"
        if passed_before(depends):
            return job, None, ""
        api, includes = targets[target]
        command = [clang, f"--target={abis[abi]}{api}", f"--sysroot={root}", "-std=c++17", "-fsyntax-only", "-w",
                   "-fms-extensions", f"-DENGINE_TARGET_{target}=1", *own, *(f"-I{path}" for path in includes), "-MD", "-MT", "o", "-MF", str(depends) + ".new", str(file)]
        done = subprocess.run(command, capture_output=True, text=True)
        if done.returncode == 0:
            os.utime(str(depends) + ".new")
            os.replace(str(depends) + ".new", depends)
        return job, done.returncode, done.stderr

    jobs = [(target, abi, file) for target in targets for abi in abis for file in files if wanted in str(file)]
    failed = same = 0
    with ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 2)) as pool:
        for (target, abi, file), code, errors in pool.map(check, jobs):
            same += code is None
            if code:
                failed += 1
                first = [line for line in errors.splitlines() if "error:" in line][:3]
                print(f"[ FAIL ] {target} {abi} {file.relative_to(REPO)}")
                print("\n".join("         " + line for line in first or errors.splitlines()[-3:]))
    print(f"{'[ FAIL ]' if failed or not jobs else '[  OK  ]'} {len(jobs)} compiles, {failed} failed, "
          f"{same} unchanged since they passed (VIRTUAL from Android API {virtual_api}, MAGISK from {module_api})")
    return 1 if failed or not jobs else 0


sys.exit(main())
