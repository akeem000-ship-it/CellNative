"""score_runq_test.py LOG FTRACE_LOGOS FTRACE_3D: score "the one test" in CLAUDE.md ("One conclusion",
7 December) against the predictions written down before it ran.

LOG is the run's log (it must have `[runq]` lines, from native/android_entry.cpp), FTRACE_LOGOS the
timeline's first window (in the logos, ftrace-<TITLE>.txt) and FTRACE_3D its second (in the 3D scene,
the ".2" file). `--at-3d SECONDS` after them takes the run-queue figures for the 3D scene from
around that time instead (when the timeline's window missed the scene). Run with python -I from the repository (it runs tools/ftrace_hops.py and
tools/ftrace_perblock.py beside it).

The predictions, as written (nothing here may be changed after the run):
  Explanation 1, hand-off bound, demand set by the scene (all four must hold):
    a. in the 3D scene each hand-out thread (the proxy, both job threads, the Audio Job Thread)
       waits for a core less than 30 ms a second, and each SPU kernel less than 60 ms a second;
    b. job starts in the 3D window 15,000 to 19,000 a second, if the cores are held to 55% or more;
    c. 145 to 160 sound jobs a block in the 3D window;
    d. the round trip's median in the 3D window within 15% of the logos window's.
  Explanation 3, run-queue wait: the four hand-out threads together wait 200 ms a second or more in
    the 3D scene, and more there than in the logos.
  What would change my mind (any one):
    - a hand-out thread waiting 100 ms a second or more;
    - the step from "job thread running" to "next job starts" growing with 1/clock (clock bound);
    - a 3D window at full clock with 150 blocks or more.
"""
import os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
HANDOUT = ("Job Manager", "Job Thread", "Audio Job")


def is_handout(name):
    """The four hand-out threads of the predictions: the proxy ("Job Manager"), both job threads and
    the Audio Job Thread. The log's `*` also marks other threads with "Audio" in their name
    (SDLAudioP2, EAAudioCore), which the predictions do not cover."""
    return name.endswith("*") and any(h in name for h in HANDOUT)


def run_tool(name, *args):
    out = subprocess.run([sys.executable, "-I", os.path.join(HERE, name)] + list(args),
                         capture_output=True, text=True, encoding="utf-8", errors="replace")
    return out.stdout


