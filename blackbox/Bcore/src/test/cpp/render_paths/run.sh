#!/bin/bash
# Builds render_paths for this machine and runs it on Mesa's software drivers.
#   run.sh                  every check
#   run.sh validate         the Vulkan ones under the validation layer, synchronization included
#   run.sh dump <file>      writes what each effect makes of a moving picture (see README.md)
set -euo pipefail
cd "$(dirname "$0")"
engine=${ENGINE:-../../../../../../engine}
out=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; wait 2>/dev/null || true; rm -rf "$out"' EXIT
g++ -std=c++17 -O1 -DENGINE_TARGET_VIRTUAL=1 -Istub -I"$engine/effects/shaders" -I"$engine/effects" -I"$engine/framegen" -I"$engine/.." \
    render_paths.cpp "$engine/effects/gles.cpp" "$engine/effects/gles_upscale.cpp" "$engine/effects/gles_color.cpp" "$engine/effects/gles_blend.cpp" "$engine/effects/vulkan.cpp" "$engine/effects/vulkan_pass.cpp" "$engine/effects/vulkan_upscale.cpp" "$engine/effects/vulkan_blend.cpp" "$engine/effects/vulkan_color.cpp" "$engine/effects/vulkan_blur.cpp" "$engine/effects/smaa_textures.cpp" \
    "$engine/framegen/interpolator.cpp" "$engine/framegen/gpu_util.cpp" "$engine/framegen/ingest.cpp" "$engine/framegen/search.cpp" "$engine/framegen/analyze.cpp" "$engine/framegen/draw.cpp" "$engine/framegen/cpu_motion.cpp" "$engine/framegen/cpu_camera.cpp" "$engine/framegen/cpu_occlusion.cpp" "$engine/framegen/crew.cpp" -pthread -Wl,--wrap=clock_gettime -lX11 -lEGL -lGLESv2 -lvulkan -ldl -o "$out/render_paths"
export LIBGL_ALWAYS_SOFTWARE=1
VK_ICD_FILENAMES=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json | head -n 1)
export VK_ICD_FILENAMES
# sRGB and multisampled windows need an X server; without Xvfb they are skipped.
if command -v Xvfb >/dev/null; then
    exec {display}<> <(:)
    Xvfb -displayfd "$display" -screen 0 640x480x24 2>/dev/null &
    read -r -t 20 -u "$display" number
    export DISPLAY=:$number
fi
case "${1:-}" in
    validate)
        VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT VALIDATE=1 "$out/render_paths" vulkan > "$out/log" 2>&1 || { cat "$out/log"; exit 1; }
        # The test's own swapchains: Mesa's headless surface lists fewer formats than it takes.
        if grep -E 'VUID|SYNC-HAZARD' "$out/log" | grep -v 'VkSwapchainCreateInfoKHR-imageFormat-01273'; then exit 1; fi
        tail -n 1 "$out/log";;
    dump) "$out/render_paths" dump "$2";;
    *)
        # Two processes: the halves share nothing.
        "$out/render_paths" gles > "$out/gles" 2>&1 & gles=$!
        vulkan=0; "$out/render_paths" vulkan > "$out/vulkan" 2>&1 || vulkan=$?
        status=0; wait $gles || status=$?
        cat "$out/gles" "$out/vulkan"
        exit $((status | vulkan));;
esac
