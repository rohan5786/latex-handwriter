#!/usr/bin/env python3
"""messify.py

Runs between extract_items.py and the renderer; thus it works with any renderer version:
    python tools/messify.py items.tsv items_messy.tsv [--messiness 1.0] [--seed 1]

What real handwriting does that LaTeX doesn't (all scaled by --messiness; 0 = off, 1 = default, 2 = wild):
  * every ROW of the page (an equation incl. its fractions' numerators/denominators/bars) gets its own
    tilt, slow baseline wave, vertical offset, horizontal shift and slight stretch, applied rigidly
    to everything in the row, so stacked fractions stay together;
  * spacing drift: glyphs slide smoothly along the row, so gaps open and close;
  * each glyph gets its own small position and size noise;
  * straight strokes (fraction bars) get end-point noise, so they tilt and bow;
  * tall vertical rules (array / cases dividers) cross rows, so they get their own small rotation.
Records it doesn't know are passed through untouched. Stdlib only.
"""
import argparse
import math
import random
import statistics
import sys

TAU = 2 * math.pi


def fmt(v):
    return f"{v:.3f}"


# ------------------------------------------------------------------ parsing --
class Item:
    """One record plus the geometry we may move. `pts` are the points to warp (mutable list of [x, y])."""
    def __init__(self, kind, f):
        self.kind, self.f, self.pts, self.size, self.adv = kind, f, [], None, None
        self.y0 = self.y1 = self.x0 = self.x1 = None
        self.column = False            # tall vertical rule: not part of any row


def parse_item(line):
    f = line.rstrip("\n").split("\t")
    k = f[0]
    it = Item(k, f)
    try:
        if k == "G":
            x, y, size, adv = float(f[2]), float(f[3]), float(f[4]), float(f[5])
            it.size, it.adv = size, adv
            it.pts = [[x, y]]
            if f[6] == "1":
                it.pts += [[float(f[7]), float(f[8])], [float(f[9]), float(f[10])]]    # ink box corners
                it.y0, it.y1 = it.pts[1][1], it.pts[2][1]
                it.x0, it.x1 = it.pts[1][0], it.pts[2][0]
            else:
                it.y0, it.y1, it.x0, it.x1 = y - 0.72 * size, y + 0.22 * size, x, x + max(adv, 0.3 * size)
        elif k == "L":
            it.pts = [[float(f[1]), float(f[2])], [float(f[3]), float(f[4])]]
        elif k == "PL":
            n = int(f[4]); it.pts = [[float(f[5 + 2 * i]), float(f[6 + 2 * i])] for i in range(n)]
        elif k == "F":
            n = int(f[2]); it.pts = [[float(f[3 + 2 * i]), float(f[4 + 2 * i])] for i in range(n)]
        else:
            return it
    except (ValueError, IndexError):
        it.pts = []
        return it
    if k != "G" and it.pts:
        xs, ys = [p[0] for p in it.pts], [p[1] for p in it.pts]
        it.x0, it.x1, it.y0, it.y1 = min(xs), max(xs), min(ys), max(ys)
    return it


def write_item(it, out):
    f = it.f
    if not it.pts:
        out.write("\t".join(f) + "\n"); return
    if it.kind == "G":
        f[2], f[3], f[4], f[5] = fmt(it.pts[0][0]), fmt(it.pts[0][1]), fmt(it.size), fmt(it.adv)
        if len(it.pts) == 3:
            (ax, ay), (bx, by) = it.pts[1], it.pts[2]
            f[7], f[8], f[9], f[10] = fmt(min(ax, bx)), fmt(min(ay, by)), fmt(max(ax, bx)), fmt(max(ay, by))
    elif it.kind == "L":
        f[1], f[2], f[3], f[4] = fmt(it.pts[0][0]), fmt(it.pts[0][1]), fmt(it.pts[1][0]), fmt(it.pts[1][1])
    elif it.kind == "PL":
        f[5:5 + 2 * len(it.pts)] = [fmt(v) for p in it.pts for v in p]
    elif it.kind == "F":
        f[3:3 + 2 * len(it.pts)] = [fmt(v) for p in it.pts for v in p]
    out.write("\t".join(f) + "\n")


