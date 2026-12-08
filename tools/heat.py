#!/usr/bin/env python3
"""How hot the phone gets during a run, and what was loading it.

  heat.py watch [-o SAMPLES.csv] [--every 10]
      With the phone on USB: every 10 s, ask the phone for its temperatures (the
      processor, the skin, the battery ...), its throttle level, how far the CPU and GPU
      clocks are held down, and the battery's state. One CSV row per sample. Start it
      before or during a game; it stops when the game exits. Reads only; nothing on the
      phone is changed.
      The last columns say what the cores did since the sample before, per group of cores
      that share a clock (from the kernel's own counters, so the whole phone, not only
      the game): idleN_busy, idleN_wfi and idleN_deep are the share of the cores' time
      spent running, dozing (a core that stopped for less than about half a millisecond
      stays powered: "WFI") and in the deeper idle state; idleN_naps is how often a core
      of the group went idle, per second; clkN_mean_MHz is the clock averaged over the
      time, clkN_floor_MHz the lowest clock the system allows the group right now.
      After them, deep_cpuN: each core's own share of time in its deeper idle state.
      --process NAME follows another program instead (another emulator, for a comparison):
      it counts as running while a process of that name exists.

  heat.py report LOG [SAMPLES.csv] [--every 60] [--zero EPOCH]
      A table over the run: heat next to load. Heat comes from the log's own [heat]
      lines and, when given, from the samples of `watch`. Load comes from the log:
      frame rate ([RSX FPS]), CPU use ([cpu]) and GPU time per frame ([RSX gpu]).
      Ends with one line to copy into docs/heat.md.

The log counts seconds from the game's start; the samples carry the time of day. The
[heat] lines carry both, which is how the two are lined up. For a log without [heat]
lines (an older pack) give --zero: the time of day, in epoch seconds, at which the
game started.

What a throttle level means on this phone is in docs/heat.md.
"""
import argparse
import csv
import datetime
import os
import re
import subprocess
import sys
import time

PACKAGE = "org.cellnative.app"

# One round trip per sample. Each part is introduced by a line starting with '@'.
_PROBE = (
    "echo @time $(date +%s); "
    # A game runs in a process of its own, next to the app's library screen; it is
    # running when that process has the game's threads (named ppu ... and spu ...).
    "p=$(pidof " + PACKAGE + ":game); echo @pid $p; "
    "echo @game $([ -n \"$p\" ] && ps -T -p $p -o CMD 2>/dev/null | grep -c -E '^(ppu |spu)'); "
    "echo @thermal; dumpsys thermalservice; "
    "echo @battery; dumpsys battery | head -40; "
    "echo @cpu; for d in /sys/devices/system/cpu/cpufreq/policy*; do "
    "echo $(cat $d/related_cpus | tr ' ' ,) $(cat $d/scaling_cur_freq) "
    "$(cat $d/scaling_max_freq) $(cat $d/cpuinfo_max_freq); done; "
    "echo @gpu; cat /sys/class/kgsl/kgsl-3d0/max_gpuclk 2>/dev/null; "
    # Counters that only grow; `watch` takes the difference between two samples.
    "echo @up $(cut -d' ' -f1 /proc/uptime); "
    "echo @clk; for d in /sys/devices/system/cpu/cpufreq/policy*; do "
    "echo P $(cat $d/related_cpus | tr ' ' ,) $(cat $d/scaling_min_freq); "
    "cat $d/stats/time_in_state 2>/dev/null; done; "
    "echo @idle; for c in /sys/devices/system/cpu/cpu[0-9]*; do for s in $c/cpuidle/state*; do "
    "echo ${c##*cpu} ${s##*state} $(cat $s/time $s/usage 2>/dev/null); done; done; "
    "echo @end"
)


# watch --process NAME: follow another program's process (another emulator, for a comparison)
# instead of CellNative's game process.
_OTHER = None


