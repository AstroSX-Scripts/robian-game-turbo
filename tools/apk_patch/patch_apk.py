#!/usr/bin/env python3
"""Puts the graphics engine and its in-game menu into a game's APK.

    tools/apk_patch/patch_apk.py game.apk [output.apk]

The game's own files are not touched: the result is a new APK, signed with your
key. See README.md.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

import apkzip
import axml
import catalog

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / "build/apk_patch"
LIBRARY = "librgt_embed.so"
PROVIDER = "rgt.embed.BootstrapProvider"
MENU = "assets/rgt/menu.json"
ABIS = ("arm64-v8a", "armeabi-v7a")
OTHER_COPIES = ("librgt_embed.so", "librgt_game_turbo.so")  # the second: from the older scripts
MIN_SDK = 21
APPLICATION = "manifest/application"


class PatchError(RuntimeError):
    pass


def run(command: list, env: dict | None = None) -> str:
    result = subprocess.run([str(part) for part in command], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            env={**os.environ, **(env or {})})
    if result.returncode:
        raise PatchError(f"{Path(str(command[0])).name} failed:\n{result.stdout[-4000:]}")
    return result.stdout


def version(path: Path) -> tuple[int, ...]:
    return tuple(int(part) for part in re.findall(r"\d+", path.name))


class Tools:
    def __init__(self, sdk: Path | None):
        properties = ROOT / "local.properties"
        found = re.search(r"^sdk\.dir=(.+)$", properties.read_text(), re.M) if properties.is_file() else None
        choices = [sdk, os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT"), found and found[1].strip()]
        self.sdk = next((Path(path) for path in choices if path and Path(path).is_dir()), None)
        if not self.sdk:
            raise PatchError("Android SDK not found: set ANDROID_HOME or pass --sdk")
        needed = ("apksigner", "d8", "core-lambda-stubs.jar")
        self.build_tools = self._newest("build-tools/*", lambda path: all((path / name).is_file() for name in needed))
        self.platform = self._newest("platforms/android-*", lambda path: (path / "android.jar").is_file()) / "android.jar"
        wanted = re.search(r'ndkVersion\s*=?\s*"([\d.]+)"', (ROOT / "app/build.gradle.kts").read_text())
        same = self.sdk / "ndk" / wanted[1] if wanted else None
        self.ndk = same if same and (same / "ndk-build").is_file() else self._newest("ndk/*", lambda path: (path / "ndk-build").is_file())
        self.javac = shutil.which("javac")
        if not self.javac:
            raise PatchError("javac not found: install a JDK")

    def _newest(self, pattern: str, usable) -> Path:
        found = [path for path in self.sdk.glob(pattern) if usable(path)]
        if not found:
            raise PatchError(f"Nothing usable in {self.sdk / pattern}")
        return max(found, key=version)


def signer(tools: Tools, apk: Path) -> str | None:
    try:
        printed = run([tools.build_tools / "apksigner", "verify", "--print-certs", apk])
    except PatchError:
        return None
    match = re.search(r"certificate SHA-256 digest:\s*([0-9a-f]+)", printed)
    return match[1] if match else None


def find_key(given: Path | None) -> Path:
    # In a PRoot shell HOME is not Termux's; the project lies in the latter.
    choices = [given] if given else [Path.home() / ".android/debug.keystore", ROOT.parent / ".android/debug.keystore"]
    for path in choices:
        if path.is_file():
            return path
    raise PatchError("Signing key not found: pass --keystore (use the same one every time, or Android refuses the update)")


def choose_abis(names: list[str]) -> list[str]:
    """The game's own ABIs: one more would make Android pick it and miss the game's libraries."""
    own = {match[1] for name in names if (match := re.fullmatch(r"lib/([^/]+)/[^/]+\.so", name))}
    if not own:
        return [ABIS[0]]
    usable = [abi for abi in ABIS if abi in own]
    if not usable:
        raise PatchError(f"The engine is for ARM; this APK has only {', '.join(sorted(own))}")
    return usable


def inspect(names: list[str], manifest: axml.Manifest) -> None:
    if any(name.rpartition("/")[2] in OTHER_COPIES for name in names):
        raise PatchError("This APK already has the engine in it: use the game's original APK")
    top, application = manifest.first("manifest"), manifest.first(APPLICATION)
    if top is None or application is None:
        raise PatchError("The manifest has no application")
    splits = manifest.value(top, "isSplitRequired") or manifest.value(top, "requiredSplitTypes")
    for position, path in manifest.elements():
        if path == APPLICATION + "/meta-data" and manifest.value(position, "name") == "com.android.vending.splits.required":
            splits = splits or manifest.value(position, "value")
    if splits:
        raise PatchError("This is one part of a game split into several APKs: merge them into one APK first")


def game_processes(manifest: axml.Manifest) -> list[str]:
    """The processes the game shows activities in; '' is the application's own."""
    package = manifest.value(manifest.first("manifest"), "package")
    own = manifest.value(manifest.first(APPLICATION), "process") or package
    found = [""]
    for position, path in manifest.elements():
        if path == APPLICATION + "/activity":
            process = manifest.value(position, "process") or own
            if process != own and process not in found:
                found.append(process)
    return found


