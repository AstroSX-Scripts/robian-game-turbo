# Frame generation: research and proposals (2026-12-22)

## الخلاصة بالعربي

**وش لقيت بكودنا**

- **الاختفاء والظهور:** السبب واضح بالكود. إذا تغير لون البكسل أسرع من حد معين، المحرك يعرض أقرب فريم حقيقي بدل ما يمزج. فالتلاشي يطلع قفزة. ولو الشاشة كلها تتلاشى بسرعة، نفس الشي يصير للشاشة كاملة.
- **الخطوط الكثيرة:** المحرك يحفظ أفضل تطابق فقط، وما يدري إذا فيه تطابق ثاني بنفس الجودة. فيختار غلط وهو واثق.
- **المربعات العشوائية:** المربع الصغير يختفي ف المستويات المصغرة. مربع 32 بكسل ينلقط لين حوالي 18 بكسل حركة بالفريم، وبعدها يضيع.
- **ارتفاع ms:** تصحيح: أثقل مرحلة هي البحث عن الحركة، مو التركيب. قياس الجوال (16 ديسمبر، 1920x864): البحث حوالي 18ms والتركيب حوالي 2ms. عداد الـ GPU ما يحسب أغلب شغل الـ compute، فأرقامه الصغيرة تخدع.
- **التأخير:** يزيد مع المضاعف. لعبة 30 فريم: x2 يأخر حوالي 17ms، و x4 حوالي 25ms.

**تصحيح لكلامي السابق عن `main`**

قلت إن سقف 1.3 ميجابكسل هو المشتبه الأول. السقف موجود ف `main` فعلا، لكنه يأثر بس لما اللعبة ترسم فوق 1.3 ميجابكسل. اللعبة الي باللوق كانت ترسم 1266x576، يعني تحت السقف أصلا. فيها الفرق سببه شي ثاني. عندي مشتبهين، وما تأكد ولا واحد على الجوال:

- الإعدادات: إجباري، x16، بدون سقف.
- البحث الأوسع ف `dev` (22 بدل 8): حسابات البحث أكثر بحوالي 39% على دقة هذي اللعبة.

**أول 4 خطوات أقترحها**

1. مشاهد اختبار للخطوط والتلاشي، وقياس على الجوال.
2. مزج بدل القفزة ف التلاشي.
3. مسار سريع للتركيب ف البكسلات السهلة.
4. كشف التطابق الملتبس للخطوط، وبحث ثاني للمربعات الضايعة.

**التنفيذ:** التلاشي انحل ف اختبار الكمبيوتر (commit `7cd9298`)، وما تجرب على الجوال. الخطوط لسا (شوف 5.2). ما بنيت التطبيق.

---

## 1. How to read this

| Label | Meaning |
|---|---|
| Code | read in this repository |
| Log | read in `fg.log` (2026-12-16) or `full.log` (2026-12-12) |
| Page | read on the cited page |
| Snippet | search result or page summary only; check before relying on it |
| Estimate | arithmetic or reasoning from the code, not measured |
| Unknown | needs a test |

Nothing was built or run for this document. PSNR figures come from
`shared/native/engine/FrameGenV2/README.md` (host, llvmpipe), not from a phone.

This extends, and does not repeat, `docs/framegen-complex-motion-plan.md`
(causes, phases, test plan) and `FrameGenV2/RESEARCH-camera-turn.md`. The other
`docs/framegen-*.md` files describe the older engine; their timings do not apply.
LSFG-based projects are not evaluated: `AGENTS.md` bans them.

## 2. Our pipeline (Code)

**Once per pair of real frames:** half-resolution luma pyramid (up to 5 levels)
-> 8x8 SAD search both ways, coarse to fine -> 3x3 vector median -> camera
homography -> scene cut and dominant motion -> occlusion fill -> static tiles.

**Once per generated frame:** clear -> splat -> resolve -> classify 16x16 tiles
(still, uniform, complex) -> decide per 4x4 -> compose every pixel.

| Item from the complex-motion plan | State |
|---|---|
| Local hold, confidence-aware median, edge candidate, one-sided pixels | done, on |
| Phase from display time (`realt`) | done, off |
| Hardware motion vectors as search start | done, optional |
| Colour or census matching, temporal predictors, finer blocks, two hypotheses, curved paths, dense refinement | not done |

## 3. Compared with `main`

`main` is the merge base (`5dee62a`); every engine difference is on `dev`.

| Change on `dev` | Effect | Can be turned off |
|---|---|---|
| 1.3 MP limit on generated frames removed (`00797b9`) | up to about 2x the pixels at 2376x1080; **no effect** when the game's window is below 1.3 MP | resolution slider; about 70% matches `main` at 2376x1080 |
| Top-level search radius 8 -> 22 | catches much larger motion; search arithmetic +11% at 2376x1080, **+39% at 1266x576** (Estimate, section 4) | no |
| Camera model | turns +1.4 to +3.3 dB; per generated frame about +23% on the host | `cammodel` |
| Local hold, median, edge candidate | +0.42 dB square line, +0.94 dB 20 random shapes | switches |
| Cross-fade, no motion, when the **game** runs above about 250 fps | cheaper, blurrier | no |
| Game first mode | pauses generation for 30 real frames to measure, again every 1800 | mode |
| Force generation | skips every load guard | setting |
| Hardware motion search | see section 6 | setting |

