#!/usr/bin/env bash
# Runs the render suite that run.sh or CMake built: run.sh <build folder> [--only=text] [--jobs=4] [--list]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"
build="$1/render"
shift
only=
for arg in "$@"; do case "$arg" in --only=*) only="${arg#--only=}" ;; esac; done

bits=64
[ -d /system/lib64 ] || bits=32
lib=/system/lib64
[ "$bits" = 64 ] || lib=/system/lib
export LD_LIBRARY_PATH="$lib:$build${PREFIX:+:$PREFIX/lib}"
export RENDER_TEST_DIR="$build"
"$build/render_device_test" --list >"$build/cases.txt"
for arg in "$@"; do [ "$arg" = --list ] && { cat "$build/cases.txt"; exit 0; }; done

status=0
"$build/render_device_test" "$@" || status=1

# Android's own UI is drawn by Java, in app_process: a JDK and the SDK compile the test once.
cases="$(grep '^hwui' "$build/cases.txt" | grep -F -- "$only" || true)"
[ -n "$cases" ] || exit "$status"
skip() { echo "[ SKIP ] Android's own UI: $*"; exit "$status"; }
jar="$build/render_test.jar"
if [ ! "$jar" -nt "$here/RenderTest.java" ]; then
    sdk="${ANDROID_HOME:-$(sed -n 's/^sdk\.dir=//p' "$repo/local.properties" 2>/dev/null || true)}"
    platform="$(ls -d "$sdk"/platforms/android-* 2>/dev/null | sort -V | tail -n 1 || true)"
    d8="$(ls "$sdk"/build-tools/*/lib/d8.jar 2>/dev/null | sort -V | tail -n 1 || true)"
    [ -n "$platform" ] && [ -n "$d8" ] || skip "no Android SDK (ANDROID_HOME)"
    command -v javac >/dev/null || skip "no JDK"
    rm -rf "$build/classes"
    mkdir -p "$build/classes"
    # Java must not load the phone's libraries by the path the tests need.
    env -u LD_LIBRARY_PATH javac --release 11 -cp "$platform/android.jar" -d "$build/classes" "$here/RenderTest.java"
    env -u LD_LIBRARY_PATH java -cp "$d8" com.android.tools.r8.D8 --min-api 29 --lib "$platform/android.jar" --output "$jar" "$build"/classes/*.class
fi
count=0
bad=
for name in $cases; do
    over=
    [ "${name%%/*}" = hwui-over ] && over=over
    count=$((count + 1))
    CLASSPATH="$jar" timeout 40 "/system/bin/app_process$bits" / RenderTest "$build/librender_engine.so" "${name#*/}" $over 2>&1 || bad="$bad $name"
done
echo "$count cases of Android's own UI, $(echo $bad | wc -w) failed"
for name in $bad; do echo "  $name"; done
[ -z "$bad" ] || status=1
exit "$status"