def _probe():
    """One sample as a dict, or None when the phone did not answer."""
    try:
        probe = _PROBE
        if _OTHER:      # another program's process: it runs while the process exists
            probe = probe.replace("pidof " + PACKAGE + ":game", "pidof " + _OTHER).replace(
                "ps -T -p $p -o CMD 2>/dev/null | grep -c -E '^(ppu |spu)'", "echo 1")
        r = subprocess.run(["adb", "shell", probe], capture_output=True, text=True,
                           timeout=25, errors="replace")
    except (OSError, subprocess.TimeoutExpired):
        return None
    if r.returncode != 0 or "@end" not in r.stdout:
        return None
    parts, name = {}, None
    for line in r.stdout.replace("\r", "").split("\n"):
        if line.startswith("@"):
            head = line[1:].split(" ", 1)
            name = head[0]
            parts[name] = [head[1]] if len(head) > 1 and head[1] else []
        elif name:
            parts[name].append(line)
    s = {}
    try:
        s["wall"] = int(parts["time"][0])
    except (KeyError, IndexError, ValueError):
        return None
    try:
        s["game"] = 1 if int((parts.get("game") or ["0"])[0]) > 0 else 0
    except ValueError:
        s["game"] = 0
    # The thermal service: the level, then what each sensor reads now.
    current = False
    for line in parts.get("thermal", []):
        m = re.match(r"Thermal Status: (\d+)", line)
        if m:
            s["status"] = int(m.group(1))
        if line.startswith("Current temperatures from HAL"):
            current = True
            continue
        if current:
            m = re.search(r"mValue=([-\d.]+), mType=\d+, mName=(\w+)", line)
            if m:
                s["t_" + m.group(2)] = float(m.group(1))
            elif not line.startswith("\t"):
                current = False
    # The battery: what feeds the phone, and what flows in or out of the battery.
    fed = []
    for line in parts.get("battery", []):
        m = re.match(r"\s*(AC|USB|Wireless|Dock) powered: true", line)
        if m:
            fed.append(m.group(1).lower())
        m = re.match(r"\s*(level|voltage|current now): (-?\d+)\s*$", line)
        if m:
            s[{"level": "level", "voltage": "battery_mV",
               "current now": "battery_uA"}[m.group(1)]] = int(m.group(2))
    s["fed_by"] = "+".join(fed) if fed else "battery"
    # CPU clocks: where each group of cores runs now, and the most it is allowed,
    # as a share of what the cores can do. Below 100 the phone is holding them down.
    for line in parts.get("cpu", []):
        f = line.split()
        if len(f) == 4 and f[1].isdigit() and f[2].isdigit() and f[3].isdigit() and int(f[3]):
            cores = f[0].split(",")
            key = cores[0] if len(cores) == 1 else cores[0] + "-" + cores[-1]
            s["cpu%s_MHz" % key] = int(f[1]) // 1000
            s["cpu%s_cap" % key] = round(100.0 * int(f[2]) / int(f[3]))
    for line in parts.get("gpu", []):
        if line.strip().isdigit():
            s["gpu_cap_MHz"] = int(line) // 1000000
    s["_raw"] = _counters(parts)
    return s


def _group_key(cores):
    return cores[0] if len(cores) == 1 else cores[0] + "-" + cores[-1]


def _counters(parts):
    """The kernel's running counts, as read: the phone's uptime, per group of cores the
    clock floor and the time spent at each clock, per core the time and the number of
    visits in each idle state."""
    raw = {"up": None, "groups": {}, "idle": {}}
    try:
        raw["up"] = float(parts["up"][0])
    except (KeyError, IndexError, ValueError):
        pass
    g = None
    for line in parts.get("clk", []):
        f = line.split()
        if len(f) == 3 and f[0] == "P" and f[2].isdigit():
            g = {"cores": f[1].split(","), "floor": int(f[2]), "at": {}}
            raw["groups"][_group_key(g["cores"])] = g
        elif g is not None and len(f) == 2 and f[0].isdigit() and f[1].isdigit():
            g["at"][int(f[0])] = int(f[1])          # kHz: hundredths of a second there
    for line in parts.get("idle", []):
        f = line.split()
        if len(f) == 4 and all(x.isdigit() for x in f):
            raw["idle"][(f[0], int(f[1]))] = (int(f[2]), int(f[3]))     # microseconds, visits
    return raw


