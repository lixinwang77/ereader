#!/usr/bin/env python3
"""Quantize a portrait PNG to packed 2bpp BWRY matching firmware gfx buffer.

Palette (epd_driver.h): 0 black, 1 white, 2 yellow, 3 red
Packing: 4 pixels/byte, MSB-first (same as gfx_set_pixel).
Default size: 552×768 (GFX_W × GFX_H).

Two modes (the 传书 page has a JS port of both; tools/check_web_quantize.py checks they match):

  clean (default)  auto levels + chroma-aware saturation, then every colour is mapped into the
                   gamut the four inks can actually mix (the BWRY tetrahedron) and re-mixed to
                   prefer inks close to its own lightness (fewer black dots in light areas, fewer
                   white dots in dark ones), then serpentine Floyd–Steinberg (85% error) that only
                   uses the inks that colour needs. Errors stay bounded, so out-of-gamut
                   blues/greens no longer turn into yellow/red speckle and photos lose the yellow
                   cast.
  fine             exact gamut colour (no lightness re-mix) and full error diffusion: truest
                   colour, more grain.
  classic          the previous quantizer: rule classify + 62% Floyd–Steinberg toward INK_SRGB.
"""

from __future__ import annotations

import argparse
import math
import sys
from pathlib import Path

from PIL import Image

LOCK_W, LOCK_H = 552, 768

INK_SRGB = [
    (28, 28, 32),
    (222, 222, 212),
    (224, 186, 30),
    (168, 32, 36),
]
PREVIEW_RGB = list(INK_SRGB)

CONTRAST = 1.02
SAT = 1.08
DIST_W = (1.0, 1.0, 1.0)
# Legacy classify anchors (match first shipped web quantizer); diffusion targets are INK_SRGB.
_CLASSIFY_ANCHOR = [(8, 9, 14), (240, 236, 226), (222, 182, 96), (176, 40, 36)]

_FS = ((1, 0, 7), (-1, 1, 3), (0, 1, 5), (1, 1, 1))
_KERNEL_DIV = 16.0
# Diffuse only part of each step's error — less speckle, keeps mixed 4-ink tones.
ERROR_STRENGTH = 0.62
# Anchor shadows to panel black; avoid FS lifting true blacks into gray/yellow speckle.
BLACK_ANCHOR_MAX = 50.0
BLACK_SUM_MAX = 72.0
BLACK_DIFFUSE_MAX = 55.0


def _clamp_byte(v: float) -> float:
    return 0.0 if v < 0.0 else 255.0 if v > 255.0 else v


def apply_boost(r: float, g: float, b: float) -> tuple[float, float, float]:
    r = (r - 128.0) * CONTRAST + 128.0
    g = (g - 128.0) * CONTRAST + 128.0
    b = (b - 128.0) * CONTRAST + 128.0
    lum = (r + g + b) / 3.0
    r = lum + (r - lum) * SAT
    g = lum + (g - lum) * SAT
    b = lum + (b - lum) * SAT
    return _clamp_byte(r), _clamp_byte(g), _clamp_byte(b)


def nearest_ink_srgb(r: float, g: float, b: float) -> int:
    best_i = 0
    best_d = 1e30
    wr, wg, wb = DIST_W
    for i, (ir, ig, ib) in enumerate(INK_SRGB):
        dr, dg, db = r - ir, g - ig, b - ib
        d = wr * dr * dr + wg * dg * dg + wb * db * db
        if d < best_d:
            best_d = d
            best_i = i
    return best_i


def classify_ink(r: float, g: float, b: float) -> int:
    if r + g + b < 90:
        return 0
    if r > 120 and r > g + 50 and r > b + 50 and g < 110:
        return 3
    if r > 90 and g > 70 and (g + 30) > b and r + g > 2.2 * b:
        return 2
    if r > 160 and g > 160:
        return 1
    if max(r, g, b) < 140:
        return 0
    best_i = 0
    best_d = 1e18
    for i, (pr, pg, pb) in enumerate(_CLASSIFY_ANCHOR):
        dr, dg, db = r - pr, g - pg, b - pb
        d = dr * dr + dg * dg + db * db
        if d < best_d:
            best_d = d
            best_i = i
    return best_i


