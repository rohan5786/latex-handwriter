// render.cpp -- items.tsv + samples/ -> handwritten page PNGs.
//
//   build/render items.tsv samples_dir out_prefix [--scale 4] [--seed 1] [--xscale 1.0] [--slant 0.14] [--bold 1.0]
//
// Writes out_prefix-1.png, out_prefix-2.png, ...   (--scale = pixels per PDF point)
//
// Per glyph record:
//   * key has samples -> pick one at random, scale by font size, anchor on the
//     baseline, add small random rotation/scale/offset
//   * stretch == 1    -> stretch the sample to the measured ink box instead
//   * no samples      -> black box (so missing symbols are impossible to miss)
// Per line record: a slightly wobbly pen stroke.
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include "papers_gen.h" // presets generated from papers.json by tools/papers.py

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

static const double PI = 3.14159265358979323846;
static const float INK[3] = {20, 22, 48};        // blue-black pen
static const float PEN_OPACITY = 0.93f;

// ---------------------------------------------------------------- data ----
struct Sample {                                  // one handwritten glyph image
    int w = 0, h = 0;
    std::vector<float> a;                        // alpha 0..1, row-major
    double baseline = 0, em = 1;                 // px from crop top; reference em in px
};
using Library = std::map<std::string, std::vector<Sample>>;

struct Glyph { std::string key; double x, y, size, adv; bool stretch; double ix0, iy0, ix1, iy1; std::string anchor, style; };
static double TEXT_EM = 100;                      // px: em of ordinary handwriting (from digits), for stroke-consistent stretching
static double XSCALE = 1.0;                       // --xscale: widen/narrow ordinary glyphs
static double SLANT  = 0.14;                      // --slant: shear for italic ('i') glyphs, tan(angle); 0 = off
static double BOLD   = 1.0;                       // --bold: stroke-thickening multiplier for bold ('b') glyphs; 0 = off
struct Line  { double x0, y0, x1, y1, t; };
struct Page  { int n = 0; double w = 0, h = 0; std::vector<Glyph> glyphs; std::vector<Line> lines; };

struct Canvas {
    int w, h;
    std::vector<float> d;                        // ink density 0..1
    Canvas(int w_, int h_) : w(w_), h(h_), d((size_t)w_ * h_, 0.f) {}
};

static std::vector<std::string> split_tabs(const std::string& s) {
    std::vector<std::string> out; std::string cur;
    for (char c : s) { if (c == '\t') { out.push_back(cur); cur.clear(); } else if (c != '\r') cur += c; }
    out.push_back(cur);
    return out;
}

static Library load_library(const std::string& dir) {
    Library lib;
    std::ifstream f(dir + "/index.tsv");
    if (!f) { fprintf(stderr, "cannot open %s/index.tsv (run tools/index_samples.py)\n", dir.c_str()); exit(1); }
    std::string line;
    while (std::getline(f, line)) {
        auto c = split_tabs(line);                // key file w h baseline cap em
        if (c.size() < 7) continue;
        int w, h, n;
        unsigned char* px = stbi_load((dir + "/" + c[0] + "/" + c[1]).c_str(), &w, &h, &n, 4);
        if (!px) { fprintf(stderr, "warn: cannot load %s/%s\n", c[0].c_str(), c[1].c_str()); continue; }
        Sample s; s.w = w; s.h = h; s.a.resize((size_t)w * h);
        for (size_t i = 0; i < s.a.size(); i++) s.a[i] = px[4 * i + 3] / 255.f;
        stbi_image_free(px);
        s.baseline = atof(c[4].c_str()); s.em = std::max(1.0, atof(c[6].c_str()));
        lib[c[0]].push_back(std::move(s));
    }
    return lib;
}