def _between(prev, cur):
    """What the cores did between two samples, per group of cores: columns for the CSV.
    Every column is there from the first row on (empty until there are two samples)."""
    out = {}
    dt = None
    if prev and prev.get("up") is not None and cur.get("up") is not None:
        dt = cur["up"] - prev["up"]
    for key, g in sorted(cur["groups"].items()):
        out["clk%s_floor_MHz" % key] = g["floor"] // 1000
        names = ["clk%s_mean_MHz" % key] + ["idle%s_%s" % (key, n) for n in ("busy", "wfi", "deep", "naps")]
        for n in names:
            out[n] = ""
        if not dt or dt <= 0:
            continue
        before = prev["groups"].get(key)
        if before:
            spent = {khz: n - before["at"].get(khz, 0) for khz, n in g["at"].items()}
            total = sum(v for v in spent.values() if v > 0)
            if total > 0:
                out[names[0]] = round(sum(khz * v for khz, v in spent.items() if v > 0) / total / 1000.0)
        wfi = deep = naps = 0
        known = True
        for core in g["cores"]:
            states = [k for k in cur["idle"] if k[0] == core]
            if not states or any(k not in prev["idle"] for k in states):
                known = False
                break
            for k in states:
                us = cur["idle"][k][0] - prev["idle"][k][0]
                naps += cur["idle"][k][1] - prev["idle"][k][1]
                if k[1] == 0:
                    wfi += us
                else:
                    deep += us
        if known:
            all_us = dt * 1e6 * len(g["cores"])
            out[names[2]] = round(100.0 * wfi / all_us, 1)
            out[names[3]] = round(100.0 * deep / all_us, 1)
            out[names[1]] = round(max(0.0, 100.0 - 100.0 * (wfi + deep) / all_us), 1)
            out[names[4]] = round(naps / dt)
    # Each core's share of time in its deeper idle state (the group's columns above average them,
    # which hides a core that has no game thread on it). Last columns, so the others keep their places.
    for core in sorted({c for g in cur["groups"].values() for c in g["cores"]}, key=int):
        name = "deep_cpu%s" % core
        out[name] = ""
        if not dt or dt <= 0:
            continue
        states = [k for k in cur["idle"] if k[0] == core and k[1] != 0]
        if states and all(k in prev["idle"] for k in states):
            us = sum(cur["idle"][k][0] - prev["idle"][k][0] for k in states)
            out[name] = round(100.0 * us / (dt * 1e6), 1)
    return out


def watch(args):
    global _OTHER
    _OTHER = args.process
    out = args.out
    rows, cols, seen_game, misses, gone = 0, None, False, 0, 0
    before = None                            # the counters of the sample before
    f = open(out, "w", newline="", encoding="utf-8")
    w = None
    print("sampling every %d s into %s" % (args.every, out), flush=True)
    try:
        while True:
            t0 = time.time()
            s = _probe()
            if s is None:
                misses += 1
                if misses == 1:
                    print("the phone does not answer (unplugged?); still trying", flush=True)
                if misses * args.every > 600:
                    print("no answer for 10 minutes; stopping", flush=True)
                    break
            else:
                misses = 0
                raw = s.pop("_raw")
                did = _between(before, raw)
                before = raw
                if w is None:
                    # The columns of what the cores did go last, so the older ones stay
                    # where they were.
                    cols = ["wall", "clock", "game", "status"] + sorted(
                        k for k in s if k not in ("wall", "game", "status")) + sorted(
                        did, key=lambda k: (k.startswith("deep_cpu"), len(k), k))
                    w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
                    w.writeheader()
                s.update(did)
                s["clock"] = datetime.datetime.fromtimestamp(s["wall"]).strftime("%H:%M:%S")
                w.writerow(s)
                f.flush()
                rows += 1
                if s["game"]:
                    if not seen_game:
                        print("the game is running (%s)" % s["clock"], flush=True)
                    seen_game, gone = True, 0
                elif seen_game and not args.keep_going:
                    gone += 1
                    if gone >= 3:            # three samples in a row without it
                        print("the game has exited; %d samples" % rows, flush=True)
                        break
                elif not seen_game and rows * args.every > args.wait and not args.keep_going:
                    print("no game was started within %d s; stopping" % args.wait, flush=True)
                    break
            time.sleep(max(1.0, args.every - (time.time() - t0)))
    except KeyboardInterrupt:
        print("stopped; %d samples" % rows)
    finally:
        f.close()
    return 0