def pick_ink(r: float, g: float, b: float) -> int:
    if max(r, g, b) <= BLACK_ANCHOR_MAX or (r + g + b) <= BLACK_SUM_MAX:
        return 0
    return classify_ink(r, g, b)


def quantize_classic(im: Image.Image, dither: bool = True, boost: bool = False) -> tuple[list[int], Image.Image]:
    w, h = im.size
    src = im.convert("RGB")
    px = src.load()
    err = [[0.0, 0.0, 0.0] for _ in range(w * h)]
    codes: list[int] = [0] * (w * h)
    out = Image.new("RGB", (w, h))
    out_px = out.load()

    for y in range(h):
        for x in range(w):
            i = y * w + x
            r0, g0, b0 = px[x, y]
            if boost:
                r0, g0, b0 = apply_boost(r0, g0, b0)
            r = r0 + err[i][0]
            g = g0 + err[i][1]
            b = b0 + err[i][2]
            code = pick_ink(r, g, b)
            codes[i] = code
            ir, ig, ib = INK_SRGB[code]
            out_px[x, y] = (ir, ig, ib)
            if not dither:
                continue
            if code == 0 and max(r, g, b) <= BLACK_DIFFUSE_MAX:
                continue
            er = (r - ir) * ERROR_STRENGTH
            eg = (g - ig) * ERROR_STRENGTH
            eb = (b - ib) * ERROR_STRENGTH

            def add(nx: int, ny: int, fr: float) -> None:
                if 0 <= nx < w and 0 <= ny < h:
                    j = ny * w + nx
                    err[j][0] += er * fr
                    err[j][1] += eg * fr
                    err[j][2] += eb * fr

            add(x + 1, y, 7 / _KERNEL_DIV)
            add(x - 1, y + 1, 3 / _KERNEL_DIV)
            add(x, y + 1, 5 / _KERNEL_DIV)
            add(x + 1, y + 1, 1 / _KERNEL_DIV)
    return codes, out


# ---------------------------------------------------------------------------
# clean mode
#
# Float maths below is written so the JS port (web/index.html) does the same IEEE operations in
# the same order: no ** / pow, only + - * / and sqrt. Keep both in step.

CLEAN_LEVELS_LO = 0.005  # auto-levels clip fraction, dark end
CLEAN_LEVELS_HI = 0.005  # auto-levels clip fraction, light end
CLEAN_LEVELS_LO_MAX = 48  # never treat a luma above this as the black point
CLEAN_LEVELS_HI_MIN = 200  # never treat a luma below this as the white point
CLEAN_OUT_LO = 0.0
CLEAN_OUT_HI = 270.0  # >255: the lightest ~6% of the range lands on paper white, so pale
#                       backgrounds come out clean instead of sprinkled with black dots
CLEAN_SAT = 1.1  # saturation gain for clearly coloured pixels
CLEAN_CHROMA_KNEE = 16.0  # chroma below ~this is damped, so faint tints (greyish walls,
#                           paper, skin highlights) do not get stray red/yellow dots
CLEAN_GAMUT_WL = 3.0  # luma weight when mapping a colour into the ink gamut (keep lightness)
CLEAN_PICK_WL = 2.5  # luma weight when choosing the ink (prefer inks of similar lightness)
CLEAN_SMOOTH = 3.0  # weight of the "inks of similar lightness" term (0 = exact gamut colour)
CLEAN_SMOOTH_CW = 2.0  # chroma weight inside that re-mix: keeps greys grey and hues put
CLEAN_MIN_INK = 0.05  # yellow/red share below this is dropped from a pixel's target mix
CLEAN_ERR_STRENGTH = 0.85  # "clean": spread 85% of each error, a bit less grain
FINE_ERR_STRENGTH = 1.0  # "fine": full error diffusion and no smooth re-mix, truest colour
CLEAN_ERR_CLAMP = 255.0
_CLEAN_FS = ((1, 0, 7.0 / 16.0), (-1, 1, 3.0 / 16.0), (0, 1, 5.0 / 16.0), (1, 1, 1.0 / 16.0))
_FACES = ((0, 1, 2), (0, 1, 3), (0, 2, 3), (1, 2, 3))
# Ink subsets for the smooth re-mix: the full set first, then faces, edges and single inks.
_SUBSETS = (
    (0, 1, 2, 3),
    (0, 1, 2), (0, 1, 3), (0, 2, 3), (1, 2, 3),
    (0, 1), (0, 2), (0, 3), (1, 2), (1, 3), (2, 3),
    (0,), (1,), (2,), (3,),
)