def patch_manifest(raw: bytes) -> tuple[bytes, list[str]]:
    manifest = axml.Manifest(raw)
    package = manifest.value(manifest.first("manifest"), "package")
    processes = game_processes(manifest)
    application = manifest.first(APPLICATION)
    manifest.set_true(application, "hasCode")
    for number, process in enumerate(processes):
        attributes = {"name": PROVIDER + (str(number) if number else ""), "exported": False,
                      "authorities": f"{package}.rgt.embed{number or ''}", "initOrder": 1000}
        if process:
            attributes["process"] = process
        manifest.add_element(manifest.first(APPLICATION), "provider", attributes)
    return manifest.pack(), processes


def compile_java(tools: Tools, work: Path, processes: int, min_sdk: int) -> bytes:
    sources = sorted((HERE / "java").rglob("*.java"))
    for number in range(1, processes):
        source = work / f"BootstrapProvider{number}.java"
        source.write_text(f"package rgt.embed;\n\npublic final class BootstrapProvider{number} extends BootstrapProvider {{}}\n")
        sources.append(source)
    stubs, classes, dex = tools.build_tools / "core-lambda-stubs.jar", work / "classes", work / "dex"
    classes.mkdir()
    dex.mkdir()
    run([tools.javac, "-encoding", "UTF-8", "-Xlint:-options", "-source", "8", "-target", "8",
         "-bootclasspath", f"{tools.platform}{os.pathsep}{stubs}", "-d", classes, *sources])
    run([tools.build_tools / "d8", "--release", "--min-api", max(min_sdk, MIN_SDK), "--lib", tools.platform, "--classpath", stubs,
         "--output", dex, *sorted(classes.rglob("*.class"))])
    return (dex / "classes.dex").read_bytes()


def build_engine(tools: Tools, abis: list[str]) -> dict[str, bytes]:
    libraries = {}
    for abi in abis:
        output = BUILD / "libs"
        run([tools.ndk / "ndk-build", "-C", HERE / "native", f"-j{os.cpu_count() or 2}", f"NDK_PROJECT_PATH={HERE / 'native'}",
             f"APP_BUILD_SCRIPT={HERE / 'native/Android.mk'}", f"NDK_APPLICATION_MK={HERE / 'native/Application.mk'}",
             f"APP_ABI={abi}", f"NDK_OUT={BUILD / 'obj'}", f"NDK_LIBS_OUT={output}"])
        libraries[abi] = (output / abi / LIBRARY).read_bytes()
    return libraries