# ---- report -------------------------------------------------------------------------

_NUM = r"(-?\d+(?:\.\d+)?)"


def read_log(path):
    """The log as timed records. The [heat] lines say the time and date the lines between
    them. A log without them is dated by its [cpu] lines, printed every 5 s. (The
    [audio-peak] lines count sound played, which falls behind when the sound stutters.)"""
    recs = []            # (kind, line number, dict)
    anchors = []         # (line number, game seconds), from the [heat] lines
    zero = None          # epoch seconds of game second 0, from a [heat] line
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        for n, line in enumerate(fh):
            if not line.startswith("["):
                continue
            if line.startswith("[heat]"):
                d = {}
                m = re.match(r"\[heat\] (\d+) s \(", line)
                if not m:
                    continue                 # the line that lists the phone's levels
                d["s"] = int(m.group(1))
                anchors.append((n, d["s"]))
                m = re.search(r"\bepoch (\d+)", line)
                if m and "s" in d and zero is None:
                    zero = int(m.group(1)) - d["s"]
                for key, pat in (("battery", r"battery " + _NUM + " C"),
                                 ("status", r"level (\d)"), ("headroom", r"headroom " + _NUM),
                                 ("watts", r"\b" + _NUM + " W from the battery")):
                    m = re.search(pat, line)
                    if m:
                        d[key] = float(m.group(1))
                caps = [int(c) for c in re.findall(r"held to (\d+)%", line)]
                if "at full clock" in line:
                    caps.append(100)
                if caps:
                    d["cap"] = min(caps)
                recs.append(("heat", n, d))
            elif line.startswith("[RSX FPS]"):
                d = {}
                # display= is pictures presented a second, guest= the game's own flips; the screen is
                # what the player sees (they differed when frames were dropped or doubled)
                for key, pat in (("fps", r"display=" + _NUM), ("gpu_wait", r"gpu_wait_ms=" + _NUM)):
                    m = re.search(pat, line)
                    if m:
                        d[key] = float(m.group(1))
                recs.append(("fps", n, d))
            elif line.startswith("[RSX gpu]"):
                m = re.match(r"\[RSX gpu\] " + _NUM + " ms a frame", line)
                if m:
                    recs.append(("gpu", n, {"gpu_ms": float(m.group(1))}))
            elif line.startswith("[cpu] total"):
                m = re.match(r"\[cpu\] total " + _NUM + "% of one core: (.*)", line)
                if m:
                    d = {"cpu": float(m.group(1)), "threads": {}}
                    for item in m.group(2).split(" | "):
                        mm = re.match(r"(.+) (\d+)%\s*$", item)
                        if mm:
                            d["threads"][mm.group(1)] = float(mm.group(2))
                    recs.append(("cpu", n, d))
    # Date every record: between two lines that say the time, by position.
    if not anchors:
        k = 0
        for kind, n, d in recs:      # no clock in the log: count the 5 s [cpu] lines
            if kind == "cpu":
                k += 1
            d["t"] = k * 5.0
    else:
        anchors.sort()
        import bisect
        lines = [a[0] for a in anchors]
        for kind, n, d in recs:
            i = bisect.bisect_right(lines, n)
            if i == 0:
                d["t"] = float(anchors[0][1])
            elif i == len(anchors):
                d["t"] = float(anchors[-1][1])
            else:
                (n0, s0), (n1, s1) = anchors[i - 1], anchors[i]
                d["t"] = s0 + (s1 - s0) * (n - n0) / float(max(1, n1 - n0))
    return recs, zero


