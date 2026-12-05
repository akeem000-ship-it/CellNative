# Performance notes and switches

What the runtime does to run well on a phone, how to read the numbers in the log, and the switches that turn
each piece off. Switches go in the game's page in the phone app: **Troubleshooting > Extra settings**, one
`NAME=value` per line. Leave them empty normally.

## Reading a log

| Line | What it says |
| --- | --- |
| `[RSX FPS] display=… avg_ms=… p95_ms=… gpu_wait_ms=…` | Once a second. `gpu_wait_ms` is how long each frame the CPU side waited on the GPU or the display: near the frame time means the GPU (or the display) is the limit, near 0 means the CPU side is. The overlay shows it as "GPU wait". |
| `[cpu] total …: name pct \| …` | Every 5 s: the busiest threads and how much of one core each used. `ppu …` threads are the game's PPU threads, `spuN …` its SPU threads. |
| `[spu-idle] spuN …: slept X% (… naps, … cut short by a write)` | Every 5 s per SPU thread: how much of the time an idle SPU slept instead of spinning, and why it woke. |
| `[adpf] N frames reported, M over the 33.3 ms target` | Every 5 s while the performance-hint session is on. |
| `[prof] busiest: …` / `[prof] including what they call: …` | With **CPU profile** on: where the time goes, by function and thread. The second line credits time spent in libc or the linker to the game function that called it. |
| `--- HLE calls (last 10s) ---` and the poll list | With **CPU profile** on: the firmware calls made most often and the sleep calls that spin, by thread and calling address. |

## What is on by default, and its switch

| Feature | What it does | Off |
| --- | --- | --- |
| Performance hints (ADPF) | Tells Android each frame's work time against the 33.3 ms target (or the frame cap), so the governor raises clocks and uses the big cores for the busiest threads. | `CELLNATIVE_ADPF=0` |
| SPU idle back-off | An SPU that keeps re-reading data that has not changed (a job kernel with nothing to do) naps instead of spinning a core. Its own writes do not count as news. | `SPU_IDLE_BACKOFF=0` |
| Wake on write | An idle SPU's nap ends at once when the PPU or another SPU writes a line it holds a reservation on, or writes its mailbox. | `SPU_IDLE_WAKE=0` |
| Wake on write (plain reads) | The same for an SPU that polls with plain reads: the lines it polls are watched during each nap. | `SPU_IDLE_WATCH=0` |
| Native SPU float mode | SPU code runs with the CPU rounding toward zero and flushing denormals, as an SPU does, so each single-precision op is one native instruction (about 3x the throughput). Bit-identical to the exact forms (checked on arm64). | `SPU_FLOAT_RZ=0` |
| Host memcpy/memset/strlen/memcmp | The converter runs every small loop function of the game in a PowerPC interpreter and compares it with the C library's definition; the ones that match exactly call the phone's routine first. The translated body still runs for anything unusual (overlap, SPU-reserved lines, armed diagnostics). The conversion log lists what was found. | `PS3RECOMP_HOST_IDIOMS=0` |
| SPU MFC engine memo | Each SPU context remembers its DMA engine instead of taking a shared lock on every channel access. | `SPU_MFC_LOOKUP_CACHE=0` |
| PPU yield back-off | A PPU thread that keeps yielding with nothing to do naps briefly. | `PPU_YIELD_BACKOFF=0` |
| getenv cache | The runtime reads its debug switches with getenv on hot paths; answers are cached until the environment changes. | `CELLNATIVE_ENV_CACHE=0` |
| Shader and pipeline caches | Translated shaders and Vulkan pipelines are kept between runs (`.cellnative_shadercache` in the game's save folder). | delete the folder to rebuild |
| Draw batching | Draws are recorded into one command buffer and submitted together instead of one submit and one wait for the GPU per draw. | `VK_DRAW_BATCH=0` |
| SPU dispatch cache, misses | "Nothing compiled at this address" is remembered like a hit. The interpreter asks before every instruction of a job nothing was compiled for. | `SPU_DISPATCH_CACHE_MISSES=0` |
| Directory polling | A game thread that keeps calling `cellFsReaddir` after the end of a directory (free on a console, a whole core here) is slowed to a few hundred calls a second. | `PS3RECOMP_READDIR_NAP=0` |
| GPU wait report | The `[RSX wait]` line: when waits pass 8 ms a frame, which renderer function waited, how often and for how long. | `PS3RECOMP_VK_WAIT_SITES=0` (`=1` always) |
| Depth read as colour | A depth buffer sampled as an A8R8G8B8 texture (shadow maps, depth effects) is converted on the GPU in command order, instead of a wait, a read-back to guest memory, a decode and an upload per read. | `VK_DEPTH_AS_COLOR=0` |
| Batched colour snapshots | The copy a draw needs when it samples the target it draws into joins the draw batch instead of being a submission and a wait of its own. | `VK_SNAPSHOT_BATCH=0` |
| Deferred destroy | An image or view released while the open draw batch still uses it is destroyed after that batch is submitted, instead of submitting the batch (and waiting for the GPU) to destroy it at once. | `VK_DEFER_DESTROY=0` |
| Shared render passes | Consecutive batched draws into the same targets stay in one render pass instead of one pass (a load and a store of the whole target on a tile-based GPU) per draw. | `VK_PASS_MERGE=0` |
| SPU job programs | The converter finds the raw SPU job programs in the game's executable (EA job modules, and the program an SPU ELF's loader puts at address 0), translates them, and the runtime uses the compiled code wherever local store holds exactly those bytes. Without it they are interpreted. | `SPU_MODULES=0` |
| GPU timing | With CPU profile on, the `[RSX gpu]` line: GPU time per frame by kind of work and target size (timestamp queries). | `PS3RECOMP_VK_GPU_TIME=0` |
| CPU report | The `[cpu]` lines. | `CELLNATIVE_CPU=0` |
| Thread priorities | The game's PPU and SPU threads run slightly above normal priority and the app's helper threads (report, profiler) below. | `CELLNATIVE_PRIO=0` |
| Display rate hint | With the refresh rate on Automatic, the display is told the frame cap (for example 30), so it picks a refresh rate the cap divides evenly. | set a refresh rate in the game's settings |
| Frame pacing | With a frame-rate cap set, each frame asks the display for a time on an even grid (VK_GOOGLE_display_timing), so 30 fps comes out evenly spaced instead of only averaging 30. | `PS3RECOMP_VK_PACING=0` |

