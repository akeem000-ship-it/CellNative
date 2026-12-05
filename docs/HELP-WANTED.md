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

Draw batching (0.6.30) took SSX's menus from 67 waits a frame to about 3. What remained, by the
`[RSX wait]` log line: on the first event's load screen, 3 waits of 25 ms each where the game samples its
depth buffer as an A8R8G8B8 texture (the engine read it back through guest memory), and during videos one
wait per colour snapshot. 0.6.33 does the depth read on the GPU (`depth_as_color` in the Vulkan backend)
and records snapshots into the batch: confirmed on a phone, those waits are gone. What that exposed, fixed in
0.6.34 and to be confirmed: every texture view released mid-batch flushed the batch to be destroyed (2 to 3
waits of 12 to 16 ms a frame); they are now destroyed after the batch. First gameplay (0.6.34, SSX tutorial, 129 draws a frame, 11 fps): the present waited 20 to 30 ms for
the GPU, each draw being its own render pass, and the engine's 64-entry table of colour targets was full
within one frame. 0.6.35 keeps consecutive draws into the same targets in one pass and builds the engine
with 256 colour and 128 depth targets. To be confirmed on a phone. Still open: a `DEPTH24_D8` read of the
1024x3072 shadow map goes through guest memory once a frame (the log line says why). A `[rsx engine] depth read through guest memory` log line names any read
the fast path does not cover. Code: `libs/video/rsx_vulkan_backend.c`.

The Vulkan backend can be tested without a phone: build ps3recomp on Linux with
`-DPS3RECOMP_RSX_VULKAN=ON -DPS3RECOMP_BUILD_TESTS=ON` and run `test_vulkan_engine_paths` on Mesa's
lavapipe (`mesa-vulkan-drivers`), with `VK_DRAW_BATCH=0` and `=1`, and under the Khronos validation layer.

### 3. No sound (audio)

`cellAudioInit`, `cellAudioPortOpen` (8 channels) and `cellAudioPortStart` succeed and the mixing thread
runs, and since 0.6.32 sound is heard, in bursts: about 40 of 200 seconds have non-zero `[audio-peak]`.
The game's own mixer thread ("EAAudioCore Dac") waits for one event per block on a queue it registers
with `cellAudioSetNotifyEventQueue`. 0.6.31 counts those events in the `[audio-ring]` line (taken,
refused because the queue is full, no queue), which separates "the game's thread never wakes" from "it
wakes and mixes nothing". Code: `libs/audio/cellAudio.c`, `runtime/syscalls/sys_event.c`.

### 4. SPU jobs run in the interpreter (CPU)

SSX's six SPU threads run EA's job manager. Its programs are not SPU ELFs: the executable holds 354 raw
job modules (5 MB of code: audio decoders and mixer, asset decompression, physics, animation, skinning),
each with a 0x30-byte header ending in the word 0x55011055, plus a small program the manager's ELF loads
at address 0. Until 0.6.35 all of it was interpreted, about half of all CPU samples in gameplay, and the
game's render thread spun waiting for the results.

0.6.36: `tools/spu_raw_modules.py` finds and lifts them at convert time (`--reloc` for the modules), and
the runtime claims a module by content: at the first arrival at an unknown address it looks the 16 bytes
there up among every module's function starts, and if all of that module's lifted code is in local store
at the implied base, byte for byte, the module is resident there (`spu_module_register`,
`runtime/spu/spu_channels.c`). Tested here: the claim logic with synthetic modules, and 366 leaf functions
of 14 real modules run lifted and interpreted from the same state with identical results. Not yet run on
a phone. The log says `[spu-module] <name>: compiled code in use` the first time each is seen, and
`... differs at +0x...` when a module's bytes in local store are not the ones lifted (a loader that
patches code would show up that way).

### 4b. A game thread that never rests (CPU)

SSX's "DLC" thread uses a whole core from boot on. It opens `/dev_hdd0/game/<id>/USRDIR` once and then
calls `cellFsReaddir` without pause. Since 0.6.31 a caller that keeps asking after the end is slowed (about 240 calls a second, no visible
CPU). The directory is empty apart from `.` and `..`. Still unknown: why the game keeps asking.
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