static std::vector<Page> load_items(const std::string& path) {
    std::vector<Page> pages;
    std::ifstream f(path);
    if (!f) { fprintf(stderr, "cannot open %s\n", path.c_str()); exit(1); }
    std::string line;
    while (std::getline(f, line)) {
        auto c = split_tabs(line);
        if (c[0] == "PAGE" && c.size() >= 4) {
            pages.emplace_back(); pages.back().n = atoi(c[1].c_str());
            pages.back().w = atof(c[2].c_str()); pages.back().h = atof(c[3].c_str());
        } else if (c[0] == "G" && c.size() >= 11 && !pages.empty()) {
            Glyph g{c[1], atof(c[2].c_str()), atof(c[3].c_str()), atof(c[4].c_str()), atof(c[5].c_str()),
                    c[6] == "1", 0, 0, 0, 0, c.size() > 11 ? c[11] : std::string("center"),
                    c.size() > 12 && c[12] != "-" ? c[12] : std::string()};
            if (g.stretch) { g.ix0 = atof(c[7].c_str()); g.iy0 = atof(c[8].c_str());
                             g.ix1 = atof(c[9].c_str()); g.iy1 = atof(c[10].c_str()); }
            pages.back().glyphs.push_back(g);
        } else if (c[0] == "L" && c.size() >= 6 && !pages.empty()) {
            pages.back().lines.push_back({atof(c[1].c_str()), atof(c[2].c_str()), atof(c[3].c_str()),
                                          atof(c[4].c_str()), atof(c[5].c_str())});
        }
    }
    return pages;
}

// ------------------------------------------------------------- drawing ----
static float tap(const Sample& s, int x, int y) {          // alpha, 0 outside
    return (x < 0 || y < 0 || x >= s.w || y >= s.h) ? 0.f : s.a[(size_t)y * s.w + x];
}
static float bilinear(const Sample& s, double x, double y) {
    int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    float fx = (float)(x - x0), fy = (float)(y - y0);
    return (1 - fy) * ((1 - fx) * tap(s, x0, y0) + fx * tap(s, x0 + 1, y0)) +
           fy * ((1 - fx) * tap(s, x0, y0 + 1) + fx * tap(s, x0 + 1, y0 + 1));
}

// Draw sample so its point (ax, ay) lands on canvas (dx, dy); scaled (sx, sy), rotated by rot.
// skew > 0 leans the glyph right (italic) by shearing about its anchor; bold > 0 thickens strokes by that many
// canvas pixels (max over a ring of offsets = a cheap dilation of the alpha mask).
static void stamp(Canvas& c, const Sample& s, double ax, double ay, double dx, double dy,
                  double sx, double sy, double rot, double skew = 0, double bold = 0) {
    double cs = std::cos(rot), sn = std::sin(rot);
    double minx = 1e18, miny = 1e18, maxx = -1e18, maxy = -1e18;
    for (int i = 0; i < 4; i++) {                              // bounding box of the transformed image
        double u = ((i & 1) ? s.w : 0) - ax, v = ((i & 2) ? s.h : 0) - ay;
        u *= sx; v *= sy;
        double qx = dx + cs * u - sn * v, qy = dy + sn * u + cs * v;
        minx = std::min(minx, qx); maxx = std::max(maxx, qx); miny = std::min(miny, qy); maxy = std::max(maxy, qy);
    }
    double padx = std::abs(skew) * (maxy - miny) + bold, pady = bold;      // room for the shear / thicker strokes
    int x0 = std::max(0, (int)std::floor(minx - padx) - 1), x1 = std::min(c.w - 1, (int)std::ceil(maxx + padx) + 1);
    int y0 = std::max(0, (int)std::floor(miny - pady) - 1), y1 = std::min(c.h - 1, (int)std::ceil(maxy + pady) + 1);
    int k = std::clamp((int)std::ceil(1.0 / std::min(sx, sy)), 1, 6);   // supersample when shrinking
    static const double RING[9][2] = {{0,0},{1,0},{-1,0},{0,1},{0,-1},{.7071,.7071},{-.7071,.7071},{.7071,-.7071},{-.7071,-.7071}};
    int no = bold > 0 ? 9 : 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float acc = 0;
            for (int j = 0; j < k; j++)
                for (int i = 0; i < k; i++) {
                    float best = 0;
                    for (int o = 0; o < no; o++) {
                        double Y = y + (j + 0.5) / k - dy + RING[o][1] * bold;
                        double X = x + (i + 0.5) / k - dx + RING[o][0] * bold;
                        X += skew * Y;                                                       // italic: up (Y < 0) leans right
                        double px = ax + (cs * X + sn * Y) / sx, py = ay + (-sn * X + cs * Y) / sy;   // inverse transform
                        best = std::max(best, bilinear(s, px - 0.5, py - 0.5));
                    }
                    acc += best;
                }
            float a = acc / (k * k) * PEN_OPACITY;
            if (a > 0) { float& d = c.d[(size_t)y * c.w + x]; d = 1 - (1 - d) * (1 - a); }  // overlapping ink darkens
        }
}

