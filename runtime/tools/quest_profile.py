"""Ranks what cost frames on the Quest, from the frame profiler's files (runtime/quest/features/profiler).

  python runtime/tools/quest_profile.py <EVR/profiler folder, or frames*.log files> [--top 12] [--json]

The folder on the headset: /sdcard/Android/media/<game>/files/EVR/profiler. Reads only; needs nothing but Python 3.8.
"""
import argparse
import collections
import glob
import json
import os
import re
import sys

TEXT = {
    "shader-compile": "shader pipelines were compiled (evr-on-pipelines keeps them for the next start)",
    "evr-runtime": "EVR-Runtime's own work (summary.txt says which feature)",
    "file-read": "the game thread read files",
    "game-log": "the game wrote its own log",
    "gpu": "the GPU was the limit (effects, resolution)",
    "no-core": "the game thread was ready but had no CPU core (see the busiest threads)",
    "page-fault": "memory came back from storage (too little free memory)",
    "level-load": "a level was loading",
    "player-join": "a player joined or left",
    "low-clock": "the CPU clock was below its maximum",
    "game-cpu": "the game thread's own work",
    "thread-wait": "the game thread waited for another thread",
    "display-wait": "the display or compositor held the frame",
}


def number(v):
    try:
        return float(v)
    except ValueError:
        return v


def parse(lines):
    """[(kind, {key: value})] in file order; a line cut off by a crash or of an unknown kind is left out."""
    out = []
    for line in lines:
        p = line.split()
        if not line.endswith("\n") or not p or p[0] not in ("H", "S", "F", "E", "V", "M", "T", "O"):
            continue
        out.append((p[0], {k: number(v) for k, _, v in (x.partition("=") for x in p[1:]) if v}))
    return out


def files_of(paths):
    out = []
    for p in paths:
        if os.path.isdir(p):
            def age(f):
                m = re.search(r"frames(?:\.(\d+))?\.log$", f)
                return -int(m[1] or 0)
            out += sorted((f for f in glob.glob(os.path.join(p, "frames*.log")) if re.search(r"frames(\.\d+)?\.log$", f)), key=age)
        else:
            out.append(p)
    return out


def analyse(records):
    places, order, run = {}, [], 0
    vr = mem = None
    for kind, r in records:
        if kind == "H":
            run, vr, mem = run + 1, None, None
        elif kind == "V":
            vr = r
        elif kind == "M":
            mem = r
        elif kind == "S":
            key = (run, r.get("place", "?"))
            if key not in places:
                order.append(key)
                places[key] = {"run": run, "place": key[1], "from": r.get("t", 0), "frames": 0, "ms": 0, "late": 0, "pipes": 0,
                               "lost": collections.Counter(), "longest": [], "events": collections.Counter(), "appgpu": [],
                               "temp": [], "free": [], "worstfps": None}
            p = places[key]
            for k in ("frames", "ms", "late", "pipes"):
                p[k] += r.get(k, 0)
            if r.get("ms", 0) >= 500:
                fps = r.get("frames", 0) * 1000 / r["ms"]
                p["worstfps"] = fps if p["worstfps"] is None else min(p["worstfps"], fps)
            for k, v in r.items():
                if k.startswith("lost."):
                    p["lost"][k[5:]] += v / 1000
            if vr:
                p["appgpu"].append(vr.get("app", 0)), p["temp"].append(vr.get("temp", 0))
            if mem:
                p["free"].append(mem.get("free", 0))
        elif order:
            p = places[order[-1]]
            if kind == "F":
                p["longest"].append((r.get("ms", 0), r.get("t", 0), r.get("cause", "?"), r))
            elif kind == "E":
                p["events"][str(r.get("what", "?"))] += 1
    for p in places.values():
        p["longest"] = sorted(p["longest"], key=lambda x: -x[0])[:5]
    return [places[k] for k in order]


def ranked(places):
    total = collections.Counter()
    for p in places:
        total.update(p["lost"])
    return total.most_common()


def mean(v):
    return sum(v) / len(v) if v else None


def report(places, top):
    out = []
    total = ranked(places)
    lost = sum(v for _, v in total) or 1
    frames, ms = sum(p["frames"] for p in places), sum(p["ms"] for p in places)
    out.append("%d frames in %.0f s, %d late, %.1f s lost in all\n" % (frames, ms / 1000, sum(p["late"] for p in places), lost / 1000 if total else 0))
    out.append("Causes of lost time, worst first:")
    for i, (c, v) in enumerate(total[:top], 1):
        out.append("  %2d. %5.1f %%  %8.1f s  %-14s %s" % (i, 100 * v / lost, v / 1000, c, TEXT.get(c, "")))
    for p in places:
        if p["frames"] < 30:
            continue
        out.append("\nRun %d, %s: %.0f s, %.1f FPS on average, worst second %.0f FPS, %.0f %% of the frames late" % (
            p["run"], p["place"], p["ms"] / 1000, p["frames"] * 1000 / max(1, p["ms"]), p["worstfps"] or 0, 100 * p["late"] / p["frames"]))
        s = sum(p["lost"].values()) or 1
        for c, v in p["lost"].most_common(5):
            out.append("    %5.1f %%  %7.0f ms  %s" % (100 * v / s, v, c))
        facts = []
        if p["pipes"]:
            facts.append("%d shader pipelines made" % p["pipes"])
        if p["appgpu"]:
            facts.append("app GPU %.1f ms on average, %.1f at most" % (mean(p["appgpu"]), max(p["appgpu"])))
        if p["temp"]:
            facts.append("%.0f C at most" % max(p["temp"]))
        if p["free"]:
            facts.append("free memory %.0f MB at least" % min(p["free"]))
        facts += ["%s x%d" % e for e in p["events"].most_common(6)]
        if facts:
            out.append("    " + "; ".join(facts))
        for d, t, c, r in p["longest"][:3]:
            out.append("    %.0f ms at %.1f s: %s (game CPU %.0f ms, pipelines %.0f + %.0f ms, files %.0f ms, GPU %.0f + %.0f ms, no core %.0f ms)" % (
                d, t, c, r.get("cpu", 0) / 1000, r.get("pipe", 0) / 1000, r.get("pipe2", 0) / 1000, r.get("read", 0) / 1000,
                r.get("gpuwait", 0) / 1000, r.get("gpuwait2", 0) / 1000, r.get("runq", 0) / 1000))
    return "\n".join(out)


def main(argv=None):
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("paths", nargs="+")
    a.add_argument("--top", type=int, default=12)
    a.add_argument("--json", action="store_true", help="the same numbers as JSON")
    o = a.parse_args(argv)
    names = files_of(o.paths)
    lines = []
    for f in names:
        with open(f, encoding="utf-8", errors="replace") as h:
            lines += h.readlines()
    places = analyse(parse(lines))
    if not places:
        print("no frames in %s" % (", ".join(names) or "that folder: no frames*.log"), file=sys.stderr)
        return 1
    if o.json:
        print(json.dumps({"ranked_ms": ranked(places), "places": [dict(p, longest=[x[:3] for x in p["longest"]]) for p in places]}, indent=1))
    else:
        print(report(places, o.top))
    return 0


if __name__ == "__main__":
    sys.exit(main())
