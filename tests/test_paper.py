#!/usr/bin/env python3
"""Notebook-paper tests. Run from the repo root:   python tests/test_paper.py
  1. tex/notebook.sty and src/papers_gen.h are up to date with papers.json (tools/papers.py --check)
  2. for every ruled/grid paper: tests/paper.tex compiles with no LaTeX errors / overfull boxes, and the text
     baselines land on the rules  (fit report below).  Skipped without pdflatex.
Fit = for every occupied grid row, the most common baseline on that row vs the rule's y.
Ordinary text is exact; each display equation leaves a small offset, and rows inside a multi-line align that contain fractions
can sit several points off (they're taller than a line anyway), so the bar is >= 90% of rows within 3 pt.
"""
import collections, json, os, shutil, subprocess, sys, tempfile
from pathlib import Path

root = Path(__file__).resolve().parent.parent
fails = 0


def check(name, cond, detail=""):
    global fails
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else f"   {detail}"))
    fails += not cond


r = subprocess.run([sys.executable, root / "tools" / "papers.py", "--check"], capture_output=True, text=True)
check("generated files match papers.json (run: python tools/papers.py)", r.returncode == 0, r.stdout)

d = json.load(open(root / "papers.json", encoding="utf-8"))
ids = [p["id"] for p in d["papers"]]
check("paper ids are 0..N-1 and 0 is blank", ids == list(range(len(ids))) and d["papers"][0]["kind"] == "blank")


def fit(tsv, p):
    pitch, y0 = p["pitch_pt"], p["first_baseline_pt"]
    rows, page = collections.defaultdict(list), 0
    for line in tsv.read_text(encoding="utf-8").splitlines():
        f = line.split("\t")
        if f[0] == "PAGE":
            page = int(f[1])
        elif f[0] == "G":
            y = float(f[3]); k = round((y - y0) / pitch); rows[(page, k)].append((round(y, 2)))
    return [(k, collections.Counter(ys).most_common(1)[0][0] - (y0 + k[1] * pitch)) for k, ys in sorted(rows.items())]


if shutil.which("pdflatex"):
    for p in d["papers"][1:]:
        tmp = Path(tempfile.mkdtemp())
        (tmp / "t.tex").write_text((root / "tests" / "paper.tex").read_text().replace("PAPER", p["name"]))
        subprocess.run(["pdflatex", "-interaction=nonstopmode", "t.tex"], cwd=tmp, capture_output=True,
                       env={**os.environ, "TEXINPUTS": f"{root / 'tex'}:"})
        log = (tmp / "t.log").read_text(errors="replace") if (tmp / "t.log").exists() else "no log"
        check(f"{p['name']}: compiles, no errors, no overfull boxes", (tmp / "t.pdf").exists() and "\n!" not in log and "Overfull" not in log, log[-300:])
        if not (tmp / "t.pdf").exists():
            continue
        subprocess.run([sys.executable, root / "tools" / "extract_items.py", tmp / "t.pdf", "-o", tmp / "t.tsv"], capture_output=True)
        res = fit(tmp / "t.tsv", p)
        within = lambda tol: sum(abs(dev) <= tol for _, dev in res)
        print(f"     {p['name']}: {len(res)} rows; within 1pt: {within(1)}, 2pt: {within(2)}, 3pt: {within(3)}; max {max(abs(x[1]) for x in res):.1f}pt")
        check(f"{p['name']}: >= 90% of rows within 3pt of a rule", within(3) >= 0.9 * len(res), f"{within(3)}/{len(res)}")
        title = [dev for (pg, k), dev in res if pg == 1 and k == -1]
        check(f"{p['name']}: title sits on the first rule", bool(title) and abs(title[0]) < 0.5, title)
else:
    print("skip LaTeX fit tests (pdflatex not found)")
print("PASS" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
