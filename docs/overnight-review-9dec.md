# Review of the overnight work, and where the sound actually stands (9 December 2026)

Three readings of runs 79 to 100 and packs W to Z9, from the repository, at the owner's
request. Two parts: what the code does wrong, and one piece of arithmetic over the night's own
figures that changes what the sound problem is.

The short version of the second part: **the night's five optimisations could not have moved the
sound, and the figures say so before any of them was run.** The sound is not short of CPU. It
is short of time, because the mixer consumes at real time while the game runs at about half
of it.

## Part 1 — the code

Reviewed: the NEON conversions and compares, the job-table scan, the (address, image) lookup
index, the claim's second key, the reservation-open path, the core and priority toggles, and
the audio ring trace.

### Clean

The NEON work is right, and the tests behind it are the reason to believe it rather than the
code being short:

- `spu_cfltu` / `spu_csflt` / `spu_cuflt`: the clamp of the shift to [-32, 32] makes `USHL` do
  what the reference's shifts do at both ends, `vabsq_s32` leaves `INT_MIN` at 2^31 which is
  what the unsigned path wants, and the exponent saturation and the zero flush are applied
  after the shift so the garbage from an out-of-range exponent is discarded. 9,216,000 vectors
  at every `i8`, in two FPCR settings, is the right test for this.
- `spu_fceq` / `spu_fcgt` / `spu_fcmeq` / `spu_fcmgt`: the key `(mag ^ neg) - neg` cannot
  overflow, because `mag` is masked to 0x7FFFFFFF. ±0 both key to 0, and an exponent of 0
  flushes denormals to 0, which is the SPU's own behaviour. Correct for the cases a random
  test would be least likely to reach.
- The job-table scan: I traced the register state at exit against the lifted loop by hand for
  one entry, a last entry that passes neither, one, or both tests, and a `last_first` before
  the end. It holds, including the two the comment does not list — `$5` and `$2` are set after
  the final body run to what `ai $5,$5,8; ceq $2,$5,$7` would leave. The byte-swapped
  `free_mark` and `mask` are safe because equality and non-zero-ness survive a byte
  permutation. The scalar path masks each address so it wraps like the hardware while the NEON
  path refuses a span that would wrap: that asymmetry is correct, not an oversight.

### 1. The audio trace drops a late write's data (it matters tonight)

`audio_art_put` in `include/ps3emu/audio_ring_trace.h`. Inside the half-ring window:

```c
if (r && now >= r && now - r < (nblock/2) * period_ns) {
    if (__atomic_exchange_n(&s->read_empty[slot], 0u, ...)) { ...count late... }
    continue;                       /* <- the bytes are not credited to the slot */
}
__atomic_add_fetch(&s->put_bytes[slot], n, ...);
```

The `continue` is unconditional, so a late write counts itself as late and then leaves
`put_bytes[slot]` at 0. At that slot's next turn `audio_trace_read` finds no bytes and counts
`empty`, then sets `read_empty[slot] = 1`, and the turn after that counts `never`.

So **one late write produces one `late`, then a spurious `empty`, then a spurious `never`** —
even though the slot held real audio that the mixer did read and play, a ring late. The header
says as much ("a late write leaves the slot holding the old block"), but it is the new block
that is there, one turn behind.

Why it matters for tonight: the predictions for runs A and B are "of the blocks read with
nothing written, most never written rather than late, late writes under a quarter of them."
If late writes are common, this bug moves them into `never` and deflates `ahead`, and the
prediction comes out "right" for the wrong reason — or the sanity check fails and the trace
gets blamed.

The fix is to credit the bytes in both branches (drop the `continue` and let the next turn
count it as `ahead` with a near-zero lead), or add a `late_data[slot]` flag so the next turn
can be counted as "ahead, from a late write". Either way the three outcomes stay distinct.

Note also that the stated check — "written ahead plus nothing written adding up to the blocks
read" — cannot fail: `audio_trace_read` increments exactly one of `ahead` or `empty` per read.
The check with teeth is `empty ≈ late_n + never` over the same seconds.

### 2. The lookup index can hang instead of falling back

