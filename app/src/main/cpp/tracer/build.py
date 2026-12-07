"""Builds the RGT Tracer executable with NDK 29, or runs its host tests with --test."""
from pathlib import Path
import argparse
import os
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('--output', type=Path)
parser.add_argument('--test', action='store_true')
args = parser.parse_args()
source = Path(__file__).resolve().parent
repo = source.parents[4]
library_sources = [str(source / name) for name in ('maps.cpp', 'rules.cpp')]

if args.test:
    binary = repo / 'app/build/rgt-tracer-test/tracer_test'
    binary.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-I', str(source),
                    str(repo / 'app/src/test/cpp/tracer_test.cpp'), *library_sources, '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
    raise SystemExit(0)

if args.output is None:
    parser.error('--output is required')
sdk = os.environ.get('ANDROID_HOME') or os.environ.get('ANDROID_SDK_ROOT')
if not sdk:
    for line in (repo / 'local.properties').read_text().splitlines():
        if line.startswith('sdk.dir='):
            sdk = line.split('=', 1)[1]
if not sdk:
    raise RuntimeError('Set ANDROID_HOME or sdk.dir in local.properties')
ndk = Path(sdk) / 'ndk/29.0.14206865/toolchains/llvm/prebuilt'
toolchains = [p for p in ndk.iterdir() if (p / 'bin/aarch64-linux-android23-clang++').is_file()]
toolchain = next((p for p in toolchains if p.name == 'linux-aarch64'), toolchains[0])
output = args.output / 'arm64-v8a/librgt_tracer.so'
output.parent.mkdir(parents=True, exist_ok=True)
subprocess.run([str(toolchain / 'bin/aarch64-linux-android23-clang++'), '-std=c++17', '-O2', '-s', '-fPIE', '-pie',
                '-static-libstdc++', *library_sources,
                *(str(source / name) for name in ('hwdebug.cpp', 'report.cpp', 'tracer.cpp')),
                '-o', str(output)], check=True)