### Why `main` can feel smoother

1. **Settings (Log, likely).** The logged runs used Force, no output cap and up
   to x16. At 28.8 real fps the output was 461 fps on a 120 Hz screen: about
   three of four presented frames could never be seen, yet the GPU drew them all.
   The app ids differ, so `main` and `dev` do not share settings.
2. **Full-resolution compose (Code).** Only for windows above 1.3 MP. The logged
   game used 1266x576 (0.73 MP), so this cannot explain that game.
3. **Wider search (Estimate).** The radius-22 window costs the same at any
   resolution, so it weighs most on low-resolution games like the logged one.
4. **Camera model per generated frame (host only).** Unknown on the phone.

**Fair test:** same game and place, x2, cap 120, Quality, Force and hardware
motion off; then `dev` at 100% and 70%.

## 4. Where the time goes

### Measured

- `main`'s source says each generated frame cost Minecraft about 15 ms at
  2376x1080 (30 fps at x1, 20 at x2, 6.6 at x8). That measurement is why the
  1.3 MP limit was added. (Code comment)
- At 2376x1080, 20 real fps and x16, the presenter was busy 35 to 43 ms per real
  frame for 15 generated ones: about 2.3 to 2.9 ms of wall time each. Of the
  total, 28 to 33 ms was waiting in swap. (Log) This is probably the app's own
  test scene: it ran at exactly 50.0 ms per frame.
- These two are **not comparable**: the first is what a heavy game lost, the
  second is presenter time in a light scene. The cost to a heavy game today is
  **Unknown**.
- "analyze 0.04" and "per generated 0.27" in the logs are **not** real costs. The
  device test README says single passes are below what this GPU can time.

### Counted from the shaders (Estimate, 2376x1080)

| Pass | Runs | Texture reads | SAD differences |
|---|---|---|---|
| Search, level 0 | once per pair | about 13 million | about 71 million |
| Search, all refining levels | once per pair | about 18 million | about 95 million |
| Search, top level, radius 22 | once per pair | about 0.3 million | about 13 million (radius 8: 2) |
| Decide, all tiles complex | per generated frame | up to 12 million | - |
| Compose, still pixels | per generated frame | 3 per pixel, 8 million | - |
| Compose, uniform motion | per generated frame | 13 per pixel, 33 million | - |
| Compose, complex motion | per generated frame | 18 to 26 per pixel, 46 to 67 million | - |

At 1266x576 the refining levels drop to about 27 million differences, but the top
level stays at 13 million: a third of the search.

**Corrected by an old phone run** (2026-12-16, 1920x864, each pass timed alone
with `glFinish`): flow search 19.5 ms, compose 3.4 ms, trivial passes about
1.6 ms, which is the cost of the finish itself. So search is about 18 ms and
compose about 2 ms, in a run with gaps that lets the GPU clock drop. GPU timer
queries in the same run gave 0.15 ms for the whole analysis: they miss most
compute work on this driver, so "GPU time left to the game" in the device tests
is wrong too. Per-pass costs need `FGTEST_CPU_TIMES=1`. The reading below, from
counting texture reads, is superseded.

**Phone, 2026-12-22** (Adreno 750, 1266x576, x2, `pan`, variants interleaved,
p50, median of 3 rounds, about 1.4 ms of `glFinish` included in each stage).
Analysis per real frame:

| Engine | Analysis |
|---|---|
| start of the day | 15.1 ms |
| camera equations solved and summed by the whole group | 11.0 ms |
| search on packed 2x2 lumas | 8.9 to 9.2 ms |

At the start, the camera model took 4.7 ms, the finest search level 2.9, the top
level 2.4 and fades 0.8 (each found by running the pass twice or switching it
off). `GL_QCOM_motion_estimation` was no faster than the shader search, and the
driver does not offer `GL_QCOM_image_processing`.

Tried and dropped: not drawing the previous pyramid again when the pair has no
fade (triangle moved off screen). It saved 0.25 ms, inside the noise between
rounds, of the 0.8 ms fades cost.

**Reading it:** compose has the most texture reads and repeats for every generated
frame, so it probably leads from x3 up. At x2 the search may come close, because
its shared-memory arithmetic is large. `main`'s comment calls the per-pixel pass
the bulk of the cost, but it predates the camera model and radius 22.

**How to settle it without per-pass timers:** measure the game's whole frame time
at x2, x3 and x4 with the rest fixed. The slope is the cost per generated frame;
the rest is analysis plus fixed cost.

## 5. The problem scenes

The tests already have `square line` (also fast and on a flat background),
`small fast object`, `random shapes 20` and `random shapes 40 fast`. There is
**no** scene with many lines and **none** with a fade.

### 5.1 Fade, appear, disappear

**Cause (Code).** Matching assumes brightness stays the same. When it changes:

