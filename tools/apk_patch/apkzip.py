"""Adds files to an APK without moving any byte of the old ones.

Only the old signature and the directory at the end go; new files and a new
directory take their place. Games of several gigabytes are copied once, and
libraries and assets keep the alignment they were built with.
"""

from __future__ import annotations

import stat
import struct
import zipfile
import zlib
from pathlib import Path

DATE = 0x0021  # 1980-01-01, the first a ZIP can hold
PAGE = 16384


class ApkError(RuntimeError):
    pass


def is_signature(name: str) -> bool:
    folder, _, base = name.upper().rpartition("/")
    return folder == "META-INF" and (base == "MANIFEST.MF" or base.startswith("SIG-") or base.endswith((".SF", ".RSA", ".DSA", ".EC")))


def content_end(apk: Path, directory: int) -> int:
    """Where the files end: before the v2+ signing block, if there is one."""
    with apk.open("rb") as raw:
        if directory < 32:
            return directory
        raw.seek(directory - 24)
        size, magic = struct.unpack("<Q16s", raw.read(24))
        return directory - size - 8 if magic == b"APK Sig Block 42" else directory


def add_files(source: Path, target: Path, files: dict[str, bytes]) -> None:
    """Writes |source| with |files| added, or put in the place of their namesakes."""
    with zipfile.ZipFile(source) as old, source.open("rb") as raw, target.open("wb") as out:
        directory, comment, count = old.start_dir, old.comment, len(old.infolist())
        left = content_end(source, directory)
        while left:
            block = raw.read(min(8 << 20, left))
            if not block:
                raise ApkError(f"{source.name} ends too early")
            out.write(block)
            left -= len(block)
        records = []
        raw.seek(directory)
        for _ in range(count):
            fixed = raw.read(46)
            if len(fixed) != 46 or fixed[:4] != b"PK\x01\x02":
                raise ApkError(f"{source.name} has a damaged file list")
            flags = struct.unpack_from("<H", fixed, 8)[0]
            sizes = struct.unpack_from("<HHH", fixed, 28)
            rest = raw.read(sum(sizes))
            name = rest[:sizes[0]].decode("utf-8" if flags & 0x800 else "cp437")
            if name not in files and not is_signature(name):
                records.append(fixed + rest)
        records += _append_all(out, files)
        _finish(out, records, comment)
    _check(source, target, files)


def write(out, files: dict[str, bytes]) -> None:
    """A new archive of |files|, none of them compressed."""
    _finish(out, _append_all(out, files), b"")


def _append_all(out, files: dict[str, bytes]) -> list[bytes]:
    return [_append(out, name, payload, PAGE if name.endswith(".so") else 4) for name, payload in files.items()]


def _finish(out, records: list[bytes], comment: bytes) -> None:
    start = out.tell()
    for record in records:
        out.write(record)
    size = out.tell() - start
    if len(records) >= 0xFFFF or start + size >= 0xFFFFFFFF:
        raise ApkError("The patched APK would be over the 4 GB an APK can have")
    out.write(struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(records), len(records), size, start, len(comment)) + comment)


def _append(out, name: str, payload: bytes, alignment: int) -> bytes:
    encoded = name.encode("ascii")
    offset = out.tell()
    padding = -(offset + 30 + len(encoded)) % alignment
    if 0 < padding < 4:
        padding += alignment
    # The extra field zipalign and apksigner use for padding.
    extra = struct.pack("<HH", 0xD935, padding - 4) + bytes(padding - 4) if padding else b""
    crc = zlib.crc32(payload)
    out.write(struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, 0, 0, 0, DATE, crc, len(payload), len(payload), len(encoded), len(extra)))
    out.write(encoded + extra + payload)
    return struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 0x0314, 20, 0, 0, 0, DATE, crc, len(payload), len(payload),
                       len(encoded), 0, 0, 0, 0, (stat.S_IFREG | 0o644) << 16, offset) + encoded


def _check(source: Path, target: Path, files: dict[str, bytes]) -> None:
    def listing(apk):
        return {i.filename: (i.header_offset, i.CRC, i.file_size, i.compress_type) for i in apk.infolist()}

    with zipfile.ZipFile(source) as old, zipfile.ZipFile(target) as new:
        kept = {name: value for name, value in listing(old).items() if name not in files and not is_signature(name)}
        now = listing(new)
        if {name: value for name, value in now.items() if name not in files} != kept or not files.keys() <= now.keys():
            raise ApkError("The patched APK lists other files than expected")
        for name, payload in files.items():
            if new.read(name) != payload:
                raise ApkError(f"{name} was not written correctly")
