# Running a test without a person at the phone (spec, 8 December 2026)

A way for the agent to run a measurement on the phone end to end, safely, so that A/B tests
like the flat pixel program (`PS3RECOMP_VK_FLAT_PS`) can be run twice under identical
conditions without a person pressing anything.

The owner's constraint, from 7 December and unchanged: **he does not want a queue of runs that
depends on a script on the PC still being alive to stop the game.** "I dont want one missed
press and my phone is now running hot all day with no one to turn it off." So the stopping
has to live in the app, not in the harness, and the first runs happen with him watching.

This is a spec, not a plan of record. If a piece of it is wrong or there is a simpler way,
say so in `CLAUDE.md` and do that instead.

## Why not drive the menus with `adb shell input`

Tapping coordinates is the fragile approach the owner already rejected, for good reasons: a
tap lands on whatever is on screen at that moment, the menu layout and timing differ between
builds and temperatures, and a miss produces a run that looks complete and measures the wrong
thing. Worse, nothing in that design stops the game if the PC side dies.

There is a better seam, already in the code.

## The seam

`native/android_entry.cpp:108` declares the one function all guest input passes through:

```c
extern "C" void ps3recomp_touch_pad_set(unsigned buttons, unsigned lx, unsigned ly,
                                        unsigned rx, unsigned ry);
```

`Java_org_cellnative_player_GameActivity_nativeSetPad` (line 114) is its only caller: the
on-screen controls, as PS3 pad port 0, `CELL_PAD_CTRL_*` buttons with sticks 0 to 255 and 128
centred. Feeding that function from a file is the whole of the input automation. Nothing in
the runtime, the renderer or the guest has to change, and the replay is independent of what
the menu looks like.

It also gives the thing an A/B test needs more than it needs automation: **both runs get
byte-identical input**, so a difference in `[RSX gpu]` is the change under test and not a
different line taken down the course.

Settings need no new mechanism either. `android_entry.cpp:1602` reads
`CellNative/settings/<ID>.txt` from the phone's storage after the game's Extra settings, and
those win, so the harness pushes one file per run and changes nothing in the app.

## The four pieces

### 1. Record

`CELLNATIVE_INPUT_RECORD=<name>` — while the game runs, write every pad state to
`CellNative/input/<name>.pad` on the phone, one line per change:

```
# cellnative pad 1
# game BLUS30849
<ms> <buttons> <lx> <ly> <rx> <ry>
```

`<ms>` is milliseconds since the first guest frame, not since process start, so that a replay
lines up with the game's own timeline rather than with however long the pack took to load.
Write a line only when a value changes, plus one every second or so as a keepalive, so the
file stays small and a dropped tail is obvious.

The owner plays the sequence once, by hand, on the inner screen, from the save onto the first
course. That hand-played run is the script for every run after it.

### 2. Replay

`CELLNATIVE_INPUT_REPLAY=<name>` — read that file and call `ps3recomp_touch_pad_set` at each
timestamp, measured from the same origin. On-screen controls stay live (so a person can take
over), and anything they send wins for as long as they hold it, with a log line saying so,
because a run a person touched is not a clean run and the log should say which.

Log at the start what was loaded: `[input] replay <name>: N events, M ms` — and at the end
whether it ran out, `[input] replay finished at M ms`. A run whose log lacks the finish line
did not complete its script and its numbers are discarded, not averaged.

### 3. Self-exit

`CELLNATIVE_RUN_SECONDS=<n>` — at `n` seconds of guest time, flush the log, finish the file
and exit cleanly, with `[run] complete after <n>s`.

This is the piece that matters most. **The app ends itself.** A crashed harness, a pulled
cable, a PC that went to sleep — none of them leave the game running, because nothing outside
the app is responsible for stopping it.

Clean exit, not `_exit`: the log has to be complete and the pack's files closed, since the
measurement is the log.

### 4. Thermal abort