- *One object.* In `kCompose`, if the best match differs by more than
  `kUnexplained` (0.06 over two samples, about 8 of 255 each), the pixel takes the
  nearer real frame. `kDecide` does the same above `kOcclusionError`. The fade
  becomes a jump in the middle of the interval. Example: contrast 128 fading over
  half a second at 30 fps changes 8.5 per frame, enough to trigger it.
- *Whole screen.* `kStats` flags a scene cut when half of the blocks cost more
  than 6 of 255. Mid grey to black in under about 0.7 s at 30 fps can cross that.
  - Cost 6 to 12: the camera fit still accepts the blocks (its limit is 12), so
    a still scene counts as a trusted camera and the hold is skipped. Pixels then
    jump one by one, as above.
  - Cost above 12: the camera is not trusted and the whole frame repeats the
    nearer real frame.
  - Either way the viewer sees a jump, not a fade.

**Fixes**

1. Tell "revealed area" from "changed colour". Blend by `t` only when forward and
   backward motion **agree**, read from the median flow before the occlusion
   fill. When they disagree, keep one side as now. "No motion matches best" is not
   enough: that is also true of background just uncovered by a moving square, and
   blending there would leave a ghost. `square line` and `square line flat bg`
   catch that mistake. AFMF 2.1 likewise offers a blended frame
   besides a repeated one.
2. Fit one gain and offset for the whole frame from the 256 sampled blocks,
   apply them before the cut test, and let compose fade them with `t`.
3. Mean-removed SAD: subtract each block's mean. DIS does this against lighting
   changes. Use it only for blocks that failed, because it loses flat areas.
4. Census matching: more robust, more reads. Only if 1 to 3 are not enough.

### 5.2 Many lines and repeated patterns

**Cause (Code).** Along a line, or one period of a pattern away, many positions
match equally well. We store only the lowest cost, so a chance match gets full
confidence and full priority in the splat. Two more weaknesses: luma is
half-resolution, so 1 to 2 pixel lines lose contrast, and the final check uses
only 2 or 3 samples.

**Measured on the host after this was written** (softpipe, moving 2 px lines):

- The vectors are wrong by a whole line spacing. With 9 px motion and 24 px
  spacing the search returns +15 px instead of -9 px. The choice is made at the
  coarse levels, where thin lines blur, and is carried down. Lower confidence at
  level 0 alone would not fix this.
- The "pixel did not change" shortcut in `kCompose` and the zero-motion bias in
  `kDecide` also erase lines: at phase `t` a line sits where both real frames are
  dark. Removing both raised the 10 px scene by 3.3 dB and lowered `object over
  still lines` by 1.6 dB, so it needs a per-tile test before it can ship.
- Not fixed yet.

**Fixes**

1. **Ambiguity test.** The costs are already in shared memory. Find the lowest cost
   at least 2 pixels away from the winner, candidates included:

   ```
   ambiguous = second - best < kMargin + kRatio * best
   ```

   If ambiguous, prefer the prediction (parent, temporal or camera) and lower the
   confidence. No new texture reads. Level 0 only sees 3 pixels each way (6 on
   screen), and wider line spacing is confused at coarser levels, so the test
   must run at **every** level and pass its flag down.
2. **Direction.** Equal costs along one direction mean a line: keep the component
   across it, take the other from neighbours.
3. **Fallback.** A block that stays ambiguous and disagrees with its neighbours is
   cross-faded. A soft line looks better than a torn one.

Patents on TV frame-rate conversion describe the same failure on thin lines and
periodic structures (Snippet,
[US 7,693,218](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/7693218),
[US 8,254,439](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/8254439)).

### 5.3 Squares moving randomly

**Cause (Code, reach is an Estimate).** An object is only findable at pyramid
levels where it still fills a block. Below the top, each level corrects by at
most 3 pixels.

| Object size | Visible from | Reach around the predicted motion |
|---|---|---|
| 64 px | level 2 | about 42 px per frame |
| 32 px | level 1 | about 18 px |
| 16 px | level 0 | about 6 px |

Beyond that the block gets the background's motion. Also, splat priority is
match confidence, not depth, so when two objects cross the wrong one can win.

**Fixes**

1. **Second search for failed blocks.** Blocks whose cost stays above the
   threshold get a radius 8 to 12 search at level 1. Few blocks fail in normal
   frames, so an indirect dispatch keeps it cheap. AMD's optical flow uses an
   8 pixel radius at *every* level.
2. **Vector from the previous pair** as an extra candidate, scaled by the ratio of
   the two frame times because game fps varies. Once found, an object stays
   found. This is the core of 3DRS.
3. **Neighbours at the same level** (3DRS, EPZS): two checkerboard passes instead
   of a serial scan, so it stays parallel. Spreads a good vector over an object.
4. **Two vectors per block** at motion edges, chosen per 4x4.
5. **Splat order.** On overlap prefer the vector that differs from the camera
   motion: moving objects are usually in front. Test it, it is a guess.

### 5.4 Square on a straight line

The simplest case, so it is the **gate**: no change may hurt it. What remains is
the halo at the leading and trailing edge, from 16-pixel cells and 4x4 decisions.
4x4 vectors at level 0, only around motion edges, are the direct fix.

