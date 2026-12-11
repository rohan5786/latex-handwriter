***NOTE: This tool is meant for responsible use only.***

# tools/
(current) pipeline overview:

    1. make_sheet.py   -> printable sample sheets (PDF + PNG pages + layout.json)
    2. you write them in OneNote, export to PDF
    3. cut_sheet.py    -> samples/<key>/NNN.png + meta.json
    4. handwrite.sh    -> paper.pdf in your handwriting
         extract_items.py -> messify.py -> build/render (C++) -> pngs_to_pdf.py

## setup

    pip install -r requirements.txt     # pymupdf, opencv-python-headless, numpy
    pip install pillow                  # only for tests/fake_samples.py
    make                                # fetches the stb headers, builds build/render

`make test`-style checks are listed under **Tests** at the bottom.

---

## i. make a sheet

    python tools/make_sheet.py --tier 1 -o sheets/tier1      # or --tier 2 / --only int,sum
    python tools/make_sheet.py --batch basics -o sheets/basics

Writes `sheets/tier1.pdf` (print it, or insert as a OneNote printout and ink over it)
and `sheets/tier1.layout.json`. Edit `n` in symbols.json, or pass `--n 5`, to change samples per symbol.

## what to write (recommended):

| Selector | What it is |
|---|---|
| `--tier 1` | Everything the first test PDF needed (letters, digits, core symbols, big operators, tall delimiters) |
| `--tier 2` | Extras (rarely needed symbols). Don't do this all up front |
| `--batch basics` | `f j z`, the remaining capitals, `× ÷ ± ≤ ≥ ≠ ≈ < >`, `! %`, degree circle, `\|`, `:` `;` |
| `--batch greek_logic` | Greek (lower and upper), `∀ ∃ ∴ ∵`, `⟹ ⟺ ⟶ ⇒ ⇐` |
| `--only a,b,c` | Any symbols by key (see `symbols.json`) |

