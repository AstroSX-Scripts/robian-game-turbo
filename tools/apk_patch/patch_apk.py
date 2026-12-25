#!/usr/bin/env python3
"""Puts the graphics engine and its in-game menu into a game's APK.

    tools/apk_patch/patch_apk.py game.apk [output.apk]
    tools/apk_patch/patch_apk.py game.apks [output.apks]    (or .apkm, .xapk)

The game's own files are not touched: the result is a new file of the same
kind, signed with your key. See README.md.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from dataclasses import dataclass, field
from pathlib import Path

import apkzip
import axml
import bundle
import menu

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / "build/apk_patch"
LIBRARY = "librgt_embed.so"
PROVIDER = "rgt.embed.BootstrapProvider"
MENU = "assets/rgt/menu.gz"
MENU_SERVICE = "rgt.embed.MenuService"
MENU_PROCESS = ":rgt_menu"
FACTORY = "rgt.embed.Components"
OVERLAY = "android.permission.SYSTEM_ALERT_WINDOW"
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


def inspect(names: list[str], manifest: axml.Manifest, has_splits: bool = False) -> None:
    if any(name.rpartition("/")[2] in OTHER_COPIES for name in names):
        raise PatchError("This APK already has the engine in it: use the game's original APK")
    top, application = manifest.first("manifest"), manifest.first(APPLICATION)
    if top is None or application is None:
        raise PatchError("The manifest has no application")
    if manifest.value(top, "split"):
        raise PatchError("This is a part of a split game, not its base: pass the .apks, .apkm or .xapk file with all parts")
    if has_splits:
        return
    splits = manifest.value(top, "isSplitRequired") or manifest.value(top, "requiredSplitTypes")
    for position, path in manifest.elements():
        if path == APPLICATION + "/meta-data" and manifest.value(position, "name") == "com.android.vending.splits.required":
            splits = splits or manifest.value(position, "value")
    if splits:
        raise PatchError("This is one part of a game split into several APKs: pass the .apks, .apkm or .xapk file with all parts")


def game_processes(manifest: axml.Manifest, splits: list[axml.Manifest] = ()) -> list[str]:
    """The processes the game and its splits show activities in; '' is the application's own."""
    package = manifest.value(manifest.first("manifest"), "package")
    own = manifest.value(manifest.first(APPLICATION), "process") or package
    found = [""]
    for part in (manifest, *splits):
        for position, path in part.elements():
            if path == APPLICATION + "/activity":
                process = part.value(position, "process") or own
                if process != own and process not in found:
                    found.append(process)
    return found


def own_factory(manifest: axml.Manifest) -> str:
    """The full name of the class the game has Android create its components with, or ''."""
    name = manifest.value(manifest.first(APPLICATION), "appComponentFactory") or ""
    if not isinstance(name, str):
        raise PatchError("The manifest names its component factory in a way this tool cannot read")
    package = str(manifest.value(manifest.first("manifest"), "package"))
    return package + name if name.startswith(".") else name if "." in name or not name else f"{package}.{name}"


def patch_manifest(raw: bytes, splits: list[axml.Manifest] = ()) -> tuple[bytes, list[str]]:
    manifest = axml.Manifest(raw)
    package = manifest.value(manifest.first("manifest"), "package")
    processes = game_processes(manifest, splits)
    application = manifest.first(APPLICATION)
    manifest.set_true(application, "hasCode")
    for number, process in enumerate(processes):
        attributes = {"name": PROVIDER + (str(number) if number else ""), "exported": False,
                      "authorities": f"{package}.rgt.embed{number or ''}", "initOrder": 1000}
        if process:
            attributes["process"] = process
        manifest.add_element(manifest.first(APPLICATION), "provider", attributes)
    manifest.add_element(manifest.first(APPLICATION), "service", {"name": MENU_SERVICE, "exported": False, "process": MENU_PROCESS})
    manifest.set_text(manifest.first(APPLICATION), "appComponentFactory", FACTORY)
    asked = [manifest.value(position, "name") for position, path in manifest.elements() if path == "manifest/uses-permission"]
    if OVERLAY not in asked:
        manifest.add_element(manifest.first("manifest"), "uses-permission", {"name": OVERLAY})
    return manifest.pack(), processes


def compile_java(tools: Tools, work: Path, processes: int, min_sdk: int, factory: str, menu_version: str) -> bytes:
    sources = [*sorted((HERE / "java").rglob("*.java")), ROOT / "shared/java/com/yassernull/robiangameturbo/screen/UnbufferedTouches.java"]
    built = work / "Built.java"
    built.write_text("package rgt.embed;\n\n/** What patch_apk.py found and packed. */\nfinal class Built {\n"
                     f"    static final String FACTORY = {json.dumps(factory)};\n    static final String MENU = {json.dumps(menu_version)};\n}}\n")
    sources.append(built)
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