**Measured after this was written** (host, softpipe): the flat-coloured square
is not tracked. Its inside matches any motion, the two directions then disagree,
and the occlusion fill gives it the background's zero motion, so it is drawn at
an old position with a ghost. In `square line fast` we score below a plain blend
(33.1 against 34.1 dB). A radius of 8 or 16 on the refining levels changed
nothing.

Tried, not applied yet: counting changed pixels more in the block match
(patch in `docs/framegen-moved-pixels.patch`, written before the gather reads, so
it needs porting). Weight 4, threshold 4, all scenes: `square line fast` +0.7 dB,
`two objects crossing` +1.1 dB, but `lines 24 px` -3 dB (already broken) and the
objects of `object over still lines` -2.7 dB. The falls of `square line flat bg`
(99 to 68.5 dB) and `many fading shapes` (52 to 50 dB) are above what can be
seen, so the gate should cap scores near 50 dB. Weight 6, threshold 6 took
`square line fast` to 35.35 dB (plain blend 34.07), but ran on four scenes only.
Still open.

### 5.5 Curved or accelerating motion

Vectors are straight, so a rotating square cuts the corner. Quadratic
interpolation uses acceleration from four frames, one of them in the future,
which would add a full frame of delay. With the previous pair instead:

```
a = v(now) - v(previous)
position(t) = x0 + v * t + 0.5 * a * t * (t - 1)
```

This passes through both real frames and adds no delay. Use it only where the
previous vector is confident, scale it by the frame-time ratio, and limit `a`. Needs 5.3 fix 2 first.

## 6. What others do

### NVIDIA

