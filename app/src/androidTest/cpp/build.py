"""Build the instrumented Vulkan producer with the project's NDK 29."""
from pathlib import Path
import argparse
import os
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('--output', required=True, type=Path)
args = parser.parse_args()
repo = Path(__file__).resolve().parents[4]
sdk = os.environ.get('ANDROID_HOME') or os.environ.get('ANDROID_SDK_ROOT')
if not sdk:
    for line in (repo / 'local.properties').read_text().splitlines():
        if line.startswith('sdk.dir='):
            sdk = line.split('=', 1)[1]
if not sdk:
    raise RuntimeError('Set ANDROID_HOME or sdk.dir in local.properties')
ndk = Path(sdk) / 'ndk/29.0.14206865/toolchains/llvm/prebuilt'
toolchains = [p for p in ndk.iterdir() if (p / 'bin/aarch64-linux-android26-clang++').is_file()]
toolchain = next((p for p in toolchains if p.name == 'linux-aarch64'), toolchains[0])
output = args.output / 'arm64-v8a/libvirtual_blur_test.so'
output.parent.mkdir(parents=True, exist_ok=True)
subprocess.run([str(toolchain / 'bin/aarch64-linux-android26-clang++'), '-std=c++17', '-shared', '-fPIC',
                '-static-libstdc++', str(Path(__file__).with_name('blur_vulkan_test.cpp')),
                '-lvulkan', '-landroid', '-llog', '-o', str(output)], check=True)
