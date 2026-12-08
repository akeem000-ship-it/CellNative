# CPU levers from an outside read (8 December 2026)

Written from the repository alone, with no phone and no run of its own, at the owner's
request ("look everywhere for something that can help optimize the CPU"). Everything below
was checked against the code in this repository before it was written down; where it is a
guess it says so, and each item says what would show the guess was wrong.

Read `docs/next-tests.md` first: that note is about *where* the work goes. This one is about
making the same work cheaper, which is a different question and does not depend on the answer
to the first.

## 1. PGO is built, documented, and has never been run

**The strongest thing on this list, and it costs one play session.**

The converter has a complete profile-guided-optimisation path:

- `cellnative.py:1010` `pgo_profile(tc, tid, work, rep, generate=False)` — pulls
  `<PHONE_DIR>/profiles/<ID>.profraw` off the phone and merges it with `llvm-profdata merge`
  into `<CellNative>/profiles/<ID>.profdata`.
- `cellnative.py:1471-1474` — passes `-fprofile-generate` or
  `-fprofile-use="<file>"` to every file, the runtime's included.
- `cellnative.py:1996` `--pgo off|generate|use`, and a **Counting build** checkbox in the GUI
  (`cellnative_gui.py:181`).
- `docs/performance.md:74-82` documents the three steps.

It has never been used on SSX. The evidence:

- No log in this project has ever contained a `[pgo]` line. Log 32 (0.6.41) has only
  `[cellnative] setting CELLNATIVE_PGO_FILE=…`, which is set on every run whether or not a
  profile exists.
- `CLAUDE.md` on `heat-and-sound-work` — 1,442 lines of working notes covering two days of
  runs — mentions PGO, `profraw`, `profdata` and "counting build" **zero times**. The only
  mentions anywhere are in `docs/performance.md`, which is where it was written down and then
  forgotten.

So all 48,935 lifted functions in a **1.1 GB `libmain.so`** are compiled with the compiler
guessing which way every branch goes. That is the worst case for this kind of code: lifted
PPU and SPU functions are a sea of branches with no source-level structure for the compiler
to reason about, and at 1.1 GB the layout of the code in memory matters as much as the
instructions in it. A wrong static guess costs a branch misprediction *and* puts the cold
side of every branch in the same cache line as the hot side.

Plausible: **5 to 15% of CPU time**. That is a guess from what PGO usually buys on
branch-heavy code with no profile, not a measurement, and it could be 2%. It is on this list
first because the cost is one convert, one play session and one more convert, it needs no new
code, and every build after it keeps the benefit.

The steps (from `docs/performance.md`):

1. Convert with **Counting build** ticked, send it, play the tutorial and the first course for
   a few minutes, close the game. The log should say `[pgo] counting build` — **if it does not,
   that is a bug worth finding before anything else**, because it means the flag is not
   reaching the build.
2. Convert again without the checkbox, phone connected.
3. Every later convert uses the counts.

What would show it did not help: `[cpu]` and `[prof]` in a hot-start run in the same scene
with the same settings as the run before it, within the run-to-run spread. Note that both
converts recompile everything, so the comparison needs the same pack settings either side.

## 2. Perfetto — the measurement the last two days kept inferring

Nothing to download: it is in Android. `adb shell perfetto` with the `sched` and `power` data
sources records `sched_switch`, `sched_waking`, `cpu_idle` and `cpufreq` from the kernel.

`PS3_FTRACE` (15 mentions in `CLAUDE.md`) is this project's own in-process span trace, which
is a different thing: it says what the program thought it was doing, not what the scheduler
did. Every reading of the form "cores 0-5 are busy 45 to 67% of the time in 27,000 to 45,000
stops a second", "no core of 0-5 reaches deep idle even when empty", and `[runq]`'s
`/proc/<tid>/schedstat` sampling is an inference from periodic `/proc` reads toward numbers
Perfetto reports directly, with timestamps, per thread and per core.

With it, the hand-off would be visible as events rather than deduced: which of the 82 to 88 µs
is the proxy running, which is the job thread runnable but not scheduled, which is a wakeup
latency, and what the governor did at each step. The one test in `docs/next-tests.md` and the
run-queue question would both be a single trace rather than a run each.

This is not a lever by itself. It is the instrument that tells you which lever to pull, and it
is free.

## 3. simpleperf — one line in the manifest, then hardware counters

CellNative has no `AndroidManifest.xml` in the repository (the player's manifest is generated;
see `player/`). On Android Q and later, the simpleperf on the device can profile a *release*
build if the app declares:

```xml
<profileable android:shell="true" />
```

Without it, profiling a release build on a non-rooted phone is not possible, and the usual
alternative — marking the app debuggable — changes what you are measuring, because a debuggable
app runs differently.

What that buys over the existing sampling profiler: the PMU. Cycles, instructions,
instructions-per-cycle, cache misses at each level, iTLB misses, and stall cycles. The specific
question it answers:

> Of the 16 to 19 µs a job costs, how much is the core waiting on instruction memory?

With a 1.1 GB binary and six kernels jumping around inside it, a large iTLB and i-cache miss
share would not be surprising. **If that is where the time goes, the fix is layout — item 1 and
item 6 — and not algorithms.** If it is not, items 1 and 6 can be dropped down the list and the
hand-off work in `docs/next-tests.md` is the whole story.