The app also declares Android Game Mode support (performance mode; no system downscaling or frame-rate
override). Packs are built for ARMv8.2 processors (2018 and later); the app refuses to start one on an older chip.

Built in (no switch): lifted code keeps its pending branch target and the SPU's hot per-thread state in the
thread's context rather than in thread-local storage (in an Android app library every thread-local access is a
call into the dynamic linker), and the game library binds its own symbols (`-Bsymbolic`), so calls between the
game's functions are direct branches instead of going through PLT stubs.

## Making a game faster

1. Turn on **CPU profile** on the game's page and play a few minutes of the slow part.
2. Convert again on the PC with the phone connected: the converter fetches the profile and compiles the
   busiest functions with full optimisation. **Maximum optimization** compiles all of the game's code that way
   (an overnight build).
3. Send the log (game page > Share log) with the `[prof]`, `[cpu]` and `[spu-idle]` lines when asking for help.

### Tune for the connected phone

With **Tune for the connected phone** ticked (and the phone connected by USB), the converter reads the
phone's processor features and builds the game's code for exactly that chip instead of for any phone from
2018 on. Expect a few percent. The pack then only starts on phones with the same features or newer (the app
says so instead of crashing), and switching the option recompiles all of the game's code once.

### Profile-guided optimisation (PGO)

The compiler does best when it knows which branches a game takes and which calls are hot.

1. Convert with **Counting build** ticked and send it to the phone. This build runs slower: it counts every
   branch and call. The log says `[pgo] counting build`.
2. Play the parts you want fast for a few minutes, then close the game. The counts are saved every 30 s and at
   exit to `/sdcard/CellNative/profiles/<ID>.profraw`.
3. Convert again **without** Counting build, with the phone connected. The converter fetches the counts, adds
   them to `<CellNative>/profiles/<ID>.profdata`, and compiles all of the game's code with them. Later converts
   keep using that file; delete it to stop. Another counting build adds more play data to it.

Both converts recompile all of the game's code.

## 0.6.37

- 0.6.36 regression (SSX stuck on the EA logo, no sound): a compiled job program returns into the
  middle of the job manager's kernel (the address after the call, around LS 0x3FB80), which is not
  a function start. That was treated as a runaway branch and the SPU thread was stopped at its
  first job. With job programs registered the return is now carried on in the interpreter until it
  reaches compiled code again. `SPU_INTERP_UNLIFTED=0` restores the stop.