// Stretch a sample to height H (px) WITHOUT thickening its strokes: the top and bottom
// `capf` fractions keep text scale `sc`; only the middle stretches. If H is shorter than
// the sample's natural (text-scale) height, scale it down uniformly instead.
// (ax_s = sample x that lands on dest x ax_d; `top` = dest y of the top edge.)
static void stamp_tall(Canvas& c, const Sample& s, double ax_s, double ax_d, double top, double H,
                       double sx, double sc, double capf) {
    double ch = s.h, nat = ch * sc;
    bool nine = H > nat * 1.05;
    double capd = capf * ch * sc, ms = nine ? (H - 2 * capd) / ((1 - 2 * capf) * ch) : 1, suni = H / ch;
    double x0 = ax_d - ax_s * sx, x1 = ax_d + (s.w - ax_s) * sx;
    int X0 = std::max(0, (int)std::floor(x0) - 1), X1 = std::min(c.w - 1, (int)std::ceil(x1) + 1);
    int Y0 = std::max(0, (int)std::floor(top) - 1), Y1 = std::min(c.h - 1, (int)std::ceil(top + H) + 1);
    int k = std::clamp((int)std::ceil(1.0 / std::min(sx, nine ? std::min(sc, ms) : suni)), 1, 6);
    for (int y = Y0; y <= Y1; y++)
        for (int x = X0; x <= X1; x++) {
            float acc = 0;
            for (int j = 0; j < k; j++)
                for (int i = 0; i < k; i++) {
                    double t = y + (j + 0.5) / k - top;
                    if (t < 0 || t > H) continue;
                    double py = !nine ? t / suni
                              : t < capd ? t / sc
                              : t > H - capd ? (1 - capf) * ch + (t - (H - capd)) / sc
                              : capf * ch + (t - capd) / ms;
                    acc += bilinear(s, ax_s + (x + (i + 0.5) / k - ax_d) / sx - 0.5, py - 0.5);
                }
            float a = acc / (k * k) * PEN_OPACITY;
            if (a > 0) { float& d = c.d[(size_t)y * c.w + x]; d = 1 - (1 - d) * (1 - a); }
        }
}

static void fill_rect(Canvas& c, double x0, double y0, double x1, double y1) {
    for (int y = std::max(0, (int)y0); y <= std::min(c.h - 1, (int)y1); y++)
        for (int x = std::max(0, (int)x0); x <= std::min(c.w - 1, (int)x1); x++) c.d[(size_t)y * c.w + x] = 1.f;
}

static void disc(Canvas& c, double cx, double cy, double r) {
    for (int y = std::max(0, (int)(cy - r - 1)); y <= std::min(c.h - 1, (int)(cy + r + 1)); y++)
        for (int x = std::max(0, (int)(cx - r - 1)); x <= std::min(c.w - 1, (int)(cx + r + 1)); x++) {
            double dist = std::hypot(x + 0.5 - cx, y + 0.5 - cy);
            float a = (float)std::clamp(r + 0.5 - dist, 0.0, 1.0) * PEN_OPACITY;
            float& d = c.d[(size_t)y * c.w + x]; d = std::max(d, a);
        }
}