def _opp(r: float, g: float, b: float, wl: float) -> tuple[float, float, float]:
    """Opponent space: weighted luma, red–green, yellow–blue. Linear, so the ink gamut stays a
    tetrahedron and barycentric weights carry straight back to RGB."""
    return ((0.299 * r + 0.587 * g + 0.114 * b) * wl, r - g, (r + g) * 0.5 - b)


def _dot(a: tuple[float, float, float], b: tuple[float, float, float]) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _sub(a, b) -> tuple[float, float, float]:
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _closest_on_triangle(p, a, b, c) -> tuple[float, float, float]:
    """Barycentric (u, v, w) of the point of triangle abc closest to p (Ericson, RTCD 5.1.5)."""
    ab = _sub(b, a)
    ac = _sub(c, a)
    ap = _sub(p, a)
    d1 = _dot(ab, ap)
    d2 = _dot(ac, ap)
    if d1 <= 0.0 and d2 <= 0.0:
        return (1.0, 0.0, 0.0)
    bp = _sub(p, b)
    d3 = _dot(ab, bp)
    d4 = _dot(ac, bp)
    if d3 >= 0.0 and d4 <= d3:
        return (0.0, 1.0, 0.0)
    vc = d1 * d4 - d3 * d2
    if vc <= 0.0 and d1 >= 0.0 and d3 <= 0.0:
        v = d1 / (d1 - d3)
        return (1.0 - v, v, 0.0)
    cp = _sub(p, c)
    d5 = _dot(ab, cp)
    d6 = _dot(ac, cp)
    if d6 >= 0.0 and d5 <= d6:
        return (0.0, 0.0, 1.0)
    vb = d5 * d2 - d1 * d6
    if vb <= 0.0 and d2 >= 0.0 and d6 <= 0.0:
        w = d2 / (d2 - d6)
        return (1.0 - w, 0.0, w)
    va = d3 * d6 - d5 * d4
    if va <= 0.0 and (d4 - d3) >= 0.0 and (d5 - d6) >= 0.0:
        w = (d4 - d3) / ((d4 - d3) + (d5 - d6))
        return (0.0, 1.0 - w, w)
    denom = 1.0 / (va + vb + vc)
    v = vb * denom
    w = vc * denom
    return (1.0 - v - w, v, w)


def _solve(a: list[list[float]], n: int) -> list[float] | None:
    """Gauss–Jordan with partial pivoting on an n×(n+1) augmented matrix (modified in place)."""
    for col in range(n):
        piv = col
        best = abs(a[col][col])
        for r in range(col + 1, n):
            v = abs(a[r][col])
            if v > best:
                best = v
                piv = r
        if best < 1e-9:
            return None
        if piv != col:
            a[col], a[piv] = a[piv], a[col]
        for r in range(n):
            if r == col:
                continue
            f = a[r][col] / a[col][col]
            if f == 0.0:
                continue
            for k in range(col, n + 1):
                a[r][k] = a[r][k] - f * a[col][k]
    return [a[i][n] / a[i][i] for i in range(n)]


