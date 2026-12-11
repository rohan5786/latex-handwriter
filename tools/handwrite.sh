#!/usr/bin/env bash
# handwrite.sh paper.pdf out.pdf [samples_dir] [seed]
#   extra renderer flags: RENDER_ARGS="--xscale 1.1"     layout messiness: MESS=1.5 (0 = off, 1 = default, 2 = wild)
#   notebook paper: PAPER=college (blank|college|wide|narrow|grid, see papers.json); compile your LaTeX with \usepackage[college]{notebook} (tex/notebook.sty)
# PDF -> items.tsv (python) -> messify (python) -> handwritten page PNGs (C++) -> flattened out.pdf
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
in="${1:?usage: handwrite.sh paper.pdf out.pdf [samples_dir] [seed]}"; out="${2:?missing out.pdf}"
samples="${3:-$root/samples}"; seed="${4:-1}"; scale=4

[[ -x "$root/build/render" ]] || { echo "Build first: make" >&2; exit 2; }

tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT

python3 "$root/tools/extract_items.py" "$in" -o "$tmp/items.tsv" --symbols "$root/symbols.json" --samples "$samples"
python3 "$root/tools/index_samples.py" "$samples"
python3 "$root/tools/messify.py" "$tmp/items.tsv" "$tmp/items_messy.tsv" --messiness "${MESS:-1}" --seed "$seed"
"$root/build/render" "$tmp/items_messy.tsv" "$samples" "$tmp/page" --scale "$scale" --seed "$seed" ${PAPER:+--papertype "$PAPER"} ${RENDER_ARGS:-}

python3 "$root/tools/pngs_to_pdf.py" "$out" --scale "$scale" $(ls "$tmp"/page-*.png | sort -V)