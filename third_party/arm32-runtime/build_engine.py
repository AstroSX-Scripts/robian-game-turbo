#!/usr/bin/env python3
"""Rebuild the pinned ARM32 translator with the local looper, asset, input, and GLES1 patches."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess

REVISION = 'ba5b8fa6a1d3e3e66dd246ae70bd26b65b7d9020'
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source', type=Path, required=True, help='Checkout of Chucny/translator at the pinned revision')
parser.add_argument('--ndk', type=Path, required=True)
parser.add_argument('--boost-include', type=Path, required=True, help='Directory containing only Boost headers, not host libc headers')
parser.add_argument('--jobs', type=int, default=2)
parser.add_argument('--build-dir', type=Path, help='CMake build directory (defaults to build/arm32-engine)')
parser.add_argument('--stage', action='store_true', help='Replace bundled engine after validating the build')
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
source = args.source.resolve()
revision = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
if revision != REVISION:
    parser.error(f'Expected source revision {REVISION}, got {revision}')
patches = [Path(__file__).with_name(name) for name in
           ('looper-ident.patch', 'assets.patch', 'input-stall.patch', 'gles1.patch')]
# Check for the complete local patch series, peeling it from the top down. The GLES1 shim touches
# the same constructor as the asset patch, so checking each reverse patch independently can fail
# even though the complete patch stack is present. If the full stack is present, unwind then
# reapply it in order; if the source is clean, apply it once. A partially applied stack is a clear
# error instead of risking a mixed runtime.
unwound = []
for patch in reversed(patches):
    reverse = subprocess.run(['git', '-C', str(source), 'apply', '--reverse', '--check', str(patch)],
                              capture_output=True)
    if reverse.returncode == 0:
        subprocess.run(['git', '-C', str(source), 'apply', '--reverse', str(patch)], check=True)
        unwound.append(patch)
        continue
    forward = subprocess.run(['git', '-C', str(source), 'apply', '--check', str(patch)],
                             capture_output=True)
    if forward.returncode == 0 and not unwound:
        break  # clean source
    for applied in reversed(unwound):
        subprocess.run(['git', '-C', str(source), 'apply', str(applied)], check=True)
    parser.error(f'Partially applied local runtime patch stack near {patch.name}; use a clean checkout')
else:
    # All patches were unwound from an already patched checkout.
    pass
for patch in patches:
    subprocess.run(['git', '-C', str(source), 'apply', '--check', str(patch)], check=True)
    subprocess.run(['git', '-C', str(source), 'apply', str(patch)], check=True)
build = (args.build_dir if args.build_dir is not None else root / 'build/arm32-engine').resolve()
subprocess.run(['cmake', '-S', str(source / 'translator'), '-B', str(build), '-G', 'Ninja',
                f'-DCMAKE_TOOLCHAIN_FILE={args.ndk.resolve()}/build/cmake/android.toolchain.cmake',
                '-DANDROID_ABI=arm64-v8a', '-DANDROID_PLATFORM=android-29', '-DANDROID_STL=c++_static',
                '-DCMAKE_BUILD_TYPE=Release', '-DZB_BUILD_TESTS=ON',
                f'-DBoost_INCLUDE_DIR={args.boost_include.resolve()}'], check=True)
subprocess.run(['cmake', '--build', str(build), '--target', 'zbridge', 'host_looper_test', 'asset_chain_test', 'input_queue_test',
                '-j', str(max(1, args.jobs))], check=True)
engine = build / 'core/libzbridge.so'
if args.stage:
    destination = root / 'third_party/blackbox/Bcore/src/main/jniLibs/arm64-v8a/libzbridge.so'
    temporary = destination.with_suffix('.update')
    shutil.copyfile(engine, temporary)
    temporary.replace(destination)
print(hashlib.sha256(engine.read_bytes()).hexdigest(), engine)
print('Run host_looper_test, asset_chain_test, and input_queue_test from the build tests directory.')