def patch(source: Path, output: Path, tools: Tools, keystore: Path, alias: str, password: str) -> None:
    try:
        with zipfile.ZipFile(source) as apk:
            names = apk.namelist()
            raw = apk.read("AndroidManifest.xml")
    except (zipfile.BadZipFile, KeyError):
        raise PatchError(f"{source.name} is not an APK (an .xapk or .apks holds several: merge them into one APK first)") from None
    manifest = axml.Manifest(raw)
    inspect(names, manifest)
    needed = source.stat().st_size * 2 + (64 << 20)
    free = shutil.disk_usage(output.parent).free
    if free < needed:
        raise PatchError(f"Not enough space in {output.parent}: {needed >> 20} MB needed, {free >> 20} MB free")
    sdk = manifest.first("manifest/uses-sdk")
    min_sdk = manifest.value(sdk, "minSdkVersion") if sdk is not None else None
    abis = choose_abis(names)
    menu, notes = catalog.build()
    for note in notes:
        print(f"note: {note}")
    patched, processes = patch_manifest(raw)
    print(f"Game: {manifest.value(manifest.first('manifest'), 'package')}, {', '.join(abis)}, processes: {', '.join(p or 'main' for p in processes)}")

    with tempfile.TemporaryDirectory(prefix="apk_patch-") as folder:
        dex = compile_java(tools, Path(folder), len(processes), min_sdk if isinstance(min_sdk, int) else MIN_SDK)
    print("Building the engine (minutes the first time)")
    libraries = build_engine(tools, abis)
    number = 1
    while f"classes{number if number > 1 else ''}.dex" in names:
        number += 1
    files = {"AndroidManifest.xml": patched, f"classes{number if number > 1 else ''}.dex": dex, MENU: menu}
    files.update({f"lib/{abi}/{LIBRARY}": library for abi, library in libraries.items()})

    unsigned, signed = output.with_name(output.name + ".unsigned"), output.with_name(output.name + ".signed")
    try:
        print("Writing and signing")
        apkzip.add_files(source, unsigned, files)
        run([tools.build_tools / "apksigner", "sign", "--ks", keystore, "--ks-key-alias", alias, "--ks-pass", "env:RGT_KEY_PASSWORD",
             "--key-pass", "env:RGT_KEY_PASSWORD", "--alignment-preserved", "--v4-signing-enabled", "false", "--out", signed, unsigned],
            {"RGT_KEY_PASSWORD": password})
        after = signer(tools, signed)
        if not after:
            raise PatchError("apksigner does not accept the finished APK")
        signed.rename(output)
    finally:
        unsigned.unlink(missing_ok=True)
        signed.unlink(missing_ok=True)
    print(f"Done: {output}")
    if signer(tools, source) != after:
        print("The original has another signature. If that one is installed, Android only installs this APK after you\n"
              "uninstall it, which deletes its saves: back them up first. Later APKs from this tool update this one.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("apk", type=Path, help="the game's original APK")
    parser.add_argument("output", type=Path, nargs="?", help="default: <apk>_turbo.apk beside it")
    parser.add_argument("--sdk", type=Path, help="default: ANDROID_HOME, or sdk.dir in local.properties")
    parser.add_argument("--keystore", type=Path, help="default: ~/.android/debug.keystore")
    parser.add_argument("--alias", default="androiddebugkey")
    parser.add_argument("--force", action="store_true", help="replace the output if it exists")
    arguments = parser.parse_args()
    source = arguments.apk.expanduser().resolve()
    output = (arguments.output.expanduser() if arguments.output else source.with_name(source.stem + "_turbo.apk")).resolve()
    if not source.is_file():
        raise PatchError(f"No such file: {source}")
    if output == source:
        raise PatchError("The output must be another file: the original stays as it is")
    if output.exists() and not arguments.force:
        raise PatchError(f"{output} exists: pass --force to replace it")
    if not output.parent.is_dir():
        raise PatchError(f"No such folder: {output.parent}")
    patch(source, output, Tools(arguments.sdk), find_key(arguments.keystore), arguments.alias, os.environ.get("RGT_KEY_PASSWORD", "android"))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (PatchError, apkzip.ApkError, axml.ManifestError) as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