@dataclass
class Part:
    """One APK of a game, and the files it gets."""
    path: Path
    names: list[str]
    raw: bytes
    manifest: axml.Manifest
    files: dict[str, bytes] = field(default_factory=dict)

    @property
    def split(self) -> str:
        top = self.manifest.first("manifest")
        return str(self.manifest.value(top, "split") or "") if top is not None else ""


def read_part(path: Path, name: str) -> Part:
    try:
        with zipfile.ZipFile(path) as apk:
            raw = apk.read("AndroidManifest.xml")
            return Part(path, apk.namelist(), raw, axml.Manifest(raw))
    except (zipfile.BadZipFile, KeyError):
        raise PatchError(f"{name} is not an APK, nor an .apks, .apkm or .xapk file") from None


def library_places(base: Part, splits: list[Part]) -> dict[str, list[Part]]:
    """The parts that get the engine's library, by ABI: beside the game's own libraries, so that a phone which gets
    those gets it too. An archive may hold several variants of the split for an ABI."""
    abis = choose_abis([name for part in (base, *splits) for name in part.names])
    places = {}
    for abi in abis:
        having = [part for part in (base, *splits) if any(name.startswith(f"lib/{abi}/") for name in part.names)]
        named = [part for part in having if part.split == "config." + abi.replace("-", "_")]
        places[abi] = [base] if base in having or not having else named or having[:1]
    return places


def sign(tools: Tools, source: Path, files: dict[str, bytes], output: Path, keystore: Path, alias: str, password: str) -> str:
    """Writes |source| with |files| to |output|; the SHA-256 of the signer."""
    unsigned = output.with_name(output.name + ".unsigned")
    try:
        apkzip.add_files(source, unsigned, files)
        run([tools.build_tools / "apksigner", "sign", "--ks", keystore, "--ks-key-alias", alias, "--ks-pass", "env:RGT_KEY_PASSWORD",
             "--key-pass", "env:RGT_KEY_PASSWORD", "--alignment-preserved", "--v4-signing-enabled", "false", "--out", output, unsigned],
            {"RGT_KEY_PASSWORD": password})
    finally:
        unsigned.unlink(missing_ok=True)
    after = signer(tools, output)
    if not after:
        raise PatchError("apksigner does not accept the finished APK")
    return after


def games(parts: dict[str, Part]) -> list[tuple[Part, list[Part]]]:
    """Each base with its splits. An archive keeps complete APKs and split ones in folders of their own."""
    folders: dict[str, list[Part]] = {}
    for name, part in parts.items():
        folders.setdefault(name.rpartition("/")[0], []).append(part)
    found = []
    for members in folders.values():
        splits = [part for part in members if part.split]
        found += [(part, splits) for part in members if not part.split]
    if not found:
        raise PatchError("The game's base APK is missing")
    return found


def app_menu(given: Path | None, tools: Tools) -> bytes:
    app = given or menu.newest_app(ROOT)
    if not app:
        print("Building the app, whose menu the game gets (minutes)")
        run([ROOT / "gradlew", "-p", ROOT, ":app:assembleDebug"], {"ANDROID_HOME": str(tools.sdk)})
        app = menu.newest_app(ROOT)
        if not app:
            raise PatchError("The app was built, but its APK is not where it was expected")
    print(f"Menu: from {app}")
    return menu.pack(app)


def add_engine(found: list[tuple[Part, list[Part]]], tools: Tools, work: Path, packed: bytes) -> None:
    """Fills in the files each part gets."""
    for base, splits in found:
        inspect([name for part in (base, *splits) for name in part.names], base.manifest, bool(splits))
    places = [library_places(base, splits) for base, splits in found]
    menu_version = hashlib.sha256(packed).hexdigest()[:16]
    for number, (base, splits) in enumerate(found):
        manifest = base.manifest
        patched, processes = patch_manifest(base.raw, [part.manifest for part in splits])
        print(f"Game: {manifest.value(manifest.first('manifest'), 'package')}, {', '.join(places[number])}, "
              f"processes: {', '.join(p or 'main' for p in processes)}" + (f", {len(splits)} splits" if splits else ""))
        sdk = manifest.first("manifest/uses-sdk")
        min_sdk = manifest.value(sdk, "minSdkVersion") if sdk is not None else None
        folder = work / f"java{number}"
        folder.mkdir()
        dex = compile_java(tools, folder, len(processes), min_sdk if isinstance(min_sdk, int) else MIN_SDK,
                           own_factory(manifest), menu_version)
        free = 1
        while f"classes{free if free > 1 else ''}.dex" in base.names:
            free += 1
        base.files.update({"AndroidManifest.xml": patched, f"classes{free if free > 1 else ''}.dex": dex, MENU: packed})
    print("Building the engine (minutes the first time)")
    libraries = build_engine(tools, [abi for abi in ABIS if any(abi in place for place in places)])
    for place in places:
        for abi, parts in place.items():
            for part in parts:
                part.files[f"lib/{abi}/{LIBRARY}"] = libraries[abi]


