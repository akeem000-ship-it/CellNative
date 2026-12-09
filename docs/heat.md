# Heat

How hot the phone gets in a run, and what was loading it, kept run by run so that later
work on it has numbers to start from. Heat matters twice: for the hand, and because a hot
phone slows its own CPU and GPU (the 11 fps intro video in the first run below).

## How a run is recorded

- **The game's log** has a `[heat]` line every 15 s: the throttle level, the headroom (how
  far the skin temperature is on the way to severe throttling; 30 C from 0.0 to 1.0), the
  battery's temperature, the power drawn from the battery when the phone is not plugged in,
  and how far each group of cores is held below its full clock. This needs no PC.
  `CELLNATIVE_HEAT=0` in Extra settings turns it off.
- **With the phone on USB**, `python tools/heat.py watch -o heat.csv` asks the phone every
  10 s for what an app is not told: the temperature of each sensor (`AP` the chip, `SKIN`,
  `BAT` and `SUBBAT` the two batteries, `PA` the radio, `USB` the port) and the GPU's clock
  limit. Start it before the game; it stops when the game exits.
- `python tools/heat.py report BLUS30849.log [heat.csv]` puts heat next to load, minute by
  minute: frame rate, GPU time per frame, and CPU use split into the game's SPU threads, its
  PPU threads and the renderer. Its last line goes into the table below.

A run on USB is fed by the cable, which warms the phone a little by itself and hides the
power reading. For the watts of a scene, play it unplugged and pull the log afterwards.