static void wobbly_line(Canvas& c, const Line& l, double S, std::mt19937& rng) {
    std::uniform_real_distribution<double> U(0, 1);
    double x0 = l.x0 * S, y0 = l.y0 * S, x1 = l.x1 * S, y1 = l.y1 * S;
    double len = std::hypot(x1 - x0, y1 - y0);
    if (len < 1) return;
    double ux = (x1 - x0) / len, uy = (y1 - y0) / len, nx = -uy, ny = ux;
    double over = 0.5 * S * U(rng);                               // pens overshoot a little
    x0 -= ux * over; y0 -= uy * over; x1 += ux * over; y1 += uy * over; len += 2 * over;
    double r = 1, amp = std::min(1.5, 0.4 + 0.004 * len);                // fixed pen radius (l.t ignored)
    double p1 = 2 * PI * U(rng), p2 = 2 * PI * U(rng);
    int n = (int)len + 2;
    for (int i = 0; i < n; i++) {
        double t = (double)i / (n - 1);
        double off = amp * (0.7 * std::sin(2 * PI * 1.1 * t + p1) + 0.3 * std::sin(2 * PI * 2.7 * t + p2));
        disc(c, x0 + (x1 - x0) * t + nx * off, y0 + (y1 - y0) * t + ny * off, r);
    }
}

static void draw_glyph(Canvas& c, const Glyph& g, const Library& lib, double S, std::mt19937& rng,
                       std::map<std::string, int>& missing) {
    std::uniform_real_distribution<double> U(-1, 1);
    auto it = lib.find(g.key);
    if (it == lib.end() || it->second.empty()) {                  // fallback: black box
        missing[g.key]++;
        double w = g.adv > 0 ? g.adv : 0.5 * g.size;
        if (g.stretch) fill_rect(c, g.ix0 * S, g.iy0 * S, g.ix1 * S, g.iy1 * S);
        else fill_rect(c, g.x * S, (g.y - 0.7 * g.size) * S, (g.x + w) * S, (g.y + 0.2 * g.size) * S);
        return;
    }
    const Sample& s = it->second[(size_t)(rng() % it->second.size())];
    double rot = U(rng) * 3.0 * PI / 180, jit = 1 + 0.05 * U(rng); // 1.5 --> 3.0 degrees
    if (g.stretch) {                                              // fit sample to measured ink box
        double W = (g.ix1 - g.ix0) * S, H = (g.iy1 - g.iy0) * S;
        double sc = g.size * S / TEXT_EM * jit;                   // TEXT scale: keeps stroke width equal to body text
        double sx = std::clamp(W / s.w, 0.7 * sc, 1.6 * sc);
        if (g.anchor == "topright")                               // radical: pin top-right end to the bar
            stamp_tall(c, s, s.w, g.ix1 * S, g.iy0 * S, H, sx, sc, 0.3);
        else
            stamp_tall(c, s, s.w / 2.0, (g.ix0 + g.ix1) / 2 * S, g.iy0 * S, H, sx, sc, 0.3);
    } else {                                                      // size by em, sit on the baseline
        double sc = g.size * S / s.em * jit;
        double adv = g.adv > 0 ? g.adv : 0.25 * g.size;           // zero-width accents: nudge right
        double cx = (g.x + adv / 2 + 0.03 * g.size * U(rng)) * S;
        double by = (g.y + 0.03 * g.size * U(rng)) * S;
        double sx = g.anchor == "fitw" ? 0.96 * adv * S / s.w * jit : sc * XSCALE;   // arrows: fit width to the glyph
        double skew = g.style.find('i') != std::string::npos ? SLANT : 0;
        double bold = g.style.find('b') != std::string::npos ? BOLD * 0.02 * g.size * S : 0;
        stamp(c, s, s.w / 2.0, s.baseline, cx, by, sx, sc, rot, skew, bold);
    }
}