def patch(source: Path, output: Path, tools: Tools, app: Path | None, keystore: Path, alias: str, password: str) -> None:
    inner = apks_in(source)
    needed = source.stat().st_size * (4 if inner else 2) + (128 << 20)
    free = shutil.disk_usage(output.parent).free
    if free < needed:
        raise PatchError(f"Not enough space in {output.parent}: {needed >> 20} MB needed, {free >> 20} MB free")
    # Beside the output: the parts of a game can be too large for /tmp.
    with tempfile.TemporaryDirectory(prefix=".apk_patch-", dir=output.parent) as folder:
        work = Path(folder)
        paths = bundle.extract(source, inner, work) if inner else {source.name: source}
        parts = {name: read_part(path, name) for name, path in paths.items()}
        found = games(parts) if inner else [(next(iter(parts.values())), [])]
        add_engine(found, tools, work, app_menu(app, tools))
        before = signer(tools, found[0][0].path)
        print("Writing and signing")
        finished, after = work / "finished", None
        if inner:
            # Android installs the parts of a game only when one key signed them all.
            signed = {}
            for number, (name, part) in enumerate(parts.items()):
                signed[name] = work / f"signed{number}.apk"
                after = sign(tools, part.path, part.files, signed[name], keystore, alias, password)
                part.path.unlink()
            bundle.replace(source, finished, signed)
        else:
            after = sign(tools, source, found[0][0].files, finished, keystore, alias, password)
        finished.replace(output)
    print(f"Done: {output}")
    if inner:
        print("Install it with an app that installs split APKs (SAI, for one), or: adb install-multiple, with its APKs unpacked.")
    if before != after:
        print("The original has another signature. If that one is installed, Android only installs this one after you\n"
              "uninstall it, which deletes its saves: back them up first. Later files from this tool update this one.")


def apks_in(source: Path) -> list[str]:
    try:
        return bundle.apks(source)
    except zipfile.BadZipFile:
        raise PatchError(f"{source.name} is not an APK, nor an .apks, .apkm or .xapk file") from None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("apk", type=Path, help="the game's original APK, or its .apks, .apkm or .xapk file")
    parser.add_argument("output", type=Path, nargs="?", help="default: <name>_turbo beside it, of the same kind")
    parser.add_argument("--sdk", type=Path, help="default: ANDROID_HOME, or sdk.dir in local.properties")
    parser.add_argument("--app", type=Path, help="the app's APK the menu is taken from; default: its last build, built anew when its sources changed")
    parser.add_argument("--keystore", type=Path, help="default: ~/.android/debug.keystore")
    parser.add_argument("--alias", default="androiddebugkey")
    parser.add_argument("--force", action="store_true", help="replace the output if it exists")
    arguments = parser.parse_args()
    source = arguments.apk.expanduser().resolve()
    if not source.is_file():
        raise PatchError(f"No such file: {source}")
    split = bool(apks_in(source))
    ending = source.suffix if split else ".apk"
    output = (arguments.output.expanduser() if arguments.output else source.with_name(source.stem + "_turbo" + ending)).resolve()
    if split and output.suffix.lower() == ".apk":
        raise PatchError(f"{source.name} holds several APKs, and so does the output: name it {output.stem}{source.suffix}")
    if output == source:
        raise PatchError("The output must be another file: the original stays as it is")
    if output.exists() and not arguments.force:
        raise PatchError(f"{output} exists: pass --force to replace it")
    if not output.parent.is_dir():
        raise PatchError(f"No such folder: {output.parent}")
    if arguments.app and not arguments.app.is_file():
        raise PatchError(f"No such file: {arguments.app}")
    patch(source, output, Tools(arguments.sdk), arguments.app, find_key(arguments.keystore), arguments.alias, os.environ.get("RGT_KEY_PASSWORD", "android"))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (PatchError, apkzip.ApkError, axml.ManifestError, menu.MenuError) as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
