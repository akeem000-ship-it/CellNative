# CellNative: notes for a coding agent

CellNative converts a PS3 game the user owns into a pack (`.cnpack`) on a Windows PC, and one
Android app (`org.cellnative.app`) runs the packs. It is built on ps3recomp (static recompilation
of the game's PPU and SPU code to C++, plus an HLE runtime and a Vulkan renderer).

For Galaxy Z Fold8 heat, sound and 30 fps work, start with the
[three-pass code review and next phone tests](docs/fold8-performance-review.md).

## Rules that do not bend

- Game files, keys, decrypted EBOOTs and converted packs never go into this repository, an issue,
  a pull request or any upload. They stay on the user's devices.
- `Lossless.dll` (LSFG) stays on the user's devices too.
- Do not commit keystores or secrets.
- Do not build or run third-party code that was just downloaded without the user's say-so.
- Say what was verified and what was not. A fix that has not run on the phone is "untested".

## Layout

| Path | What |
|---|---|
| `cellnative.py` | the converter (CLI); `cellnative_gui.py` is the window around it |
| `native/` | `android_entry.cpp` (the app's native side), `cellnative.cmake` (how a game is built) |
| `player/` | the Android app (Java) |
| `patches/0001-*.patch` | every change CellNative makes to ps3recomp, as one diff against the pinned commit |
| `tools/make_bundle.sh` | builds the source bundle the installer ships (ps3recomp + SDL + glslang) |
| `installer/installer.nsi` | the Windows installer |
| `docs/performance.md` | what each version changed and what the logs showed; read the last few entries first |
| `docs/heat.md` | how hot the phone got in each run and what was loading it; add a row for every run |
| `tools/heat.py` | `watch` samples the phone's temperatures over USB, `report` puts heat next to load |
| `docs/HELP-WANTED.md` | open problems |
| `releases/` | the current installer |

A convert builds from the installed converter's copies, not from this repository: after an
edit to `native/` or `player/java`, copy the file to the installed `app\native` or
`app\player\java`. The app's Java is packed as `app\player\classes.dex` (ignored by git here),
which has to be rebuilt by hand: `tools/build_player_dex.sh` is for a Unix shell with SDK 35;
on this PC (SDK 36, JDK 21, Git Bash) the same two steps are
`javac -nowarn -source 8 -target 8 -cp <SDK>/platforms/android-36/android.jar -d classes @sources.txt`
and `java -cp <SDK>/build-tools/36.0.0/lib/d8.jar com.android.tools.r8.D8 --min-api 26 --lib <that android.jar> --output out @classes.txt`,
then `out/classes.dex` goes to the installed `app\player\classes.dex`.

The installed converter lives in `%LOCALAPPDATA%\Programs\CellNative` (or where the user put it);
its working files are in `%LOCALAPPDATA%\CellNative`: `work\<TITLE ID>\` holds the lifted C++, the
build tree (`build-android`), `build.log` and the stamps that let a convert skip unchanged steps.
The runtime sources a convert compiles are the bundle's `ps3recomp/` tree; editing a file there and
converting again rebuilds only what changed. The PPU lift (about 30 minutes for SSX) is reused as
long as the lifter itself is untouched.

## The test loop with a phone on USB

`adb` (Android platform tools) must be on PATH and USB debugging on.

```
adb devices                                             # the phone shows as "device"
adb install -r "CellNative phone app X.Y.Z.apk"         # the app
adb push <pack>.cnpack /sdcard/CellNative/              # then add it in the app (Library > Add)
adb shell am force-stop org.cellnative.app
adb pull /sdcard/Android/data/org.cellnative.app/files/logs/BLUS30849.log   # the last run's log
adb pull /sdcard/CellNative/captures/                   # graphics captures (zip per capture)
adb pull /sdcard/CellNative/profiles/BLUS30849.txt      # CPU profile, when profiling is on
adb logcat -d | findstr /i "cellnative libmain DEBUG"   # a native crash the app's own handler missed
python tools/heat.py watch -o heat.csv                  # before the game starts: each sensor's temperature, until the game exits
python tools/heat.py report BLUS30849.log heat.csv      # heat next to load; its last line goes into docs/heat.md
```

Per-game switches go in the app: game page > Troubleshooting > Extra settings, one `NAME=value`
per line. The log's first lines list the settings a run used. Somebody still has to play the game
to the point being tested; say exactly where to go and what to look for.

Reading a log: `[RSX FPS]` (frame rate, GPU wait), `[RSX wait]` (which call waited for the GPU),
`[RSX gpu]` (GPU time per pass), `[cpu]` and `[prof]` (threads and hot functions),
`[spu-module]` (job programs running compiled), `[audio-peak]` (0.0000 means silence),
`[audio-feed]` (blocks of sound the game delivered each second, and the gaps),
`[heat]` (throttle level, headroom, battery temperature and power, CPU clock limits),
`[crash]` (signal and backtrace). `docs/sending-a-log.md` is the user-facing version.

## State (6 December 2026, 0.6.41 plus work not yet committed, SSX BLUS30849 on a Galaxy Z Fold8)

- The game runs from the start through the tutorial and onto the first course, with sound. Run
  once on the phone, 22 minutes, no fault in the log: the tutorial at about 28 fps, the menu's 3D
  background at 13 fps, the first course at 4 to 5 fps, all on a phone at its "critical" heat
  level (see below).
- Fixed, ran on the phone once: the garbage freed at the tutorial's helicopter jump (a hang in
  `func_00837234`, a bus error in `func_00728F74`, or an SPU thread stopped at pc 0x3128). The
  runtime allowed 256 semaphores and SSX needs more; `sys_semaphore_create` failed, the game
  does not check, and every lock whose semaphore was missing let two threads in at once. See
  `SYS_SEMAPHORE_MAX` in `runtime/syscalls/sys_semaphore.h`; a log now says when a kernel-object
  table fills (`[sem]`, `[lv2] ... FAILED`).
- Fixed by a setting, not yet a default: the sound dying 40 to 70 s in. The line
  `PS3_PATCH32=01B85E1C:1:0` in `/sdcard/CellNative/settings/BLUS30849.txt` makes the sound
  library's empty sync job a PPU job. Settings in that file are applied after the app's own.
- Fixed, ran on the phone once: nothing was saved. SSX saves with `cellSaveDataListAutoSave`,
  which had no handler, so the import was answered "OK" with nothing written and every start
  began with the tutorial. The log now shows `[cellSaveData] SAVE complete`, and the next
  start read both save folders back (`LOAD complete`). That start still began with the
  tutorial, but the save it read was made before the tutorial had been finished; a start
  after a finished tutorial has not been seen yet.
- Open, measured: the sound is choppy because the game's own mixer makes too few blocks.
  `[audio-feed]` in the log counts them each second (188 is all of them): a short burst of
  blocks, then exactly 14 empty ones, with the game less than one block ahead of playback.
  One block is a chain of about 57 small SPU jobs, 38 of them `spusubmix` one after another,
  ending with `spudac`; `SPU_JOB_TRACE=6` writes a timeline of 600 job starts (`[job-trace]`).
  The mixer is paced by how soon an idle job kernel takes the next job of the chain:
  - `SPU_IDLE_STICKY=1` (every idle kernel naps, up to 200 us): jobs start about 330 us
    apart, a block takes 13.8 ms, 74 blocks a second while the phone is cool.
  - `SPU_IDLE_ONE_HOT=1` (one idle kernel "has the watch" and stays awake, the others sleep
    up to 2 ms; ran three times): jobs start 35 to 60 us apart and 132 to 173 blocks a second
    arrive in the first 13 s. It still sounds choppy to the player: every shortfall is a
    75 ms hole. Two faults were measured in it. The kernel with the watch polls 300,000
    times a second (46% of the process's CPU samples; SPU load 190 to 320% of a core,
    against 165 to 225% with sticky). And about 250 times a second nothing starts for 2.0
    to 2.1 ms, the length of the long sleep, until one kernel that fell asleep among the
    last wakes: half of the traced time. Why the chain waits for that one kernel is not
    known.
  - Ran once, started warm (level 2): a kernel's first sleep after a job lasts 100 us and
    doubles up to 2 ms (`SPU_IDLE_HOT_FIRST_NAP_US`), one that started a job less than
    300 us ago does not sleep (`SPU_IDLE_HOT_LINGER_US`), and the kernel with the watch
    pauses 100 us between looks once nothing has started for 400 us
    (`SPU_IDLE_HOT_PACE_US`, `SPU_IDLE_HOT_SPIN_US`). The 2 ms stalls were gone and all 188
    blocks a second arrived from 7 to 14 s: the first whole sound, and the player found
    the EA video smooth and the sound "almost correct". It costs more, not less: SPU load
    279 to 385% of a core (with the linger most of the six kernels stay awake while a chain
    runs, and the watch is never idle long enough to pause), level 4 at 0:20, and the sound
    fell to 80 to 118 blocks by 0:22 and to 25 after a minute.
  - Ran once, nobody spinning (`SPU_IDLE_HOT_LINGER_US=0`, `SPU_IDLE_HOT_SPIN_US=0`,
    `SPU_IDLE_HOT_PACE_US=50`, timer slack 1 us with `SPU_IDLE_HOT_SLACK_NS`): CPU 266 to
    325% of a core instead of 346 to 491%, the cores cut later (47 to 61% of their clock at
    1:05 against 32 to 43%), sound 137 to 188 blocks a second in the first 16 s (not whole:
    8 to 16% of the time goes in 250 to 700 us waits for a sleeping kernel, `[spu-hot]`
    counts them) and 40 after a minute against 25. Level 4 still came at 0:27. These
    settings are the baseline of the heat tests below.
    Not yet run: a first sleep of 30 us (`SPU_IDLE_HOT_FIRST_NAP_US=30`).
  - `PS3_SEM_SHORT_US=250` (the game's PPU job threads sleep "for at most 1 ms" on a
    semaphore; this shortens it): ran twice, no gain (146 blocks a second against 144 at 2
    to 10 s). `PS3_SEM_STATS=1` counts those waits (`[sem-timed]`). Read in the lifted
    code: the sound's job manager has one PPU thread ("Audio Job Thread") and no SPU
    threads of its own, its DSP jobs run on the main manager's six SPU kernels, and a job
    thread's semaphore is posted only by a "wake them all" call (`func_0082AA10`).
  - In every mode the mixer falls to 40 to 50 blocks a second once the phone cuts its cores
    to 21-28% of their clock (30 to 60 s after launch, even on the title screen at heat
    level 1 or 2).
  The logo videos stutter with the sound: a screen recording shows 11 to 18 changed pictures
  a second in the EA logo, in bursts, while the phone was still cool and the log said 30 fps.
- Open, the main problem now: heat. `docs/heat.md` has ten things to try, one at a time, and
  how a test run is done. Ten seconds after launch the phone is at level 4 and stays
  there, with the cores held to about a quarter of their clock and the GPU to a sixth; picture
  and sound are choppy. Most of the load is the six SPU job kernels (about four cores). What is
  measured, and what has been tried, is in `docs/heat.md`. `SPU_IDLE_STICKY=1` (with
  `SPU_IDLE_POLLS=16`, `SPU_IDLE_SPIN_US=40`, set in the settings file) halved the SPU load
  and total CPU went from about 520% to 380% of a core, but level 4 still comes within a
  minute and it looks and sounds the same to the player.
  Heat tests so far (6 December, one run each, against the "nobody spinning" run; results
  and every run's numbers are in `docs/heat.md`):
  - No performance-hint session (`CELLNATIVE_ADPF=0`): level 4 at 0:35 as before. The phone
    was 2 to 3 C cooler, but it had started 3 to 4 C cooler. Not told apart.
  - The phone's game mode "standard" instead of "performance" (`adb shell cmd game mode
    standard org.cellnative.app`; put back to `performance` afterwards): level 4 at 0:35 as
    before; skin 48.5 C at its peak against 51.9 from the same start, cores held to 37 to
    55% in the second minute against 24 to 34%, the same sound and frame rate. Whether that
    is more than run-to-run spread is not known: the baseline has run once.
  - Sustained performance mode: not run. The phone says it has none (`adb shell cmd overlay
    lookup android android:bool/config_sustainedPerformanceModeSupported` answers false).
    The switch is in the app (`CELLNATIVE_SUSTAINED=1`, `GameActivity.java`).
  - The game's threads off cores 6 and 7 (`CELLNATIVE_CORES=0-5`, in
    `native/android_entry.cpp`; every game thread showed cores 0-5 in `/proc`): level 4 at
    0:50 against 0:35 in the one run that started as cool, cores held to 47 to 61% in the
    second minute against 42 to 55%, sound after a minute 40 to 54 blocks against 29 to 49.
    A small gain at most.
  - Fewer looks by the idle kernels (`SPU_IDLE_POLLS=4` instead of 16): too few. Sound 47 to
    52 blocks a second from the first second (the player: "its worse"), the time in gaps
    between job starts doubled. CPU halved (126 to 168% of a core in the first minute) and
    the phone stayed at level 0 to 2 through the videos and menus, then went to level 4 at
    1:19, within 15 s of the tutorial's 3D scene starting. So the looks cannot simply be
    cut (a sleeping kernel has to be woken when there is a job for it), and the 3D scene
    alone (CPU 235 to 256%, GPU 20 to 23 ms a frame) takes the phone to level 4.
  - A clock limit of the app's own (`CELLNATIVE_CLOCK_CAP=40`: a `sched_setattr`
    utilisation clamp on the game's threads, see `parse_cores` in
    `native/android_entry.cpp`): refused by the phone, "Operation not permitted". An app
    cannot cap its own clock here. `CELLNATIVE_CORES_SPU` (a core list for the SPU threads
    only) is in the same build and has not run.
  - A run is comparable only from the same start: wait for the sampled chip (`t_AP`) at
    37.5 C and skin sensor (`t_SKIN`) at 36 C or less. The thermal service's SKIN reading
    never shows less than 37.9 C.
  - The baseline has run twice from about the same start: level 4 at 0:27 to 0:35 in both,
    but in the second minute the cores were held to 24 to 61% in one and 56 to 88% in the
    other, with 33 to 47 sound blocks a second against 51 to 69. The first three tests
    above do not beat that spread.
  - Where the CPU goes in the baseline (`[prof]`, share of all samples): the job kernels'
    table scan (`spu_func_0003F8F8` and `spu_func_0003F930`, a loop over 8-byte entries of
    a table in local store, one lifted function per half of the loop body) 13 to 23%,
    `spu_idle_after_cmd` 8 to 14%, the SPU interpreter (`spu_step`,
    `spu_interp_run_until`: 107 of 354 job programs have run compiled) 4 to 8%. Each
    kernel runs about 112,000 MFC commands a second, about 50 for every sleep.
  - Link to Windows switched off in the phone's settings: no effect (level 4 at 0:35, the
    same sound and CPU). `top` during a run: the game 340% of a core, the rest of the phone
    about 130% between them (`system_server` 27, `surfaceflinger` 20, the display composer
    17, Samsung's game service `gos` 13, `audioserver` 10).
  - The job kernel built as whole functions (`CELLNATIVE_SPU_MERGE=1` in the converter's
    environment: the title's own SPU images are lifted with `--merge-chunks`,
    `-DPS3RECOMP_SPU_MERGE_CHUNKS=ON`; the job programs were already built that way), ran
    once: the table scan is one function with a loop (`spu_func_0003F8C8`) and took 250 to
    290 profile samples in 10 s against 940 to 1,090, the process 427 samples a second in
    the first 40 s against 499, the SPU threads 131% of a core in the first 20 s against
    170 to 174%. Level 4 at 1:05 against 0:27 to 0:35, cores at full clock until 0:50.
    Sound and frame rate as before, no fault in 2 minutes. This is the build on the phone;
    every convert has to set the variable again or the next build goes back. It needed
    one fix in `tools/spu_program_pipeline.py` (in the patch): a merged function may run
    across two executable sections that touch, which the pipeline refused ("generated
    function extends beyond executable ranges"), leaving the image unregistered. Without
    the variable the generated file is byte-identical to before.
    Busiest after it (`[prof]`): `spu_idle_after_cmd` 11% of all samples in the first
    40 s and 6% in the tutorial, the SPU interpreter 8%, `syscall` in the PPU "Job
    Manager" thread 6% early.
  - A frame cap of 20 (`PS3RECOMP_FPS_CAP=20` in the settings file, on the merged build),
    ran once: level 4 at 1:13 from a start 7 C cooler, against 1:05, so no real delay. In
    the tutorial CPU 254% of a core against 320%, the cores held to 49 to 100% against 24
    to 77%, sound 73 to 78 blocks a second against 48 to 54. The player: not slow motion,
    less smooth, still stuttering.
  - What the samples say about the heat itself: the cores run at 3.2 to 3.6 GHz (0-5) and
    3.6 to 4.3 GHz (6-7) from the first second whatever the load was (126 to 320% of a
    core), and the skin sensor climbs about 15 C in the first minute to the 47 to 48 C
    where level 4 begins, from any start. So when level 4 comes says little; what counts
    is the power the game draws at full clock. The phone has two switches that limit the
    clocks, neither tried: the performance profile "Light" (`settings get global
    sem_low_heat_mode`, 0 now) and power saving's "limit CPU speed to 70%"
    (`restricted_device_performance`). Its `background` CPU group is limited to 17% and
    `midground` to 20% (`/dev/cpuctl/*/cpu.uclamp.max`), but only the system may put
    threads there.
  - The sound, from the job timeline: a block is about 57 jobs one after another, and a
    kernel that runs them back to back starts one every 80 to 95 us. That is 4.5 ms of
    work for 5.3 ms of sound at full clock, so the mixer cannot keep up once the clocks
    are cut, whoever wakes whom. Each job has to get cheaper.
  - One run's own profile: `/sdcard/CellNative/profiles/BLUS30849.txt` adds up over all
    runs; pull it before and after a run and take the difference. For the frame-cap run:
    SPU threads 59% of all samples; `spu_step` and `spu_interp_run_until` 10.3%,
    `spu_idle_after_cmd` 7.7%, the lookups between lifted blocks (`spu_lookup`,
    `spu_lifted_lookup*`, `spu_indirect_branch`, `spu_drain_call`, `spu_overlay_note_get`)
    6.8%, the scan 3.3%, `sched_yield` 2.3%, `spu_module_claim` 2.0%. The sound chain's
    programs all run compiled; a `[spu-module] ... left to the interpreter` line is a
    candidate that did not match, not a failure. `SPU_INTERP_STATS=10` (settings file)
    prints every 10 s which code the interpreter ran.
  - Why the interpreter runs (one run with `SPU_INTERP_STATS=10`): 2 to 3 million
    instructions a second, nearly all in `spusubmix`, `spumixer`, `spugain` and `spusend`.
    A job program's main routine is reached only through a pointer, and it opens with a
    branch-and-link to its own next instruction, so the function finder began a function
    there and the opening stretch before it (`spusubmix` 0x18F8 to 0x1970) belonged to
    nothing: every job started in the interpreter. Fix, ran once: `_gap_functions` in
    `tools/spu_raw_modules.py` (in the patch) makes a function of code between two
    functions that belongs to neither, unless it decodes to `stop` or to nothing (data).
    For SSX: 1,538 more functions in 327 of the 354 programs, all 354 still translate, and
    a program whose lift fails with them is lifted again without. The convert recompiled
    all 354 programs (18 minutes). In the run `spusubmix` was gone from the interpreter's
    list, and nothing else got better: the sound was as before (the player: "still choppy
    and can barely understand the announcer"), and the interpreter ran 5 to 11 million
    instructions a second in the tutorial.
  - Found in that run and fixed, ran once: the runtime's table of job-program entries
    (`SPU_MODULE_KEYS` in `runtime/spu/spu_channels.c`) held 32,768 and SSX's programs
    have about 50,400, so every program from the 232nd of 354 on had no entry in it, was
    never recognised in local store and ran interpreted, with no line in the log. The gap
    functions had moved that edge forward over three programs the tutorial uses
    (`firstorderlowpass...filtermodifier_exec`). The table now holds 131,072; the log
    says `[spu-module] 354 job programs registered with 50441 entries`, and `the entry
    table is FULL` if it ever fills again.
  - Found (a 55 s run on battery, `[spu-drain]` and `[interp-trace]` in its log): why the
    main routines of `spugain`, `spusend` and `spumixer` ran interpreted although they
    are compiled. The sound programs call each other: several sit in local store at
    once, each at its own place, and the mixer calls a routine of each plug-in through a
    pointer (`bisl`), once per pass of its loops. Translated relocatable code adds
    `ctx->reloc_delta` to its addresses; looking up a callee in another program sets
    that to the callee's placement; and the call sequence worked out the return address
    it then waits for AFTER the callee had run, so with the callee's placement. The
    drain (`spu_drain_call`) saw the callee back at the real return address, which is in
    the middle of a function, and restarted dispatch: every host frame of the thread
    dropped and the caller went on in the interpreter. 41,000 to 81,000 calls a second
    ended that way (`[spu-drain]` counts them every 10 s; its first lines show the two
    addresses 0x3800 apart). Fix in `tools/spu_lifter.py` (`_ret_pc`, in the patch): the
    return address comes from the placement the call bracket saved (`_rd`). The convert
    translates and compiles all 354 programs again (18 minutes). Ran once (5:50, no
    fault): 22,000 to 88,000 lost calls in 10 s against 331,000 to 810,000, the
    interpreter at 1.1 to 3.4 million instructions a second against 2.7 to 17.5, a sound
    job about 40 us against 66 (median time between job starts, both under the probe's
    clock limit), sound in the logos and menus 143 to 152 blocks a second against about
    110. The calls still lost are another kind: `a call that returns to 0x3FB80 is at
    untranslated LS 0x00180` (a job program's start-up code at its first run).
  - Still interpreted after that, by what the trace shows: the targets of jump tables
    inside a function. Every sound program carries the same helper at 0x1030, which
    jumps through a table to case code at 0x10DC and the like, ten or more times a job
    (`[interp-trace] ... @010DC ... depth=1 waiting=...`: interpreted inside the call,
    the caller keeps its frame), and the video decoder has `vp6_spu_code` 0xF9C0 (34,000
    entries a second in the video before the tutorial). Not fixed: those addresses would
    have to be registered as entries (the lifter's `--extra-funcs`).
    `SPU_INTERP_TRACE=<start of a program's name>` logs 40 interpreter entries in a row,
    three times a run. `SPU_DRAIN_INTERP=1` (interpret in place at a restart; off, and
    not ready: a `stop` met while it interprets goes on to a restart instead of back to
    the driver) was written before the cause was known and is not needed for it.
  - The phone's "Light" performance profile (`adb shell settings put global
    sem_low_heat_mode 1`, 0 again afterwards), ran once: no help. It limits the cores to
    88% and 72% of their clock only while no game runs; in the game they were at full
    clock again. It makes the phone throttle earlier instead (level 4 at 0:34 with the skin
    sensor at about 40 C instead of 47 to 48 C), and the sensor still reached 50.4 C.
  - What other projects do: GameNative 1.2.0 limits the clocks on Galaxy phones through
    Samsung's Galaxy Performance SDK (`com.samsung.sdk.sperf`: `CustomParams.add(
    TYPE_CPU_MAX or TYPE_GPU_MAX, level 0 to 4, timeout)`, `PerformanceManager.start`; it
    needs the INTERNET permission). That is the clock limit this phone refused when the app
    asked the kernel. Not tried: the jar's licence is accepted by a click at Samsung's
    download page, forbids passing the SDK on and wants Samsung's key signing before an app
    with it is distributed, so the jar may be used on the user's PC but never goes into
    this repository or the installer. Details in `docs/heat.md`, "Besides the ten".
    It is not needed: the phone carries the SDK itself (`/system/framework/perfsdk.jar`,
    the `perfsdkserver` daemon running, its native library in the phone's list of public
    libraries), and Samsung's sample loads it from there. `player/java/.../ClockLimit.java`
    does the same by name, so nothing of the SDK is in the app. In the build, NOT yet run:
    `CELLNATIVE_SPERF_CPU_MAX` and `CELLNATIVE_SPERF_GPU_MAX` (a level 0 to 4),
    `CELLNATIVE_SPERF_MS`, and `CELLNATIVE_SPERF_PROBE=1`, which asks for each CPU level
    in turn and logs the clock limits the cores then show (`[clock-limit]`).
    The app's Java side used to write its lines to file descriptor 1 and none of them
    ever reached a game log; `logLine` in `GameActivity.java` now appends to the log file
    itself and writes to logcat (tag `CellNative`), and the lines are there.
    The probe's answer (ran once): the service accepts every request, and a CPU level
    limits the clocks to 1996, 2496, 2899, 3187 and 3398 MHz of 3628 on cores 0-5 for
    levels 0 to 4, and to 1977, 2438, 2880, 3398 and 3859 MHz of 4742 on cores 6-7. So
    `CELLNATIVE_SPERF_CPU_MAX=1` is a clock limit of 2.5 GHz. A run with a fixed level
    has NOT been done. With the service connected the GPU's limit read 222 to 282 MHz
    of 1300 (in one run for 70 s); whether that is the service's doing is not known.
  - The log on the phone is the last start's only: a second start before the pull loses
    the first run's log (it happened to the first probe run).
  - In the app, NOT yet run: `CELLNATIVE_ADPF_EFFICIENT=1` calls
    `APerformanceHint_setPreferPowerEfficiency` on the hint session (Android 15 and later;
    `adpf_prefer_efficiency` in `native/android_entry.cpp`, the log says `[adpf] ...
    power efficiency: accepted` or why not). `docs/heat.md` has a second list of things
    to try (items 11 to 20), with what was read for it.
  - `tools/heat.py watch` now also records what the cores did between two samples (its
    last columns; the older columns keep their places): the share of time running, dozing
    (`idleN_wfi`) and in the deeper idle state (`idleN_deep`), how often a core went idle
    (`idleN_naps`), the clock averaged over the time and the clock floor. Read on the
    phone: a core's deeper idle state needs a stop of 560 us or more (cores 0-5; 686 us on
    6-7), so the job kernels' sleeps of 50 to 200 us leave their cores dozing at the full
    clock's voltage. How much of the run that is has NOT been measured yet; the next run's
    samples show it. `/proc/sys/walt` (the scheduler's boosts) is not readable over USB.
- A run in a freezer (6 December, on battery, 5:50; the user's idea): the phone went to
  level 0 with headroom down to 0.24, and the tutorial's sound stayed at 80 to 100 blocks
  a second, the same with the cores at 76% of their clock as at 100%. So cooling the
  phone from outside does not make the sound whole, and between 60 and 100% of the clock
  the sound is not limited by the clock. A freezer also adds a limit of its own: as the
  battery fell below 11 C the phone held the cores to 61%, 49% and at the end 34% and 27%
  (sound 31 blocks a second), all at heat level 0.
- Where a block of sound's time goes now (the job timeline of that run): the jobs come in
  groups, a `spumixer` and a few `spusubmix`, with 200 to 440 us of nothing between two
  groups: 65 gaps of 150 us or more made 55% of the traced time. A block took 5.4 to
  12.7 ms where 5.3 are allowed. The game writes 8 to 12 blocks ahead of playback when it
  keeps up, and when that lead is used up it starts again behind a hole of 14 blocks; the
  blocks heard are 188 times the mixer's speed.
- Ran once (2:50, on USB, no fault), no gain: `SPU_IDLE_HOT_LINGER_LAST=1` with
  `SPU_IDLE_HOT_LINGER_US=400` (of the kernels that have just run a job only the one that
  started the last job stays awake). Sound 128 to 156 blocks a second in the logos and
  menus and 57 to 96 in the tutorial, as before; CPU 223 to 298% of a core; level 3 at
  0:57 and level 4 at 2:20 from a cool start (skin 29.5 C). The player: sound still
  choppy, gameplay getting smoother. What it showed:
  - Waking a PPU job thread is not the delay: `[sem-timed]` now says how long after a
    post the waiter ran again, 14 to 32 us on average (170 to 390 of 17,000 to 41,000 in
    10 s took 200 us or more).
  - A kernel that is awake and looking still gets the next `spusubmix` only 100 to 130 us
    after it started the last one (median 131 us from one `spusubmix` start to the next
    start, on the same kernel too), while small jobs that are handed out together start 5
    to 8 us apart. And there are still gaps of 300 to 750 us in between: 183 gaps of
    150 us or more were 69% of the traced 89 ms, a block took 6.3 to 10 ms. So the wait is
    for the job to be handed out, not for a kernel to wake. What hands it out is not known.
  - `[sem-timed]` counts about 4,100 posts a second on each PPU job thread's semaphore,
    about as many as there are `spusubmix` jobs.
- The hand-over, measured (one run of 1:35, one second of the logos from 12 s, 12,673 job
  starts, 126 blocks of sound): `PS3_FTRACE` (the runtime's span timeline, written to a
  file) now also records job starts by SPU thread, an idle kernel's looks, sleeps and
  pauses, who woke whom, timed semaphore waits and posts by semaphore (with
  `PS3_SEM_STATS=1`) and event-queue pushes, and `PS3_FTRACE_AGAIN_S` gives a second
  window in the same run (`include/ps3emu/ps3_ftrace.h`, in the patch). Settings:
  `PS3_FTRACE=12:1:/sdcard/CellNative/profiles/ftrace-BLUS30849.txt`,
  `PS3_FTRACE_AGAIN_S=75`, `PS3_FTRACE_MIN_US=0`, `PS3_FTRACE_CAP=1500000`; the second
  window's file ends in `.2`, the log has one `[ftrace-job] index name` line a program.
  What it showed:
  - The mixer goes from an SPU job to a PPU thread and back for nearly every `spusubmix`:
    the kernel that ran the job pushes an event (queue 0, data 0x2000 + its SPU number),
    the thread "Job Manager - PPU Proxy" receives it and posts the semaphores of "Job
    Thread 0" and "Job Thread 1" (184 and 185; the call at 0x82B1C0), and 16 to 25 us
    after one of them runs the next job starts on an SPU. 3,845 such round trips in the
    second, 69% of the time between job starts; jobs handed out together start 19 us
    apart on average (8,294 of them, 15% of the time).
  - A round trip, median: the job itself 17 us, event to proxy running 9, to the post 2,
    post to job thread running 9, job thread running to the next job start 44 (75% 74,
    90% 401). That last step was 48% of all the time.
  - The last step by what the SPU that took the job had been doing: awake and looking
    41 us (2,689 times); just woken from a sleep 55 us, 75% 149, 90% 486 (862); the SPU
    with the watch after a pause 365 us, 75% 413 (303). The watch paused after every
    single look: awake 1 us between two pauses of 59, and a pass over the job table is
    five or six looks. The same fault is in most of the waits that had no event in them.
  - In the build, NOT yet run: `SPU_IDLE_HOT_PACE_ROUND=16` (that many looks between two
    pauses of the watch; 1 is as before).
  - Not captured: the tutorial (the run ended before the second window). Scripts for a
    timeline file, in the session's scratchpad only: `ftrace_handover.py FILE LOG
    summary|block N|gaps`, `ftrace_hops.py FILE LOG`, `ftrace_longgaps.py FILE LOG`.
- The job kernel, read in its own code (6 December, with the phone away; none of this
  comes from a run):
  - Its image is `spu_d3347d61...` under `work\BLUS30849\build-android\generated_spu\`.
    The `code.bin` there begins at LS 0x80, not at 0: an address is the file offset plus
    0x80 (the first disassembly made here was 0x80 off, and its "code that overwrites its
    own data" was the sign). In the scratchpad: `kdis.py TOOLS code.bin FROM TO 80`,
    `kernel_dis.txt`.
  - An idle kernel loops from LS 0x3F018 to 0x3F11C and reads four words of main memory
    each pass, each with a plain 128-byte GET (the routine at 0x3F430): a stop flag
    (address in $114), the number of jobs in the job table ($113; the table, at $112, is
    fetched and scanned only while that count is not 0), and the first job of two job
    lists ($116). Nothing else gives it work. It never blocks, and the hook it has for
    something to run when idle ($90) is never set: on a PS3 it spins.
  - Why the mixer goes through the PPU: when a job ends the kernel walks the job's
    dependents (0x3F7B0), and one whose owner is not this kernel's own job manager ($87)
    is not released on the SPU. It is put on a PPU queue ($99) and the PPU gets an event
    (0x3FC78). The sound's jobs belong to the sound's own manager and run on the main
    manager's kernels, so each of them takes that road. It is the game's design, not a
    fault of the runtime. CORRECTED on 7 December, from the PPU side's code: N+8 is not an
    owner but the function the PPU calls for the node, and `$87` holds the descriptor of the
    plain dependency release. The kernel releases those itself for any manager: `0x3F678` takes
    the manager from job+0x10. The sound's nodes are another kind, the handle release; see
    "The hand-off short-circuit" below.
  - The PPU queues a job for the kernels in `func_0082E5A4`: onto a list
    (`func_0082F064`, a 64-bit store-conditional of the list head at queue + 8) or into
    the table (`func_0082F77C`: the entry first, then one added to the count at
    queue + 4). Its `cellSpursReadyCountStore` calls (stub `func_013A73C4`) are for a job
    manager that runs under SPURS, which SSX's does not.
- `SPU_IDLE_HOT_NEWS=1`, ran once (6 December 20:28, 3:10, on USB, started warm, no fault
  in the game), as first written and with a fault of its own:
  - Sound: all 188 blocks a second in 17 of the first 39 seconds and 132 to 178 in the
    others (101 to 169 the run before), 86 to 188 until 1:20, 23 to 79 in the tutorial
    with the phone at level 4 and the cores held to 21 to 43%. The timeline's second
    from 12 s: 19,125 job starts against 12,673; a round trip 78 us at the median, 91 at
    75%, 131 at 90% (91, 168 and 465 before); a job left to an SPU that was looking
    started 26 us later. The player's impression of this run is not known.
  - The fault: each SPU has a stop flag of its own (0x184FE894 + 4 n) and the flag was
    part of a group's key, so every kernel was a group of its own and every queued job
    went to all six. CPU 316 to 454% of a core (mean 436%; SPU threads 242 to 316%),
    level 4 at 0:28, skin peak 50.9 C. In the timeline: 227,000 fetches of the job
    table a second, 12 for each job start (the table is 8,192 bytes, 1,024 entries; the
    scan 10 to 12% of all CPU samples), wake calls in the PPU job threads 10 to 13%.
  - Fixed, on the phone since 20:33, NOT yet run: a group is the job count and the two
    lists, the stop flag is each SPU's own word. The log should then show `(group 0)`
    for all six kernels. The settings file on the phone is the news one. Compare: CPU
    and the SPU threads' share, table fetches for each job start (timeline record 24),
    `[spu-hot] news:` (pieces that woke a sleeper against job starts), sound blocks.
  - The fixed code was read a third time (nothing that hangs or loses a wake-up; no job
    can wait longer than one sleep, 2 ms). Two small things it found are fixed in the
    sources and NOT in the build on the phone (a convert after 22:30 has them): the
    count of a job's unchanged reads starts again at each job start, and a kernel back
    in its idle loop gives up a watch it took in a job that polled. To watch in the
    log: `more wakes` and `pieces passed on` far above zero would mean jobs tied to one
    SPU keep the others waking each other; `SPU_IDLE_HOT_NEWS_LOOK_US=0` gives every
    piece to a sleeper, for a comparison.
  - In the sources since (the night of 6 December): a recognised kernel's read of the
    job table is no longer hashed and remembered (8 KB each time, a quarter of a million
    times a second in the first run). With the two small things above it is compiled
    into the build tree and goes to the phone with the next send. NOT yet run.
- How `SPU_IDLE_HOT_NEWS=1` works (it needs `SPU_IDLE_ONE_HOT=1`; see
  `spu_hot_news_arm` in `runtime/spu/spu_channels.c`). A kernel recognised by the code of
  its idle loop sleeps until a job is queued for it: its four words are watched, and the
  write that raises the job count or gives a list its first job wakes one sleeper, or
  leaves the job to an SPU that is going through its idle loop at that moment. No SPU
  has the watch or polls on a timer; a sleep lasts up to 2 ms
  (`SPU_IDLE_HOT_NEWS_NAP_US`) as a net under a missed piece of news; the watch, its
  pauses and the linger do not apply to such a kernel. It is aimed at both open problems:
  the step from "queued" to "started" (48% of the time between job starts in the
  timeline) and the polling that is most of the SPU threads' CPU.
  - What has been done to it without a phone: compiled with the build's own command and
    `-fsyntax-only` (`syntax_check.py spu_channels.c` in the scratchpad takes the command
    from `ninja -t commands` in `work\BLUS30849\build-android`), and read by a second
    reviewer. The first version had faults that cost a sleep's length each (news given to
    the wrong sleeper, at most two SPUs started for a burst of jobs, a flag set after it
    had been taken, the old watch code still reached for the job-table read); the second
    version is written against that list and was read again (nothing that hangs or loses
    a wake-up found; a job count that dips below 0 for a moment is now compared signed).
    Neither reading found the fault the first run showed (the per-SPU stop flag): it
    was in an address only a run prints.
  - What it can and cannot give (the timeline of 6 December again, `ftrace_step5.py` in
    the scratchpad): a PPU job thread is awake only 7 us (median) between waking and
    waiting again, so it queues the next job at once, and an SPU that is awake still
    starts it only 34 us later. That is the kernel taking a job, not a wake-up: about 18
    MFC commands and a scan of the whole job table (`spu_func_0003F8C8`, 6.7% of all CPU
    samples, about 15 us a scan). So the median round trip (about 90 us) stays; news
    removes the long ones (765 round trips of 250 us or more and 446 other gaps of 150 us
    or more were 56% of the second). Estimate, not a measurement: a block of sound in
    about 4.2 ms of the 5.3 allowed at full clock. Next after it: the table scan.
  - For the next run's timeline: record 24 is an idle kernel fetching the job table (it
    has seen a job count), and a wake record with b = 4 is a job left to an SPU that was
    looking (`include/ps3emu/ps3_ftrace.h`); the `sleeps until a job is queued` line
    also gives the job table's size.
  - The run: settings `BLUS30849.settings.E4-news.txt` in the scratchpad (the pace-round
    settings plus that one line). In the log: one `[spu-hot] spuN sleeps until a job is
    queued` line for each kernel (it was recognised, and where its queues are; all six
    should name the same addresses), and every 5 s `[spu-hot] news:` with what became of
    each piece of news. To compare with the run before: the gaps between job starts in
    `[spu-hot]` (3,581 of 250 to 700 us in 5 s), sound blocks a second (126 in the
    logos), the SPU threads' share of a core (110 to 203%), the cores' idle stops in the
    heat samples (27,000 to 45,000 a second).
  - `SPU_IDLE_HOT_NEWS_PASS=0` stops news that the woken SPU could not use from being
    passed on (a table entry can be limited to some SPUs; whether SSX does that is not
    known), `SPU_IDLE_HOT_NEWS_LOOK_US` (30) is how recent a pass of the idle loop counts
    as "looking".
- In the build tree, NOT yet run: `PS3RECOMP_RSX_SCALE=75` (25 to 100; settings file). The
  renderer holds the game's colour and depth targets at that percentage of the size the
  game asks for (1120x584 as 840x438, 1280x720 as 960x540), and the engine goes on
  counting in the game's pixels: `vk_scaled` and the functions after it in
  `libs/video/rsx_vulkan_backend.c` (in the patch) convert the viewport and the scissor
  at a draw, read-backs, writes into a target and the depth copies, and a pixel program
  that reads its window position gets it in the game's pixels. Why: the 3D scenes wait
  for the GPU. In the run of 20:28 the tutorial took 42 to 46 ms of GPU time a frame, and
  56 to 78 ms once the phone had cut the GPU's clock, nearly all of it in passes into
  1120x584.
  - Checked without a phone: compiled and linked into the build tree; the conversions
    tried in a Python copy over many sizes; read by a second reviewer (nothing that
    breaks the picture, and 100 changes nothing; the two edge faults it found are fixed:
    a one-pixel scissor at the last column came out empty, and the depth-as-colour copy
    was one row larger than its draw); the line put into a pixel program compiles with
    the NDK's `glslc` and the Vulkan SDK's `glslangValidator`.
  - Known limits: exact only where the sizes divide (50 and 75 do for SSX's targets; at
    other values a window position can be a pixel off at the far edge); point sprites
    keep their size in image pixels, so they cover more of the picture; a shadow lookup
    addressed in texels is not converted, and the log then says `a pixel program looks a
    shadow map up in texels`.
  - In the log: `[RSX vulkan] engine: targets held at 75% ...`, and `[RSX gpu]` names the
    passes by their real size (`pass 4 into 840x438`). A line `engine: fragment
    translation failed` would mean the phone's shader compiler refused the inserted line.
- `SPU_IDLE_HOT_NEWS=1` with the one-group fix (convert31, built 20:32), ran once (7 December
  04:20, about 3 minutes, `runs\2026-12-07-run39a`): all six kernels in group 0; gaps of 250 to
  700 us between job starts 225 to 548 in 5 s (3,581 the run before news); sound all 188 blocks a
  second in 28 of the first 38 s, then 48 to 146 and 28 to 92 after 90 s at level 4 (0:35). CPU
  282 to 478% of a core (mean 419%): most pieces of news went to a kernel that was looking, and
  `more wakes`/`passed on` were high (245,000 and 749,000). The player: much smoother at first,
  sound better, both stuttering again as the phone got hotter. Fixes f and g (pack A) are aimed at
  the wakes and the table reads.
- Switch cases translated, in the build since 7 December 04:31 (pack B), NOT yet run.
  `_computed_targets` in `tools/spu_raw_modules.py` (in the patch) makes entries of addresses a job
  program reaches only through a computed jump: the cases of a compiler switch table (`a $N, ..`
  then `bi $N`, a table of offsets from the table's start right after it) and the instruction after
  a `bi $N` with no table (the video decoder's 0xF9C0). Only a `bi` inside a detected function
  counts, and a case in a gap only if it is code up to the next mark (a speech decoder's data
  decodes as `bi` too). For SSX: 1,067 more entries in 210 of 354 programs, all translate, none
  lost, all 210 changed programs compile; a program whose lift fails with them is lifted again
  without. Why: every sound plug-in starts with a parameter switch whose cases were never
  translated (`[interp-trace] spugainfader@010DC`), ten or more interpreter entries a job.
  `work\BLUS30849\spu_modules` and the build tree now hold this; packs from before it are kept
  as `Documents\CellNative\packs\A.cnpack` (6 December 23:52) and `B.cnpack` (with it).
- The morning tests of 7 December (pack A, news settings, one run each, rows in `docs/heat.md`):
  - Test 1, news alone: like run39a. Sound whole in 26 of the first 35 s, 25 to 90 blocks after
    90 s; CPU mean 400%; level 4 at 0:31; GPU 45 to 71 ms a frame in the tutorial. Fixes f and g
    did not cut `more wakes`/`passed on` (284,000 and 805,000).
  - Test 2, `PS3RECOMP_RSX_SCALE=75`: works on the phone (no shader error, passes 840x438) and
    halves the GPU time a frame (25 to 30 ms), 22 to 31 fps. The sound and CPU are as before, and
    the player saw no difference: the stutter is not the GPU.
  - Test 3, `CELLNATIVE_SPERF_CPU_MAX=2`: the service accepted it (cores 0-5 at 2.7 GHz). The
    player found it "smoother less choppy", the first change that felt better; the log shows a
    little more whole sound at 40 to 90 s and level 4 at 0:47 against 0:31 from the same skin
    temperature, the same CPU load. Once hot the phone held the cores as low as in test 1. One
    run: worth repeating, and worth trying level 1.
  - Test 4, the scale and the clock limit together: no better than test 3 (sound whole in 8 of
    the first 38 s against 26, level 4 at 0:35, started 1 C warmer). Not yet run: test 5 (pack B).
- Frame times in the tests' second minute on (`[RSX FPS]`, the present calls): test 1 25.5 fps,
  p95 66 ms, 15 one-second lines with a frame over 100 ms; test 2 (75%) 29.3 fps, p95 45 ms, none;
  test 3 27.0, 62 ms, 13; test 4 25.3, 57 ms, 2. So the scale removed the long hitches at the
  present call, yet the player saw "the same, still stuttering": what they see is either later
  (the compositor; `[RSX shown]` in pack C measures it) or the sound's stutter.
- Found in test 3's second timeline window (75 s in, the phone hot): a sound block every 10.8 ms
  (5.3 allowed) while the SPU threads slept more than half of that second. CORRECTED on 7 December
  afternoon: this note first said 294 job starts a second against 1,693 cool, and drew from it that
  the jobs themselves have to get cheaper. Both figures were wrong: the script divided by the
  timeline file's whole span (11.6 and 61.8 s) instead of the one-second window. The windows hold
  19,684 and 18,137 job starts. See "One conclusion" below for what they do show.
- In the build since 7 December 07:10 (pack C = pack B + this), NOT yet run: an armed kernel no
  longer hashes reads of more than 256 bytes (a job's input, or the kernel taking a job). With news
  armed they end in "a job at work, no sleep" whatever the hash says, and hashing them cost about a
  cycle a byte in every sound job. `SPU_IDLE_HOT_NEWS_HASH_ALL=1` hashes them as before. Compiled
  with the build's own flags, no warning. Packs: `Documents\CellNative\packs\C.cnpack`; the
  queue tests it after pack B with the 2.9 GHz clock limit and then the 2.5 GHz one
  (`BLUS30849.settings.M6-news-cap1.txt`).
- From a sleeping SPU's wake to its job's start (test 3's two timeline windows, cool and hot;
  `ftrace_wake2job.py` in the session's scratchpad): the job table is fetched 1 to 2 us after the
  wake, and the job starts 30 to 34 us after that (median; 90% 55 to 76 us). With about 57 jobs to
  a block of sound that is about 1.9 ms of the 5.3 allowed, spent handing jobs out. Part of it is
  the scan of the 1,024-entry table (0x3F8F8 to 0x3F938, 11 SPU instructions an entry; the
  compiled loop is about 50 ARM instructions an entry, roughly 6 to 12 us a scan depending on the
  clock); the rest is the claim and fetching the job and its program. A native scan in place of
  the lifted one would save perhaps 5% of a block's time when hot: not done, it would replace
  game code that cannot be checked without the phone.
- Packs made on 7 December for the tests after B (all `Documents\CellNative\packs\`): C = B + the
  hash skip + `[RSX shown]` (below); D = A + the hash skip, without the switch cases, built as a
  fallback in case B fails on the phone and to tell the two changes apart. The build tree holds C.
- In pack C, NOT yet run: `[RSX shown]` in the log every 5 s, how long each picture really stayed
  on the screen, from the display's own times (`vkGetPastPresentationTimingGOOGLE`; only with a
  frame cap, which the app sets to 30): pictures shown, how many refreshes each one was held (at
  30 fps on a 120 Hz screen every picture should stay 4), and how many came more than a refresh
  later than asked. `[RSX FPS]` times the present calls, this is what the player sees after the
  compositor, so judder can be measured instead of filmed. `PS3RECOMP_VK_SHOWN=0` turns it off.
  Compiled with the build's own flags, no warning.
- One conclusion, against `docs/next-tests.md` (7 December afternoon; written at the desk from the
  timelines of the morning tests, before any further run; nothing here has run on the phone).
  - The evidence it rests on, recounted from the four morning runs' timeline windows
    (`ftrace_perblock.py` and `ftrace_hops.py` in the session's scratchpad). Each window is one
    second:

    | run | window | clock held to (cores 0-5) | sound blocks | sound jobs a block | other jobs | job starts in all |
    |---|---|---|---|---|---|---|
    | test 1 | logos, 12 s | full | 187 | 100 | 174 | 18,932 |
    | test 1 | 3D scene, 75 s | 61% | 69 | 153 | 4,900 | 15,489 |
    | test 2 | logos | 61 to 88% | 188 | 101 | 180 | 19,242 |
    | test 2 | 3D, 75 s | 61% | 107 | 149 | 501 | 16,411 |
    | test 3 | logos | 80% (the 2.9 GHz limit) | 187 | 104 | 192 | 19,684 |
    | test 3 | 3D, 75 s | 61% | 88 | 149 | 5,045 | 18,137 |
    | test 4 | logos | 80% | 189 | 102 | 293 | 19,608 |
    | test 4 | 3D, 75 s | 49% | 50 | 155 | 4,036 | 11,804 |

    `spusubmix` is 38 a block in every window. The 3D scene adds kinds of sound job (42 against
    36: `spumixer`, shelf and pass filters, `spucompressor1`, `spupan3d`) and the game's own jobs
    (skinning, animation, `module_16E6E00`) on the same six kernels. In test 3 the hops of a
    round trip through the PPU (median, logos at 80% clock against the 3D scene at 61%): the job
    itself 16 against 19 us, event to proxy running 10 against 10, proxy to its post 4 against 3,
    post to a job thread running 8 against 9, job thread running to the next job's start on an
    SPU 37 against 37; the whole round trip 82 against 88. Clocks are from the `[heat]` lines.
    Recounted the same day with `tools/ftrace_perblock.py`: the first count took some jobs' LS
    address for the program's index, and gave 153 to 178 sound jobs a block in the 3D windows.
  - **The explanation.** The six kernels start about 16,000 to 19,000 jobs a second, and the
    rate barely moves between about 60 and 100% of the clock, because a job start costs a hand-off
    time that is mostly not computing: the hops above did not lengthen when the clock fell from
    80 to 61%. What decides whether the sound is whole is how many jobs a block needs. The logos
    and menus need about 100 a block, 19,000 a second for 188 blocks, which just fits (whole sound
    in the first 30 s of every news run). The 3D scene needs about 150 a block, 28,000 to 29,000
    a second, and the game's own jobs take another 4,000 to 5,000 a second (500 in test 2's window) of the same kernels; it
    cannot fit at any clock, and it gets 50 to 107 blocks. Heat cuts into the sound only below
    about half the clock (test 4's window at 49%: 11,800 starts; the freezer run at 27 to 34%:
    31 blocks).
    - It explains the freezer run: the tutorial got 80 to 100 blocks at level 0 and 76 to 100% of
      the clock, about what the 3D windows above get at 61%.
    - It explains why every run "loses its sound as the phone gets hot". The 3D scene starts at
      about the same time after launch as level 4 arrives, so the two were read as one cause. They
      are confounded in every run so far.
    - It explains why news made the logos whole and did not help the tutorial.
    - It explains why the 75% scale and the clock limits left the sound alone.
  - **What this changes in my own notes.** "The jobs themselves have to get cheaper" (from the
    wrong 294 figure) is withdrawn. The job's own run is 16 to 19 us of an 82 to 88 us round trip;
    the hand-off is the rest. The lever is the hand-off, and the number of hand-offs per block.
    The hash skip in pack C cheapens the hand-off side, so it still belongs. A cheaper table scan
    is part of the 37 us step and is still worth having, but it is not "making jobs cheaper".
  - **The competing explanations, the measurement that tells them apart, and what each predicts.**
    1. (above) Hand-off bound, demand set by the scene.
    2. Clock bound: the jobs and hand-offs are computing at a cut clock. The deciding measurement is
       the hops' medians against the clock in the same run. Already in hand from test 3: unchanged
       from 80 to 61%. Explanation 2 predicted them about 30% longer. Against it, and not yet
       repeated.
    3. Run-queue wait, `docs/next-tests.md` test 1: the hand-out threads are runnable but waiting
       for a core. The deciding measurement is `/proc/<tid>/schedstat`'s second field (time
       runnable and not running) for every game thread, each 10 s, beside `[cpu]`. It is not in
       the build yet.
       - Prediction of explanation 1: in the 3D scene the proxy, both job threads and the Audio
         Job Thread each wait less than 30 ms a second, and each SPU kernel less than 60 ms a
         second.
       - Prediction of explanation 3: those four PPU threads together wait 200 ms a second or
         more in the 3D scene (a fifth of the time between job starts), and more there than in
         the logos.
       - The timeline already measures two of its steps: post to job thread running, and event
         to proxy running, both 9 to 10 us median and 17 to 23 us at 90%, cool and hot. Those
         are against explanation 3, but only for those two steps; the SPU side and the tails
         are not covered.
    4. The scene adds work, not chain length (a mix of 1 and 2): the kernels would be busy, not
       waiting. Against it: they slept 43 to 55% of every 3D window (2.6 to 3.3 s of six
       kernel-seconds).
  - **The one test**, a measurement and not a new setting. Test 1's settings, no other change, on the
    next build with the run-queue figure in the log (a change to the log only), one run from a
    cool start, with the timeline's second window in the 3D scene. If that build also carries
    pack C's changes, the logos window has to be compared with test 3's, not test 1's.
    - Explanation 1 predicts, all four together: schedstat as under 3 above; job starts in the
      3D window 15,000 to 19,000 a second whatever the clock between 55 and 100%; 145 to 160 sound
      jobs a block; the round-trip median within 15% of the logos window's.
    - What would change my mind, specifically: a hand-out thread waiting 100 ms a second or more
      (run-queue: test 2 of `docs/next-tests.md`, the cores, comes first); the 37 us step growing
      with 1/clock (clock bound: cheaper code first after all); or a 3D window at full clock with
      150 blocks or more (then the scene's demand is not the limit).
  - **The two documents, where they really disagree and where they describe different things.**
    - The sound: `docs/next-tests.md` reads the freezer run rightly; the sound in the 3D scene
      is not limited by the clock. "Gaps in which nothing runs at all" is a wrong reading: the
      timeline's gaps are time between job starts, and in them the SPU kernel takes the next
      job (the 37 us step: a table scan, a claim, about 18 MFC commands), the proxy and the job
      threads run, and the previous job runs. It is the hand-off, which is running code, mostly
      not clock bound by the hops above. My morning conclusion ("cheaper jobs") was the real
      error, and it came from the miscount.
    - The GPU: the two describe different things, and both hold. The GPU caused the long frame
      hitches (the 75% scale removed every frame over 100 ms in the second minute), so the scale
      is worth keeping for pacing. Nothing in my notes says the GPU makes the heat. The
      deduction that it does not is reasonable but unmeasured: the log has one battery-power
      figure for the whole phone.
    - The heat's shape (six kernels keeping cores 0-5 out of their deeper idle state):
      `docs/next-tests.md` deduces it from my own figures, and I have nothing against it. It is
      a separate question from the sound's, with its own test (the SPU kernels pinned to two
      cores, `CELLNATIVE_CORES_SPU=0-1`).
    - Where the two lists of tests now agree: test 5 there (sound jobs on the PPU) and the
      hand-off cost here are the same lever, fewer or cheaper hand-offs per block. Test 4 there
      (a longer audio lead) cannot help while the 3D scene asks for more than the kernels can
      start; it would only hide short dips.
  - The queue of tests from the morning (packs B to D, the clock levels) is a list of
    variations. By this conclusion it is held until the one test above has run. The queue
    script was stopped on 7 December at 13:00.
  - The run-queue figure, written the same afternoon, NOT yet run: every 5 s after `[cpu]` a line
    `[runq] ms a second each thread was ready but had no core (game threads N in all; * hands
    out jobs): ...`. It lists each thread that waited 1 ms a second or more, and always the
    threads whose name has `Job` or `Audio` in it, marked `*`. Each entry also gives the ms a
    second the thread ran. It comes from `/proc/self/task/<tid>/schedstat` in the report thread
    of `native/android_entry.cpp`; `CELLNATIVE_RUNQ=0` turns it off. If the kernel does not
    keep the figure, the log says `[runq] no run-queue figures` once.
    - Copied to the installed `app\native` and to `%LOCALAPPDATA%\CellNative\tools\native`.
      A convert builds from the second copy; it syncs the first into it at every convert.
    - Compiled with the build's own flags (no new warning) and linked into the build tree
      with `ninja`. The build tree is pack C's state, so the next pack is C plus this line.
- `docs/next-tests.md` test 5 (sound jobs on the PPU), read at the desk on 7 December: none of the
  sound plug-ins has a PPU implementation, so no `PS3_PATCH32` line moves one there. The answer and
  the addresses are under test 5 in that file. Fewer PPU round trips can only come from the runtime.
- The hand-off short-circuit (7 December, at the desk), in the build tree, NOT yet run on the
  phone. With `SPU_HANDOFF_SHORT=1` (settings file; off when unset), the runtime handles the
  kernel's "PPU queue has nodes" event itself where it can, instead of the PPU proxy thread.
  Off, nothing changes.
  - What the PPU does with those nodes, read in the lifted code (one agent read the PPU side,
    the kernel side is from `kernel_dis.txt`):
    - The proxy (`func_00830478`) gets the event (value 0xC0FFEE, data = the manager M). It
      clears the flag at M+0x24C, takes the queue at M+0x240 (`func_0082B204`), and for each
      node calls the function at [[N+8]].
    - The sound's nodes carry the handle release (descriptor 0x01A358D8, `func_011E0C90` ->
      `func_00828EEC`, handle at N+0x20). With the handle's first word 0x80000001 it is a job
      dependency: job+0x20 is counted down, and at 0 job+0x48 is set and the job is queued
      (`func_0082E5A4`). With 2 or 3 it counts a word down and stores a value. With 1 it calls
      a PPU function.
    - The job threads are posted only as waiters of the queue the job lands on (`func_0082EFFC`).
  - What the runtime does: at the kernel's `wrch SPU_WrOutIntrMbox` for that event, under the
    lock-line lock, it reads the whole queue first.
    - It proceeds only if every node is a handle release of kind 0x80000001, 2 or 3, and every
      job it would queue goes to a list (not a table, not a PPU job). Then it does what the PPU
      does, in the same order, including returning each node to its pool, clears the flag, and
      answers the kernel's mailbox with CELL_OK. No PPU thread runs.
    - Otherwise nothing is touched and the event goes as before.
    - After doing the nodes, the event still goes when the queue a job went to has waiters, or
      when the manager's idle check (M+0x248) is armed. The proxy then finds its queue empty and
      runs its sweep, which posts the waiters.
  - Files: `runtime/spu/spu_handoff.h` (the logic), the call in `runtime/spu/spu_channels.c`
    (`spu_handoff_try`), and the test `runtime/spu/tests/test_spu_handoff.c`, all in the patch.
  - Checked without a phone: the test's 15 scenarios (each kind of node, every case left to the
    PPU, a mixed queue, a loop, counters, the pool, waiters, the idle check) all pass against the
    memory the PPU's code would leave. A copy with two wrong expectations fails twice, so the test
    can fail. The integration is compiled with the build's flags (no new warning) and linked into
    the build tree (so the next pack is C, `[runq]` and this). The test builds on this PC with the
    NDK's clang and no C library (the commands are in the test's header).
  - Not checked: that the sound's nodes are of the kinds this handles, and that the jobs go to a
    list. `[spu-handoff]` in the log every 10 s counts the events done here and why the others
    went to the PPU: the first run answers both.
  - What it can give (an estimate, not a measurement): about 30 PPU round trips a block of sound
    in the 3D scene at 80 to 90 us, against 20 to 40 us for a job handed out on the SPU side, so
    about 1.5 to 2 ms of the 10.8 ms a block takes there. More sound, not whole sound.
  - Run it alone, after the one test, not with it: the one test measures the system as it is.
- The one test, run (7 December 17:05, pack E, test 1's settings, `runs6-12-07-run44`; scored
  with `tools/score_runq_test.py`). Not as planned in two ways: it started warm (chip 43.8 C, skin
  38.5 C), and the player reached the tutorial only at about 2:13, so the timeline's 75 s window fell
  in the menus (37 kinds of sound job, 88 a block, 181 blocks). Predictions b, c and d need a 3D
  window and are NOT scored by this run. The `[runq]` lines cover the whole run, so a and
  explanation 3 are (`--at-3d 180`, the tutorial's lines).
  - Result: prediction a of explanation 1 is wrong, and the run-queue wait is real.
    - At full clock in the logos (8 to 28 s, sound whole), the four hand-out threads already
      wait 100 to 180 ms a second together, up to 36 to 62 ms each (prediction: each under 30).
      The six SPU kernels wait 270 to 490 ms a second together, 80 to 150 ms the busiest.
    - In the menus at 55 to 61% of the clock: the four 175 to 260, the six kernels 400 to 520.
    - In the tutorial at 28 to 49%: the four 215 to 527 (mean 428 around 3:00; each job thread
      97 to 126, the Audio Job Thread 126, the proxy 80), the six kernels 450 to 1,130.
    - So explanation 3's written prediction holds (200 ms a second or more in the 3D scene, and
      more than in the logos), and one of the mind-changers fired (a hand-out thread at 100 ms a
      second or more). But the tutorial ran at 28 to 49% of the clock, below the 55% the
      predictions assumed, so clock and scene are confounded there again. The clean part is the
      logos: every thread waits for a core even at full clock with the sound whole.
    - The figures are means over 5 s from `/proc/self/task/<tid>/schedstat`. They say how long a
      thread was ready and had no core, not when in the chain it happened.
  - It is not "the hand-out threads wait while the kernels don't" (what `docs/next-tests.md` test
    1 called contention): every busy game thread waits, the SPU kernels most. The game's runnable
    threads ask for more cores than they get: the kernels run 270 to 500 ms a second each, the
    renderer (`LoopRender`) 100 to 150 and waits 25 to 190, the Java side (`Thread-4`) about 60.
  - What it changes: the 37 us step and the round trip's tails include run-queue wait. The
    hand-off short-circuit is still worth its own run (it removes a PPU thread from each round
    trip), but the first lever is now the one both documents name next: `docs/next-tests.md`
    test 2, the SPU kernels apart from the PPU threads (`CELLNATIVE_CORES_SPU=0-3`, which exists,
    then a lower priority for the kernels, which does not exist yet). One test at a time, its
    predictions written first. The 3D window still has to be caught: the second window should be
    at about 150 s for a player who goes straight to the tutorial (`PS3_FTRACE_AGAIN_S=150`).
  - Fixed in the scoring script after the run (not in the predictions): its hand-out set took
    every `*` thread, including `SDLAudioP2` and `EAAudioCore`; it now takes only the four the
    predictions name. `--at-3d SECONDS` reads the run-queue figures for the 3D scene from around
    that time.
- The next test, written before it runs (7 December evening): `docs/next-tests.md` test 2, the
  SPU kernels apart from the PPU threads. One change: `CELLNATIVE_CORES_SPU=0-3` (the six SPU
  kernels on cores 0-3) with `CELLNATIVE_CORES=4-7` (every other game thread on 4-7; without it
  the PPU threads could still land on 0-3). Everything else as the one test (test 1's settings,
  pack E), the second timeline window at 150 s (`PS3_FTRACE_AGAIN_S=150`) to catch the tutorial,
  from a cool start (chip 37.5 C, skin 36 C or less). Compared with run44 (the one test).
  - The explanation it tests: the hand-out threads wait for a core because the six kernels take
    the cores they need (the kernels run 270 to 500 ms a second each). Kept apart, the PPU threads
    share cores 4-7 with the renderer and each other only.
  - Predictions if that is right (all at full clock, in the logos, 8 to 28 s, where run44 had
    sound whole and the clock was not cut):
    a. the four hand-out threads together wait under 60 ms a second (run44: 100 to 180), none
       more than 25 (run44: up to 62);
    b. the timeline's logos window: the round trip's median under 65 us (run44: 72), and the step
       from the post to a job thread running at 90% under run44's;
    c. the SPU kernels' wait may rise (six threads on four cores): no prediction on it, but if the
       step from a job thread running to the next job's start (run44: 32 us median in the logos)
       grows by more than the PPU side's hops shrink, the round trip will not fall, and b fails.
  - In the tutorial (the 150 s window and `[runq]` there): the hand-out threads' wait under half
    of run44's at the same clock (run44: 215 to 527 together at 28 to 49%). Sound blocks a second
    compared at the same clock level from the `[heat]` lines only (the clock is not under control).
  - What would say the explanation is wrong: the four still wait 100 ms a second or more together
    at full clock in the logos. Then they wait on each other, the renderer and the other PPU
    threads (707 game threads in all), not on the kernels, and test 2's lower kernel priority
    would not help either.
  - What would say the wait is real but not the limit: a and b hold, but the tutorial's sound at
    the same clock does not improve.
  - Heat is not this test's question (that is `CELLNATIVE_CORES_SPU=0-1`), but the row in
    `docs/heat.md` gets written as always.
- Test 2, run (7 December 17:22, `runs6-12-07-run45`; one run, a cool start at chip 36.7 C,
  skin 33.8 C; the player went straight to the tutorial, so the 150 s window caught it: 85 blocks,
  146 sound jobs a block, 17,270 job starts, at 61% of the clock).
  - Scored against what was written before it:
    - a. WRONG, the other way: at full clock in the logos the four hand-out threads waited 281 to
      402 ms a second together (run44: 101 to 180), the busiest 113 to 184 (the proxy and a job
      thread). The SPU kernels, alone on 0-3, waited about as before (300 to 400 together) but
      each less at its peak (53 to 69 against 82 to 154).
    - b. Held, narrowly: the round trip's median in the logos 64 us (run44 72; predicted under
      65), post to job thread running at 90% 14 us (17). Most of the gain is in step 5 (job thread
      running to the next job's start, 28 against 32 us), the SPU side.
    - The tutorial: the four's wait at the same clock (28%) 424 to 514 against 347 to 527, not
      under half. Sound blocks at the same clock as run44 (28%: 27 to 84 against 30 to 76; at 61%:
      75 to 90, as the morning's 3D windows at 61% had 69 to 107). No gain in the sound.
    - The written refutation fired: the four still wait 100 ms a second or more at full clock. So
      "the hand-out threads wait because the kernels take their cores" is wrong as stated. With
      the PPU side held to four cores (it had eight), its threads crowd each other and the
      renderer.
  - What this says about `[runq]` itself: the wait it counts and the chain's own hops do not
    move together. The four waited twice as long in all, yet the hops in the chain (event to proxy
    running, post to job thread running: 7 to 9 us median) did not lengthen, and the round trip
    shortened. `[runq]` counts every wake of a thread, and these threads also wake from timed
    semaphore waits (at most 1 ms each) that are not on the chain. It measures crowding, not
    the chain's delay. Run44's reading ("the 37 us step and the tails include run-queue wait")
    is therefore not shown; the hops are the measure of the chain.
  - Unexpected, and the largest effect in the run: the picture. In the tutorial the game drew a
    steady 30 fps at every clock level (lowest tenth of the 1-s lines 28.9 to 30.0; run44 at the
    same 28% clock 25.2, lowest tenth 21.7, and 11.5 to 18 at 43 to 49%). `[RSX shown]` (first time
    read): 29.9 pictures a second reached the screen, 92% of them held exactly 8 refreshes of 4.17
    ms (the even pace for 30 fps), against run44's 22.6 a second with 24% held 8 and 60% held 9 or
    more. No `[RSX FPS]` line in run45's tutorial had a frame over 100 ms.
    - Why, a guess not a measurement: the renderer (`LoopRender`, `rsx render`) and the PPU
      threads on 4-7 include the two fastest cores (6-7, up to 4.7 GHz), which the SPU kernels no
      longer take.
    - Caveats: one run; it started 5 C cooler; run44 spent its first 2 minutes in the menus (the
      3D background is GPU-bound) and reached the tutorial at a different point. The comparison at
      the same clock (28%) is the fairest one and still shows 30 against 25 fps. The player's
      impression of the run is not recorded yet.
  - Next, one at a time: the same settings again, to see whether the picture holds (a repeat, not
    a new setting). Predictions for the repeat: the tutorial at 29 fps or more in the median at
    every clock level, 85% or more of the pictures held exactly 8 refreshes; the sound as in run45
    (no gain). If the picture falls back to run44's, run45 was the start temperature or the scene.
- Test 2 repeated (7 December 17:43, `runs6-12-07-run46`; cool start, chip 30.4 C, skin 33.1
  C; straight to the tutorial, 4:40). The picture held:
  - Predictions for the repeat: the tutorial's median 29 fps or more at every clock level held
    (30.0 at 43, 49, 55 and 61%; lowest tenth 28.6 to 29.3; no frame over 100 ms in any line).
    85% or more held exactly 8 refreshes did NOT hold: 76% (run45 92%, run44 24%); 11% were held 9
    or more and 9% 6 or fewer. The sound as in run45 held: whole in most of the first 42 s, then
    35 to 118 blocks a second in the tutorial.
  - The player: "sound was good at first then started getting choppier. gameplay is much
    smoother", and "phone feels cooler".
  - Heat, three runs from different starts (so not settled): level 4 at 1:04 (run45 0:47, run44
    0:27 from a warm start), and the cores were never held below 43% in 4:40 (run45 fell to 28%
    twice, run44 sat at 28% through the tutorial). Skin peak 50.5 C as before, 43.9 C at the end
    (44.5 and 45.5). CPU mean 362% (366, 385).
  - So the SPU kernels on 0-3 and the rest on 4-7 are the first change since news that the player
    can see, in the picture and not in the sound. Two runs, both cool starts. It is a setting,
    not a default yet: making it one is the user's call. The heat side's own test
    (`CELLNATIVE_CORES_SPU=0-1`) and the hand-off short-circuit (for the sound) are each still to
    run on their own.
- The next test, written before it runs (7 December evening): the hand-off short-circuit alone on
  top of the core split. Settings: run45/run46's (`CELLNATIVE_CORES_SPU=0-3`,
  `CELLNATIVE_CORES=4-7`, news, the 150 s window) plus `SPU_HANDOFF_SHORT=1`; pack E, nothing
  rebuilt. Compared with run45 and run46. Cool start, straight to the tutorial.
  - First question, which only a run answers: are the sound's nodes of the kinds it handles? The
    `[spu-handoff]` lines every 10 s say how many events were done in the runtime and why the
    rest went to the PPU.
    - If they are: 50% or more of the events done here. In the timeline, the round trips through
      the proxy (event, then the proxy's post) fall to half or fewer of run45's in the same
      window, and the 3D window's median time between a sound job's start and the next one's
      falls (run45 3D round trip: 91 us median).
    - If they are not: nearly all left to the PPU under one reason ("another kind of node" or "a
      PPU call"), nothing else changes, and the run is a control for the two before it.
  - If they are, for the sound: 10 to 20% more blocks a second in the tutorial at the same clock
    level than run45/run46 (the estimate was 1.5 to 2 ms of a 10.8 ms block). Not whole sound.
  - The picture: as in run45/run46 (median 30 fps at each clock level). A drop would be a cost of
    this change.
  - What would show it is wrong: the sound stopping for good or the game hanging (a node done
    wrong leaves a job that never starts, or one started twice), a `[crash]` line, or the sound
    worse than run45/run46 at the same clock.
- The short-circuit's run (7 December 18:06, `runs6-12-07-run47`, the core split +
  `SPU_HANDOFF_SHORT=1`; cool start, straight to the tutorial, 3:15):
  - The first question answered: the sound's nodes are NOT of the kind it handles. Every 10 s,
    done here 0; 13,900 to 58,000 events left to the PPU, all as "another kind of node" (the
    queue's first node does not carry descriptor 0x01A358D8). So the reading of the PPU side was
    wrong for these nodes, or the descriptor is another one. The run is a third run of the core
    split, with the short-circuit only looking (reads under the lock-line lock, no writes).
  - Something new in it: two stretches with no sound at all, 1:30 to 2:00 and 2:28 to 2:49 (no
    `[audio-feed]` line: not one block with sound in the second), while the sound jobs went on
    running (`[spu-jobs]`: 135,000 claims in 10 s, `spusubmix` among them). run45 and run46 (the
    same settings without the short-circuit) had none. The short-circuit's path in this run only
    read memory and took the lock-line lock for a moment at each event, so it is an unlikely
    cause, but one run cannot rule it out. Whether the game was paused or in a quiet part is not
    known. The player heard the sound stop and come back, and found it "not choppy anymore"
    after; the log shows 26 to 83 blocks of 188 a second then, as before.
  - The picture: 29.6 to 30 fps median at every clock in the tutorial, 28.1 pictures a second on
    the screen, 67% held exactly 8 refreshes (run45 88%, run46 77%, counted from 50 s on).
  - Heat: level 4 at 1:20 (run46 1:04, run45 0:47), skin peak 49.4 C, the lowest of the day; the
    player: "phone feels cooler than the other runs". The silent stretches and the start
    temperature (skin 31.5 C) are in the way of reading more into it.
  - Added at the desk after the run, in the build tree, NOT yet run: with `SPU_HANDOFF_SHORT` on,
    every 10 s a second line `[spu-handoff] the other kinds, by the queue's first node
    (descriptor -> function, handle's first word: times)`. The next run with it names the
    descriptor the sound's nodes really carry, and the lifted function it calls, to read next.
- The next run, written before it (7 December evening): pack F (pack E + the kinds line), the same
  settings as run47 (the core split + `SPU_HANDOFF_SHORT=1`). Cool start, straight to the tutorial.
  - Expected: the kinds line names one or two descriptors that cover 90% or more of the first
    nodes, the same in the logos and the tutorial. One descriptor whose handle's first word is
    0x80000001 would mean the release is right and only the descriptor differs (a second copy of
    the same function); a function other than 0x011E0C90 means a node kind not read yet.
  - The silent stretches: if they come back in this run, the short-circuit's looking (the lock at
    each event) is the first suspect, and the next run goes without it. If they do not, run47's
    were the game's own (a pause or a quiet part) or chance.
  - Picture and heat as in run45 to run47 (30 fps in the tutorial; nothing in this build changes
    them).
- Changed by the user before that run: the heat test comes first (7 December evening, written
  before it runs). Settings: run45/run46's (the core split, no short-circuit), with the six SPU
  kernels on cores 0-1 instead of 0-3 (`CELLNATIVE_CORES_SPU=0-1`, `CELLNATIVE_CORES=4-7`).
  Cores 2-3 then have no game thread. Pack F is on the phone (pack E + the kinds line, which
  prints only with `SPU_HANDOFF_SHORT`), so it is the same code for this run. Cool start,
  straight to the tutorial. Compared with run45 and run46.
  - The question (the heat deduction in `docs/next-tests.md`): do two saturated cores and two empty
    ones make less heat than six cores kept half busy and out of their deeper idle state?
  - Predictions if the deduction is right:
    - `tools/heat.py` samples: cores 2-3 in their deeper idle state 50% of the time or more after
      the first 10 s (with the kernels spread over 0-5, cores 0-5 got 0 to 3%);
    - level 4 later than run46's 1:04 from a start no warmer, and the skin's peak under run46's
      50.5 C; the cores held to a higher clock in the tutorial than run45/run46 at the same time
      after launch.
  - What it will cost, expected: the sound. Six kernels on two cores wait for a core far more
    (run45: about 50 to 70 ms a second each on four cores): sound whole in fewer of the first 30 s
    than run45/run46, and fewer blocks a second in the tutorial at the same clock.
  - The picture: the renderer stays on 4-7, so 30 fps in the tutorial as in run45/run46. A drop
    would mean the kernels' lack of cores holds up the frame (the game's own jobs, skinning and
    animation, run on the same kernels).
  - What would say the deduction is wrong: cores 2-3 do get their deeper idle state but level 4
    comes as early and the skin peaks as high: then the cores' idle state is not where the heat is.
- The heat test, run (7 December 18:25, `runs6-12-07-run48`; pack F, the SPU kernels on cores
  0-1, the rest on 4-7; a start as run46's, skin 33.1 C; straight to the tutorial, 4:40).
  - The deduction was not tested, because its first step did not happen: no core of 0-5 got its
    deeper idle state while the game ran (0.0 to 0.2% of the time, averaged over the six, from 10 s
    on), although cores 2-3 had no game thread. Before the game started the same cores were in it
    60% of the time. So something keeps the whole group out of its deeper state during the game:
    other threads of the phone on cores 2-3, or a request for short wake-up latency (game mode, the
    performance-hint session, the system's own) that holds every core of the group in WFI.
    Which one is not known. `tools/heat.py` gave only the group's average; it now also writes each
    core's own share (`deep_cpuN`, the last columns), so the next run with it tells the two apart.
  - Heat against run46 (same skin at the start): level 4 at 0:55 against 1:04, skin peak 50.6 C
    against 50.5. No better, as the player felt ("felt hotter then cooled off"). CPU 298% of a
    core against 362%: the kernels did less because they waited, not because less was asked.
  - The cost, as predicted: the six SPU threads waited 425 to 445 ms a second each for a core;
    sound whole in 12 of the first 30 s (run45 21, run46 14), median 50 blocks a second from 1:00
    (76, 65).
  - The picture held, as predicted: 29.8 to 30 fps median at every clock, 79% of pictures held
    exactly 8 refreshes. The game's own jobs on the kernels did not hold up the frame.
  - So for the heat: putting the work on fewer cores does nothing while the cores cannot reach
    their deeper state at all. What keeps them out is the next question, and it is a reading
    (the per-core columns, and the phone's latency requests), not a setting to try.
- Pack F's run (7 December 18:41, `runs6-12-07-run49`; the core split + `SPU_HANDOFF_SHORT=1`,
  cool start, the tutorial from 1:25, 4:40):
  - The sound's nodes, named: descriptor 0x01A358F0, whose function is `func_0082C028`, on 46,000 to
    58,000 events in 10 s (every one but a handful; the rest 0x01A35908 -> `func_0082EA44`). The
    word at N+0x20 is 0 on them. The prediction (one or two descriptors, 90% or more) held; the
    descriptor is not the one read from the PPU side.
  - What `func_0082C028` does (read in the lifted code, called with the node): if the byte at
    N+0x21 is set, `sys_semaphore_post` (syscall 0x5E) of the semaphore whose id is at N+0x28, by
    1. Nothing else. Its neighbour `func_0082C060` also sets the byte at N+0x20 to 1 first. So a
    sound job's end does not release a dependent job: it wakes a PPU thread that waits for that
    job, and that thread queues the next one. The PPU thread is in the chain by the game's design,
    and no short-circuit can take it out.
  - What the runtime could still take out: the proxy's hop. Posting that semaphore from the SPU
    thread at the kernel's event, instead of the proxy doing it, saves event -> proxy running ->
    its post (9 + 3 to 4 us median of a 64 to 91 us round trip; about 13 us, 15%). With about 30
    round trips a block, 0.4 ms of the 10.8 ms a block takes in the tutorial: about 4% more sound.
    Small. The big steps are the waiting PPU thread's own (post to it running, 7 to 11 us) and
    from it running to the next job's start on an SPU (28 to 41 us).
  - The silent stretches of run47 did not come back (none in the tutorial), with the same
    settings. So they were the game's own or chance, not the short-circuit's looking.
  - Heat: level 4 never came (level 3 from 1:17), skin peak 46.1 C, the lowest of the day. Yet the
    cores were held to 31% at 0:50 with the phone at level 0, and to 28 to 61% after: the clocks
    were limited by something other than the thermal level. Nothing in the settings differs from
    run47 (level 4 at 1:20, skin 49.4 C). Not explained; one run.
  - Per-core idle (the new `deep_cpuN` columns, first run with them): cores 0-5 each in their
    deeper idle state 0.0 to 0.7% of the time, cores 6-7 2 to 68%. Every core of 0-5 had game
    threads in this run (SPU kernels on 0-3, PPU threads may use 4-5), so it does not yet say
    whether an empty core of 0-5 would get there; run48's settings with these columns would.
  - The picture: 27.9 to 30 fps median at most clock levels in the tutorial, one level (61%, 15
    lines) at 18.9; 28.0 pictures a second on screen, 62% held exactly 8 refreshes. A little
    under run45/run46.
- The core split is the default (7 December evening, at the user's word; in the build tree and
  pack G, NOT yet run as a default). `core_split_default` in `native/android_entry.cpp`: on a phone
  with 8 cores whose cores 6 and 7 are faster than core 0 (the Fold8: 3.63 GHz for 0-5, 4.74 for
  6-7), the game's threads are kept to cores 4-7 and the SPU threads to 0-3, as if
  `CELLNATIVE_CORES=4-7` and `CELLNATIVE_CORES_SPU=0-3` were set. A setting for either still wins;
  `CELLNATIVE_CORE_SPLIT=0` turns the default off. The log says `the core split (the default on
  this phone)`. Why: run45, run46, run47, run49 held 28 to 30 fps in the tutorial at most clock
  levels, against 11 to 25 without it (run44); the player found the gameplay "much smoother".
  It costs nothing measured in the sound, and does not help the heat.
  - Ran once as the default (pack G, the user's own start just after the install, about 5 minutes,
    no core line in the settings): the log said `the core split (the default on this phone)`, the
    game's threads on 4-7, the SPU threads on 0-3. From 1:30 on: median 29.3 fps, lowest tenth
    24.3, 28.1 pictures a second on the screen, 54% held exactly 8 refreshes. Not a cool start.
- The heat reading, written before it runs (7 December evening): run48's settings again (SPU
  kernels on cores 0-1, the rest on 4-7, so cores 2-3 have no game thread), now with the per-core
  columns of `tools/heat.py` and a sampler (`idle_sampler.sh` in the session's scratchpad) that
  every 5 s records each core's deep-idle counters (`cpuidle/state1`: usage, above, below,
  rejected) and which threads were running on cores 2 and 3. A reading, not a fix.
  - Read on the phone before it: cores 0-5 have one deeper state, named `medium-cluster0`
    (latency 222 us, residency 560 us); cores 6-7 `large-cluster1` (302, 686). None is disabled,
    and the cores' own latency limit (`pm_qos_resume_latency_us`) is 0, no limit.
  - What each answer looks like:
    1. The state is the whole group's (one busy core keeps the other five out): cores 2-3 show
       idle (WFI) time but almost no deep time, and their `rejected` or `above` counts climb with
       the idle visits. Then no placement inside 0-5 can give a core its deeper state while the
       kernels run, and the heat question is how busy the group is, not where.
    2. Other threads of the phone keep cores 2-3 awake: the sampler shows them running there
       often (system_server, audio, the compositor), and cores 2-3 are busy far more than idle.
    3. A wake-up latency request from outside the cores' own limit (game mode, the hint
       session): cores 2-3 idle in WFI with `usage` of state1 near 0 and `rejected` near 0
       (the governor never asks for it). Then `CELLNATIVE_ADPF=0` is the next run.
  - My expectation: 1. The state's name says cluster.
- The heat reading, run (7 December 19:28, `runs6-12-07-run50`; run48's settings on pack G, cool
  start, the tutorial, 4:30; `idle_samples.txt` beside the log):
  - Cores 2 and 3 had no game thread and little else: in 42 samples over 270 s the sampler saw a
    thread running there 1 to 5 times each (Samsung's game service `gos`, the display's commit
    thread, the compositor, `systemui`, audio); a kernel thread `[adci_thread]` listed in every
    sample is asleep in D state (2 context switches in its life), not running.
  - Yet their deeper state was hardly used: entered 5 to 6 times a second, 1.2% of the time;
    `rejected` 0, `above` (woke before its residency) about 1 a second. Cores 0, 1, 4 and 5 never
    entered it. Cores 6-7 did, 31 and 66 times a second, 14 and 32% of the time.
  - Against the three answers written before it:
    - 3 (a wake-up latency request) is unlikely as a system-wide one: cores 6-7 enter a deeper
      state whose latency (302 us) is longer than cores 0-5's (222 us), so no request below 302 us
      held, and the cores' own limit is 0. A request aimed at cluster 0 only is not excluded.
    - 2 (other threads keep 2-3 awake) is not it: hardly anything ran there.
    - 1 (the state is the group's) fits in a form not predicted: not refused (`rejected` 0) but
      seldom chosen. The idle governor (`qcom-cpu-lpm`) offers `medium-cluster0` to a core of
      cluster 0 only rarely while the cluster's other cores are busy. Read, not proven: the
      governor's own reasons are not readable over USB.
  - What this means for the heat: placing threads inside cores 0-5 cannot give any of them the
    deeper state while the game runs. The heat follows how busy cluster 0 is and at what clock.
    The levers left are less work on it (the kernels' polling, the hand-off) and a lower clock
    (Samsung's service: `CELLNATIVE_SPERF_CPU_MAX=2` was the first change the player found
    smoother, morning test 3). A run with `CELLNATIVE_ADPF=0` would rule out a cluster-only
    request from the app's own hint session; not run.
  - Heat in this run: level 4 never came (the second run in a row; run49 the same), skin peak
    45.7 C. The evening runs have been cooler than the afternoon's from similar starts; the
    room's temperature is not recorded.
- The next run, written before it (7 December evening, the user's choice): the core split (the
  default, pack G) with Samsung's clock limit at level 2 (`CELLNATIVE_SPERF_CPU_MAX=2`: cores 0-5 to
  2899 MHz of 3628, cores 6-7 to 2880 of 4742). The news settings otherwise, no core lines. Compared
  with run45 and run46 (the split without the limit) and morning test 3 (the limit without the
  split). Cool start, straight to the tutorial.
  - Heat: level 4 later than run46's 1:04 from a start no warmer (or not at all, as in run49 and
    run50), skin peak under 50.5 C, and the cores held higher in the tutorial than run45/run46's 28
    to 61% (the limit asks the cluster for less from the start, so the phone has less to cut).
  - The picture: the limit also takes cores 6-7, where the renderer now runs, from 4.7 to 2.9 GHz.
    If the renderer needs them, the tutorial falls under 28 fps median; expected: 28 to 30, as the
    frame waits mostly on the GPU (16 to 23 ms a frame of GPU wait in run45/run46).
  - The sound: about as run45/run46 at the same clock; the limit itself changed little in test 3.
  - What would say the limit does not help the heat: level 4 as early as run46 and the skin as high,
    with the cores held as low in the second minute.
- The core split with the 2.9 GHz limit, run (7 December 19:45, `runs6-12-07-run51`, pack G,
  cool start, the tutorial, 4:40):
  - Heat, as predicted and more: level 2 at most (level 3 and 4 never), skin peak 43.2 C, the day's
    lowest. But not by the cores being held higher: from 1:05 to the end cores 0-5 were held to 28%
    of their clock and cores 6-7 to 21%, lower than run45/run46 (28 to 61%). The limit the app asked
    for (2.9 GHz) was not what held them; the phone's own control went lower, at heat level 2. So
    the heat level is not the measure of what the phone does to the clocks: run49 and run50 were
    also held to 28 to 31% without level 4.
  - The cost: the picture fell to a 26.4 fps median in the tutorial (lowest tenth 23.9), 26.2
    pictures a second on the screen, 55% held exactly 8 refreshes (run45/run46: 30 fps, 77 to 89%).
    The prediction (28 to 30) failed. The sound fell to a median 34 blocks a second from 1:00
    (65 to 76), whole in 10 of the first 30 s.
  - So the clock limit buys a cool phone with a slower game: at 28% the game cannot keep 30 fps or
    its sound. Not a setting to keep. Morning test 3 (the limit without the split) felt smoother to
    the player then; with the split it is worse than the split alone.
  - The settings file on the phone was put back to the news settings with no core lines and no
    limit (the core split by default).
- Cutting the SPU threads' work, first step (7 December evening, at the desk; NOT yet run in the
  game). Where the CPU went in run51 (one run's own profile, `prof_diff.py` in the scratchpad):
  SPU threads 47% of all samples, PPU threads 38%, the renderer 12%. The biggest single item is the
  job kernel's table scan (`spu_func_0003F8C8`, 8.0% of all samples), then `syscall` in the PPU's
  "Job Manager" (5.8%), `spu_func_000034F8` (3.5%, a job program), `spu_step` 1.7%,
  `spu_idle_after_cmd` 1.7%, `spu_wrch` 1.5%, `spu_drain_call` 1.5%, `spu_module_claim` 1.2%,
  `sched_yield` 1.2%.
  - The faster scan: `runtime/spu/spu_jm_scan.h` (in the patch). The lifter puts a call to
    `spu_jm_scan_fast` at the head of the kernel's scan loop (0x3F8F8 to 0x3F938, matched by its
    17 instruction words, `_JM_SCAN_LOOP` in `tools/spu_lifter.py`). It tests each 8-byte entry in
    plain C (free mark, then this SPU's mask) and runs the lifted loop body only for the entries
    that pass both, the last one that passed the first, and the last entry, so every register ends
    as the lifted loop leaves it, in all four lanes. It declines (the lifted loop runs) with
    interrupts on, an LS read diagnostic armed, or a length that is not whole entries.
    `SPU_JM_SCAN=0` (settings file) turns it off; `CELLNATIVE_JM_SCAN=0` in the converter's
    environment leaves the hook out of the lifted code. The log says `[spu-jm-scan] the job
    kernel's table scan runs the faster way` once and every 10 s how many scans ran it, how many
    entries each, and how many were left to the lifted loop.
  - Checked on the phone, outside the game: `runtime/spu/tests/test_spu_jm_scan.c` (in the patch;
    built with the NDK's clang, run over adb) compares it with the lifted loop on 20,000 random
    tables (1 to 1,100 entries, starts on any 4-byte boundary, free and foreign entries, equal
    keys, a job in the last entry), all 128 registers and the local store: 0 differences. A copy
    with one step removed (the last entry that passed the first test not run) fails 4,861 times,
    so the test can fail. Timed on cores 0-3 with a table of 1,024 entries, 0 to 8% of them busy:
    4.3 to 4.7 us a scan lifted, 1.4 to 1.6 us the faster way.
  - What it can give, an estimate: about two thirds of 8% of the game's CPU samples, so about 5%
    of the CPU and a few us off each job hand-off (the scan is part of the 28 to 41 us step from a
    job thread running to the next job's start). Not whole sound by itself.
  - Pack H (pack G + this) was converted with the phone on USB; the convert lifts the kernel and
    the job programs again (the lifter changed).
- Pack H's run, written before it (7 December evening): pack H, the plain settings on the phone (news,
  the core split by default, the timeline's second window at 150 s), cool start, straight to the
  tutorial. Compared with run46 (the same settings on pack E plus core lines) and the pack G default run.
  - In the log: `[spu-jm-scan] ... runs the faster way` once, and every 10 s thousands of scans the
    faster way (1,024 entries each, a handful run as lifted) with few or none left to the lifted loop.
    Many left would mean the kernel scans with interrupts on, and the change does little.
  - The profile (pulled before and after): `spu_func_0003F8C8` under 3% of all samples (8.0% in
    run51), and no new item of 1% or more from the change.
  - The timeline's logos window: the step from a job thread running to the next job's start a few us
    shorter than run45's 28 us median (the scan is about 3 us cheaper at full clock).
  - CPU, heat, sound and picture: as run46 within its spread. A gain of about 5% of the CPU cannot be
    told from one run's spread; this run is for the first three points and for "nothing broke".
  - What would show it wrong: a `[crash]`, the game hanging, the sound stopping for good, or jobs not
    starting (a scan that picks the wrong job, or none).
- Pack H's run (7 December 20:18, `runs6-12-07-run52`; plain settings, cool start, 2:13, no
  fault; the player stopped early to suggest a run without sound):
  - The faster scan ran everywhere: every 10 s 340,000 to 2,100,000 scans the faster way, 1,024
    entries each, 2.0 to 2.1 entries run as lifted, 0 left to the lifted loop. No hang, the sound
    went on (26 to 39 blocks a second at 2:10 at level 4, as before).
  - `spu_func_0003F8C8` (the scan is inlined into it, so it carries the faster scan too) 6.0% of all
    samples against 8.0% in run51: less than predicted (under 3%). The reason is in the counts: the
    kernels scan 150,000 to 210,000 times a second in the logos, about ten scans for every job start,
    so even at 1.5 us a scan that is a quarter of a core. The next cut is fewer scans, not cheaper ones.
  - Heat and CPU within the spread (level 4 at 0:50, skin peak 49.2 C, CPU 332%); the run was too
    short for the tutorial's comparison.
- The run without sound, written before it (7 December evening, the user's idea): pack H, the plain
  settings plus `PS3_NO_AUDIO=1` (`cellAudioInit` answers "not initialised", so the game should take
  its silent path). Cool start, straight to the tutorial. Compared with run45/run46 and run52.
  - The question: how much of the CPU and heat is the sound chain?
  - First, whether SSX runs at all without audio: `[cellAudio] PS3_NO_AUDIO` in the log, then the
    logos, menus and tutorial as before. A stall at the start would end the test.
  - If the sound chain is most of the SPU work (my expectation): the job kernels' scans and job starts
    fall to a tenth or less (the logos had 18,000 to 19,000 sound jobs a second against 200 others),
    the SPU threads under half of their 150 to 200% of a core, CPU mean under 250% (run46 362%,
    run52 332%), level 4 much later or not at all, the skin peak under 46 C.
  - The picture: the tutorial at 30 fps as with the core split (it already was), and the 3D scenes'
    GPU time unchanged: the sound does not touch the GPU.
  - What would say the sound is not the main load: CPU within 15% of run46's and level 4 as early.
- The run without sound (7 December 20:27, `runs6-12-07-run53`): SSX does not take a silent path.
  It ignores the failed `cellAudioInit`, goes on to set its notify queue and start port 0, and then
  waits for audio events that never come: a black screen at 30 fps (the renderer presenting an empty
  frame, 2.6 ms of GPU), the SPU kernels asleep 94% of the time. So the sound cannot be switched off
  from outside without the game waiting for it; the question (how much of the load is the sound
  chain) needs another way, for example the job timeline's share of sound jobs, which is already
  known (about 19,000 of 19,200 job starts a second in the logos). The settings went back to the
  plain ones.
- Why the game stutters at a steady 30 fps (7 December evening, at the desk, from run45/run46/run52's
  logs and run46's timeline window at 150 s in the tutorial; no new run):
  - The averages hide it: in most seconds one frame takes 50 to 70 ms (run46: 185 of 279 seconds had a
    frame over 50 ms, run45 92 of 233, run52 71 of 132; `[RSX FPS]` max_ms), and the frames after it
    are short to catch up, so the second still counts 30. On the screen 13% of pictures were held 9
    refreshes or more and 10% 6 or fewer (run46, `[RSX shown]`).
  - Not the GPU: a frame over 50 ms came in 76% of the seconds with under 20 ms of GPU time a frame,
    and in 58% of those with 20 to 25 ms.
  - The game's frames come in pairs. Flip requests in the window, in ms apart: 24 43 24 83 20 81 18 67
    15 72 25 79 ... After every second flip the render thread (`FGGameRender`) waits 47 to 64 ms in
    `func_00736E08` at 0x736ECC: a loop that reads a counter in memory ([[obj+0x1398]]) and sleeps
    250 us (syscall 0x8D) until it reaches the value it needs. The counter is written by the RSX as it
    walks the game's command stream (a label), so it is the game keeping at most two frames ahead of
    the GPU.
  - During those waits the RSX walks nothing: no drain pass from 236 to 294 ms and from 147 to 180 ms
    of the window. The walker is in the present: it waits for the GPU (`vk_present_complete_locked`,
    13 to 15 ms a frame in `[RSX wait]`) and then sleeps in the frame cap (`vk_fps_cap_wait`, on the
    walker's own thread) until the next 30 fps slot. With two flips queued it presents them one slot
    each and walks nothing in between, so the game is held two slots and then released for two frames
    at once. Shown at an even pace, frames made 20 and 80 ms apart move the world unevenly: judder at
    30 fps.
  - Already in the runtime and never run on the phone: `PS3RECOMP_RSX_PRESENT_THREAD=1`
    (`libs/video/rsx_present_thread.h`). The walker only stages a copy of the flipped picture and
    goes on; a thread of its own acquires, presents and does the cap's sleep. With all staging slots
    full it drops the oldest unshown frame (counted), never waits.
- The present thread's run, written before it (7 December evening): pack H, the plain settings plus
  `PS3RECOMP_RSX_PRESENT_THREAD=1`. Cool start, straight to the tutorial, the timeline's second window
  at 150 s. Compared with run46 (and run52).
  - In the log: the present thread starting (a `[rsx present-thread]` line), no `unsupported`, and its
    counts of frames staged, presented and dropped.
  - If the cap on the walker is the cause: in the tutorial window the flip requests 25 to 45 ms apart
    instead of the pairs (20 then 65 to 80), the render thread's waits at 0x736ECC under 20 ms, and the
    RSX walking during them; per second, a frame over 50 ms in under a third of the seconds (run46
    185 of 279), and 85% or more of the pictures held exactly 8 refreshes (run46 76%).
  - The cost to watch: the game may now run faster than 30 and the extra frames are dropped (a dropped
    frame is a judder of its own); more frames made would also mean more heat. Dropped frames over 10%
    of those staged would make this not the fix as it stands (then the cap belongs at the game's flip).
  - What would show the cause is elsewhere: the pairs and the long waits unchanged.
  - Failure: a black or frozen picture, a `[crash]`, a hang at a present.
- The present thread's run (7 December 20:49, `runs6-12-07-run54`, pack H, a cool start at skin
  29.3 C, 2:50, no fault). The player: "seems smoother at first".
  - The walker no longer waits, and the game is then held by nothing: it made 122 to 471 frames in
    each 5 s report (staged), 150 were shown and up to 322 dropped; 8,030 staged, 4,242 shown, 3,785
    dropped in all. The prediction (dropped under 10%) failed by far.
  - The screen: 53% of pictures held exactly 8 refreshes and 25% 9 or more (run46 76% and 13%). An
    uneven number of frames dropped each second is a judder of its own. `[RSX FPS]` is not written in
    this mode (it times the present call), so the per-second worst frame is not known; the timeline's
    second window was not reached.
  - Heat: level 4 at 1:40 from the coolest start of the day, skin peak 50.5 C, CPU mean 362%: making
    twice the frames did not show as more heat in this one run, but the start was 4 to 5 C cooler.
  - So the cap is in the wrong place either way: on the walker it pairs the frames, at the show it
    drops them. It belongs at the game's flip request.
- The flip pacer (7 December evening, in pack I, NOT yet run): `PS3RECOMP_FLIP_PACE=<fps>` (settings
  file; off when unset). `gcm_flip_pace` in `libs/video/cellGcmSys.c` (in the patch), called at the end
  of `gcm_flip_request` on the game's own thread: after the flip is queued the thread sleeps until the
  next slot of an even clock (the same grid as the frame cap; after a stall of more than a slot the
  clock starts again from now). All callers of `gcm_flip_request` are the game's flip calls, never the
  walker. Every 10 s `[flip-pace]` gives flips, how many were held and for how long, how many came
  after their slot. Compiled with the build's flags and linked; nothing else checked without a run.
- Its run, written before it: pack I, run54's settings (the present thread) plus
  `PS3RECOMP_FLIP_PACE=30`. Cool start, straight to the tutorial, the second window at 150 s.
  - In the log: the `[flip-pace]` line at the start, then about 300 flips every 10 s; the present
    thread's dropped count under 5% of staged (run54: 47%).
  - The screen: 85% or more of pictures held exactly 8 refreshes (run46 76%, run54 53%), 9 or more
    under 8% (13%, 25%).
  - The timeline: flip requests 30 to 37 ms apart, no pairs (run46: 20 then 65 to 80).
  - Where the game cannot make 30 (a frame of its own work over 33 ms), the pacer does nothing and
    counts it "after its slot"; the frame rate there is as before.
  - Heat and sound: as run46; nothing here changes the work done.
  - What would show it wrong: pairs still in the timeline, or pictures held unevenly although the
    flips are even (then the uneven part is between the walker and the screen).
- The flip pacer's run, read live while it plays (7 December 21:15 on, run55, pack I; the settings
  as written before it plus `PS3RECOMP_RSX_SCALE=75`, which the user asked for before the start; the
  full write-up follows when the run is pulled):
  - The pacer works: 299 to 301 flips every 10 s, 262 to 298 of them held to their slot (12 ms on
    average early, 8 ms once hot), 3 to 37 after it. On the screen 93 to 100% of pictures held exactly
    8 refreshes in the 5 s reports (run46 76%, run54 53%). The 75% scale was in force (960x540).
  - The player: "seems smoother at first", then "slowing down" as slow motion and jerkiness, then
    "barely holding the character together".
  - At that point: heat level 3 from about 1:40 to 10:00 and on (never 4), skin 45.2 C, chip 48 C, cores
    0-5 held to 28% and 6-7 to 21%, CPU about 400% of a core, sound 29 to 62 blocks a second. The flips
    stayed at 30, so the slow motion is the game's own simulation not keeping up at that clock.
  - What the log shows of it: `FGGameSim` (tid 20) polls the job wait at 0x829E7C (`func_00829D94`,
    which calls `func_0082AF88` and leaves its loop when that returns non-zero) 12,000 times a second;
    `job_skinpack` (the character's skinning) runs on the same six kernels as the sound's ~19,000 jobs
    a second. A guess, not yet read: if that wait can give up before the job is done, the character is
    drawn half skinned. Whether the pacer added to it (it puts the render thread to sleep after each
    flip) is the other question for the run's timeline.
- The flip pacer's run, pulled (7 December 21:14, `runs6-12-07-run55`, pack I, the present thread,
  `PS3RECOMP_FLIP_PACE=30`, `PS3RECOMP_RSX_SCALE=75`; a cool start at skin 30.8 C, 15 minutes, no fault):
  - Scored against what was written before it:
    - The pairs are gone. The tutorial window (150 s): 30 flip requests, 20 to 44 ms apart (median 34;
      run46 24 43 24 83 20 81 ...). The render thread's waits for the GPU counter at 0x736ECC are gone
      (12 ms in the second at 0x829E7C against 47 to 64 ms a wait). Held.
    - On the screen over the whole run 87.9% of pictures held exactly 8 refreshes and 6.9% 9 or more
      (run46 76% and 13%, run54 53% and 25%). The prediction (85% or more, under 8%) held.
    - The pacer: 290 to 301 flips every 10 s, held to their slot in most; once hot 25 to 170 of 300
      came after their slot and in the last minutes 263 to 294 flips (26 to 29 a second).
    - The present thread dropped frames again (the walker stages more than the game flips); they are
      not the game's frames, and the screen's holds are even, so they do not show. Not looked into.
  - The player: smoother at first; then, hot, slow motion and jerky, and "barely holding the character
    together". In the 150 s window the simulation thread (`FGGameSim`) spent 834 ms of the second
    waiting on its condition variable (syscall 0x6B) for the render thread: it was not the one behind
    then. The slow motion came later, with the cores held to 28 and 21% and up to 170 of 300 flips late.
  - The job wait at 0x829E7C (`func_00829D94` -> `func_0082AF88`), read: it has a time limit, but it
    acts only when a flag byte (sp+0x70 of the caller) is set, and the caller clears it before waiting;
    so the wait does not give up early by the code read (`func_00A5CDC0`, given that byte's address,
    was not read). The broken character is not explained.
  - Heat: level 3 at 2:23 and never 4 in 15 minutes, the longest run of the day without it; skin peak
    46.6 C; CPU mean 401%. With the 75% scale, the pacer and a cool start at once, which one did it is
    not known.
  - Saving: `SAVE complete` three times during play (not only at the start), the first run seen to.
- Another emulator on the same phone, for a comparison (7 December 22:00, the user's idea): ARMSX3
  (`com.armsx3.play`, built on RPCS3; installed by the user, with the user's own firmware; nothing of
  it is in this repository). `tools/heat.py watch --process com.armsx3.play` follows another
  program's process instead of CellNative's game (new option).
  - Its first start compiles the game's PPU code on the phone and builds a cache: during that the
    cores were held to 28% and the skin stayed about 40 C.
  - The first run (22:00:47 to 22:04:51, from skin 40.5 C, warmed by the compile): all six SPU threads
    at about a full core each (`top -H`: 69 to 111%), against 150 to 200% for our six together; skin
    45 to 46 C within 4 minutes, the chip at about 50 C (61 C at the start); cores 0-5 held to 28% and
    6-7 to 21% from about 40 s; the GPU held at its lowest clock (222 MHz) throughout, which our runs
    seldom reach. So the same game under an emulator that spins its SPUs is no cooler: the heat is
    the game's workload, and our sleeping job kernels are the better side. Frame rate, sound and
    picture as the player saw them are not recorded yet. `dumpsys SurfaceFlinger --latency` gave
    nothing for its SurfaceView, so its frame times are not measured.
  - A second run from a cool start (22:11:36, chip 41.2 C, skin 36.5 C) is under way.
  - The second run (22:11:36, from chip 41.2 C, skin 36.5 C; the player: picture and sound "choppy
    too"): skin 46.0 C and chip 59 C within 30 s (run55 took over 2 minutes to reach level 3), then the
    phone held cores 0-5 to 28 to 49% and the GPU to 222 to 282 MHz for the rest of it, and at those
    clocks the phone cooled to skin 34 to 35 C with the game still running, the six SPU threads at 82
    to 96% of a core each. When the player played on at about 15 minutes, skin 48 to 50 C and chip 64 C
    within a minute again. So the same game under an emulator gets hotter sooner and is choppy too.
- Found while reading the emulator's game mode (7 December 22:30): CellNative's own game mode on the
  phone was `battery` (`adb shell cmd game list-modes org.cellnative.app`), not `performance` as it
  was put back after the morning's test; ARMSX3's is `performance`. When it changed is not known (the
  phone's game service, or a setting). It may be what held the cores to 28 to 31% at heat levels 0 to
  2 in run49 to run51, which the temperatures did not explain. Not yet tested.
- `func_00A5CDC0`, read at the desk (8 December): it is the job wait's pause, not a time limit. It
  takes a pointer to a double (seconds); at or below the constant at 0xA5CDB0 it yields
  (`sys_ppu_thread_yield`, syscall 0x2B), otherwise it sleeps that long times the constant at 0xA5CDB8
  (syscall 0x8D, microseconds). So the job wait at 0x829E7C waits until the job is done; it cannot
  give up early and hand the renderer a half-skinned character. The broken character is still not
  explained; the next places to look are the skinning job's output buffer and the run's timeline.
- The game-mode run, written before it (8 December, the user's yes): CellNative's game mode set back
  from `battery` to `performance` (`adb shell cmd game mode performance org.cellnative.app`, read back
  as performance). Everything else as run55 (pack I, the present thread, `PS3RECOMP_FLIP_PACE=30`,
  `PS3RECOMP_RSX_SCALE=75`). Cool start, straight to the tutorial. Compared with run55 (which ran
  under battery, by when it was found).
  - If battery mode was what held the clocks: the cores held at 43% or more while the heat level is 0
    to 2 (run49 to run51 and run55: 28 to 31% there), the tutorial's flips late less often (run55: up
    to 170 of 300 in 10 s once hot), less slow motion as the player sees it, and the sound a little
    better at the same heat level. Heat: the phone warmer sooner (more clock), level 3 before run55's 2:23.
  - If not: the same 28 to 31% at levels 0 to 2, and run55's figures within its spread.
- The game-mode run (8 December 06:51, run56; pack I, run55's settings; a cool start at chip 31.2 C,
  skin 30.8 C; about 3:20; the log is still on the phone, not pulled, the phone was unplugged after):
  - The mode does not stay: set to performance before the start, it read `battery` again once the game
    was in front. Samsung's game service (`SGM:GameManager ... identifyForegroundApp`) sets it at each
    launch, so every run so far ran in battery mode. Set again at 06:52:23 it held to the end.
  - With performance from 1:10: the cores went from 28 to 97% of their clock within 20 s, chip 69 C and
    skin 48.4 C, heat level 4 at about 2:05 (run55 never in 15 minutes), then cores 0-5 held to 49 to
    55%, the GPU to 422 to 578 MHz.
  - Not comparable with run55 for the picture: the save carried over and the game started on the first
    course (the Rockies), not the tutorial. The first course ran 8 to 9 flips a second, every one after
    its slot (4 to 5 fps there on 6 December, in a build with neither the scale nor the core split);
    on the screen nearly every picture held 9 refreshes or more. Sound 58 to 103 blocks of 188 a second.
    The player: "slow stopping".
  - The save: the first start that went past the tutorial by a save. Saving works across starts.
  - What it says: performance mode makes the phone hot faster, and was not tested against battery in the
    same scene. Battery mode (what Samsung picks) stays the working setting.
- Code review of the last two days' changes (8 December, at the user's request: "look back over your
  own code thoroughly three times"). Pass 1: four independent readers, one per area (the scan and the
  flip pacer; the idle kernels and the hand-off; the renderer's scale, `[RSX shown]` and the present
  thread; the app, the heat tool and the lifter tools). Pass 2: every finding checked in the code by me
  before any change. Pass 3: a fifth reader on the fixes alone, which found one fault in them (below).
  All fixes compile with the build's flags, no new warning; the patch reverse-applies in both trees.
  None has run on the phone: they reach it with the next convert (the scan header is in the lifted
  SPU code, so that convert recompiles the kernel). Fixed:
  - The flip pacer could hold the RSX walker: the walker's own FIFO drain calls
    `cellGcmSetFlipCommand` for flip words that are not CellNative's marker and for driver methods
    0xE920/0xE924, on its own thread and under the FIFO lock. A thread-local flag set around those two
    calls (`gcm_flip_from_walker`) keeps the pacer to the game's own flips. SSX flips through the
    marker, so its runs were not affected.
  - The present thread's show thread, rebuilding the swapchain (rotation, fold/unfold, out of date), ran
    the walker's async-batch wait through the guarded `vkDestroySwapchainKHR` and could free the
    walker's dead images twice or wait on a fence the walker was resetting. It now skips that wait
    (`vk_on_show_thread`); the device is idle by then. Normal play never rebuilt, so run54/run55 could
    not have shown it.
  - The core split's phone check took any 8-core phone whose cores 6-7 beat core 0, so on 1+3+4 or
    3+4+1 phones the six SPU kernels would go to the little cores. Now cores 1-5 must also have core 0's
    top clock.
  - With `CELLNATIVE_CPU=0` and the hint session off, the report thread did not start and the SPU half
    of the split was never applied (every game thread on 4-7). It now starts when SPU placement is due.
  - An older settings file with `CELLNATIVE_CORES` set by hand still got the SPU default 0-3; now the
    SPU default applies only when the split chose both halves. The split's log line names the SPU cores
    really used.
  - `[runq]`: a failed schedstat read was stored as zero, so the next good read reported a thread's whole
    life as one 5 s figure; now it is skipped.
  - The idle kernels' 2 ms net nap had a wall-clock deadline: a clock step lengthened it. On Android it
    now waits on the monotonic clock (`pthread_cond_clockwait`). Pass 3 found this fix as first written
    broke the Windows build (the helpers outside the POSIX-only block); fixed.
  - `[spu-jm-scan]`: declines with interrupts on or a read diagnostic were not counted, so "0 left to
    the lifted loop" proved nothing. Now counted, as "loop passes left to the lifted loop" (one per
    entry walked, the hook being at the loop's head). run52's reading stands: the scans themselves were
    run52's 2,100,000 fast ones with 2 entries run lifted, so the kernel scans with interrupts off.
  - `tools/heat.py report` stopped on a short CSV row; it now skips the missing values.
  Found and NOT changed (left with the reason):
  - The renderer's scale: the window-position fix in pixel programs uses one factor (100/pct) for every
    target, so a target of 1 to 3 pixels, or a size that does not divide, is off by a pixel; scaled
    writes into a target round outward and overwrite a neighbouring pixel. SSX's sizes divide at 75 and
    50.
  - The show thread's rare error paths leave an acquired image unpresented and its semaphore signalled;
    `vk_window_drop` can run off the main thread if a swapchain rebuild fails; the hint session is fed
    the show thread's intervals in present-thread mode.
  - The idle kernels: a piece of news left to an SPU that then runs an interpreted job waits for it or
    for a net nap; wakes at a job start do not move the generation (latency only); places in
    `s_hot_side` are never freed (15 contexts before the shared place; SSX uses six). No lost wake-up
    longer than the net nap was found.
  - The hand-off short-circuit (`SPU_HANDOFF_SHORT`, a test setting, off) follows guest pointers in a
    node before checking its kind; its kinds line names the queue's first node.
  - `ClockLimit`: a limit with no end (`CELLNATIVE_SPERF_MS=0`) relies on the service noticing the
    game's death; the default 4 s request lapses by itself.
  - The lifter's switch tables are read forward and unsigned only (entries lost, not wrong ones).
  - `func_00A5CDC0` (read the same morning): see above, the job wait cannot give up early.
  - Compiled into the build tree the same morning (`ninja`, 365 steps: the SPU kernel and the 354 job
    programs, which include the scan header, and the five changed runtime files; linked `libmain.so`;
    no new warning). The next pack (J) is pack I plus these fixes and needs only to be written and sent.
- CI's ten failures of ours, fixed (8 December, at the desk; `main` brought an arm64 CI with a
  known-failure list naming them): nine `test_ppu_fs_*` fixtures did not link because
  `ppu_fs.cpp`'s `[fs-reads]` counter called the renderer's `ps3_ms_now()`, and
  `test_guest_call_completion` did not compile because its lifted guest-call body now calls
  `ppu_cb_thread_pointer`. `ppu_fs.cpp` now has its own `fs_ms_now` (steady_clock, the same
  monotonic clock); the fixture stubs the call to return `PPU_TLS_TP`. Both in the patch, both trees.
  Built and linked here with the NDK's clang (the old files fail with CI's errors); not run here,
  CI ran them on this branch's push (run 48106521183, commit 7c5df4c): all ten passed on arm64. The ten are off `tools/ci-known-failures.txt` on this
  branch. `ppu_fs.cpp` is compiled into the build tree (pack J has it; no new warning).
- `docs/heat-hardware.md` (from main, 8 December) asks about the GPU's memory traffic on a tiler.
  Read at the desk against the renderer and run46's `[RSX gpu]` lines (tutorial, before the scale):
  - Every render pass in `rsx_vulkan_backend.c` (`vk_create_render_pass`, `vk_eng_render_pass`)
    loads and stores every attachment (`LOAD_OP_LOAD`/`STORE_OP_STORE`, stencil too), in
    `VK_IMAGE_LAYOUT_GENERAL`, and clears are separate `vkCmdClear*Image` calls before the pass.
    On a tiler a cleared target is written out whole and read straight back by the pass.
  - It is not where the GPU time goes: the two heavy passes take 14 to 19 ms each for 4 to 12
    draws into 1120x584, while loading and storing that colour and depth (about 5 MB) is roughly
    0.1 ms of memory traffic. The scale at 75% (56% of the pixels) took the GPU time from 42 to
    46 ms to 25 to 30: the cost follows the pixels, so it is per-pixel work in those passes.
  - Not ruled out, and not readable at the desk: the driver rendering those passes straight to
    memory instead of in tile memory (Adreno does this for some passes), which would also follow
    the pixels and would make every depth test and blend a memory access. What the pixel programs
    of pipes 5, 13 and 79 cost per pixel (fp32 throughout) is the other candidate. A GPU profile on
    the phone (Snapdragon Profiler, or the driver's own counters) tells the two apart; no change
    made. Clearing inside the pass (`LOAD_OP_CLEAR`) would save little by the figures above.
- The flat pixel program, a diagnostic (8 December afternoon, at the desk; in the build tree and
  the patch, NOT yet run). `docs/heat-hardware.md` on main answered the tiler audit above: Adreno
  picks per pass between tile memory and rendering straight to memory, and few draws a pass (the
  heavy passes have 4 to 12) is one of the triggers it names for the second. Its test, built here:
  `PS3RECOMP_VK_FLAT_PS=all` (settings file; or a list of the numbers `[RSX gpu]` prints as "pipe
  N", which are given out in creation order and so may differ between runs) gives those pipelines
  a pixel program that writes one constant colour. Draws, geometry, depth, stencil, blending,
  colour masks and passes stay as they are. The picture is wrong on purpose (menus unreadable with
  `all`). `vk_eng_flat_ps` in `libs/video/rsx_vulkan_backend.c`; the HLSL compiles with the Vulkan
  SDK's `glslangValidator` for 1 and 4 targets; ninja built it, no new warning.
  - The run, written before it: two runs from the same scene, same start temperature, without the
    present thread (it stops the `[RSX gpu]` lines) and without the scale, so the passes compare
    with run46: A without the setting, B with `PS3RECOMP_VK_FLAT_PS=all`. The save now starts on
    the first course, so that is the scene; compare at the same GPU clock limit (`[heat]` lines),
    from the first minute.
  - Rendering straight to memory (main's candidate): the heaviest two passes keep 70% or more of
    their time in B.
  - Per-pixel shading cost (the audit's other candidate): they fall to under 30% in B.
  - Between the two: both play a part; then a GPU profile is still needed.
  - A caveat for reading B: a program that discards loses its discard, so more pixels pass the
    depth test early and B is cheaper for that reason too. The log says how many flattened
    programs had one (`engine: flat pixel program ... had a discard`); if many did, a fall in B
    overstates the shading cost.
- run56's log, pulled at 8 December evening (the first course, the Rockies; `runs6-12-08-run56`):
  - The course ran 83 to 119 flips in 10 s, every one after its slot. On the screen nearly every
    picture was held 9 refreshes or more (`[RSX shown]`), 20 to 32 ms later than asked. No
    `[RSX gpu]` lines (the present thread stops them), so the GPU's share is not in the log.
  - The engine's colour target table (64 entries) is full on the course and thrashes. The game
    renders into a stream of 128x128 targets, a new one at each 64 KB step from 0x0B503400 to at
    least 0x0C0A3400 (about 200). The target churn lines show 5 to 10 creates and as many releases
    a second for the whole course, about one a frame at 8 to 9 frames a second. Before that, the
    log has "every entry was used this frame or the last, none evicted" (a target with no slot,
    drawn nowhere). Those lines stop after 8, so how often that happened is not known. The tutorial
    runs (run46, run54, run55) fill the table too, all 12 log lines.
  - What it costs, read in the code: an evicted target's content is gone (what the game later samples
    from it comes from guest memory, never written), and each new one is an image created, cleared
    and seeded from guest memory. With batching on that is not a GPU wait.
- Pack J, written before it runs (8 December evening): pack I + the review fixes + the CI fixes + the
  flat pixel program (off) + the colour target table at 256 instead of 64
  (`RSX_DRAW_ENGINE_SURFACES` in `libs/video/rsx_draw_engine.c`, in the patch). Only the last can
  change what the game does with the settings on the phone (N9: present thread, flip pace 30, scale
  75), and the review fixes that can (the core split's checks, the naps' clock) do nothing on this
  phone in normal play. Compared with run56 on the first course; run56 had performance mode from
  1:10, this run gets what Samsung sets (battery), so clocks differ and only the clock-free figures
  compare.
  - The table: no `surface table full` line on the course, and the target churn lines on the course
    under 1 create a second once the tiles exist (run56: 5 to 10).
  - The picture: textures on the course that were black, flat or flickering may now be right; ask
    the player. If the tiles are something the player never sees, no visible change.
  - The frame rate: no prediction from the table alone (creating a target is not a GPU wait); if the
    course's flips a second rise at the same clock, the churn was costing frames.
  - What would show it wrong: churn still 5 or more a second (the tiles are more than 256, or they
    are re-made for another reason, e.g. a format or size change), or a crash or missing picture
    (memory).
- Pack J's run (8 December 15:19, run57; N9 settings, battery mode, started warm at skin 41.2 C;
  from the save onto the first course, about 4 min, no fault). Scored against what was written before:
  - The table: WRONG. `surface table full` came again (6 lines) during the course's loading, and on
    the course 3 to 7 targets were created and as many released a second, as in run56.
  - Why: the tiles are not a set of about 200. Every one is made once, at an address 64 KB past the
    last (257 different addresses in this run, still rising when it ended): the game renders into a
    fresh 128x128 tile in a stream through memory and moves on. Evicting the old ones is right, and
    no table size stops that. During the load nothing is presented, so the engine's frame count
    stands still, everything made then counts as "used this frame", and none can be evicted. That is
    where the "none evicted" lines come from, with 64 or 256. My reading of run56 ("about 200, a
    bigger table holds them") was wrong.
  - The picture and the frame rate: as run56. The player: "still choppy, looks the same as this
    morning". 6 to 9 flips a second on the course, every one after its slot, nearly every picture
    held 9 refreshes or more.
  - Put back to 64 in the sources, the patch and the build tree the same evening (no gain shown, so
    every run keeps the same table). Pack J on the phone still has 256.
    CI failed on the 256 push (run 48151095567, commit a104372): `test_full_tables_evict_the_oldest`
    in `libs/video/tests/test_rsx_draw_engine.c` assumes a 64-entry colour table. The revert puts it back.
  - What the course spends its time on is still not measured: the present thread stops `[RSX gpu]`.
    The next run on the course should go without `PS3RECOMP_RSX_PRESENT_THREAD` (and so without
    the pacer's present side), so `[RSX gpu]` and `[RSX wait]` say whether the course waits on the
    GPU. In this run, at level 4 with cores at 34%: CPU 405% of a core, spread over the six SPU
    kernels, two PPU job threads, the render thread and the RSX walker (34 to 40% each).
- The next run, written before it (8 December evening, the user's yes): what the first course waits
  on. Pack J, run57's settings without `PS3RECOMP_RSX_PRESENT_THREAD=1` (settings
  `BLUS30849.settings.N10-no-present-thread.txt` in the scratchpad: the flip pacer at 30 and the 75%
  scale stay), so `[RSX gpu]`, `[RSX wait]` and `[RSX FPS]` are written. Cool start (chip 37.5 C, skin
  36 C or less), from the save onto the first course, 2 to 3 minutes. Battery mode (Samsung's).
  - The question: does the course's frame (110 to 160 ms at 6 to 9 flips a second in run56/run57)
    go on GPU work, or on the CPU side?
  - GPU-bound: `[RSX gpu]` 80% or more of the frame time (about 100 ms or more a frame at 8 fps),
    `[RSX FPS]` with most of each frame waiting for the GPU, and the GPU's clock limit in `[heat]`
    moving the frame rate with it.
  - CPU-bound: `[RSX gpu]` under half of the frame time, the walker mostly idle between flips, and
    the time in the game's own threads (`[cpu]`, `[prof]`: the render and simulation threads, the
    job waits).
  - My expectation, held loosely: both. The 6 December notes had the course GPU-bound at full clock
    with two groups of draws at 21 to 25 ms each, yet at 4 to 5 fps, which 50 ms of GPU does not
    explain. So the GPU is about half and the rest is elsewhere.
  - What could change besides: without the present thread the walker does the frame cap's sleep
    again (the pairs of run46); the pacer at the flip should keep them apart. Pairs in `[RSX FPS]`
    (a long and a short frame in turn) would be a side effect, not the question.
- The first course without the present thread, run (8 December 15:39, run58; pack J, N10 settings;
  a cool start at skin 34.9 C, chip 37.1 C, and the player kept a FAN blowing on the phone throughout;
  about 4:50, no fault). The player: "smoother", then "slightly smoother".
  - Scored against what was written before it: on the course 13.2 fps on average (10 to 15), 77 ms a
    frame, `[RSX gpu]` 50 ms a frame (36 to 77), the render side waiting for the GPU 50 ms a frame
    (64%). So neither "GPU-bound" (80% or more) nor "CPU-bound" (under half): both, as expected, with
    the GPU the larger part.
  - Not comparable with run57 (6 to 9 fps) on the frame rate: the fan held the phone at level 2 to 3
    with cores 0-5 at 76 to 91% of their clock (run57: level 4, 34 to 43%), and the present thread was
    off. Which of the two gave the gain is not known; a run with the fan and the present thread on
    would tell.
  - The finding: where the render side waits. `[RSX wait]` puts it in `vk_eng_draw`, 53 to 71 ms a frame,
    1.2 to 1.5 times a frame: the draw batch fills in the middle of the frame and is flushed with a
    wait (`vk_eng_flush_at`: submit, wait for it and for the frame before). Only the present's flush
    goes on without waiting (`vk_eng_flush_async`, "frames left on the GPU"). A batch holds 512 draws
    (`VK_DRAW_BATCH_MAX`, capped at `VK_EB_MAX_SETS` 1024); the course's seven busiest passes alone
    have about 540 draws a frame. So on the course every frame stops once for the GPU, and the CPU's
    recording and the GPU's drawing take turns instead of overlapping.
- The next run, written before it (8 December evening): run58's settings plus `VK_DRAW_BATCH_MAX=1024`
  (settings file; no new build), the fan as in run58, a cool start, from the save onto the first course.
  - If the mid-frame flush is the 512 limit: `vk_eng_draw` in `[RSX wait]` under 0.3 times a frame
    (run58: 1.2 to 1.5) and its ms with it; the GPU wait moves to the present's flush (the frame before).
    The frame then takes about the longer of the CPU's part and the GPU's, not their sum: at run58's
    clocks about 50 ms instead of 77, so 17 fps or more on the course (run58 13.2), with `[RSX gpu]`
    as before.
  - If it is another limit (the 64 MB vertex ring, the 16 MB index ring): `vk_eng_draw` stays at 1x a
    frame or more. Then the ring is next (a code change: a larger ring, or a mid-frame flush that does
    not wait).
  - Costs to watch: none expected (the pool and rings are already made at that size); a frame with
    more than 1024 draws still flushes once.
- The batch of 1024, run (8 December 16:00, run59; run58's settings + `VK_DRAW_BATCH_MAX=1024`, the fan
  as in run58, a cool start at skin 29.1 C; about 4 min, no fault). The player: "smoother at first".
  - Scored: the mid-frame wait in a draw fell as predicted, 0.20 times and 9.8 ms a frame against
    1.44 times and 45.7 (means over the course's `[RSX wait]` lines). The frame rate rose less than
    predicted: 15.6 fps on average on the course against 14.0, 66 ms a frame against 74 (predicted
    17 or more, about 50 ms). `[RSX gpu]` 52 ms a frame against 50.
  - Why less: part of the wait moved. `vk_eng_drop_framebuffers` rose from 2.1 to 9.6 ms a frame
    (0.84 times a frame in both). Every release of a colour or depth target (`vk_eng_release`) dropped
    every cached framebuffer, with a flush of the open batch and a wait for the GPU (and the guarded
    destroy waits for the frame before too). On the course the game renders into a fresh 128x128
    tile several times a second (run57), and the engine releases a target as often. With the batch at
    512 the batch was mostly already flushed by then; at 1024 the release does the flush instead.
  - So run57's conclusion ("evicting old tiles is right and costs little: making a target is not a
    GPU wait") was half right: making one is not a wait, releasing one was.
- Fixed at the desk the same evening (pack K, NOT yet run): a released target takes out only the
  cached framebuffers that name it (a key holds the colour handles and the depth handle), and while a
  batch that may use them is open or on the GPU they go on a dead list (`s_fb_dead`) and are destroyed
  after that batch, as released images already were (the open batch's list is reaped at a waited
  flush; at the present's flush it moves to the in-flight set and is reaped when that is waited for).
  `vk_eng_forget_framebuffers` in `libs/video/rsx_vulkan_backend.c`, in the patch; `VK_DEFER_DESTROY=0`
  or a full list (1024) drops them all as before. A target created next records its clear into the
  open batch; `vk_barrier_image` closes an open render pass first, as for any target made mid-batch.
  Compiled into the build tree with ninja, no warning.
  - Predictions for its run (run59's settings, the fan, a cool start, the first course):
    `vk_eng_drop_framebuffers` in `[RSX wait]` under 1 ms a frame (run59 9.6); the frame on the
    course about 55 to 58 ms against 66, so 17 fps or more on average (run59 15.6), `[RSX gpu]` as
    before. The rest of the gap to the GPU's 52 ms is the CPU's own part of a frame.
  - What would show it wrong: a crash or a Vulkan error (`[RSX vulkan]` lines with a failed call),
    a picture with stale or wrong targets (a framebuffer used after its target was released), or the
    wait still there.
- Pack K's run (8 December 17:00, run60; run59's settings, the fan, a cool start at skin 33.6 C, chip
  34.8 C; about 4:30; no crash, no Vulkan error, the same 66 "failed" lines as run59 (optional script
  files the game looks for)). Scored:
  - `vk_eng_drop_framebuffers` is gone from `[RSX wait]` (not in one line; run59 9.6 ms a frame).
    Held.
  - The course: 16.9 fps on average, 60.5 ms a frame, p95 114 ms (run59 15.6, 66.4, 126; run58 14.0,
    74.3, 122). Predicted 17 or more and 55 to 58 ms: just short. `[RSX gpu]` 48 ms a frame (52, 50).
  - What is left between the frame and the GPU's time: the CPU's own part, which shows where the clock
    is held. In one stretch at heat level 0 with cores 0-5 held to 49% (the battery mode's cap, seen
    since run49), the frame was 55 ms with 33 ms of GPU. `vk_eng_draw` still waits 0.24 times a frame,
    8.5 ms (a frame over 1,024 draws, or a ring filling).
  - From the three runs on the first course with the fan (58 to 60), each one change: the batch of
    1024 and the deferred framebuffers together took the course from 14.0 to 16.9 fps (21%), the
    present thread being off as in run58. Both are in the build or the settings now: the batch size
    is a setting (`VK_DRAW_BATCH_MAX=1024`), not yet a default; the framebuffer change is in the patch.
  - The player: "the same" as run59. 15.6 to 16.9 fps (66 to 60 ms a frame) is not a difference a
    player sees; the frames that stand out are the long ones (p95 114 to 126 ms in all three runs).
- The long frames, read from run60's log at the desk (8 December evening; no new run):
  - On the course 183 of 247 one-second `[RSX FPS]` lines have a frame over 100 ms, 36 one over 150:
    nearly every second has one long frame among frames of about 60 ms. That, not the average, is
    what the player sees, and why 14 to 16.9 fps felt "the same".
  - They go with the mid-frame flush that is left: the `[RSX wait]` line after a second with a frame
    over 100 ms has a `vk_eng_draw` wait in 69 to 76% of them (mean 6 to 7 ms a frame), against 16%
    (0.9 ms) of the seconds without one. A frame overflows the batch when it has more than 1,024 draws
    or a ring fills (one pass had 507,000 vertices; a vertex is 16 bytes a slot in the 64 MB ring), and
    that flush was a submission with a wait for everything so far.
  - Built (pack L = pack K + this, NOT yet run): a flush that only makes room (a ring, the sets, the
    draw count; seven places) goes the present's way, `vk_eng_flush_async`: submitted without a wait,
    the recording goes on in the other set, after waiting only for the batch before. The next batch
    begins with a full barrier (`present_order`), so it is ordered after it. Flushes that need the
    work done (destroys, read-backs) still wait, and they already wait for the in-flight batch.
    `vk_eng_flush_room` in `libs/video/rsx_vulkan_backend.c`, in the patch; `VK_FLUSH_ROOM_ASYNC=0`
    turns it off. Compiled into the build tree, no warning.
  - Predictions for its run (run60's settings, the fan, a cool start, the first course):
    `vk_eng_draw` in `[RSX wait]` under 2 ms a frame (run60 8.5); seconds with a frame over 100 ms
    under half of the course (run60 183 of 247); p95 of the one-second lines under 90 ms (run60 114);
    the average a little better (60 ms a frame or less). The GPU's work as before.
  - What would show it wrong: a Vulkan error or a crash; a picture with draws out of order or stale
    (the barrier at a batch's start failing to order two batches of one frame); long frames as before
    (then the long frame is something else: the GPU's own heavy frames, or the CPU).
- Pack L's run (8 December 17:20, run61; run60's settings, the fan, a cool start at skin 24.6 C; about
  4 min on the course, no crash, no Vulkan error). The player: "still studdering". Scored:
  - `vk_eng_draw` is gone from `[RSX wait]` (run60 8.5 ms a frame). Held.
  - Seconds with a frame over 100 ms: 103 of 206 (50%; run60 183 of 247, 74%), over 150 ms 16 (36);
    the mean of each second's worst frame 100 ms (119). Predicted under half: on the line.
  - p95 of the one-second lines 92.7 ms (run60 114; predicted under 90): just short. The average
    18.5 fps, 54.8 ms a frame (run60 16.9, 60.5): held. `[RSX gpu]` 43.6 ms a frame (48.3).
  - Where the wait went: `vk_present_window` (the copy to the screen's image, waited on with a fence)
    rose from 0.4 to 4.9 ms a frame. The copy is queued behind everything already submitted, so the
    work the mid-frame flush used to wait for is now waited for there. It is over 2 ms in 98% of the
    seconds with a frame over 100 ms and in 28% of the others.
  - The long frames now look like heavy GPU frames: seconds with one average 46.9 ms of GPU a frame
    against 42.6 in the others, about what one frame with 50 ms more GPU work in a second of 17 frames
    would add. Not shown frame by frame (`[RSX gpu]` is a per-second mean). So the stutter that is
    left is the GPU's own uneven work, and the next lever is the GPU: the flat pixel program test.
  - From run58 to run61, one change each, the course went from 14.0 to 18.5 fps (74 to 55 ms a frame)
    and the share of seconds with a frame over 100 ms from about 74% to 50%. The player felt no
    difference after run58; the GPU frame time (44 to 50 ms) is the floor all four sit on.
- Unattended runs (`docs/unattended-runs.md`, from main; 8 December evening, at the desk). All four
  pieces are in `native/android_entry.cpp`, compiled into the build tree (pack M = pack L + these),
  NOT yet run on the phone. Each is off unless its setting is in the settings file.
  - Self-exit: `CELLNATIVE_RUN_SECONDS=<n>`; the log says `[run] complete after <n>s (frames N)`.
  - Thermal abort: `CELLNATIVE_ABORT_LEVEL=<n>` (with `CELLNATIVE_ABORT_LEVEL_SECONDS`, 10) and
    `CELLNATIVE_ABORT_HEADROOM=<f>`; the log says `[run] aborted hot at <t>s, level <n>, headroom <f> (by
    the ... limit)`. Both are checked once a second by a thread of their own (`run_guard_thread`), started
    before anything else of the game's. They end through `exit(0)`, the game's own quiet exit (the
    handlers, a 3 s watchdog, the log drained).
  - Record: `CELLNATIVE_INPUT_RECORD=<name>` writes `CellNative/input/<name>.pad`. Replay:
    `CELLNATIVE_INPUT_REPLAY=<name>`; the log says `[input] replay <name>: N events, M ms` at the start
    and `[input] replay finished at M ms (frame F)` at the end, or `replay stopped ... did not complete
    it`. A person who holds the on-screen controls wins while they hold them, logged as `a person took
    over at ... ms`.
  - Where this differs from the spec, written before it runs:
    - `CELLNATIVE_RUN_SECONDS` counts from the process start, not from guest time, so a game that hangs
      before its first frame still ends. The safety floor must not depend on the game drawing. A replay
      script therefore has to be shorter than the run, less the load (the log says `[run] first frame N
      ms after the start`).
    - Added: `CELLNATIVE_SAVE_SNAPSHOT=<name>`. A replay is the same run twice only from the same save,
      and SSX saves while it plays (run55: three saves in play). The first run with a name copies the
      save folder (`<root>/gamedata/dev_hdd0/home/00000001/savedata`, where `cellSaveData.c` puts it on
      the phone) to `<root>/.cellnative_snapshots/<name>`. Every later run with the name puts that copy
      back before the game starts, and keeps the save it replaced as `<name>.replaced`. Without it, the
      second replay of the acceptance test would start from whatever the first one saved. The setting
      has to come out of the settings file after a queue, or every start goes back to the snapshot.
    - Each `.pad` line also carries the frame number, and `CELLNATIVE_INPUT_CLOCK=frames` replays by
      frame instead of by millisecond. The spec's milliseconds stay the default. If the acceptance test
      fails by milliseconds (loads take longer when hot, so the game's timeline slides), frames are the
      second try before calling replay unusable.
    - Time 0 is the first frame the renderer reports (`ps3recomp_vk_frame_work` is called from the
      second present on, so one frame after the first picture), the same for recording and replay.
    - Only the on-screen controls go through this seam. A Bluetooth pad or a keyboard is merged in the
      runtime (`pad_merge_touch` in `cellPad.c`), so it is neither recorded nor overridden: the
      recording has to be played on the screen.
  - Checked without a phone: compiled with the build's own flags, no new warning; the code read once
    against the spec. Not checked: anything on the phone, including whether the app may write
    `CellNative/input` (it writes `CellNative/profiles` already).
  - The build order stands: (1) a run that ends itself at 60 s, with the owner watching; (2) a run with a
    low abort level so it fires on purpose; (3) a recording, read back by eye; (4) the acceptance test,
    two replays of one script from the same start temperature, with the same snapshot. If those two do
    not agree (the course's flips, `[RSX gpu]`'s pass list and its ms within the run-to-run spread),
    the replay does not carry an A/B and the log will say so here.
- The unattended runs' first two steps, run (8 December 17:34 and 17:38, pack M, the owner watching):
  - Step 1, self-exit (run62, `CELLNATIVE_RUN_SECONDS=60`, nobody touching the phone): the game
    process was gone 61 s after it appeared; the log ends `[run] complete after 60s`, `exit(0)
    requested on thread 'cn run guard'`, `exit handlers done; game closed with status 0`, then the
    timeline file's last write. Complete, no crash. Held.
  - Step 2, the hot abort (run63, `CELLNATIVE_ABORT_HEADROOM=0.56`, level 2 for 5 s, a 240 s
    backstop): in the menus the headroom sat at 0.38 to 0.39 and nothing fired; once the owner played
    onto the course it rose (0.41, 0.48, 0.54 at 15 s steps) and at 202 s the log says `[run] aborted
    hot at 202s, level 0, headroom 0.57 (by the headroom limit)`, then the same clean exit. Held for
    the headroom limit. The level limit did not fire (level 0 throughout): the same check, not run.
  - Found in step 1: the renderer presents from 87 to 105 ms after the start (`[run] first frame`),
    and the game's own flips begin about 20 s later, so a recording's time 0 was the process start,
    not the game. Changed (pack N, compiled, NOT yet run): the runtime calls `ps3recomp_game_flip` at
    each of the game's own flip requests (`gcm_flip_request` in `libs/video/cellGcmSys.c`, not the
    walker's), and time 0 and the flip column of a `.pad` file count from the game's first flip. The
    log says `[run] the game's first flip N ms after the start`.
- Step 3, the recording (8 December 17:48, run64, pack N, the owner playing on the screen from the
  title onto the first course; `CELLNATIVE_INPUT_RECORD=course1`, `CELLNATIVE_SAVE_SNAPSHOT=course1`,
  `CELLNATIVE_RUN_SECONDS=240`): `[run] save snapshot course1 taken: 7 files from
  .../files/saves/BLUS30849/gamedata/dev_hdd0/home/00000001/savedata` (the place read in
  `cellSaveData.c` is the right one), `[run] the game's first flip 1329 ms after the start`, `[input]
  recording closed at 238700 ms`, `[run] complete after 240s (the game flipped 3886 times)`, a clean
  exit. Read back by eye: 2,530 lines, 2,402 changes; ✕ pressed and let go eight times from 9.6 to
  54.6 s (the menus), the left stick from 56.5 s (the course), 2,349 changes after the first minute,
  keepalives where nothing changed, `# end 238700`. Plausible. The file is kept on the PC in
  `Documents\CellNative\input\course1.pad` (the owner's input, not game data; it stays out of
  the repository like the logs).
- Step 4, the acceptance test, written before it runs: two replays of `course1`, nothing changed in
  between, each from a cool start (chip 37.5 C, skin 36 C or less), the fan as in run58 to run61,
  nobody touching the phone once the game is started. Settings: run61's (N11) plus
  `CELLNATIVE_INPUT_REPLAY=course1`, `CELLNATIVE_SAVE_SNAPSHOT=course1` (both runs start from the save
  the recording started from), `CELLNATIVE_RUN_SECONDS=270` (the script ends about 240 s after the
  start), and `CELLNATIVE_ABORT_LEVEL=4` for 30 s as a safety (it has not fired in any fan run; a run
  it ends is discarded).
  - A run counts only with `[input] replay finished`, no `a person took over`, and `[run] complete`.
  - The two agree, and the replay can carry an A/B, if all of these hold: both reach the course (the
    heavy passes into 840x438 in `[RSX gpu]` from about the same second, within 5 s); over the same
    seconds of the course, the mean `[RSX gpu]` ms a frame within 10% of each other and the course's
    flips a second within 10%; the three heaviest passes the same in both (their draw counts within
    15%). And the owner, watching, sees the rider take the same line (not needed for the numbers, but
    a run that falls where the other did not is not the same run).
  - If they do not: the replay by milliseconds drifts (the menus load faster or slower, and a press
    lands on another screen). Then once with `CELLNATIVE_INPUT_CLOCK=frames` before saying the
    replay cannot carry an A/B.
- Step 4, run (8 December 18:02 and 18:07; run65 = replay A from chip 31.6 C, skin 33.4 C; run66 =
  replay B from 30.8 C, 32.8 C; the fan, nobody touching). Both counted as runs: the snapshot put
  back, `replay finished at 238700 ms`, no take-over, `complete after 270s`, a clean exit.
  - They do NOT agree, by the rule written before them: B reached the course 16 s after A (the
    first `[RSX gpu]` line over 40 ms: line 73 against 57; the rule allowed 5 s). In B one load of
    the menus ran slower (flips in its third 10 s 187 against about 230), a press of ✕ landed while
    the game was still loading and was lost, and a later press moved it on. From then on every stick
    input came 16 s early against the course. The three heaviest passes are the same ones (24, 25
    and 17 into 840x438) but their draw counts differ by 30 to 60% at the same second of the course.
    The GPU's mean a frame over the course agreed within 2 to 8%, by chance, not as the same run.
  - Against the recording, A held for about 140 s by the owner's eye and the flips, then drifted
    (the owner: "it drifted so now its stuck on a prompt", then it went on).
  - So the replay by milliseconds cannot carry an A/B: the menus' loads move the course by seconds.
    The one try left by the rule: `CELLNATIVE_INPUT_CLOCK=frames` (each input at the game's flip
    count it had in the recording; a slow load then slows the replay with it). Run C, the same
    settings with that line, from the same start. If C reaches the course within 5 s of the
    recording's flip count for it and holds the line longer than A, a second frames run decides
    the acceptance test. If not, the replay is not usable as built, and the way on is an anchor (the
    replay waits for a scene, for example the first frame with a pass into 840x438, before its
    course part starts), not more runs.
- Replay C, by flips (8 December 18:15, run67, `CELLNATIVE_INPUT_CLOCK=frames`, chip 28.5 C, skin
  30.4 C; counted as a run: `replay finished at 206595 ms (flip 3886)`, no take-over, a clean exit).
  It did not reach the course in step either: the menus' 3D background ran longer, the load before
  the course (`[RSX gpu]` at 0.4 ms) came at about line 61 and lasted 15 s (the recording: 8 lines),
  and the course's first heavy line came at about line 95 against 57 in the recording and in A. The
  flips do not track a load: the game flips through a loading screen at about the same rate however
  long the load takes, so a press timed by flips lands as early as one timed by milliseconds.
  - So step 4 fails in both clocks: the replay as built cannot carry an A/B, and is not used for one.
    What it showed works: the snapshot (the same save each time), the self-exit, the abort, the
    recording, a replay that is never touched, and a course part that holds the line for about 80 s
    when it starts in step (A).
  - What would make it usable, not built: an anchor. The menu part is not a timed script but "press
    ✕ every 2 s until the course has begun" (SSX's path to the first course is eight presses of ✕
    on the defaults), and the course part of the recording is replayed from the moment the course
    begins in this run, not from the game's first flip. The course's beginning would be read where
    the renderer already knows it (the first second with a pass into the scene's size over a set
    GPU time, as `[RSX gpu]` reports it). That is game-specific and a heuristic; it is worth building
    only if an A/B needs it.
  - For the flat pixel program, a simpler way needs no replay: switch the flat program on and off
    every 20 s within one run on the course (A, B, A, B), so both halves see the same stretch of
    play and the same heat, and compare each B second with the A seconds beside it. It needs the
    renderer to keep both pipelines for a program and choose at the draw. Not built.
- The flat pixel program in windows (8 December evening, at the owner's word; pack O = pack N + this,
  compiled, NOT yet run). `PS3RECOMP_VK_FLAT_PS_TOGGLE=<seconds>` (settings file): from the first
  present, windows of that many seconds, off, on, off, on...; in an "on" window every pipeline
  `PS3RECOMP_VK_FLAT_PS` names ("all" when that is unset) draws with the flat pixel program. Each
  engine pipeline keeps both fragment modules and both sets of variants (`fs_flat`,
  `variant_flat` in `vk_eng_pipe`), `vk_eng_variant` takes the one of the current window, and the
  window moves only at a present (`vk_flat_toggle_tick`). The log says `[flat-toggle] the flat pixel
  program ON at T s (window W)` at each change, and each `[RSX gpu]` line ends `(flat N of M frames)`.
  `libs/video/rsx_vulkan_backend.c`, in the patch; ninja built it with no warning.
  - Why: the replay could not give the same run twice; this gives both settings the same stretch of
    play and the same heat, with the owner simply playing.
  - The run, written before it: run61's settings (N11: 75% scale, batch 1024, flip pace 30, no present
    thread) plus `PS3RECOMP_VK_FLAT_PS_TOGGLE=20`, the fan, a cool start, from the save onto the first
    course, about 3 minutes on the course. The menus are unreadable in "on" windows: wait those out.
  - How it is read: on the course, each "on" second (flat M of M frames) against the "off" seconds of
    the windows on either side, leaving out the first 2 s of each window (the GPU's times lag a frame
    or two, and the first "on" window builds the flat pipelines). Per pass by its number (the course's
    heaviest: 24, 25, 17, 11, 12) and in all. A pass's draw count has to be about the same in the
    seconds compared (the same scene).
  - The predictions (from `docs/heat-hardware.md`): rendering straight to memory, if the heaviest
    passes keep 70% or more of their GPU time in "on" seconds; per-pixel shading, if they fall under
    30%; both, in between, and then a GPU profile is still needed. The log's count of flattened
    programs that had a discard says how much of a fall could be the lost discards instead.
  - What would make the run unreadable: the course's GPU time swinging by more than 30% between
    neighbouring "off" windows (the scene changes faster than the windows), a crash or Vulkan error,
    or pipeline builds in every "on" window (hitches each time, not only the first).
- The flat pixel program in windows, run (8 December 18:35, run68, pack O, N11 +
  `PS3RECOMP_VK_FLAT_PS_TOGGLE=20`; the fan, a cool start at chip 26.9 C, skin 25.5 C; the owner
  playing from the save onto the first course; started from the PC, see below). No crash, no Vulkan
  error, the windows changed every 20.0 s as built, and each `[RSX gpu]` line carried its tag.
  Scored on the course from the log read live at 6:00 (the first 2 s of each window and mixed
  seconds left out; 7 "on" and 8 "off" windows):
  - All GPU work a frame: 40.1 ms in "off" seconds, 10.7 in "on" (27% kept). The heaviest passes, by
    number, with their draw counts about the same in both (the same scene): pass 25 9.0 -> 1.1 ms
    (12%, 178 and 173 draws), pass 24 9.0 -> 0.6 (7%), pass 17 4.3 -> 0.6 (15%), pass 76 3.9 -> 0.5
    (14%). Every window of a kind alike (off 36.7 to 44.8, on 9.5 to 11.5).
  - So, by the rule written before it: per-pixel shading is the GPU's cost on the course (under 30%
    kept). Rendering straight to memory is not (it would have stayed). The lost discards explain
    little: 13 of 128 flattened programs had one.
  - With the shading gone the course ran 29.5 fps while the phone was cool and 25 to 27 later (off
    windows 20 to 22): the CPU side alone is near 30 cool and short of it warm.
  - So the course's 30 fps rests first on cheaper pixel programs. Next: read the heaviest ones as
    translated (`RSX_ENGINE_SHADER_DUMP=<dir>` writes `pipeN.ps.hlsl` for each pipeline, N being the
    `pipe` that `[RSX gpu]` names), for full precision where half would do (Adreno runs fp16 at twice
    the rate) and for what the translation adds to each program.
- Starting a game from the PC (8 December, at the owner's word "you can start them automatically
  now"; in the app since 18:34, ran once): the game screen is not exported, so `adb shell am start` of
  it is refused. `LibraryActivity` (exported, the launcher's) now takes `--es play <ID>` and starts
  that game as a tap on its tile would (`playFromIntent`), only a game already in the library:
  `adb shell am start -n org.cellnative.app/org.cellnative.player.LibraryActivity --es play BLUS30849`.
  `classes.dex` rebuilt with javac and d8 as above; the installed `app\player\java` otherwise matched
  this repository. It started run68.
- The pixel programs as the phone gets them (8 December evening, at the desk; run69, an unattended
  run of 150 s with `RSX_ENGINE_SHADER_DUMP`, the replay of `course1` to reach the course, started from
  the PC). From the owner, the same evening: "continue to play by yourself for all future tests".
  - The course's heaviest passes draw with pipes 194 (passes 24, 25, 26), 119 (5, 6, 16, 17) and 127
    (11, 24). Pipe 194 is the snow: about 150 instructions, ten texture lookups, four targets.
  - Every translated pixel program opens with `float4 r[48]; float4 h[48];` and a loop that zeroes
    them with a variable index (`rsx_fp_decompiler.c`). glslang on the phone is built without its
    optimizer (`tools/make_bundle.sh`, `ENABLE_OPT=OFF`), so the SPIR-V the driver gets keeps both
    arrays and the loop (compiled here with the SDK's `glslangValidator -Od`: two 48-entry arrays,
    an `OpLoopMerge` with only an unroll hint). An array indexed by a variable may be kept in memory
    instead of registers, and then every register access of the program is a memory access.
  - The size of the gap it would explain, a rough count: about 1.1 million pixels a frame drawn by
    the course's heavy passes (840x438 with some overdraw) at about 600 operations each is under 1
    GFLOP, a fraction of a millisecond for this GPU even at a sixth of its clock; the shading took 29
    ms (run68). Something costs far more than the arithmetic.
  - Built (pack P = pack O + this, NOT yet run): `vk_eng_plain_regs` in
    `libs/video/rsx_vulkan_backend.c` (in the patch) gives each register the program names a
    variable of its own (`r_3`, `h_0`), zeroed one by one, with nothing indexed by a variable; the
    arithmetic is unchanged, a program in another shape is left as it was.
    `PS3RECOMP_VK_PLAIN_REGS=1` rewrites every pixel program; `PS3RECOMP_VK_TOGGLE_PS=plain` with
    `PS3RECOMP_VK_FLAT_PS_TOGGLE=20` uses it in the "on" windows only, and `[RSX gpu]` then ends
    `(plain N of M frames)`.
  - Checked without the game: the C rewrite, built with the NDK and run on the phone over all 238
    pixel programs of run69's dump, rewrote all 238; each is the same text as an independent rewrite
    in Python; each compiles with the SDK's `glslangValidator` (HLSL, `-Od`), and none has a 48-entry
    array or the zeroing loop left (pipe 56 keeps four loops of its own program). ninja built it,
    no warning.
  - The run, written before it: unattended. N11b's settings (75% scale, batch 1024, flip pace 30, no
    present thread) plus `PS3RECOMP_VK_FLAT_PS_TOGGLE=20`, `PS3RECOMP_VK_TOGGLE_PS=plain`, the replay
    of `course1` from its snapshot, `CELLNATIVE_RUN_SECONDS=270`, the abort at level 4 for 30 s. A cool
    start, no fan (nobody at the phone). Read as run68: on the course, "on" seconds against the "off"
    seconds beside them, the first 2 s of each window and mixed seconds left out, per pass by number
    with its draw count about the same.
  - If the arrays are kept in memory: the heaviest passes keep 70% or less of their GPU time in the
    plain windows, and the frame rate there rises (run68's flat windows: 7 to 15% and 29.5 fps cool).
  - If the driver already puts them in registers: the plain windows within 10% of the off windows.
    Then the next suspects are the texture lookups (ten a pixel in pipe 194) and full precision.
  - What would show the rewrite wrong: a picture that changes every 20 s (to the owner's eye later,
    or a frame rate that falls in the plain windows), a `fragment translation failed` line, a crash.
- Plain registers in windows, run (8 December 19:33, run70, pack P, unattended: started from the PC,
  the replay of `course1` from its snapshot, nobody at the phone, no fan; a cool start at chip 27.6 C,
  skin 26.5 C; `complete after 270s`, `replay finished`, no fault). Scored as written before it:
  - All GPU work a frame on the course: 41.9 ms in normal windows, 13.8 ms in plain ones (33% kept;
    the flat program in run68 kept 27%). The heaviest passes, draw counts about the same: pass 25
    8.8 -> 1.4 ms (16%), pass 24 7.9 -> 0.9 (11%), pass 17 4.7 -> 0.9 (19%), pass 76 8.2 -> 1.1
    (14%). Every window of a kind alike (normal 39.2 to 47.0, plain 12.5 to 16.4).
  - So the arrays were kept in memory, and they were most of the course's GPU time: by the rule
    written before it, under 70% kept. Nearly all that the flat program removed in run68, the plain
    registers remove too, with the game's own shading.
  - The frame rate: 26.3 fps on the course in plain windows against 19.3 in normal ones (29.1 in the
    first plain window, 23 to 25 later as the phone warmed to level 1 and 2). With the GPU at 14 ms
    the frame is now held by the CPU side, as run68's flat windows showed.
  - The picture: the rewrite renames registers and nothing else (checked text for text against an
    independent rewrite over all 238 programs), so it should look the same; nobody saw it in this
    run. The log said once that a program not in the expected shape was left as it was (how many is
    not counted).
  - Next, written before it: plain registers for every program (`PS3RECOMP_VK_PLAIN_REGS=1`) as the
    base, and the h registers at half precision in 20 s windows against it
    (`PS3RECOMP_VK_TOGGLE_PS=half`), with screenshots in both kinds of window for the owner to
    compare. Making plain registers the default is the owner's call, after they have seen the picture.
- Half registers, built (8 December evening, pack Q = pack P + this, NOT yet run).
  `PS3RECOMP_VK_PLAIN_REGS=half` (every program) or `PS3RECOMP_VK_TOGGLE_PS=half` (the "on" windows)
  declares the h registers `min16float4` in the plain-register rewrite; glslang marks what they hold
  and what writes them `RelaxedPrecision`, which the driver may run at 16 bits. On the RSX the h file
  is fp16, so its values were rounded to fp16 there too; the r registers stay 32-bit. With
  `PS3RECOMP_VK_PLAIN_REGS=1` set as well, the windows compare half against plain. Checked without the
  game: run on the phone over the 238 dumped programs, each is the plain rewrite with only the h
  declarations changed, all compile with the SDK's `glslangValidator`, 155 carry `RelaxedPrecision`
  (the rest use no h register). ninja built it, no warning.
  - The run, written before it: unattended as run70, N11b + `PS3RECOMP_VK_PLAIN_REGS=1` +
    `PS3RECOMP_VK_FLAT_PS_TOGGLE=20` + `PS3RECOMP_VK_TOGGLE_PS=half`, screenshots every 10 s from 60 s
    (kept on the PC with the run, for the owner to compare windows).
  - What it can give is small now: run68's flat windows (10.7 ms) are the floor with no shading at
    all, and plain registers are at 13.8, so all the shading left is about 3 ms a frame. Expected:
    half windows 0.5 to 2 ms under the plain ones, the frame rate the same (the frame is held by the
    CPU side at about 26 fps).
  - The "off" windows of this run are the first run with plain registers everywhere: the course's
    GPU about 14 ms a frame in them, as run70's plain windows, and its frame rate about 26 fps cool.
  - What would show half wrong: banding, blotches or flicker that comes and goes with the windows
    in the screenshots; a `fragment translation failed` line.
- Run71 (the half registers, 8 December 19:41) was stopped by the owner about a minute in, before the
  course: no result. Half registers are still built and untested (`PS3RECOMP_VK_PLAIN_REGS=half`).
- Plain registers are the default (8 December evening, at the owner's word; pack R, sent to the phone,
  NOT yet run as a default). `vk_plain_regs_on` in `libs/video/rsx_vulkan_backend.c`: on unless
  `PS3RECOMP_VK_PLAIN_REGS=0`. Why: run70, the course's GPU time from 42 to 14 ms a frame, 19 to 26 fps.
  The picture has not been looked at by anyone with it on; the rewrite renames registers only. The
  settings file on the phone is N11b (75% scale, batch 1024, flip pace 30, no present thread), with no
  replay, snapshot or self-exit lines. With the GPU at 14 ms the course is held by the CPU side: the
  renderer's own thread (`rsx render`, 65 to 77% of a core in run70's plain windows, its busiest
  functions the per-draw vertex conversion `rsx_vertex_remap_build` and `rsx_vertex_fetch_many`), the
  game's render thread (about 40%) and the six SPU kernels (about 40% each).
- The vertex work, first a measurement (8 December evening, at the owner's word "go ahead with the
  vertex work"). The phone's accumulated profile puts the renderer thread's time in `[libc.so]`
  (699,000 samples, its largest item, a library function whose caller the profile does not say),
  `rsx_vertex_remap_build` (219,000), the driver (96,000), the texture change hashes
  (`eng_texture_content_hash` 73,000, `eng_texture_sparse_hash` 46,000) and `rsx_vertex_fetch_many`
  (73,000). To find who calls the library function, the app is now profileable by the shell
  (`<profileable android:shell="true" />` in `player/AndroidManifest.xml.in`: only `adb shell` may
  profile it), and an unattended run records `simpleperf record -t <the rsx render thread> -g` for 20 s
  on the course. A measurement, not a change to the game; written before it: the library time is
  mostly memory copies (`memcpy`) of converted vertices into the upload ring and of the game's vertex
  and index data, called from the engine's draw path.
- CORRECTED the same evening: run74's profile below was NOT on the course. The replay had drifted and the
  game was in the menus at 113 s (GPU 5 ms a frame, then 0.3). Its figures are the menus'. The course's
  profile is run75's, further down.
- The renderer thread's profile (8 December 20:17, run74: unattended, the replay of `course1`, N11b with
  plain registers by default; `simpleperf record --app org.cellnative.app -t <rsx render> -g`, 20 s from
  113 s, meant for the course but in the menus, 9,756 samples; the shell may only profile the app by its name, `-t` alone was
  refused in run73). Share of the thread's own CPU time:
  - Handling the game's draws (`sink_end`, inclusive) 54%: removing repeated vertices
    (`rsx_vertex_remap_build`) 13.3%, the texture checks (`sink_bind_textures` 13.3%, of it the full
    hash `eng_texture_content_hash` 7.7% and the sparse one 3.2%), the Vulkan draw (`vk_eng_draw`)
    11.0%, converting vertices (`rsx_vertex_fetch_many` and what it calls) 7.6%.
  - Presenting (`vk_eng_present`) 30%: `vk_present_window` 18.8% (of it `vkQueuePresentKHR` 13%, nearly
    all Android's buffer queue), the frame's submission without a wait 6.9%.
  - Reading the command stream itself (`cellGcm_rsx_process_fifo`, own) 5.9%.
  - The prediction written before it (memory copies) was wrong: the library time is mostly `__ioctl`
    (8.9%), the driver's calls into the kernel at submission and present; `memmove` is 3.0%.
- Two cheaper versions with the same results (pack S = pack R + these, NOT yet run in the game):
  - `rsx_vertex_remap_build` (`libs/video/rsx_vertex_compact.c`, now in the patch): a draw whose
    references share one base index and whose vertex ids span at most 4 times its length plus 1,024
    uses a table indexed by (id - lowest id) instead of the hash table: the same unique list in the
    same order, the same occurrence map. Anything else takes the hash path as before.
  - `eng_texture_content_hash` (`libs/video/rsx_draw_engine.c`): four FNV chains over interleaved
    words instead of one, combined with rotations. Its value is only compared with its own earlier
    value, so changing the function changes nothing else; a changed word still changes the result.
  - Checked on the phone, outside the game (`walkertest`, NDK, static): 20,000 random draws (one base
    or a few, narrow and wide ranges, repeats, 1 to 60,000 references) give the same results old and
    new, and a copy with one deliberate error differs in 2,677 of them; every single-byte change tried
    (2,095, sizes 1 byte to 64 KB) changes the hash. Timed on cores 0-3: a draw of 30,000 references
    over 9,000 vertices 172 -> 76 us; a 64 KB hash 9.2 -> 2.9 us. ninja built it, no new warning.
  - The run, written before it: run74's settings and profile again (unattended, the replay, 20 s of
    `rsx render` from 110 s). Predicted: `rsx_vertex_remap_build` under 7% of the thread (13.3) and
    `eng_texture_content_hash` under 3% (7.7); the thread's share of a core on the course (`[cpu]`
    `rsx render`) about a tenth lower; the course's frame rate a little higher, which one run's
    spread may hide (the replay drifts, so seconds do not line up between runs).
- Pack S's profile run (8 December 20:25, run75; unattended, the same settings; the profile from 111 s,
  on the course this time: GPU 14 to 16 ms a frame, about 200 draws a pass; 52,855 samples, no fault).
  The first profile of the renderer thread on the course, so there is no older one to score pack S's two
  changes against; the predictions for them are NOT scored. Its own time:
  - `rsx_vertex_fetch_many` 16.2% (22% with what it calls), `rsx_vertex_remap_build` 12.8%,
    `cellGcm_rsx_process_fifo` 7.4%, `memmove` 6.3%, `rsx_fp_structural_hash` 4.8% (the pixel program
    hashed at every draw, in `eng_pipeline_get`, 11.9% with what it calls), `vk_eng_surface_view` 4.2%,
    the texture hashes 3.9% together. Including what they call: `sink_end` (a draw) 83%,
    `vk_eng_draw` 16%, the present only 3.2% (30% in the menus).
  - The de-duplication's samples are about 90% in the new table path: the course's draws take it, and
    what it costs is two scattered reads a reference (the table and the hash table alike).
  - Threads on the course: `rsx render` 59 to 72% of a core and the game's `LoopRender` 53 to 79%,
    neither at 100%, with the cores held to 34 to 43% of their clock at heat level 2.
- The range path (pack T = pack S + this, NOT yet run): in `rsx_vertex_remap_build`, a draw whose
  references share a base index and span a range of ids at most half as wide as their number takes the
  range itself as its vertex list (id order) and maps each reference to (id - lowest id): no table and no
  scattered reads. Unused ids inside the range are converted too (fewer than half the references). The
  range is always narrower than the references, so the engine still draws through the index buffer, as
  it must (the list is in a new order); a range as wide as the draw would have been drawn without one.
  - Checked on the phone, outside the game: 40,000 random draws (including reversed ranges as wide as the
    draw), every reference lands on its own vertex, a draw that did not shrink keeps its order, never more
    vertices than references; a copy with one deliberate error fails 3,531 times. A draw of 30,000
    references over 9,000 vertices: 171 us before pack S, 17 us now (9,000 vertices against 8,671).
  - The run, written before it: unattended, the same settings, the profile started only once the log
    shows the course (`[RSX gpu]` 10 ms or more, from 60 s). Predicted: `rsx_vertex_remap_build` under 3%
    of the thread (12.8%); `rsx_vertex_fetch_many` about as before or a few points up (the extra
    vertices); `rsx render` on the course a few points of a core lower. The course's frame rate cannot
    be compared from one replay run to another.
- Pack T's profile run (8 December 21:00, run76; unattended, the same settings, the profile from 92 s once
  `[RSX gpu]` read 10 ms or more, so on the course; 52,917 samples, no fault). Scored:
  - `rsx_vertex_remap_build` 5.0% of the thread (12.8% in run75; predicted under 3%): fell by 60%, short
    of the prediction. `rsx_vertex_fetch_many` 20.6% (16.2%; predicted about as before or a few points
    up): up 4.4 points, more than "a few", partly the extra vertices of the range and partly each other
    item's share rising as the remap's fell.
  - `rsx render` on the course 61% of a core against 64% (14 and 28 `[cpu]` lines with `[RSX gpu]` at 10
    ms or more), `LoopRender` 58 against 64%: lower, as predicted, within one run's spread.
  - The log says a person took over the controls 11 times (60 to 62 s, 83 to 87 s, 154 s), each for a
    moment: somebody touched the screen. The replay went on after each.
- The vertex conversion block by block (pack U = pack T + this, NOT yet run): `rsx_vertex_fetch_many`
  converted one attribute over the whole draw, then the next, so a big draw read the game's interleaved
  vertex buffer once per attribute and wrote the whole output once per attribute. It now converts 128
  vertices at a time, every attribute of them, and the component count is a constant in each loop (1 to
  4) so the compiler unrolls it. Each float is computed as before. Checked on the phone, outside the
  game: 4,000 random draws (1 to 8 attributes of every type, elements out of range, attribute 0 missing)
  give the same bytes and the same result old and new; a copy with one deliberate error differs in
  1,700. A draw of 9,000 vertices with five interleaved attributes: 128 -> 115 us. A small gain; the
  next run's profile says whether it is more in the game.
- Pack U's profile run (8 December 20:43, run77): `rsx_vertex_fetch_many` 20.4% of the renderer thread
  (20.6% in run76). The block-by-block conversion gained nothing measurable in the game. The phone left USB
  as the run ended, so the plain settings did not go back; the game was started again at about 20:50 with
  the test's settings (the replay, the save snapshot put back, the self-exit), and the log and timelines
  pulled as run77's are that start's (a person touched the screen 33 times in it). The profile is run77's own.
- The one-run settings file (8 December evening, in `native/android_entry.cpp`, pack V, NOT yet run):
  `CellNative/settings/<ID>.once.txt` is applied after `<ID>.txt` and wins over it, and is renamed to
  `<ID>.once.used.txt` before the game starts (deleted if it cannot be renamed; a WARNING line if
  neither works). The unattended runs push their settings there, so no later start can run with a
  test's settings, whether the phone is on USB or not. The Java side (`ClockLimit`, the sustained mode)
  still reads only `<ID>.txt`.
- The sound on the course, from the timelines of that 20:50 start (pack U, the news settings, the core
  split, 150 s window on the first course; `ftrace_occupancy.py` in the scratchpad):
  - 45 sound blocks in the second (188 needed), 157 sound jobs a block, 5,222 of the game's own jobs,
    12,302 job starts. One block (the 20th) took 26 ms, 5.3 allowed.
  - The kernels are not saturated: each of the six slept 46 to 48% of the second and looked 1%. In the
    logos window (all 188 blocks) they slept 67 to 70%. So the sound on the course is held by waiting,
    not by the kernels' capacity.
  - Much of a block is a serial run of small jobs on one kernel (`AddVector3Modifier_exec.ddf`,
    `BooleanANDModifier_exec.ddf`, `TransformVector3Modifier_exec.ddf` and the like), started 24 to 63
    us apart. The job itself (start to its event) is 27 us at the median. For a vector add nearly all
    of that is the runtime's cost a job (bringing the program in, recognising it, the DMA), not the job.
  - Gaps between job starts with no PPU round trip in them, 150 us or more: 690, avg 568 us, 39% of the
    second (the round trips through the proxy: 564, median 108 us).
  - The Audio Job Thread (tid 7, semaphore 0xb9) waits on its semaphore with a 1 ms limit and is woken
    by a post 48 times in the second; 807 of its waits run out. The notes on `PS3_SEM_SHORT_US` say why:
    nothing posts it when a job is queued for it. About 170 of the long gaps (about 150 ms) end after
    its time ran out. `PS3_SEM_SHORT_US=250` showed no gain in the logos on 6 December (old build); not
    tried on the course.
  - Next, a measurement: a call-chain profile of one SPU thread on the course (run78), for where a small
    job's 27 us go.
- Who the course's sound waits for (the same timeline window; `ftrace_soundchain.py` and
  `ftrace_longwait_who.py` in the scratchpad). Correction to the note above: the serial run of
  `..._exec.ddf` jobs is the game's own work, not the sound's (sound programs are named `spu*`).
  - The sound jobs alone: 7,080 in the second; from a sound job's end to the next sound job's start,
    275 waits of 500 us or more made 494 ms, and in nearly all of them some kernel was asleep or
    looking (the next job was not ready). In the logos the long waits are one a block (188, the mixer
    ahead and idle until the next period); on the course they are about six a block.
  - Of the 565 waits of 150 us or more (573 ms), 119 (161 ms) end soon after the Audio Job Thread's 1 ms
    wait ran out, its work ready and nobody telling it; most of the rest follow a post to Job Thread 0
    or 1 (the hand-off through the PPU).
  - The SPU thread's own profile on the course (run78, one SPU thread, 20 s from 160 s, on pack U):
    the game's `job_surfaceanalysis_ridgiprocity` 16%, the kernel's scan 6%, `job_skinpack` 6%, then
    the runtime's own costs a job: `spu_step` 3.0, `spu_module_claim` 2.9, `sched_yield` 2.7,
    `memmove` 2.7, `spu_drain_call` 2.5, `syscall` 2.4, `spu_idle_after_cmd` 2.3, `spu_wrch` 2.2,
    `spu_lookup` 1.6. (Pack V's convert failed: the disk was full at its last step, so run78 had pack U
    and no one-run settings file.)
- The short waits in windows (pack V2 = pack U + the one-run settings file + this, NOT yet run):
  `PS3_SEM_SHORT_TOGGLE=<s>` with `PS3_SEM_SHORT_US=<n>`: the cap on 1 ms semaphore waits applies only
  in every second window of that many seconds (off first); the log says `[sem-short] the short waits
  ON/off at T s (window W)`. `runtime/syscalls/sys_semaphore.c`, in the patch.
  - The run, written before it: unattended, run77's settings with `PS3_SEM_SHORT_US=100`,
    `PS3_SEM_SHORT_TOGGLE=20`, 270 s. Read on the course: `[audio-feed]` blocks a second in "on" windows
    against the "off" windows beside them, the first 2 s of each window left out.
  - Expected if the Audio Job Thread's timer holds the sound: 10 to 25% more blocks a second in "on"
    windows on the course (about 160 of 573 ms waited, cut to a tenth), and no change in the logos
    (already 188). Cost: the three job threads wake up to 10,000 times a second each; `[cpu]` higher
    for them in "on" windows by 5 to 15% of a core each.
  - What would show it wrong: "on" windows within the spread of "off" ones on the course.
- The short waits in windows, run (8 December 21:23, run79, pack V2; unattended, the one-run settings file
  taken and renamed as built, the replay, 270 s, no fault). Scored:
  - On the course: 61.3 sound blocks a second in "on" windows (84 s) against 58.8 in "off" ones (82 s),
    lowest tenth 39 and 40. About 4%, inside the spread between neighbouring windows. The prediction (10
    to 25% more) is WRONG: the Audio Job Thread's 1 ms timer is not what holds the course's sound. Its
    timeouts came before many long waits, but the waits do not shorten when it looks ten times as often.
  - Elsewhere (logos, menus, loads): 180 against 137 a second, but the "on" and "off" windows fell on
    different scenes (two loads in "off" ones), so this is not a clean comparison. CPU of the job threads
    and kernels about the same in both.
- What the course's long waits are (run79's 150 s window, `ftrace_waitdump.py` in the scratchpad): before a
  `spumixer`, a serial run of about 40 small "modifier" jobs on one kernel (`MultiplyFloatModifier_exec.ddf`,
  `TransformVector3Modifier_exec.ddf`, `firstorderlowpassfiltermodifier_exec`,
  `linearspringfiltermodifier_exec`, ...), 40 to 100 us apart, released kernel to kernel with no PPU thread
  in between; then Job Thread 0 hands out the `spumixer`. One wait of 2.9 ms was this chain. These are the
  audio engine's parameter graph (my `spu*` filter left them out of the sound jobs), and a modifier's own
  code does next to nothing: in the SPU thread's profile (run78) the modifier programs' own time is under
  0.1%, the runtime's SPU functions 26%, libc 10%, the kernel's lifted code 7%. So the chain's pace is the
  cost the runtime adds a job.
  - The log has 84 `[spu-module] ... Modifier_exec.ddf ... left to the interpreter` lines: a compiled
    candidate that shares a modifier's entry (+0x30) but not its code. Whether the program really in local
    store then runs interpreted is what run80 (`SPU_INTERP_STATS=10`, on the course) shows. Interpreted
    jobs write no job record to the timeline, so a timeline undercounts such a chain.
- The interpreter on the course (8 December 21:30, run80, pack V2, unattended, `SPU_INTERP_STATS=10`, no
  fault): 4 to 6 million SPU instructions a second interpreted on the course, against 0.3 to 0.8 in the
  logos and menus. Nearly all of it in local-store pages 0x800 to 0x5800 credited to the job kernel's own
  image, which is what the statistics do for code in no resident program: job programs loaded there that
  no claim recognised, so they run interpreted from their start to their end. The entries inside claimed
  programs (`spurechannel` and two others at 0x1174, 0x1138, 0x1AB0, 0x10D8: case code not lifted) are a
  smaller part. Which programs sit at 0x2000 to 0x3000 on the course, and why no claim takes them, is not
  known yet.
- Naming the interpreter's entries (pack W = pack V2 + this, NOT yet run): with `SPU_INTERP_STATS`, the
  first time an entry is counted in a report period its 32 bytes are looked for in every lifted job
  program, and the report line names up to three: the program, the offset, whether all of its lifted
  code is in local store at the base that gives, and whether the entry is a claim key (a function
  start). `spu_interp_name_entry` in `runtime/spu/spu_channels.c`, the hook in `spu_interp.c`, in the
  patch. "in no lifted job program" would mean the converter never found that program.
- Run81 (8 December 21:44, pack W, the entries named): the names change between report periods for one
  address (the entry at 0x3020 was `AssetStream_zlib`, then `corerenderpostfx_job_colourcubegen`, then in no
  lifted program): one place in local store holds many programs over a run, so counting by address mixes
  them. Seen: `spusndplayer1+0x174` (all of its code in local store, not a function start the lifter made)
  entered about 14,000 times a second; and variants of `module_16E6E00` that differ from the lift at +0x32.
  - Why `module_16E6E00` fails: the lifter made a 4-byte function at its LS 0x1030 out of four zero bytes
    in the file (`m113_spu_func_00001030`). The job kernel enters a program at +0x30 and the word there is
    written at load time, so the whole-code comparison fails at that word and the program runs
    interpreted. 12 of the 354 programs have such an all-zero lifted function (`module_16E6E00`, the two
    zlib/lzma codecs, `AssetStream_zlib`, `job_edgepostmlaa`, five humanik solvers, two query tasks). All
    are the game's jobs, none the sound's. Not fixed yet.
- Built, NOT yet run (pack W3): the interpreter's entries keyed by address and the bytes there, ranked by the
  instructions each one ran (`[spu-interp] ... top entries (steps, calls)`); and `PS3_FTRACE_MFC=1`, every
  MFC command on the timeline as `PS3_FT_SPU_MFC` (kind 25: a = command | size << 8, b = LS address, the
  span covering the runtime's handling and the idle bookkeeping), to split a small job's 70 us into the
  kernel's own code and the runtime's handling of its transfers.
- Pack W3's first two runs (22:28 and 22:33) ran pack W, not W3: the converter's import of the new pack
  was still going in the app when the run script asked for "play", and the old pack started (the log's
  `CELLNATIVE_PACK` line says which pack ran). Fixed twice, NOT yet on the phone: the run script stops a run
  whose `CELLNATIVE_PACK` is not the pack just made (`EXPECT_PACK`), and the app now holds a "play" that
  comes while an import is running until it ends, and logs `import: ... added` or `failed`
  (`Actions.importing`, `afterImport`; `LibraryActivity.startAsked`). `classes.dex` rebuilt and in the
  installed converter; the next convert's app has it.
- Run82 (8 December 22:41, pack W3, unattended, `SPU_INTERP_STATS=10`, the interpreter's entries ranked by
  the instructions they ran; 270 s, no fault). On the course, of 35 to 56 million interpreted SPU
  instructions in 10 s:
  - `module_16E6E00` 75 to 85%: 16 to 23 million at one entry (+0xF58, about 1,000 instructions a call,
    15,000 to 20,000 calls) and 14 to 15 million at another (+0x148), the rest at four more. This is the
    program with the all-zero lifted function at +0x30 (run81): its claim fails at that word every time,
    and it runs interpreted from its start to its end. A game job, not the sound's, but on the same six
    kernels as the sound chain.
  - Then the sound programs: `spusndplayer1` (+0x174 and +0x138, 2.5 to 3.3 million, 100,000 to 130,000
    entries), `spuroute` +0x7A0, `spusend` +0xAA8 and +0xAB0 (1 to 1.7 million each).
  - Why the sound programs' entries are interpreted (read in their code): each is a routine the mixer
    calls through a pointer, and the pointer holds a padding word (`nop`) in front of the routine. The
    function finder either began the function after the padding (`spusend` 0x1AAC for 0x1AA8, `spuroute`
    0x17A4 for 0x17A0) or ran the function before it across its return (`spusineplayer` 0x1108,
    `spusndplayer1` 0x1160). So the address called was no entry, and every call began in the interpreter.
- Two lifter changes (pack X, in `tools/spu_raw_modules.py`, in the patch; NOT yet run):
  - `_zero`: a detected function made of zero words is dropped (data: the job program's entry word that
    the loader writes, and padding). 23 such in 12 programs.
  - `_after_jumps`: after every `bi $0` (a return) and `br` inside a function, each word up to and
    including the first that is not padding becomes an entry, when the code from there is code. 6,406
    more entries over the 354 programs; all four entries above are among them. Under the same switch as
    the switch cases, so a program whose lift fails with them is lifted again without.
  - Checked without the phone: the new functions run over the stored code of all 354 programs. The convert
    lifts and compiles them all again.
- Pack X's run, written before it: unattended, run82's settings (N23: the replay of `course1`, 270 s,
  `SPU_INTERP_STATS=10`), the pack checked by its date. Compared with run82 on the course:
  - Interpreted SPU instructions under 1 million a second on the course (run82: 3.5 to 5.6 million);
    `module_16E6E00` and the four sound entries gone from the ranked entries.
  - `[spu-jobs]` claims of `module_16E6E00` up (run82: 3,449 in 10 s) and the job timeline's sound jobs a
    block unchanged (the same work, now compiled).
  - The SPU threads' share of a core a few points lower each (run82: 36 to 40%).
  - Sound on the course: run82 37 to 70 blocks a second. Expected: a little more, perhaps 10 to 30%, since
    the kernels were asleep half the time and the sound is held by waiting, not by their capacity; a
    shorter `module_16E6E00` frees a kernel sooner for the next sound job. Not 188.
  - What would show it wrong: a crash, the game hanging, jobs not starting, or a lift that failed for a
    program (the convert's log says which were lifted again without the new entries).
- Pack X's run (8 December 23:09, run84; unattended, run82's settings, the pack checked by its date; 270 s,
  no fault; the convert lifted and compiled all 354 programs with the new entries, none left to the
  interpreter, 57,886 entries registered against 51,508). Scored:
  - Interpreted SPU instructions on the course 0.0 to 0.1 million a second (run82: 3.5 to 5.6 million).
    Held, by far.
  - `[spu-jobs]` 200,000 to 207,000 claims in 10 s on the course, 169 to 177 programs (run82: 119,000 to
    154,000, 95 to 97): the modifier programs are claimed now. Calls that lose their host frames 2,000 to
    5,000 in 10 s (10,000 to 14,000).
  - The SPU threads 40% of a core each (42%). Within the spread.
  - Sound: in the logos and menus 168 blocks a second on average (run82: 96), so nearly whole there. On the
    course 83 blocks with the cores held to 70% or more (76), 67 over all of it (71; run84's cores were held
    to 31 to 43% for a stretch, run82's never under 49%). The course's sound gained little, as predicted.
  - The course's timeline (150 s, 80 blocks): 12,820 sound job starts in the second (the run78 window had
    7,080), the six kernels asleep 44 to 50%; waits of 500 us or more between sound jobs 311, 392 ms. Read
    one by one: in some all six kernels sleep for 1 to 1.5 ms with nothing queued until the PPU side queues
    a job; in others a serial run of about 20 modifier jobs on one kernel, 40 to 60 us apart, comes before
    the `spumixer`. Compiled now, the modifiers still take 40 to 60 us each against 5 to 8 us for small jobs
    handed out together. Next: the DMA-command timeline on the course (run85) for what a kernel does
    between two modifiers.
- The profile's names of job-program functions now keep the program (`spu_func_00001150@m025`; the
  number is the directory under `work\BLUS30849\spu_modules`, m025 = `spusend`). Before, 354 programs'
  functions at one address were one name, and `spu_func_00001150` (11 to 15% of all samples) could be any
  of 30 programs. `prof_short` in `native/android_entry.cpp`; in pack X2.
- Run85 (8 December 23:20, pack X2, unattended, `PS3_FTRACE_MFC=1`, both timeline windows on the course at
  120 and 180 s; 270 s, no fault). What a kernel does in a modifier job's cycle (from one job's start to the
  next on the same kernel, with no sleep in between; 3,510 such cycles in the 120 s window,
  `ftrace_jobcycle.py` in the scratchpad): median 42.6 us (33 to 48 by modifier), of it
  - inside the MFC commands (the runtime's handling of the 7 transfers a job: its inputs, a put of its
    output, the next program's code) 7%, about 0.3 to 0.5 us a command;
  - from the job's start (its claim) to its first command: median 9.3 us (24%);
  - between its commands: median 16.8 us in all (42%);
  - from its last command (the GET of the next program's code, 10 to 13 KB) to the next program's claim:
    median 11.5 us (27%). That is the kernel's own code plus the runtime recognising the program.
  So a tiny modifier costs about 40 us of code, nearly none of it in DMA. A call-graph profile of one SPU
  thread on the course (run86) is next, to say which code.
- Run86 (8 December 23:28, pack X2, unattended, `simpleperf -g` on one SPU thread on the course, 20 s): of the
  thread's running time the game's own jobs 38% (`job_surfaceanalysis_ridgiprocity` 17%, `job_skinpack`
  9.5%), the runtime and libc 34.5%, the sound programs 16%, the job kernel 7%, the modifiers 1.6%. The
  course's sound is not short of SPU time (the kernels sleep about half of it): it is a nearly serial chain
  whose hops are the limit (12,800 sound jobs a second, about 78 us a hop; 188 blocks would need about 34).
- Run88 (8 December 23:40, the same, on "Job Thread", the PPU thread that queues the next job after a sound
  job's end): half of its CPU is the emulation of PPU reservations. `ppu_resv_break_line` 16%, `ppu_stwcx32`
  12.5%, `ppu_stdcx64` 9.5%, `spu_coh_notify_write` 5%, `spu_lockline_lock` 4.4%; `syscall` (the
  semaphores) 24%. Every write to a 128-byte line an SPU has reserved (the job queues are such lines: the
  kernels poll them with GETLLAR) and every successful store-conditional walks all registered PPU contexts
  (65 at most) to break their reservations.
- The runtime has an opt-in for that already (`PS3RECOMP_PPU_RESV_OPEN_COUNT=1`, `ppu_resv_open_note` in
  `runtime/ppu/ppu_loader.cpp`): each lwarx/ldarx counts itself open on its line, and a break skips the walk
  when no other context has an open reservation there. It needs the PPU code lifted with
  `--resv-open-count`, which the converter never passed. Now `CELLNATIVE_RESV_OPEN=1` in the converter's
  environment does (`lift` in `cellnative.py`; the lift's stamp records it, so switching it re-lifts the PPU
  code, about 30 minutes, and recompiles the game). In such a build, without the setting each note is one
  branch, so the same pack is its own control. NOT yet run.
- Its runs, written before them: pack Y (pack X2 lifted with `CELLNATIVE_RESV_OPEN=1`), two unattended runs on
  the course with the job thread profiled at 140 s: run89 with `PS3RECOMP_PPU_RESV_OPEN_COUNT=1`, run90
  without (the control on the same build).
  - In run89's log `[ppu-resv] open reservation counts on`; in its profile `ppu_resv_break_line` under 3% of
    the job thread (run88 16%), `ppu_stwcx32` and `ppu_stdcx64` together under 12% (22%). Run90's like run88's.
  - The job threads' share of a core lower by a third or more in run89; the hop from a job thread running to
    the next job's start shorter, so more sound jobs a second on the course. Sound on the course: run84 83
    blocks a second at 70% of the clock or more; expected 10 to 30% more in run89 than in run90 at the same
    clock. Not 188.
  - What would show it wrong: a hang or a crash (a reservation that should have been broken and was not: a
    lost update in the game's lock-free queues, which would show as jobs lost, the sound stopping for good,
    or the game freezing), or no change in the profile (the walk was not the cost).
- Pack Y's runs (9 December 01:44 and 01:48, run89 counts on, run90 off; unattended, the replay, 240 s, no fault,
  5,722 and 5,705 flips): `[ppu-resv] open reservation counts on` in run89, and `ppu_resv_break_line` gone from
  its profile (3.5% of the same thread in run90). The PPU job threads together 39% of a core on the course
  against 45% (predicted a third lower: WRONG, 13%). Sound on the course 70.8 blocks a second against 73.4,
  with the cores held to 64% against 54% (predicted 10 to 30% more: WRONG). The walk was not what holds the
  chain. `CELLNATIVE_RESV_OPEN` stays off by default. The profiles were of another "Job Thread" than run88's
  (several threads match the name; the run script takes the first), so they compare with each other only.
- The clock does not move the course's sound: run89 at 64% of the clock 71 blocks, run90 at 54% 73 (and on 7
  December the hops did not lengthen from 80% to 61%). So most of a hop is waiting, not computing.
- The course's dead time, read again (run84's 150 s window, `ftrace_waitkinds.py` in the scratchpad): 579
  stretches of 150 us or more with no job start anywhere, 391 ms of the second. At their middle, counting each
  kernel napping, looking or pausing as free: 0 or 1 kernel in a job 170 ms, 5 or 6 in a job 115 ms. So both:
  stretches with free kernels waiting for the PPU side to queue the next job, and stretches where the game's
  long jobs fill the kernels (`job_surfaceanalysis_ridgiprocity` 6.5 ms a job, `rasterize` 4.9,
  `contactgenerator` 3.7, `skinpack` 2.2). `ridgiprocity`'s hot loop is plain float work, already on the
  fast round-toward-zero path (`SPU_FLOAT_RZ` is on by default); nothing cheap there.
- The PPU round trip's step 5 (a job thread running to the next job's start, 39 us median), split (run85,
  `ftrace_step5split.py`): the job thread queues the job in 17 us (median); when it is left to an SPU that
  was looking (2,247 of 2,562), that SPU starts it 35 us later (90%: 74); when a sleeper is woken (315), 46
  us, but 1.1 ms at 90% (a wake that does not arrive and the nap runs out). The 35 us of a looking SPU, by its
  MFC commands: about 25 commands (the table, the claim's GETLLAR/PUTLLC pairs, the job, its program), 10 us
  inside them, little between them, and 6 to 10 us from the last command (the GET of the program's code) to
  the job's start. That last stretch is the runtime recognising the program (`spu_module_claim`).
- Why the claim is slow: it looks the 16 bytes at the entry up among every program's function starts, and
  212 of SSX's 354 programs have the same 16 bytes at their entry (+0x30; 124 of them the audio engine's
  modifiers, the sound's serial chains), 55 more another 16. So a claim tried about half of the group, each a
  16-byte compare, a compare of that program's code and a cache miss on its bytes, before the right one. In
  the profile (run91, an SPU thread on the course, pack Y) `spu_module_claim` is 3.6% of the thread with what
  it calls, about 5 us a claim. Two programs of the group agree for 37 bytes from the entry at the median.
- The second key (pack Z, in `runtime/spu/spu_channels.c`, in the patch; NOT yet run): each entry's key also
  holds a hash of up to 64 bytes from the entry, only bytes inside the lifted code range that holds it, which
  a full match compares anyway; a candidate whose second hash differs from local store's is passed over
  without touching its program. So no program that matched before can be refused. `SPU_MODULE_KEY2=0`
  (settings file) turns it off, for the control run on the same pack. Compiled into the build tree, no new
  warning.
- Its runs, written before them: pack Z, run85's settings (both timeline windows on the course, MFC commands
  on), run92 with the second key, run93 with `SPU_MODULE_KEY2=0`. Compared with each other.
  - From the last GET of a job's program to its start (the looking SPU's take): run93 6 to 10 us, run92
    under 2 us. The modifier's cycle (`ftrace_jobcycle.py`, run85 42.6 us median) 5 to 8 us shorter in run92.
  - `[spu-jobs]` claims and programs the same in both (no program lost to the interpreter): `[spu-interp]`
    not in the settings, so watched as claims a program and as `left to the interpreter` lines.
  - Sound on the course: the chain's hop about 10% shorter, so 5 to 15% more blocks a second in run92 than
    in run93. Not 188.
  - What would show it wrong: a program claimed less often or not at all in run92 (a key that refuses its
    own program), a hang or a crash, or the stretch before a job's start unchanged (the time was not the
    candidates).
- Pack Z's first pair (9 December 02:10 and 02:15) is void: run93 (the second key off) never left the menus
  (the replay lost a press; `[RSX gpu]` 5 to 6 ms a frame throughout), and the run script did not pull the
  timeline files, so run92's were overwritten by run93's. Run92 itself: 156 to 171 programs claimed in 10 s on
  the course, as run84 (169 to 177), so the second key lost no program that run shows. The script now pulls
  and clears the timelines; the pair is run again.
- Why a woken SPU sometimes starts its job a millisecond late (run85's timeline, `ftrace_lostwake.py` in the
  scratchpad): every such nap ends "woken", none times out, but 173 of 877 end 100 us or more after the wake
  (median 337 us, 90% 1.5 ms; a nap asked for 100 us lasted 1.4 ms). The thread is woken and gets no core.
  The core split keeps the six SPU kernels on four cores (0-3); of the late wakes 35% came while four or more
  other kernels were in a job, of the timely ones 9% (three or more: 64% against 23%). So when the game's
  long jobs hold four kernels, a sound kernel woken for the chain's next job waits for a time slice.
- The test for it, written before it runs: pack Z with the claim setting that wins, plus
  `CELLNATIVE_CORES_SPU=0-5` and `CELLNATIVE_CORES=4-7` (six cores for the six kernels; the PPU threads and the
  renderer keep 4-7, so they share 4 and 5 with two kernels), the course's timeline windows as run85.
  - Late wakes (100 us or more after the wake) under 10% of wakes (run85: 20%); `[runq]` the SPU kernels'
    wait a second down by half or more.
  - The course's dead stretches with 5 or 6 kernels in a job shorter, and sound on the course 10 to 25% more
    blocks a second than its control at the same clock.
  - The cost to watch: the picture. The PPU threads now share two cores with kernels; if the course's frame
    rate falls by more than 10% or `[runq]` shows the render or game threads waiting more, the overlap is
    wrong and the next try is the kernels on 0-5 and the rest on 6-7 only.
- Pack Z's second pair (02:21 to 02:41, the run script now retrying a run that never reaches the course): run92
  (second key) reached the course only at about 170 s, so its fixed timeline windows fell on the menus and the
  load; run93 (control) was on the course at 120 and 180 s. They do not compare. Run93 gives the control's
  figures on the course: from the last MFC command to a job's start (the claim) median 3.0 us, 75% 8.2, 90% 12;
  a modifier's cycle 32 to 37 us at the median; a job left to a looking SPU started 29 to 33 us after it was
  queued. Two drifted replays in a row on the same pack (and two more before) make run-against-run pairs on the
  course unreliable: the replay is not good enough to carry this A/B.
- So the A/B goes inside one run (pack Z2, compiled, NOT yet run): `SPU_MODULE_KEY2_TOGGLE=<s>` turns the second
  key off and on in turn, windows of that many seconds (off first), and every 10 s `[spu-claim]` gives for each
  mode the claims, how many found nothing, the candidates each compared (past both keys) and the time each took
  (measured around the claim). `spu_module_claim` in `runtime/spu/spu_channels.c`, in the patch.
  - The run, written before it: unattended, N21's settings plus `SPU_MODULE_KEY2_TOGGLE=20`, read on the course.
  - Candidates compared a claim: 50 or more with the key off (half of the 212-program group for a modifier, fewer
    for others), under 3 with it on. Time a claim: 3 to 10 us off, under 1.5 us on.
  - Sound on the course, "on" windows against the "off" windows beside them (first 2 s of each left out): 5 to
    15% more blocks a second. Small against the spread between windows; the claim figures are the test.
  - What would show it wrong: the same candidates and time in both modes (then the cost is elsewhere in the
    claim), or claims that find nothing far more often with the key on (a key that refuses its own program).
- The second key in windows, run (9 December 02:50, run94, pack Z2, unattended, N21 + `SPU_MODULE_KEY2_TOGGLE=20`,
  on the course from about 60 s, 240 s, no fault). Scored against what was written before it:
  - Candidates compared a claim on the course: key off 20 to 35 (in the menus 1.3 to 5), key on 0.9 to 1.0.
    Predicted 50 or more off: fewer, but the cut is as large as expected.
  - Time a claim (measured around it): off 3.5 to 4.7 us on the course, on 1.8 to 2.4 us. Predicted under 1.5
    on: WRONG, about 2 us remain, which is the comparison of the one right program's whole code.
  - Claims that found nothing: the same share in both modes (about a third on the course), so the key refuses
    no program of its own.
  - Sound on the course: "on" seconds 66.8 blocks a second (61 s), "off" 73.1 (49 s). The prediction (5 to 15%
    more) is WRONG: no gain, if anything the other way, within the spread between windows.
  - So the claim is about 2 us cheaper and the chain does not move. The second key stays on (it is the default;
    `SPU_MODULE_KEY2=0` turns it off), as a cheaper claim with no cost seen, but it is not a lever for the sound.
    Like the reservation walk (run89/run90), a cost on the chain's path that was measured away without the
    sound changing: the course's sound is not held by the SPU side's own handling of a job.
- The SPU threads' cores in windows (pack Z3 = pack Z2 + this, in `native/android_entry.cpp`, compiled into the
  build tree, NOT yet run): `CELLNATIVE_CORES_SPU_TOGGLE=<s>` with `CELLNATIVE_CORES_SPU_ALT=<cores>` puts the SPU
  threads on their own cores (the split's 0-3) and on the other set in turn, windows of that many seconds, moved
  at the report thread's 5 s ticks; the log says `[cellnative] core toggle at T s: N SPU threads on cores C
  (window W)` at each move. The six-core test (written above, after run85) inside one run instead of a pair.
  - The run, written before it: unattended, N21's settings with `CELLNATIVE_CORES_SPU_TOGGLE=20`,
    `CELLNATIVE_CORES_SPU_ALT=0-5` (the rest stays on 4-7 by the split), the timeline at 130 s (a 0-3 window) and
    150 s (a 0-5 window). The predictions are those of the six-core test: late wakes under 10% of wakes in the
    0-5 window (20% in run85), the SPU kernels' `[runq]` wait down by half or more in 0-5 windows, sound on the
    course 10 to 25% more blocks a second in 0-5 windows than in the 0-3 windows beside them; the cost to watch,
    the course's frame rate (`[RSX FPS]`) more than 10% lower in 0-5 windows, or the render threads' `[runq]` up.
- What ends the course's long stalls (run93's 120 s window on the course, at the desk; `ftrace_deadend.py`,
  `ftrace_whoqueued.py`, `ftrace_postpath.py`, `ftrace_evq2proxy.py` in the scratchpad): stretches of 300 us or
  more with no job start anywhere made 523 ms of the second (508 of them), 265 ms of it after a sound job. Of 187
  that end with a job queued for an SPU, 68 end on a job thread woken by a post, 67 on a job thread's 1 ms wait
  timing out (the job was there and nothing woke it; why is not known), 49 on another thread. Of the posted ones,
  the step that is long is the proxy's: the SPU's event comes 15 to 35 us into the stretch, and the proxy ("ppu Job
  Manager", tid 4) is still inside its receive 600 to 900 us later. Over the whole second, 94 of 1,569 events on
  its queue reached it 100 us or more late (0.1 to 14 ms, spread, not a timer), 148 ms in all; the median is 8 us.
  `[runq]` says the proxy waits 180 to 220 ms a second for a core, the most of any thread, with both job threads
  next (125 to 240). The job thread's loop, read in the lifted code (`func_0082BAC4`): it takes a job from three
  queues, and when all are empty it puts a waiter node (descriptor 0x01A358F8/0x01A358F0, `func_0082C028`) on
  each, sets its sleeping flag (+0x21) and waits on its semaphore for [manager+0xECC] ms (1).
- The hand-out threads' priority in windows (pack Z4 = pack Z3 + this, in `native/android_entry.cpp`, compiled
  into the build tree, NOT yet run): `CELLNATIVE_PRIO_HANDOUT=<nice>` puts the four hand-out threads (`ppu Job
  Manager`, the two `ppu Job Thread`, `ppu Audio Job Thread`) at that nice instead of the game threads' -4;
  `CELLNATIVE_PRIO_HANDOUT_TOGGLE=<s>` alternates -4 and it in windows (-4 first) and logs `[cellnative] hand-out
  priority at T s: N threads at nice X (window W)`. The renderer's own thread is already at -10.
  - The run, written before it: unattended, N21's settings plus `CELLNATIVE_PRIO_HANDOUT=-10`,
    `CELLNATIVE_PRIO_HANDOUT_TOGGLE=20`, the timeline at 130 s (a -4 window) and 150 s (a -10 window).
  - Predicted if the proxy's late wakes are waits for a core: in -10 windows the four's `[runq]` wait under half
    of the -4 windows beside them (the proxy under 100 ms a second); in the 150 s window under 30 events reach the
    proxy 100 us or more late (run93: 94, 148 ms); sound on the course 5 to 15% more blocks a second in -10
    windows than in the -4 windows beside them.
  - The cost to watch: `LoopRender` and the game threads waiting more in -10 windows, and the course's frame rate
    lower by more than 5% there.
  - What would show it wrong: the four's wait unchanged at -10 (nice does not decide who gets the core here), or
    the wait falling with no change in the late events and the sound (the late wakes are something else).
- The hand-out threads' priority in windows, run (9 December 04:23, run96, pack Z4 (the pack also carries Z3's
  core toggle, off), unattended, N21 + `CELLNATIVE_PRIO_HANDOUT=-10`, `CELLNATIVE_PRIO_HANDOUT_TOGGLE=20`; a cool start
  at skin 25.5 C; on the course from about 60 s, 182 course seconds, `complete after 240s`, no fault). The log says
  all four threads were set each time (`4 threads at nice -10`, `setpriority` answered 0). Scored on the course,
  the first 2 s of each window and the first `[runq]` line after a change left out (`score_window_toggle.py` in the
  scratchpad):
  - `[runq]`, ms a second ready with no core, -10 windows against -4 windows: job threads 150 against 163, the proxy
    133 against 122, the Audio Job Thread 93 against 93. Predicted under half: WRONG, unchanged.
  - Queue 0's events that reach the proxy 100 us or more late: 106 (45 ms) in the 150 s window (-10) against 119
    (62 ms) in the 130 s window (-4). Predicted under 30: WRONG. Two thirds of them are 100 to 400 us late; the rest
    reach 5 ms.
  - Sound on the course: 70.2 blocks a second in -10 windows against 82.3 in -4 windows. Predicted 5 to 15% more:
    WRONG, if anything the other way, within the spread between windows. The frame rate the same (29.4 against
    29.5), so no cost there.
  - So, by what was written before it: nice does not decide who gets the core here. With the core split the four
    hand-out threads share cores 4-7 with the other PPU threads and the renderer, and the threads that ran there
    added up to roughly 1.1 s of the 4 s a second those cores have, yet every one of them waits 50 to 160 ms a
    second, our own input thread too (108 ms ready for 3 ms run). Waits that do not follow priority or load point
    to the time a woken thread's core needs to start running it (a core coming out of idle) rather than to other
    threads holding the core. Not shown: the timeline does not record cores.
  - The 1 ms timeouts of the job threads in run93's stalls follow from the same delay: a proxy more than 1 ms late
    lets the waiting job thread's own timer run out first.
- The SPU threads' cores in windows, run (9 December 04:28, run95, pack Z4, unattended, N21 +
  `CELLNATIVE_CORES_SPU_TOGGLE=20`, `CELLNATIVE_CORES_SPU_ALT=0-5`; a start at skin 31.0 C; on the course from about
  70 s, 151 course seconds, `complete after 240s`, no fault). Scored on the course as run96, the timeline at 130 s
  (0-3) and 150 s (0-5):
  - Late wakes (a woken SPU's nap ending 100 us or more after the wake): 77 of 698 (11%) on 0-5 against 160 of 848
    (19%) on 0-3. Predicted under 10%: nearly.
  - `[runq]`, the six SPU threads: 118 to 121 ms a second on 0-5 against 179 to 184 on 0-3. Predicted down by half:
    down by a third.
  - Sound on the course: 54.8 blocks a second on 0-5 against 65.9 on 0-3. Predicted 10 to 25% more: WRONG, 17% less.
  - The cost: the frame rate the same (29.4 against 29.5), but every PPU thread waited more on 0-5, as cores 4-5 now
    carry SPU threads too: the job threads 180 against 154 ms a second, the proxy 169 against 152, the Audio Job
    Thread 132 against 119, `LoopRender` 114 against 74.
  - So the SPU kernels' late wakes are partly a lack of cores, as run85 suggested, but giving them cores the
    hand-out threads use costs the sound more than it gains. The chain is held more by the PPU hand-out side than
    by the SPU side: the next test (the hand-out threads on 6-7, below) moves the other way.
- Where the hand-out threads run (run95, sampled live: `/proc/<pid>/task/<tid>/stat` read in a loop for 20 s on
  the course, about 1,600 samples a thread): job thread 0 on core 5 82% of samples, job thread 1 on core 4 80%, the
  proxy and the Audio Job Thread on 4-5 80% and 73%. Each job thread was in state R (running or ready) 43% of
  samples, the proxy 25%. The renderer (`rsx render`) sat on core 7 57% of samples. So the scheduler packs the hand-out
  threads onto the two mid cores of their four (4-7) and leaves the big cores 6-7 to the renderer, and priority does not
  change that (run96).
- The hand-out threads' cores in windows (pack Z5 = pack Z4 + this, in `native/android_entry.cpp`, compiled into the
  build tree, NOT yet run): `CELLNATIVE_HANDOUT_CORES=<cores>` puts the four hand-out threads on those cores, and with
  `CELLNATIVE_HANDOUT_CORES_TOGGLE=<s>` on the cores each had at first sight and on those in turn (their own first),
  moved at the report thread's 5 s ticks; the log says `[cellnative] hand-out cores at T s: N threads on C (window W)`.
  - The run, written before it: unattended, N21's settings plus `CELLNATIVE_HANDOUT_CORES=6-7`,
    `CELLNATIVE_HANDOUT_CORES_TOGGLE=20`, the timeline at 130 s (their own cores, 4-7) and 150 s (6-7).
  - Predicted if the packing onto 4-5 is what they wait for: in 6-7 windows the four's `[runq]` wait under half of the
    windows beside them (run96: job threads 150 to 163 ms a second, the proxy 122 to 133); queue 0's events reaching
    the proxy 100 us or more late under 50 in the 150 s window (run96: 106 and 119); sound on the course 10 to 25%
    more blocks a second in 6-7 windows.
  - The cost to watch: the renderer shares 6-7 with them, so `rsx render` and `LoopRender` waiting more and the
    course's frame rate lower by more than 5% in 6-7 windows; and the big cores cost more power a unit of work
    (not readable per window).
  - What would show it wrong: the four's wait unchanged on 6-7. Then it is not where they are packed but the wake
    itself (a core leaving idle, or the scheduler's wake path), and placement is not the lever.
- The hand-out threads' cores in windows, run (9 December 04:35, run97, pack Z5, unattended, N21 +
  `CELLNATIVE_HANDOUT_CORES=6-7`, `CELLNATIVE_HANDOUT_CORES_TOGGLE=20`; a cool start at skin 25.7 C; 181 course
  seconds, 240 s, no fault). Scored on the course as run96, the timeline at 130 s (their own cores) and 150 s (6-7):
  - `[runq]` in 6-7 windows against their own: job threads 83 against 142 ms a second (41% less), the proxy 123
    against 154 (20% less), the Audio Job Thread 128 against 106 (more). Predicted under half: WRONG for all but
    near for the job threads.
  - Queue 0's events reaching the proxy 100 us or more late: 32 (22 ms) in the 150 s window against 96 (71 ms) in
    the 130 s one. Predicted under 50: held.
  - Sound on the course: 68.2 blocks a second in 6-7 windows against 64.7. Predicted 10 to 25% more: WRONG (5%).
    The windows themselves swing far more than that with the scene: one by one 58.8, 53.8, 49.3, 62.9, 93.5, 68.9,
    82.6, 97.8, 60.1 (windows 3 to 11, odd ones on 6-7). The timeline's two seconds had 57 and 97 blocks (157 and
    153 sound jobs a block; 16,369 and 25,307 job starts), the stretches with no job start 477 and 352 ms. An effect
    of 10% or less cannot be seen in 20 s windows on this course; one of 25% could.
  - The cost: none seen in the frame rate (29.6 against 29.7) or `LoopRender`'s wait.
  - So moving the hand-out threads off the crowded mid cores removes most of the proxy's late wakes and a large part
    of the job threads' wait, and the sound does not follow by a measurable amount. Like the claim's second key and
    the reservation walk: a cost on the chain's path removed, the course's sound unmoved. The large swings between
    windows say the course's sound follows what the scene asks (jobs a block, the game's own jobs on the same
    kernels) more than any of the hand-off costs measured so far.
- Where the course's sound waits now (run97's 150 s window, at the desk): the hand-out threads are idle most of the
  second (each job thread 68 to 70% in its semaphore wait, in `cond_wait` at 0x82E150 only 32 to 54 ms), and of the
  229 waits of 500 us or more between sound jobs 133 end with a `spumixer`. Read one by one, such a wait is a serial run of
  about 20 tiny modifier jobs on one kernel (`GreaterThanModifier`, `ScaleVector3Modifier`, ..., `lookatmodifier_exec`),
  15 to 60 us apart, released kernel to kernel with no PPU thread, then the hand-off of the mixer. So the chain's
  length is set by what one tiny job costs on a kernel, which is the "cost per job" itself. run85's MFC timeline: a
  modifier's cycle 33 to 48 us at the median, 7% of it inside the 7 MFC commands, the rest the kernel's and the
  job's code between them (from the job's start to its first command 12 to 20 us, from the GET of the next program's
  code to the next job's start 9 to 19 us).
- Measuring that rest (pack Z6 = pack Z5 + this, NOT yet run): the timeline file's first line now carries
  `base_ns` (`CLOCK_MONOTONIC` at its zero; `include/ps3emu/ps3_ftrace.h`, in the patch), and simpleperf stamps its
  samples with the same clock, so the profile of one SPU thread can be split by the job each sample fell in. The
  run: unattended, N33 (the plain course settings with two 4 s timeline windows at 130 and 150 s), simpleperf with
  call chains on `spu1` from 127 s for 28 s. Expected: in modifier cycles most samples in the runtime (lookups
  between lifted blocks, the drain, channel handling) rather than in the job's or the kernel's own lifted code; if
  the lifted code itself dominates, the next step is the lifter's output for those functions.
- The SPU thread's profile split by job, run (9 December 04:47, run98, pack Z6, unattended, N33, simpleperf on `spu1`
  over both 4 s timeline windows, 181 course seconds, no fault; `perf_by_job.py` in the scratchpad aligns the samples
  with the timeline by `base_ns`; the SPU whose naps hold the waiting samples is taken as the thread's, and only
  spu1 fitted). In the 4 s windows, of spu1's samples: the game's own jobs 44%, sound jobs 22 to 28%, modifier
  jobs 3 to 6%, after a nap or a look 22 to 32%.
  - In modifier jobs (279 and 509 samples): their own lifted code 56 to 58% (spread over the modifier programs, each
    about 2%, and `module_16E6E00` 7%), the runtime 35 to 37%, libc 5 to 7%. Of the runtime, the lookups of an
    indirect branch's target are the most: `spu_lookup` 11 to 12% self, with `spu_indirect_branch`,
    `spu_lifted_lookup` and `spu_lifted_lookup_full2` 25 to 30% with what they call; then `spu_module_claim` 4 to
    8%, `memmove` 4% (the next program's code), `spu_wrch` and the DMA 6 to 9%.
  - In sound jobs: their own lifted code 69%, the runtime 24%; the lookups about 7%.
  - Over all jobs: lifted program code 77%, the runtime 18%.
  - Why `spu_lookup` costs so much in modifier jobs (read in `runtime/spu/spu_channels.c`): the registry is hashed by
    local-store address alone, and the 354 job programs are lifted at one base, so an address such as 0x1030 has an
    entry in nearly every one of them in one chain, in registration order. A lookup for a program registered late
    compares up to about 350 entries, a cache miss each. The per-thread memo (512 places) and the context's
    dispatch cache stop most repeats, but a modifier is a new program every 30 to 40 us, so its first lookups miss.
- The lookup by (address, image) (pack Z7 = pack Z6 + this, in `runtime/spu/spu_channels.c`, in the patch, compiled,
  NOT yet run): a second index gives the first registered entry of each (address, image) pair, and `spu_lookup`
  takes the earlier of (address, image) and (address, 0), which is what the walk returns for a non-zero image.
  On by default; `SPU_LOOKUP_EXACT=0` walks as before; `SPU_LOOKUP_EXACT_TOGGLE=<s>` uses the walk and the index in
  turn (the walk first), checks one lookup in 64 of the index's against the walk and logs `[spu-lookup] N lookups
  of the index checked against the walk, M differed`, and marks each change with its monotonic time.
  - The run, written before it: unattended, N33 + `SPU_LOOKUP_EXACT_TOGGLE=20`, simpleperf on spu1 over both 4 s
    windows (130 s should be a walk window, 150 s an index window; the log's monotonic times say).
  - Predicted: `differed` 0. In the index window `spu_lookup` under 2% of spu1's samples in modifier jobs (run98:
    11 to 12%), and the modifier jobs' cycle (`ftrace_jobcycle.py`, from one job's start to the next on that kernel)
    10 to 15% shorter at the median than in the walk window. Sound: no prediction from 20 s windows (their spread is
    larger than this); if the cycle falls as predicted, the index becomes the default it already is.
  - What would show it wrong: any `DIFFERS` line (a wrong function served: stop and fix), or `spu_lookup` as high in
    the index window (then the time is not the walk).
- The lookup by (address, image) in windows, run (9 December 04:58, run99, pack Z7, unattended, N33 +
  `SPU_LOOKUP_EXACT_TOGGLE=20`, simpleperf on spu1; 155 course seconds, no fault). The log's monotonic times put the
  130 s timeline window in a walk window and the 150 s one in an index window. Scored:
  - No `DIFFERS` line. The count line (every 65,536 checks) never came, so fewer than about 4 million lookups of the
    index were made in its windows and how many were checked is not known. Checked at the desk as well: the index's
    code, taken from the file as it is, against a plain walk over 20 random registries (up to 400 images and 200,000
    functions, image 0 entries among them, many at the same addresses), 4,000,000 lookups on the phone, 0 differed;
    a copy that ignores image 0 entries differs in 791,822 (`exacttest/t.c` in the scratchpad).
  - `spu_lookup` in spu1's modifier jobs: 1.7% of the samples in the index window (597 samples) against 17% in the walk
    window (35 samples) and 11 to 12% in run98. Predicted under 2%: held.
  - The modifier cycle (median, one start to the next on a kernel): 32.3 us in the index window against 32.0 in the
    walk window. Predicted 10 to 15% shorter: WRONG as measured. The index window ran at a lower clock limit
    (cores 0-5 held to 43 to 49% against 49 to 61%), and the cycle swings from 24 to 33 us between windows of runs
    without any change, so a 10% effect cannot be read from one pair of windows. Every SPU's modifier job took 35 to
    42 us of wall time on average in all four windows of run98 and run99.
  - The modifier jobs run on a core all through (samples over the segments' wall time about 100%, against 1% in
    naps): their wall time is CPU time on the SPU thread, so a cut in their CPU is a cut in the chain; it is the
    reading of it that is too coarse here.
  - The index stays on (the default): it gives the walk's answer and takes the lookups out of the profile.
- A job's cost in CPU cycles (run98 and run99, at the desk; `perf_cycles_per_job.py` in the scratchpad: simpleperf's
  cpu-cycles counts summed over the samples in each kind of job on spu1, divided by its jobs; unlike wall time it does
  not move with the clock limit). This is the measure for "cost per job" from here on.
  - A modifier job: 77,000 to 84,000 cycles with the walk (run98's two windows, run99's walk window), 73,000 with the
    (address, image) index (run99's index window): 7 to 13% less, as predicted for the cycle, across runs.
  - One block of sound on the course, by program (run99's 150 s window, 177 blocks in its 4 s; cycles a job on spu1
    times jobs a block over all six kernels). A job is counted from its program's start to the kernel's next record,
    and the sound programs call each other inside a job, so `spuroute`'s and `spuhighshelfiir2`'s jobs carry the
    decoder's and the resampler's work: `spuroute` 3.9 million cycles a block, `spusend` 3.8, `spuhighshelfiir2` 3.7,
    `spureverbir1` 1.8, `spucompressor1` 1.5, `spupan2d1` 1.1, `spupan3d` 1.0, `spusubmix` 0.9, `spudecealayer3` 0.8,
    `spumixer` 0.6, `spugain` 0.4: about 19.5 million cycles a block, so 188 blocks a second would need about 3.7
    billion cycles a second, about 1.7 cores at the 2.2 GHz the course runs at, on kernels the game's own jobs
    share (`job_surfaceanalysis_ridgiprocity` 15 million cycles a job, `job_skinpack` 2.8 million).
  - Where the sound jobs' samples go, by the lifted function nearest the leaf: `spudecealayer3` (EA's Layer 3 decoder)
    25%, `spumixer` 23% (most of it the runtime it calls: DMA, channels, the drain), `spucompressor1` 10%,
    `spuresample` 7%, `spureverbir1` 6%, `spusend` 5%. Single functions: `spucompressor1@16B0` 7.7%,
    `spuresample@1108` 5.7%, `spudecealayer3@5B68` 5.6%, `@C1BC` 4.9%, `@B3A8` 3.8%. Over all job time the lifted
    program code is 69 to 77%, the runtime 18 to 24%.
  - So the cost per job is now mostly the lifted SPU code itself. Read in `spucompressor1@16B0` (the merged function,
    about 2,400 SPU instructions): 62,654 ARM instructions, 8,428 loads and 3,016 stores, about 26 ARM instructions for
    each SPU instruction. The lifter keeps every SPU register in `ctx->gpr` (memory) and reaches local store through
    `ctx->ls`, a plain byte pointer, so the compiler must assume every local-store write can change any register and
    `ctx->ls` itself, and reloads them. The job programs are compiled at -O2 (the -O3 before it is overridden); in
    functions this size clang leaves `spu_ls_read128` uninlined at 63 places, `spu_csflt` at 37, `spu_shufb` at 5.
    The float fix-ups (`spu__fm_fix`, `spu__fma_fix`, `spu__fa_fix`, 978 call sites) are in cold sections and run
    only for the rare values that need them.
  - The lever this names, not built: the lifter keeping SPU registers in C locals within a function (written back at
    calls, channel operations and exits), so the compiler can hold them in host registers. Estimated, not measured:
    a large share of those loads and stores go, and the sound programs might run two or more times faster. It is a
    change to every lifted program and needs its own test against the current lift before any run.
- Register promotion, tried at the desk (9 December, nothing run): a pass over the lifted C that gives each
  function a local for each SPU register it names (stored back before every call, channel operation and exit,
  loaded again after) made the code twice as long, not shorter: `spuresample@1108` 4,427 ARM instructions to 9,130,
  2,711 stack references against 113. clang splits each `u128` (a union) local into 64-bit halves and spills most
  of them (an SPU function names 78 to 128 registers, ARM has 32 vector registers). `__restrict` on the lifted
  functions' `ctx` (a local-store write cannot change a register) changed nothing either. Dropped; the pass is in the
  session's scratchpad only (`spu_promote.py`).
- What the hot functions really spend, read from run99's samples by instruction (`inner_loops.py` and the
  disassembly of the run's own `libmain.so` with line numbers, in the scratchpad):
  - The integer-to-float conversions `spu_cuflt`, `spu_csflt` and `spu_cfltu` were the scalar references on ARM64
    (a loop over the four lanes, a leading-zero count and a 128-bit shift each); x86 had vector versions. The
    resampler's main loop (`spuresample@1108`, 165 SPU instructions, eight output samples a pass) converts eight
    vectors a pass: those eight inner loops were 20% of its samples.
  - The float compares `spu_fceq`, `spu_fcgt`, `spu_fcmeq`, `spu_fcmgt` were the scalar references on ARM64 too (SSE2
    had vector forms): about a fifth of the compressor's cycles (`spucompressor1@16B0`, `spu__sf_key` in `fcgt`).
    The float arithmetic (`fa`, `fm`, `fma`) is NEON already, and its FPCR read is hoisted (two `mrs` in a whole
    function); the rest of the decoder's and the mixer's time is spread over the helpers with no single item.
  - The job kernel's function `0x3F8C8` (10.3% of an SPU thread's cycles in run99, as much as the game's biggest
    job) is nearly all the table scan (`spu_jm_scan.h`, the per-entry loop). On the course the kernels scan about
    90,000 times a second for about 20,000 job claims.
- Three cheaper versions with the same results (pack Z8 = pack Z7 + these, compiled into the build tree, NOT yet run):
  - `spu_cfltu`, `spu_csflt`, `spu_cuflt` four lanes at a time with NEON, in integer arithmetic (the rounding mode
    does not enter), in `runtime/spu/spu_helpers.h`. Checked on the phone (`runtime/spu/tests/test_spu_cvt_neon.c`):
    9,216,000 vectors at every i8 from 0 to 255, random words and edge values, in the default FPCR and in
    round-toward-zero with flush-to-zero: 0 differ from the references; a copy with one deliberate fault differs 155
    times.
  - `spu_fceq`, `spu_fcgt`, `spu_fcmeq`, `spu_fcmgt` with NEON, the SSE2 forms' arithmetic (a magnitude with the
    exponent-0 lanes made 0, negated for a negative sign, compared as int32). The same test, extended: 27,648,000
    vectors with the compares (zeros of either sign and any fraction, extended range, equal magnitudes), 0 differ;
    the faulty copy differs 430 times.
  - The table scan four entries at a time with NEON (`vld2q`: the four first words and the four second words), both
    tests without a branch; only entries that pass both run the loop's body, as before. Checked on the phone with
    `test_spu_jm_scan.c` (20,000 random tables against the lifted loop, all registers and local store): 0 failures;
    a copy with a deliberate fault fails 3,487 times. Timed on cores 0-3, a table of 1,024 entries with 0 to 80% of
    them taken by other SPUs: 866 to 1,024 ns a scan before, 289 to 412 ns now.
  - The run, written before it: unattended, N33 (the course, timeline windows at 130 and 150 s), simpleperf on spu1
    over both windows, compared with run98 and run99 in CPU cycles (they do not move with the clock):
    - `spu_func_0003F8C8` under 500 thousand cycles a block of sound (run98 and run99's four windows: 893 to 976
      thousand; `cyc_per_block.py` in the scratchpad), and under 5% of spu1's cycles over the profile (run99 10.3%);
      `[spu-jm-scan]` as before (scans the faster way, 0 left to the lifted loop).
    - Cycles a block of sound (the function's own cycles on spu1 in a timeline window, over the window's sound blocks)
      of `spuresample@1108` 15 to 25% lower (run98/run99: 180 to 199 thousand) and of `spucompressor1@16B0` 15 to 25%
      lower (225 to 283 thousand); `spu_csflt`
      (0.4% as a leaf of its own) gone from the profile.
    - Sound on the course: no prediction (one run against another, and the chain is held by its hops); a gain under
      10% could not be told from the spread.
    - What would show it wrong: a crash or a hang; sound that is noise or silent where it was not (a conversion
      wrong: `[audio-peak]` 0.0000 throughout, or `[audio-feed]` far under run99's); jobs not claimed (a scan that
      misses a job: `[spu-jobs]` claims far under run99's 156 to 207 thousand in 10 s on the course).
- Pack Z8's run (9 December 05:49, run100; unattended, N33, simpleperf on spu1 over both timeline windows, a cool start
  at skin 28.0 C; 240 s, no fault, no crash). Scored against what was written before it (`cyc_per_block.py`):
  - The scan: `spu_func_0003F8C8` 278 and 292 thousand cycles a block of sound (run98/run99 893 to 976), 2.7% of
    spu1's cycles over the profile (run99 10.3%). Held, both. `[spu-jm-scan]` as before (1.8 million scans in 10 s the
    faster way, 0 left to the lifted loop).
  - The resampler (`spuresample@1108`): 156 to 159 thousand cycles a block (180 to 199). It runs twice a block in all
    six windows, so a job is 78 to 79 thousand cycles against 90 to 99: 12 to 21% less. Predicted 15 to 25%: about held.
  - The compressor (`spucompressor1@16B0`): 285 and 314 thousand cycles a block (225 to 283), but it ran 4.4 and 5.0
    times a block against 4.0, so a job is 63 to 64 thousand cycles against 59 to 64. Predicted 15 to 25% less: WRONG,
    unchanged. Not read yet why (the run's own `libmain.so` was rebuilt over before its lines were read).
  - `spu_csflt` 11 to 15 thousand cycles a block (19 to 148): mostly gone, not gone; `spu_cuflt` and `spu_cfltu` 0.
  - No crash or hang; `[spu-jobs]` 126,000 to 180,000 claims in 10 s on the course (run99 156,000 to 207,000), not far
    under. Sound on the course (70 to 235 s): median 54 blocks a second (run99 58, run98 72), no prediction made.
  - So the SPU threads do the same jobs for less (the kernel's scan alone about 600 thousand cycles a block, about 3%
    of an SPU thread), and the sound does not move: as with the claim's key and the reservation walk.
- The sound's path, block by block (`docs/fold8-performance-review.md`, "Sound follow-up", item 1; 9 December, at the
  owner's word "do step 1"; pack Z9 = pack Z8 + this, compiled into the build tree, NOT yet run). `AUDIO_TRACE=1`
  (settings file): `include/ps3emu/audio_ring_trace.h`, the hook in `mfc_do_transfer` (`runtime/spu/spu_dma.h`) and the
  mixer's side in `libs/audio/cellAudio.c`, all in the patch. Every SPU PUT into the first started port's ring is timed
  on `CLOCK_MONOTONIC`, and so is each read of a slot by the mixer:
  - a PUT within half the ring (16 blocks, 85 ms) after the mixer read that slot is for the block just read there: if
    that block was read with nothing written, it is a late write, and how late is counted;
  - a later PUT is for the slot's next turn ("written ahead"), with how long before its turn the last write came;
  - a slot read with nothing written that no late write reaches is "never written" at its next turn;
  - the device's queue (SDL) is read at each submit: its least and mean in blocks, and how often it was empty.
  One line a second, `[audio-trace] N s: ...`. It does not depend on what a block holds (it counts blocks written
  silent apart), so it reads a muted game too. SSX's port: 8 channels, 32 blocks of 8 KB. If no SPU PUT lands in the
  ring (`SPU PUTs into the ring 0`), the PPU writes it, and the write side is not traced.
  - Checked without the game: the header driven on the phone by a test with a writer in time, two blocks late, never,
    and in halves (`arttest/t.c` in the scratchpad): 252 ahead, 32 late (all 1 to 3 ms), 32 never, as the schedule; a
    copy whose late writes come 20 blocks late (more than half the ring) fails. Compiled with the build's flags, no new
    warning.
- Its two runs, written before them: unattended, N33's settings plus `AUDIO_TRACE=1`, read on the course.
  - Run A, everything muted: the owner set every volume in SSX's options to 0 and the game saved it (9 December
    morning). The replay of `course1` with a new snapshot of that save (`CELLNATIVE_SAVE_SNAPSHOT=course1mute`), so the
    options stay muted. This is item 3 of the same section (does the decoder's work fall when nothing is heard?).
  - Run B, sound as always (the `course1` snapshot).
  - Predicted in both: SPU PUTs into the ring, about one 8 KB PUT for each block written. The device queue never empty on
    the course (`empty at 0`): the Android side is not what is heard. Of the blocks read with nothing written, most never
    written rather than late (the game's lead "starts again behind a hole of 14 blocks": it skips blocks when behind),
    late writes under a quarter of them. Written ahead about as many as `[audio-feed]`'s blocks with sound in run B (60
    to 80 a second on the course), written 1 to 20 ms before their turn.
  - In run A: nearly every block written ahead counted silent. The EA Layer 3 decoder's jobs a block
    (`spudecealayer3`, `ftrace_perblock.py`) the same as run B's: my expectation is that the volume is applied after
    decoding. If they fall by half or more and the blocks written ahead rise, the decoder is on the chain's path and
    is the next thing to profile.
  - What would show the trace wrong: blocks read far from 188 a second, or written ahead plus nothing written not
    adding up to the blocks read.
- The two trace runs (9 December 06:03 and 06:08; pack Z9; unattended, 240 s each, no fault; run101 muted from a start
  at skin 25.6 C, run102 with sound from skin 35.8 C, a person touched the screen once at 135 s). Scored:
  - SPU PUTs into the ring: 0 in both, in every second, while run102's `[audio-feed]` had 59 to 62 blocks with sound a
    second on the course. Predicted about one PUT a block: WRONG. Both of the SPU's transfer paths go through the hooked
    `mfc_do_transfer`, so the PPU writes the ring (EA's audio thread copies each mixed block into the port). The trace's
    write side as built saw nothing; its lines say "188 never written" every second, which is the hook's blindness, not
    the game. The read side and the device queue were measured.
  - The device queue: 2.5 to 2.6 blocks at a submit on average, and found empty at 95 (run101) and 128 (run102)
    submits in 236 s, in 52 and 71 of the seconds. Predicted never empty: WRONG, but small: about one block of the
    device's own silence every two to three seconds, against about 118 blocks a second the game does not deliver.
    Item 4 of the review (more headroom on the Android side) is a real second cause, and a small one.
  - The muted run (item 3): EA's Layer 3 decoder ran 2.00 jobs a block in both runs' windows, sound jobs 151 to 152 a
    block muted against 147 to 154, and the game's own mixer finished (`spudac` jobs) 63 to 76 blocks a second on the
    course muted against 72 with sound. As predicted: the volume is applied after decoding, nothing on the chain gets
    lighter, and the decoder is not singled out by it.
  - So the producer side is measured without the ring: the game finishes about 70 blocks of 188 a second on the course
    (the `spudac` count in a timeline window), with sound or without. Whether the missing blocks are written late or
    skipped is still open.
- The trace by looking (pack Z10 = Z9 + this, compiled, NOT yet run): with `AUDIO_TRACE=1` the mixer also looks at
  every slot of the ring at each of its ticks (5.3 ms) and notes when sound first appears in it, so the write side is
  seen whoever writes, to one block's time; a block written silent cannot be told from one not written. A second line a
  second, `[audio-trace] N s, by looking at the ring each block: ...`: blocks read with sound and how long before their
  turn the sound was first seen; blocks that had sound only after their turn (late, by how much); blocks that never had
  sound.
  - Its run, written before it: run102's settings (N34B, sound, the `course1` snapshot). On the course: read with sound
    about as `[audio-feed]` (60 to 80 a second); of the rest, never more than late (the game skips ahead when its lead
    is used up), late under a quarter; sound first seen 5 to 60 ms before its turn. If late is most of them, the
    game writes every block and only late, and a longer device-side lead would turn late blocks into heard ones.
- The trace by looking, run (9 December 06:39, run103, pack Z10, unattended, N34B with sound, a cool start at skin 24.5
  C; 240 s, no fault). Scored on the 182 course seconds:
  - Late: 8 blocks in all (0.06 a second). Never: 112 a second. Read with sound: 76 a second, the sound first seen 31
    to 40 ms before its turn at the median (about six blocks), 10% at 0 to 10 ms, 90% at 63 ms or more (the last
    bucket). Predicted "never more than late, late under a quarter, first seen 5 to 60 ms before": held, and more
    sharply than written: the game never writes a block after its turn. When its chain cannot make a block in time it
    does not make it, and goes on from a block ahead. So a longer lead on the device side (the review's item 4, or a
    buffer) would not turn a missing block into a heard one; only more blocks made would.
  - 43 of the 182 course seconds were wholly silent (at 90 to 100, 129 to 144, 179 to 181 s, among others): no block
    with sound at all. In earlier runs such seconds wrote no `[audio-feed]` line, so their medians left them out.
    Whether they are the game's own quiet parts (between music tracks) or a stall is not known; run47 had the same.
  - The device queue empty at 80 submits in 54 seconds (run101/run102: 95 and 128).
- How serial the course's sound chain is (run103's two timeline windows, `snd_serial.py` in the scratchpad: a job from
  its start to its SPU's next record):
  | window | blocks a second | sound jobs' time added up | a sound job running | none running | the game's own jobs | cores 0-5 held to |
  |---|---|---|---|---|---|---|
  | 130 s | 137 | 670 ms a second | 515 | 485 | 210 ms a second | 76% |
  | 150 s | 49 | 564 | 427 | 573 | 1,375 | 55% |
  The same sound work took 2 to 3 times as long a job in the second window (`spusend` 58 against 116 us, `spuroute` 257
  against 806, `spuhighshelfiir2` 135 against 363), and so did the blocks: 7.3 against 20.4 ms of real time each. The
  clock explains a factor of 1.4 of it. The rest goes with the game's own jobs: six times as much of them, on the same
  six kernels on four cores, with every SPU thread ready and without a core 145 to 228 ms a second (`[runq]`). The
  chain runs about 1.3 sound jobs at once on average.
- The sound jobs first (pack Z11 = Z10 + this, compiled into the build tree, NOT yet run): `SPU_SOUND_NICE=<n>`
  (settings file; off when unset) runs an SPU thread at that nice while its job is a sound program (name starting
  `spu`), and at its own nice otherwise; `SPU_SOUND_NICE_TOGGLE=<s>` alternates off and on in windows (off first), each
  change logged as `[spu-prio] ... ON/off at T s (window W, monotonic N ns)`. `spu_job_prio` in
  `runtime/spu/spu_channels.c`, called at each claim; the nice changes only when a thread's kind of job does.
  - The run, written before it: unattended, N34B (`AUDIO_TRACE=1`, timeline windows at 130 and 150 s) plus
    `SPU_SOUND_NICE=-10`, `SPU_SOUND_NICE_TOGGLE=20`. Read on the course, "on" seconds against the "off" seconds of the
    windows beside them, the first 2 s of each window left out: blocks read with sound a second (`[audio-trace] ... by
    looking`), and the frame rate.
  - Predicted if time-slicing among the kernels is what stretches the sound jobs: 15 to 40% more blocks with sound a
    second in "on" windows; in a timeline window that falls in an "on" window, the sound jobs' time a job nearer the
    130 s window's than the 150 s one's at a like load of the game's own jobs.
  - The cost to watch: the game's own jobs wait instead (skinning, animation): the frame rate in "on" windows more than
    5% under the "off" ones, or the game's simulation slowing.
  - What would show it wrong: "on" within the spread of "off" (run96: nice did not move the hand-out threads' waits;
    the kernels may be the same), or `setpriority` refused.
- The sound jobs first, run (9 December 07:02, run104, pack Z11, unattended, N35: N34B + `SPU_SOUND_NICE=-10`,
  `SPU_SOUND_NICE_TOGGLE=20`; a cool start at skin 25.4 C; 240 s, no fault, no `setpriority` failure, about 131,000
  changes of nice; a person touched the controls 18 times for a moment). Scored on the course (`score_prio.py`):
  - Blocks with sound a second: 66.3 in "on" windows (71 s) against 70.0 in "off" ones (69 s; 75.5 counting only the
    seconds with sound). Window by window 61, 72, 78, 56 on against 74, 68, 80, 59 off. Predicted 15 to 40% more:
    WRONG, nothing. The frame rate the same (29.6 against 29.7).
  - The timeline: the 130 s window ("off") 66 blocks a second, the 150 s one ("on") 58; the sound jobs as long in both
    (`spuroute` 540 and 830 us a job, `spusend` 71 and 87).
  - Why, measured in the same run (`job_oncpu.py` in the scratchpad: the profiled SPU thread's cycles inside each job
    over the job's wall time): every kind of sound job ran at 1.85 to 2.5 billion cycles a second of its wall time,
    the core's clock at the time (cores 0-5 held to 61%, about 2.2 GHz), and so did the game's own jobs. So a job's
    wall time is its CPU time: the jobs are not waiting for a core, they are computing. The SPU threads' waits for a core
    in `[runq]` fall in their naps and looks, not in jobs. My reading of run103 ("time-sliced") was wrong; the two
    windows there differ by the clock and by the work in the jobs (`spuroute` carries the decoder's and the resampler's
    calls, and its cost a job changes with the scene: 257 to 902 us).
  - So the cost per job is back at the centre: a block is about 10 ms of sound-job CPU at 2.2 GHz, run about 1.4 at a
    time, plus about half of each second with no sound job running. 188 blocks a second needs both to shrink, the
    CPU a block by about half. `SPU_SOUND_NICE` stays a setting, off.
- Where the sound programs' cycles go, by instruction (run104's profile of spu1 symbolized against its own
  `libmain.so`, every sample in the ten busiest sound programs credited to the innermost inlined function): the lifted
  code itself 31%, `spu_shufb` 11.3%, `spu_ls_read128` 8.1%, `spu_ls_write128` 8.2%, the single-precision float ops
  with their checks about 28% (`spu_fma` 6.9, `spu_fm` 4.7, `spu__nv_inrange` 4.0, `spu__rz_fma` 3.4, `spu__nv_z` 2.4,
  ...), all on the round-toward-zero path (the exact path 0.13%). A local-store access is a load and a branch on the
  diagnostics flag, a mask and the load or store with a `rev32`: nothing to take out. Each `spu_drain_call` resolves
  two thread-local addresses through the dynamic-TLS resolver (`tlsdesc_resolver_dynamic`, 0.9% of an SPU thread):
  left as it is. PGO (`--counting-build`, then a convert with the play data) has never been used for SSX.
- `shufb` without the byte reversals (pack Z12 = Z11 + this, in `runtime/spu/spu_helpers.h`, in the patch; NOT yet run
  in the game): every byte of a, b, c and the result sits at host byte (SPU byte ^ 3), so the selector's source index
  is (s & 0x1F) ^ 3 in host order and no `rev32` is needed; a selector with bit 7 keeps it in the index, out of the
  table's range (0x00), and 0xFF and 0x80 come from a 16-entry table on its top nibble. 6 vector instructions against
  13. `runtime/spu/tests/test_spu_shufb.c` now also tries every selector at every position: passes on the phone; a copy
  with one deliberate fault (`-DSPU_SHUFB_BREAK`) fails. Timed on cores 0-3 in a dependent chain (a call each): 5.0 ->
  3.9 ns.
- The round-toward-zero `fm` and `fma` without their zero tests (in pack Z12 with `shufb`, `spu__rz_fm`/`spu__rz_fma`
  in `runtime/spu/spu_helpers.h`, in the patch; NOT yet run in the game): under FZ the host already reads an operand of
  biased exponent 0 as a zero and makes no denormal, as the SPU does; what is left is a zero result's sign (+0 on the
  SPU: `fcmeq` against 0 and `bic`) and extended-range words, which the host takes for Inf or NaN and the range check
  sends to the exact path, as it does a zero times an extended-range word. So the three per-operand zero tests, their
  `orr`s and the select are gone. `runtime/spu/tests/test_spu_float_exact.c` on the phone: 446,840,832 lanes
  bit-identical in both FPCR modes; a copy without the +0 step fails 9.9 million of them. Timed on cores 0-3: four
  independent float ops 6.22 -> 3.59 ns, an `fma` and an `fm` in a dependent chain 3.32 -> 2.55 ns. `spu__rz_fa`
  unchanged (its zero test was already the only one).
  - The run (pack Z12, both changes), written before it: unattended, N34B (the course, timeline windows at 130 and 150 s,
    the trace), simpleperf on spu1, compared with run104 by the same symbolizing:
    - `spu_shufb` under 7% of the ten sound programs' cycles (11.3%);
    - `spu_fma`, `spu_fm`, `spu__rz_fma`, `spu__rz_fm` and `spu__nv_z` together under 12% (19.1%);
    - the sound programs' cycles a block of sound (`cyc_per_block.py`, summed over the programs) 10 to 15% lower than
      run104's; a gain that size is about the spread between runs, so the helpers' shares are the test.
    - Sound on the course: no prediction (more blocks need about twice the gain).
  - What would show it wrong: sound that is noise or silence, a crash, a job that hangs (a wrong byte in a shuffled
    pointer or mask).
- Pack Z12's run (9 December 07:38, run105; unattended, N34B, simpleperf on spu1, a cool start at skin 25.1 C; 240 s, no
  fault, level 0 throughout, cores 0-5 held to 49 to 88%). Scored against what was written before it (`snd_helpers.sh`,
  `job_cyc.py` in the scratchpad):
  - `spu_shufb` 4.8% of the ten sound programs' cycles (11.3%; predicted under 7%): held.
  - The fm/fma group (with the new `spu__rz_pz`) 10.5% (19.1%; predicted under 12%): held.
  - CPU cycles a sound job, over both timeline windows: 115 thousand against 139 (17.5% less; predicted 10 to 15% a block):
    held. By program `spuroute` 23% less, `spucompressor1` 22%, `spuhighshelfiir2` 19%, `spureverbir1` 14%; `spusend`
    2%. The game's own jobs too (`job_skinpack` 15%, `ridgiprocity` 12%).
  - No noise, silence, crash or hang.
  - Sound on the course (no prediction): 55 blocks with sound a second at the mean of sounding seconds, median 53 (run104
    71 and 69, run103 76 and 72), with the phone cooler and the clock higher than in either. Cheaper jobs, no more sound.
  - Where the time went instead (`snd_gaps.py`, `idle_holes.py` in the scratchpad): the time a block with no job running
    on any SPU rose to 5.8 to 8.6 ms (run104 3.3 to 4.0). Stretches of 5 ms or more with no job on any SPU: 55 and 41 in
    the two 4 s windows, 548 and 385 ms (run103 and run104: 7 to 14, 56 to 187 ms). One of them lasted 28 ms: all six
    kernels asleep with nothing queued, five mix events arriving, the Audio Job Thread's 1 ms wait timing out 28 times.
  - What starts a block: the next block's first job (`spuresample`) comes 1.2 ms after the previous block's `spudac` at
    the median (10% 0.7, 90% 3.9 ms) and at any point between two mix events. So blocks are made one after another, each
    starting when the last is done, and the mix event does not start one. The thread that receives the mix events
    (`EAAudioCore Dac`) returns from its receive 17 us after the event at the median and is back in it 7 us later: it does
    next to nothing with it.
  - Inside the long stretches (`hole_threads.py`): the two PPU job threads were inside a recorded wait only 4% of the time
    (run97's whole second: 68 to 70%), the proxy 25%. So while every SPU is idle the job threads are running (or ready)
    in code that makes no system call. What that code is, is the next run's question.
- The job threads in the idle stretches, written before the run (pack Z13 = Z12 + the broadcast code; run106, N36 = N34B
  + `SPU_HOT_NEWS_BROADCAST_TOGGLE=20`, simpleperf with call chains on every thread named `ppu Job` from 127 s for 28 s,
  so the 130 s timeline window is a broadcast-off window and the 150 s one broadcast-on). The broadcast is scored as
  written above; the profile is read with the timeline by `base_ns`, samples inside stretches of 2 ms or more with no job
  on any SPU against the rest.
  - Expected: in the stretches the job threads' samples are in lifted PPU code of the game's job manager that polls
    memory (a job's done flag, a queue head) in a loop with no system call, or in PPU jobs the manager runs on the PPU
    itself. Either way the sound chain's next step is held by a PPU thread that is busy, not by an SPU.
  - If the samples are mostly in the runtime (reservations, the lock-line lock, `sched_yield`), the wait is the runtime's.
- `docs/dispatch-ceiling.md` (from main, 9 December), its first check, at the desk on run103: are the 43 silent course
  seconds the game's own quiet or stalls? The game's own quiet. Each of the three silent stretches (90 to 100, 129 to
  144, 179 to 182 s) begins with a fade over about two seconds (`[audio-peak]` 0.49, 0.35, 0.017, 0.0009, then 0.0000)
  and ends with sound starting again; the music stream goes on reading through them (`audiobestream.big`, 9 to 17 reads
  a 10 s); and in the 130 s timeline window, which lies inside one, the mixer chain finished 137 blocks a second (`spudac`
  jobs, 2 decoder jobs a block), more than anywhere else on the course, all of them silent. A stall would cut off, not
  fade. (The decoder's job count cannot tell the two apart: the muted run showed it runs whatever is heard.) So the sound
  figures are read over sounding seconds: run103's course 76 blocks with sound a second at the mean, 72 at the median
  (10% 51, 90% 104) of 188, a deficit of about 2.5 times. The `[audio-feed]` medians in these notes wrote no line for a
  silent second, so they already left them out and are not low by a third. The quiet stretches are also why a 20 s
  window's mean swings: `score_prio.py` and later scorings give the sounding-seconds figure beside the plain one.
- The broadcast on purpose (`docs/dispatch-ceiling.md`, its second point; in `runtime/spu/spu_channels.c`, in the
  patch; compiled with the build's flags, no warning; NOT yet run): `SPU_HOT_NEWS_BROADCAST=1` makes a piece of news (a
  raised job count, a list's first job) wake every kernel of the group that sleeps for news, instead of one, and not
  leave it to one that is looking; `SPU_HOT_NEWS_BROADCAST_TOGGLE=<s>` alternates off and on (off first), each change
  logged `[spu-bcast] broadcast ON/off at T s (window W, monotonic N ns); so far P pieces broadcast, K sleepers woken`.
  The job is still taken by the guest's own claim, which all idle kernels race for on a PS3 too. This is the 6 December
  accident (every kernel a group of its own) done deliberately: there job starts rose from 12,673 to 19,125 a second
  and the round trip's 90th percentile fell from 465 to 131 us.
  - The run, written before it: unattended, N34B (the course, timeline windows at 130 and 150 s, the trace, the profile
    of spu1) plus `SPU_HOT_NEWS_BROADCAST_TOGGLE=20`, on the pack after Z12. Read on the course, the first 2 s of each
    window left out, sound over sounding seconds.
    - Job starts a second (`[spu-jobs]` claims every 10 s, and the timeline window that falls in an "on" window against
      the one in an "off" window): 30% or more up in broadcast windows. If not, the broadcast does not reach the kernels
      and nothing else can be read.
    - The round trip through the PPU (`ftrace_hops.py`): its 90th percentile well down in the "on" timeline window; the
      median may barely move.
    - Sound on the course: blocks with sound a second (sounding seconds) more than 10% up in "on" windows against the
      "off" windows beside them. The arithmetic in `docs/dispatch-ceiling.md` says positive; every hand-off cost
      removed so far (the claim's key, the reservation walk, the hand-out threads' cores) left it flat, so I expect a
      small gain at most: under 10%.
    - The cost: the SPU threads' share of a core and the process's CPU up in "on" windows (6 December: CPU 316 to 454%);
      `[spu-hot] news:` wakes far up. Frame rate: no change expected.
    - What would show the job-start ceiling wrong: starts up 30% and sound flat.
- The broadcast in windows, run (9 December 07:53, run106, pack Z13, unattended, N36 = N34B +
  `SPU_HOT_NEWS_BROADCAST_TOGGLE=20`, simpleperf on the threads named `ppu Job`; a cool start at skin 25.2 C; 240 s, no
  fault, level 0 throughout). Scored against what was written before it:
  - Job starts: the timeline's "on" window (150 s) 83,416 in 4 s against 85,242 in the "off" one (130 s); `[spu-jobs]`
    claims on the course 176,000 in 10 s at the mean in "on" windows against 165,000 "off" (7%). Predicted 30% or more:
    WRONG. By the rule written before it, nothing else can be read: the broadcast does not reach the kernels in a way
    that adds job starts. It woke 1.2 sleepers a piece of news (685,000 for 565,000): at most moments the kernels were
    already looking, not asleep.
  - For the record: the round trip's 90th percentile 371 us "on" against 314 "off"; sound on the course 61 blocks a
    second over sounding seconds in "on" windows against 78 "off" (each "on" window under the "off" ones beside it).
    `SPU_HOT_NEWS_BROADCAST` stays a setting, off.
- What the PPU job threads do while no SPU job runs (run106's profile, read with the timeline by `base_ns`;
  `perf_holes.py` in the scratchpad): in the stretches of 2 ms or more with no job on any SPU (42 and 54 of them in the
  two 4 s windows, 208 and 283 ms), 85 to 92% of the two job threads' samples and 78 to 96% of the proxy's are in
  `ppu_stdcx64` and `ppu_stwcx32`, inside the guest's `func_00830F04` (the job queue's insert: a 32-bit atomic
  decrement, then a 64-bit compare-and-swap of the queue's head) and `func_00830D40`. By instruction (addr2line on the
  run's own `libmain.so`): 18,100 of about 20,000 such samples are in `resv_lock`'s spin
  (`runtime/ppu/ppu_loader.cpp`), waiting for the reservation slot lock, not in failed retries.
  - Why a slot lock is held long: a store-conditional on a line an SPU has reserved (the job queue's line, which the
    kernels poll) takes the lock-line lock while it holds the slot lock, and the lock-line lock parks on a mutex after
    20 us when its holder is off its core (`spu_coherency.c` was changed to park for that reason). The slot lock was a
    bare spin: every other PPU thread that wanted the slot spun on a full core, on cores 4-7 where the PPU threads and
    the holders run, until the holder came back.
- The slot lock parks (pack Z14 = Z13 + this, in `runtime/ppu/ppu_loader.cpp`, in the patch; built into the tree with
  ninja; NOT yet run in the game): on Linux and Android `resv_lock` is a futex mutex (0 free, 1 held, 2 held with
  waiters): a free slot is taken with one compare-exchange as before, a held one is retried for up to 20 us with spaced
  attempts, then the waiter sleeps on the word (at most 2 ms a time, as a net), and the unlock wakes one sleeper only
  when there is one. `PPU_RESV_PARK=0` keeps the plain spin; `PPU_RESV_PARK_TOGGLE=<s>` alternates spin and park in
  windows from the first contended lock (spin first), logged `[ppu-resv] the slot lock PARKS/spins at T s (window W,
  monotonic N ns)`. Windows (MSVC) is unchanged.
  - Checked on the phone, outside the game (`resvtest/t.cpp` in the scratchpad, the lock's code extracted from the file
    as it is): 8 threads, 4 slots, 300,000 plain increments each under the lock, one holder in 1,024 sleeping 200 us
    inside it: 2,400,000 of 2,400,000 in park mode, in spin mode and toggled; a copy whose fast path takes a slot marked
    "held with waiters" loses 198,050. On four cores (`taskset 0f`): park 0.93 s and 0.57 s of CPU, spin 1.82 s and
    7.1 s of CPU.
  - Its run, written before it: unattended, N37 = N34B + `PPU_RESV_PARK_TOGGLE=20`, simpleperf on the `ppu Job` threads
    from 127 s for 28 s (which timeline window is park or spin is read from the log's monotonic times). Predicted:
    - in park windows the job threads' samples in `resv_lock`'s spin under 10% of those in the stretches with no SPU
      job (run106: about 90%), and the stretches of 2 ms or more with no SPU job down by half or more in the timeline
      window that falls in a park window (run106: 42 and 54 of them, 208 and 283 ms in 4 s);
    - `[cpu]`: the two job threads and the proxy lower in park windows;
    - sound on the course 5 to 15% more blocks with sound a second (sounding seconds) in park windows than in the spin
      windows beside them: the stretches are 5 to 14% of the time and the chain stops in each;
    - what would show it wrong: the stretches unchanged in a park window (then the holder is held by something else,
      the lock-line lock's own holder), a hang, or the sound stopping (a lost wake-up costs at most 2 ms by the net).
- The slot lock in windows, run (9 December 08:08, run107, pack Z14, unattended, N37, simpleperf on the `ppu Job` threads;
  a cool start at skin 25.5 C; 240 s, no fault, level 0 throughout; about 400 to 500 parks in each 20 s park window
  against 13,000 to 18,000 waits spun out in each spin window). The 130 s timeline window fell in a spin window, the 150 s
  one in a park window. Scored against what was written before it:
  - The job threads' samples in the slot lock's spin: in the stretches with no SPU job 89% (the proxy 98%) in the spin
    window, none in the park window; over the whole 4 s, 9.0% and 10.5% against 0.1% and 0.3%. Predicted under 10% of
    the stretches' samples: held.
  - Stretches with no job on any SPU: 2 ms or more 30 (173 ms) in the spin window against 37 (99 ms) in the park window;
    5 ms or more 9 (113 ms) against 0. Predicted down by half or more: held for the long ones, not for the count.
  - `[cpu]`: the job threads' samples about the same (12,209 against 12,054 in the two windows): the spin was about a
    tenth of their time. Predicted lower: by about that tenth.
  - Sound on the course, sounding seconds: 83.6 blocks a second in park windows (80, 94, 81, 90, 73) against 79.2 in spin
    windows (94, 81, 63, 95; two of them only 7 or 8 sounding seconds). Predicted 5 to 15% more: 5%, inside the spread
    between windows, so not shown.
  - So the park removes the PPU's spin and the longest idle stretches, and the sound does not move by a measurable amount,
    like every other cost on the chain's path removed so far. The park stays on (the default; `PPU_RESV_PARK=0` spins):
    it gives the same result for a tenth less of the job threads' CPU.
- Where a block's time goes once the spin is gone (run107's park window at 150 s, at the desk; `snd_gapfree.py`,
  `snd_gapend.py` in the scratchpad):
  - A block takes 16.8 ms of real time (238 blocks in 4 s); a sound job runs in 7.0 ms of it (1.4 at a time). Of the
    9.8 ms with no sound job running, 8.5 ms have three or more of the six kernels free, 0.1 ms none. So the chain does
    not wait for SPU capacity: it waits for its next job to be queued.
  - Gaps of 150 us or more between sound jobs: 7.7 ms a block, 5.5 ms of it in gaps that end with a `spumixer`, 1.7 with a
    `spusubmix`.
  - The job threads hand those out: 45% of `spumixer` starts and 50% of `spusubmix` starts come 25 to 75 us after a job
    thread is woken by a post (histogram of job start minus the last such wake), none soon after a timed-out wait. The
    PPU round trip in this window: 105 us median, 166 at 75%, 415 at 90% (job 23, event to proxy 11, to its post 3, to a
    job thread running 15, to the next job's start 43, medians).
  - The Audio Job Thread's 1 ms timeouts come last before many gaps' ends, but job starts are spread evenly after them
    (3 to 4% in each 50 us step, for every kind of job): coincidence, it times out a thousand times a second. It is not in
    the chain.
  - A third of the time between job starts (2,438 gaps, 522 us each on average) has no event to the proxy in it, so no
    PPU round trip: the next job is released some other way (kernel to kernel, or queued by a PPU thread on its own). Not
    yet split further.
- `docs/hop-budget.md` (from main, 9 December) asked first for the third of the gaps with no proxy event, split at the
  desk (run107's park window at 150 s, the job threads' profile aligned by `base_ns`):
  - Of the 7.7 ms a block in gaps of 150 us or more between sound jobs, 2.5 ms (938 gaps, 627 us each) end with a job
    thread woken by a post just before (the PPU round trip), and 5.2 ms (1,095 gaps, 1.13 ms each) end with no post
    in the 100 us before: 4.0 ms a block of them before a `spumixer`, 1.1 before a `spusubmix`. So the gaps the round
    trip explains are the smaller part; the hop budget's Route A (fewer round trips) reaches a third of the gaps.
  - Every `spumixer` (2,838 of 2,843) is started by an idle kernel after fetching the job table, spread evenly over
    the six SPUs, never by the kernel that ran the job before it. No kernel-to-kernel signature: a job ended on
    another SPU in the 20 us before 27% of the no-post `spumixer` starts, against 22% of all game-job starts.
  - What the job threads do in those gaps: running, about one of the two at a time (4 samples a ms), and nearly all of
    it inside one PPU job of the game's (`func_0082BAC4` -> `func_0082B738` -> `func_0082C2D8` -> `func_00D4C6DC`,
    vector math: `vmx_vmaddfp`, `func_00D413B0`, `func_00CB83B0`). Each job thread runs it 23% of the time, about
    4,000 runs in 28 s, 0.9 ms at the median, 4.5 ms at 90%, 9.5 ms at 99%. In the posted gaps they are in the queue
    code instead (`func_0082F77C`, `func_00830F04`).
  - Whether the PPU job holds the mixer: partly. At a no-post `spumixer` start a job thread was inside such a run
    60% of the time (37% at random moments), and 23% of those starts came within 400 us of a run's end (8% at
    random). 62% came more than 1 ms after one. A job thread busy in a PPU job does not sleep, so a waiter node finds
    no sleeper to post and the next sound job waits until the thread is back in its loop; that explains part of the
    no-post gaps, not most. What holds the rest is not known: the timeline records that a job was queued, not which.
  - The record a run would need: a job's queueing with the job's own address (the PPU's `func_0082E5A4`), so a sound
    job's queued-to-started time is measured directly. Not built yet.
- Profile-guided optimisation, written before it (9 December morning; never used for SSX): the converter's
  `--counting-build` compiles every file of the pack (the PPU code, the 354 job programs, the job kernel and the runtime)
  with `-fprofile-generate`; a play writes `profiles/BLUS30849.profraw` on the phone, and the next convert with the phone
  on USB fetches it and compiles everything with `-fprofile-use`. Two full rebuilds. Steps: pack PGO-count (Z14 counting),
  run108 = the replay of `course1` on it with no timeline or trace (the counts are the product; its own figures are not
  compared), then pack PGO (Z14 with the counts), run109 = N34B with simpleperf on spu1, compared with run105 (Z12, the
  same profile) in CPU cycles a job, which do not move with the clock.
  - Predicted: cycles a sound job 10 to 20% under run105's 115 thousand; the job kernel's `spu_func_0003F8C8` and the
    runtime's own functions in an SPU thread's profile (`spu_lookup`, `spu_module_claim`, `spu_wrch`, the drain) lower
    by about as much; the round trip's median (`ftrace_hops.py`) 5 to 15% shorter than run107's park window (105 us);
    sound on the course (sounding seconds) 5 to 15% over run107's 80 to 84, which one run's spread may hide.
  - What would show it wrong or harmful: cycles a job unchanged (the counts did not reach the code, or the layout does
    not matter here); a crash or a hang; a pack that will not install (size).
- The PGO counting build stopped at 545 of 1,136 steps (9 December 14:26): the run script's own four-hour limit, not a
  fault. Its PPU files take 15 to 35 minutes of CPU each with the counting instrumentation, and the PC slept from about
  10:04 to 12:11 (a helper now keeps it awake while a pipeline runs). Ninja keeps what was compiled; the restart carries on.
  At 15:25 the restart had 58 of its remaining 560 steps done (about one a minute); the phone was not on USB. At 16:25 it had 312 of the 560 (the PPU files came faster than the first ones); the phone was still not on USB. At 17:07 it stopped: the NDK's clang (19.0.1) crashed with an access violation in the register coalescer (and once in
  the greedy register allocator) on ten lifted files with `-fprofile-generate` (`ppu_recomp_019`, `020`, `025`, `036`,
  `049`, `052`, `053`, `055`, `532` and `ppu_recomp_hot.cpp`), each in one huge function (`func_00AB4594`,
  `func_0066A130`, ...). The same files compile without the counters. The converter's fallback put only `025` at -O0
  (its file pattern does not match `_hot`), and the rest failed in that last pass. Tried on the hot file, each crashing on
  the same function in about 2 minutes: -O2 with `-mllvm -do-counter-promotion=false`, -O1, and that one function left
  uninstrumented with `-fprofile-list` (the list works, checked on a small file; the function's inlined callees bring
  their counters). So the converter (`cellnative.py`, `compile_native`) now has a step for a counting build before the
  lighter settings: files that still fail are listed in `<work>\pgo_skip_sources.txt` and built with
  `-fno-profile-generate` (`NOPGO_SNIPPET`, only when `CELLNATIVE_PGO_GENERATE` is on, so the build with the counts
  compiles them as always). They get no play data. Its failure pattern now also catches `ppu_recomp_hot.cpp`. The ten
  files were put on the list by hand and the -O0 entry for `025` (which this build's fallback had written, and which
  would have stayed for every later build) was removed. The pipeline was restarted at about 17:25. The PPU job
  functions the job threads run (`func_00D4C6DC` and its callees) may be among the files with no counts; the SPU code,
  the job programs and the runtime are all counted.
  - Restarted (17:16): `025` and the hot file compiled without the counters; the other eight (`019`, `020`, `036`,
    `049`, `052`, `053`, `055`, `532`) crash the same way WITHOUT them too. `049` compiled by hand with every profile
    flag removed (`-###` shows no profile option reaching cc1) crashes in the register coalescer on `func_00673CF8`
    every time (three runs, about 90 to 140 s each), also with `-fno-integrated-cc1`, `-fno-stack-protector`,
    `-mllvm -terminal-rule=false` and `-mllvm -join-splitedges=false`; with `-mllvm -join-liveintervals=false` it
    crashes later, in the machine instruction scheduler. Yet pack Y's convert (9 December about 00:05 to 01:40)
    compiled the same `recompiled\` files (dated 00:05, unchanged since), with the same NDK (unchanged since 2
    December), the same CPU flags and the same per-file flags, with no crash and no file put at -O0. The only
    headers they include are `ppu_recomp.h` (00:05) and `runtime/ppu/ppu_vmx.h` (2 December). What differs is NOT
    known; memory is not it (40 GB free, the crashing compiles under 1.3 GB). The converter's own fallback puts the
    eight at -O0 for this build (`o0_sources.txt`), and they will crash the same way in the build with the counts, so
    the PGO pack has those eight files at -O0: none of them holds a function of the hot list (those are in
    `ppu_recomp_hot.cpp`), but run109 against run105 then differs in more than PGO on the PPU side. The SPU
    figures run109 is scored on (cycles a sound job) do not involve those files.
  - That restart compiled everything and failed at the link (17:44): `ld.lld: ... (.eh_frame): PC offset is too large`.
    With the counters in, the lifted PPU code's objects hold 2.66 GB of machine code (`llvm-size`, summed), against
    about 1.0 GB in a normal `libmain.so` (`.text` 0x4120C114); the runtime, the SPU code and the job programs 0.13 GB
    with counters. A library over 2 GB cannot be linked with 32-bit `.eh_frame` offsets, and would be no use on a
    phone anyway. So a counting build now leaves ALL lifted PPU code (`ppu_recomp_*.cpp`) without counters
    (`NOPGO_SNIPPET` in `cellnative.py` globs them; `pgo_skip_sources.txt` still adds any other file). The PGO pack's
    counts then cover the runtime, the SPU code and the 354 job programs, which is where run109's predictions are
    (cycles a sound job, the kernel's and the runtime's functions in an SPU thread's profile); its PPU code is built as
    in any pack. The round-trip and sound predictions lean on the runtime's PPU-side functions (the semaphores, the
    reservations), which are counted. Restarted at about 17:50 with the eight crashing files at -O0
    (`o0_sources.txt`; `025` and the hot file taken off it, they compile at their normal settings).
  - That counting build finished at 19:21 (9 December): compiled, linked and written as a pack with no further failure
    (`libmain.so` 1.98 GB in the build tree with its symbols). The pipeline now waits for the phone on USB to send it,
    play run108 for the counts and build the PGO pack; nothing of run108, run109 or run110 has run yet.
  - Run108 (9 December 23:04, the counting pack sent at 23:01): a person took the controls at 89 s and the game was
    closed at 116 s, about 50 s into the course; the log stops there with no `[run] complete`. Its count file was
    written anyway (50 MB) and merges cleanly with `llvm-profdata` (65,360 functions). So the counts are of the logos,
    the menus and under a minute of the course, less than planned. The build with them started at 23:20; the pipeline
    sends it only when no game process runs, then plays run109 and run110.
  - The PGO build (11 December by the PC's clock, which jumped from 9 December 23:09 to 11 December while it ran)
    stopped at its last pass at 22:31: the -O0 list held only `ppu_recomp_hot.cpp`, which clang now crashed on twice
    with the counts, and the eight files above crashed again. With all nine listed by hand it finished at 22:35 (pack
    518 MB, `libmain.so` 1.66 GB with symbols). So the PGO pack has the hot file (the hot list's PPU functions) at -O0
    as well, where run105's pack had it at its normal setting: run109's round-trip and sound figures carry that
    confound; its SPU figures (cycles a sound job) do not touch the file. The pack waits for the phone on USB.
- The VMX float ops with NEON, drafted for after the PGO runs (9 December afternoon; in the session's scratchpad only,
  `vmxneon/`, NOT in the tree, NOT run). The lifted PPU code calls `vmx_vmaddfp` at 115,185 places, `vmx_vaddfp` at
  42,619 and `vmx_vnmsubfp` at 22,172 (`vmx_vsubfp` 15,738); each is a scalar loop over four lanes that clang does not inline in files that
  size, and `vmx_vmaddfp` was 20% of the job threads' samples in the game's PPU job (`func_00D4C6DC`). The draft keeps
  the scalar ones as `_ref` and gives `vmx_vaddfp`, `vmx_vsubfp`, `vmx_vmaddfp` and `vmx_vnmsubfp` four-lane NEON forms
  on arm64 (`rev32` for the big-endian lanes, VSCR[NJ]'s flushes in integer arithmetic, `vfmaq_f32`, the NaN rules as
  selects after the operation; `vnmsubfp` as -(x*z - y), whose exact zero is -0 where `vfms`'s y - x*z gives +0).
  Its test (`test_ppu_vmx_neon.c`: 4 million rounds of edge and random words, exact-zero products, NJ off and on, the
  default FPCR and FZ + round-toward-zero, a wrong `vfms` form that must differ) builds with the NDK; it waits for the
  phone. It goes into `runtime/ppu/ppu_vmx.h` only after run109: every PPU file includes the header, so it is a full
  rebuild that would make the PGO counts stale.
- Which job was queued when (in the counting build and the PGO pack from 14:40; compiled into the build with them, NOT
  yet run): two timeline records in `include/ps3emu/ps3_ftrace.h` and `runtime/spu/spu_channels.c`, in the patch.
  `PS3_FT_SPU_QUEUE` (26) at every change of a job kernel's watched word that news sees (the job count, or a job list's
  head; for a list the value is the queued job's EA, since the game pushes at the head). `PS3_FT_SPU_GETEA` (27, only with
  `PS3_FTRACE_MFC=1`), the EA of every GET and GETLLAR of 256 bytes or less, so the job a queue record named is matched
  to the GET that fetches it and to the job start after it (`ftrace_queue2start.py` in the scratchpad). Only nine runtime
  files include the header, so it rides on the PGO build without a build of its own.
  - Its run, written before it (run110, on the PGO pack right after run109): N39 = N34B with `PS3_FTRACE_MFC=1` and 2 s
    timeline windows at 130 and 150 s. The question is the 5.2 ms a block of gaps between sound jobs that end with no
    job-thread post (above).
  - Expected: queue records at every list push, and most list jobs matched to a fetch and a start. For a job queued while
    a kernel is looking, queued to started 30 to 60 us (the 35 us a looking SPU takes, run85).
  - For the sound jobs that end a no-post gap, my expectation: queued to started under 100 us at the median, so the job
    is queued late, by a PPU thread that was busy (the job threads' PPU job, `func_00D4C6DC`), not queued in time and left.
    If instead most are queued 300 us or more before they start, the kernels are not taking a job that is there, and the
    claim (a dependency the kernel checks, or the job's SPU mask) is next.
  - If few sound jobs are matched at all, the sound's jobs go through the table (the count), not the lists; then the
    count's rises give the queueing time but not which job, and the record needs the table entry too.
- `docs/overnight-review-9dec.md` (from main, 9 December morning), checked at the desk:
  - Its first step, "sound blocks a second against the frame rate, window by window, from logs already taken", done
    (`snd_vs_fps.py` in the scratchpad: each `[audio-feed]` second paired with the `[RSX FPS]` guest flips and the
    `[RSX gpu]` line just before it; the course is the seconds with 10 ms or more of GPU a frame):
    | run | the course's flips a second | sound blocks a second | correlation, second by second |
    |---|---|---|---|
    | run60 (pack K) | 17.8 | 89.9 | 0.28 |
    | run61 (pack L) | 19.4 | 93.2 | 0.12 |
    | run97 | 29.6 | 66.1 | 0.15 |
    | run98 | 29.6 | 72.9 | 0.07 |
    | run99 | 29.4 | 61.3 | 0.29 |
    | run100 | 29.2 | 61.0 | 0.12 |
    | run102 | 29.3 | 68.2 | 0.12 |
    So the sound does not track the frame rate: within a run hardly at all, and across runs the other way (since
    plain registers took the course from about 19 to about 30 flips a second, its sound fell from about 90 to 61 to 73
    blocks; the builds differ in other ways too). By the review's own written test, "the sound is the game's speed"
    is wrong. Its premise was run59's 15.6 fps, from before plain registers.
  - Its arithmetic stands and fits this: a block is about 155 job starts, whole sound needs about 29,000 sound job
    starts a second, and the course's best second had 25,307 job starts of every kind. At 30 frames a second the game's
    own jobs (skinning, animation) take more of the same job starts than at 19, which is the fall above.
  - The game takes every mix event (`[audio-ring]`: 397 to 400 of 400 taken, 0 to 3 refused): it is woken 188 times a
    second and finishes about 70 blocks. The ring map shows bursts of 7 to 10 blocks written ahead, then nothing.
  - Its code faults: 1, 3 and 4 are in the trace's SPU write side, which on SSX sees no write (the PPU fills the ring).
    Fixed the same morning: 4 (`hi` loaded with acquire) and 1 (a late write's bytes now count for the slot's next
    turn, where the mixer plays them); 3 (a microsecond race that can count one read as both ahead and never) left,
    noted. 2 (the lookup index's probe had no bound, a hang at load for a title with more than about 262,000 SPU
    functions) fixed: past half the table the index stops filling, says so once (`[spu-lookup] the (address, image)
    index is full ...`) and `spu_lookup` walks for the rest of the run. Compiled with the build's flags, no new
    warning; the trace's phone test passes again; NOT run in the game (SSX has about 70,000 functions, so it cannot
    reach the limit).
  - Its part 3 (RPCS3's dynamic period, a buffer in front of the device, time stretching): with the producer at about
    37% of real time for whole minutes while the game runs at 30 frames a second, a buffer drains and a stretch plays
    the music at a third of its speed. They answer short dips, not this. The beforemix event (2.6 ms earlier) adds no
    job starts.
- The scale for the flat pixel program A/B, settled: both runs at 75% (`PS3RECOMP_RSX_SCALE=75`) with
  run61's other settings (N11: batch 1024, flip pace 30, present thread off). The control is run A,
  not run46. The question is a ratio inside the pair (do the heavy passes keep 70% of their time with a
  flat pixel program?), and run46 was the tutorial, not the first course, so it never compared with a
  course run. Since run55 every course run has been at 75%, and 75% is what the game would ship with.
  The 75% against 50% question (`docs/fold8-performance-review.md`, item 2) is a different test, of
  the scale itself; it would be its own pair.
- `docs/fold8-performance-review.md` (from main, an outside review of the code at `b8d4d91`), checked:
  - Right, and fixed (pack M, not run): `AUDIO_PEAK` was on whenever the variable existed, so
    `AUDIO_PEAK=0` left the ring scans running (four places in `libs/audio/cellAudio.c`; now
    `cellaudio_peak_on`, which reads the value). No past run set it to 0, so no result changes.
  - Right, and fixed: `tools/heat.py report` took the game's flips (`guest=`) for the frame rate; it
    now takes `display=`, and says "fps on the screen". With the flip pacer they were the same in
    every course run, so the heat rows stand (run61: 21 either way).
  - Right, known: a wholly silent second writes no `[audio-feed]` line (that is how run47's silence
    showed). To read as 0 blocks, not as no data. Not changed yet.
  - Right, and fixed, without consequence: `tools/ftrace_hops.py` took the first semaphore post after
    the event, not after the proxy ran, so a post of an earlier round trip could count and step 3 come
    out negative. Each hop now takes the first event after the hop before, and the chain must be in
    order. Counted again with both versions on the five windows the conclusions used (run41 = morning
    test 3, both windows; run44; run45; run46's tutorial window): 0 to 2 round trips of 1,600 to 5,300
    change class, and every median, 75% and 90% figure is the same (82, 88, 72, 64, 139 us). The proxy
    posts only after it has received, so the fault was possible but did not occur. The conclusions
    stand. Still not checked: the refresh count after a change from 120 to 60
    Hz (every run here stayed at 120). The two converter faults (an apostrophe in a file name, an
    empty ISO).
  - Its item 1 (pack L on the course) is run61. Its stronger form, L with `VK_FLUSH_ROOM_ASYNC=0` and
    `=1` from the same start, is what the unattended runs are for.
- Compiling while the phone is away (6 December): `ninja` run in
  `work\BLUS30849\build-android` (the installed `tools\ninja\ninja.exe`) compiles the
  runtime files that changed and links `libmain.so` with the flags the tree was
  configured with, in 19 s; the next convert with the phone then only writes the pack
  and sends it. For a convert that has to translate or generate again,
  `CELLNATIVE_TUNE_LAST=1` in the converter's environment makes `--tune-phone` use the
  phone the game was last tuned for (`work\<TITLE ID>\phone_cpu.json`, written at every
  tuned convert; SSX's was written by hand from the build tree's flags and the pack's
  feature list) and stops the convert if there is no record. NOT yet used for a whole
  convert.
- Queued for the morning of 7 December (`morning.sh` in the session's scratchpad: it
  sends the build when the phone is on USB, then for each test puts the settings on the
  phone, waits for it to cool, posts a notification on the phone, and pulls the run;
  one paragraph a run goes into `morning.results.txt` there): the news settings alone
  (run39), with `PS3RECOMP_RSX_SCALE=75` (run40), with `CELLNATIVE_SPERF_CPU_MAX=2`
  (run41), with both (run42). The settings files are `BLUS30849.settings.M1-news.txt`,
  `M4-news-scale75`, `M2-news-cap2` and `M5-news-scale75-cap2` there. A script stopped
  with TaskStop can leave its `bash` alive: look for it before starting another.
- What the cores do while the game runs (`tools/heat.py watch`, the new columns, that
  run): cores 0-5 are busy 45 to 67% of the time and dozing the rest, in 27,000 to 45,000
  stops a second; the deeper idle state gets 0 to 3% of their time. Cores 6-7 are busy 15
  to 28% and in the deeper state 36 to 83%. The clock floor is at its lowest (883 MHz)
  after the first 10 s and the clocks average 3.0 to 3.5 GHz: nothing holds the clock up
  from outside, the governor picks it for this load.
- The freezer run's own log is gone: a waiter script of an earlier run was still alive
  and pulled the next run's log over it. Its figures are the ones above and in
  `docs/heat.md`. (A waiter now pulls into a file named by the start time and stops when
  another one is started.)
- Open: the picture is uneven once the phone is hot (a screen recording of a start shows a
  new picture every 33 ms for the first 12 s, then 16 to 37 a second with gaps of 75 to
  300 ms); the menu's 3D background and the first course are GPU-bound (two groups of draws
  at 21-25 ms each with the GPU at full clock). The game draws at 1280x720 (the scene at
  1120x584) and only the last stretch to the screen is at 2448x1848.
- A convert with `--tune-phone` and no phone on USB builds for "any phone" instead and
  recompiles everything; check `adb devices` first (or see "Compiling while the phone is
  away" above).
- See `docs/HANDOFF.md` (what earlier sessions knew, how a release is made; its account of the
  helicopter-jump bug is from before the semaphore fix above) and `docs/performance.md` (history)
  for the rest.
