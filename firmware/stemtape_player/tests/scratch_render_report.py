#!/usr/bin/env python3
"""Numbers from scratch_render's traces (st74). Standard library only.

It reads <prefix>.trace.csv and <prefix>.gestures.csv for each model and
reports what a velocity trace can say about a scratch: how long after the
rocker the record moved, how far the pitch slid WITHIN a stroke while the
rocker was simply held, how alike equal strokes were, where a set of equal
strokes left the record, and whether a forward hold on a playing song ever
ran slower than the song.

It cannot say how any of it sounds. Usage:
    scratch_render_report.py OUT.md OUT.svg name=prefix [name=prefix ...]
"""
import csv, math, sys

def load(prefix):
    tr = list(csv.DictReader(open(prefix + ".trace.csv")))
    gs = list(csv.DictReader(open(prefix + ".gestures.csv")))
    for r in tr:
        for k in ("t_ms", "rocker", "governed", "stalled"):
            r[k] = int(r[k])
        for k in ("v_target", "v_effective", "position_frames"):
            r[k] = float(r[k])
    for g in gs:
        g["t_ms"] = int(g["t_ms"]); g["rocker"] = int(g["rocker"]); g["function"] = int(g["function"])
    return tr, gs

def at(tr, t_ms):
    i = min(len(tr) - 1, max(0, int(t_ms * 1000 / 5333)))
    while i > 0 and tr[i]["t_ms"] > t_ms: i -= 1
    while i + 1 < len(tr) and tr[i + 1]["t_ms"] <= t_ms: i += 1
    return i

def strokes(tr, gs):
    """One record per rocker press: when it was asked, when the record
    moved that way, the speeds while it did, and how far it went."""
    out = []; label = ""
    for n, g in enumerate(gs[:-1]):
        if g["label"]: label = g["label"]
        if g["function"] == 0 or g["rocker"] == 0: continue
        t0, t1 = g["t_ms"], gs[n + 1]["t_ms"]
        i0 = at(tr, t0)
        on = next((i for i in range(i0, len(tr)) if tr[i]["v_effective"] * g["rocker"] > 0.02
                   and tr[i]["t_ms"] >= t0), None)
        if on is None: continue
        # the stroke's own blocks: moving this way, until it turns or stops
        end = on
        while end + 1 < len(tr) and tr[end + 1]["v_effective"] * g["rocker"] > 0.02: end += 1
        v = [abs(tr[i]["v_effective"]) for i in range(on, end + 1)]
        held = [abs(tr[i]["v_effective"]) for i in range(on, end + 1)
                if tr[i]["rocker"] == g["rocker"] and tr[i]["t_ms"] < t1]
        core = held[1:] if len(held) > 2 else held     # past the block it starts on
        glide = 12 * math.log2(max(core) / min(core)) if core and min(core) > 0 else 0.0
        out.append(dict(label=label, dir=g["rocker"], dur=t1 - t0, t0=t0,
                        latency=tr[on]["t_ms"] - t0 + 5,     # + the block it is heard in
                        peak=max(v), glide=glide,
                        dist=abs(tr[end]["position_frames"] - tr[on - 1]["position_frames"]),
                        tail=max(0, tr[end]["t_ms"] - t1),
                        gov=sum(tr[i]["governed"] for i in range(on, end + 1)),
                        blocks=end - on + 1,
                        stall=sum(tr[i]["stalled"] for i in range(on, end + 1))))
    return out

def mean(xs): return sum(xs) / len(xs) if xs else 0.0
def cv(xs):
    m = mean(xs)
    return 100 * math.sqrt(mean([(x - m) ** 2 for x in xs])) / m if m else 0.0

def summarise(name, tr, gs):
    st = [s for s in strokes(tr, gs) if s["dur"] <= 300]
    baby = [s for s in st if s["label"].startswith("baby")]
    rapid = [s for s in st if s["label"].startswith("rapid")]
    def seg(label):
        t = [g["t_ms"] for g in gs if g["label"].startswith(label)]
        return t[0] if t else None
    def drift(label, end_label_after):
        a = seg(label)
        if a is None: return 0.0
        later = [g["t_ms"] for g in gs if g["t_ms"] > a and g["label"].startswith("rest")]
        b = later[0] + 150 if later else a
        return tr[at(tr, b)]["position_frames"] - tr[at(tr, a)]["position_frames"]
    f0 = seg("forward held")
    fwd = [r["v_effective"] for r in tr if f0 is not None and f0 + 30 <= r["t_ms"] < f0 + 1600]
    reach = next((r["t_ms"] - f0 for r in tr if f0 is not None and r["t_ms"] >= f0
                  and r["v_effective"] >= 1.49), None)
    # the held forward stroke BEFORE it becomes a scrub: blocks the storage
    # governor made slower than the hand asked for
    hold = [r for r in tr if f0 is not None and f0 + 30 <= r["t_ms"] < f0 + 740]
    return dict(name=name,
                latency=mean([s["latency"] for s in st]),
                tail=mean([s["tail"] for s in st]),
                peak=mean([s["peak"] for s in baby]),
                glide=mean([s["glide"] for s in baby]),
                glide_long=mean([s["glide"] for s in st if s["dur"] >= 200]),
                dist_f=mean([s["dist"] for s in baby if s["dir"] > 0]),
                dist_b=mean([s["dist"] for s in baby if s["dir"] < 0]),
                cv=cv([s["dist"] for s in baby]),
                cv_rapid=cv([s["dist"] for s in rapid]),
                drift_baby=drift("baby", "rest"), drift_rapid=drift("rapid", "rest"),
                fwd_min=min(fwd) if fwd else 0.0, reach=reach,
                gov=sum(s["gov"] for s in st), n=len(st),
                blocks=sum(s["blocks"] for s in st),
                hold_gov=sum(r["governed"] for r in hold), hold_n=len(hold),
                stall=sum(r["stalled"] for r in tr))