The app already reads the throttle level and the headroom for `[heat]`
(`AThermal_getCurrentThermalStatus`, `AThermal_getThermalHeadroom`). Two limits, both off by
default:

- `CELLNATIVE_ABORT_LEVEL=<n>` with `CELLNATIVE_ABORT_LEVEL_SECONDS=<s>`: the level has been
  at or above `n` continuously for `s` seconds.
- `CELLNATIVE_ABORT_HEADROOM=<f>`: the headroom has reached `f`.

Either one: `[run] aborted hot at <t>s, level <n>, headroom <f>`, then the same clean exit as
above. A phone that is cooking stops, and the log says why, so an aborted run is not silently
counted as a short one.

Note that a hot abort is a *result*, not only a safety measure — the time at which it fires is
itself a measurement, and two builds that abort at different times have told you something.

## The harness on the PC

With those four, the loop is dumb enough to trust. Per run:

1. Read the phone's temperature; if it is above the start target, wait, and give up on the
   whole queue if it has not come down within a few minutes.
2. Push the settings file for this run and, if it changed, the pack.
3. `adb shell am force-stop org.cellnative.app`, then launch.
4. Wait for the process to go away, with a hard timeout well past `CELLNATIVE_RUN_SECONDS`
   (say double). If the timeout fires, force-stop, mark the run failed and stop the queue —
   that means a piece above did not work and running more is not the answer.
5. Pull the log. Check for `[run] complete`, `[input] replay finished`, and that the scene was
   reached at all (for the first course: the heavy passes in `[RSX gpu]`). Any missing, the
   run is discarded with a reason, not averaged in.
6. Wait for the cooldown target before the next one.

Caps, all of them: a maximum number of runs, a maximum wall clock for the queue, and a stop on
the first failed run rather than pressing on. A queue that gives up early is doing its job.

## What this does not remove

- **The owner records the sequence once**, by hand.
- **He watches the first two runs.** Until the app has twice stopped itself on time, nothing
  here is proven, and the whole design rests on that.
- **The runs are on USB, so the phone is charging**, which is itself a heat source: `heat.md`
  has runs starting hot for that reason. It is a constant across A and B so comparisons hold,
  but the absolute temperatures do not compare with a run off the cable. Say so in any result
  that quotes a temperature.
- `adb shell svc power stayon usb` keeps the screen on while charging, which a queue needs.
  Put it back afterwards.

## Build order, and what proves each piece

1. **Self-exit.** On its own, with no replay: a run that stops itself at 60 seconds. This is
   the safety floor and everything else waits behind it.
2. **Thermal abort.** Provoke it with a low `CELLNATIVE_ABORT_LEVEL` so it fires early on
   purpose, and check the log carries the reason and the log file is complete.
3. **Record**, then read the file back by eye: the button values should match the sequence a
   person played, and the timestamps should be plausible.
4. **Replay.** The test that it works: two replay runs of the same script, from the same start
   temperature, with no change in between. The frame counts and the pass list should match
   closely. If they do not, the replay is not deterministic enough for an A/B test and
   something above is wrong — say so rather than using it.
5. Only then the harness, and only then the flat pixel program A/B.

Step 4 is the acceptance test for the whole idea. Two identical runs that do not agree mean
the replay cannot carry a comparison, however well the rest works.

## Where this gets used first

The flat pixel program test in `docs/heat-hardware.md`: A without `PS3RECOMP_VK_FLAT_PS`, B
with `PS3RECOMP_VK_FLAT_PS=all`, same script, same start temperature, compared at the same GPU
clock limit. That test is why this exists — its whole value is in the two runs being the same
run twice, which hand-played runs cannot be.

Note the conflict to settle before running it: the flat-PS plan in `heat-hardware.md` says to
run without the 75% scale so the passes compare with run46, and the present-thread run in
`CLAUDE.md` keeps the scale. One run cannot be both the control and the scaled comparison.
