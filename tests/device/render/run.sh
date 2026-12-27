#!/usr/bin/env bash
# Runs the render suite that run.sh or CMake built: run.sh <build folder> [--only=text] [--jobs=4] [--list]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"
build="$1/render"
shift
only=
jobs=4
for arg in "$@"; do
    case "$arg" in
        --only=*) only="${arg#--only=}" ;;
        --jobs=*) jobs="${arg#--jobs=}" ;;
    esac
done

bits=64
[ -d /system/lib64 ] || bits=32
lib=/system/lib64
[ "$bits" = 64 ] || lib=/system/lib
export LD_LIBRARY_PATH="$lib:$build${PREFIX:+:$PREFIX/lib}"
export RENDER_TEST_DIR="$build"
"$build/render_device_test" --list >"$build/cases.txt"
printf 'record/%s\n' gles gles-generator gles-generator-x3 vulkan vulkan-generator >>"$build/cases.txt"
for arg in "$@"; do [ "$arg" = --list ] && { cat "$build/cases.txt"; exit 0; }; done

status=0
"$build/render_device_test" "$@" || status=1

# Android's own UI and touches come from Java, in app_process: a JDK and the SDK compile the tests once.
hwui="$(grep '^hwui' "$build/cases.txt" | grep -F -- "$only" || true)"
touch="$(grep '^touch/' "$build/cases.txt" | grep -F -- "$only" || true)"
record="$(grep '^record/' "$build/cases.txt" | grep -F -- "$only" || true)"
[ -n "$hwui$touch$record" ] || exit "$status"
skip() { echo "[ SKIP ] Android's own UI, touches and recording: $*"; exit "$status"; }
jar="$build/render_test.jar"
if [ ! "$jar" -nt "$here/RenderTest.java" ] || [ ! "$jar" -nt "$here/TouchTest.java" ] || [ ! "$jar" -nt "$here/RecordTest.java" ]; then
    sdk="${ANDROID_HOME:-$(sed -n 's/^sdk\.dir=//p' "$repo/local.properties" 2>/dev/null || true)}"
    platform="$(ls -d "$sdk"/platforms/android-* 2>/dev/null | sort -V | tail -n 1 || true)"
    d8="$(ls "$sdk"/build-tools/*/lib/d8.jar 2>/dev/null | sort -V | tail -n 1 || true)"
    [ -n "$platform" ] && [ -n "$d8" ] || skip "no Android SDK (ANDROID_HOME)"
    command -v javac >/dev/null || skip "no JDK"
    rm -rf "$build/classes"
    mkdir -p "$build/classes"
    # Java must not load the phone's libraries by the path the tests need.
    env -u LD_LIBRARY_PATH javac --release 11 -cp "$platform/android.jar" -d "$build/classes" "$here"/*.java
    env -u LD_LIBRARY_PATH java -cp "$d8" com.android.tools.r8.D8 --min-api 29 --lib "$platform/android.jar" --output "$jar" "$build"/classes/*.class
fi
export CLASSPATH="$jar"
app="/system/bin/app_process$bits" engine="$build/librender_engine.so"
report() {  # what, its cases, those that failed
    echo "$(echo $2 | wc -w) cases of $1, $(echo $3 | wc -w) failed"
    for name in $3; do echo "  $name"; done
    [ -z "$3" ] || status=1
}

if [ -n "$hwui" ]; then
    bad=
    for name in $hwui; do
        over=
        [ "${name%%/*}" = hwui-over ] && over=over
        timeout 40 "$app" / RenderTest "$engine" "${name#*/}" $over 2>&1 || bad="$bad $name"
    done
    report "Android's own UI" "$hwui" "$bad"
fi

# Only the adb shell's user may make a display as screen recorders do.
if [ -n "$record" ]; then
    phone() { env -u LD_LIBRARY_PATH timeout "$1" adb "${@:2}" </dev/null; }
    folder="/data/local/tmp/render-test-$$"
    if [ "$(getprop ro.build.version.sdk)" -lt 34 ] || ! phone 10 shell true >/dev/null 2>&1; then
        echo "[ SKIP ] recording: it needs Android 14 and adb connected to this phone"
    else
        trap 'phone 10 shell rm -rf "$folder"' EXIT
        phone 10 shell mkdir -p "$folder"
        phone 60 push "$engine" "$jar" "$PREFIX/lib/libc++_shared.so" "$PREFIX/lib/libz.so.1" "$folder/" >/dev/null
        bad=
        for name in $record; do
            profile=
            case "$name" in
                *-x3) profile=VIRTUAL_FRAMEGEN_X2=true,VIRTUAL_FRAMEGEN_LEVEL=3 ;;
                *-generator) profile=VIRTUAL_FRAMEGEN_X2=true,VIRTUAL_FRAMEGEN_LEVEL=2 ;;
            esac
            phone 40 shell "cd $folder; CLASSPATH=$folder/render_test.jar RENDER_TEST_DIR=$folder \
                LD_LIBRARY_PATH=$lib:$folder $app / RecordTest $folder/librender_engine.so ${name#*/} '$profile' 2>&1" ||
                bad="$bad $name"
        done
        report recording "$record" "$bad"
    fi
fi

if [ -n "$touch" ]; then
    if [ "$(getprop ro.build.version.sdk)" -lt 33 ]; then
        echo "[ SKIP ] touches: they need Android 13"
        exit "$status"
    fi
    failed="$build/touch-failed.txt"
    : >"$failed"
    follow() {
        local case="${1#*/}" out
        out="$(timeout 40 "$app" / TouchTest "$engine" "${case%%/*}" "${case#*/}" 2>&1)" || echo "$1" >>"$failed"
        echo "touch $out"
    }
    for name in $touch; do
        while [ "$(jobs -pr | wc -l)" -ge "$jobs" ]; do wait -n || true; done
        follow "$name" &
    done
    wait
    report touches "$touch" "$(cat "$failed")"
fi
exit "$status"
