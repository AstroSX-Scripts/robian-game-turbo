#!/usr/bin/env python3
"""Builds what every patched game gets, for the app to patch games itself; its Gradle build runs this.

    build_parts.py --output FOLDER     writes FOLDER/patch/classes.dex and FOLDER/patch/<abi>/librobian_embed.so
"""

from __future__ import annotations

import argparse
import sys
import tempfile
from pathlib import Path

import patch_apk


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--sdk", type=Path)
    arguments = parser.parse_args()
    tools = patch_apk.Tools(arguments.sdk)
    target = arguments.output / "patch"
    target.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        (target / "classes.dex").write_bytes(patch_apk.compile_java(tools, Path(work)))
    for abi, library in patch_apk.build_engine(tools, list(patch_apk.ABIS)).items():
        (target / abi).mkdir(exist_ok=True)
        (target / abi / patch_apk.LIBRARY).write_bytes(library)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except patch_apk.PatchError as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
