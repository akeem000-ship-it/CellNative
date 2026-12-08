"""ftrace_hops.py FTRACE LOG: for every job start in a PS3_FTRACE timeline window, what came between
it and the next job start: an event pushed to the PPU proxy in between (a round trip through PPU
threads: job -> event -> "Job Manager - PPU Proxy" -> semaphore post -> "Job Thread 0/1" -> next job
on an SPU) or not. Prints the time by kind, the median / 75% / 90% of each hop of a round trip, and
which job programs are followed by an event. Run with python -I.

Thread numbers and semaphores are SSX's (BLUS30849): the proxy is PPU thread 4, the job threads 5
and 6, their semaphores 184 and 185. Another game needs them changed below.
"""
import bisect, collections, re, sys
if len(sys.argv) != 3:
    sys.exit(__doc__)
names, recs = {}, []
for l in open(sys.argv[2], encoding="utf-8", errors="replace"):
    m = re.match(r"\[ftrace-job\] (\d+) (\S+)", l)
    if m: names[int(m.group(1))] = m.group(2)
for l in open(sys.argv[1], encoding="utf-8", errors="replace"):
    p = l.split()
    if len(p) < 6 or not p[0].isdigit(): continue
    recs.append((float(p[4]), float(p[5]), int(p[0]), int(p[1]), int(p[2], 16), int(p[3], 16)))
jobs = sorted(r for r in recs if r[2] == 16)
push = sorted(r[0] for r in recs if r[2] == 23 and r[4] == 0)
pushw = sorted((r[0], r[5] & 0xFF) for r in recs if r[2] == 23 and r[4] == 0)
recv = sorted(r[1] for r in recs if r[2] == 1 and r[4] == 130 and r[3] == 4)          # proxy back from evq_receive
post = sorted(r[0] for r in recs if r[2] == 22 and r[4] in (184, 185))
wake = sorted(r[1] for r in recs if r[2] == 21 and r[3] in (5, 6) and r[5] == 1)       # job thread 0/1 running again
naps = sorted((r[0], r[1], r[3]) for r in recs if r[2] == 18)
def first_after(a, t):
    i = bisect.bisect_right(a, t)
    return a[i] if i < len(a) else None
def med(v):
    v = sorted(v); return v[len(v)//2] if v else 0
def q(v, f):
    v = sorted(v); return v[int(len(v)*f)] if v else 0
t_first, t_last = jobs[0][0], jobs[-1][0]
print("%d job starts in %.1f ms" % (len(jobs), (t_last - t_first) / 1e3))
cls = collections.defaultdict(lambda: [0, 0.0])
hop = collections.defaultdict(list)
after_prog = collections.defaultdict(lambda: [0, 0])
for i in range(1, len(jobs)):
    a, b = jobs[i-1][0], jobs[i][0]
    g = b - a
    p = first_after(push, a)
    if p is None or p >= b:
        k = "no event to the proxy in between" + ("" if g < 150 else ", 150 us or more")
        cls[k][0] += 1; cls[k][1] += g
        after_prog[names.get(jobs[i-1][4], "?")][1] += 1
        continue
    after_prog[names.get(jobs[i-1][4], "?")][0] += 1
    # each hop's event is the first one after the hop before, so the steps are in order (it used to
    # take the first post after the event, not after the proxy ran: a post of an earlier round trip
    # then counted, and step 3 could be negative; docs/fold8-performance-review.md)
    r = first_after(recv, p)
    o = first_after(post, r) if r is not None else None
    w = first_after(wake, o) if o is not None else None
    ok = r is not None and o is not None and w is not None and p <= r <= o <= w < b
    k = "an event to the proxy in between" + ("" if ok else " (the next job did not wait for the job threads)")
    if ok and g >= 250: k += ", 250 us or more"
    cls[k][0] += 1; cls[k][1] += g
    if ok:
        hop["1 job start -> event pushed (the job itself)"].append(p - a)
        hop["2 event pushed -> proxy thread running"].append(r - p)
        hop["3 proxy running -> first semaphore post"].append(o - r)
        hop["4 post -> a job thread running"].append(w - o)
        hop["5 job thread running -> next job starts on an SPU"].append(b - w)
        hop["  whole round trip (job start to job start)"].append(g)
tot = sum(v[1] for v in cls.values())
print("time between one job start and the next, by what was in between:")
for k, (n, us) in sorted(cls.items(), key=lambda kv: -kv[1][1]):
    print("  %6d  %7.1f ms  %4.1f%%  avg %5.0f us  %s" % (n, us / 1e3, 100 * us / tot, us / n, k))
print("the hops of a round trip (median / 75% / 90% us, and the sum in ms):")
for k in sorted(hop):
    v = hop[k]
    print("  %-52s %5.0f %5.0f %5.0f   %7.1f ms" % (k, med(v), q(v, .75), q(v, .9), sum(v) / 1e3))
print("job programs followed by an event to the proxy before the next job start (yes / no):")
for k, (y, n) in sorted(after_prog.items(), key=lambda kv: -(kv[1][0] + kv[1][1]))[:12]:
    print("  %-22s %5d %5d" % (k, y, n))
# which SPU pushed, and had it just run a job
c = collections.Counter(w for _, w in pushw)
print("events by the low byte of their data (the SPU that sent it):", dict(sorted(c.items())))
# the step 5 tail: was the SPU that took the job asleep when the job thread ran?
slow = [(b, w) for b, w in zip(hop["  whole round trip (job start to job start)"], hop["5 job thread running -> next job starts on an SPU"])]
print("step 5 over 60 us: %d of %d round trips, %.1f ms" % (sum(1 for _, w in slow if w > 60), len(slow), sum(w for _, w in slow if w > 60) / 1e3))