`spu_fn_exact_add` and `spu_fn_exact_get` in the patch both probe with `for (;;)` and no bound.
The table is `1u << 19` places with the comment "the registry at most half of it", and nothing
enforces it. A title with more than about 262,000 registered SPU functions makes
`spu_fn_exact_add` spin forever at registration: a hang at load with no message, not a crash.

SSX is nowhere near it, but CellNative is a converter for other games, so this is the kind of
thing that surfaces on somebody else's title.

The fix needs care. Bounding the probe alone is worse than the hang: `spu_lookup` takes a miss
from the index as authoritative and returns `NULL` without consulting the walk, so a skipped
insertion would become a wrong dispatch. It needs a bound **plus** a `s_fn_exact_full` flag
that sends `spu_lookup` back to `spu_lookup_walk` for the rest of the run.

Two smaller things in the same code:

- The table is 6 MB of BSS, reserved whether or not the index is used, and `SPU_LOOKUP_EXACT=0`
  does not reclaim it. Sizing it from the registry (SSX's ~70,000 functions fit `1u << 18` at a
  quarter load) halves the random-access footprint on exactly the threads whose cache
  behaviour the night's profiling was about.
- `spu_fn_exact_add`'s claim of an empty slot is two plain stores and then a release store of
  `idx1`, which is only safe because registration is serialised. That assumption is load-bearing
  and undocumented; worth a line in the comment, or an assert.

### 3. A narrow race between the mixer and the PUT side

`audio_trace_read` does `exchange(put_bytes[slot], 0)`, then stores `read_empty[slot]`, then
stores `read_at_ns[slot]`. A PUT landing between the exchange and the last store reads the
previous `read_at_ns`, finds itself outside the window, and credits `put_bytes[slot]` as
"ahead" — while the mixer has already set `read_empty[slot] = 1`. The next read then counts
both `ahead` and `never`. Microseconds wide, 188 reads a second, so rare but not impossible
over a 240 s run; it inflates `never` only.

### 4. The arming is relaxed where it should be acquiring

`audio_art_put` loads `hi` with `__ATOMIC_RELAXED` while `audio_trace_arm` publishes it with
`__ATOMIC_RELEASE`. The `!s->block_bytes` guard catches the common case, but `nblock` and
`period_ns` can still be read stale, and a `period_ns` of 0 makes the window zero so every PUT
counts as ahead. An acquire load of `hi` costs nothing here and closes it.

## Part 2 — the arithmetic, and why five optimisations moved nothing

Everything in this part is from the night's own measurements. I have only multiplied them.

### The night's pattern

Five changes, each verified to remove real cost from the chain's path, each leaving the
course's sound where it was:

| Change | Effect on its own cost | Effect on the sound |
|---|---|---|
| The claim's second key | a claim 4 µs → 2 µs | none |
| The reservation walk skipped | half a PPU job thread's CPU | none |
| The (address, image) index | `spu_lookup` 11-17% → 1.7% | none |
| Hand-out threads on cores 6-7 | proxy's late wakes to a third, job threads' wait −41% | 5%, under the window spread |
| Pack Z8 (NEON, scan) | scan 10.3% → 2.7% of a thread, resampler −12 to −21% a job | none |