def window_start_s(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        for l in f:
            m = re.search(r"start_us=([\d.]+)", l)
            if m:
                return float(m.group(1)) / 1e6
            if not l.startswith("#"):
                break
    return None


def read_log(log):
    """[runq] rows with the time of the last `[audio-feed] N s` or `[heat] N s` line before them;
    [heat] clock limits for cores 0-5 by time."""
    t, runq, heat = 0.0, [], []
    for l in open(log, encoding="utf-8", errors="replace"):
        m = re.match(r"\[(?:audio-feed|heat)\] (\d+) s", l)
        if m:
            t = float(m.group(1))
        if l.startswith("[heat] "):
            m = re.search(r"cores 0-5 (?:held to (\d+)%|at full clock)", l)
            if m:
                heat.append((t, float(m.group(1)) if m.group(1) else 100.0))
        if l.startswith("[runq] ms a second"):
            body = l.split("):", 1)[1] if "):" in l else ""
            rows = []
            for item in body.split(" | "):
                m = re.match(r"\s*(.+?) ([\d.]+) \(ran ([\d.]+)\)\s*$", item)
                if m:
                    rows.append((m.group(1), float(m.group(2)), float(m.group(3))))
            runq.append((t, rows))
    return runq, heat


def clock_at(heat, t):
    best = None
    for ht, pct in heat:
        if best is None or abs(ht - t) < abs(best[0] - t):
            best = (ht, pct)
    return best[1] if best else None


def runq_near(runq, t, span=10.0):
    """Mean wait (ms a second) per thread over the [runq] lines within span s of t."""
    acc, n = {}, {}
    for rt, rows in runq:
        if abs(rt - t) > span:
            continue
        seen = {}
        for name, w, _ in rows:
            seen[name] = seen.get(name, 0) + 1          # two threads may share a name ("Job Thread ")
            if seen[name] > 1:
                name = "%s#%d" % (name[:-1], seen[name]) + "*" if name.endswith("*") else "%s#%d" % (name, seen[name])
            acc[name] = acc.get(name, 0.0) + w
            n[name] = n.get(name, 0) + 1
    return {k: acc[k] / n[k] for k in acc}


def hops(path, log):
    s = run_tool("ftrace_hops.py", path, log)
    out = {}
    for l in s.splitlines():
        m = re.match(r"\s+(  whole round trip|5 job thread running)\D*?(\d+)\s+(\d+)\s+(\d+)", l)
        if m:
            out["round" if "whole" in m.group(1) else "step5"] = float(m.group(2))
    return out


def perblock(path, log):
    s = run_tool("ftrace_perblock.py", path, log)
    m = re.search(r"blocks (\d+); sound jobs \d+ \((\d+) a block.*?, ([\d]+) a second", s)
    return (int(m.group(1)), float(m.group(2)), float(m.group(3))) if m else None


def main(log, f_logos, f_3d, at_3d=None):
    runq, heat = read_log(log)
    if not runq:
        sys.exit("no [runq] lines in %s: the run is not the one test (or schedstat was missing)" % log)
    verdict = []

    def say(ok, text):
        verdict.append(ok)
        print("  %-4s %s" % ({True: "yes", False: "NO", None: "n/a"}[ok], text))

    t_l, t_3 = window_start_s(f_logos), window_start_s(f_3d)
    c_l, c_3 = clock_at(heat, t_l or 0), clock_at(heat, t_3 or 0)
    print("windows: logos at %.0f s (cores 0-5 held to %s%%), 3D at %.0f s (%s%%)"
          % (t_l or -1, c_l, t_3 or -1, c_3))
    rq_l, rq_3 = runq_near(runq, t_l or 0), runq_near(runq, t_3 or 0)
    if at_3d is not None:      # the timeline's second window missed the 3D scene: run-queue figures from there
        rq_3 = runq_near(runq, at_3d, 30.0)
        print("run-queue figures for the 3D scene taken at %.0f s (+-30 s), not at the timeline's window; "
              "b, c and d below still come from the timeline's window" % at_3d)
    hand_3 = {k: v for k, v in rq_3.items() if is_handout(k)}
    hand_l = {k: v for k, v in rq_l.items() if is_handout(k)}
    spu_3 = {k: v for k, v in rq_3.items() if k.startswith("spu")}
    print("run-queue wait in the 3D scene, ms a second: " +
          ", ".join("%s %.1f" % kv for kv in sorted(rq_3.items(), key=lambda kv: -kv[1])[:12]))
    hb_l, hb_3 = perblock(f_logos, log), perblock(f_3d, log)
    ho_l, ho_3 = hops(f_logos, log), hops(f_3d, log)
    print("logos: %s; hops %s" % (hb_l, ho_l))
    print("3D:    %s; hops %s" % (hb_3, ho_3))

    print("Explanation 1 (hand-off bound, the scene sets the demand):")
    say(bool(hand_3) and max(hand_3.values()) < 30 and (not spu_3 or max(spu_3.values()) < 60),
        "a. hand-out threads each < 30 ms/s (%s), SPU kernels each < 60 (%s)"
        % (", ".join("%.1f" % v for v in hand_3.values()) or "none listed",
           ", ".join("%.1f" % v for v in spu_3.values()) or "none listed: under 1 ms/s"))
    if hb_3 and c_3 is not None and c_3 >= 55:
        say(15000 <= hb_3[2] <= 19000, "b. job starts in the 3D window %.0f a second (15,000 to 19,000)" % hb_3[2])
    else:
        say(None, "b. the 3D window's cores were held below 55%% (%s): not scored" % c_3)
    say(bool(hb_3) and 145 <= hb_3[1] <= 160, "c. sound jobs a block in 3D %s (145 to 160)" % (hb_3 and hb_3[1]))
    if ho_l.get("round") and ho_3.get("round"):
        r = ho_3["round"] / ho_l["round"]
        say(abs(r - 1) <= 0.15, "d. round trip median 3D/logos %.0f/%.0f us = %.2f (within 15%%)"
            % (ho_3["round"], ho_l["round"], r))
    else:
        say(None, "d. no round trips found")
    e1 = all(v for v in verdict if v is not None) and any(v for v in verdict)

    print("Explanation 3 (run-queue wait):")
    s3, sl = sum(hand_3.values()), sum(hand_l.values())
    e3 = s3 >= 200 and s3 > sl
    print("  %-4s hand-out threads together %.0f ms/s in 3D (200 or more) against %.0f in the logos"
          % ("yes" if e3 else "NO", s3, sl))

    print("What would change my mind:")
    m1 = any(v >= 100 for v in hand_3.values())
    print("  %-4s a hand-out thread at 100 ms/s or more" % ("YES" if m1 else "no"))
    m2 = None
    if ho_l.get("step5") and ho_3.get("step5") and c_l and c_3 and c_l != c_3:
        grow, want = ho_3["step5"] / ho_l["step5"], c_l / c_3
        m2 = grow - 1 >= 0.8 * (want - 1) and want > 1.1
        print("  %-4s step 5 grew %.2fx for a clock %.2fx lower (clock bound if it tracks 1/clock)"
              % ("YES" if m2 else "no", grow, want))
    else:
        print("  n/a  step 5 against the clock: the two windows had the same clock, not scored")
    m3 = bool(hb_3) and c_3 == 100.0 and hb_3[0] >= 150
    print("  %-4s a 3D window at full clock with 150 blocks or more (%s blocks at %s%%)"
          % ("YES" if m3 else "no", hb_3 and hb_3[0], c_3))

    print("verdict: " + ("explanation 1 holds" if e1 and not (m1 or m2 or m3) else
                         "explanation 3 holds" if e3 else
                         "neither as written: read the lines above"))


if __name__ == "__main__":
    a = sys.argv[1:]
    at = None
    if len(a) == 5 and a[3] == "--at-3d":
        at = float(a[4]); a = a[:3]
    if len(a) != 3:
        sys.exit(__doc__)
    main(*a, at_3d=at)