The samples of `watch` are kept in `Documents\CellNative\heat\` on the PC, not in this
repository.

## The Galaxy Z Fold8's levels

Read from `adb shell dumpsys thermalservice`, by skin temperature:

| Level | Skin from | Headroom |
|---|---|---|
| 1 light | 40 C | 0.83 |
| 2 moderate | 42 C | 0.90 |
| 3 severe | 45 C | 1.00 |
| 4 critical | 47 C | 1.07 |
| 5 emergency | 60 C | 1.50 |

A level ends lower than it starts: level 1 began at 40 C and was still held at 38.2 C on the
way down. So on this phone skin temperature = 15 + 30 x headroom. Cores 0 to 5 run up to 3.63 GHz,
cores 6 and 7 up to 4.74 GHz; the GPU's clock limit reads 1300 MHz when cool.

## What is known about the causes

- **The game's six SPU threads never rest** (measured, both runs of 6 December). Each takes
  55 to 85% of a core from the first second to the last: in the menus, in the videos, in
  play, and for the 28 minutes one run sat frozen. That is 3.5 to 4.6 cores out of the 4.7 to
  5.6 in use; the game's own PPU threads take about 0.6 of a core and the renderer 0.4.
  They are not idle. The log's `[spu-jobs]` line counts about 5,400 job programs loaded a
  second, nearly all of them the sound engine's small steps (`spusubmix` 1,400 a second,
  `spugain` and `spusend` 700 each; sound is mixed in blocks of 256 samples, 188 a second,
  about 29 jobs a block). Where the time goes, from the `[prof]` lines:
  - 22% of all CPU time is two functions of the job kernel on the SPU side, `spu_func_0003F8F8`
    and `spu_func_0003F930`: the loop that looks through the job table for the best job this
    thread may take. Six kernels poll the same table and each looks through it again whenever
    it changes, so every job posted, taken or finished costs up to five wasted passes.
  - 13% is `spu_idle_after_cmd`, the runtime's own check for an idle SPU (it hashes every
    small read), and the threads still sleep only 15 to 30% of the time (`[spu-idle]`): what
    they read changes about 8,000 times a second per thread, which ends each wait.
  Tried (third run of 6 December): `SPU_IDLE_STICKY=1`, a kernel that has found nothing naps
  until it has work of its own (next point). Not tried yet: waking one waiting kernel for new
  work instead of all six, longer naps (`SPU_IDLE_MAX_US`), and making the table loop itself
  cheaper (it is lifted as two functions that call each other once per entry).
- **Halving the SPU threads' load did not keep the phone out of level 4** (measured, third
  run of 6 December, `SPU_IDLE_STICKY=1` with `SPU_IDLE_POLLS=16` and `SPU_IDLE_SPIN_US=40`).
  The threads slept 67% of the time instead of 17% and took 30 to 40% of a core each instead
  of 55 to 85%; the game's total fell from about 520% of a core to 280% while the phone was
  cool and 380% once it was held back. Level 4 came at 0:41 instead of 0:15, and stayed. The
  chip went from 44 to 63 C in ten seconds with the game at about three cores; the frame rate
  and how uneven it is were the same as before, and it looked and sounded as choppy to the
  player. What the time is spent on changed: 17% of the samples are now in `syscall` on the
  SPU threads (each takes about 6,000 naps a second, and most end on the 200 us timer, not on
  a write), 5 to 12% in `spu_lockline_lock`, and the phone as a whole shows 140 to 200% of a
  core in the kernel and 60 to 70% in interrupts. The game's own code is 29% of its CPU time
  (SPU 18%, PPU 11%).
- **Other apps load the phone while the game runs** (`top` over USB, same run, the phone held
  to about 30% of its clock): Link to Windows 60 to 140% of a core (one thread of it busy the
  whole time), `system_server` 50%, the screen compositor 40%, the media scanner 20%. Not yet
  measured with Link to Windows off.
- **The GPU is held back first** (same run): its clock limit read 222 MHz of 1300 seven
  seconds after launch, with the phone at level 1 and the skin at 40.3 C.
- **Starting the game takes the phone to level 4 in ten seconds** (measured, second run):
  from level 1 with the skin at 40.6 C, the chip read 65.7 C ten seconds after launch and
  the skin reading 48.2 C; the GPU's limit fell to 222 MHz and the cores were held to 55%
  and 42%, later 21 to 27%. It stayed at level 4 for the whole run (skin 46 to 48 C, chip
  52 to 54 C): the load of about 5.3 cores is more than the phone can shed, even slowed. The
  game showed 28 to 29 frames a second in the log and looked and sounded choppy throughout.
- **A hot phone slows the GPU** (measured, same run): started soon after a send (next point)
  and an earlier run, the phone was at level 4 with the skin at 47 C, and the intro video's
  frames took about 80 ms of GPU time, twice what the same passes took in the run before.
- **Sending a build heated the phone to level 3 before the game had started** (measured
  6 December, 01:22 to 01:26, the phone idle at 33 C before). In three minutes the chip went
  from 32 to 54 C and the skin from 33 to 44.7 C; the cores were held to 43% and 32% of their
  full clock and the GPU's limit fell from 1300 to 222 MHz. The converter was copying the
  whole 4.4 GB game again on every send: its check for "already on the phone" failed on the
  brackets in the file name. The check is fixed; a send that skips the copy has not been
  measured yet (it still copies the 0.4 GB pack, and the app unpacks it). Until it has: after
  a send, wait for level 0 before starting a test run.
- **The CPU's clock limits follow the chip, not the level** (same samples): with the level
  still 0 and the skin at 37.6 C, the cores were already held to 80% and 61%, the chip being
  at 48 C. A `[heat]` line can show held cores at level 0.
- The menu's 3D background costs 21 to 25 ms of GPU time a frame (see `performance.md`).

## Ten things to try, one at a time

Written 6 December 2026 after the runs above. What they show: the game asks for 270 to 450%
of a core at full clock plus the GPU, the phone draws about 10 W in its first minute and can
shed 4 to 6 W, and whatever the SPU idle mode, the cores are down to a quarter of their clock
within one to two minutes. Each item below changes one thing. A test is the same every
time: start when the sampled sensors are back at chip 37.5 C and skin sensor 36 C or less
(`t_AP` and `t_SKIN` in `heat.py watch`'s file; the thermal service's SKIN reading has never
shown less than 37.9 C and cannot be used for this), play from the start into the tutorial for two
minutes, and compare when level 3 and level 4 come, the clock limits at 0:30, 1:00 and 2:00,
the chip's peak, and the sound blocks at 31 to 45 s and after a minute. Fill in "Result".

The baseline ("nobody spinning") has run twice from about the same start (chip 37.2 and 35.3 C).
Level 4 came at 0:27 to 0:35 in both, but the second minute differed: cores held to 24 to 61%
in one and 56 to 88% in the other, 33 to 47 sound blocks a second against 51 to 69. A test
has to beat that spread, and tests 1, 2 and 4 did not.

| # | What | Why it might help | How | Result |
|---|---|---|---|---|
| 1 | No performance-hint session (`CELLNATIVE_ADPF=0`) | The app holds an ADPF session for its 8 busiest threads (six of them the SPU kernels) and reports every frame that runs over 33 ms: 80 of 113 once the phone is hot. That asks the system for more clock exactly when there is too much heat. | Setting only. Later, in code: a session for the render and sound threads only, and `APerformanceHint_setPreferPowerEfficiency` (Android 15+) for the rest. |Ran once (6 December, the run after "nobody spinning"): no clear effect. Level 4 at 0:35 in both; the phone stayed 2 to 3 C cooler and its cores were held to 42 to 55% instead of 21 to 31% from 1:35 to 2:05, but it had also started cooler (just before the start the chip was at 33.3 C against 37.2 C, the skin sensor at 33.2 against 36.5 C). The cores still ran at 3.3 to 3.6 GHz while unthrottled. Needs a repeat from the same start temperature to count. |
| 2 | The phone's game mode: standard or battery instead of performance | `cmd game list-modes` says the app runs in "performance"; Samsung's game service (GOS, `IPM: forcibly_enabled`, target 42.0 C in its log) manages it as a game. | `adb shell cmd game mode standard org.cellnative.app` (one command, and `performance` puts it back). Later: `supportsBatteryGameMode` in `game_mode_config.xml` and a lighter profile in that mode. |Ran once (6 December), from the same start as the "nobody spinning" run (chip 37.3 against 37.2 C): level 4 at 0:35 in both, so the game mode does not put off the throttle. The phone was clocked differently: cores held to 66 to 88% from the first seconds and to 32 to 43% at 0:20, at level 2. Skin 48.5 C at its peak against 51.9, chip 67.5 against 70.8; cores held to 37 to 55% from 1:35 to 1:50 against 24 to 34%. For the player nothing changed: 36 to 38 sound blocks a second after a minute against 33 to 47, the same frame rate. One run each, and test 1 showed the same second-minute clocks, so the difference may be run-to-run spread: a repeat of the baseline is needed to know. The mode was put back to performance. |
| 3 | Sustained performance mode | Android's own switch for long sessions: the system holds a clock it can keep up instead of sprinting and then throttling, which is what every run here does. | `getWindow().setSustainedPerformanceMode(true)` in `GameActivity`, behind a setting. |Not run. The switch is in the app (`CELLNATIVE_SUSTAINED=1`, in the build of 6 December 09:26), but the phone says it does not have the mode: `adb shell cmd overlay lookup android android:bool/config_sustainedPerformanceModeSupported` answers `false`, so the call is expected to do nothing. In its place a clock limit of the app's own was tried (`CELLNATIVE_CLOCK_CAP=40`: `sched_setattr` with a utilisation clamp on the game's first thread; the phone's kernel has `CONFIG_UCLAMP_TASK` and its libc `sched_setattr`): the phone refused it, "Operation not permitted". An app cannot cap its own threads' clock on this phone. What is left of this idea: being less busy (the system picks the clock from that), and `APerformanceHint_setPreferPowerEfficiency`, untried. |
| 4 | Keep the game off the two fastest cores, or on fewer cores | Cores 6 and 7 run to 4.74 GHz and cost the most per unit of work; the chip has no small cores. Fewer cores awake lets the others sleep. Google warns that pinning to big cores raises heat; this is the opposite pin. | `CELLNATIVE_CORES=0-5` (in the app since the build of 6 December 09:26): set on the game's first thread, and every thread it starts takes it over. Try 0-5, then 0-3. `CELLNATIVE_CORES_SPU` does the same for the SPU threads only. |Ran once (6 December) with 0-5; on the phone every game thread (31 PPU, 6 SPU, the renderer) showed cores 0-5 only. Level 4 at 0:50, against 0:35 in the one run that started as cool (test 1's: chip 33.3 C just before the start, this one 31.9 C). Cores held to 47 to 61% from 1:35 to 2:05 against 42 to 55%; skin 48.6 C at its peak against 49.9. Sound after a minute 40 to 54 blocks a second against 29 to 49, 30 fps against 29: still choppy to the player. A small gain at most, one run, and the runs it is compared with differ by as much among themselves. 0-3 not tried. |
| 5 | Park the SPU kernels that only poll | Two or three kernels run the sound chain; the others wake about 10,000 times a second between them to find nothing. RPCS3 has "Max SPURS Threads" and "Preferred SPU Threads" for the same reason, with a warning that some games crash. | First by setting, no new code: `SPU_IDLE_POLLS=4` instead of 16. Counted in test 4's log (`[spu-hot]`, first 20 s): the kernels without the watch slept 12,000 times a second between them and looked 16 times after each sleep, about 194,000 looks a second, against 15,000 by the kernel with the watch. Longer sleeps (`SPU_IDLE_HOT_NAP_US=20000`) would change little: a third of the sleeps end by a wake-up and the next one starts at 100 us again, so few reach 2 ms. The setting also makes a kernel count as idle after 4 unchanged reads instead of 16; if this helps, the round gets a switch of its own. Watch for jobs that wait for one kernel: `[spu-hot]` counts the gaps between job starts. |Ran once (6 December) with 4 looks: too few. The sound was broken from the first second (47 to 52 blocks a second in the first 30 s against 105 to 164; the player: "its worse"): the time in gaps between job starts went from about 290 to about 600 ms in every second. The load halved (CPU 126 to 168% of a core in the first minute against 253 to 322%, SPU 78 to 96% against 174 to 200%), partly because a third of the sound work was done. The phone stayed at level 0 to 2 through the videos and menus (level 2 at 0:49, headroom falling again at 1:05), then went to level 3 at 1:09 and level 4 at 1:19, within 15 s of the tutorial's 3D scene starting (CPU 235 to 256% there, GPU 20 to 23 ms a frame). Two things follow: the looks cannot simply be cut, a sleeping kernel has to be woken when there is a job for it (item 6); and the 3D scene alone takes the phone to level 4, so the GPU side (item 8) matters as much as the SPU side. |
| 6 | Wake a sleeping kernel exactly when a job is put there for it | The timed naps and the kernel on watch are still about 45% of the SPU threads' samples (85% of a core), and 8 to 16% of the mixer's time is spent waiting for a sleeper. RPCS3 does the like ("SPU loop detection", OS sleep in detected polling loops). | Find the write that hands a job to one kernel (trace the kernels' polled addresses), wake that kernel on it, drop the timed naps. | Ran once with a fault of its own (every SPU was a group of its own, so every job woke all six: the sound better, the CPU higher; the run of 6 December 20:28 below). Fixed; the fixed build has not run: `SPU_IDLE_HOT_NEWS=1` (see "What an idle job kernel waits for" below and item 13) |
| 7 | Cheaper SPU code | The job table scan is lifted as two functions that call each other once per entry (`spu_func_0003F8F8`, `spu_func_0003F930`: 20% of SPU samples), and `spu_step` and the lookups between lifted blocks are another 15%. | A native version of the scan; lifted blocks that jump to each other directly. |First part, ran once (6 December): the job kernel built with the lifter's `--merge-chunks` (`CELLNATIVE_SPU_MERGE=1` when converting), so the scan is one function with a loop in it. The scan took 250 to 290 profile samples in 10 s against 940 to 1,090 (6% of all samples against 21%), the process 427 samples a second in the first 40 s against 499, and the SPU threads 131% of a core in the first 20 s against 170 to 174%. Level 4 came at 1:05 against 0:27 to 0:35 in the two baseline runs, with the cores at full clock until 0:50. Sound and frame rate as before; no fault in 2 minutes. Now the busiest: `spu_idle_after_cmd` (11% early, 6% in the tutorial), the SPU interpreter (`spu_step`, `spu_interp_run_until`: 8%), `syscall` in the PPU "Job Manager" thread (6% early). A native scan and the interpreted code are open. |
| 8 | Draw and present at a lower resolution | The game draws at 1280x720 and the last pass stretches it to 2448x1848; the menu and the first course are GPU-bound (72 to 230 ms a frame with the GPU's clock cut). | A swapchain at the game's size with the display doing the stretch; a render scale below 100%. Without code: `allowGameDownscaling="true"` and the system's downscaling intervention. | The render scale is written, not run: `PS3RECOMP_RSX_SCALE` (item 20). The swapchain is as it was |
| 9 | Step down with the thermal headroom | Android's guidance for games: read the headroom forecast and ease off before the throttle, not after. The app already reads it for `[heat]`. Netmarble reports an 11% lower headroom from doing this. | At 0.85: a frame cap of 20 where the game allows it, no extra looks by the watch; at 0.95: the render scale down a step. |The cap alone, ran once (6 December, `PS3RECOMP_FPS_CAP=20` on the merged build): it does not keep the phone cool. Level 4 at 1:13 from a start 7 C cooler, against 1:05 without the cap; the same peaks (skin sensor 50.2 C, chip 68.3 C). It helps once the 3D scene runs: CPU 254% of a core against 320%, the cores held to 49 to 100% of their clock against 24 to 77%, sound 73 to 78 blocks a second against 48 to 54. The player: not slow motion, less smooth, a little more of the announcer but still stuttering. The cores ran at 3.2 to 3.6 GHz and 3.6 to 4.3 GHz from the first second in both runs, so the cap did not lower the clocks. Stepping down by headroom is not built. |
| 10 | Quiet everything else, and the power path | While the game runs, Link to Windows takes 60 to 140% of a core, `system_server` 50%, the media scanner 20% (measured). The CPU profiler is on in every run (`CELLNATIVE_PROFILE=1`), and so are the traces. On a PC's USB port the battery still gives 2 A. | One run each: Link to Windows off; profiler and traces off; a `.nomedia` file in `/sdcard/CellNative`; a 25 W PD charger with "Pause USB Power Delivery" in Game Booster (log pulled afterwards); the phone unfolded and out of its case. |Link to Windows off, ran once (6 December): no effect. Level 4 at 0:35 as in both baseline runs, the same sound and CPU. `top` during the run: `com.microsoft.appmanager` 7% of a core; the rest of the phone about 130% between them (`system_server` 27%, `surfaceflinger` 20%, the display composer 17%, Samsung's game service `gos` 13%, `audioserver` 10%, a display kernel thread 10%). The run started warmer (chip 40.1 C; the settings screen had just been used). The profiler and the traces have not been run without: the profiler takes about 480 samples a second, an estimated 1% of a core. The charger and the unfolded run are open. |

## Besides the ten

- **The phone's "Light" performance profile** (`adb shell settings put global
  sem_low_heat_mode 1`, and 0 again afterwards; ran once, on the merged build with the
  baseline settings): no help. With the game closed the profile limits the cores to 3.19 and
  3.40 GHz (88% and 72% of their clock), but in the game they were back at their full 3.63
  and 4.74 GHz in the samples from 0:50 to 1:10. What it does change is when the phone
  throttles: the headroom read 0.95 five seconds in with the skin sensor at 32 C (0.74 at
  37.7 C without the profile), and level 4 came at 0:34 with the sensor at about 40 C instead
  of the usual 47 to 48 C. The sensor still went on to 50.4 C, and the sound and frame rate
  were as before. It is an earlier throttle, not a clock limit for a game.
- **Why the SPU interpreter runs at all** (`SPU_INTERP_STATS=10`, one run of 69 s): 2 to 3
  million interpreted instructions a second, nearly all in the sound chain's own programs
  (`spusubmix`, `spumixer`, `spugain`, `spusend`), although their code is compiled. A job
  program's main routine is reached only through a pointer its start-up code builds, and the
  routine opens with a branch-and-link to its own next instruction (to learn where it was
  loaded). The function finder starts a function where a branch lands, so it began one at
  that next instruction and the opening stretch belonged to nothing: `spusubmix` 0x18F8 to
  0x1970, and stretches like it in the others. Every job therefore starts in the interpreter
  and stays there until a taken branch lands on a compiled function. The fix is in
  `tools/spu_raw_modules.py` (`_gap_functions`): code between two functions that belongs to
  neither becomes a function, unless it decodes to `stop` or to nothing, which is what data
  does. For SSX that is 1,538 more functions in 327 of the 354 programs (164 KB of SPU
  code); 716 stretches are left out as data. Result, one run: `spusubmix` left the
  interpreter's list and nothing else improved. Two more causes showed in that run and are
  in `CLAUDE.md`: the runtime's table of job-program entries was full after the 232nd of
  354 programs, and the main routines of the other sound programs lose their compiled
  caller's host frame and go on interpreted.
- **Where a block of sound's time goes after that fix** (the freezer run's job timeline,
  600 job starts in 53 ms): the jobs of a block come in groups, a `spumixer` and a few
  `spusubmix`, and between two groups nothing starts for 200 to 440 us. 65 gaps of 150 us
  or more were 55% of the traced time; a block took 5.4 to 12.7 ms and 5.3 are allowed.
  Each gap is a hand-over: the next group is released by a PPU job thread after the last
  job of the group before, and the kernel that ran that job has by then gone to sleep
  (100 us asked, 116 to 118 measured, and then it has to wake). That time does not get
  shorter with a faster clock, which is why the sound was the same at 76% and at 100%.
  Two things were built for it and ran once: `SPU_IDLE_HOT_LINGER_LAST=1` keeps awake
  only the kernel that started the last job (the linger that gave whole sound once kept
  most of the six awake), and `[sem-timed]` now says how long after a post the waiting
  PPU thread ran again. Neither explains the gaps: the sound was as before, a PPU job
  thread runs 14 to 32 us after its post, and a kernel that is awake and looking still
  starts the next `spusubmix` only 100 to 130 us after the last (jobs handed out together
  start 5 to 8 us apart). The wait is for the job to be handed out.
- **The hand-over, from a timeline** (`PS3_FTRACE` with job starts, sleeps, wake-ups,
  semaphore posts and event pushes; one second of the logos, 12,673 job starts, 126
  blocks of sound). After nearly every `spusubmix` the mixer goes through PPU threads:
  the kernel that ran the job sends an event, the game's "PPU Proxy" thread wakes the two
  PPU job threads, and only when one of them has run does the next job start on an SPU.
  3,845 such round trips made 69% of the second. Median of each step: the job 17 us, the
  event to the proxy running 9, to its post 2, the post to a job thread running 9, and
  from there to the next job start 44 (90%: 401), which was 48% of all the time. That
  last step took 41 us when the SPU that took the job was awake and looking, and 365 us
  when it was the SPU with the watch: the watch paused after every single look (awake
  1 us between two pauses of 59), and one pass over the job table is five or six looks.
  So the "nobody spinning" settings (item 13's direction) bought their lower load with
  a watch that reacts in a third of a millisecond. In the build, not yet run:
  `SPU_IDLE_HOT_PACE_ROUND=16`, sixteen looks between two pauses.
- **What an idle job kernel waits for** (read in the kernel's code with the phone away, 6
  December; not from a run). Its idle loop reads four words of main memory each pass: a
  stop flag, the number of jobs in the job table, and the first job of two job lists.
  Nothing else gives it work, it never blocks, and on a PS3 it spins there. The round
  trip through the PPU after each `spusubmix` is the game's own design: a job's dependent
  that belongs to another job manager (the sound's own) is not released on the SPU but
  handed to a PPU queue. So two things can be had without touching the game: the PPU
  threads' two wake-ups (about 20 us of the 81 us a round trip takes at the median) stay,
  and the last step, from "queued" to "started on an SPU" (44 us at the median, 401 at
  90%, 48% of all the time), does not have to wait for a sleep to run out or for the
  watch to come round: the write that queues the job can wake the kernel. That is
  `SPU_IDLE_HOT_NEWS=1` (ran once since, with a fault of its own: see the run of 6
  December 20:28). What it can give is the long waits,
  not the median: the job thread queues the next job within 7 us of waking, and an SPU
  that is awake still needs 34 us to start it (about 18 MFC commands and a scan of the
  whole job table, about 15 us a scan, 6.7% of all CPU samples). The 765 round trips of
  250 us or more and the 446 other gaps of 150 us or more were 56% of the traced
  second; without them a block of sound takes about 4.2 ms of the 5.3 allowed at full
  clock, and no SPU polls while nothing is queued: fewer and longer stops for the
  cores, which is what the next point says is missing. An estimate from one timeline,
  not a measurement. The table scan is the next thing to make cheaper.
- **The cores never reach their deeper idle state** (the new columns of `tools/heat.py
  watch`, the linger-last run): cores 0-5 are busy 45 to 67% of the time and doze the
  rest in 27,000 to 45,000 stops a second, each far shorter than the 560 us the deeper
  state needs, which got 0 to 3% of their time. So about half of the six cores' time is
  spent stopped but at the full clock's voltage, and the governor keeps the clock at 3.0
  to 3.5 GHz for it (the clock floor itself was at its lowest, 883 MHz). Cores 6-7 were
  in the deeper state 36 to 83% of the time. Fewer, longer stops would cool more than
  the same work in many short ones: that is what item 13 and item 16 are for.
- **Why the compiled sound programs still ran interpreted: the translator's return
  address** (found 6 December from `[spu-drain]` and `[interp-trace]`). The sound programs
  call each other. Several sit in a kernel's local store at once, each where the kernel put
  it, and the mixer calls a routine of each plug-in through a pointer once per pass of its
  loops. Translated code that can be placed anywhere adds the placement
  (`ctx->reloc_delta`) to every address of its own; finding a callee in another program
  sets that to the callee's placement; and the translated call worked out the return
  address it waits for after the callee had run, so with the wrong placement. The callee
  came back to the right address, the runtime was waiting at another, took the call for
  lost and restarted: the caller's translated frame was dropped and its loop went on in the
  interpreter, until its next call did the same. 41,000 to 81,000 times a second in the
  menus. `spu_interp_run_until` and `spu_step` were 17.5% of all CPU samples in the run
  before. Fixed in `tools/spu_lifter.py`; result: see the runs.
- **What other projects do** (read 6 December 2026).
  - GameNative (PC games on Android) 1.2.0 limits the clocks on Galaxy phones through
    Samsung's Galaxy Performance SDK (`com.samsung.sdk.sperf`, a jar of May 2020 from
    developer.samsung.com/galaxy-performance): `CustomParams.add(type, level, timeout)` with
    `TYPE_CPU_MAX`, `TYPE_GPU_MAX`, `TYPE_BUS_MAX` (levels 0 to 4, "for the power preferred
    mode", a maximum ranks above a minimum) and `TYPE_CPU_CORE_NUM_MAX`, then
    `PerformanceManager.start(params)`; `SPerfListener` reports the phone's thermal status.
    GameNative uses levels 1 to 4 with 0 as "off" and a time-out of 0 for "until stopped",
    and on top of it an automatic mode that moves the limits to hold a frame rate. The SDK
    talks to a system daemon over a socket and needs the INTERNET permission. This is the
    clock limit the phone refused when the app asked the kernel for it. Not tried here: the
    jar comes with a licence that is accepted by a click at the download, forbids passing
    the SDK on and asks for Samsung's key signing before an app that uses it is distributed,
    so the jar could not be in this repository or in the installer.
  - Samsung's Adaptive Performance (the same idea for Unity games) sets CPU and GPU levels
    and steps them down while the temperature is still rising; Samsung recommends its
    automatic mode.
  - RPCS3 limits how many SPU threads run at once ("Preferred SPU Threads", "Max SPURS
    Threads": helps on some systems, freezes games on others) and looks for SPU polling
    loops to use as scheduling hints. Item 5 here.
  - Eden (Switch) has "force maximum clocks", which its developers do not recommend.

## A second list (6 December, from more reading and from the profile)

What the runs so far say about where to look. No thread of the game is busier than 40% of
a core (six SPU threads at 20 to 40% each, the game's render thread and the renderer at
about 30% each), and still the cores sit at 3.2 to 3.6 GHz: cores 0 to 5 share one clock and
6 and 7 another, so every thread's work is done at the price of the fastest clock. On
battery the phone drew 11.4 W five seconds after the start and 15.6 W at 0:50, against the
4 to 6 W it can shed. Two ways follow: less work (the first three items), and the same work
at a lower clock (the next three). The sound sets the limit for the second way: one block is
about 57 jobs one after another, 4.5 ms of work for 5.3 ms of sound at full clock, so a
lower clock needs cheaper jobs first.

Also read on the phone (6 December, over USB, nothing changed): each core has two idle
states, "WFI" (the core stops its clock and stays powered; any stop gets it) and a deeper
one that the phone only picks for a stop of 560 us or more on cores 0 to 5 and 686 us on 6
and 7 (`/sys/devices/system/cpu/cpu*/cpuidle/state*/residency`). An idle job kernel sleeps
50 to 200 us at a time, so its core never gets past WFI, at the voltage of whatever clock
the group is at. The clock governor ("walt") jumps to 1.29 GHz (cores 0-5) or 2.44 GHz (6-7)
at 90% load of a core (`hispeed_freq`, `hispeed_load`), and its floor moves by itself: 787
MHz, 1229 MHz and 2112 MHz were all seen within a minute on the idle phone. The scheduler's
own boost switches (`/proc/sys/walt`) cannot be read over USB. `heat.py watch` now samples
the idle states, the mean clock and the floor (its last columns), so the next run says how
much of the cores' time is dozing, deep idle and work.

| # | What | Why | State |
|---|---|---|---|
| 11 | The translator's return address (above) | The interpreter was 17.5% of all CPU samples, and each of the 41,000 to 81,000 restarts a second also cost a jump out of every host frame and a fresh dispatch | Ran once: a tenth of the restarts are left, the interpreter is down to 4 to 6% of the samples, a sound job takes about 40 us against 66. The sound gained in the menus (about 148 blocks a second against 110), not in the tutorial |
| 12 | Jump-table targets as entries | Every sound program's helper at 0x1030 reaches its case code through a table, so each call is interpreted (ten or more a job); `vp6_spu_code` 0xF9C0 in the videos is the same thing | Not done. Count them in the next run's `SPU_INTERP_STATS` first |
| 13 | Idle kernels that sleep until woken (item 6 again) | After the interpreter the largest share is the idle machinery: `spu_idle_after_cmd` 10%, `clock_gettime` 7%, `sched_yield` 4%, and `syscall` on the "Job Manager" PPU thread 7% of all samples in the menus | `SPU_IDLE_HOT_NEWS=1`: a kernel sleeps until the write that queues a job wakes it; nobody keeps watch or polls on a timer. Ran once (6 December 20:28) with a fault: each SPU has a stop flag of its own, the flag was part of a group's key, so every job was handed to all six kernels. Sound 132 to 188 blocks a second in the first 39 s against 101 to 169, CPU mean 436% of a core. Fixed (a group is the job count and the two lists), and the job table's read is no longer hashed; that build has not run |
| 14 | A clock limit through Samsung's service (`CELLNATIVE_SPERF_*`) | The one switch found that an app is allowed to use for this; GameNative ships it | The probe ran: CPU levels 0 to 4 limit cores 0-5 to 2.0, 2.5, 2.9, 3.2 and 3.4 GHz of 3.6, and cores 6-7 to 2.0, 2.4, 2.9, 3.4 and 3.9 GHz of 4.7. A run with a fixed level (`CELLNATIVE_SPERF_CPU_MAX=1`) is next |
| 15 | `APerformanceHint_setPreferPowerEfficiency` on the hint session (Android 15 and later) | Tells the scheduler these threads may be placed and clocked for efficiency instead of speed. Google's text says no more than that, and what a Galaxy does with it is not documented | Not in the app yet: one call next to the session in `native/android_entry.cpp`, behind a setting |
| 16 | Planned short sleeps once the frame rate is met | RPCS3's "Max CPU Preempt Count" (PR 12614): with a frame limit on, every emulation thread gets short sleeps added, more of them while the target is still met, fewer when a frame is late. Its author warns of audio trouble when set high | Not done. Here it would be for the PPU threads only; the SPU kernels already sleep when idle |
| 17 | The phone's game mode "battery" | Item 2 tried "standard" only | One command: `adb shell cmd game mode battery org.cellnative.app`, and `performance` afterwards |
| 18 | Feed the phone past the battery | Samsung's "Pause USB Power Delivery" (Game Booster settings) powers the phone from the charger and stops charging while a game runs. It needs a USB PD charger with PPS of 25 W or more and the battery above 20%; a PC's USB port does not count. One measurement Samsung does not vouch for: 17 W down to 6 W through the battery | A setting on the phone, for play, not for the USB test runs |
| 19 | A run with the heat taken away | A fan or a cold surface under the phone for one run. If the sound is whole and the picture even for as long as the clocks stay up, heat is the only thing wrong; if not, the game is too slow even at full clock and cooling is not the answer | Ran once, in a freezer (the user's idea): level 0 within two minutes, and the tutorial's sound stayed at 80 to 100 blocks a second, at 76% of the clock as at 100%. So heat is not the only thing wrong: the mixer is too slow for the tutorial even when the phone is cool. A freezer also brings a limit of its own: with the battery under 11 C the phone held the cores to 61%, then 34% |
| 20 | Draw less (item 8 again) | The 3D scene alone takes the phone to level 4 (GPU 20 to 23 ms a frame at full clock). Other emulators' advice for this chip is the same: lower the internal resolution before anything else | Written, not run: `PS3RECOMP_RSX_SCALE=75` (25 to 100, settings file). The renderer holds the game's colour and depth targets at that share of the size the game asks for (1120x584 as 840x438, 1280x720 as 960x540) and converts every position that crosses over (viewport, scissor, read-backs, writes, depth copies, a pixel program's window position). Compiled and linked, read by a second reviewer, the inserted shader line compiled with two shader compilers on the PC; never run. Not converted: point sprites, shadow lookups addressed in texels (the log says so if the game has one) |

Read for this list: Samsung's Galaxy Performance SDK pages (developer.samsung.com/galaxy-performance:
`CustomParams.add(type, value, timeout)`, a performance control "automatically stops when the
timeout duration is reached"; what a level is in MHz is not said anywhere), Android's ADPF
pages (developer.android.com/games/optimize/adpf: thermal headroom, "apply changes
gradually", the hint session's power-efficiency preference), Android's refresh-rate page
(Android 15 gives a game 60 Hz unless it asks for more; the app asks for its frame cap),
RPCS3's pull request 12614 and forum threads on "Max SPURS Threads", Samsung's support pages
on Game Booster (the "Labs" performance switch is gone since One UI 7; per game there are
optimisation level, frame rate and resolution) and on pausing USB PD charging.

## Runs

| Date | Build | What was played | Heat | Load | Notes |
|---|---|---|---|---|---|
| 2026-12-06 | 0.6.41 + sound fix | SSX: menus, intro video, tutorial start, then frozen until 35 min; on USB, started hot | level 4, skin 47 C (read once over USB; no `[heat]` lines yet) | 22 fps mean (11 in the video); CPU 484% of a core, of which SPU 360 to 455%; GPU 34 ms a frame (67 in the first 5 min) | the log is from before `[heat]` existed |
| 2026-12-06 | 0.6.41 + sound fix, semaphore limit, `[heat]` | SSX from the start: tutorial (to 17 min), menu, a video, first course; 22 min; on USB; started at level 1, skin 40.6 C | level 4 from 0:15 to the end; skin 49.6 C at launch, then 46.7 to 48 C; chip 65.7 C at launch, then 53 to 55 C; cores held to 21%, GPU limit 222 MHz of 1300 | tutorial 28 fps, GPU 20 ms; menu 13 fps, GPU 72 to 81 ms; first course 4 to 5 fps, GPU 160 to 230 ms; CPU 517% of a core, of which SPU 335 to 430% | first run through the tutorial; sound 48 s behind after 1311 s; samples `2026-12-06-run12-all.csv` |
| 2026-12-06 | the same + `SPU_IDLE_STICKY=1` (polls 16, spin 40 us) | SSX from the start into the tutorial; 5 min; on USB; started at level 0, skin 36.8 C | level 1 at 0:11, 3 at 0:31, 4 at 0:41 and held; skin 50.3 C at its peak, then 47 C; chip 69.6 C, then 53 to 55 C; cores held to 21 to 34%, GPU limit 222 to 342 MHz | 26 fps mean, GPU 25 ms; CPU 365% of a core, of which SPU 191 to 226% | SPU threads slept 67% (17% before); as choppy as before to the player, the EA logo included; samples `2026-12-06-run13.csv` |
| 2026-12-06 | the same + saving (`cellSaveDataListAutoSave`), `[audio-feed]` | SSX from the start into the tutorial; 4 min; on USB; started at level 0, skin 36.3 C | level 2 at 0:11, 3 at 0:20, 4 at 0:21 and held; skin 49.1 C at its peak, then 47 C; chip 66.8 C at its peak; cores held to 21 to 47% after the first minute, GPU limit 222 to 282 MHz (282 already at 0:10) | 30 fps for the first 12 s, then 17 to 25; CPU 233 to 405% of a core, of which SPU 179 to 232% (first 95 s) | sound blocks the game delivered, of 188 a second: 73 while cool (2 to 10 s), 50 at 11 to 30 s, 23 after a minute; first saves written; only the first 95 s of the log were kept (the phone left USB before the pull); samples `2026-12-06-run14.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 4 min; not on USB (on battery); started at level 0, about 39.6 C | level 3 at 0:20, 4 at 0:50 and held; skin about 48.9 C at its peak (worked out from the headroom); cores held to 21 to 27%; 10.3 W from the battery in the first minute, then 4 to 6 W | 28 fps mean, GPU 21 ms; CPU 348% of a core, of which SPU 189 to 225% | off USB the phone got just as hot, so charging is not the cause; sound blocks the game delivered, of 188 a second: 62 at 2 to 10 s, 17 after two minutes; the save of the run before was loaded (`LOAD complete`, both folders); no samples (log only) |
| 2026-12-06 | the same + `[job-trace]`, `[sem-timed]`, the one-hot idle mode (in the build, off in this run) | SSX from the start to the tutorial's loading screen (start pressed); about a minute; on USB; started at level 0, skin 36.7 C | level 3 at 0:20, 4 at 0:32; skin 52.0 C at its peak, chip 73.9 C | 26 fps mean, GPU 20 ms; CPU 239 to 317% of a core, of which SPU 164 to 223% | `SPU_IDLE_STICKY=1`. Sound blocks, of 188 a second: 74 at 2 to 10 s, 50 to 58 after. One block took 13.8 ms; its 38 `spusubmix` jobs started some 330 us apart; samples `2026-12-06-run16.csv` |
| 2026-12-06 | the same | SSX left on the title screen (start not pressed); 2 min; on USB; started at level 1, skin 39.5 C | level 2 at 0:15 and no higher; skin 44.8 C at its peak, chip 58.2 C; cores at full clock for 40 s, held to 42 to 55% at 0:44 and to 21 to 28% from 1:04 | 30 fps (GPU 3 ms, a still picture); CPU 236 to 385% of a core, of which SPU 192 to 317% | `SPU_IDLE_ONE_HOT=1`, first run. Sound blocks: 144 at 2 to 10 s, 86 at 31 to 45 s, 50 after a minute. Jobs started 34 us apart (median), but four times in 36 ms nothing started for 1.7 to 2.1 ms. The kernel with the watch polled 300,000 times a second: 46% of the process's CPU samples. Not to be compared with the runs that went on to the tutorial; samples `2026-12-06-run17.csv` |
| 2026-12-06 | the same | SSX left on the title screen; 4 min; on USB; started at level 0, skin 38.6 C | level 2 at 0:14, back to 1 at 0:50; skin 44.1 C at its peak, chip 60.3 C; cores held to 37 to 49% at 0:23 and to 21 to 28% from 0:33 to the end, at level 1 | 30 fps (GPU 3 ms); CPU 238 to 365% of a core, of which SPU 193 to 295% | one-hot + `PS3_SEM_SHORT_US=250`. Sound blocks: 146 at 2 to 10 s (no gain from the shorter timer), 42 from 31 s on, when the cores had been cut half a minute sooner than in the run before. In the 63 ms traced, nothing started for 2.0 to 2.1 ms sixteen times: 59% of that time; samples `2026-12-06-run18.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 1.6 min; on USB; started 26 s after the run before, at level 1, about 42 C | level 2 at 0:20, 4 at 0:35; about 51 C at its peak (worked out from the headroom); cores held to 27 to 34% at 1:36 | 26 fps mean, GPU 23 ms; CPU 312 to 457% of a core, of which SPU 202 to 299% | one-hot + `PS3_SEM_SHORT_US=250`. Sound blocks: 93 at 2 to 10 s, 45 at 11 to 20 s, 110 at 31 to 42 s, 37 after a minute. The player found it smoother and less hot than before, and the sound still choppy; the log shows level 4 as soon as in the other runs; no samples (log only) |
| 2026-12-06 | the same + one-hot: short first sleep, linger, paced watch | SSX from the start into the tutorial; 2.5 min; on USB; started warm, 20 s after a 13 s start, at level 2, about 42 C, big cores already held to 86% | level 4 at 0:20; skin 50.5 C at its peak, chip 65.1 C; cores held to 56 to 76% at 0:20, 42 to 55% at 0:35, 32 to 43% at 1:05, 21 to 28% at 2:05 | 27 fps mean, GPU 24 ms; CPU 346 to 491% of a core, of which SPU 279 to 385% | `SPU_IDLE_ONE_HOT=1` with a first sleep of 100 us and a 300 us linger. Sound blocks, of 188 a second: all 188 from 7 to 14 s (the first run with whole sound; the player: the EA video smooth, the sound "almost correct"), 133 to 150 at 17 to 20 s, 79 to 118 at 21 to 32 s, 25 after a minute. No 2 ms stalls left; the idle polling still about a third of the CPU samples; samples `2026-12-06-run21.csv` |
| 2026-12-06 | the same + timer slack 1 us, `[spu-hot]` sleep lengths and gap time | SSX from the start into the tutorial; 2.4 min; on USB; started at level 0, skin 40.2 C | level 3 at 0:17, 4 at 0:27; skin 51.9 C at its peak, chip 70.8 C; cores at full clock at 0:05, held to 79 to 88% at 0:20, 47 to 61% at 1:05, 24 to 31% at 1:35 | 26 fps mean, GPU 26 ms; CPU 266 to 325% of a core, of which SPU about 190% | one-hot with nobody spinning (`SPU_IDLE_HOT_LINGER_US=0`, `SPU_IDLE_HOT_SPIN_US=0`, `SPU_IDLE_HOT_PACE_US=50`). Sound blocks, of 188 a second: 164 at 2 to 10 s (137 to 188), 142 at 11 to 20 s, 105 at 21 to 30 s, 64 at 31 to 45 s, 40 after a minute (25 in the run before). A pause of 50 us took 62 to 105 us, a first sleep of 100 us took 113 to 157 us; 8 to 16% of the time went in 250 to 700 us gaps between job starts. The SPU threads slept 73% of the time; the idle polling is still about 45% of their samples; samples `2026-12-06-run22.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 4.2 min; on USB; started at level 0, chip 33.3 C, skin sensor 33.2 C | level 2 at 0:20, 4 at 0:35; skin 49.9 C at its peak, chip 69.5 C; cores at full clock at 0:20, held to 77 to 91% at 0:35 and 0:50, 42 to 55% at 1:05, 21 to 28% at 1:20, then 32 to 55% to 2:35 | 28 fps mean; CPU 245 to 364% of a core, of which SPU 168 to 212% | heat test 1: nobody spinning + `CELLNATIVE_ADPF=0` (no performance-hint session). Sound blocks, of 188 a second: 169 at 2 to 10 s, 146 at 11 to 20 s, 119 at 21 to 30 s, 117 at 31 to 45 s, 66 at 46 to 60 s, 29 at 61 to 90 s, 49 at 91 to 120 s. Not told apart from the run before by more than the 3 to 4 C cooler start; samples `2026-12-06-run23.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 2.1 min; on USB; started at level 0, chip 37.3 C, skin sensor 35.7 C | level 2 at 0:20, 4 at 0:35; skin 48.5 C at its peak, chip 67.5 C; cores held to 66 to 88% at 0:05, 32 to 43% at 0:20, 66 to 88% at 0:35 and 0:50, 32 to 43% at 1:05 and 1:20, 37 to 55% at 1:35 and 1:50 | 28 fps mean, GPU 20 ms; CPU 280 to 346% of a core, of which SPU 192 to 210% | heat test 2: nobody spinning, the phone's game mode for the app set to standard (`cmd game mode standard`; performance again afterwards). Sound blocks, of 188 a second: 174 at 2 to 10 s, 109 at 11 to 20 s, 131 at 21 to 30 s, 99 at 31 to 45 s, 51 at 46 to 60 s, 36 at 61 to 90 s, 38 at 91 to 120 s; samples `2026-12-06-run24.csv` |
| 2026-12-06 | the same + `CELLNATIVE_CORES`, `CELLNATIVE_SUSTAINED` in the app (built 09:26) | SSX from the start into the tutorial; 2.5 min; on USB; started at level 0, chip 31.9 C, skin sensor 33.1 C | level 1 at 0:20, 2 at 0:34, 3 at 0:44, 4 at 0:50; skin 48.6 C at its peak, chip 68.3 C; cores at full clock at 0:20, held to 66 to 88% at 0:35, 94 to 100% at 0:50, 66 to 88% at 1:05, 56 to 76% at 1:20, 47 to 61% from 1:35 to 2:05 | 28 fps mean, GPU 21 ms; CPU 264 to 305% of a core, of which SPU 169 to 187% | heat test 4: nobody spinning + `CELLNATIVE_CORES=0-5` (the game's threads off cores 6 and 7; checked in `/proc` while it ran). Sound blocks, of 188 a second: 157 at 2 to 10 s, 137 at 11 to 20 s, 111 at 21 to 30 s, 56 at 31 to 45 s, 60 at 46 to 60 s, 54 at 61 to 90 s, 40 at 91 to 120 s; samples `2026-12-06-run25.csv` |
| 2026-12-06 | the same + `CELLNATIVE_CLOCK_CAP`, `CELLNATIVE_CORES_SPU` in the app (built 09:40; neither set) | SSX from the start into the tutorial; 3.2 min; on USB; started at level 0, chip 32.9 C, skin sensor 33.3 C | level 1 at 0:35, 2 at 0:49, 3 at 1:09, 4 at 1:19; skin 50.1 C at its peak, chip 69.7 C; cores at full clock or held to 66 to 88% until 1:35, 47 to 61% at 1:50, 27 to 34% at 2:05, 21 to 28% from 2:20 | 29 fps mean, GPU 20 ms; CPU 126 to 168% of a core in the first minute, of which SPU 78 to 96%; 235 to 256% in the tutorial, of which SPU 126 to 130% | heat test 5: nobody spinning with `SPU_IDLE_POLLS=4` (a kernel looks 4 times, not 16, before it sleeps again, and counts as idle after 4 unchanged reads). Sound blocks, of 188 a second: 52 at 2 to 10 s, 47 at 11 to 20 s, 51 at 21 to 30 s, 46 at 31 to 45 s, 35 at 46 to 60 s, 31 at 61 to 90 s, 25 at 91 to 120 s. Gaps between job starts at 5 to 20 s: 716 a second of 250 to 700 us (298 ms in each second) and 191 of 700 us and more (309 ms), against 492 (186 ms) and 74 (100 ms); samples `2026-12-06-run26.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 3.3 min; on USB; started at level 0, chip 35.3 C, skin sensor 35.4 C | level 1 at 0:11, 2 at 0:20, 3 and 4 at 0:31; skin 50.6 C at its peak, chip 68.9 C; cores at full clock at 0:20, held to 56 to 76% at 0:35, 77 to 91% at 0:50, 56 to 88% from 1:05 to 1:50, 47 to 61% at 2:05, 21 to 28% at 2:20 | 22 fps mean (18 in the tutorial), GPU 42 ms; CPU 252 to 346% of a core, of which SPU 170 to 233% | the baseline a second time: `CELLNATIVE_CLOCK_CAP=40` was set and refused by the phone (`not applied: Operation not permitted`), so nothing differed from the "nobody spinning" run. Sound blocks, of 188 a second: 171 at 2 to 10 s, 148 at 11 to 20 s, 112 at 21 to 30 s, 104 at 31 to 45 s, 59 at 46 to 60 s, 69 at 61 to 90 s, 51 at 91 to 120 s. CPU samples: the job kernels' table scan (`spu_func_0003F8F8`, `spu_func_0003F930`) 13 to 23%, `spu_idle_after_cmd` 8 to 14%, the SPU interpreter (`spu_step`, `spu_interp_run_until`) 4 to 8% and 20% for one 10 s stretch; samples `2026-12-06-run27.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 2.8 min; on USB; started at level 0, chip 40.1 C, skin sensor 38.4 C (the phone's settings had just been used) | level 1 and 2 at 0:16, 3 at 0:26, 4 at 0:35; skin 49.2 C at its peak, chip 66.7 C; cores held to 56 to 76% at 0:20, 47 to 61% at 0:35 and 0:50, 66 to 88% at 1:05, 24 to 43% from 1:20 to 1:50 | 27 fps mean, GPU 25 ms; CPU 270 to 372% of a core, of which SPU 189 to 259% | heat test 10, first part: the baseline with Link to Windows switched off in the phone's settings (its processes stayed, at 7% of a core). Sound blocks, of 188 a second: 165 at 2 to 10 s, 148 at 11 to 20 s, 145 at 21 to 30 s, 108 at 31 to 45 s, 58 at 46 to 60 s, 47 at 61 to 90 s, 38 at 91 to 120 s; samples `2026-12-06-run28.csv` |
| 2026-12-06 | the same, converted with `CELLNATIVE_SPU_MERGE=1` (built 10:16) | SSX from the start into the tutorial; 2.0 min; on USB; started at level 0, chip 37.4 C, skin sensor 36.8 C | level 0 at 0:20, level 1 and 2 at 0:29, 3 at 1:00, 4 at 1:05; skin 49.2 C at its peak, chip 67.2 C; cores at full clock from 0:20 to 0:50 (held to 47 to 61% at 0:05), 77 to 91% at 1:05, 56 to 76% at 1:20, 24 to 31% at 1:35 | 29 fps mean, GPU 20 ms; CPU 212 to 321% of a core, of which SPU 131 to 184% | heat test 7, first part: baseline settings, the job kernel's chunks merged. Sound blocks, of 188 a second: 143 at 2 to 10 s, 136 at 11 to 20 s, 115 at 21 to 30 s, 57 at 31 to 45 s, 73 at 46 to 60 s, 54 at 61 to 90 s, 48 at 91 to 120 s; samples `2026-12-06-run29.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 3.7 min; on USB; started at level 0, chip 29.8 C, skin sensor 30.8 C | level 1 at 0:33, 2 at 0:35, 3 at 1:03, 4 at 1:13; skin 50.2 C at its peak, chip 68.3 C; cores at full clock at 0:05, 0:20, 0:50 and 1:20, held to 66 to 91% at 1:35 and 1:50, 37 to 49% at 2:05, 47 to 76% from 2:20 | 20 fps (the cap), GPU 26 ms; CPU 212 to 255% of a core, of which SPU 137 to 183% | heat test 9, the cap alone: baseline settings and `PS3RECOMP_FPS_CAP=20`. Sound blocks, of 188 a second: 150 at 2 to 10 s, 127 at 11 to 20 s, 135 at 21 to 30 s, 144 at 31 to 45 s, 82 at 46 to 60 s, 78 at 61 to 90 s, 73 at 91 to 120 s. The skin sensor rose 15 C in the first minute (31.8 to 46.7 C); samples `2026-12-06-run30.csv` |
| 2026-12-06 | the same | SSX through the logo videos; 1.2 min; on USB; started at level 0, chip 34.7 C, skin sensor 34.8 C | level 2 at 0:17, 1 from 0:35; skin 41.5 C at its peak, chip 51.8 C; cores held to 86 to 97% at 0:05, 66 to 88% at 0:20, 47 to 61% at 0:35, 56 to 76% at 0:50 | 30 fps, GPU 12 ms; CPU 191 to 223% of a core, of which SPU 125 to 148% | a diagnostic, not a heat test: baseline settings and `SPU_INTERP_STATS=10`. The interpreter ran 9.3 million instructions a second in the first 10 s and 2.0 to 3.0 million after; see "Why the SPU interpreter runs at all". Sound blocks, of 188 a second: 152 at 2 to 10 s, 95 at 11 to 20 s, 98 at 21 to 30 s; samples `2026-12-06-run31.csv` |
| 2026-12-06 | the same | SSX from the start into the tutorial; 3.5 min; on USB; started at level 0, chip 30.5 C, skin sensor 30.3 C | level 2 at 0:04, 3 at 0:20, 4 at 0:34 and held; skin 50.4 C at its peak, chip 69.5 C; cores at full clock at 0:05 and 0:20, held to 86 to 97% at 0:35, 66 to 88% at 0:50, 47 to 61% at 1:05, 42 to 55% from 1:20, 37 to 49% at 2:05 | 29 fps, GPU 19 ms; CPU 224 to 337% of a core, of which SPU 138 to 184% | the phone's "Light" performance profile (`sem_low_heat_mode` 1, put back to 0 after the run), baseline settings: the levels came at a skin sensor about 8 C lower, the clocks were not limited in the game. Sound blocks, of 188 a second: 140 at 2 to 10 s, 124 at 11 to 20 s, 108 at 21 to 30 s, 70 at 31 to 45 s, 63 at 46 to 60 s, 47 at 61 to 90 s, 35 at 91 to 120 s; samples `2026-12-06-run32.csv` |
| 2026-12-06 | the same + gap functions in the job programs (built 11:33) | SSX from the start into the tutorial; 2.9 min; on USB; started at level 0, chip 31.6 C, skin sensor 32.2 C | level 1 at 0:31, 2 at 0:41, 3 at 0:50, 4 at 1:01; skin 49.5 C at its peak, chip 68.5 C; cores at full clock to 0:50, held to 66 to 88% at 1:05, 37 to 49% at 1:20, 21 to 28% at 1:35 and 1:50, 47 to 77% from 2:05 | 29 fps, GPU 21 ms; CPU 227 to 337% of a core, of which SPU 143 to 204% | baseline settings and `SPU_INTERP_STATS=10`. `spusubmix` no longer in the interpreter's list; the interpreter ran 3.5 to 11.4 million instructions a second all the same, because three programs had fallen out of the runtime's entry table and the other sound programs' main routines are still interpreted (see `CLAUDE.md`). The player: "still choppy and can barely understand the announcer". Sound blocks, of 188 a second: 143 at 2 to 10 s, 115 at 11 to 20 s, 104 at 21 to 30 s, 67 at 31 to 45 s, 53 at 46 to 60 s, 38 at 61 to 90 s, 31 at 91 to 120 s; samples `2026-12-06-run33.csv` |
| 2026-12-06 | the same + the larger entry table, `[spu-drain]`, `[interp-trace]`, the clock-limit switch in the app (built 11:50) | SSX from the start; 1.7 min; on USB; started at level 0, chip about 32 C, skin sensor 32.7 C | level 1 at 0:20, 2 at 0:25, back to 0 from 1:00 to 1:20 (40 s in which the phone drew less than the cable gave), 2 again at 1:30; skin 44.4 C at its peak, chip 60.6 C | not known: the game was started again before the log was pulled, and the phone left USB at 1:50 | settings: baseline, `SPU_INTERP_STATS=10`, `SPU_INTERP_TRACE=spugain`, `CELLNATIVE_SPERF_PROBE=1`. The GPU's limit read 222 MHz in every sample from 0:05 to 1:15, which no run before shows; whether that was the probe is not known. Samples `2026-12-06-run34.csv` |
| 2026-12-06 | the same | SSX from the start, logos and menus; 55 s; not on USB (on battery); started at level 0 | level 2 at 0:35; headroom 0.97 at 0:50 (skin about 44 C); cores held to 80% and 61% at 0:05, at full clock at 0:20 and 0:50; from the battery 11.4 W at 0:05, 7.1 W at 0:20, 3.2 W at 0:35, 15.6 W at 0:50 | 30 fps; CPU 197 to 257% of a core | the same settings. `[spu-module] 354 job programs registered with 50441 entries`; 410,000 to 810,000 calls in 10 s lost their host frames (`[spu-drain]`), which is the translator's return-address bug (see "Besides the ten"); no `[clock-limit]` line. Sound blocks, of 188 a second: 99 to 188 in the first 10 s, then 91 to 126 |
| 2026-12-06 | the translator's return-address fix (all 354 programs translated again); the app's own lines in the game log | SSX from the start into the tutorial; 5:50; on battery; the phone came out of a freezer for the start (battery 18 C) and went back in at about 1:30 (battery 8 C at the end) | level 2 from 0:05 to 1:50, level 0 from 2:05, headroom down to 0.24. At level 0 the cores were still held: 76 to 100% (cores 0-5) and 56 to 100% (6-7) until 4:00, then 61/47%, 49/37% and at 5:45 34/27% as the battery went under 11 C. From the battery 3.5 to 14.9 W | 30 fps in the tutorial; CPU 261 to 310% of a core | settings: baseline, `SPU_INTERP_STATS=10`, `SPU_INTERP_TRACE=spugain`, `CELLNATIVE_SPERF_PROBE=1`. Lost calls 22,000 to 88,000 in 10 s against 331,000 to 810,000; interpreter 1.1 to 3.4 M instructions a second. Sound blocks of 188: 143 to 152 in the first 30 s (about 110 before), 80 to 100 in the tutorial whether the clock was at 76% or 100%, 31 at the end. The probe: see "Besides the ten". No fault |
| 2026-12-06 | the same + `SPU_IDLE_HOT_LINGER_LAST`, the post-to-running time in `[sem-timed]` | SSX from the start into the tutorial; 2:50; on USB; started cool after the freezer run (skin 29.5 C, chip 29 C) | level 1 at 0:32, 2 at 0:37, 3 at 0:57, 4 at 2:20; skin 29.5 C to a peak of 50.4 C, chip up to 68 C; cores at full clock until 0:35, then held to 76 to 100% (0-5) and 56 to 100% (6-7), 37% at the lowest in the last minute | 29 to 30 fps in the tutorial; CPU 223 to 298% of a core (mean 272%; SPU threads 146 to 164%); GPU 21 to 22 ms a frame | settings: baseline with `SPU_IDLE_HOT_LINGER_US=400`, `SPU_IDLE_HOT_LINGER_LAST=1`, `SPU_INTERP_STATS=10`. Sound blocks of 188: 128 to 156 in the first 40 s, 57 to 96 in the tutorial: no gain. A PPU job thread runs 14 to 32 us after its semaphore is posted. Cores 0-5: busy 45 to 67%, dozing the rest in 27,000 to 45,000 stops a second, deeper idle 0 to 3%; cores 6-7: deeper idle 36 to 83%. The player: sound still choppy, gameplay getting smoother. No fault |
| 2026-12-06 | the same + the hand-over records in `PS3_FTRACE` | SSX from the start to the first menus; 1:35; on USB; started warm (skin 36.7 C by the sampler, 42 C by the thermal service) | level 1 at 0:14, 2 at 0:19, 4 at 0:29 to 0:35; skin peak 47.8 C, chip 66.8 C; cores held to 37% at the lowest | 27 fps mean (the logos at 30, a video at 21); CPU 197 to 278% of a core (SPU threads 110 to 203%); GPU 17 ms a frame | settings: as the run before, with `PS3_FTRACE=12:1:...`, `PS3_FTRACE_MIN_US=0`. Sound blocks of 188: 101 to 169 in the first 30 s, as before. The timeline (1 s from 12 s, 101,604 records): see "What is known about the causes". No fault |
| 2026-12-06 | the same + `SPU_IDLE_HOT_NEWS` as first written, with every SPU a group of its own (built 20:10) | SSX from the start into the tutorial; 3:10; on USB; started warm (skin 36.7 C, headroom 0.75) | level 1 at 0:13, 2 and 3 at 0:18, 4 at 0:28; skin peak 50.9 C, chip 70.5 C; cores held to 21% at the lowest | 23 fps mean; CPU 316 to 454% of a core (mean 436%; SPU threads 242 to 316%); GPU 36 ms a frame | settings: the pace-round ones plus `SPU_IDLE_HOT_NEWS=1`. Sound blocks of 188: 132 to 188 in the first 40 s (all 188 in 17 of those seconds), 86 to 188 until 1:20, 23 to 79 in the tutorial at level 4. The timeline (1 s from 12 s, 391,300 records): 19,125 job starts against 12,673; a round trip 78 us at the median, 91 at 75%, 131 at 90% (91, 168 and 465 before); a job left to an SPU that was looking started 26 us later. A fault of the mode made it cost more CPU, not less: each SPU has a stop flag of its own, the flag was part of a group's key, so every kernel was a group and every queued job went to all six. 227,000 fetches of the 8 KB job table a second (12 for each job start, the scan 10 to 12% of all CPU samples), and the wake calls in the PPU job threads 10 to 13%. Fixed in the next build (a group is the job count and the two lists). No fault in the game |
| 2026-12-07 | `SPU_IDLE_HOT_NEWS` with the one-group fix (convert31, built 2026-12-06 20:32) | SSX from the start into the tutorial; about 3 min; on USB | level 4 at 0:35 | CPU 282 to 478% of a core (mean 419%) | settings: news (`BLUS30849.settings.M1-news.txt`). All six kernels in group 0; gaps of 250 to 700 us between job starts 225 to 548 in 5 s (3,581 before news). Sound blocks of 188: all 188 in 28 of the first 38 s, 48 to 146 at 40 to 90 s, 28 to 92 after. `more wakes` 245,532, `passed on` 748,611: most news went to a kernel that was already looking. The player: "much smoother and was better but started stuttering", "sound was better but started stuttering as the phone got hotter". Run `2026-12-07-run39a` |
| 2026-12-07 | pack A: fixes f and g of news, `PS3RECOMP_RSX_SCALE` (built 2026-12-06 23:52) | SSX from the start into the tutorial; 2 min; on USB; started at chip 39.0 C, skin sensor 36.7 C | level 1 at 0:11, 2 at 0:16, 3 at 0:26, 4 at 0:31; skin peak 49.5 C | 13 to 31 fps (mean 25); GPU busiest quarter 45 to 71 ms a frame; CPU 259 to 492% of a core (mean 400%), SPU threads mean 257% | morning test 1, news settings. Sound blocks of 188: all 188 in 26 of the first 35 s, 56 to 188 at 40 to 90 s, 25 to 90 after. `more wakes` 283,695, `passed on` 804,521: fixes f and g changed little. Samples `2026-12-07-run39.csv` |
| 2026-12-07 | the same | the same; started at chip 33.3 C, skin sensor 32.4 C | level 1 at 0:20, 2 at 0:30, 3 at 0:35, 4 at 1:00; skin peak 49.8 C; cores held to 61/47% at 1:20, 55/42% at 2:00 | 22 to 31 fps (mean 29); GPU busiest quarter 25 to 30 ms a frame; CPU 244 to 469% (mean 390%), SPU threads mean 237% | morning test 2, news + `PS3RECOMP_RSX_SCALE=75` (log: `targets held at 75%`, passes into 840x438, no shader error). The GPU time a frame fell by about half; the sound did not get better (all 188 in 22 of 32 s, 11 to 115 at 40 to 90 s, 21 to 77 after). The player: "looks the same still stuttering, sound is still choppy". Started 4 C cooler than test 1, so the later level 4 says little. Samples `2026-12-07-run40.csv` |
| 2026-12-07 | the same | the same; started at chip 35.4 C, skin sensor 36.4 C | level 1 at 0:22, 2 at 0:27, 3 at 0:37, 4 at 0:47; skin peak 49.2 C; cores held to 80/61% at 0:35, 61/47% at 1:20, 49/37% at 2:05 (as in test 1) | 14 to 31 fps (mean 27); GPU busiest quarter 38 to 60 ms; CPU 272 to 458% (mean 400%), SPU threads mean 250% | morning test 3, news + `CELLNATIVE_SPERF_CPU_MAX=2` (Samsung's performance service; accepted, cores 0-5 limited to 2745 of 3628 MHz and 6-7 to 2668 of 4742 a second later). Sound blocks of 188: all 188 in 26 of 38 s, 9 to 188 at 40 to 90 s (all 188 in 5 s; none in tests 1 and 2), 32 to 78 after. The GPU's limit read 222 MHz once the service was connected, but frame rate and GPU times were as in test 1, so it was not a real limit. The player: "smoother less choppy", the first change that felt better. Once hot, the phone held the cores as low as in test 1. One run. Samples `2026-12-07-run41.csv` |
| 2026-12-07 | pack A (built 2026-12-06 23:52) | SSX from the start into the tutorial; 2 min; on USB; started at chip 35.7 C, skin sensor 36.3 C | level 1 at 0:11, 2 at 0:16, 3 at 0:31, 4 at 0:35; skin peak 49.2 C | 18 to 31 fps (mean 27); GPU busiest quarter 34 to 47 ms a frame; CPU 269 to 494% (mean 393%), SPU threads mean 251% | morning test 4, news + `PS3RECOMP_RSX_SCALE=75` + `CELLNATIVE_SPERF_CPU_MAX=2` (cores 0-5 limited to 2899 MHz). Sound blocks of 188: all 188 in 8 of the first 38 s, 23 to 173 at 40 to 90 s, 18 to 76 after: no better than test 3, from a start 1 C warmer. Samples `2026-12-07-run42.csv` |
| 2026-12-07 | pack E: pack C + `[runq]` + the hand-off short-circuit (off), built 16:52 | SSX from the start into the tutorial; 3:40; on USB; started warm, at chip 43.8 C, skin sensor 38.5 C (not a cool start) | level 1 at 0:02, 2 at 0:12, 3 at 0:20, 4 at 0:27; skin peak 50.4 C; cores 0-5 held to 88% at 0:35, 55 to 61% at 1:05 to 1:56, 28 to 49% in the tutorial (2:05 on) | 8 to 31 fps (mean 21); GPU busiest quarter 58 to 95 ms a frame; CPU mean 385% | the one test (CLAUDE.md "One conclusion"): test 1's settings (news), first run with `[runq]`. Sound blocks of 188: all 188 in 40 of the first 48 s, 129 to 182 in the menus to 1:56, 24 to 76 in the tutorial. The timeline's 75 s window fell in the menus, not the 3D scene. Run-queue wait in the result in CLAUDE.md. Samples `2026-12-07-run44.csv` |
| 2026-12-07 | pack E (as run44) | SSX from the start straight into the tutorial (from 0:39); 3:55; on USB; started at chip 36.7 C, skin sensor 33.8 C | level 1 at 0:17, 2 at 0:27, 3 at 0:32, 4 at 0:47; skin peak 50.4 C; cores 0-5 held to 97% to 0:58, 34% at 1:35, 61% at 2:20, 28% at 3:05 | 17 to 31 fps (mean 29; the tutorial 30 at every clock); GPU busiest quarter 22 to 45 ms a frame; CPU mean 366% | test 2 of `docs/next-tests.md`: `CELLNATIVE_CORES_SPU=0-3` + `CELLNATIVE_CORES=4-7` (log: SPU threads on 0-3, the rest on 4-7). Sound blocks of 188: all 188 in most of the first 30 s, then 27 to 103 in the tutorial, as before. The picture in the tutorial: 29.9 pictures a second on the screen, 92% held exactly 8 refreshes (run44: 22.6, 24%). Result in CLAUDE.md. Samples `2026-12-07-run45.csv` |
| 2026-12-07 | pack E (as run44) | SSX from the start straight into the tutorial; 4:40; on USB; started at chip 30.4 C, skin sensor 33.1 C | level 1 and 2 at 0:29, 3 at 0:44, 4 at 1:04; skin peak 50.5 C, 43.9 C at the end; cores 0-5 held to 91% at 1:05, 43 to 76% after, never below 43% | 19 to 31 fps (mean 29; the tutorial 30 at every clock); GPU busiest quarter 21 to 48 ms a frame; CPU mean 362% | test 2 repeated (`CELLNATIVE_CORES_SPU=0-3` + `CELLNATIVE_CORES=4-7`). Sound blocks of 188: whole in most of the first 42 s, 35 to 118 in the tutorial. The tutorial on the screen: 29.7 pictures a second, 76% held exactly 8 refreshes. The player: "sound was good at first then started getting choppier. gameplay is much smoother", "phone feels cooler". Samples `2026-12-07-run46.csv` |
| 2026-12-07 | pack E (as run44) | SSX from the start straight into the tutorial; 3:15; on USB; started at chip 35.7 C, skin sensor 31.5 C | level 1 at 0:30, 2 at 0:35, 3 at 1:05, 4 at 1:20; skin peak 49.4 C, 43.4 C at the end; cores 0-5 lowest 31% | 16 to 31 fps (mean 28; the tutorial 29.6 to 30 at each clock); GPU busiest quarter 25 to 56 ms a frame; CPU mean 361% | the core split + `SPU_HANDOFF_SHORT=1`. The short-circuit did nothing (0 events done in every 10 s: all "another kind of node"). Sound blocks of 188: whole in most of the first 34 s, 26 to 126 in the tutorial, and two stretches with no sound at all (1:30 to 2:00, 2:28 to 2:49), not seen in run45/46. Pictures on screen 28.1 a second, 67% held exactly 8 refreshes. The player: the sound stopped, then "its not choppy anymore"; "phone feels cooler than the other runs". Samples `2026-12-07-run47.csv` |
| 2026-12-07 | pack F (pack E + a log line, same code without `SPU_HANDOFF_SHORT`) | SSX from the start straight into the tutorial; 4:40; on USB; started at chip 35.5 C, skin sensor 33.1 C (as run46) | level 1 at 0:20, 2 at 0:25, 3 at 0:40, 4 at 0:55; skin peak 50.6 C, 43.2 C at the end | 29.8 to 30 fps in the tutorial at every clock; GPU busiest quarter 21 to 49 ms a frame; CPU mean 298% | the heat test: SPU kernels on cores 0-1 (`CELLNATIVE_CORES_SPU=0-1`, `CELLNATIVE_CORES=4-7`), cores 2-3 with no game thread. Cores 0-5 in their deeper idle state 0.0 to 0.2% of the time while the game ran (before it, 60%). SPU threads waited 425 to 445 ms a second each for a core. Sound blocks of 188: whole in 12 of the first 30 s, median 50 a second from 1:00 (run45 76, run46 65). The player: "felt hotter then cooled off". Samples `2026-12-07-run48.csv` |
| 2026-12-07 | pack F | SSX from the start into the tutorial (from 1:25); 4:40; on USB; started at chip 33.4 C, skin sensor 33.6 C | level 1 at 1:05, 2 at 1:12, 3 at 1:17, level 4 NEVER; skin peak 46.1 C; but cores 0-5 held to 31% at 0:50 at level 0, and 28 to 61% after | 28 fps mean; 27.9 to 30 fps median in the tutorial at most clock levels, 18.9 at 61% (15 lines); pictures on screen 28.0 a second, 62% held exactly 8 refreshes | the core split + `SPU_HANDOFF_SHORT=1` (pack F names the node kinds). The sound's nodes: descriptor 0x01A358F0 -> func_0082C028 (a semaphore post), nearly all. No silent stretch in the tutorial (run47 had two). Sound blocks of 188: 21 to 96 a second in the tutorial. Per-core samples: cores 0-5 in their deeper idle state 0.0 to 0.7% each, cores 6-7 2 to 68%. Samples `2026-12-07-run49.csv` |
| 2026-12-07 | pack G (the core split as default; run with run48's explicit settings) | SSX from the start into the tutorial; 4:30; on USB; started at chip 35.5 C, skin sensor 37.3 C | level 1 at 0:05, 2 at 0:10, 3 at 0:45, level 4 never; skin peak 45.7 C | 27 fps mean; CPU mean 312% | the heat reading: SPU kernels on cores 0-1, the rest on 4-7, per-core idle columns and `idle_sampler.sh`. Deep idle per core: 0-1 0.0%, 2-3 1.2%, 4-5 0.0%, 6 13.8%, 7 31.6%; the deep state of cores 2-3 was entered 5 to 6 times a second and refused 0 times. Result in CLAUDE.md. Samples `2026-12-07-run50.csv` |
| 2026-12-07 | pack G (the core split as default) | SSX from the start into the tutorial; 4:40; on USB; started at chip 33.4 C, skin sensor 33.6 C | level 1 at 0:33, 2 at 0:53, level 3 and 4 never; skin peak 43.2 C (the day's lowest); but cores 0-5 held to 28% and 6-7 to 21% from 1:05 to the end | tutorial median 26.4 fps (lowest tenth 23.9), 26.2 pictures a second on screen, 55% held exactly 8 refreshes; CPU mean 397% | the core split + `CELLNATIVE_SPERF_CPU_MAX=2` (the service accepted it: 2899 and 2880 MHz). Sound blocks of 188: whole in 10 of the first 30 s, median 34 a second from 1:00 (run45 76, run46 65). The phone stayed cool by running slow. Samples `2026-12-07-run51.csv` |
| 2026-12-07 | pack H (the faster job-table scan) | SSX from the start; 2:13; on USB; started at chip 37.6 C, skin sensor 35.5 C | level 4 at 0:50; skin peak 49.2 C | mean 26 fps; CPU mean 332% | plain settings (the core split by default). The scan's function 6.0% of samples against 8.0%; no fault. Samples `2026-12-07-run52.csv` |
| 2026-12-07 | pack H (the present thread) | SSX from the start into the tutorial; 2:50; on USB; started at chip 29.2 C, skin sensor 29.3 C | level 4 at 1:40; skin peak 50.5 C | 30 shown a second, up to 94 made; 53% held exactly 8 refreshes; CPU mean 362% | plain settings + `PS3RECOMP_RSX_PRESENT_THREAD=1`: 47% of frames made were dropped. Samples `2026-12-07-run54.csv` |
| 2026-12-07 | pack I (the flip pacer) | SSX from the start into the tutorial; 15 min; on USB; started at skin 30.8 C | level 3 at 2:23, level 4 never; skin peak 46.6 C | 88% of pictures held exactly 8 refreshes; 26 to 30 flips a second; CPU mean 401% | `PS3RECOMP_RSX_PRESENT_THREAD=1`, `PS3RECOMP_FLIP_PACE=30`, `PS3RECOMP_RSX_SCALE=75`: no pairs; slow motion once hot. Samples `2026-12-07-run55.csv` |
| 2026-12-08 | pack I, game mode performance | SSX from a save onto the first course (the Rockies); 3:20; on USB; started at skin 30.8 C | level 4 at about 2:05; skin peak 48.4 C, chip 69 C | 8 to 9 flips a second on the first course; sound 58 to 103 blocks | run55's settings; Samsung's game service had put the mode back to battery at the launch, set to performance again at 1:10: cores 28 to 97% at once, then held to 49 to 55%. Samples `2026-12-08-run56.csv` |
| 2026-12-08 | pack J (colour target table 256), N9 settings, game mode battery | SSX from the save onto the first course; about 4 min; on USB; started warm at skin 41.2 C, chip 47 C after the install | level 3 and 4 at 0:35; skin peak 47.7 C; cores 0-5 held to 34 to 43% | 6 to 9 flips a second on the course, as run56; CPU mean 375%; the player: "still choppy, looks the same" |
| 2026-12-08 | pack J, N9 without the present thread (N10), a FAN blowing on the phone, battery mode | SSX from the save onto the first course; about 4:50; on USB; cool start, skin 33.7 C | level 3 at 1:34, level 4 never; skin peak 46.5 C, 38.5 C at the end; cores 0-5 held to 76 to 91% | course 10 to 15 fps (mean 13.2), GPU 50 ms a frame; CPU mean 333%; the player: "smoother", "slightly smoother". Not comparable for heat with the runs without the fan |
| 2026-12-08 | pack J, N10 + `VK_DRAW_BATCH_MAX=1024` (N11), the fan as run58, battery mode | SSX from the save onto the first course; about 4 min; on USB; cool start, skin 29.1 C | level 3 at 1:45, level 4 never; skin peak 46.7 C, 36.0 C at the end | course 15.6 fps on average (run58 14.0), 66 ms a frame (74), GPU 52 ms a frame; CPU mean 353%; the player: "smoother at first" |
| 2026-12-08 | pack K (framebuffers kept past a target release), N11, the fan, battery mode | SSX from the save onto the first course; about 4:30; on USB; cool start, skin 33.7 C | level 3 at 1:17; skin peak 46.9 C, 35.9 C at the end; cores 0-5 held to 49 to 91% | course 16.9 fps on average (run59 15.6, run58 14.0), 60 ms a frame, GPU 48 ms a frame; CPU mean 352% |
| 2026-12-08 | pack L (room-only flushes without a wait), N11, the fan, battery mode | SSX from the save onto the first course; about 4 min; on USB; cool start, skin 24.6 C | level 3 at 1:32; skin peak 46.0 C, 37.2 C at the end | course 18.5 fps on average (run60 16.9), 55 ms a frame, GPU 44 ms a frame; a frame over 100 ms in 50% of the seconds (74%); CPU mean 373%; the player: "still studdering" |
| 2026-12-08 | pack O, N11 + the flat pixel program in 20 s windows (run68), the fan, battery mode | SSX from the save onto the first course, the owner playing; about 8 min; on USB; cool start, chip 26.9 C, skin 25.5 C | not recorded in a row (heat CSV kept) | course GPU 40.1 ms a frame in normal windows, 10.7 in flat ones; 20 to 22 fps normal, 25 to 29.5 flat |
| 2026-12-08 | pack P, N11b + plain registers in 20 s windows (run70), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4:30; on USB; cool start, chip 27.6 C, skin 26.5 C | level 1 at 1:27, level 2 at 1:35; skin peak 43.3 C, 35.4 C at the end | course GPU 41.9 ms a frame in normal windows, 13.8 in plain ones; 19.3 fps normal, 26.3 plain; CPU mean 367%; no fault |
| 2026-12-09 | pack Z4, N21 + the SPU threads on 0-3 and 0-5 in 20 s windows (run95), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; start at skin 31.0 C | level 0 throughout; skin peak 34.8 C, 31.3 C at the end | 29 fps on the screen, CPU 413%, GPU 10 ms a frame; course sound 55 blocks a second in 0-5 windows, 66 in 0-3 windows |
| 2026-12-09 | pack Z4, N21 + the hand-out threads at nice -10 in 20 s windows (run96), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 25.5 C | level 1 at 2:35; skin peak 40.5 C, 31.7 C at the end | 30 fps on the screen, CPU 375%, GPU 12 ms a frame; course sound 70 blocks a second in -10 windows, 82 in -4 windows |
| 2026-12-09 | pack Z5, N21 + the hand-out threads on 6-7 in 20 s windows (run97), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 25.7 C | level 0 throughout; skin peak 36.6 C, 36.0 C at the end | 30 fps on the screen, CPU 398%, GPU 11 ms a frame; course sound 68 blocks a second in 6-7 windows, 65 in their own |
| 2026-12-09 | pack Z6, N33, simpleperf on spu1 (run98), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 27.0 C | level 0 throughout; skin peak 37.8 C, 36.0 C at the end | 30 fps on the screen, CPU 376%, GPU 12 ms a frame; course sound median 72 blocks a second |
| 2026-12-09 | pack Z7, N33 + the lookup index in 20 s windows, simpleperf on spu1 (run99), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 27.2 C | level 0 throughout; skin peak 35.9 C, 31.8 C at the end | 29 fps on the screen, CPU 401%, GPU 10 ms a frame; course sound median 58 blocks a second |
| 2026-12-09 | pack Z8 (NEON conversions and compares, the four-entry scan), N33, simpleperf on spu1 (run100), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 30.2 C | level 1 at 3:17, level 2 at 3:27; skin peak 42.3 C, 37.4 C at the end | 29 fps on the screen, CPU 371%, GPU 11 ms a frame; course sound median 54 blocks a second |
| 2026-12-09 | pack Z9, N33 + `AUDIO_TRACE=1`, every volume in SSX's options at 0 (run101), no fan, battery mode | SSX by the replay of `course1` from a muted save, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 25.6 C | level 1 at 3:46, level 2 at 3:50; skin peak 44.5 C, 36.5 C at the end; 30 fps on the screen, CPU 358%, GPU 12 ms a frame | the game's mixer 63 to 76 blocks a second on the course (spudac jobs), the decoder 2 jobs a block as with sound |
| 2026-12-09 | pack Z9, N33 + `AUDIO_TRACE=1` (run102), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; warm start, skin 35.8 C | level 0 throughout; skin peak 37.3 C, 35.9 C at the end; 29 fps on the screen, CPU 390%, GPU 11 ms a frame | the game's mixer 72 blocks a second on the course; the device queue empty at 128 submits in 236 s |
| 2026-12-09 | pack Z10, N34B (`AUDIO_TRACE=1`, the ring watched each block) (run103), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 24.5 C | level 0 throughout; skin peak 36.2 C, 33.5 C at the end | 30 fps on the screen, CPU 359%, GPU 11 ms a frame; on the course 76 blocks a second with sound, 112 never written, 0.06 late |
| 2026-12-09 | pack Z11, N35 (sound jobs at nice -10 in 20 s windows) (run104), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 25.4 C | level 0 throughout; skin peak 34.9 C, 33.8 C at the end | 30 fps on the screen, CPU 385%, GPU 10 ms a frame; course sound 66 blocks a second in on windows, 70 in off |
| 2026-12-09 | pack Z12 (`shufb` and the round-toward-zero `fm`/`fma` cheaper), N34B (run105), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 25.1 C | level 0 throughout; skin peak 34.8 C, 30.2 C at the end | 30 fps on the screen, CPU 349%, GPU 11 ms a frame; sound jobs 17.5% fewer cycles each, course sound 55 blocks a second (sounding seconds) |
| 2026-12-09 | pack Z13, N36 (news broadcast to every sleeper in 20 s windows) (run106), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 25.2 C | level 0 throughout; skin peak 35.9 C, 32.8 C at the end | 29 fps on the screen, CPU 393%, GPU 11 ms a frame; job starts not up in on windows, course sound 61 blocks a second on, 78 off |
| 2026-12-09 | pack Z14 (the reservation slot lock parks), N37 (spin and park in 20 s windows) (run107), no fan, battery mode | SSX by the replay of `course1`, nobody at the phone, started from the PC; 4 min; on USB; cool start, skin 25.5 C | level 0 until 4:07, then 1; skin peak 40.3 C, 39.3 C at the end | 30 fps on the screen, CPU 364%, GPU 12 ms a frame; course sound 84 blocks a second (sounding seconds) in park windows, 79 in spin |

---

## Added 8 December: the chip, and the cooperation APIs

`docs/heat-hardware.md` is a companion to this note: what the Snapdragon 8 Elite Gen 5 and
Adreno 840 actually are, and what Android offers an app that wants to cooperate with the
power and thermal system rather than be throttled by it. Two things in it bear on the items
above and are not in this note:

- **The hint session reports one total duration.** `native/android_entry.cpp` resolves and
  uses `APerformanceHint_reportActualWorkDuration`. Android 15 added reporting the CPU and
  GPU parts separately (`AWorkDuration` with `reportActualWorkDuration2`), which is what lets
  the system move the budget between the cores and the GPU instead of throttling both. The
  GPU number is already measured — `PS3RECOMP_VK_GPU_TIME` collects it and `[RSX gpu]` prints
  it — and then discarded. `AWorkDuration` appears nowhere in this repository.
- **`AThermal_getThermalHeadroom(mgr, 0)`** asks for the headroom now. The second argument is
  a forecast in seconds. Item 9 above says to read the forecast and ease off before the
  throttle; the code passes 0, so it learns it is too hot at the moment it is too hot, and
  this phone reaches level 4 in 10 to 35 seconds.

Also in that note, and not tried here: `getCpuHeadroom` and `getGpuHeadroom` (API 36) say
which of the two to shed first rather than inferring it from `[cpu]` and `[RSX gpu]` by hand;
`APerformanceHint_notifyWorkloadIncrease` warns the governor before a course load;
`APerformanceHint_isFeatureSupported` reports what this phone supports, including
`APERF_HINT_AUTO_CPU` and `APERF_HINT_AUTO_GPU`, in a few lines with no run needed.

And one angle no item above reaches: **GPU memory bandwidth.** The Adreno 840 is tile-based
with 18 MB of on-chip memory, where bandwidth is usually the largest power cost, and the words
bandwidth, subpass, tile memory and store op appear nowhere in these notes. Samsung and
Khronos measured 725 mA against 872 mA for the same frame drawn with subpasses rather than
separate render passes. The pass count a frame can be read off logs already taken, since
`[RSX gpu]` prints a line per pass. Item 8's swapchain change has a second justification
there: the 1280x720 to 2448x1848 stretch is the largest single piece of bandwidth in the
frame and exists only to scale.
