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
  4 to 7. (Also try `0-2`.)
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

## A free control run

Every run so far has had the CPU profiler on (`CELLNATIVE_PROFILE=1`, about 480 samples a
second) and most have had a trace writing a file. `docs/heat.md` notes they have never been
turned off. One run with both off costs nothing and tells us how much of the baseline is the
measuring.