// --------------------------------------------------------- paper & pen ----
// Applied when the ink canvas becomes an RGB image. Lengths are in pixels at --scale 4 and are
// rescaled by S/4 in main(), so the layout does not change with resolution.
struct Notebook
{
    bool ruled = false;      // --ruled 1: draw notebook rules behind the ink
    int thick = 10;          // --ruledthickness: rule line width
    int pinkOff = 200;       // --xoff:  x of the first (pink) margin line
    int pinkGap = 30;        // --xgap:  distance to the second margin line
    int blueOff = 370;       // --yoff:  y of the first (blue) horizontal rule
    int blueGap = 100;       // --ygap:  distance between horizontal rules
    const PaperPreset *paper = nullptr; // --papertype: preset from papers.json (overrides the manual --ruled fields)
    int ink = 0;             // --inkthickness: pen radius (px @ scale 4) added around every stroke; 0 = glyphs as drawn.
                             // Depends on your samples: thin pen -> try 2-10, normal pen -> 0-2
};


// Grow every ink pixel into a soft disc of radius `t` (a cheap "thicker pen").
static Canvas thicken(const Canvas &c, int t)
{
    Canvas out(c.w, c.h);
    if (t <= 0)
    {
        out.d = c.d;
        return out;
    }
    struct Tap
    {
        int dx, dy;
        float p;
    };
    std::vector<Tap> kernel; // built once: full opacity inside the disc, 1px anti-aliased rim
    for (int iy = -t; iy <= t; iy++)
        for (int ix = -t; ix <= t; ix++)
        {
            float d = std::sqrt((float)(ix * ix + iy * iy));
            if (d > t)
                continue;
            float e = t - d + 0.5f;
            kernel.push_back({ix, iy, PEN_OPACITY * (e <= 1 ? e : 1.f)});
        }
    for (int y = 0; y < c.h; y++)
        for (int x = 0; x < c.w; x++)
        {
            if (c.d[(size_t)y * c.w + x] <= 0.1f)
                continue;
            for (const Tap &k : kernel)
            {
                int X = x + k.dx, Y = y + k.dy; // bounds-check x AND y (no wrap-around at row ends)
                if (X < 0 || Y < 0 || X >= c.w || Y >= c.h)
                    continue;
                float &v = out.d[(size_t)Y * c.w + X];
                v = std::max(v, k.p);
            }
        }
    return out;
}


// fraction of pixel [i, i+1) covered by a line of thickness th centred on c (all in pixels): anti-aliased rules.
static void add_line(std::vector<float> &cov, double c, double th)
{
    int lo = std::max(0, (int)std::floor(c - th / 2)), hi = std::min((int)cov.size() - 1, (int)std::floor(c + th / 2));
    for (int i = lo; i <= hi; i++)
    {
        double a = std::min<double>(i + 1, c + th / 2) - std::max<double>(i, c - th / 2);
        cov[i] = std::max(cov[i], (float)std::clamp(a, 0.0, 1.0));
    }
}


// paper preset to per-[row|column] line coverage; rules sit just under the baselines (TeX baseline = rule's top edge)
struct PaperCoverage
{
    std::vector<float> rows, cols, margin;
};
static PaperCoverage paper_coverage(const PaperPreset &pp, double S, int w, int h)
{
    PaperCoverage pc{std::vector<float>(h, 0.f), std::vector<float>(w, 0.f), std::vector<float>(w, 0.f)};
    double th = std::max(PAPER_THICK * S, 1.0), th_pt = th / S;
    if (pp.kind == 0)
        return pc;
    for (double y = pp.first_baseline - pp.pitch; y * S < h; y += pp.pitch) // starts one line above the 1st baseline = the title line
        add_line(pc.rows, (y + th_pt / 2) * S, th);
    if (pp.kind == 1 && pp.margin_x >= 0)
        add_line(pc.margin, pp.margin_x * S, th);
    if (pp.kind == 2)
        for (double x = pp.text_left - std::ceil(pp.text_left / pp.pitch) * pp.pitch; x * S < w; x += pp.pitch)
            add_line(pc.cols, x * S, th);
    return pc;
}