class _Gamut:
    def __init__(self) -> None:
        self.p = [_opp(r, g, b, CLEAN_GAMUT_WL) for (r, g, b) in INK_SRGB]
        self.s = [_opp(r, g, b, CLEAN_PICK_WL) for (r, g, b) in INK_SRGB]
        self.lum = [0.299 * r + 0.587 * g + 0.114 * b for (r, g, b) in INK_SRGB]
        self.pq = [(v[0], v[1] * CLEAN_SMOOTH_CW, v[2] * CLEAN_SMOOTH_CW) for v in self.p]
        self.gram = [[_dot(self.pq[i], self.pq[j]) for j in range(4)] for i in range(4)]
        p0, p1, p2, p3 = self.p
        e1, e2, e3 = _sub(p1, p0), _sub(p2, p0), _sub(p3, p0)
        # Inverse of the 3×3 matrix whose columns are e1, e2, e3.
        a, b, c = e1[0], e2[0], e3[0]
        d, e, f = e1[1], e2[1], e3[1]
        g, h, i = e1[2], e2[2], e3[2]
        det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
        self.inv = (
            ((e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det),
            ((f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det),
            ((d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det),
        )

    def smooth(self, w0: list[float], lam: float) -> list[float]:
        """Re-mix an in-gamut colour so it prefers inks close to its own lightness.

        Minimises |mix(w) - target|^2 + lam * sum_k w_k * (luma_k - luma_target)^2 over ink
        weights w >= 0, sum w = 1 (a small convex QP, solved exactly by trying each ink subset).
        A light skin tone then leans on white/yellow/red instead of white plus scattered black
        dots, and pale backgrounds lose their dark speckle: fewer high-contrast dots, i.e. less
        visible grain, for a small colour shift."""
        p = self.pq
        lum = self.lum
        lt = w0[0] * lum[0] + w0[1] * lum[1] + w0[2] * lum[2] + w0[3] * lum[3]
        t = (
            w0[0] * p[0][0] + w0[1] * p[1][0] + w0[2] * p[2][0] + w0[3] * p[3][0],
            w0[0] * p[0][1] + w0[1] * p[1][1] + w0[2] * p[2][1] + w0[3] * p[3][1],
            w0[0] * p[0][2] + w0[1] * p[1][2] + w0[2] * p[2][2] + w0[3] * p[3][2],
        )
        c = [(lum[k] - lt) * (lum[k] - lt) for k in range(4)]
        g = self.gram
        lin = [2.0 * _dot(p[k], t) - lam * c[k] for k in range(4)]
        best = w0
        best_f = 1e300
        for si, sub in enumerate(_SUBSETS):
            n = len(sub)
            # KKT system: [2G_S 1; 1^T 0] [w; mu] = [lin_S; 1]
            a = [[0.0] * (n + 2) for _ in range(n + 1)]
            for i in range(n):
                for j in range(n):
                    a[i][j] = 2.0 * g[sub[i]][sub[j]]
                a[i][n] = 1.0
                a[i][n + 1] = lin[sub[i]]
                a[n][i] = 1.0
            a[n][n + 1] = 1.0
            x = _solve(a, n + 1)
            if x is None:
                continue
            ok = True
            for i in range(n):
                if x[i] < 0.0:
                    ok = False
                    break
            if not ok:
                continue
            w = [0.0, 0.0, 0.0, 0.0]
            for i in range(n):
                w[sub[i]] = x[i]
            m0 = w[0] * p[0][0] + w[1] * p[1][0] + w[2] * p[2][0] + w[3] * p[3][0] - t[0]
            m1 = w[0] * p[0][1] + w[1] * p[1][1] + w[2] * p[2][1] + w[3] * p[3][1] - t[1]
            m2 = w[0] * p[0][2] + w[1] * p[1][2] + w[2] * p[2][2] + w[3] * p[3][2] - t[2]
            f = m0 * m0 + m1 * m1 + m2 * m2 + lam * (w[0] * c[0] + w[1] * c[1] + w[2] * c[2] + w[3] * c[3])
            if si == 0:
                return w  # interior optimum of a convex problem: nothing on a face can beat it
            if f < best_f:
                best_f = f
                best = w
        return best

    def weights(self, q: tuple[float, float, float]) -> list[float]:
        """Ink weights of the in-gamut colour nearest to q (q itself when it is inside)."""
        p = self.p
        d = _sub(q, p[0])
        inv = self.inv
        w1 = inv[0][0] * d[0] + inv[0][1] * d[1] + inv[0][2] * d[2]
        w2 = inv[1][0] * d[0] + inv[1][1] * d[1] + inv[1][2] * d[2]
        w3 = inv[2][0] * d[0] + inv[2][1] * d[1] + inv[2][2] * d[2]
        w0 = 1.0 - w1 - w2 - w3
        if w0 >= 0.0 and w1 >= 0.0 and w2 >= 0.0 and w3 >= 0.0:
            return [w0, w1, w2, w3]
        best = [1.0, 0.0, 0.0, 0.0]
        best_d = 1e30
        for fa, fb, fc in _FACES:
            u, v, w = _closest_on_triangle(q, p[fa], p[fb], p[fc])
            x0 = u * p[fa][0] + v * p[fb][0] + w * p[fc][0] - q[0]
            x1 = u * p[fa][1] + v * p[fb][1] + w * p[fc][1] - q[1]
            x2 = u * p[fa][2] + v * p[fb][2] + w * p[fc][2] - q[2]
            dd = x0 * x0 + x1 * x1 + x2 * x2
            if dd < best_d:
                best_d = dd
                best = [0.0, 0.0, 0.0, 0.0]
                best[fa] = u
                best[fb] = v
                best[fc] = w
        return best


def clean_levels(pixels: list[tuple[int, int, int]]) -> tuple[int, int]:
    """Black/white points from the integer luma histogram, clipping CLEAN_LEVELS_* each end."""
    hist = [0] * 256
    for r, g, b in pixels:
        hist[(77 * r + 150 * g + 29 * b + 128) >> 8] += 1
    n = len(pixels)
    lo, acc = 0, 0
    for v in range(256):
        acc += hist[v]
        if acc > n * CLEAN_LEVELS_LO:
            lo = v
            break
    hi, acc = 255, 0
    for v in range(255, -1, -1):
        acc += hist[v]
        if acc > n * CLEAN_LEVELS_HI:
            hi = v
            break
    return min(lo, CLEAN_LEVELS_LO_MAX), max(hi, CLEAN_LEVELS_HI_MIN)


def quantize_clean(
    im: Image.Image,
    dither: bool = True,
    strength: float = CLEAN_ERR_STRENGTH,
    smooth: float = CLEAN_SMOOTH,
) -> tuple[list[int], Image.Image]:
    w, h = im.size
    rgb = im.convert("RGB")
    pixels = list(getattr(rgb, "get_flattened_data", rgb.getdata)())
    gam = _Gamut()
    lo, hi = clean_levels(pixels)
    scale = (CLEAN_OUT_HI - CLEAN_OUT_LO) / (hi - lo)
    cache: dict[tuple[int, int, int], tuple[float, float, float, int]] = {}
    targets: list[tuple[float, float, float, int]] = [None] * (w * h)  # type: ignore[list-item]
    for idx, px in enumerate(pixels):
        t = cache.get(px)
        if t is None:
            r = CLEAN_OUT_LO + (px[0] - lo) * scale
            g = CLEAN_OUT_LO + (px[1] - lo) * scale
            b = CLEAN_OUT_LO + (px[2] - lo) * scale
            y = 0.299 * r + 0.587 * g + 0.114 * b
            cr = r - g
            cb = (r + g) * 0.5 - b
            cc = math.sqrt(cr * cr + cb * cb)
            f = CLEAN_SAT * cc / (cc + CLEAN_CHROMA_KNEE)
            r = y + (r - y) * f
            g = y + (g - y) * f
            b = y + (b - y) * f
            wt = gam.weights(_opp(r, g, b, CLEAN_GAMUT_WL))
            if smooth > 0.0:
                wt = gam.smooth(wt, smooth)
            # Drop a tiny yellow/red share: it would only sprinkle isolated colour dots.
            if wt[2] < CLEAN_MIN_INK:
                wt[2] = 0.0
            if wt[3] < CLEAN_MIN_INK:
                wt[3] = 0.0
            sw = wt[0] + wt[1] + wt[2] + wt[3]
            w0, w1, w2, w3 = wt[0] / sw, wt[1] / sw, wt[2] / sw, wt[3] / sw
            k, wh, ye, re = INK_SRGB
            tr = w0 * k[0] + w1 * wh[0] + w2 * ye[0] + w3 * re[0]
            tg = w0 * k[1] + w1 * wh[1] + w2 * ye[1] + w3 * re[1]
            tb = w0 * k[2] + w1 * wh[2] + w2 * ye[2] + w3 * re[2]
            mask = 3 | (4 if w2 > 0.0 else 0) | (8 if w3 > 0.0 else 0)  # bit k: ink k allowed
            t = (tr, tg, tb, mask)
            cache[px] = t
        targets[idx] = t

    sel = gam.s
    err = [0.0] * (w * h * 3)
    codes = [0] * (w * h)
    lim = CLEAN_ERR_CLAMP
    for y in range(h):
        rev = (y & 1) == 1
        for xi in range(w):
            x = w - 1 - xi if rev else xi
            i = y * w + x
            tr, tg, tb, mask = targets[i]
            r = tr + err[i * 3]
            g = tg + err[i * 3 + 1]
            b = tb + err[i * 3 + 2]
            ql, qa, qb = _opp(r, g, b, CLEAN_PICK_WL)
            best = 0
            best_d = 1e30
            for k in range(4):
                if not (mask >> k) & 1:
                    continue
                s = sel[k]
                dl, da, db = ql - s[0], qa - s[1], qb - s[2]
                d = dl * dl + da * da + db * db
                if d < best_d:
                    best_d = d
                    best = k
            codes[i] = best
            if not dither:
                continue
            ink = INK_SRGB[best]
            er = (r - ink[0]) * strength
            eg = (g - ink[1]) * strength
            eb = (b - ink[2]) * strength
            for dx, dy, fr in _CLEAN_FS:
                nx = x - dx if rev else x + dx
                ny = y + dy
                if 0 <= nx < w and ny < h:
                    j = (ny * w + nx) * 3
                    v = err[j] + er * fr
                    err[j] = lim if v > lim else -lim if v < -lim else v
                    v = err[j + 1] + eg * fr
                    err[j + 1] = lim if v > lim else -lim if v < -lim else v
                    v = err[j + 2] + eb * fr
                    err[j + 2] = lim if v > lim else -lim if v < -lim else v

    out = Image.new("RGB", (w, h))
    out.putdata([INK_SRGB[c] for c in codes])
    return codes, out


MODES = ("clean", "fine", "classic")


def quantize(
    im: Image.Image, dither: bool = True, boost: bool = False, mode: str = "clean"
) -> tuple[list[int], Image.Image]:
    """mode 'clean' (default), 'fine' or 'classic'; boost only applies to classic."""
    if mode == "classic":
        return quantize_classic(im, dither=dither, boost=boost)
    if mode == "clean":
        return quantize_clean(im, dither=dither, strength=CLEAN_ERR_STRENGTH)
    if mode == "fine":
        return quantize_clean(im, dither=dither, strength=FINE_ERR_STRENGTH, smooth=0.0)
    raise ValueError(f"unknown mode {mode!r}")


def pack_2bpp(codes: list[int], w: int, h: int) -> bytes:
    if w % 4 != 0:
        raise ValueError(f"width {w} must be multiple of 4")
    row_bytes = w // 4
    out = bytearray(row_bytes * h)
    for y in range(h):
        for bx in range(row_bytes):
            i = y * w + bx * 4
            b = (
                ((codes[i] & 3) << 6)
                | ((codes[i + 1] & 3) << 4)
                | ((codes[i + 2] & 3) << 2)
                | (codes[i + 3] & 3)
            )
            out[y * row_bytes + bx] = b
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("src", type=Path, help="source PNG/JPEG")
    ap.add_argument("dst", type=Path, help="output .bin (packed 2bpp)")
    ap.add_argument("--width", type=int, default=LOCK_W)
    ap.add_argument("--height", type=int, default=LOCK_H)
    ap.add_argument("--no-dither", action="store_true")
    ap.add_argument("--mode", choices=MODES, default="clean", help="clean (default), fine or classic")
    ap.add_argument("--boost", action="store_true", help="classic mode only: mild contrast/saturation")
    ap.add_argument("--preview", type=Path, default=None, help="write RGB preview PNG")
    args = ap.parse_args()

    im = Image.open(args.src)
    if im.size != (args.width, args.height):
        im = im.resize((args.width, args.height), Image.Resampling.LANCZOS)
        print(f"resized → {args.width}x{args.height}", file=sys.stderr)

    codes, preview = quantize(im, dither=not args.no_dither, boost=args.boost, mode=args.mode)
    blob = pack_2bpp(codes, args.width, args.height)
    args.dst.parent.mkdir(parents=True, exist_ok=True)
    args.dst.write_bytes(blob)
    print(f"wrote {args.dst} ({len(blob)} bytes)")

    if args.preview:
        args.preview.parent.mkdir(parents=True, exist_ok=True)
        preview.save(args.preview)
        print(f"preview {args.preview}")

    expected = (args.width // 4) * args.height
    if len(blob) != expected:
        print(f"ERROR size {len(blob)} != {expected}", file=sys.stderr)
        return 1
    hist = [0, 0, 0, 0]
    for c in codes:
        hist[c] += 1
    names = ("black", "white", "yellow", "red")
    for n, v in zip(names, hist):
        print(f"  {n}: {v} ({100.0 * v / len(codes):.1f}%)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())