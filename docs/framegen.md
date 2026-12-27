# Frame generation

## How it works
*Robian Game Turbo* finds the motion between two frames of the game and draws the frames in between. It only sees the finished picture, so it works with any game. When SceneCapture is on, it also uses the game's depth and keeps the HUD still.

How each step works, with its measurements, is in the [engine's README](../engine/framegen/README.md).

## What was tried and kept
- **Camera turns**: a camera model and a wider search, much better on fast turns.
- **Search on the CPU**: on 64-bit ARM it costs a heavy game far less than the search on the GPU, with the same quality.
- **Fades**: fades and things that appear are blended instead of jumping. Tested on the computer, not yet on a phone.
- **Hardware motion search**: a switch for Adreno 7xx, off by default. In fast motion our own search is better.
- **Guessing ahead**: an experimental switch, off by default. It answers sooner and looks worse.

## Known limits
- **Thin repeated lines**: can tear, many places match equally well.
- **Small fast objects**: can lose their shape or stay behind.
- **Curved motion**: frames in between move in straight lines.
- **Edges**: without the game's depth, small halos can appear where objects cover each other.

## Tried and failed
Do not repeat these without a new reason. All of them were built or measured.

### Quality
- **Changed pixels count more in the match**: fast objects gained up to 1.8 dB, objects in a pan lost 7 and grainy pictures 13.
- **Motion of the pair before as one more start**: almost no gain.
- **A wider radius on the refining levels**: almost no gain for 2.5 times the work.
- **Search without the camera of the pair before**: a steady 30 degree turn fell from 21 to 17 dB.
- **Letting the flow win ties over the camera model**: turns lost up to 1.9 dB.
- **Camera fit on rays (Kabsch with polar decomposition)**: it found no matching points.

### Speed
- **Waiting for the game's frame on the GPU**: it holds every later pass and swap of the presenter.
- **Search on the thread that shows frames**: it stopped that thread for 12 to 15 ms a game frame.
- **Three search threads**: the slowest frames became slower.
- **The GPU's motion engine to save time**: a heavy game loses as much to it as to the shaders.
- **`APerformanceHint` for the search thread**: the work was not done sooner.
- **Reusing the previous pyramid without a fade**: 0.25 ms, inside the noise.

### Frame delivery
- **A zero render lead**: every frame was rejected as expired, and nothing generated was shown.
- **Polling in sleeps for a free output**: it held up the captures behind it.
- **GPU readbacks on every pair for diagnostics**: they waited for all earlier GPU work.
- **A burst with swap interval 0**: by Android's sources and a simulation, only the first few and the last frames are shown.

### Latency
- **Qualcomm frame extrapolation**: no error, but the output was black or wrong.
- **Frame warp with touch input**: right only for a camera that turns where it stands. In GTA V it added distortion.
- **Other delay settings in the playout**: at most 3 ms sooner, for repeated or late pictures.

### Measuring
- **Timing under proot**: the presenter seemed to lose a third of its time. Run timings through `adb shell`.

## Research
The papers and documentation read are listed in [THIRD_PARTY.md](THIRD_PARTY.md#research).