static void write_png(const Canvas &c, const std::string &path, const Notebook &nb, double S)
{
    Canvas ink = thicken(c, nb.ink);
    PaperCoverage pc = nb.paper ? paper_coverage(*nb.paper, S, c.w, c.h) : PaperCoverage{};
    std::vector<unsigned char> rgb((size_t)c.w * c.h * 3);
    static const int PINK[3] = {243, 183, 208}, BLUE[3] = {193, 212, 220};

    for (int y = 0; y < c.h; y++)
    {
        if (y % 64 == 0)
        { // progress
            printf("|");
            fflush(stdout);
        }
        for (int x = 0; x < c.w; x++)
        {
            size_t i = (size_t)y * c.w + x;
            const int *paper = nullptr; // nullptr = white
            float base[3] = {255.f, 255.f, 255.f};
            if (nb.paper)
            {
                // preset: blend anti-aliased rule / grid colour, then the margin line
                float m = std::max(pc.rows[y], pc.cols[x]);
                for (int k = 0; k < 3; k++)
                {
                    base[k] = 255.f * (1 - m) + PAPER_RULE[k] * m;
                    base[k] = base[k] * (1 - pc.margin[x]) + PAPER_MARGIN[k] * pc.margin[x];
                }
            }
            else if (nb.ruled)
            {
                if (y >= nb.blueOff && (y - nb.blueOff) % std::max(1, nb.blueGap) < nb.thick)
                    paper = BLUE;
                if ((x > nb.pinkOff && x < nb.pinkOff + nb.thick) ||
                    (x > nb.pinkOff + nb.pinkGap && x < nb.pinkOff + nb.thick + nb.pinkGap))
                    paper = PINK;
            }
            float a = ink.d[i];
            for (int k = 0; k < 3; k++)
            {
                float b = paper ? (float)paper[k] : base[k];
                rgb[3 * i + k] = (unsigned char)std::lround(INK[k] * a + b * (1 - a));
            }
        }
    }
    printf("\nWriting PNG...\n");
    fflush(stdout);
    if (!stbi_write_png(path.c_str(), c.w, c.h, 3, rgb.data(), c.w * 3))
        fprintf(stderr, "failed to write %s\n", path.c_str());
}


static void title()
{
    printf(" _         _____   __  __                            \n| |    __ |_   _|__\\ \\/ /                             \n| |   / _` || |/ _ \\\\  /                              \n| |__| (_| || |  __//  \\                              \n|_____\\__,_||_|\\___/_/\\_\\              _ _            \n| | | | __ _ _ __   __| |_      ___ __(_) |_ ___ _ __ \n| |_| |/ _` | '_ \\ / _` \\ \\ /\\ / / '__| | __/ _ \\ '__|\n|  _  | (_| | | | | (_| |\\ V  V /| |  | | ||  __/ |   \n|_| |_|\\__,_|_| |_|\\__,_| \\_/\\_/ |_|  |_|\\__\\___|_|   \n\n");
}


