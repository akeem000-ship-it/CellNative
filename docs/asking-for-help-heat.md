# Asking for help with heat (7 December 2026)

The post below was written for Reddit (r/EmulationOnAndroid, r/Android_Gaming) to ask for ideas
on heat. It is kept here so the numbers in it can be checked against `heat.md`, so a later ask
can start from it, and so anyone who answers can be pointed at the same facts.

Rules it follows, and any rewrite should too: no game files, keys or packs offered or asked for;
every number comes from a logged run; what has been tried says what the result was, including the
things that did nothing.

---

**Title:** SSX (PS3) recompiled into a native Android app: playable now, but the phone throttles
to a quarter clock in 35 seconds. Ideas on heat?

---

I've been building CellNative, a tool that statically recompiles a PS3 game you own into a native
Android app. It's built on ps3recomp: a Windows converter turns your own disc image into a pack,
and one phone app runs it. No game files, keys or packs are shared by anyone, and the converter
needs your own copy of the game.

Testing on a Galaxy Z Fold8 (Adreno 840), inner screen, with SSX.

**Where it's at**

- The game boots, plays its videos, gets through the menus, finishes the tutorial and loads into
  the first course, with sound.
- The tutorial runs around 28 fps, the 3D menu background about 13, the first course 4 to 5.
- Saving works now.
- The bug that blocked everything for days turned out to be dull: my runtime allowed only 256
  semaphores and SSX wants more. `sys_semaphore_create` failed, the game never checks the return,
  and every lock whose semaphore was missing let two threads into the same critical section. It
  corrupted the heap and died in a different place each run.

**The problem now is heat, and it's the only thing between this and smooth play**

- Ten to thirty-five seconds after launch the phone is at thermal level 4 ("critical") and stays
  there for the whole session. Skin sensor peaks around 49 C, the chip up to 70 C.
- Once there, the cores are held to roughly a quarter of their clock and the GPU's limit drops
  from 1300 MHz to 222 MHz. That's the stutter: the game isn't slow, the phone is being slowed.
- The load is about 4 cores out of 4.7 to 5.6 in use, nearly all of it the game's six SPU
  job-kernel threads. They never rest: 55 to 85% of a core each, in menus, in videos, in play.
- The sound engine is the reason they're busy. It mixes in 256-sample blocks, 188 a second, and
  each block is a chain of about 57 tiny SPU jobs. Each hand-off between jobs goes out to a PPU
  thread and back, so the kernels poll constantly.
- Power draw is about 10 W in the first minute; the phone can shed maybe 4 to 6 W.
- One oddity I can't get past: cores 0-5 stop 27,000 to 45,000 times a second, but every stop is
  shorter than the 560 us this chip needs to enter its deeper idle state, so they get 0 to 3% of
  their time in it. Half their time is spent halted at full-clock voltage, and the governor holds
  3.0 to 3.5 GHz for it.

**What I've already tried (one change at a time, logged)**

- No ADPF performance-hint session: no clear effect.
- Android game mode `standard` instead of `performance`: no change to when throttling starts.
- Sustained performance mode: this phone reports it isn't supported.
- Pinning the game off the two fastest cores (0-5 only): level 4 at 0:50 instead of 0:35, small
  gain at most.
- Capping the app's own clock with a `sched_setattr` uclamp: refused, EPERM. An app can't do this
  here.
- Samsung's performance service (perfsdk, CPU max): accepted, limited cores to about 2.9 GHz.
  This is the only thing that felt better to play, but it doesn't stop level 4 arriving.
- Render scale 75% (draw at 840x438 instead of 1280x720): GPU time per frame halved, no
  subjective improvement, heat unchanged.
- 20 fps cap: didn't lower the clocks at all.
- Fewer idle polls on the SPU kernels: halves CPU load but wrecks the sound, and the 3D scene
  alone still reaches level 4.
- Link to Windows off, Samsung's "Light" performance profile, various idle/sleep strategies for
  the job kernels: no useful gain.

**What I'm asking**

1. Has anyone found a way to make an Android app actually hold a lower clock? uclamp is refused,
   sustained performance mode is absent, and the SDK route is Samsung-specific and
   licence-encumbered. Is there anything else, or is "be less busy" the only lever?
2. Any trick to get cores into their deeper idle state when a workload is inherently bursty?
   Batching work into fewer, longer stops is my plan, but I'd like to hear from anyone who's
   measured this.
3. For emulators and recompilation projects generally: how do you handle a guest design that
   polls? RPCS3 has preferred-SPU-thread limits and polling-loop detection; I'm curious what
   actually worked on mobile.
4. Is about 10 W just beyond what a folding phone can shed, meaning the only real answer is doing
   less work per frame?

Everything measured is in `docs/heat.md` on the `heat-and-sound-work` branch, including a table of
33 phone runs with start temperatures, throttle timings, clocks and frame rates:
github.com/akeem000-ship-it/CellNative

Happy to run specific experiments if someone has a hypothesis worth testing.

---

## Before posting a version of this

- The heat work sits on the `heat-and-sound-work` branch. A reader who follows the link to `main`
  finds none of it, and `HELP-WANTED.md` on `main` still describes the state of 5 December. Merge,
  or point the link at the branch.
- Keep the "already tried" list current: an answer that repeats a test already run wastes the
  person who wrote it and the person who reads it.