def svg(path, runs):
    """Velocity and position through the baby scratches, one row per model."""
    W, RH, L = 1000, 150, 90
    out = ['<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" '
           'font-family="monospace" font-size="11">' % (W, RH * len(runs) + 30),
           '<rect width="100%" height="100%" fill="white"/>']
    for row, (name, tr, gs) in enumerate(runs):
        t = [g["t_ms"] for g in gs if g["label"].startswith("baby")]
        if not t: continue
        a, b = t[0] - 150, t[0] + 16 * 90 + 250
        seg = [r for r in tr if a <= r["t_ms"] <= b]
        y0 = row * RH + 20; mid = y0 + RH * 0.45
        x = lambda ms: L + (ms - a) * (W - L - 10) / (b - a)
        out.append('<text x="4" y="%d" font-weight="bold">%s</text>' % (y0 + 12, name))
        out.append('<text x="4" y="%d" fill="#c00">velocity</text>' % (y0 + 28))
        out.append('<text x="4" y="%d" fill="#06c">position</text>' % (y0 + 42))
        out.append('<line x1="%d" y1="%.1f" x2="%d" y2="%.1f" stroke="#999"/>' % (L, mid, W - 10, mid))
        for lv in (-2, -1, 1, 2):
            out.append('<line x1="%d" y1="%.1f" x2="%d" y2="%.1f" stroke="#eee"/>'
                       % (L, mid - lv * 28, W - 10, mid - lv * 28))
            out.append('<text x="%d" y="%.1f" fill="#999">%+dx</text>' % (L - 26, mid - lv * 28 + 4, lv))
        pts = []
        for r in seg:                                  # a step per audio block
            pts.append("%.1f,%.1f" % (x(r["t_ms"]), mid - r["v_effective"] * 28))
            pts.append("%.1f,%.1f" % (x(r["t_ms"] + 5.333), mid - r["v_effective"] * 28))
        out.append('<polyline fill="none" stroke="#c00" stroke-width="1.4" points="%s"/>' % " ".join(pts))
        p0 = seg[0]["position_frames"]; span = max(1.0, max(abs(r["position_frames"] - p0) for r in seg))
        out.append('<polyline fill="none" stroke="#06c" stroke-width="1" points="%s"/>' % " ".join(
            "%.1f,%.1f" % (x(r["t_ms"]), mid - (r["position_frames"] - p0) / span * 55) for r in seg))
        for g in gs:                                   # the rocker itself
            if a <= g["t_ms"] <= b and g["function"]:
                out.append('<line x1="%.1f" y1="%d" x2="%.1f" y2="%d" stroke="#0a0" stroke-dasharray="2,3"/>'
                           % (x(g["t_ms"]), y0 + 4, x(g["t_ms"]), y0 + RH - 14))
    out.append('<text x="%d" y="%d" fill="#0a0">dashed green: the rocker changes</text></svg>'
               % (L, RH * len(runs) + 24))
    open(path, "w").write("\n".join(out))

def main():
    md, svgp = sys.argv[1], sys.argv[2]
    runs = []
    for a in sys.argv[3:]:
        name, prefix = a.split("=", 1)
        tr, gs = load(prefix)
        runs.append((name, tr, gs))
    rows = [summarise(*r) for r in runs]
    L = ["| Model | rocker → rendered (ms; the device's output queue is extra) | moves after release (ms) | baby-scratch speed | pitch slide in a 90 ms stroke (semitones) | in a 200+ ms stroke | forward / backward travel (frames) | equal strokes differ by | 16 strokes leave the record (frames) | forward hold: slowest | reaches 1.5× (ms) | storage lowered the speed: in strokes (blocks of blocks) | in a 710 ms forward hold | stalled blocks |",
         "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        if r["n"] == 0 or r["name"] == "playback":      # no hand: nothing to time
            L.append("| %s | — | — | — | — | — | — | — | — | %.2f× | — | — | — | %d |" % (r["name"], r["fwd_min"], r["stall"])); continue
        L.append("| %s | %.0f | %.0f | %.2f× | %.1f | %.1f | %.0f / %.0f | %.1f%% | %+.0f | %.2f× | %s | %d of %d | %d of %d | %d |" % (
            r["name"], r["latency"], r["tail"], r["peak"], r["glide"], r["glide_long"], r["dist_f"],
            r["dist_b"], r["cv"], r["drift_baby"], r["fwd_min"],
            ("%d" % r["reach"]) if r["reach"] is not None else "—", r["gov"], r["blocks"],
            r["hold_gov"], r["hold_n"], r["stall"]))
    open(md, "w").write("\n".join(L) + "\n")
    svg(svgp, runs)
    print("\n".join(L))

if __name__ == "__main__":
    main()