One caution: ask for more events than the PMU has counters and the kernel multiplexes them, so
every count comes back scaled down and comparisons across runs stop meaning anything.
`--print-hw-counter` says how many are available; stay under it.

## 4. Timer slack on the PPU threads (the SPU threads already have it)

Correcting myself here, because the code already does half of this.

`PR_SET_TIMERSLACK` is set, to 1 µs, in exactly one place: the SPU idle kernels
(`SPU_IDLE_HOT_SLACK_NS`, default 1000, patch line 5673). Android's default slack is about
50 µs, so that was the right call and it is done.

It is *not* set on:

- the game's PPU threads — the job proxy and the job threads, which sleep through
  `sys_timer_usleep`,
- the audio feed thread,
- the renderer's threads.

Those are the threads on the other side of each hand-off hop. A thread with 50 µs of slack can
wake up to 50 µs late, against a 37 µs step and a 9 to 10 µs hop. Setting slack to 1 µs when a
guest thread is created is a few lines next to the `prctl(PR_SET_NAME)` that is already there.

Guess, and a cheap one to test: it shows up as a drop in the tail of the hop time, not the
median. If the hop times are already tight and only the count is the problem, this changes
nothing — which is itself worth knowing, because it would be evidence for the
demand-vs-ceiling reading in `CLAUDE.md`.

## 5. A spin before the semaphore sleeps

Also a correction. `sys_semaphore_wait` in upstream (`runtime/syscalls/sys_semaphore.c:457-514`)
takes a mutex and calls `pthread_cond_wait` / `pthread_cond_timedwait` with no bounded spin
first. On bionic those are already futex-based, so "use a futex instead" would change nothing:
the cost is not the primitive, it is **going to sleep at all** — a futex wait, a context switch
out, a wakeup, a scheduler decision and a context switch back, which is about what a 9 to 10 µs
hop costs.

The lever is an adaptive wait: spin for a bounded time (a few µs, or until a spin budget runs
out) before sleeping, on the wait side, for the case where the post is already on its way. The
file's own comments show the shape of the problem is known there — line 227 notes a caller
"invariably spinning", line 415 has a per-port hook for an engine job manager that spins on
`sys_semaphore_wait`.

This is upstream code, so it belongs in the patch, and it interacts with the hand-off
short-circuit work (`SPU_HANDOFF_SHORT`) — if that removes the hops, this is moot. **Do the
short-circuit first**; this is the fallback if the hops have to stay.

## 6. Code layout

`hot_functions.txt` already exists and is already used: `cellnative.py:936` writes it from the
phone's CPU profile, and `cellnative.py:1134` passes it to the lifter as `--hot-functions`. So
the hot list drives *which functions get lifted how*.

It does not drive where they land in the binary. Two untried things do:

- a linker symbol-order file built from the same list, so the hot functions sit together,
- `llvm-bolt` over the linked `libmain.so` using the PGO profile from item 1.

Both aim at the same i-cache and iTLB pressure as PGO, from the other end. Neither is worth
starting before item 3 says whether that pressure is real. BOLT on a 1.1 GB library will also
be slow and may need more memory than the build has.

## 7. Prior art worth an hour

RPCS3 has fought this exact fight: preferred SPU thread counts, max SPURS threads, SPU loop
detection, and fast paths in its event-queue and semaphore code. SSX uses EA's own job manager
rather than SPURS, so none of it ports across, but the techniques for "six SPU threads handing
work back and forth on fewer real cores than the hardware had" are the same shape, and they
have been tuned by people with years on the problem.

## What is not worth more runs

More clock and core-limit variations. The runs of 7 December went through the core split, the
2.9 GHz limit, `CELLNATIVE_SPERF_CPU_MAX`, battery against performance mode, and the freezer
run. They agree with each other: between about 60 and 100% of the clock the sound is not
limited by the clock, and run56 shows performance mode only heats the phone faster. The
ARMSX3 comparison closed the other door — the same game under an RPCS3-based emulator on the
same phone is no cooler, so the heat is the workload, not this implementation of it.

## The order I would take these

1. **The counting build** (item 1) — one play session, no code, helps every build after it.
2. **A Perfetto trace** of a hot start in the 3D scene (item 2) — free, and it either confirms
   or kills the run-queue reading in `docs/next-tests.md`.
3. **The manifest line and one simpleperf run** (item 3) — it decides whether the rest of this
   list matters. If the jobs are stalled on instruction memory, items 1 and 6 are the whole
   answer. If they are not, go back to the hand-off.
4. Items 4 and 5 are small code changes to make after 3 says they are worth it.

## One question back

`CLAUDE.md`'s conclusion is that the sound is hand-off bound, with demand set by the scene
(29,000 to 33,000 job starts a second needed against a 16,000 to 19,000 ceiling). If that is
right, a cheaper job does not help and only fewer or faster hops do — but a 10% cheaper
*kernel* raises the ceiling, because the ceiling is how fast the kernel can scan, claim and
hand out, not how fast a job runs. Item 1 makes the kernel cheaper along with everything else.

Does that read right, or does the hand-off ceiling sit somewhere PGO cannot touch? That is
the one thing in this note I could not settle from the repository.
