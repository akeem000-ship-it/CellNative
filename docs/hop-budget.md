# What a block's 16.8 ms is made of, and the first sum that reaches 188 (9 December 2026)

Arithmetic over run107's park window, which is the first measurement in this project to say
where a block's time goes rather than where the cost is. Nothing here is a new measurement;
it is division over figures already in `CLAUDE.md`.

**It corrects an arithmetic claim I made an hour ago.** I said that with about 155 serial hops
a block, each hop has to come under 34 µs to fit 5.33 ms. That is wrong, because it treats the
jobs as free. The jobs are not free, and once they are counted the target is a different and
more reachable shape.

## The decomposition

Run107's park window, on the course:

- A block takes **16.8 ms** of real time (238 blocks in 4 s = 59.5 a second).
- A sound job is running for **7.0 ms** of it, **1.4 at a time**.
- **9.8 ms** have no sound job running at all, and of that, 8.5 ms have three or more of the
  six kernels free.
- Gaps of 150 µs or more between sound jobs account for **7.7 ms** a block; 5.5 ms of that ends
  with a `spumixer` and 1.7 with a `spusubmix`.

So:

| | a block | share |
|---|---|---|
| a sound job running | 7.0 ms | 42% |
| gaps of 150 µs or more | 7.7 ms | 46% |
| gaps under 150 µs | 2.1 ms | 12% |
| **total** | **16.8 ms** | |

Whole sound is a block every **5.33 ms**. The deficit is 16.8/5.33 = 3.2×, which matches the
2.5× measured on sounding seconds closely enough given that blocks are not made back to back
all the time.

## Why the hop budget alone is not the target

The 7.0 ms with a job running is a **floor**. Close every gap to zero and a block still takes
7.0 ms, which is 143 blocks a second — 76% of whole, not whole.

That is the correction. The two parts have to be taken together:

1. **Close most of the 9.8 ms of gaps** → about 143 blocks a second, from 76 today.
2. **Take about 24% off the 7.0 ms of running time** → 5.33 ms, which is whole.

Step 2 is the size of the PGO run already queued: its prediction is cycles a sound job 10 to
20% under run105's 115 thousand. Step 2 can also come from concurrency rather than cost —
1.4 jobs at a time becoming 1.85 does the same arithmetic — and the kernels are free, so the
room is there if the graph allows it.

**This is the first time in this project's record that two credible changes add up to 188.**
Every previous pair fell short by construction: six rounds of cheaper jobs attacked the 42%
while the 58% of gaps sat untouched, which is why 17.5% off a job's cycles moved the sound by
nothing measurable. Pack Z12 cut the 42% and the gaps simply grew into the space.

Worth being plain about the weak point: "close most of the gaps" is not "close all of them".
Some hop is irreducible, and 143 blocks a second assumes a perfection nobody gets. A realistic
half of the gaps plus PGO's middle case lands near 110 to 120 blocks a second — not whole, but
past the point where the sound is continuous for long stretches rather than broken in every
second.

## Where the gaps are, and the cheapest way at them

5.5 ms of the 7.7 ms of large gaps ends with a `spumixer` start, and 45 to 50% of those starts
come 25 to 75 µs after a PPU job thread is woken by a post. So the gaps are the chain waiting
for the PPU to hand out the next mixer job, one job at a time, through a round trip measured in
that window at **105 µs median, 166 at the 75th, 415 at the 90th**, split as job 23, event to
proxy 11, to its post 3, to a job thread running 15, **to the next job's start 43**.

Two routes, and they are not equally expensive to try.

### Route A: fewer hops, by handing out a run of jobs at once

155 hand-offs for one 5.33 ms block of audio is a hand-off every 34 µs of audio produced. The
branch's own reading of the long waits — "a serial run of tiny modifier jobs on one kernel" —
describes a shape that does not need a round trip per job: if the mixer jobs ready for a block
were queued as a run and a kernel could claim and work through them without going back to the
PPU between each, the hops collapse by whatever the run length is, and the 43 µs "job thread
running to the next job's start" is paid once instead of per job.

This needs nothing from the game. The claim path is the runtime's, the queue is the runtime's,
and the kernel is already running when the next job becomes available. It is the one lever that
attacks the 46% directly.

The risk to check first is ordering: if two jobs in a run are not independent, running them
back to back on one kernel changes the order the game's own graph expects. The branch has read
`func_0082E5A4` and the two queueing paths, so it is better placed than this note to say
whether a run is safe to hand out whole.

### Route B: the third of hops that already skip the proxy

> A third of the time between job starts (2,438 gaps, 522 µs each on average) has no event to
> the proxy in it, so no PPU round trip: the next job is released some other way (kernel to
> kernel, or queued by a PPU thread on its own). Not yet split further.

**That is an existence proof sitting in the data.** A third of the chain's hops already happen
without the 105 µs round trip. Whatever path those take is the model for the other two thirds,
and finding out what it is costs a read of the timeline rather than a run.

It also means the 105 µs median understates the spread of hop costs: some hops are already
cheap, and the average gap in that third is 522 µs, which is long. So those cheap-path hops are
not obviously fast — worth knowing which way that cuts before building on it.

I would split that third before Route A, because it is desk work and it may say that Route A is
already half-built.

## What would show this wrong

- **The 7.0 ms floor is wrong if the 1.4-at-a-time figure is an artifact** of how a job's start
  and end are matched in the timeline. If a job's run is being over-counted, the floor is lower
  and the gaps are a larger share still. Worth one check against the raw records.
- **Closing gaps and the sound not following.** The gaps are 58% of a block's time; if removing
  a large part of them does not raise blocks a second roughly in proportion, then the block rate
  is set by something that is not the chain's own wall time, and this decomposition is not the
  model. Run107 is weak evidence here in the right direction: it removed every stretch of 5 ms
  or more and the sound went 79 to 84, which is a real move inside the spread rather than
  against it.
- **PGO coming back with cycles unchanged**, which its own note lists. Then step 2 has to come
  from concurrency, and the question is why 1.4 and not 3 when the kernels are free.

## Order

1. Split the third of hops with no proxy event. Desk work, and it may change Route A.
2. PGO, already queued, which is step 2 on its own if it lands at its predicted 10 to 20%.
3. Route A, handing out a run of mixer jobs, after the ordering question is answered.

Together those are, for the first time, a route to whole sound rather than another cost removed
from a chain that then idles longer.
