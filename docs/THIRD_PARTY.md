# Credits and Third-party projects

## Code in the project

- [BlackBox Reborn](https://github.com/fdavids77/BlackBoxReborn) by fdavids77, the virtual environment
- [BlackBox](https://github.com/FBlackBB/BlackBox) by FBlackBB, the original of BlackBox Reborn
- [Dobby](https://github.com/jmpews/Dobby) by jmpews, native hooks
- [TINYSTL](https://github.com/mendsley/tinystl) by Matthew Endsley, containers inside Dobby
- [LSPlant](https://github.com/LSPosed/LSPlant) by LSPosed, Java hooks
- [DexBuilder](https://github.com/LSPosed/DexBuilder) by LSPosed, the hook classes of LSPlant, with code from [AOSP](https://cs.android.com/android/platform/superproject/+/master:frameworks/base/startop/view_compiler)
- [parallel-hashmap](https://github.com/greg7mdp/parallel-hashmap) by Gregory Popovitch, hash maps inside DexBuilder, based on [Abseil](https://github.com/abseil/abseil-cpp)
- [xDL](https://github.com/hexhacking/xDL) by HexHacking Team, finds symbols in loaded libraries
- [LSPosed](https://github.com/LSPosed/LSPosed) by Swift Gan and LSPosed Contributors, the ELF symbol reader (GPL-3.0), which began in [SandHook](https://github.com/asLody/SandHook) by asLody
- [Zygisk API](https://github.com/topjohnwu/zygisk-module-sample) by topjohnwu
- [Snapdragon GSR](https://github.com/SnapdragonStudios/snapdragon-gsr) by Snapdragon Studios, the upscaler
- [SMAA](https://github.com/iryoku/smaa) by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez
- [skia-motion-blur](https://github.com/YasserNull/skia-motion-blur) by YasserNull, the motion estimation shaders of the motion blur

## ARM32 translation runtime

- [translator](https://github.com/Chucny/translator) by Chucny, with original runtime code by ZailoxTT
- [Dynarmic](https://github.com/azahar-emu/dynarmic), with biscuit, Catch2, fmt, mcl, oaknut, robin-map, xbyak, zycore and zydis
- [Android Open Source Project](https://android.googlesource.com/), the 32-bit system libraries and linker
- [Boost](https://www.boost.org), headers
- The Khronos OpenGL and EGL registry

## Libraries

- [AndroidX and Jetpack Compose](https://developer.android.com/jetpack), with AppCompat
- [Material Components](https://github.com/material-components/material-components-android)
- [Kotlin](https://kotlinlang.org)
- [libsu](https://github.com/topjohnwu/libsu) by topjohnwu, root commands
- [Shizuku](https://github.com/RikkaApps/Shizuku) by RikkaApps
- [Backdrop](https://github.com/Kyant0/AndroidLiquidGlass) by Kyant, the in-game menu's glass look
- apksig from the Android build tools, signs patched games
- [FreeReflection](https://github.com/tiann/FreeReflection) by tiann
- [toml4j](https://github.com/mwanji/toml4j) by mwanji
- [JavaPoet](https://github.com/square/javapoet) by Square, at build time
- [AutoService](https://github.com/google/auto) by Google, at build time
- The NDK's libc++
- JUnit, AndroidX Test and Compose UI Test, for the tests

## Build tools

- Gradle, Android Gradle Plugin, Android SDK and NDK, CMake, Ninja, Python, glslangValidator and Spotless

## Designs and methods followed

- [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), its optical flow and frame interpolation are the basis of frame generation
- FXAA 3.11 by Timothy Lottes, the FXAA shader
- [ZeroFG](https://github.com/ZeroFGLabs/ZeroFG), ideas for the motion search
- [VirtualApp](https://github.com/asLody/VirtualApp) by asLody and [BlackBox issue 182](https://github.com/FBlackBox/BlackBox/issues/182), failures the virtual environment's fixes answer
- [YAHFA](https://github.com/PAGalaxyLab/YAHFA), [Pine](https://github.com/canyie/pine) and [Epic](https://github.com/tiann/epic), which inspired LSPlant
- Khronos OpenGL, EGL and Vulkan headers, the source of the RenderLog wrappers

# Research

Works read while building frame generation. Reading a work does not mean its code or method is in the project.

## Papers and patents

- [GFFE](https://arxiv.org/abs/2406.18551) (UCSB and Intel)
- [Mob-FGSR](https://mob-fgsr.github.io) (Zhejiang University and OPPO)
- [ANVIL](https://arxiv.org/html/2603.26835v3)
- [DIS, dense inverse search optical flow](https://arxiv.org/abs/1603.03590)
- [Quadratic video interpolation](https://arxiv.org/abs/1911.00627)
- [RIFE](https://arxiv.org/html/2011.06294)
- [Multi-level 3DRS](https://jeit.ac.cn/cn/article/doi/10.3724/SP.J.1146.2012.00507)
- [3DRS block matching on GPUs](https://www.semanticscholar.org/paper/3D-Recursive-Search-Block-Matching-on-Graphics-Unit-Zhao-Heijden/ad5a1324149324272189f8e22218af1856bcd13c) and [in OpenCL](https://link.springer.com/article/10.1007/s11042-018-6532-1)
- [True-motion estimation with 3-D recursive search](https://doi.org/10.1109/76.246088) (de Haan et al.)
- [Hierarchical 3DRS for picture rate conversion](https://doi.org/10.1109/jstsp.2010.2063014) (Heinrich et al.)
- [Large displacement optical flow](https://pmc.ncbi.nlm.nih.gov/articles/PMC9668979/)
- [Log-polar transform and phase correlation](https://doi.org/10.1109/tencon.2009.5396234) (Sarvaiya et al.)
- [FFT-based image registration](https://doi.org/10.1109/83.506761) (Reddy and Chatterji)
- [ExtraNet](https://doi.org/10.1145/3478513.3480531) (Guo et al.)
- [ExtraSS](https://doi.org/10.1145/3610548.3618224) (Wu et al.)
- [Post-render warp with late input](https://research.nvidia.com/sites/default/files/pubs/2020-07_Post-Render-Warp-with/HPG_2020_Latewarp_AuthorVersion_0.pdf) (HPG 2020)
- Patents [US 7,693,218](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/7693218) and [US 8,254,439](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/8254439)

## Vendors

- NVIDIA: [DLSS 4](https://research.nvidia.com/labs/adlr/DLSS4/), [multi frame generation](https://www.nvidia.com/en-us/geforce/news/dlss4-multi-frame-generation-ai-innovations/)
- AMD: [FSR 3 frame interpolation](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/frame-interpolation/), [optical flow](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/optical-flow/), [AFMF 2.1](https://www.igorslab.de/en/amd-expands-afmf-2-1-with-fast-motion-response-finally-an-answer-to-fast-game-scenes/)
- Intel: [XeSS frame generation guide](https://intel.com/content/www/us/en/developer/articles/technical/xess-fg-developer-guide.html)
- Qualcomm: [`QCOM_motion_estimation`](https://registry.khronos.org/OpenGL/extensions/QCOM/QCOM_motion_estimation.txt) ([as of one revision](https://skia.googlesource.com/external/github.com/KhronosGroup/OpenGL-Registry/+/d6b528643f82f668bea08b8a347e962ff6614fed/extensions/QCOM/QCOM_motion_estimation.txt)), [`QCOM_frame_extrapolation`](https://registry.khronos.org/OpenGL/extensions/QCOM/QCOM_frame_extrapolation.txt), [`VK_QCOM_image_processing`](https://docs.vulkan.org/features/latest/features/proposals/VK_QCOM_image_processing.html), [block matching in Vulkan](https://www.qualcomm.com/developer/blog/2024/02/high-order-filtering-and-block-matching-new-image-processing-extension-vulkan-optimizes)
- Meta: [Asynchronous Timewarp](https://developers.meta.com/vr/blog/asynchronous-timewarp-examined/), [ASW 2.0](https://www.meta.com/blog/introducing-asw-2-point-0-better-accuracy-lower-latency/)

## Other tools and Android documentation

- [MVTools and SVP](https://www.svp-team.com/wiki/Plugins:_MVTools2), [FFmpeg `minterpolate`](https://ayosec.github.io/ffmpeg-filters-docs/7.0/Filters/Video/minterpolate.html)
- [Frame pacing](https://developer.android.com/games/sdk/frame-pacing), [`requestUnbufferedDispatch`](https://developer.android.com/reference/android/view/View#requestUnbufferedDispatch(int)), [Performance Hint API](https://developer.android.com/games/optimize/adpf/performance-hint-api), [Magisk module guide](https://topjohnwu.github.io/Magisk/guides.html)

Special thanks to all the developers and researchers involved in these projects.
