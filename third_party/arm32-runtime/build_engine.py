#!/usr/bin/env python3
"""Rebuild the pinned ARM32 translator with the local looper, asset, and input patches."""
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
parser.add_argument('--stage', action='store_true', help='Replace bundled engine after validating the build')
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
source = args.source.resolve()
revision = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
if revision != REVISION:
    parser.error(f'Expected source revision {REVISION}, got {revision}')
for name in ('looper-ident.patch', 'assets.patch', 'input-stall.patch'):
    patch = Path(__file__).with_name(name)
    check = subprocess.run(['git', '-C', str(source), 'apply', '--reverse', '--check', str(patch)], capture_output=True)
    if check.returncode != 0:
        subprocess.run(['git', '-C', str(source), 'apply', '--check', str(patch)], check=True)
        subprocess.run(['git', '-C', str(source), 'apply', str(patch)], check=True)
build = root / 'build/arm32-engine'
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
print('Run host_looper_test and asset_chain_test from build/arm32-engine/tests/host on Android before shipping.')
