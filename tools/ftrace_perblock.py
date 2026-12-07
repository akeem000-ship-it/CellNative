"""ftrace_perblock.py FTRACE LOG: what one window of a PS3_FTRACE timeline asked of the SPU job kernels.

Counts the job starts in the window (record kind 16), splits them into sound jobs (programs whose
name starts with "spu") and the game's other jobs, and divides by the sound blocks (one "spudac" job
a block). FTRACE is the timeline file (ftrace-<TITLE>.txt or its ".2" second window), LOG the run's
log, which names the job programs ("[ftrace-job] index name"). Run with python -I.

The figures it gives: blocks, sound jobs a block (and spusubmix a block), other jobs, job starts a
second over the window. The logos need about 100 sound jobs a block; the 3D scene 150 to 180.
"""
import collections, re, sys


def main(path, log):
    names = {}
    for l in open(log, encoding="utf-8", errors="replace"):
        m = re.match(r"\[ftrace-job\] (\d+) (\S+)", l)
        if m:
            names[int(m.group(1))] = m.group(2)
    c = collections.Counter()
    t = []
    for l in open(path, encoding="utf-8", errors="replace"):
        p = l.split()
        if len(p) < 6 or p[0] != "16":
            continue
        c[names.get(int(p[2], 16), "?")] += 1         # a = the job program's index
        t.append(float(p[4]))
    if not t:
        print("no job starts in %s" % path)
        return None
    span = (max(t) - min(t)) / 1e6 or 1e-9
    blocks = c.get("spudac", 0)
    snd = sum(v for k, v in c.items() if k.startswith("spu"))
    oth = sum(c.values()) - snd
    b = blocks or 1
    print("blocks %d; sound jobs %d (%.0f a block, spusubmix %.1f a block); other jobs %d; "
          "%d job starts in %.3f s, %.0f a second; kinds of sound job %d"
          % (blocks, snd, snd / b, c["spusubmix"] / b, oth, len(t), span, len(t) / span,
             sum(1 for k in c if k.startswith("spu"))))
    return {"blocks": blocks, "sound_jobs": snd, "per_block": snd / b, "other": oth,
            "starts": len(t), "starts_per_s": len(t) / span}


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