def _group(name):
    """Which part of the work a thread belongs to, from its name."""
    low = name.lower()
    if low.startswith("spu"):
        return "SPU"             # the game's SPU threads (job programs)
    if low.startswith("ppu "):
        return "PPU"             # the game's own threads
    if low.startswith("rsx") or low.startswith("vk"):
        return "renderer"        # this app's Vulkan renderer
    return "other"


def _mean(xs):
    xs = [x for x in xs if x is not None]
    return sum(xs) / len(xs) if xs else None


def _fmt(v, f="%.0f"):
    return "-" if v is None else f % v


def report(args):
    recs, zero = read_log(args.log)
    if args.zero is not None:
        zero = args.zero
    samples = []
    if args.samples:
        with open(args.samples, newline="", encoding="utf-8") as fh:
            for row in csv.DictReader(fh):
                samples.append(row)
        if zero is None:
            sys.exit("this log has no [heat] lines, so the samples cannot be lined up with "
                     "it: give --zero EPOCH (the time of day the game started)")
    end = max([d["t"] for _, _, d in recs] or [0])
    step = args.every
    nb = int(end // step) + 1
    b = [dict(fps=[], gpu_wait=[], gpu_ms=[], cpu=[], grp={}, skin=[], ap=[], bat=[],
              status=[], cap=[], gcap=[], watts=[]) for _ in range(nb)]

    from_headroom = [False]
    level_at = []        # (seconds into the run, throttle level), from the log and the samples

    def at(t):
        return b[min(nb - 1, max(0, int(t // step)))]

    for kind, n, d in recs:
        k = at(d["t"])
        if kind == "fps":
            k["fps"].append(d.get("fps"))
            k["gpu_wait"].append(d.get("gpu_wait"))
        elif kind == "gpu":
            k["gpu_ms"].append(d["gpu_ms"])
        elif kind == "cpu":
            k["cpu"].append(d["cpu"])
            g = {}
            for name, pct in d["threads"].items():
                g[_group(name)] = g.get(_group(name), 0.0) + pct
            for name, pct in g.items():
                k["grp"].setdefault(name, []).append(pct)
        elif kind == "heat":
            for key, to in (("battery", "bat"), ("status", "status"),
                            ("cap", "cap"), ("watts", "watts")):
                if key in d:
                    k[to].append(d[key])
            if "status" in d:
                level_at.append((d["t"], d["status"]))
            if "headroom" in d and not args.samples:
                # Android counts 30 C from headroom 0.0 to 1.0 (severe throttling).
                k["skin"].append(args.severe_at - 30.0 * (1.0 - d["headroom"]))
                from_headroom[0] = True
    for row in samples:
        try:
            t = int(row["wall"]) - zero
        except (KeyError, ValueError):
            continue
        if t < 0 or t > end + step:
            continue
        k = at(t)

        def num(col):
            v = row.get(col, "")
            try:
                return float(v)
            except (TypeError, ValueError):     # a short row gives None
                return None
        for col, to in (("t_SKIN", "skin"), ("t_AP", "ap"), ("t_BAT", "bat"), ("status", "status"),
                        ("gpu_cap_MHz", "gcap")):
            v = num(col)
            if v is not None:
                k[to].append(v)
                if to == "status":
                    level_at.append((t, v))
        caps = [num(c) for c in row if c.startswith("cpu") and c.endswith("_cap")]
        caps = [c for c in caps if c is not None]
        if caps:
            k["cap"].append(min(caps))
        if row.get("fed_by") == "battery":
            ua, mv = num("battery_uA"), num("battery_mV")
            if ua is not None and mv is not None:
                k["watts"].append(abs(ua) * mv / 1e9)

    grps = [g for g in ("SPU", "PPU", "renderer", "other")
            if any(g in k["grp"] for k in b)]
    head = ["time", "skin C", "chip C", "batt C", "level", "CPU cap", "GPU cap", "W",
            "fps", "GPU ms", "CPU %"] + grps
    rows = []
    for i, k in enumerate(b):
        if not (k["fps"] or k["cpu"] or k["skin"]):
            continue
        t = i * step
        rows.append(["%d:%02d" % (t // 60, t % 60),
                     _fmt(max(k["skin"]) if k["skin"] else None, "%.1f"),
                     _fmt(max(k["ap"]) if k["ap"] else None, "%.1f"),
                     _fmt(max(k["bat"]) if k["bat"] else None, "%.1f"),
                     _fmt(max(k["status"]) if k["status"] else None),
                     _fmt(min(k["cap"]) if k["cap"] else None, "%.0f%%"),
                     _fmt(min(k["gcap"]) if k["gcap"] else None),
                     _fmt(_mean(k["watts"]), "%.1f"),
                     _fmt(_mean(k["fps"]), "%.0f"), _fmt(_mean(k["gpu_ms"]), "%.0f"),
                     _fmt(_mean(k["cpu"]))] + [_fmt(_mean(k["grp"].get(g, []))) for g in grps])
    width = [max(len(head[c]), max([len(r[c]) for r in rows] or [0])) for c in range(len(head))]
    print("  ".join(h.rjust(width[c]) for c, h in enumerate(head)))
    for r in rows:
        print("  ".join(v.rjust(width[c]) for c, v in enumerate(r)))
    print()
    print("CPU %: of one core, all threads; then the game's SPU threads, its PPU threads and "
          "the renderer. GPU ms: GPU time for one frame. CPU cap: the lowest share of full "
          "clock any group of cores was allowed. Level: 0 none, 1 light, 2 moderate, 3 severe, "
          "4 critical.")
    if from_headroom[0]:
        print("Skin C is worked out from the headroom, taking severe throttling to start at "
              "%.0f C (--severe-at); the phone on USB with `heat.py watch` gives the real "
              "reading." % args.severe_at)

    # One line for docs/heat.md.
    allskin = [v for k in b for v in k["skin"]]
    first = {}           # when each level was first seen, to the sample and not to the row
    for t, s in sorted(level_at):
        for lv in range(1, int(s) + 1):
            first.setdefault(lv, int(max(0, t)))
    print()
    if allskin:
        print("skin %.1f -> %.1f C (peak %.1f) over %d min" %
              (allskin[0], allskin[-1], max(allskin), end // 60), end="")
    else:
        print("no temperature in this log (%d min)" % (end // 60), end="")
    if first:
        print("; " + ", ".join("level %d at %d:%02d" % (lv, t // 60, t % 60)
                               for lv, t in sorted(first.items())), end="")
    w = _mean([v for k in b for v in k["watts"]])
    if w is not None:
        print("; %.1f W from the battery" % w, end="")
    print("; mean %s fps on the screen, CPU %s%%, GPU %s ms a frame" % (
        _fmt(_mean([v for k in b for v in k["fps"]])),
        _fmt(_mean([v for k in b for v in k["cpu"]])),
        _fmt(_mean([v for k in b for v in k["gpu_ms"]]))))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("watch", help="sample the phone over USB while the game runs")
    w.add_argument("-o", "--out", default="heat-%s.csv" % time.strftime("%Y%m%d-%H%M%S"))
    w.add_argument("--every", type=int, default=10, help="seconds between samples")
    w.add_argument("--wait", type=int, default=3600,
                   help="give up when no game has been started after this many seconds")
    w.add_argument("--keep-going", action="store_true", help="do not stop when the game exits")
    w.add_argument("--process", default=None,
                   help="follow this process instead of CellNative's game (e.g. another emulator's "
                        "package name); it counts as running while the process exists")
    w.set_defaults(fn=watch)
    r = sub.add_parser("report", help="heat next to load, over a run")
    r.add_argument("log")
    r.add_argument("samples", nargs="?")
    r.add_argument("--every", type=int, default=60, help="seconds per row")
    r.add_argument("--zero", type=int, default=None,
                   help="epoch seconds at which the game started (logs without [heat] lines)")
    r.add_argument("--severe-at", type=float, default=45.0,
                   help="skin temperature at which this phone's severe throttling starts "
                        "(45 on the Galaxy Z Fold8; see docs/heat.md)")
    r.set_defaults(fn=report)
    args = ap.parse_args()
    return args.fn(args)


if __name__ == "__main__":
    sys.exit(main())