The notes draw the right local conclusion each time ("a cost on the chain's path removed, the
course's sound unmoved") and then look for the next cost. The figures say no cost of this kind
could have worked.

### The number that settles it

From run97's timeline, two seconds on the course:

> 57 and 97 blocks (**157 and 153 sound jobs a block**; 16,369 and 25,307 job starts)

So one block of sound is about **155 job starts**. Whole sound is 188 blocks a second. Then:

- Sound alone needs **155 × 188 ≈ 29,000 job starts a second**.
- The best total job-start rate ever measured on this course is **25,307 a second**, and that
  second delivered 97 blocks, with the game's own jobs inside that total.
- Adding the game's own jobs (55-59% of starts are sound in those two seconds), whole sound
  needs roughly **37,000 to 40,000 job starts a second**.

**The job starts needed for whole sound exceed every total job-start rate this project has
measured, by two to three times.** A cheaper job does not add a job start. That is why the
claim's key, the reservation walk, the lookup index, the thread placement and pack Z8 all
landed in the same place, and it was predictable from run97 before pack Z8 was built.

### What is not the problem

Not CPU capacity. A block is about 19.5 million cycles over all six kernels (run99), which at
the 2.2 GHz the course runs is 8.9 ms of CPU. Whole sound at 188 blocks a second is 3.7 billion
cycles a second — **1.7 of the six performance cores**, about 28% of them. Spread evenly over
six kernels it is 1.48 ms of work against a 5.33 ms deadline, which fits three times over.

The measured reality is 54 blocks a second at the median (run100), which is 0.48 cores' worth
of sound work in flight. **Less than one core out of six, on a chain whose jobs are measured at
100% CPU while they run.** The work exists, the cores exist, and they are not busy at the same
time.

### The explanation that fits every window

The course runs at about **15.6 fps against a 30 fps target** (run59) — roughly half real time.
A game running at half real time should produce about half of 188, or **94 blocks a second**.

Run97's own window-by-window figures: 58.8, 53.8, 49.3, 62.9, **93.5**, 68.9, 82.6, **97.8**,
60.1.

The best windows are at 93.5 and 97.8 — **exactly the rate a half-speed game should produce.**

The mixer, meanwhile, consumes 187.5 blocks a second of real time no matter how fast the game
is running: `audio_mix_one_block` once a period, `audio_backend_submit`, then
`audio_notify_event_queues` once per block.

So the sound is not failing because the SPU work is slow. **The consumer is pinned to real time
and the producer is not.** At half speed the game can only ever fill half the ring, and the
other half is the holes that are heard. The five optimisations moved the producer from about
29% of real time to about 32%; the gap to be closed was to 100%, and nothing of that size was
on the table.

This also explains the thing the notes kept noticing and could not place: "the course's sound
follows what the scene asks more than any of the hand-off costs measured so far". A heavier
scene means a slower game, and a slower game means fewer blocks, whatever the hop costs do.

### What would show this wrong

- Sound blocks a second that do **not** track the frame rate across windows. The test is cheap
  and needs no new code: take run97's eleven windows, or run100's, and plot blocks a second
  against `[RSX FPS]` for the same window. If the two move together, the sound is the game's
  speed. If the ratio wanders, something else is in it.
- A window where the game runs at half speed and the sound is whole. That would mean the ring
  is being filled from somewhere the speed does not reach, and this reading is wrong.

I would run that comparison before building anything, because it is arithmetic on logs already
taken and it either kills this or makes the next three sections the plan.

## Part 3 — what the reference emulator does about exactly this

RPCS3 has fought this and shipped the answer, which is not "make the game faster".

**Dynamic audio period.** From RPCS3's own January 2019 progress report: with it enabled, if
the audio logic detects that the game is falling behind on audio mixing, it dynamically
increases the audio period to give the game extra time. That is the missing half of CellNative's
mixer: the period here is fixed at 256 samples over 48 kHz and the notify goes out once per
period regardless of whether the game filled the last one.

**Audio buffering.** Introduced in the same work (PR #5456), buffering the mixed output and
playing it with a configurable delay, 100 ms by default, so a producer that stumbles does not
become an immediate hole. CellNative submits each block straight to the device.

**Time stretching.** The same PR added a simplistic time-stretching algorithm, off by default,
to smooth out crackle and stutter when the buffer fill level falls dangerously low, with a
fill-level percentage below which it starts. It reduces crackle further but can noticeably
reduce audio quality. For a game at half speed this is what turns 94 blocks a second into
continuous sound at the right pitch.

**And one knob that is the opposite of what this project has been trying.** RPCS3's preferred
SPU thread count: limiting it to 1 or 2 may fix audio stuttering on weaker CPUs in some games.
Every core and priority experiment here has tried to give the six kernels *more* room. The
reference emulator's advice for stuttering audio is to give them less, so they stop preempting
each other mid-job. `CELLNATIVE_CORES_SPU` changes which cores; this is about how many kernels
run at once, which has not been tested. RPCS3's guidance for audio stutter also includes
enabling SPU loop detection.

### One fidelity gap found while reading this

`audio_notify_event_queues` sends one event per block, `CELL_AUDIO_EVENT_MIX`, and the mix
thread calls it **after** `audio_mix_one_block` and `audio_backend_submit`. So the game is woken
after the block it should have been filling has already been consumed.

The PS3's audio system signals twice a period: a "beforemix" event about 2.6 ms ahead of the
mix, and the "aftermix" event. An old RPCS3 tree still carries the note for it
("TODO: send beforemix event (in ~2,6 ms before mixing)"), so RPCS3 did not have it either for
a long time, and it may not matter to most titles. For a chain that misses its deadline it is
2.6 ms of a 5.33 ms period — **50% more time per block, for free.** Worth checking what SSX's
audio thread actually waits on before building it, since a title that only handles the aftermix
event would not notice.

## What I would do, in order

1. **The window comparison above.** Blocks a second against frame rate, from logs already
   taken. It costs nothing and it decides whether the rest of this is real.
2. **Fix the audio trace's late-write accounting** before runs A and B, or their result cannot
   be read.
3. If the comparison holds, the sound problem is the consumer, and the work is in
   `libs/audio/cellAudio.c`, not in the SPU dispatch: a period that follows the game's speed,
   a buffer in front of the device, and a fill-level-driven stretch for the rest. That is a
   different piece of work from everything attempted since 7 December, and the only one whose
   size matches the gap.
4. The lookup index's probe bound with a walk fallback, whenever convenient. It is not urgent
   for SSX and it is a load-time hang for somebody else's game.

What I am least sure of: whether the audio period can be lengthened without the game noticing
through some other clock, and whether SSX's engine paces itself from the audio event at all or
from its own frame loop. Both are readable from the trace that is already built — if the game
is paced by the audio event, lengthening the period slows the game further and the fix has to
be buffering and stretching instead.

## Sources

- RPCS3 dynamic audio period and time stretching: https://rpcs3.net/blog/2019/03/17/progress-report-january-2019/
- The pull request that added buffering, the dynamic period and time stretching: https://github.com/RPCS3/rpcs3/pull/5456
- Time-stretching fill-level threshold and its quality cost, and the preferred-SPU-threads note for audio stutter: https://wiki.batocera.org/systems:ps3
- SPU loop detection for audio stutter: https://digistatement.com/how-to-fix-rpcs3-audio-stutter-issues/
- The beforemix event, in an old RPCS3 tree's cellAudio: https://github.com/haagens/rpcs3x/blob/master/rpcs3/Emu/SysCalls/Modules/cellAudio.cpp
- RPCS3's current cellAudio, for the period and buffering structure: https://github.com/RPCS3/rpcs3/blob/master/rpcs3/Emu/Cell/Modules/cellAudio.cpp

---

## Added 9 December, 07:15: the speed reading was wrong

The branch ran this note's own first test within a minute of merging it
(`snd_vs_fps.py`, commit edec925) and it came out against Part 2. The course's sound does not
track its frame rate: correlation 0.07 to 0.29 within runs, and across runs the other way —
run60 and run61 at 17.8 and 19.4 flips a second made 89.9 and 93.2 blocks, while run97 to
run102 at about 29.5 flips made 61 to 73. The premise here was run59's 15.6 fps, which predates
the plain-registers change that took the course from about 19 to about 30 flips. **"The sound is
the game's speed" is wrong, by the test written to decide it.**

Part 3 goes with it. Run103 watched every block of the ring and found 8 late blocks in 182
course seconds: the game never writes a block after its turn — when its chain cannot make a
block in time it skips it and goes on from a block ahead. So a longer lead, a buffer in front
of the device and a stretch cannot turn a missing block into a heard one, and at a sustained
37% of real time a stretch would play the music at a third speed. Those answer short dips, not
this. The beforemix event adds no job starts either, and the branch confirmed the game takes
every mix event it is sent (397 to 400 of 400).

Of Part 1, faults 1, 3 and 4 are on the trace's SPU write side, which SSX never uses because the
PPU fills the ring: real, but moot for the reading here. Fault 2 was real and is fixed with the
fall-back to the walk.

**What survived is the job-start arithmetic**, and the branch improved it: dispatch is one
shared resource, so at 30 frames a second the game's own jobs take more of it than at 19, which
is why the faster runs have less sound. That line is continued in `docs/dispatch-ceiling.md`,
with the dispatch concurrency it implies, the 6 December run where the concurrency was
accidentally raised, and the silent seconds that make the sound denominator uncertain.
