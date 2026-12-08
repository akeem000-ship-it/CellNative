# Five tests from an outside read (7 December 2026)

Written from the repository alone, with no phone and no run of its own: `docs/heat.md`,
`CLAUDE.md` and the runs of 6 and 7 December. Everything below is either quoted from those
notes or marked as a guess. Each test says what would settle it, including what result would
show the guess was wrong.

## The reframe these rest on

The freezer run (6 December, the user's idea) put the phone at heat level 0 with the cores at
76 to 100% of their full clock, and the tutorial's sound still arrived at 80 to 100 blocks a
second of the 188 it needs. `CLAUDE.md` draws the conclusion and then the work moves on:
**between 60 and 100% of the clock the sound is not limited by the clock.**

So there are two problems, not one:

1. **Heat**, which costs frame rate and makes everything worse, and
2. **the sound**, which was already short of 188 blocks on a cold phone at nearly full clock.

Cooling cannot fix the second, and neither can a cheaper job: the same notes measure 55 to 69%
of the traced time as gaps of 150 to 750 us in which *nothing runs at all*, and say "the wait is
for the job to be handed out… what hands it out is not known". A job that costs 30% less does
not shorten a gap in which it was not running. That unknown is the first thing to settle, and
test 1 is a way to settle it that has not been tried.

## Where the heat comes from (deduced, not measured directly)

The notes measure the pieces; this is what they add up to. It is a deduction from the runs of
6 and 7 December, not a new measurement, and the last paragraph says how to check it.

**It is the CPU, not the GPU.** Dropping the render scale to 75% halved the GPU time a frame and
changed the thermal picture not at all once the 4 C cooler start of that run is allowed for, and
the GPU's clock is clamped to 222 MHz of 1300 within seconds of launch, which caps the power it
can be drawing. The GPU here is a victim of the throttle, not a cause of it.

**Within the CPU it is the shape of the work, more than the amount.** Cores 0-5 share one clock
domain. Six kernels scattered across them, each waking thousands of times a second for a few
microseconds, keep every core in that cluster awake: they are busy 45 to 67% of the time and
doze the rest in 27,000 to 45,000 stops a second, every stop shorter than the 560 us this chip
needs for its deeper idle state, which therefore gets 0 to 3% of their time. The governor holds
3.0 to 3.5 GHz for that, although the clock floor is at its lowest and no single thread is above
about 40% of a core. Cores 6-7, with 15 to 28% busy, reach the deeper state 36 to 83% of the
time. So the cluster sits at full-clock voltage essentially all the time while doing perhaps half
a core of real work each, and power goes roughly as voltage squared times frequency.

That accounts for the three results that otherwise look contradictory:

- Halving the SPU load (520% of a core to 280%) moved level 4 from 0:15 to 0:41 and no further.
  The amount halved; the shape did not.
- Making the kernels nap more moved the cost rather than removing it: 140 to 200% of a core in
  the kernel and 60 to 70% in interrupts, about 6,000 naps a second per thread. Heat does not
  care whether a cycle is spent in the game's code or in the timer interrupt that ends a nap.
- Cutting the looks to 4 kept the phone at level 0 to 2 through the videos and menus, then level
  4 came within 15 s of the 3D scene starting. Total load is not the trigger on its own; holding
  the cluster awake and clocked is.

**What follows, in order of likely effect:** fewer cores awake, so the rest can power-gate (idle
cores gate individually even though the cluster's clock is shared); fewer and longer stops, so a
stop passes 560 us and reaches the deeper state, which argues for batching the sound chain rather
than making each job cheaper; and only then less total work, which is where most of the effort
has gone so far and is the weakest of the three on this evidence.

**How to check the deduction.** Pin the SPU kernels to two cores and read the three columns
`tools/heat.py watch` already collects: whether those two saturate, whether the other four reach
the deeper idle state, and what the chip does. If concentrating the same work on fewer cores
lowers the temperature, the shape is the cause. If the chip is as hot with four cores gated as
with none, it is the amount after all, and test 3 and test 5 matter more than test 2. One limit
on all of this: the log has a single battery-power figure, so CPU, GPU, display and memory cannot
be separated from it directly.

## The order to run them

1. **Test 1**, the diagnostic: it is cheap and it decides whether the sound is a scheduling
   problem or something inside the game's own code.
2. **Tests 2 and 3**, which attack the shape of the work, including the two-core pin above.
3. **Test 5**, less work on the SPUs at all.
4. **Test 4**, the audio lead, which hides what is left.

Test 1 and the control run can share a single run with any of the others, since they only add
measurements.

## 1. Measure run-queue wait, not CPU time (diagnostic, do this first)

**The guess.** The thread that hands out the sound jobs is runnable and waiting for a core, not
slow. In `native/android_entry.cpp` every game thread is given the same priority (−4 in the
report thread: `game ? -4 : 10`), so the game's single PPU "Audio Job Thread" competes on equal
terms with six SPU job kernels that each take 55 to 85% of a core, on a phone also running the
renderer, `system_server`, the compositor and Link to Windows. The gaps come *between groups* of
jobs, which is when that PPU thread has to run.

It fits what is already measured: cooling does not help (scheduling does not care about the
clock); the post-to-run time is a healthy 14 to 32 us *on average* while 170 to 390 of 17,000 to
41,000 waits in 10 s take 200 us or more; and a job thread, once awake, queues the next job
within 7 us.

**How.** The report thread already reads `/proc/<tid>/stat` for CPU percentages. Read
`/proc/<tid>/schedstat` beside it: three numbers, of which the second is nanoseconds spent
runnable but not on a CPU. Print it per thread in the `[cpu]` line, or as a line of its own.

**What settles it.** If the audio and PPU job threads show milliseconds of run-queue wait a
second while the SPU kernels show little, the hand-out delay is contention and tests 2 and 3 are
the fix. If every thread's wait is small, the delay is inside the game's own code and this guess
is wrong: look next at what the audio thread does between groups (it may be waiting on a lock
the render thread holds, or on its own timer).

## 2. Keep the SPU kernels off the PPU threads' cores

**Why.** Follows directly from test 1, and worth running even before it: nothing today separates
six polling threads from the one thread the sound chain waits on.

**How.** Two independent changes, one run each:

- `CELLNATIVE_CORES_SPU=0-3` — the setting exists and `CLAUDE.md` says it has never been run.
  The SPU kernels get cores 0 to 3; the PPU threads, the render thread and the renderer keep
  4 to 7. Then `0-1`, which is also the test of the heat deduction above: two cores saturated
  and four gated, against six cores half busy and none gated.
- Give the SPU kernels a worse priority than the PPU threads, instead of the same one: in the
  priority block of the report thread, `spu` threads to +2 or +5 and `ppu ` threads at −4.
  A new setting, say `CELLNATIVE_PRIO_SPU`, keeps it testable.

**What settles it.** Sound blocks a second in the first 30 s, and the gap time in a job
timeline. A gain here with no change in CPU load or temperature is the signature of a
scheduling problem; no change in either argues against test 1's guess.

## 3. Run fewer SPU kernels, not sleepier ones

**Why.** Every attempt so far (`SPU_IDLE_STICKY`, `SPU_IDLE_ONE_HOT`, the linger and pace
settings, `SPU_IDLE_HOT_NEWS`) changes *how the six kernels idle*. None changes *how many run*.
A chain of 57 jobs that mostly run one after another does not need six kernels looking for it,
and six pollers is where most of the heat comes from. RPCS3 carries this knob ("Preferred SPU
Threads", "Max SPURS Threads") because it helps, with the warning that some games deadlock.

**How.** Keep all six logical SPU threads, so the game's job manager still sees the machine it
expects, but let at most N of them be running at once — a count the others wait on. N = 3, then
2. The fiber switch and `spu_dispatch_mt.c` already in the runtime are the place to look.

**What settles it.** CPU load and heat should fall roughly with N. Watch for the sound getting
*worse* (as it did with `SPU_IDLE_POLLS=4`) and for a stall that never recovers, which is the
deadlock RPCS3 warns about.

## 4. Let the game build a bigger lead

**Why.** From the freezer run: the game writes 8 to 12 blocks ahead of playback when it keeps up,
and "when that lead is used up it starts again behind a hole of 14 blocks". The ring holds 32
blocks (`cellAudioPortOpen(nChannel=8, nBlock=32)`). A slow block inside a 20-block lead is never
heard. This hides the problem rather than fixing it, which is what buffering is for.

**How.** Find what caps the lead. The game mixes a block when it is told one was consumed
(`cellAudioSetNotifyEventQueue`), so if the notify arrives late, or one per block when the ring
has room for more, the lead cannot grow however fast the mixer runs. `[audio-ring]` already
counts events taken, refused and sent with no queue. Code: `libs/audio/cellAudio.c`,
`runtime/syscalls/sys_event.c`.

**What settles it.** `[audio-feed]`'s pattern. Today it is a burst and then exactly 14 empty
blocks. If the lead can be made to grow, the holes should shrink before the mixer gets any
faster.

## 5. More of the sound chain on the PPU

**Why.** `PS3_PATCH32=01B85E1C:1:0` already makes the sound library's empty sync job a PPU job
and that fixed the sound dying 40 to 70 s in. Every DSP job moved off the SPUs takes its
round trip with it: no event to the proxy, no post, no hand-out, no polling for it.

**How.** Read the sound job manager's job-kind table for which plug-ins have a PPU path
(`func_0082AA10` and the queueing code in `func_0082E5A4` / `func_0082F064` are the way in), and
patch the chain's hottest kinds — `spusubmix` is 38 of the 57 jobs in a block — the same way.

**What settles it.** SPU load should fall sharply and the gaps with it. The risk is the PPU path
being slower per job, or absent for the plug-ins that matter; both show up at once in
`[audio-feed]`.

**Answer, read from the game's code (7 December, at the desk; nothing run):** no. None of SSX's
sound DSP plug-ins has a PPU implementation, so no `PS3_PATCH32` line moves one to the PPU.

- `0x01B85E1C` is not a plug-in table. It is the type word (+0x20: 0 = PPU job, 1 = SPU job) of
  the fourth of four 0x54-byte job descriptors that `func_00721984` fills in at run time:
  "AudCorMixJob" (0x01B85D00, SPU), "AudCorPreMixJob" and "AudCorPostMixJob" (both already PPU),
  and the empty sync job (0x01B85DFC). The patch turns that last one from 1 to 0.
- The mix job is always given type 1 and the `spumixer` module (`func_007050F4`:
  `func_008288E4(0x01B85D00, 1, 0x015B5680, 0x3380)`). Its type word is 0x01B85D20, but
  `01B85D20:1:0` would make the PPU jump into SPU code. Do not use it.
- The plug-ins (SubMix, Gain, Send, GainFader, Pan2D1, Pan3D, Compressor1, the filters) are
  records in .data at about 0x01AACD00 to 0x01AB3360. Each has a name, two PPU functions, the SPU
  module and its size, parameter tables, a four-character code and flags.
  - The two PPU functions return the instance size and set an instance up.
  - Their method tables hold only generic base-class entries (a no-op, "return 0", destructors).
  - There is no PPU process method.
- The controller nodes (envelope, expression, LFO, merge) look the same. They were only skimmed,
  so "no PPU path" there is medium confidence.
- Not checked: how the separate `spusubmix` job starts in the timeline (38 a block) come out of
  the mix job.

So the lever this test was after (fewer PPU round trips) can only come from the runtime: the
hand-off short-circuit in CLAUDE.md.

## A free control run

Every run so far has had the CPU profiler on (`CELLNATIVE_PROFILE=1`, about 480 samples a
second) and most have had a trace writing a file. `docs/heat.md` notes they have never been
turned off. One run with both off costs nothing and tells us how much of the baseline is the
measuring.

## A note to whoever is running the tests

Read this file against your own notes (`CLAUDE.md`, `docs/heat.md`) and write one conclusion
that accounts for every piece of evidence, before running more variations. This file was written
without the phone, from the notes alone: where it and a measurement of yours disagree, the
measurement wins. What is wanted is not agreement but a single explanation that nothing in either
document contradicts.

Two places where the two readings pull in different directions, as of 09:20 on 7 December:

- **The GPU.** This file says the heat is not the GPU: the 75% render scale halved the GPU time a
  frame and left the thermal picture unchanged once that run's 4 C cooler start is allowed for,
  and the GPU is clamped to 222 MHz of 1300 within seconds. Your 09:20 update says the same
  setting took the second minute from 25.5 fps, p95 66 ms and fifteen seconds holding a frame over
  100 ms, to 29.3 fps, p95 45 ms and no frame over 100 ms. Both can be true at once: the GPU would
  then be the source of the worst hitches without being the source of the heat. If that is the
  conclusion, say so plainly, because it means the render scale is worth keeping for pacing while
  the heat work goes elsewhere entirely.
- **The sound.** Your morning's work is on what a job costs: the hash skip, the 30 to 34 us from a
  wake to a job start, a cheaper table scan. This file argues from the freezer run that cost
  cannot be the limit, since the sound was already short of 188 blocks a second at 76 to 100% of
  the clock, and 55 to 69% of the traced time is gaps in which nothing was running at all. A job
  that costs less does not shorten a gap in which it was not running. If you think the freezer run
  is being read wrongly, say why: that reading is what reorders the whole queue.

What the conclusion should contain:

1. The one explanation you think fits everything, in a few sentences.
2. For each of the competing explanations, the single measurement that would tell them apart, and
   **what you expect each explanation to produce** — written down before the run, so the test can
   fail.
3. What would change your mind, named specifically.
4. Which disagreements between the two documents are real, and which are only the two describing
   different things.

Put it in `CLAUDE.md` where you keep the state, and say in the hourly update that it is there.
Then run that one test, not a combination: a combination that comes out well tells you nothing
about which part did it, and there have now been enough combinations.

---

## Added 8 December: a second note beside this one

`docs/cpu-levers.md` is the companion to this note, written the same way (from the repository
alone, after the runs of 7 December and the code review of the 8th). This note is about *where
the work goes*; that one is about *making the same work cheaper*, and the two do not depend on
each other.

The short version, because it should not wait for a conclusion here:

- **PGO is built into the converter, documented in `docs/performance.md`, and has never been
  run.** No log has ever had a `[pgo]` line; `CLAUDE.md` mentions it zero times. 48,935 lifted
  functions in a 1.1 GB `libmain.so` are compiled with the compiler guessing every branch.
  One counting build, one play session, one convert.
- **Perfetto** records `sched_switch`, `sched_waking`, `cpu_idle` and `cpufreq` from the kernel
  and is already on the phone. It reports directly what the last two days inferred from
  `/proc` sampling, which includes the run-queue question in test 1 above.
- **simpleperf** needs one manifest line (`<profileable android:shell="true" />`) and then gives
  hardware counters, which answers whether the 16 to 19 µs of a job is spent stalled on
  instruction memory. That answer reorders the rest of the list.
- Timer slack is already set on the SPU idle kernels and **not** on the PPU job threads,
  the audio thread or the renderer's threads.
- `sys_semaphore_wait` sleeps with no bounded spin first; on bionic `pthread_cond_wait` is
  already a futex, so the cost is the sleep, not the primitive.
