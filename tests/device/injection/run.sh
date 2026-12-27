#!/usr/bin/env bash
# Runs the injection suite that run.sh or CMake built: run.sh <build folder>
#
# A small program and a small Java program look for the engine inside themselves. A case passes when they find
# nothing before the engine starts and all of its hooks after: no change may keep a game from seeing them.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"
build="$1/injection"
bits=64
[ -d /system/lib64 ] || bits=32
lib=/system/lib64
[ "$bits" = 64 ] || lib=/system/lib
export LD_LIBRARY_PATH="$lib:$build:$1/render${PREFIX:+:$PREFIX/lib}"
host="$build/libinjection_host.so"

# name=settings as the app writes them, commas for new lines
cases=(
    "resolution=SCREEN_RESOLUTION=640x360"
    "generator=VIRTUAL_FRAMEGEN_X2=true,VIRTUAL_FRAMEGEN_LEVEL=2"
    "gpu=GPU_NAME=Test GPU,GPU_VENDOR=Test"
)
status=0
for case in "${cases[@]}"; do
    timeout 30 "$build/injection_device_test" "$host" "${case%%=*}" "${case#*=}" || status=1
done

skip() { echo "[ SKIP ] java: $*"; exit "$status"; }
jar="$build/injection_test.jar"
if [ ! "$jar" -nt "$here/InjectionTest.java" ]; then
    sdk="${ANDROID_HOME:-$(sed -n 's/^sdk\.dir=//p' "$repo/local.properties" 2>/dev/null || true)}"
    platform="$(ls -d "$sdk"/platforms/android-* 2>/dev/null | sort -V | tail -n 1 || true)"
    d8="$(ls "$sdk"/build-tools/*/lib/d8.jar 2>/dev/null | sort -V | tail -n 1 || true)"
    [ -n "$platform" ] && [ -n "$d8" ] || skip "no Android SDK (ANDROID_HOME)"
    command -v javac >/dev/null || skip "no JDK"
    mkdir -p "$build/classes"
    # Java must not load the phone's libraries by the path the tests need.
    env -u LD_LIBRARY_PATH javac --release 11 -cp "$platform/android.jar" -d "$build/classes" "$here/InjectionTest.java"
    env -u LD_LIBRARY_PATH java -cp "$d8" com.android.tools.r8.D8 --min-api 29 --lib "$platform/android.jar" --output "$jar" "$build"/classes/*.class
fi
export CLASSPATH="$jar"
for case in "${cases[@]}"; do
    timeout 40 "/system/bin/app_process$bits" / InjectionTest "$host" "${case%%=*}" "${case#*=}" 2>&1 || status=1
done
exit "$status"