- A pass with `SET_SURFACE_COLOR_TARGET` 0 (SSX's shadow maps) no longer takes over the colour
  target at whatever offset A was left pointing to. It gets a colour attachment of its own that
  nothing is drawn into, so the display buffer's target is not destroyed and remade twice a frame.
  `RSX_NONE_TARGET=0` restores the old behaviour.

## 0.6.38

- 0.6.37 still stopped the SPU thread after a compiled job returned: the interpreter carried the
  return on through the job manager's kernel, but when it reached compiled code again the hand-back
  was treated as the end of the run (`stopped pc=0x3FA80`). It is now a transfer to that code.

## 0.6.39

State after 0.6.38 on SSX (Fold8, log 29): the game reaches the tutorial with 105 of 354 job
programs running compiled, and the CPU is no longer the limit (about 1.5 cores in total during
play). The frame rate is still 6 to 10 fps because the GPU takes 65 to 105 ms a frame, nearly all
of it in the ten passes drawn into 1120x584.

- `[RSX gpu]` now names each draw pass of the frame (`pass 6 into 1120x584 70 ms 1 draws 0k verts
  pipe 108`) instead of adding passes of one size together, to find which pass that is.
- spu_lifter `--reloc`: `bra`/`brasl` are dispatched at run time to the address they name. They
  were resolved as if the target moved with the code.
- `SPU_MODULES_SKIP=<name>[,<name>]` leaves job programs whose name starts with one of these
  interpreted. In log 29 the sound stopped about 48 s in; `SPU_MODULES_SKIP=spu` (the EAAudioCore
  plug-ins) tests whether a compiled plug-in is the reason.
- A branch into local store that is not code (log 29: SPU thread stopped at 0x030F8 after 330 s)
  now logs the last dispatched addresses, local store around pc/lr/sp and which compiled code
  owns which range. Cause not yet known.

## 0.6.40

Log 30 (0.6.39, SSX tutorial, Fold8): 12 to 14 fps, 80 ms a frame. The per-pass GPU times add up to
27 to 41 ms a frame and the render thread uses about 28 ms of CPU a frame, but the two ran one after
the other: the frame's batch was submitted at the present and waited for (32 to 36 ms in
`vk_eng_present`), so neither side was busy more than half the time.

- **A frame's batch is left on the GPU while the next frame is recorded** (`VK_ASYNC_PRESENT=0`
  turns it off). Two command buffers, two sets of rings and descriptor pools, swapped at each
  present. Every destroy in the backend waits for the batch in flight first; image releases are
  deferred instead. The read-back present is completed at the start of the next present, so the
  picture is shown one frame later. Costs about 176 MB more host-visible memory.
- A new texture's or target's first commands (layout, clear) join the open batch. Each was a
  submission and a wait of its own, and at the start of a frame that wait was for the whole frame
  before.
- A zeta the title cleared and has not drawn into is read by snapshot, like one it drew into. It
  went through guest memory (wait, read-back, convert, upload) once a frame in SSX, early in the
  frame, which would also have ended the overlap above.
- SPU: an indirect branch target loses its two low bits before the lookup, as on hardware and in
  the interpreter. With a low bit set, compiled code found no function where interpreted code ran.
- `SPU_MODULES_SKIP` did nothing in 0.6.39 (the check was never called). It works now.
- Still open: sound stops when gameplay starts (80 s into log 30), and the SPU thread stop at
  0x030F8 from log 29 (not seen in log 30).

## 0.6.41

Log 31 (0.6.40): the SSX tutorial runs at 20 to 25 fps (12 to 14 before) with the GPU at about
20 ms a frame and no waits left in `vk_eng_present`. The wait had moved: `vk_present_window`
31 ms a frame. The frame before was shown after this frame's batch had been submitted, so its
copy into the window queued behind the whole batch.

- The frame before is now shown before this frame's batch is submitted.
- Next: GPU cost of some fragment programs. In the menu's 3D background 12 draws into 1120x584
  take 25 ms (pipe 5) and 6 draws take 21 ms (pipe 13); in the tutorial two full-screen draws
  take 3 to 4 ms each. Sound still stops when gameplay starts (58 s into log 31).
