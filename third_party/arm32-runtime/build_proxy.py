#!/usr/bin/env python3
"""Rebuild the local NativeActivity proxy and update only its bundled entry."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import zipfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--ndk', type=Path, required=True)
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
compiler = args.ndk / 'toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android29-clang'
output = root / 'build/libzbproxy.so'
output.parent.mkdir(exist_ok=True)
subprocess.run([str(compiler), '-shared', '-fPIC', '-O2', '-Wall', '-Wextra', '-Werror',
                '-Wl,--no-undefined', '-Wl,--gc-sections', '-Wl,--strip-all',
                '-Wl,-soname,libzbproxy.so', str(Path(__file__).with_name('zbproxy.c')),
                '-o', str(output), '-llog', '-ldl'], check=True)
bundle = root / 'app/src/main/assets/arm32-runtime.zip'
temporary = output.with_suffix('.runtime.zip')
with zipfile.ZipFile(bundle) as old, zipfile.ZipFile(temporary, 'w') as new:
    assert old.namelist().count('host/libzbproxy.so') == 1
    for entry in old.infolist():
        new.writestr(entry, output.read_bytes() if entry.filename == 'host/libzbproxy.so' else old.read(entry.filename))
temporary.replace(bundle)
for path in (output, bundle):
    print(hashlib.sha256(path.read_bytes()).hexdigest(), path.relative_to(root))