# ----------------------------------------------------------------- the warp --
def make_row_warp(rng, m, xl, xr):
    """A smooth, rigid-ish distortion of one row. All amplitudes in PDF points."""
    p = dict(
        xl=xl, xc=(xl + xr) / 2,
        dy0=rng.gauss(0, 0.8 * m), dx0=rng.gauss(0, 3.0 * m),
        slope=math.tan(math.radians(rng.gauss(0, 0.45 * m))),             # tilt of the whole row
        A=rng.uniform(0.25, 0.9) * m, lam=rng.uniform(120, 360), ph=rng.uniform(0, TAU),     # slow baseline wave
        A2=rng.uniform(0.25, 0.8) * m, lam2=rng.uniform(25, 70), ph2=rng.uniform(0, TAU),    # spacing drift
        hs=1 + rng.gauss(0, 0.012 * m), ss=1 + rng.gauss(0, 0.03 * m))                       # width / size scale

    def warp(x, y):
        dx = (x - p["xl"]) * (p["hs"] - 1) + p["dx0"] + p["A2"] * math.sin(TAU * (x - p["xl"]) / p["lam2"] + p["ph2"])
        dy = p["dy0"] + (x - p["xc"]) * p["slope"] + p["A"] * math.sin(TAU * (x - p["xl"]) / p["lam"] + p["ph"])
        return x + dx, y + dy
    return warp, p["ss"], p["hs"]


def process_page(items, rng, m):
    sizes = [it.size for it in items if it.kind == "G" and it.size]
    med = statistics.median(sizes) if sizes else 10.0

    # 1. tall vertical rules cross rows: handle on their own
    rowable = []
    for it in items:
        if it.kind in ("L", "PL") and it.pts and (it.x1 - it.x0) < 2 and (it.y1 - it.y0) > max(30.0, 3 * med):
            it.column = True
        elif it.kind in ("G", "L", "PL", "F") and it.pts:
            rowable.append(it)

    # 2. rows = vertically overlapping clusters
    rowable.sort(key=lambda it: it.y0)
    rows, cur, cur_y1 = [], [], -1e9
    for it in rowable:
        if cur and it.y0 > cur_y1 + 0.1 * med:
            rows.append(cur); cur = []
        cur.append(it); cur_y1 = max(cur_y1, it.y1) if len(cur) > 1 else it.y1
    if cur:
        rows.append(cur)

    # 3. warp each row
    for row in rows:
        warp, ss, hs = make_row_warp(rng, m, min(it.x0 for it in row), max(it.x1 for it in row))
        for it in row:
            for pt in it.pts:
                pt[0], pt[1] = warp(pt[0], pt[1])
            if it.kind == "G":
                it.size *= ss
                it.adv *= hs
                if len(it.pts) == 1:                                       # ordinary glyph: own small noise
                    it.pts[0][0] += rng.gauss(0, 0.03 * it.size * m)
                    it.pts[0][1] += rng.gauss(0, 0.025 * it.size * m)
                    it.size *= 1 + rng.gauss(0, 0.045 * m)
            elif it.kind == "L":                                           # straight strokes tilt and bow
                (x0, y0), (x1, y1) = it.pts
                L = math.hypot(x1 - x0, y1 - y0)
                if L > 1e-6:
                    nx, ny = -(y1 - y0) / L, (x1 - x0) / L
                    for pt in it.pts:
                        d = rng.gauss(0, 0.35 * m)
                        pt[0] += nx * d; pt[1] += ny * d

    # 4. dividers: small rotation + shift about their own center
    for it in items:
        if it.column:
            cx, cy = (it.x0 + it.x1) / 2, (it.y0 + it.y1) / 2
            a = math.radians(rng.gauss(0, 1.0 * m)); c, s = math.cos(a), math.sin(a)
            sx, sy = rng.gauss(0, 1.2 * m), rng.gauss(0, 1.0 * m)
            for pt in it.pts:
                dx, dy = pt[0] - cx, pt[1] - cy
                pt[0], pt[1] = cx + c * dx - s * dy + sx, cy + s * dx + c * dy + sy
    return len(rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("items_in"); ap.add_argument("items_out")
    ap.add_argument("--messiness", type=float, default=1.0, help="0 = off, 1 = default, 2 = wild")
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()

    pages, head = [], None            # (header_line, [Item | raw str])
    for line in open(a.items_in, encoding="utf-8"):
        if line.startswith("PAGE"):
            pages.append([line, []])
        elif pages:
            pages[-1][1].append(parse_item(line))
        elif line.strip():
            sys.exit("items file must start with a PAGE record")
    total_rows = 0
    with open(a.items_out, "w", encoding="utf-8") as out:
        for pi, (hdr, items) in enumerate(pages):
            if a.messiness > 0:
                total_rows += process_page(items, random.Random(a.seed * 1000 + pi), a.messiness)
            out.write(hdr)
            for it in items:
                write_item(it, out)
    print(f"messified {len(pages)} page(s), {total_rows} rows, messiness {a.messiness}, seed {a.seed}")


if __name__ == "__main__":
    main()