int main(int argc, char **argv)
{
    title();
    if (argc < 4)
    {
        fprintf(stderr,
                "usage: %s items.tsv samples_dir out_prefix [--scale 4] [--seed 1] [--xscale 1.0] [--slant 0.14] [--bold 1.0]\n"
                "          [--papertype 0|blank 1|college 2|wide 3|narrow 4|grid] [--inkthickness 0] [custom paper: --ruled 0|1 --ruledthickness 10 --xoff 200 --xgap 30 --yoff 370 --ygap 100]\n",
                argv[0]);
        return 2;
    }
    double S = 4;
    unsigned seed = 1;
    Notebook nb;
    for (int i = 4; i + 1 < argc; i += 2)
    {
        std::string a = argv[i];
        double v = atof(argv[i + 1]);
        if (a == "--scale") S = v;
        else if (a == "--seed") seed = (unsigned)atoi(argv[i + 1]);
        else if (a == "--xscale") XSCALE = v;
        else if (a == "--slant") SLANT = v;
        else if (a == "--bold") BOLD = v;
        else if (a == "--papertype")
        {
            // number or name from papers.json (--papertype [<N>|<papertype>])
            nb.paper = nullptr;
            for (int j = 0; j < N_PAPERS; j++)
                // very convenient unsigned char logic maps to digit [0,255]
                if (a.size() && (std::string(PAPERS[j].name) == argv[i + 1] || (isdigit((unsigned char)argv[i + 1][0]) && PAPERS[j].id == atoi(argv[i + 1]))))
                    nb.paper = &PAPERS[j];
            if (!nb.paper)
            {
                fprintf(stderr, "unknown --papertype '%s'; choose one of:", argv[i + 1]);
                for (int j = 0; j < N_PAPERS; j++)
                    fprintf(stderr, "  %d=%s", PAPERS[j].id, PAPERS[j].name);
                fprintf(stderr, "\n");
                return 2;
            }
        }
        else if (a == "--ruled") nb.ruled = v != 0;
        else if (a == "--ruledthickness") nb.thick = (int)v;
        else if (a == "--xoff") nb.pinkOff = (int)v;
        else if (a == "--xgap") nb.pinkGap = (int)v;
        else if (a == "--yoff") nb.blueOff = (int)v;
        else if (a == "--ygap") nb.blueGap = (int)v;
        else if (a == "--inkthickness") nb.ink = (int)v;
        else fprintf(stderr, "warn: unknown option %s\n", a.c_str());
    }
    // pixel values above are given for --scale 4; scale them (but never the on/off flag)
    double k4 = S / 4.0;
    for (int *p : {&nb.thick, &nb.pinkOff, &nb.pinkGap, &nb.blueOff, &nb.blueGap, &nb.ink})
        *p = (int)std::lround(*p * k4);

    Library lib = load_library(argv[2]);
    {
        double sum = 0;
        int n = 0; // text em = average em of the digit samples
        for (auto &kv : lib)
            if (kv.first.rfind("digit_", 0) == 0)
                for (auto &sm : kv.second)
                {
                    sum += sm.em;
                    n++;
                }
        if (n)
            TEXT_EM = sum / n;
    }
    std::vector<Page> pages = load_items(argv[1]);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> U(-1, 1);
    std::map<std::string, int> missing;
    for (const Page &p : pages)
    {
        printf("Page %d\nDrawing glyphs...\n", p.n);
        Canvas c((int)std::ceil(p.w * S), (int)std::ceil(p.h * S));
        for (const Line &l0 : p.lines)
        {
            Line l = l0; // tilt the far end sideways by up to +-1% of the length (hand-drawn, never perfectly straight)
            double len = std::hypot(l.x1 - l.x0, l.y1 - l.y0);
            if (len > 0)
            {
                double off = 0.01 * len * U(rng), nx = -(l.y1 - l.y0) / len, ny = (l.x1 - l.x0) / len;
                l.x1 += nx * off;
                l.y1 += ny * off;
            }
            wobbly_line(c, l, S, rng);
        }
        for (const Glyph &g : p.glyphs)
            draw_glyph(c, g, lib, S, rng, missing);
        std::string out = std::string(argv[3]) + "-" + std::to_string(p.n) + ".png";
        printf("Writing framebuffer:\n");
        write_png(c, out, nb, S);
        printf("wrote %s (%zu glyphs, %zu lines)\n\n", out.c_str(), p.glyphs.size(), p.lines.size());
    }
    if (!missing.empty()) // tests/render_smoke.sh greps for this header
    {
        fprintf(stderr, "black boxes drawn (no samples):\n");
        for (auto &kv : missing)
            fprintf(stderr, "  %s x%d\n", kv.first.c_str(), kv.second);
    }
    return 0;
}