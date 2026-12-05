# Help wanted

CellNative converts a PS3 game you own into native Android code (static recompilation, built on
[ps3recomp](https://github.com/sp00nznet/ps3recomp)) and runs it with a runtime that stands in for the PS3's
system software, graphics chip and sound. The first game is SSX (BLUS30849) on a Galaxy Z Fold8.

**Where it stands (December 2026):** SSX boots, plays its intro at a steady 30 fps, gets through the title
screen and into its main menu. The problems below are what is in the way.

## Test a game (no programming needed)

The most useful thing anyone can do. Convert a game you own, run it, and open a **Game test report** issue
with the log. A report of a crash at boot is as useful as a success. `docs/sending-a-log.md` says how.

## Open problems

Runtime changes live in `patches/0001-*.patch`, a diff against a pinned ps3recomp commit: check out
ps3recomp at the commit named in `tools/make_bundle.sh`, apply the patch, and work there.

### 1. Render targets in 16-bit two-channel formats (graphics)

SSX's main menu draws its brightness/glow chain into `G8B8` colour surfaces (pitch = width x 2) and samples
them back as `X16` textures with a mip chain, including sampling a surface while it is a render target.
`libs/video/rsx_draw_engine.c` maps every surface format it does not know to RGBA8 and then refuses the
feedback (`rejected colour feedback ... texture fmtB4 ... color10` in the log), so those draws are dropped.
Result: a green tint and flashing. Needed: a real two-channel surface format in the engine and backend, and
the X16 view of it in the fragment program path.

### 2. Many GPU round trips per frame (graphics, performance)

On the same screen the frame takes 125 ms, about 100 of it waiting on the GPU, with the driver nearly idle.
The suspicion is `vk_submit_and_wait` (readbacks of render targets to guest memory) several times per frame,
which is cheap on a desktop GPU and costs milliseconds each on a phone's. The `[RSX FPS]` log line now
prints `syncs=` per frame. Needed: batch or avoid the readbacks.

### 3. No sound (audio)

`cellAudioInit`, `cellAudioPortOpen` (8 channels) and `cellAudioPortStart` succeed and the mixing thread
runs, but nothing is heard. With CPU profile on, the log prints `[cellAudio] peak` and rate lines once a
second, which say whether the game mixes silence or the output loses the samples. Code:
`libs/audio/cellAudio.c`.

### 4. A game thread that never rests (CPU)

SSX's "DLC" thread uses a whole core from boot on, calling `cellFsOpendir`/`cellFsReaddir` in a loop. The
log counts `opendir` calls. Either a directory listing differs from what a real console returns, or a call
it waits on never reports completion. Code: `runtime/ppu/ppu_fs.cpp`.

### 5. Missing system functions

The log lists each `UNRESOLVED NID` a game imports. For SSX: `cellSearchInitialize` and one unidentified
function (NID `0xF80E31E5`) are still answered with a fake success. Identifying NIDs and writing honest
implementations (in `libs/`) is self-contained work.

### 6. Converter speed

A full convert of SSX compiles about 28,600 translated functions and takes around two hours on a 12-thread
laptop. Ideas: a compiler cache keyed by function content, smaller translation units, distributing the build.

## Smaller things

- A scheduling model for Qualcomm Oryon cores (the NDK's clang has none; `cortex-x4` stands in).
- Translating shaders at convert time instead of on first use.
- A render-resolution option for GPU-limited scenes.

## Ground rules

See `CONTRIBUTING.md`. In short: no game content of any kind in issues or pull requests; say how you tested
a change; keep the test scripts passing.
