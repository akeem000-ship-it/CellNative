# The dispatch ceiling, and the accident that lifted it (9 December 2026)

Two things, after the morning's exchange killed the "sound is the game's speed" reading in
`docs/overnight-review-9dec.md`. That reading was wrong and its own test said so: the sound
does not track the frame rate, and across runs it goes the other way. What survived is the
job-start arithmetic, and the branch's note sharpened it — at 30 frames a second the game's own
jobs take more of the same job-start budget than at 19, so dispatch is one shared resource and
the faster the game runs the less of it is left for sound.

This note is about that resource: how much of it there is, and the one run in this project's
whole record where there was more.

## 1. Dispatch runs about two jobs at once, out of six kernels

Little's law on the branch's own figures. In flight = rate × latency:

- Best second measured on the course: **25,307 job starts** (run97's timeline).
- Round trip, the PPU path from one job finishing to the next starting on an SPU:
  **78 µs at the median**, 91 at the 75th, 131 at the 90th (6 December).

25,307 × 78 µs = **1.97 job starts in flight at any moment.** Six kernels, two of them busy
being handed work.

If dispatch were one serial server at 78 µs it would cap at 12,800 starts a second, and 25,307
is twice that, so there are effectively two servers, or the path pipelines twofold. Either way
the number is 2 and not 6.

Now the target. A block of sound is about 155 job starts, whole sound is 188 blocks a second,
and 55 to 59% of starts on the course are sound, so whole sound with the game's own jobs
alongside is **37,000 to 40,000 job starts a second**. At the same 78 µs that is **3.0 in
flight**.

**So the ask is about 1.5×, not 6×.** That is worth saying plainly, because the raw sound
deficit looks like 2.7× and the two numbers get conflated. Going from two concurrent hand-offs
to three would, by this arithmetic, close it.

Two other ways to the same place, for completeness: the same 2 in flight with the round trip
cut from 78 µs to 51 µs; or the same 25,307 starts spent on fewer, larger jobs, since 155 job
starts for one 5.33 ms block of audio is a job every 34 µs and the branch's own reading of
the long waits is "a serial run of tiny modifier jobs".

What sits against the latency route: the claim has already gone from 4 µs to 2 µs and the round
trip from 91 µs to 78 µs, and neither moved the sound. That is evidence the binding constraint
is not the per-job latency. It is not evidence against the concurrency route, which has never
been tried deliberately — except once, by accident.

## 2. The accident: the only change that ever moved the course's sound

From the branch's notes, 6 December, `SPU_IDLE_HOT_NEWS=1`, one run:

> Sound: all 188 blocks a second in 17 of the first 39 seconds and 132 to 178 in the others
> (101 to 169 the run before) … The timeline's second from 12 s: 19,125 job starts against
> 12,673; a round trip 78 us at the median, 91 at 75%, 131 at 90% (91, 168 and 465 before)
>
> The fault: each SPU has a stop flag of its own and the flag was part of a group's key, so
> every kernel was a group of its own and **every queued job went to all six**.

Read that again with the arithmetic above. Job starts rose **51%**, from 12,673 to 19,125. The
round trip's tail collapsed — the 90th percentile from 465 µs to 131 µs. And the sound, in the
comparable phase of the run, went from 101 to 169 blocks a second to 188, whole, in 17 seconds
of 39.

The mechanism is exactly the concurrency route. Broadcasting a job to all six kernels and
letting whichever is free take it removes the hand-off from the critical path: there is no
waiting for the right kernel, because every kernel is the right kernel. Dispatch concurrency
stops being two and becomes however many kernels are idle.

**It was then fixed as a fault, and the sound was never compared on the course with and
without it.** The note says what the fix was ("a group is the job count and the two lists, the
stop flag is each SPU's own word") and lists what to compare, with sound blocks last, and the
comparison was overtaken by the next thing.

### The confounds, stated plainly, because they are serious

- **Those seconds are probably not the course.** "86 to 188 until 1:20, 23 to 79 in the tutorial
  with the phone at level 4" — the 188s are early, and the menus' sound was always nearly whole.
  The honest claim is that the run improved on its predecessor *in the same phase* (188 against
  101 to 169), not that the course reached 188.
- **The heat was the reason it looked bad, and it was real.** CPU 316 to 454% of a core, SPU
  threads 242 to 316%, level 4 at 28 seconds, skin peak 50.9 °C, and 227,000 job-table fetches
  a second, 12 for every job start. Six kernels each scanning for every job is six times the
  scan. Pack Z8 has since cut the scan to about a quarter of its cost, so the same broadcast
  would cost materially less heat today than it did on 6 December — but it would still cost.
- It was one run, started warm, on USB, three minutes, from a 6 December build that differs in
  many other ways from pack Z10.

So this is not a result. It is the strongest reason in the record to run a deliberate version of
it, and the deliberate version has never been run.

### The test

A bounded broadcast, measured the way the last five changes were measured — windows inside one
run, so the scene is the same on both sides:

- A setting, `SPU_JOB_BROADCAST_TOGGLE=<s>`, that alternates between the current grouping and
  offering a queued job to every idle kernel with the first claim winning. Grouping first, as
  with the other toggles.
- On the course, N33's two timeline windows, a cool start, simpleperf on one SPU thread.
- Scored: job starts a second, the round trip at the median and the 90th, blocks of sound a
  second, `[spu-jobs]` claims, and against them the heat rows — CPU percent, the SPU threads'
  share, the level and when it is reached, table fetches for each job start.

**Predictions to write down before it runs, since that is this project's habit and a good one:**

- Job starts a second: up by 30% or more in the broadcast windows. That is the mechanism; if
  starts do not rise, the broadcast is not reaching the kernels and nothing else about the run
  can be read.
- The round trip's 90th percentile: down sharply, as it was on 6 December (465 µs to 131 µs
  there). The median may barely move.
- Sound on the course: up by more than the window spread, which the notes put at 10%. This is
  the one that matters, and it is the first prediction in weeks that the job-start arithmetic
  says should be positive rather than flat.
- Heat: worse. Table fetches for each job start up toward 6 December's 12, level 4 reached
  sooner. Pack Z8's cheaper scan should keep this well under what 6 December paid.

**What would show it wrong:** job starts up and sound flat. That would kill the job-start
ceiling as the binding constraint — the arithmetic's central claim — and would say the chain is
held by something none of the measurements so far has reached. That is a valuable outcome and
worth the run even so.

**What would make it a dead end rather than wrong:** sound up, heat so much worse that the phone
is at level 4 in half a minute. Then the mechanism is right and the price is wrong, and the work
becomes a cheaper broadcast — offering to idle kernels only, or to two or three rather than six.
Note that "to three" is all the arithmetic asks for.

## 3. The 43 silent seconds change what every sound figure means

Run103, on 182 course seconds: **43 of them had no block with sound at all** (at 90 to 100, 129
to 144, 179 to 181 s among others), and the note records that in earlier runs such seconds wrote
no `[audio-feed]` line, so every median taken so far left them out. Run47 had the same.

That is 24% of the course, and it cuts both ways:

- If those seconds are the game's own quiet — between music tracks — then in the seconds that
  do have music the game delivers roughly **100 of 188 blocks**, not 70. The deficit is about
  **1.9×**, not 2.7×, and every scored sound figure in the notes is low by about a third. The
  job-start target falls with it: 100 blocks a second is already 15,500 sound starts, and the
  gap to 29,000 is the same 1.9×.
- If they are stalls, the sound is worse than reported and there is a failure mode nothing has
  looked at — 10-second stretches with no audio at all are not the same problem as a block in
  three going missing.

Either way, **no further sound scoring is worth much until this is settled**, because the
denominator is unknown and the medians have been excluding the worst seconds.

### The check, at the desk, on data already taken

The branch already has the technique. The muted run established that the EA Layer 3 decoder
runs 2 jobs a block whether or not anything is heard, which means the decoder's job count is a
measure of the game *trying* rather than of sound coming out.

So: take run103's timeline and count `spudecealayer3` jobs a block separately over the 43
silent seconds and over the rest.

- Decoder running at its usual 2 jobs a block through the silent seconds → the game is trying
  and the chain is failing. They are stalls, and they are the worst of the problem.
- Decoder quiet or absent → those seconds are the game's own, the denominator is 139 seconds
  and not 182, and the deficit figure for the whole project needs correcting by about a third.

No run, no new code, and it decides how to read everything measured since 7 December.

## What I would do, in order

1. **The decoder check over run103's silent seconds.** At the desk, and it fixes the
   denominator for everything else.
2. **The broadcast toggle on the course.** It is the only lever that attacks the quantity the
   arithmetic says is binding, and the only one with a run in the record where the sound moved.
3. If the broadcast raises job starts and the sound follows, the question becomes how cheaply
   the concurrency can be bought — three kernels rather than six, idle-only, Pack Z8's scan
   keeping the cost down.
4. If job starts rise and the sound does not, say so loudly: the job-start ceiling is wrong and
   I would want to know which measurement to distrust.

What I am least sure of: whether offering one job to six kernels is safe in SSX's job manager,
or whether the six-way claim races in a way the single-group path does not. The 6 December run
did it for three minutes with "no fault in the game", which is encouraging but is not the same
as correct. That question belongs to whoever reads the claim path, not to me.

---

## Added 9 December, 08:40: both items answered, one prediction wrong

The branch ran both checks within the hour.

**The silent seconds are the game's own quiet** (commit 19692b3): each stretch fades out over
two seconds, the music stream keeps reading, and the mixer chain runs at its fastest inside one.
So sound is now scored over sounding seconds — 76 of 188 blocks a second, a 2.5× deficit. The
guess above that every figure was low by about a third was too generous; the correction is
small, but the denominator is now known.

**The broadcast added no job starts** (run106, commit 74cb24a). The prediction in this note was
30% or more, so that is wrong, and by this note's own test the job-start ceiling is not lifted
that way.

What the run found instead is the better result: the PPU job threads spend the stretches with
no SPU job **spinning on the reservation slot lock, about 90% of their samples, held by a thread
blocked on the lock-line lock.** A lock convoy. Parking that lock after a 20 µs spin took the
job threads' spin from 10% of samples to 0.3% and removed every stretch of 5 ms or more with no
SPU job running (run107). Sound 79 to 84 blocks a second, inside the window spread, and the park
is the default.

So the dispatch reading in this note holds — run107 then measured, directly, that of the 9.8 ms
a block with no sound job running, 8.5 ms have three or more of the six kernels free, and the
chain waits for its next job to be queued rather than for SPU capacity. The route to it was not
the one proposed here.

The arithmetic continues in `docs/hop-budget.md`, which decomposes the block's 16.8 ms and
corrects the hop-budget figure given in conversation (a 34 µs hop target, which wrongly treated
the jobs as free).