- DLSS 3 used optical flow hardware; DLSS 4 uses a network instead and paces
  frames in the display hardware. (Snippet,
  [NVIDIA](https://www.nvidia.com/en-us/geforce/news/dlss4-multi-frame-generation-ai-innovations/))
- The network has a large part that runs once per pair and a small part per
  generated frame: about 1 ms per 4K frame on an RTX 5090. (Page,
  [DLSS 4](https://research.nvidia.com/labs/adlr/DLSS4))
- **Lesson:** move work out of the per-frame part. Our heaviest pass is there.

### AMD

- FSR 3 uses the game's motion vectors and depth, two disocclusion masks (one per
  real frame), and an inpainting pyramid for holes. (Snippet,
  [GPUOpen](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/frame-interpolation/))
- FidelityFX Optical Flow: 8x8 blocks, SAD on luma, seven levels, radius 8 at each
  level; scene cuts from **histograms in 9 screen areas**, not from match cost.
  (Snippet, [GPUOpen](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/optical-flow/))
- AFMF 2 works on the final image like us. It offers a performance mode, and 2.1
  repeats or blends on fast motion instead of stopping. (Snippet,
  [igor'sLAB](https://www.igorslab.de/en/amd-expands-afmf-2-1-with-fast-motion-response-finally-an-answer-to-fast-game-scenes/))
- **Lesson:** the search is the same family as ours. Radius per level, blended
  fallback and a separate cut detector are what we lack.

### Intel

XeSS-FG also needs motion vectors and depth. It refuses to run without its
latency limiter (XeLL) and recommends a 60 fps base, 40 minimum. (Page,
[guide](https://intel.com/content/www/us/en/developer/articles/technical/xess-fg-developer-guide.html))
**Lesson:** latency control is part of frame generation, not an extra.

### Qualcomm

| Feature | Facts | For us |
|---|---|---|
| [`GL_QCOM_motion_estimation`](https://registry.khronos.org/OpenGL/extensions/QCOM/QCOM_motion_estimation.txt) (Page) | one vector per block; no quality promise | in use as an option; 8x8 blocks here (Log). One logged centre vector was (0, -636) px on a 540 px high image, so check the vectors before trusting them |
| [`GL_QCOM_frame_extrapolation`](https://registry.khronos.org/OpenGL/extensions/QCOM/QCOM_frame_extrapolation.txt) (Page) | predicts a frame after the newest one; all three textures need equal size and format | failed with `0x502` here and was removed; cause Unknown |
| [`VK_QCOM_image_processing`](https://docs.vulkan.org/features/latest/features/proposals/VK_QCOM_image_processing.html) (Page) | block SAD in hardware | Vulkan only |
| Adreno Frame Motion Engine 2 (Snippet) | interpolation and extrapolation from the game's vectors and depth | needs the game's cooperation |

### Research, including Chinese groups

| Work | Needs | Measured | For us |
|---|---|---|---|
| [Mob-FGSR](https://mob-fgsr.github.io), Zhejiang University and OPPO (Page) | colour, depth, vectors | 8 Gen 3 demo: about 22 -> 50 fps with two generated frames | no neural network and it splats like us; ordering needs depth |
| [GFFE](https://arxiv.org/abs/2406.18551), UCSB and Intel (Page) | colour, depth, vectors, camera | 6.62 ms, 1080p, RTX 4070 Ti Super | keeps a background layer for revealed areas; too heavy |
| [ANVIL](https://arxiv.org/html/2603.26835v3) (Page) | video and codec vectors | 8 Gen 3, 1080p: network 12.8 ms, full path 28.4 ms, slower when hot | cheap vectors first, small network after |
| RIFE, same paper (Page) | colour | 14.7 ms with 360p flow, 8 Gen 3 NPU | too slow |
| [DIS](https://arxiv.org/abs/1603.03590) (Page) | luma | 300 to 600 Hz on one desktop CPU core at 1024x436, without preprocessing | independent patches suit a GPU; candidate for refinement |
| [Quadratic interpolation](https://arxiv.org/abs/1911.00627) (Snippet) | four frames | desktop | section 5.5 |
| [Multi-level 3DRS](https://jeit.ac.cn/cn/article/doi/10.3724/SP.J.1146.2012.00507), Chinese journal (Snippet) | luma | not read | supports adding recursive candidates to a pyramid |

No published per-pass times on phones from Tencent, NetEase or Qualcomm turned
up. Articles on phone "independent graphics" chips describe block matching on the
finished image, and report more touch delay in some modes (Snippet).

### Open source

- [ZeroFG](https://github.com/ZeroFGLabs/ZeroFG) 1.3 (its notes and
  motion search read 2026-12-25): closest to us. Vulkan, phones, camera search, then a gradient search of 8x8
  patches from coarse to fine at half resolution, HUD kept out of the search,
  no runtime network. The author reports it ahead of LSFG 3.1 on 13 clips, by
  0.1 to 1 dB. Apache 2.0 or GPL 2+. We already have the same ideas for the
  camera, the HUD, blending by phase and scene cuts. Its new one, the
  neighbours' motions as starts, is in the trials of 2026-12-24. Its engine was
  not run here, so there is no side-by-side figure yet.
- [MVTools](https://www.svp-team.com/wiki/Plugins:_MVTools2) and SVP (Snippet):
  mask bad areas by match cost and blend the source frames there.
- [FFmpeg `minterpolate`](https://ayosec.github.io/ffmpeg-filters-docs/7.0/Filters/Video/minterpolate.html)
  (Snippet): EPZS search and overlapped blocks. A readable reference on the CPU.
- 3DRS on GPUs exists in research
  ([2008](https://www.semanticscholar.org/paper/3D-Recursive-Search-Block-Matching-on-Graphics-Unit-Zhao-Heijden/ad5a1324149324272189f8e22218af1856bcd13c),
  [OpenCL 2018](https://link.springer.com/article/10.1007/s11042-018-6532-1)) (Snippet).

**The common gap:** the best results use the game's depth and vectors. We only
see the finished image, so AFMF and ZeroFG are the fair comparisons.

## 7. Faster computation

### What this phone offers

Names found in the driver files; only a query at run time proves support.

| Feature | OpenGL ES | Vulkan |
|---|---|---|
| Subgroup operations | not found | found |
| 8/16-bit storage, float16, int8 | not found | found |
| Integer dot product | not found | found |
| Cooperative matrix | not found | not found |
| Hardware block matching | motion estimation | image processing |

**On matrix acceleration:** Strassen, Winograd and cooperative matrices speed up
neural networks. We have none. Our matrix work is one small camera solve per pair
and one rotation per pixel, and only the second is worth improving.

### Proposals

1. **Smaller top window when it is not needed.** Radius 22 was added for fast
   turns. Use radius 8 while the last pair moved little, 22 otherwise. Up to 28%
   less search arithmetic at 1266x576. Risk: the first frame of a sudden turn.
2. **Fast path in compose.** Today every moving pixel tests its own vector, a
   neighbour's and no motion. `kDecide` can mark blocks whose neighbours agree and
   whose match is clearly good; those pixels only warp. Reads drop from 13-26 to
   about 4. The no-motion test protects HUD text, so set the mark only where no
   sample in the block looks still.
3. **`textureGather` in the search.** It is in GLES 3.1 and returns four luma
   values per read, so the level 0 reads could fall towards a quarter. Same
   result, no quality risk.
4. **Rotation in the vertex shader.** `R * (x, y, 1)` is linear across the
   screen. Interpolate the two vectors and keep only the division per pixel: two
   matrix products fewer, equal up to rounding.
5. **Stop early.** If a candidate already matches almost perfectly, skip the 49
   positions. Gains depend on how the GPU handles uneven groups: Unknown.
6. **Flow scale setting.** Search at a lower resolution than half. Saves
   analysis only, and small objects get worse (5.3), so it comes late.
7. **Lower-rate shading** (`GL_QCOM_shading_rate`). For this pass it blurs just
   like the resolution slider. Only useful for still or flat tiles.
8. **Vulkan port of the search.** Opens subgroups, small integers and hardware
   SAD. Large work, plus sharing images between the two APIs.

## 8. Latency and frame time

**Built-in hold (Code).** The newest real frame is shown last in its batch, so it
waits `(N - 1) / N` of the game's frame time:

| Game | x2 | x3 | x4 |
|---|---|---|---|
| 30 fps | 16.7 ms | 22.2 ms | 25 ms |
| 60 fps | 8.3 ms | 11.1 ms | 12.5 ms |

A higher multiplier is smoother but later. Analysis and queueing come on top.

**What can be reduced**

1. **Cap output at the screen's rate.** This is the default; the logs had it off.
   Costs nothing.
2. **Limit the game before it renders.** With a real-frame cap, `Pacer::wait()`
   runs just before the swap, so a finished frame sits still. Waiting at the start
   of the next frame gives fresher input. Same idea as Reflex and XeLL.
3. **Shallower queue.** Swap waits of 28 to 33 ms per real frame show frames
   piling up, but that was x16 with no cap. Retest with the default cap first; the
   problem may be gone. If not, allow about one refresh of finished frames.
4. **Test `realt` on the phone.** It gives each generated frame the content of its
   real display time. It should reduce judder at uneven frame rates.
5. **Waiting for the game's frame on the GPU** instead of the CPU. Tried and taken
   out: a wait on the GPU holds every later pass and swap of the presenter behind it.
6. **Extrapolation as an experiment.** Shows the real frame at once and guesses
   the next one. Without depth, revealed edges and sudden turns look wrong. Only
   as an optional low-latency mode.

7. **Frame warp with fresh input**, as in Reflex 2. Built, then removed. It
   learned the camera's speed from the touches and moved every frame to the
   finger. That is exact only for a camera that turns where it stands. One that
   circles a character or an object moves near and far things apart, which takes
   depth the image does not have: in the black hole scene the turn was not found
   and the hole was bent, in GTA V there was no gain and more distortion.

## 9. Proposed order

Each step needs approval and gets its own commit.

| # | Step | Fixes | Effort | Risk |
|---|---|---|---|---|
| 1 | Test scenes: lines, grid, object fade, screen fade; phone baseline at x2, x3, x4; fair `main` / `dev` test, plus `dev` with radius 8 | measuring | small | none |
| 2 | Blend instead of jump on fades (5.1 fix 1), then global gain (fix 2) | appear, disappear | small | ghosting at edges |
| 3 | Top window by need, compose fast path, `textureGather`, rotation in the vertex shader | ms | small to medium | HUD, covered by tests |
| 4 | Ambiguity test and fallback | lines | small to medium | softer patterns |
| 5 | Second search for failed blocks, previous vector as candidate | random squares | medium | chance matches |
| 6 | Wait before rendering, shallower queue, `realt` trial | latency, judder | medium | lower fps if too tight |
| 7 | Neighbour passes, two vectors, 4x4 edges | halo, crossings | large | cost |
| 8 | Curved paths | rotation | medium | overshoot |
| 9 | Vulkan search, small network on the NPU | research | very large | unclear gain |

**Accept a step only if**

- `square line` loses at most 0.1 dB in a paired run and the square's centre is
  within 0.25 px (gate from the complex-motion plan);
- no other scene loses more than run-to-run noise (about 0.3 dB unpaired);
- the target scene clearly improves;
- the game's real fps on the phone does not drop.

**Not recommended:** full RIFE-type networks, cooperative matrices, or anything above the screen's refresh rate.

## 10. Open questions

- What does a generated frame cost a heavy game today at full resolution?
- Is `dev` still less smooth than `main` with equal settings?
- Why did the Qualcomm extrapolation call fail, and are the hardware vectors
  usable?
- How often do real games trigger the fade and ambiguity cases?

**Sources that could not be read:** the Mob-FGSR paper (too large), the real-time
3DRS, confidence-based and Chinese 3DRS papers (blocked), and the US 7,693,218
text (scanned). Their rows rest on summaries. Two other Android projects from the
search returned 404 and were left out.

## 2026-12-23: generated frames without motion (two game clips, 10 to 25 fps)

- The recordings change once per real frame. Cause 1, measured on real pairs
  from the clips: from 30% unmatched blocks on, the engine showed the nearer
  real frame (these pairs have 20 to 35%), and unmatched pixels switched
  frames at t = 0.5. Fixed: 3b7e13f, dd636c3.
- Cause 2, from the Android 15 sources and a simulation, not measured on the
  phone: a burst with swap interval 0 loses all but the first few frames and
  the last. Fixed: one frame per refresh at a constant delay (`Playout`). The
  log line `playout` (on time, late, never shown) confirms or refutes it.

## 2026-12-24: trials for response and quality (Adreno 750)

Quality is PSNR at 960x544 over the 24 moving scenes of the device tests, on
streams of four frames whose motion is steady, changes speed or turns back.
Runs repeat to the last digit, so small differences are real, but only for
these scenes. Scores above 50 dB count as 50. Nothing here was tried in a game.

| Trial | Result | Kept |
|---|---|---|
| Camera of the pair before must match twice as well as no motion | a 30 degree turn back: 17.7 to 22.3 dB, 15.6 to 17.0 at 1920x1088; steady motion within 0.1 dB | yes |
| Search without the camera of the pair before | steady 30 degree turn at 1920x1088: 21.1 to 17.0 dB | no |
| Motion of the pair before as one more start | +0.03 dB, objects +0.1; crossing objects +0.8 | no, too little |
| The same with a radius of 5 on the refining levels | +0.09 dB, objects +0.55, fast pan -0.26, for 2.5 times the positions | no |
| Six more neighbours of the coarser level as starts (from ZeroFG) | many fast shapes +0.1 to +0.6 dB at all six sizes tried; mean of all 24 scenes at 960x544 +0.05, objects +0.2; single scenes from -0.5 (object in a fast pan) to +2.5 dB (object at the edge in a turn), at 960x544 only. With the game's depth +0.03 dB, no scene worse by more than 0.07. A game that fills the GPU loses 0.1 ms more a frame (5.2 to 5.3 at x2, two runs each) | yes |
| Changed pixels count 3 to 16 times in the match (5.4) | fast square on a line up to +1.8 dB, objects in a pan down to -7, under grain -13 | no |
| Guessing ahead of the newest frame, by half a frame time | 27.5 dB against 33.7 in between and 21.2 for holding the frame; see below | yes, as an experimental switch that is off by default |
| `glExtrapolateTex2DQCOM` | no error, but the output is black, untouched or wrong | no |
| `Playout`: percentile 50 to 95, lead 1, two refreshes ahead, lower start | at most 3 ms less delay in the simulation, each for repeated or late pictures | no |
| `APerformanceHint` session for a thread with 6 ms of work at 30 and 60 Hz | the work was not done sooner (6.6 to 7.5 ms, same or later) | no |
| A frame counts as late only when its refresh has passed or no in-between frame fits (display at 60 Hz, 120 asked for, uneven game) | at 36 fps: 20.8 to 35.6 game frames a second used, 96 to 71 ms behind the game; at 45 fps: 23 to 43.6, 84 to 68 ms; a 30 fps game that fills the GPU, x4: 28 to 29.5, 109-126 to 106-109 ms (three runs each). At 120 Hz only simulated: nothing lost before or after with a light load, within 3 ms at x2 when the GPU is full | yes |
| Touches without batching (`requestUnbufferedDispatch`), injected swipes in a test app | age of the newest touch on arrival 6.4 to 1.6 ms (median), 61 to 84 events a swipe; not finger to screen, and Android's smoothing of touches may be lost | yes, with Low latency; see below |
| A patched game's window asks for the display's fastest mode as well | the system took the request and still ran 60 Hz in part of the runs. No run without the request to compare with, and a video played in a small window above | no, not shown to help |
| `LowLatency` beside the generator at x5, a game that fills the GPU | input to finished frame 153 to 72 ms, frame rate +2%; -5% with uneven CPU times | already there |

**Guessing ahead.** In the simulation a 30 fps game is shown about 76 to 100 ms
late: one frame time, the game's own GPU time and about two refreshes. Only
guessing removes part of the frame time: 8 ms for a quarter of a frame at 30
fps, 17 ms for half (arithmetic, not measured).

| Scene | A quarter ahead | Half ahead |
|---|---|---|
| Pan with an object and a HUD: guess, in between, hold | 37.7, 38.6, 26.0 dB | 34.3, 37.4, 22.5 dB |
| Turn of 6 degrees: guess, in between, hold | 31.1, 33.6, 19.3 dB | 27.0, 33.2, 16.9 dB |

What is wrong with it: a camera that stops is shown past its stop and snaps
back, and an object over a still background is not moved ahead at all by the
passes as they are.

Built as `VIRTUAL_FRAMEGEN_AHEAD` (README, "Guessing ahead"). What the trials for
it showed:

- The final pass has to take the newest frame's colours only: mixing on past them
  gives 26.6 dB instead of 27.5.
- A pair after one without motion must not be guessed from. With every picture
  shown twice, as a 30 fps video in a 60 fps game is, the guess was 27.4 dB from
  the frame shown next, a jump back every second pair; now that frame is held.
- Counting the guessed time in refreshes let the picture step back on 1.2% of the
  refreshes of an uneven 22 fps game (simulation). Counted in the time between the
  game's frames it never does. Uneven games move a little less evenly than without
  guesses (simulation, RMS error of a step, in refreshes): 0.16 instead of 0.11 at
  30 fps with frame times 25% up or down, 0.35 instead of 0.23 at 60 fps with 40%.
- With a still camera it takes away most of what generation gives. A bar over a
  still picture, at 30 fps on 120 Hz, was at a new place in 50% of the pictures
  instead of 98%; on 60 Hz it moved at the game's own rate. So the engine guesses
  only while the camera moves (README, "Guessing ahead"). At 30 fps on 120 Hz the
  pictures that show the bar where the one before had it went from 30 to 48% to 1 to
  4%, as without the switch (4 runs before, 5 after).
- What tells a moving camera, tried on 9 clips of recorded games and 2 of the app's
  own test scene, 7 to 9 s each, through the engine's own passes: the dominant motion and the camera model were
  often near zero while a car drove or the player walked, and the share of tiles
  without motion called a black hole on a dark sky still while the camera circled
  it. Of the tiles with detail, mostly 25 to 50% stood still in motion (the app's own
  menu left out) and over 90% with a still camera. The limits come from these clips; they were taken from the screen,
  with generated and repeated pictures in them, and are no measure of how often a
  game switches.
- Reading the count back takes the presenter 0.2 ms a pair (median, `glMapBufferRange`
  after its fence); submitting a pair takes no longer than before.
- The whole engine under a small game, an `ImageReader` in place of the display,
  from the start of a game frame:

  | Game, display | Without | With | Sooner by (standard error) | Calculated |
  |---|---|---|---|---|
  | 30 fps, 60 Hz: to the refresh that would show it | 107 ms | 94 ms | 13 ms (3), 4 runs each | 17 ms |
  | 60 fps, 120 Hz: to the picture's arrival | 61 ms | 55 ms | 6 ms (3), 17 runs each | 8 ms |
  | 30 fps, 120 Hz | | | not told apart | 17 ms |

  Medians, with and without taking turns to go first. In the last row runs alike
  took 80 to 240 ms, with and without the switch: the phone was busy with other work,
  and in the slow runs the game's own frames were finished 20 to 55 ms after their
  present instead of 9. The display slept at 60 Hz, so 120 Hz was set by hand.
  That game's picture stands still behind its bar, so today it gets no guesses. With
  a picture that moves the pairs are planned as they were then, 88 to 96% of them
  with guesses, but it could not be measured again: the phone was in use, and runs
  alike took 85 to 250 ms. With minus without was -24 and -3 ms (4 and 5 runs each,
  standard errors 44 and 14) at 60 Hz and +54 ms (2 runs each) at 120.
- Tried for the objects that stay behind (README, "Known limits") and not taken over:
  where two motions match, take the one the newest frame shows moving there. Inside
  the objects of the pans it gives 1 to 2.9 dB, a turn of 6 degrees loses 0.5 dB, and
  small or flat objects still do not move.
- A guessed picture costs the GPU as much as an in-between one, and with the switch
  off a heavy game loses no more than before: both within the noise of 0.2 to 0.3 ms
  a frame (`contention.heavy_game_resolution`).

Not tried in a game or on a real display.

**Touches without batching.** The trial asked with each gesture's first touch,
which a game that reads an input queue (NativeActivity) never passes on. The app
therefore asks for the whole window (`requestUnbufferedDispatch(int)`, Android 11
and later), which covers both. That was not measured: the framework code of the
phone (Android 17) takes the same path for both. A request on the window's own
view is dropped as soon as the focus moves inside it (checked on the phone), so
its first view without children asks. The Magisk module does not do this yet.

Sources: [Android frame pacing](https://developer.android.com/games/sdk/frame-pacing),
[View.requestUnbufferedDispatch](https://developer.android.com/reference/android/view/View#requestUnbufferedDispatch(int)),
[Performance Hint API](https://developer.android.com/games/optimize/adpf/performance-hint-api),
[QCOM_frame_extrapolation](https://registry.khronos.org/OpenGL/extensions/QCOM/QCOM_frame_extrapolation.txt),
[GFFE](https://arxiv.org/abs/2406.18551), [Mob-FGSR](https://mob-fgsr.github.io),
[post-render warp with late input, HPG 2020](https://research.nvidia.com/sites/default/files/pubs/2020-07_Post-Render-Warp-with/HPG_2020_Latewarp_AuthorVersion_0.pdf)
(search summaries, not read in full).

## 2026-12-25: the motion search on the CPU (Snapdragon 8 Gen 3, Adreno 750)

A game that fills the GPU lost 7 of 30 frames a second to x2. Most of that is the
search for motion (README, "What it costs the game"), and the CPU has room next to
such a game. The same search in NEON costs the game a seventh of it (0.5 ms a game
frame instead of 3.6) and scores the same.

**What did not work, or not alone**

- The search on the thread that shows frames. It stopped that thread for 12 to 15 ms
  a game frame (6.5 to 9 of it the search, 2 to 3 the wait for the GPU to write the
  luma), and the presenter took in 24 of 41 game frames. Hence a thread of its own,
  and the next frame's copy while a pair is still on show.
- More threads. Medians a pair beside a busy game: 6.0 ms with one, 4.0 with two,
  3.6 with three, but the slowest tenth got slower with three (10.2 against 7.4 ms).
  Two it is. Their priority made no difference (nice -10, -4 and 0). Tied to the fast
  cores one thread kept its median and lost its worst cases (11.3 ms instead of 15.0
  at 97%); not taken over, since which cores a game wants is not ours to know.
- Another way to read the luma back. `glReadPixels` into a pixel buffer waits for the GPU
  inside the call on this driver. Buffers shared with the CPU do not, nor does the compute
  pass taken, which packs four pixels into a word. All cost the game the same, within
  0.4 ms a frame.
- The GPU's motion engine (`GL_QCOM_motion_estimation`). A heavy game loses as much to
  it as to the shaders' search: 26.1 fps against 25.9, and 28.2 with the CPU's.

**What it takes from a game's own threads.** Beside seven that work 14 of every 21 ms,
nothing: they keep their pace, and x2 runs at 27.0 fps instead of 22.4 with the GPU's
search. Beside ten at 18 ms, more than the phone has cores, 5% of their pace.

**A mistake to avoid.** For a while the presenter seemed to lose a third of its time in
the GPU timer, then in whatever GL call came next. It was proot, in which these trials
ran: see [`tests/device/README.md`](../tests/device/README.md), "Results". Times now come
from the same programs started through `adb shell`.

Not measured: a real game on the real display, and what the search takes from the battery.
It keeps two threads busy for 5 to 12 ms a game frame; the GPU saves 3.6 ms.
