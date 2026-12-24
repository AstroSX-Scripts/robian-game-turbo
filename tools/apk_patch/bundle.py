"""Reads and writes a game split into several APKs: .apks, .apkm and .xapk files.

They are ZIP files with the APKs inside, and whatever their installer adds
(icons, lists, .obb data). Only the APKs are replaced; all else is copied.
"""

from __future__ import annotations

import shutil
import zipfile
from pathlib import Path


def apks(archive: Path) -> list[str]:
    """The names of the APKs in |archive|; none when it is an APK itself."""
    with zipfile.ZipFile(archive) as files:
        names = files.namelist()
    return [] if "AndroidManifest.xml" in names else [name for name in names if name.lower().endswith(".apk")]


def extract(archive: Path, names: list[str], folder: Path) -> dict[str, Path]:
    """Copies the APKs out, under names of our own: those in the archive are not trusted as paths."""
    found = {}
    with zipfile.ZipFile(archive) as files:
        for number, name in enumerate(names):
            found[name] = folder / f"{number}.apk"
            with files.open(name) as old, found[name].open("wb") as new:
                shutil.copyfileobj(old, new, 8 << 20)
    return found


def replace(archive: Path, target: Path, changed: dict[str, Path]) -> None:
    """Writes |archive| with the files of |changed| in the place of their namesakes."""
    with zipfile.ZipFile(archive) as old, zipfile.ZipFile(target, "w") as new:
        new.comment = old.comment
        for entry in old.infolist():
            info = zipfile.ZipInfo(entry.filename, entry.date_time)
            info.compress_type = zipfile.ZIP_STORED if entry.compress_type == zipfile.ZIP_STORED else zipfile.ZIP_DEFLATED
            info.external_attr = entry.external_attr
            if entry.is_dir():
                new.writestr(info, b"")
                continue
            path = changed.get(entry.filename)
            info.file_size = path.stat().st_size if path else entry.file_size
            with (path.open("rb") if path else old.open(entry)) as source, new.open(info, "w") as out:
                shutil.copyfileobj(source, out, 8 << 20)
