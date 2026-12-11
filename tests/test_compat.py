#!/usr/bin/env python3
"""Glyph-compatibility tests (font aliases, bold/italic style flags, f-ligatures, key fallbacks).
Run from the repo root:   python tests/test_compat.py
  unit: pure functions in tools/extract_items.py against the real symbols.json
  e2e : tests/compat.tex -> pdflatex -> extract_items.py; every glyph must map (skipped if no pdflatex)
"""
import json, shutil, subprocess, sys, tempfile
from collections import Counter
from pathlib import Path

root = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(root / "tools"))
from tools import extract_items as ex                                  # noqa: E402

sym = json.load(open(root / "symbols.json", encoding="utf-8"))
fmap = {(m["font"], m["char"]): m for m in sym["font_map"]}
aliases = {k: v for k, v in sym["font_aliases"].items() if isinstance(v, dict)}
fails = 0


def check(name, cond, detail=""):
    global fails
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else f"   {detail}"))
    fails += not cond


# ---- alias resolution -------------------------------------------------------------------------------
def res(fam, c):
    m, st = ex.resolve(fmap, aliases, fam, c)
    return (m["key"] if m else None, st)

for fam, c, want in [("CMR", "a", ("a", "")),                  # direct entry: unchanged
                     ("CMTI", "a", ("a", "i")), ("CMSL", "e", ("e", "i")),
                     ("CMBX", "x", ("x", "b")), ("CMBX", "+", ("plus", "b")),     # \boldsymbol{+}
                     ("CMBXTI", "l", ("l", "bi")), ("CMMIB", "\u03b1", ("alpha", "b")),
                     ("CMTT", "t", ("t", "")), ("CMSS", "M", ("cap_m", "")), ("CMCSC", "S", ("cap_s", "")),
                     ("CMSY", "A", ("cap_a", "")), ("MSBM", "R", ("bb_r", "")), ("MSBM", "X", ("cap_x", "")),
                     ("CMR", "\u2014", ("minus", "")),
                     ("NOPE", "a", (None, "")), ("CMTI", "\u0001", (None, ""))]:
    check(f"resolve {fam} {c!r} -> {want}", res(fam, c) == want, f"got {res(fam, c)}")
check("ddot = dot_accent x2", fmap[("CMR", "\u00a8")].get("repeat") == 2 and fmap[("CMR", "\u00a8")]["key"] == "dot_accent")
check("display/text integral+sum codes mapped", all(res("CMEX", c)[0] == k for c, k in [("Z", "int"), ("R", "int"), ("P", "sum"), ("X", "sum")]))
check("double quote repeats twice", fmap[("CMR", "\u201c")].get("repeat") == 2)


# ---- f-ligature splitting (numbers copied from a real pdfLaTeX 'office' = o + ffi + c + e) -------------
def G(key, x, adv, size=9.963, y=100.0):
    return {"key": key, "x": x, "adv": adv, "size": size, "y": y}

o, f1, f2, i, c = G("o", 204.31, 4.98), G("f", 209.29, 8.30), G("f", 217.59, 0.0), G("i", 217.59, 2.76), G("c", 217.59, 4.42)
ex.split_ligatures([o, f1, f2, i, c])
xs = [round(g["x"], 2) for g in (f1, f2, i)]
check("ffi split evenly across 8.30pt", xs == [209.29, 212.06, 214.82] and abs(f1["adv"] - 8.30 / 3) < 1e-6, xs)
check("neighbours untouched", (o["x"], c["x"], c["adv"]) == (204.31, 217.59, 4.42))

f, l = G("f", 67.98, 5.539), G("l", 73.519, 2.76)                 # 'fl'
ex.split_ligatures([f, l, G("u", 73.519, 5.5)])
check("fl split in two", abs(f["adv"] - 2.7695) < 1e-3 and abs(l["x"] - 70.7495) < 1e-3, (f["adv"], l["x"]))

f, i = G("f", 10.0, 3.06), G("i", 13.06, 2.76)                    # a plain narrow f then i: NOT a ligature
ex.split_ligatures([f, i])
check("non-ligature 'f' 'i' left alone", (f["x"], f["adv"], i["x"]) == (10.0, 3.06, 13.06))

f, e = G("f", 10.0, 5.6), G("e", 15.6, 4.4)                       # wide f but wrong follower: not a cluster
ex.split_ligatures([f, e])
check("f + e never merged", (f["adv"], e["x"]) == (5.6, 15.6))

# ---- key fallbacks ----------------------------------------------------------------------------------------
g1, g2, g3 = {"key": "bb_z", "stretch": 0}, {"key": "bb_r", "stretch": 0}, {"key": "bb_n", "stretch": 0}
used = Counter()
ex.apply_fallbacks([g1, g2, g3], {"cap_z", "cap_n", "bb_r"}, {"bb_z": "cap_z", "bb_r": "cap_r", "bb_n": "cap_q"}, used)
check("fallback only when key missing AND fallback exists", (g1["key"], g2["key"], g3["key"]) == ("cap_z", "bb_r", "bb_n"))

NO_ADVANCE = {m["key"] for m in sym["font_map"] if m.get("role") in ("accent", "overlay")}    # sit ON a letter by design


def pileups(rows):
    """Consecutive visible glyphs on one baseline must advance in x. Ligature letters stacked on the next
    real letter (the pre-fix 'find' -> f i@same-x c@same-x) show up here."""
    return [(a[1], b[1], a[2]) for a, b in zip(rows, rows[1:])
            if abs(float(a[3]) - float(b[3])) < 0.5 and float(a[5]) > 0 and float(b[5]) > 0 and float(b[2]) - float(a[2]) < 0.2
            and a[1] not in NO_ADVANCE and b[1] not in NO_ADVANCE]


# ---- end to end -----------------------------------------------------------------------------------------------
if shutil.which("pdflatex"):
    tmp = Path(tempfile.mkdtemp())
    shutil.copy(root / "tests" / "compat.tex", tmp)
    subprocess.run(["pdflatex", "-interaction=nonstopmode", "compat.tex"], cwd=tmp, capture_output=True)
    pdf = tmp / "compat.pdf"
    check("pdflatex built compat.pdf", pdf.exists())
    if pdf.exists():
        r = subprocess.run([sys.executable, root / "tools" / "extract_items.py", pdf, "-o", tmp / "items.tsv",
                            "--symbols", root / "symbols.json"], capture_output=True, text=True)
        check("every glyph in compat.pdf maps (no black boxes)", "no sample mapping" not in r.stderr, r.stderr[:300])
        rows = [l.split("\t") for l in (tmp / "items.tsv").read_text(encoding="utf-8").splitlines() if l.startswith("G\t")]
        check("every G record has the 13th (style) column", all(len(x) == 13 for x in rows))
        styles = Counter(x[12] for x in rows)
        check("bold / italic / bold-italic glyphs tagged", all(styles[s] > 0 for s in ("b", "i", "bi")), dict(styles))
        bad = pileups(rows)
        check("no ligature pile-ups in compat.pdf", not bad, bad[:3])
else:
    print("skip e2e (pdflatex not found)")

print("PASS" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