Cell hints printed on the sheet matter: **tall/display** cells (`\int`, big brackets) = write big;
**accent** cells = only the accent; **radical (`sqrt`) = only the check mark, no overline**
(the renderer draws the bar itself and pins the check mark's top-right end to it).

*Note: The prime needs no samples of its own (it reuses your `prime` apostrophe).*

## ii. write in OneNote
1. `make_sheet.py` also writes `sheets/tier1-p1.png`, `-p2.png`, ... (one per sheet page).
2. **One OneNote sheet per page**: Insert > Picture > From File (or Pictures), then resize so the whole
   sheet fits within one printed page, all four black corner squares visible.
3. If you have it (desktop OneNote): right-click the picture > **Set Picture as Background**.
4. **Draw** tab, black pen, medium thickness. Never use a highlighter or pale colors. Don't use Ink to Text/Math.
   Don't touch the four corner squares.
5. Capitals and digits reach the dashed cap line; letters sit on the solid baseline. Tall cells: write big.
6. **File > Print > Microsoft Print to PDF** -> `scans/p1.pdf`. (File > Export > Page > PDF also works if offered.)
   Each OneNote page must come out as exactly one PDF page.
7. (*Optional, but recommended*) dry run first: fill 2-3 cells on page 1, export, run step 3, check `debug/page1.png`
8. (*Recommended*) write your samples with relatively thin strokes. the `--inkthickness <N>` option always allows for *thicker* strokes, but never *thinner* (given N=0 is the trivial 'default' thickness).

## iii. cut

    python tools/cut_sheet.py sheets/tier1.layout.json scans/p1.pdf scans/p2.pdf scans/p3.pdf -o samples --debug debug

Images (or an exported PDF) go in page order. Check `debug/pageN.png`: green outlines = ink found, red = empty. (*Note: I recommend doing this once for a sanity check.*)
Re-scanning a page overwrites the same sample numbers, so you can fix single cells.
Result: `samples/<key>/NNN.png` (black RGBA, alpha = ink) + `samples/<key>/meta.json`.

meta.json fields: `baseline_px`/`cap_px` = line positions measured from the top of the tight crop;
`em_px` = reference em size in pixels. Render scale = target_em_px / em_px.

Each batch needs its own layout file: cut a batch's scans with *that batch's* `.layout.json`.

## iv. handwrite a PDF

    tools/handwrite.sh paper.pdf out.pdf [samples_dir] [seed]

idea of how it runs: `extract_items.py` (PDF -> items.tsv) -> `index_samples.py` -> `messify.py` -> `build/render`
(items + samples -> page PNGs) -> `pngs_to_pdf.py` (PNGs -> PDF).

Environment knobs:

| Variable | Effect |
|---|---|
| `MESS=1.5` | Layout messiness (0 = off, 1 = default, 2 = wild). See below. (*Note: I seriously do not recommend mess>2. See examples/.*) |
| `RENDER_ARGS="--xscale 1.1"` | Extra renderer flags. `--xscale` widens ordinary glyphs: raise it if letters look gappy, lower it if they collide. `--slant 0.14` = italic lean (0 = off), `--bold 1.0` = bold thickness multiplier (0 = off) |
| `seed` (4th argument) | Different seed = a different "take" of the same page |

### what `index_samples.py` does
It runs automatically and **calibrates glyph size from how you actually write** digits, capitals and lowercase
(comparing your ink heights to Computer Modern proportions), then prints a report like
`digits/capitals: you write at 84% of the guide size`. Read it if the rendered text looks uniformly too big or small.

## messification
Runs between extraction and rendering (`MESS=...`). Each row of the page (an equation including its fraction
numerators, bars and denominators) gets its own tilt, slow baseline wave, offset, horizontal shift and slight
stretch; glyphs drift along the row so spacing varies; individual glyphs get small position/size noise; fraction
bars tilt and bow; tall vertical dividers get a small rotation. 
It works on `items.tsv`, so it is independent of the renderer. Real notebooks are left-aligned, so in LaTeX try `\documentclass[fleqn]{article}` plus `\raggedright`.

### notebook paper

option which allows for drawing of handwriting onto various paper types, text formatted in LaTeX on top. edit configs: `papers.json`.

| `--papertype` | name | paper | font / line pitch |
| --- | --- | --- | --- |
| 0 (default) | `blank` | plain white printer paper, nothing to set up | - |
| 1 | `college` | college ruled (9/32 in) + red margin line | 14 pt / 20.25 pt |
| 2 | `wide` | wide ruled (11/32 in) + red margin line | 17 pt / 24.75 pt |
| 3 | `narrow` | narrow ruled (1/4 in) + red margin line | 12 pt / 18 pt |
| 4 | `grid` | graph paper, 1/4 in squares | 12 pt / 18 pt |

```latex
\documentclass[fleqn]{article}          % fleqn: displays start at the left margin
\usepackage{amsmath}
\usepackage[college]{notebook}          % tex/notebook.sty  (compile with TEXINPUTS=tex: or copy it next to your .tex)
\notebooktitle{Physics 101 --- Problem Set 4}   % optional: on the first rule of every page, shrinks to fit
```

```
PAPER=college MESS=0.4 tools/handwrite.sh pset.pdf out.pdf        # or RENDER_ARGS="--papertype college"; names or numbers both work
```

## notes on `--papertype`
`notebook.sty` makes `\baselineskip` equal the rule pitch and puts the first baseline on the first rule, so every line of text lands on a rule (`\raggedright`, no indent, no paragraph skip). 
- `python tests/test_paper.py` measures how well text 'fits': ordinary text is exact, each display equation leaves a 1-2 pt offset (a tenth of a line), and rows inside a multi-line `align` that contain fractions can be several points off. >= 90% of rows are within 3 pt on every paper.
- **add your own paper:** add an entry to `papers.json`, then `python tools/papers.py` regenerates `tex/notebook.sty` and `src/papers_gen.h` (commit both; the test fails if they are stale), and `make`. The older manual flags (`--ruled 1 --yoff ...`) still work for one-off custom rules.

*Note: Use a smaller `MESS` on ruled paper, because the default row tilt wanders further than the rules. The page is US Letter; change `page` in `papers.json` for A4.*

### fonts & styles (italic, bold, ...)

You do **not** need to write extra samples for these. `symbols.json` -> `font_aliases` maps a PDF font family onto one that is already mapped, plus a style flag, and the renderer reuses your normal samples:

| LaTeX | PDF font | what you get |
| --- | --- | --- |
| `\textit` `\emph` `\textsl` `\mathit` | CMTI, CMSL | more slanted strokes (`--slant`) |
| `\textbf` `\mathbf` `\boldsymbol` | CMBX, CMMIB, CMBSY | thicker strokes (`--bold`) |
| `\textbf{\textit{..}}` | CMBXTI | both previously listed |
| `\texttt` `\textsf` `\textsc` | CMTT, CMSS, CMCSC | no changes |
| `\mathcal` `\mathbb{X}` | CMSY, MSBM |  capitals (`\mathbb{R,N,Z,Q,C}`) use their own samples |
| `` ``quotes'' ``, `--`, `---` | CMR | ticks / minus signs stretched to width |

To support another font family, add it to `font_aliases` (and any missing characters to `font_map`). The style travels in the 13th column of a `G` record in `items.tsv` (`-`, `b`, `i`, `bi`); older renderers just ignore it. If a key has no samples yet but has a `key_fallbacks` entry (e.g. `bb_z` -> `cap_z`), `handwrite.sh` substitutes it and prints a notice instead of drawing a black box. `python tests/test_compat.py` checks all of this (the end-to-end part needs `pdflatex`).

### missing symbols
Symbols with no samples render as **black boxes**, and the renderer lists them on stderr:

- plain keys (`alpha`, `leq`): mapped, but you haven't written it. Make a sheet for it:
  `python tools/make_sheet.py --only alpha,leq -o sheets/extra1`.
- keys beginning with `?` (`?CMEX:U+0072`): the PDF contains a font/character that `symbols.json`
  *does not* map yet. Add a `font_map` entry (and a symbol if new), or report it.

### output size
`pngs_to_pdf.py` saves with `deflate=True, garbage=3`. Without that, the PDF stores raw uncompressed pixels
(~23 MB per page).
*Note: Ghostscript is no longer needed.*

## placement of tall glyphs (when something looks off)
Big delimiters, `\int \sum \prod \sqrt` are stretched to an ink box measured from a raster of the PDF, with
their ends kept at text scale so the pen width matches body text. This assumes Computer Modern fonts from
pdfLaTeX: they hang *below* their origin. Other fonts may need adjustments.

## limits and other notes
- Computer Modern / pdfLaTeX output only (font names like CMR, CMMI, CMSY, CMEX are what `symbols.json` maps).
- colors are not preserved (everything is drawn in the pen color), and `\cancel` / `\cancelto` render as black
  boxes. for now, avoid them or edit the LaTeX.
- only Computer Modern families are known (CMR, CMTI, CMBX, ...). Other fonts (Latin Modern, Times, ...) render as black boxes until added to `font_aliases` / `font_map`.
- unmapped: `\mapsto` (its tail glyph) and `\|` (U+2225).
- spacing follows LaTeX's character widths, not the widths of your handwriting.
- each sample is used whole, with random jitter only; more samples per symbol gives more natural variety.
- xournal++ pen settings for sheet making: min pressure 0.4 pressure mult 0.5
- currently only supports a set notebook background if the `--ruled 1` option is passed to `RENDER_ARGS="..."`.
*NOTE: I choose to keep my actual pastes and scans out of Git; it is up to your discretion.*