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

SSX's main menu computes average brightness (auto exposure) by drawing into `G8B8` colour surfaces
(pitch = width x 2) and into each mip level of an `X16` texture in turn, sampling the level above.
`libs/video/rsx_draw_engine.c` maps every surface format it does not know to RGBA8 and has no notion of a
texture whose mip levels are separate render targets, so the chain reads stale data. The picture is close
to right without it, but exposure is not. Needed: a real two-channel surface format, the X16 view of it,
and render-to-mip. A graphics capture of this frame (see docs/sending-a-log.md) shows every pass.

(Fixed in 0.6.30, to be confirmed on a phone: the green tint on this screen was the colour-grading lookup,
a 32x32x32 volume texture, sampled as its first slice only. The Vulkan backend had no 3D textures.)

### 2. GPU wait per frame (graphics, performance)

Draw batching (on since 0.6.30) took SSX's menus from 67 waits a frame to about 3 and back to 30 fps.
The first event's load screen still spends 70 to 100 ms a frame waiting, in only 7 to 10 waits of about
10 ms each, for a frame of 48 draws. 0.6.31 adds a `[RSX wait]` log line naming the renderer function
behind each wait. Known costs: each batched draw is its own render pass with a full barrier (expensive on
a tile-based GPU), and render-target readbacks to guest memory flush. Code: `libs/video/rsx_vulkan_backend.c`.

### 3. No sound (audio)

`cellAudioInit`, `cellAudioPortOpen` (8 channels) and `cellAudioPortStart` succeed and the mixing thread
runs, but every block the game hands over is silence (`[audio-peak] ... 0.0000`, `[audio-ring]` all dots).
The game's own mixer thread ("EAAudioCore Dac") waits for one event per block on a queue it registers
with `cellAudioSetNotifyEventQueue`. 0.6.31 counts those events in the `[audio-ring]` line (taken,
refused because the queue is full, no queue), which separates "the game's thread never wakes" from "it
wakes and mixes nothing". Code: `libs/audio/cellAudio.c`, `runtime/syscalls/sys_event.c`.

### 4. SPU jobs run in the interpreter (CPU)

With CPU profile on, 40 to 55% of all samples in SSX are `spu_step`, `spu_lifted_lookup` and
`spu_interp_run_until`: the six SPU threads run EA's job kernel compiled, but the jobs it loads at run
time have no compiled form and are interpreted. 0.6.31 makes each interpreted step cheaper (remembered
misses) and prints `[spu-interp]` every 10 s: the local-store pages and entry points being interpreted.
Needed: find those job programs at convert time (they are data in the game's files, not SPU ELFs) and
lift them, registered as overlays. Code: `runtime/spu/spu_interp.c`, `runtime/spu/spu_channels.c`
(overlay registration), the SPU lifter in `tools/`.

### 4b. A game thread that never rests (CPU)

SSX's "DLC" thread uses a whole core from boot on. It opens `/dev_hdd0/game/<id>/USRDIR` once and then
calls `cellFsReaddir` without pause. 0.6.31 logs what the first calls return and slows a caller that keeps
asking after the end. Still unknown: why the game keeps asking (what a real console answers differently).
Code: `runtime/ppu/ppu_fs.cpp`.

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
