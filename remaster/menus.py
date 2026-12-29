"""menus.py [carpeta_texturas] [salida]: redibujo HD (4x) de menus y HUD 2D de Spirit Tracks.

Lee ui2d.pak desde la carpeta de texturas indicada (por defecto port/dist/remaster/textures),
sustituye unicamente las piezas rehechas conservando intactas las filas DS inferiores y todas
las demas piezas byte a byte, y escribe el .pak resultante en la carpeta de salida (por defecto
D:/STBuild/review/lote3/menus).

Todas las piezas se dibujan mediante SDF y trazos vectoriales con sobremuestreo 4x interno
(16x respecto a la resolucion de DS), reduciendo con mezcla premultiplicada al 4x exacto.
"""
from __future__ import annotations

import io
import math
import os
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage as nd

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_IN = REPO_ROOT / "port/dist/remaster/textures"
DEFAULT_OUT = Path("D:/STBuild/review/lote3/menus")

SS = 4  # oversampling factor over 4x HD (total 16x DS resolution)
SCALE = 4 * SS  # 16 subpixels per DS pixel

_FONT_CANDIDATES = [
    "C:/Windows/Fonts/segoeuib.ttf",
    "C:/Windows/Fonts/arialbd.ttf",
    "C:/Windows/Fonts/trebucbd.ttf",
    "C:/Windows/Fonts/tahomabd.ttf",
]


def _get_font(size: int) -> ImageFont.FreeTypeFont:
    for p in _FONT_CANDIDATES:
        if os.path.exists(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


# ---------------------------------------------------------------------------
# Core SDF / Vector / Supersampling Primitives (DS pixel coordinate system)
# ---------------------------------------------------------------------------

def grid(w: int, h: int, ss: int = SCALE):
    """Return (yy, xx) subpixel coordinates in DS pixel units."""
    yy, xx = np.mgrid[: h * ss, : w * ss].astype(np.float32)
    return (yy + 0.5) / ss, (xx + 0.5) / ss


def smoothstep(a: float, b: float, v: np.ndarray) -> np.ndarray:
    t = np.clip((v - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def aa(sd: np.ndarray, width: float = 0.22) -> np.ndarray:
    """Anti-aliased coverage for signed distance (sd < 0 is inside). Width in DS px."""
    return 1.0 - smoothstep(-width * 0.5, width * 0.5, sd)


def sd_circle(x, y, cx, cy, r):
    return np.hypot(x - cx, y - cy) - r


def sd_ellipse(x, y, cx, cy, rx, ry):
    dx, dy = (x - cx) / rx, (y - cy) / ry
    k0 = np.hypot(dx, dy)
    k1 = np.hypot(dx / rx, dy / ry)
    return np.where(k0 < 1e-6, -min(rx, ry), k0 * (k0 - 1.0) / np.maximum(k1, 1e-6))


def sd_rrect(x, y, cx, cy, hw, hh, r):
    r = min(r, hw, hh)
    qx = np.abs(x - cx) - (hw - r)
    qy = np.abs(y - cy) - (hh - r)
    return np.hypot(np.maximum(qx, 0.0), np.maximum(qy, 0.0)) + np.minimum(np.maximum(qx, qy), 0.0) - r


def sd_rrect_box(x, y, x0, y0, x1, y1, r):
    return sd_rrect(x, y, 0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (x1 - x0), 0.5 * (y1 - y0), r)


def sd_notched_box(x, y, x0, y0, x1, y1, notch_r):
    """Rectangle with concave circular notches at all 4 corners (classic Zelda ticket shape)."""
    d = sd_rrect_box(x, y, x0, y0, x1, y1, 0.4)
    for cx, cy in ((x0, y0), (x1, y0), (x0, y1), (x1, y1)):
        d = np.maximum(d, -(sd_circle(x, y, cx, cy, notch_r)))
    return d


def sd_seg(x, y, x0, y0, x1, y1):
    vx, vy = x1 - x0, y1 - y0
    wx, wy = x - x0, y - y0
    L2 = vx * vx + vy * vy
    if L2 < 1e-12:
        return np.hypot(wx, wy)
    t = np.clip((wx * vx + wy * vy) / L2, 0.0, 1.0)
    return np.hypot(wx - t * vx, wy - t * vy)


def sd_polyline(x, y, pts):
    d = np.full_like(x, 1e6, dtype=np.float32)
    for (x0, y0), (x1, y1) in zip(pts[:-1], pts[1:]):
        d = np.minimum(d, sd_seg(x, y, x0, y0, x1, y1))
    return d


def sd_poly(x, y, pts):
    """Exact signed distance to a closed polygon (negative inside)."""
    n = len(pts)
    d2 = np.full_like(x, 1e12, dtype=np.float32)
    inside = np.zeros(x.shape, dtype=bool)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        vx, vy = x1 - x0, y1 - y0
        wx, wy = x - x0, y - y0
        L2 = vx * vx + vy * vy
        if L2 > 1e-12:
            t = np.clip((wx * vx + wy * vy) / L2, 0.0, 1.0)
            px, py = wx - t * vx, wy - t * vy
            d2 = np.minimum(d2, px * px + py * py)
        cond = (y0 > y) != (y1 > y)
        x_int = x0 + (y - y0) * (x1 - x0) / (y1 - y0 + 1e-12)
        inside ^= cond & (x < x_int)
    d = np.sqrt(d2)
    return np.where(inside, -d, d)


def bezier(p0, p1, p2, p3=None, n=28):
    t = np.linspace(0.0, 1.0, n, dtype=np.float32)
    u = 1.0 - t
    if p3 is None:
        xs = u * u * p0[0] + 2 * u * t * p1[0] + t * t * p2[0]
        ys = u * u * p0[1] + 2 * u * t * p1[1] + t * t * p2[1]
    else:
        xs = u**3 * p0[0] + 3 * u**2 * t * p1[0] + 3 * u * t**2 * p2[0] + t**3 * p3[0]
        ys = u**3 * p0[1] + 3 * u**2 * t * p1[1] + 3 * u * t**2 * p2[1] + t**3 * p3[1]
    return list(zip(xs.tolist(), ys.tolist()))


def canvas(w: int, h: int, ss: int = SCALE) -> np.ndarray:
    return np.zeros((h * ss, w * ss, 4), dtype=np.float32)


def paint(buf: np.ndarray, color, alpha: np.ndarray):
    a = np.clip(alpha, 0.0, 1.0).astype(np.float32)
    if np.ndim(color) == 1:
        c = np.asarray(color, dtype=np.float32)[None, None, :]
    else:
        c = np.asarray(color, dtype=np.float32)
    inv = 1.0 - a
    buf[..., :3] = c * a[..., None] + buf[..., :3] * inv[..., None]
    buf[..., 3] = a + buf[..., 3] * inv


def mix(c0, c1, t):
    t = np.clip(t, 0.0, 1.0)[..., None]
    return np.asarray(c0, np.float32) * (1.0 - t) + np.asarray(c1, np.float32) * t


def downsample(buf: np.ndarray, ss: int = SS) -> np.ndarray:
    H, W, _ = buf.shape
    assert H % ss == 0 and W % ss == 0
    avg = buf.reshape(H // ss, ss, W // ss, ss, 4).mean(axis=(1, 3))
    a = np.clip(avg[..., 3], 0.0, 1.0)
    rgb = np.zeros((H // ss, W // ss, 3), dtype=np.float32)
    m = a > 1e-4
    rgb[m] = avg[..., :3][m] / a[m, None]
    out = np.zeros((H // ss, W // ss, 4), dtype=np.uint8)
    out[..., :3] = np.clip(rgb + 0.5, 0, 255).astype(np.uint8)
    out[..., 3] = np.clip(a * 255.0 + 0.5, 0, 255).astype(np.uint8)
    out[out[..., 3] == 0] = 0
    return out


def slice_hd(full_hd: np.ndarray, x: int, y: int, w: int, h: int, hf: bool = False, vf: bool = False) -> np.ndarray:
    q = full_hd[y * 4 : (y + h) * 4, x * 4 : (x + w) * 4].copy()
    if vf:
        q = q[::-1].copy()
    if hf:
        q = q[:, ::-1].copy()
    return q


def render_text_sdf(
    text: str,
    w: int,
    h: int,
    box: tuple[float, float, float, float],
    ss: int = SCALE,
) -> np.ndarray:
    """Render bold crisp text fitted to DS box (x0, y0, x1, y1) and return signed distance in DS px."""
    x0, y0, x1, y1 = box
    bw = max(1, int(round((x1 - x0) * ss)))
    bh = max(1, int(round((y1 - y0) * ss)))
    font = _get_font(220)
    tmp = Image.new("L", (2400, 500), 0)
    dr = ImageDraw.Draw(tmp)
    dr.text((60, 60), text, fill=255, font=font)
    bbox = tmp.getbbox()
    if bbox is None:
        return np.full((h * ss, w * ss), 100.0, dtype=np.float32)
    # Keep counters open. Fit long words to the width without pulling
    # their strokes vertically to fill the entire sprite.
    original = tmp.crop(bbox)
    height = min(bh, round(bw * original.height / original.width * 1.12))
    y0 += (bh - height) / (2 * ss)
    crop = original.resize((bw, height), Image.Resampling.LANCZOS)
    full = Image.new("L", (w * ss, h * ss), 0)
    full.paste(crop, (int(round(x0 * ss)), int(round(y0 * ss))))
    mask = np.asarray(full) > 115
    d_out = nd.distance_transform_edt(~mask).astype(np.float32) / ss
    d_in = nd.distance_transform_edt(mask).astype(np.float32) / ss
    return d_out - d_in


def paint_outlined_label(
    buf: np.ndarray,
    text: str,
    w: int,
    h: int,
    box: tuple[float, float, float, float],
    outline_px: float = 1.05,
    fill_top=(255, 255, 255),
    fill_bot=(235, 240, 244),
    outline_col=(0, 0, 0),
    shadow_col=None,
    shadow_dy: float = 1.0,
    ss: int = SCALE,
):
    d = render_text_sdf(text, w, h, box, ss=ss)
    outline_px *= 0.67
    shadow_dy *= 0.55
    if shadow_col is not None:
        d_sh = np.roll(d, int(round(shadow_dy * ss)), axis=0)
        paint(buf, shadow_col, aa(d_sh - outline_px, 0.24))
    paint(buf, outline_col, aa(d - outline_px, 0.20))
    yy = (np.arange(h * ss, dtype=np.float32) + 0.5) / ss
    t = np.broadcast_to(smoothstep(box[1], box[3], yy)[:, None], (h * ss, w * ss))
    paint(buf, mix(fill_top, fill_bot, t), aa(d, 0.16))


def sd_heart_shape(x, y, cx, cy, scale=1.0):
    half_pts = (
        [(0.0, -2.55)]
        + bezier((0.0, -2.55), (1.05, -4.55), (3.55, -4.65), (4.85, -2.95), n=20)[1:]
        + bezier((4.85, -2.95), (5.65, -1.75), (5.25, 0.35), (3.55, 2.25), n=20)[1:]
        + bezier((3.55, 2.25), (2.25, 3.65), (0.85, 4.65), (0.0, 5.15), n=16)[1:]
    )
    full_pts = half_pts + [(-px_, py_) for px_, py_ in reversed(half_pts[1:-1])]
    return sd_poly((x - cx) / scale, (y - cy) / scale, full_pts) * scale


# ---------------------------------------------------------------------------
# 1. BOTON MENU (Frame + "Menú" normal & pressed)
# ---------------------------------------------------------------------------

def build_menu_button() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}
    W, H = 55, 24
    yy, xx = grid(W, H)
    buf = canvas(W, H)

    sd_outer = sd_rrect_box(xx, yy, 0.25, 0.25, W - 0.25, H + 8.0, 5.8)
    paint(buf, (16, 10, 8), aa(sd_outer, 0.22))

    sd_bevel = sd_rrect_box(xx, yy, 1.15, 1.15, W - 1.15, H + 8.0, 4.9)
    corner_hi = np.exp(-((np.minimum(xx, W - xx) - 3.0) ** 2 + (yy - 2.2) ** 2) / 5.5)
    top_hi = smoothstep(5.5, 1.2, yy)
    bevel_col = mix((226, 120, 12), (250, 204, 58), np.clip(top_hi * 0.45 + corner_hi * 0.85, 0, 1))
    bevel_col = mix(bevel_col, (255, 246, 200), np.clip(corner_hi * smoothstep(3.4, 1.5, yy) * 0.85, 0, 1))
    paint(buf, bevel_col, aa(sd_bevel, 0.20))

    sd_wood = sd_rrect_box(xx, yy, 2.05, 2.05, W - 2.05, H + 8.0, 4.0)
    wood_col = mix((134, 80, 44), (112, 50, 24), smoothstep(2.5, 10.5, yy))
    wood_col = mix(wood_col, (132, 78, 43), np.exp(-((yy - 15.2) / 1.9) ** 2) * 0.45)
    wood_col = mix(wood_col, (104, 42, 20), smoothstep(21.0, 23.0, yy))
    paint(buf, wood_col, aa(sd_wood, 0.22))

    sd_pill = sd_rrect_box(xx, yy, 6.8, 4.2, W - 6.8, 21.6, 8.5)
    paint(buf, (86, 36, 16), aa(sd_pill - 0.65, 0.35) * 0.65)
    paint(buf, (62, 152, 0), aa(sd_pill, 0.22))

    sd_pill_in = sd_pill + 0.75
    green_base = mix((168, 236, 10), (144, 226, 0), smoothstep(4.5, 12.5, yy))
    green_base = mix(green_base, (124, 208, 0), smoothstep(17.0, 21.5, yy))
    top_band = smoothstep(8.6, 5.6, yy) * smoothstep(4.2, 5.3, yy)
    green_base = mix(green_base, (194, 246, 36), top_band * 0.85)
    wave_y = 16.0 + 0.75 * np.sin((xx - W * 0.5) * 0.32)
    low_band = np.exp(-((yy - wave_y) / 1.8) ** 2) * smoothstep(20.5, 17.5, yy)
    green_base = mix(green_base, (186, 242, 22), low_band * 0.72)
    paint(buf, green_base, aa(sd_pill_in, 0.24))

    hd = downsample(buf)
    out[0xd05602fe3b292c5a] = slice_hd(hd, 0, 0, 32, 16)
    out[0x87a58bb3bc6f96c8] = slice_hd(hd, 0, 16, 32, 8)

    def render_menu_text(pressed: bool) -> np.ndarray:
        tw, th = 32, 16
        ty, tx = grid(tw, th)
        # Bolder, full-height vector "M e n ú" matching exact DS letter boxes
        r_m = 0.94
        d_M = np.minimum.reduce([
            sd_seg(tx, ty, 2.20, 11.25, 2.65, 4.15) - r_m,
            sd_seg(tx, ty, 2.75, 4.25, 5.50, 9.70) - 0.84,
            sd_seg(tx, ty, 5.50, 9.70, 8.25, 4.25) - 0.84,
            sd_seg(tx, ty, 8.35, 4.15, 8.80, 11.25) - r_m,
        ])
        e_outer = sd_ellipse(tx, ty, 13.80, 8.25, 2.78, 3.05)
        e_hole = sd_ellipse(tx, ty, 13.80, 8.25, 1.15, 1.40)
        e_cut = sd_rrect_box(tx, ty, 13.6, 8.70, 17.5, 10.2, 0.2)
        e_ring = np.maximum(np.maximum(e_outer, -e_hole), -e_cut)
        e_bar = sd_rrect_box(tx, ty, 11.4, 7.65, 16.4, 8.88, 0.35)
        d_e = np.minimum(e_ring, e_bar)

        n_left = sd_rrect_box(tx, ty, 18.00, 5.20, 19.68, 11.30, 0.42)
        n_right = sd_rrect_box(tx, ty, 21.95, 7.15, 23.62, 11.30, 0.42)
        n_arch = np.maximum(
            np.maximum(sd_ellipse(tx, ty, 20.81, 7.50, 2.81, 2.40),
                       -sd_ellipse(tx, ty, 20.81, 7.75, 1.15, 1.05)),
            ty - 7.9,
        )
        d_n = np.minimum(np.minimum(n_left, n_right), n_arch)

        u_left = sd_rrect_box(tx, ty, 25.00, 5.20, 26.68, 9.30, 0.42)
        u_right = sd_rrect_box(tx, ty, 28.95, 5.20, 30.62, 11.25, 0.42)
        u_cup = np.maximum(
            np.maximum(sd_ellipse(tx, ty, 27.81, 8.98, 2.81, 2.40),
                       -sd_ellipse(tx, ty, 27.81, 8.85, 1.15, 1.05)),
            8.6 - ty,
        )
        d_u = np.minimum(np.minimum(u_left, u_right), u_cup)
        d_acc = sd_seg(tx, ty, 29.35, 1.45, 27.85, 3.18) - 0.74

        d_txt = np.minimum.reduce([d_M, d_e, d_n, d_u, d_acc])
        tbuf = canvas(tw, th)
        d_shad = np.roll(d_txt, int(1.05 * SCALE), axis=0)
        paint(tbuf, (49, 140, 0), aa(d_shad - 1.05, 0.25))
        paint(tbuf, (0, 0, 0), aa(d_txt - 1.10, 0.20))
        if pressed:
            fill_col = mix((255, 128, 12), (225, 80, 0), smoothstep(4.0, 11.2, ty))
        else:
            fill_col = mix((255, 255, 255), (238, 242, 246), smoothstep(7.8, 11.5, ty))
        paint(tbuf, fill_col, aa(d_txt, 0.18))
        return downsample(tbuf)

    out[0x3272adb5bd3eb1a2] = render_menu_text(False)
    out[0x23aef044aa9931ca] = render_menu_text(True)
    return out


# ---------------------------------------------------------------------------
# 2. CORAZONES (Aldea rojos + Tren cian + Selector pequeños)
# ---------------------------------------------------------------------------

def render_hud_heart(
    mode: str = "red",
    pulse: int = 0,
    empty: bool = False,
    full_outline: bool = False,
    scale: float = 1.0,
) -> np.ndarray:
    W, H = 16, 16
    yy, xx = grid(W, H)
    cx, cy = 7.45, 8.20
    s_map = {0: 1.00, 1: 1.03, 2: 1.06, 3: 1.02, 4: 0.96}
    sc = scale * s_map.get(pulse, 1.0)
    d = sd_heart_shape(xx, yy, cx, cy, scale=sc)
    buf = canvas(W, H)

    if full_outline:
        paint(buf, (8, 12, 16), aa(d - 1.55, 0.22))
    else:
        d_sh = sd_heart_shape(xx - 0.55, yy - 0.55, cx, cy, scale=sc)
        paint(buf, (36, 36, 40), aa(np.minimum(d - 0.65, d_sh - 0.72), 0.24))

    if pulse == 2 and mode == "red":
        d_in = d - 0.35
        grad = smoothstep(-3.8, 4.2, (xx - cx) * 0.45 + (yy - cy) * 0.85)
        col = mix((255, 60, 108), (180, 6, 62), grad)
        spec = np.exp(-(((xx - (cx - 2.15)) / 1.15) ** 2 + ((yy - (cy - 1.75)) / 1.35) ** 2))
        col = mix(col, (255, 205, 226), np.clip(spec * 0.90, 0, 1))
        paint(buf, col, aa(d_in, 0.22))
        return downsample(buf)

    rim_out = d - (0.60 if full_outline else 0.55)
    rim_g = smoothstep(-4.0, 5.2, (xx - cx) * 0.55 + (yy - cy) * 0.85)
    rim_col = mix((255, 255, 255), (195, 200, 206), rim_g)
    if pulse == 2 and mode == "cyan":
        rim_col = mix((210, 255, 245), (120, 230, 220), rim_g)
    paint(buf, rim_col, aa(rim_out, 0.20))

    # Tighter white rim so juicy ruby/cyan gem core pops with vivid contrast!
    rim_thick = 0.56 if pulse == 4 else (0.18 if (pulse == 2 and mode == "cyan") else 0.42)
    d_in = d + rim_thick
    g_diag = smoothstep(-3.8, 4.2, (xx - cx) * 0.42 + (yy - cy) * 0.85)
    edge_dark = smoothstep(1.1, 0.0, -d_in)
    # Crisp glossy specular crescent on upper-left lobe
    spec1 = np.exp(-(((xx - (cx - 2.20 * sc)) / (0.85 * sc)) ** 2 + ((yy - (cy - 1.55 * sc)) / (1.08 * sc)) ** 2))
    spec2 = np.exp(-(((xx - (cx + 1.85 * sc)) / (0.75 * sc)) ** 2 + ((yy - (cy - 1.75 * sc)) / (0.82 * sc)) ** 2))

    if empty:
        if mode == "cyan":
            col = mix((96, 102, 114), (48, 50, 62), g_diag)
            col = mix(col, (32, 32, 42), edge_dark * 0.45)
            col = mix(col, (148, 154, 166), np.clip(spec1 * 0.45, 0, 1))
        else:
            col = mix((168, 168, 174), (104, 104, 110), g_diag)
            col = mix(col, (80, 80, 86), edge_dark * 0.45)
            col = mix(col, (220, 220, 226), np.clip(spec1 * 0.55, 0, 1))
    elif mode == "cyan":
        hi_boost = 1.0 + (0.07 if pulse in (1, 2, 3) else 0.0)
        c_top = np.clip(np.array([38, 250, 242]) * hi_boost, 0, 255)
        c_mid = np.clip(np.array([0, 194, 178]) * hi_boost, 0, 255)
        c_bot = np.array([0, 120, 98], np.float32)
        col = mix(c_top, c_mid, smoothstep(-2.6, 1.4, yy - cy))
        col = mix(col, c_bot, smoothstep(0.6, 4.1, (xx - cx) * 0.5 + (yy - cy) * 0.85))
        col = mix(col, (0, 112, 92), edge_dark * 0.40)
        col = mix(col, (215, 255, 246), np.clip(spec1 * 0.95 + spec2 * 0.28, 0, 1))
        col = mix(col, (255, 255, 255), np.clip((spec1 - 0.58) * 1.8, 0, 1))
    else:  # rich ruby red
        c_top = (255, 44, 96) if pulse != 1 else (255, 68, 116)
        c_mid = (204, 8, 66)
        c_bot = (118, 12, 38)
        col = mix(c_top, c_mid, smoothstep(-2.4, 1.3, yy - cy))
        col = mix(col, c_bot, smoothstep(0.8, 4.2, (xx - cx) * 0.55 + (yy - cy) * 0.85))
        col = mix(col, (132, 6, 44), edge_dark * 0.40)
        col = mix(col, (255, 186, 218), np.clip(spec1 * 0.95 + spec2 * 0.25, 0, 1))
        col = mix(col, (255, 248, 252), np.clip((spec1 - 0.58) * 1.8, 0, 1))

    paint(buf, col, aa(d_in, 0.20))
    return downsample(buf)


def render_small_select_heart(empty: bool = False) -> np.ndarray:
    W, H = 16, 16
    yy, xx = grid(W, H)
    cx, cy = 7.45, 7.35
    sc = 0.72
    d = sd_heart_shape(xx, yy, cx, cy, scale=sc)
    d_sh = sd_heart_shape(xx - 0.65, yy - 0.65, cx, cy, scale=sc)
    buf = canvas(W, H)
    paint(buf, (28, 24, 22), aa(d_sh - 0.35, 0.22) * 0.88)
    rim_col = mix((255, 255, 255), (225, 214, 184), smoothstep(-2.2, 2.8, (xx - cx) * 0.5 + (yy - cy) * 0.8))
    paint(buf, rim_col, aa(d - 0.38, 0.20))
    d_in = d + 0.34
    if empty:
        col = mix((148, 142, 138), (90, 86, 84), smoothstep(-2.0, 2.5, yy - cy))
    else:
        col = mix((255, 48, 86), (168, 26, 20), smoothstep(-2.0, 2.4, (xx - cx) * 0.5 + (yy - cy) * 0.85))
        spec = np.exp(-(((xx - (cx - 1.45)) / 0.68) ** 2 + ((yy - (cy - 1.10)) / 0.80) ** 2))
        col = mix(col, (255, 208, 228), np.clip(spec * 0.92, 0, 1))
    paint(buf, col, aa(d_in, 0.18))
    return downsample(buf)


def build_hearts() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}
    red_full = render_hud_heart("red", pulse=0, empty=False, full_outline=False)
    red_p1 = render_hud_heart("red", pulse=1, empty=False, full_outline=False)
    red_p2 = render_hud_heart("red", pulse=2, empty=False, full_outline=False)
    red_p3 = render_hud_heart("red", pulse=3, empty=False, full_outline=False)
    red_p4 = render_hud_heart("red", pulse=4, empty=False, full_outline=False)
    red_empty = render_hud_heart("red", pulse=0, empty=True, full_outline=False)

    out[0xe0593e30d19498c6] = red_full
    out[0x570da9d88b28f0d1] = red_p1
    out[0x7755716229206b3f] = red_p3
    out[0x0e415197770ffdd7] = red_p4
    out[0x6cb3a5674d23e73d] = red_empty
    out[0x9cf5f5e4564a2bc9] = slice_hd(red_p2, 0, 0, 8, 8)
    out[0x6ef13e2797af5140] = slice_hd(red_p2, 8, 0, 8, 8)
    out[0x9a78ac743a4eff3a] = slice_hd(red_p2, 0, 8, 8, 8)
    out[0xc994624f9d96e31a] = slice_hd(red_p2, 8, 8, 8, 8)
    out[0x89fd426457dac4e9] = slice_hd(red_empty, 8, 0, 8, 8)
    out[0xfe43a3e3c9ea529b] = slice_hd(red_empty, 8, 0, 8, 16)
    out[0x2559b7f4b52d66f3] = slice_hd(red_full, 0, 0, 8, 8)
    out[0x2078f0cdd7e710a7] = slice_hd(red_p1, 0, 0, 8, 8)
    out[0x9d7da4b5e207da76] = slice_hd(red_p3, 0, 0, 8, 8)
    out[0x4b0ea886c8998c40] = slice_hd(red_p4, 0, 0, 8, 8)

    out[0x52f1c74e39b3af4e] = render_hud_heart("cyan", pulse=0, empty=False, full_outline=True)
    out[0x93d69bdabe375c43] = render_hud_heart("cyan", pulse=1, empty=False, full_outline=True)
    out[0x744a0afb4b0db71d] = render_hud_heart("cyan", pulse=2, empty=False, full_outline=True)
    out[0x15531df00a26b470] = render_hud_heart("cyan", pulse=3, empty=False, full_outline=True)
    out[0x6cb2f48f9c01ee4d] = render_hud_heart("cyan", pulse=4, empty=False, full_outline=True)
    out[0x10169ca2fc3cb23a] = render_hud_heart("cyan", pulse=0, empty=True, full_outline=True)

    sm_full = render_small_select_heart(False)
    sm_empty = render_small_select_heart(True)
    out[0x164684f2420c49c1] = sm_full
    out[0xa5d9f3960915f238] = slice_hd(sm_empty, 8, 0, 8, 8)
    out[0x0c1c747c15669e03] = slice_hd(sm_empty, 8, 0, 8, 16)
    out[0xad911a899ccd8942] = slice_hd(sm_empty, 0, 8, 8, 8)
    return out


# ---------------------------------------------------------------------------
# 3. RUPIA VERDE + 36 CIFRAS DE RUPIAS
# ---------------------------------------------------------------------------

def build_rupee_and_digits() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}
    W, H = 16, 24
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    outer_pts = [(7.5, 1.9), (12.8, 7.2), (12.8, 15.5), (7.5, 20.6), (2.2, 15.5), (2.2, 7.2)]
    inner_pts = [(7.5, 3.1), (11.7, 7.4), (11.7, 15.1), (7.5, 19.4), (3.3, 15.1), (3.3, 7.4)]
    table_pts = [(7.5, 5.1), (9.9, 7.8), (9.9, 14.5), (7.5, 17.1), (5.1, 14.5), (5.1, 7.8)]

    d_out = sd_poly(xx, yy, outer_pts)
    d_sh = sd_poly(xx - 0.95, yy - 0.65, outer_pts)
    d_in = sd_poly(xx, yy, inner_pts)
    paint(buf, (38, 40, 48), aa(d_sh, 0.22) * 0.92)
    paint(buf, (255, 255, 255), aa(d_out, 0.20))

    gem_col = np.zeros((H * SCALE, W * SCALE, 3), dtype=np.float32)
    gem_col[:] = (32, 212, 12)
    facet_specs = [
        ([inner_pts[0], inner_pts[5], table_pts[5], table_pts[0]], (245, 255, 228), (118, 250, 44)),
        ([inner_pts[5], inner_pts[4], table_pts[4], table_pts[5]], (40, 232, 10), (20, 188, 0)),
        ([inner_pts[4], inner_pts[3], table_pts[3], table_pts[4]], (10, 156, 0), (0, 68, 0)),
        ([inner_pts[3], inner_pts[2], table_pts[2], table_pts[3]], (0, 96, 0), (0, 46, 0)),
        ([inner_pts[2], inner_pts[1], table_pts[1], table_pts[2]], (8, 164, 0), (0, 78, 0)),
        ([inner_pts[1], inner_pts[0], table_pts[0], table_pts[1]], (48, 210, 14), (10, 158, 0)),
    ]
    for qpts, c0, c1 in facet_specs:
        m = aa(sd_poly(xx, yy, qpts), 0.16)
        fc = mix(c0, c1, smoothstep(3.0, 19.0, yy))
        gem_col = gem_col * (1.0 - m[..., None]) + fc * m[..., None]
    mt = aa(sd_poly(xx, yy, table_pts), 0.16)
    tc = mix((168, 255, 84), (62, 236, 22), smoothstep(5.5, 16.5, yy))
    glint = np.exp(-(((xx - 6.6) / 1.35) ** 2 + ((yy - 6.6) / 1.65) ** 2))
    tc = mix(tc, (252, 255, 242), np.clip(glint * 0.88, 0, 1))
    gem_col = gem_col * (1.0 - mt[..., None]) + tc * mt[..., None]
    # Crisp dark-emerald right/bottom inner shadow edge
    inner_rim = smoothstep(0.65, 0.0, -d_in) * smoothstep(6.0, 13.0, xx + (yy - 11.0) * 0.7)
    gem_col = mix(gem_col, (0, 52, 0), inner_rim * 0.75)
    paint(buf, gem_col, aa(d_in, 0.18))
    hd_rup = downsample(buf)
    out[0x152a410f4aa43bd0] = slice_hd(hd_rup, 0, 0, 16, 16)
    out[0xa2ee3bfb60e9e795] = slice_hd(hd_rup, 0, 16, 16, 8)

    # Exact y-aligned rupee digits (DS y=2..12 -> fill y=3.15..11.85!)
    def glyph_sdf(ch: str, x, y):
        if ch == "0":
            return np.maximum(sd_rrect_box(x, y, 1.15, 3.15, 6.85, 11.85, 2.2),
                              -sd_rrect_box(x, y, 2.95, 4.95, 5.05, 10.05, 0.9))
        if ch == "1":
            return np.minimum.reduce([
                sd_rrect_box(x, y, 3.05, 3.15, 4.95, 11.85, 0.35),
                sd_rrect_box(x, y, 1.15, 10.15, 6.85, 11.85, 0.35),
                sd_poly(x, y, [(1.15, 5.1), (3.15, 3.15), (4.85, 3.15), (4.85, 5.4), (1.15, 5.9)]),
            ])
        if ch == "2":
            top = np.maximum(sd_rrect_box(x, y, 1.15, 3.15, 6.85, 8.25, 2.0),
                             -sd_rrect_box(x, y, 2.95, 4.95, 5.05, 7.2, 0.8))
            top = np.maximum(top, -sd_rrect_box(x, y, 0.0, 5.8, 4.9, 9.0, 0.1))
            diag = sd_seg(x, y, 5.85, 6.6, 2.05, 10.7) - 0.88
            bot = sd_rrect_box(x, y, 1.15, 10.1, 6.85, 11.85, 0.35)
            return np.minimum.reduce([top, diag, bot])
        if ch == "3":
            t = np.maximum(sd_rrect_box(x, y, 1.15, 3.15, 6.85, 8.25, 1.9),
                           -sd_rrect_box(x, y, 2.85, 4.85, 5.05, 6.65, 0.7))
            t = np.maximum(t, -sd_rrect_box(x, y, 0.0, 5.6, 3.1, 7.6, 0.1))
            b = np.maximum(sd_rrect_box(x, y, 1.15, 6.75, 6.85, 11.85, 1.9),
                           -sd_rrect_box(x, y, 2.85, 8.35, 5.05, 10.15, 0.7))
            b = np.maximum(b, -sd_rrect_box(x, y, 0.0, 7.2, 3.1, 9.2, 0.1))
            return np.minimum(t, b)
        if ch == "4":
            return np.minimum.reduce([
                sd_rrect_box(x, y, 4.05, 3.15, 5.85, 11.85, 0.35),
                sd_rrect_box(x, y, 1.15, 8.25, 6.85, 9.95, 0.35),
                sd_seg(x, y, 4.85, 4.05, 1.85, 8.85) - 0.85,
            ])
        if ch == "5":
            top = sd_rrect_box(x, y, 1.15, 3.15, 6.85, 4.85, 0.35)
            stem = sd_rrect_box(x, y, 1.15, 3.15, 2.95, 8.0, 0.35)
            bowl = np.maximum(sd_rrect_box(x, y, 1.15, 6.45, 6.85, 11.85, 2.0),
                              -sd_rrect_box(x, y, 2.85, 8.15, 5.05, 10.15, 0.8))
            bowl = np.maximum(bowl, -sd_rrect_box(x, y, 0.0, 7.6, 3.0, 10.1, 0.1))
            return np.minimum.reduce([top, stem, bowl])
        if ch == "6":
            top = np.maximum(sd_rrect_box(x, y, 1.15, 3.15, 6.85, 11.85, 2.1),
                             -sd_rrect_box(x, y, 2.95, 4.85, 5.05, 10.15, 0.85))
            top = np.maximum(top, -sd_rrect_box(x, y, 4.9, 5.3, 8.0, 7.1, 0.1))
            mid = sd_rrect_box(x, y, 1.35, 6.65, 6.45, 8.30, 0.65)
            return np.minimum(top, mid)
        if ch == "7":
            top = sd_rrect_box(x, y, 1.15, 3.15, 6.85, 4.90, 0.35)
            leg = sd_seg(x, y, 5.75, 4.4, 2.65, 11.05) - 0.88
            return np.minimum(top, leg)
        if ch == "8":
            t = np.maximum(sd_rrect_box(x, y, 1.20, 3.15, 6.80, 8.15, 1.9),
                           -sd_rrect_box(x, y, 2.95, 4.80, 5.05, 6.60, 0.7))
            b = np.maximum(sd_rrect_box(x, y, 1.15, 6.80, 6.85, 11.85, 1.9),
                           -sd_rrect_box(x, y, 2.95, 8.40, 5.05, 10.15, 0.7))
            return np.minimum(t, b)
        if ch == "9":
            return glyph_sdf("6", 8.0 - x, 15.0 - y)
        if ch == "+":
            return np.minimum(
                sd_rrect_box(x, y, 3.10, 1.95, 4.90, 6.95, 0.35),
                sd_rrect_box(x, y, 1.15, 3.60, 6.85, 5.30, 0.35),
            )
        if ch == "-":
            return sd_rrect_box(x, y, 1.15, 3.60, 6.85, 5.30, 0.35)
        raise ValueError(ch)

    glyph_chars = ["0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "+", "-"]
    exact_rupee_sets = [
        ((255, 255, 255), (228, 234, 240), [
            0x66a8f8311737fdd9, 0x534a55eaa77044bf, 0x5dfe435eee56081b, 0x1d72e07d2511f042,
            0x4ee496b7c759eece, 0x16ee0714daa791e5, 0x53ddce3e1a71d5e6, 0xcb5693127ea6c900,
            0xc9af5275216acd58, 0xb36f60feaafbb1fa, 0x352c96d859e5a789, 0x2af52f1e8ec40ed9,
        ]),
        ((152, 248, 36), (68, 200, 0), [
            0x34c449533be128c1, 0xda024e298d82392f, 0xe4e09d7da0aa3633, 0x7b12d8f1b5aed57e,
            0xbf699136b92ed9ca, 0x19b16eeda611b725, 0x3900769291544f0a, 0x4aedfdc52e98365c,
            0xf5cd75fac47c4fad, 0x407326f5386f3657, 0x40b36f8a1f0743b1, 0xf28a1cf3aade3781,
        ]),
        ((255, 198, 28), (234, 126, 0), [
            0x9065fc42ef6efa29, 0x56067cc22b2f7888, 0x3e6f0a5c8d2dd54c, 0x50fed55f488b6d98,
            0x744cd3b2e15bbeb4, 0xaceeb84fd59ba8bd, 0x97d47f010b5c68ec, 0xd8da22b3d0708215,
            0x18b3e266a7715fbd, 0x9f30f8a20251e078, 0xbc3263e1bb66df61, 0x1976d4361abe75d1,
        ]),
    ]
    for c_top, c_bot, hlist in exact_rupee_sets:
        for ch, hs in zip(glyph_chars, hlist):
            gh = 8 if ch in ("+", "-") else 16
            gy, gx = grid(8, gh)
            d = glyph_sdf(ch, gx, gy)
            gbuf = canvas(8, gh)
            paint(gbuf, (0, 0, 0), aa(d - 0.98, 0.18))
            t = smoothstep(3.0 if gh == 16 else 2.0, 12.0 if gh == 16 else 6.8, gy)
            paint(gbuf, mix(c_top, c_bot, t), aa(d, 0.16))
            out[hs] = downsample(gbuf)
    return out


# ---------------------------------------------------------------------------
# 4. RELOJ, MARCO DE MADERA CON ROMBOS Y CIFRAS GRANDES DEL TREN
# ---------------------------------------------------------------------------

def build_train_timer() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}

    # A) Wooden DIAMOND banner tile (32x32, tiled every 24 DS px!)
    W, H = 32, 32
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    sd_bar = sd_rrect_box(xx, yy, -12.0, 4.95, 31.15, 31.6, 8.2)
    sd_bar = np.maximum(sd_bar, 4.95 - yy)

    col_dark = np.array([50, 4, 8], np.float32)
    col_mid = np.array([86, 26, 4], np.float32)
    col_lit = np.array([122, 60, 10], np.float32)

    # True geometric diamond (rombo) lattice matching DS pixel-for-pixel:
    # Row 0 (y=5..15): dark upright tri centered at x=12, light upright tri centered at x=0,24
    # Row 1 (y=15..25.5): inverted dark tri centered at x=0,24 (wait: DS row 15 has dark at x=0..5 and 18..30, light at x=11..12 -> shifted 12px AND inverted!)
    # Let's check exact DS row 15..25:
    # y=15: 000000 111111111111 0000000000000 (dark at x=0..5 and x=18..30, mid at x=6..17!)
    # y=24: 1222222222211222222222200122210 (light wide at x=1..22, dark narrow at x=23..24!)
    # YES!! Row 1 has inverted dark triangle centered at x=24 (and 0) and upright light triangle centered at x=12!
    def tri_band(x, y, y_top, y_bot, x_dark, x_lit, inv_dark, inv_lit):
        v = np.clip((y - y_top) / (y_bot - y_top), 0.0, 1.0)
        vd = (1.0 - v) if inv_dark else v
        vl = (1.0 - v) if inv_lit else v
        ud = np.abs(((x - x_dark + 12.0) % 24.0) - 12.0)
        ul = np.abs(((x - x_lit + 12.0) % 24.0) - 12.0)
        band = np.broadcast_to(col_mid[None, None, :], x.shape + (3,)).copy()
        band = mix(band, col_dark, aa(ud - (0.7 + 5.6 * vd), 0.24))
        band = mix(band, col_lit, aa(ul - (0.7 + 5.6 * vl), 0.24))
        return band

    b0 = tri_band(xx, yy, 4.9, 15.0, 12.0, 24.0, False, False)
    b1 = tri_band(xx, yy, 15.0, 25.4, 24.0, 12.0, True, False)
    b2 = tri_band(xx, yy, 25.4, 35.5, 12.0, 24.0, False, False)
    p = np.where((yy < 15.0)[..., None], b0, np.where((yy < 25.4)[..., None], b1, b2))

    # Crisp dark bottom trim (rows 29.5..31.6) & subtle bevel
    p = mix(p, (46, 2, 6), smoothstep(29.2, 29.9, yy))
    p = mix(p, (46, 4, 8), smoothstep(-2.4, -0.2, sd_bar) * 0.45)
    paint(buf, p, aa(sd_bar, 0.22))
    out[0xf0c2a67e282520af] = downsample(buf)

    # B) Golden Stopwatch Clock (assembled 16x24)
    cw, ch = 16, 24
    cy_g, cx_g = grid(cw, ch)
    cbuf = canvas(cw, ch)
    ang = math.radians(16.0)
    ca, sa = math.cos(ang), math.sin(ang)
    rx = (cx_g - 8.6) * ca + (cy_g - 6.2) * sa
    ry = -(cx_g - 8.6) * sa + (cy_g - 6.2) * ca
    sd_stem = sd_rrect(rx, ry, 0.0, -1.35, 1.55, 1.25, 0.4)
    sd_crown = np.minimum(
        sd_stem,
        np.maximum(sd_ellipse(rx, ry, 0.0, -3.55, 2.55, 1.85), -sd_ellipse(rx, ry, 0.0, -3.55, 1.05, 0.65)),
    )
    sd_case = sd_ellipse(cx_g, cy_g, 7.60, 12.75, 6.65, 6.45)
    paint(cbuf, (10, 6, 4), aa(np.minimum(sd_case, sd_crown) - 0.92, 0.20))

    cr_col = mix((232, 206, 114), (118, 72, 28), smoothstep(-2.4, 2.4, rx * 0.7 + ry * 0.5))
    paint(cbuf, cr_col, aa(sd_crown, 0.18))

    g_ax = (cx_g - 7.6) * 0.6 + (cy_g - 12.7) * 0.8
    gold_col = mix((236, 208, 110), (186, 142, 10), smoothstep(-6.0, -0.5, g_ax))
    gold_col = mix(gold_col, (148, 106, 12), smoothstep(-0.5, 3.5, g_ax))
    gold_col = mix(gold_col, (98, 58, 26), smoothstep(2.8, 6.2, g_ax))
    g_spec = np.exp(-(((cx_g - 4.4) / 2.2) ** 2 + ((cy_g - 8.2) / 1.8) ** 2))
    gold_col = mix(gold_col, (254, 240, 178), np.clip(g_spec * 0.78, 0, 1))
    paint(cbuf, gold_col, aa(sd_case, 0.18))

    paint(cbuf, (108, 66, 28), aa(sd_ellipse(cx_g, cy_g, 7.25, 11.95, 4.75, 4.55), 0.18))
    sd_face = sd_ellipse(cx_g, cy_g, 7.35, 12.05, 4.05, 3.90)
    face_col = mix((255, 255, 252), (242, 234, 214), smoothstep(4.0, 11.2, cx_g) * 0.65 + smoothstep(14.5, 8.5, cy_g) * 0.35)
    paint(cbuf, face_col, aa(sd_face, 0.18))

    d_hand_red = sd_seg(cx_g, cy_g, 7.50, 12.15, 7.00, 8.00) - 0.62
    d_hand_brn = sd_seg(cx_g, cy_g, 7.55, 12.25, 10.35, 14.70) - 0.56
    d_pin = sd_circle(cx_g, cy_g, 7.55, 12.20, 0.90)
    paint(cbuf, (224, 34, 34), aa(d_hand_red, 0.18) * aa(sd_face, 0.18))
    paint(cbuf, (112, 68, 32), aa(np.minimum(d_hand_brn, d_pin), 0.18) * aa(sd_face, 0.18))

    hd_clock = downsample(cbuf)
    out[0x8ba6eeb3c5fc9801] = slice_hd(hd_clock, 0, 0, 16, 8)
    out[0xcc3aab414be63bb0] = slice_hd(hd_clock, 0, 8, 16, 16)

    # C) Big Train Timer Digits 0..8 (6 rotated 180° = 9)
    def timer_digit_sdf(d: int, x, y):
        if d == 0:
            return np.maximum(sd_ellipse(x, y, 8.0, 12.0, 5.20, 7.65), -sd_ellipse(x, y, 8.0, 12.0, 2.35, 5.05))
        if d == 1:
            return np.minimum(sd_rrect_box(x, y, 6.75, 4.15, 9.75, 20.1, 0.55), sd_seg(x, y, 3.6, 5.85, 7.9, 4.75) - 1.15)
        if d == 2:
            c1 = bezier((3.4, 6.1), (4.8, 3.6), (11.6, 3.7), (11.8, 7.4), n=24)
            c2 = bezier((11.8, 7.4), (11.9, 10.7), (7.6, 14.0), (3.3, 18.8), n=24)
            return np.minimum.reduce([sd_polyline(x, y, c1) - 1.40, sd_polyline(x, y, c2) - 1.40,
                                      sd_rrect_box(x, y, 2.40, 17.8, 13.35, 20.35, 0.65)])
        if d == 3:
            c1 = bezier((3.4, 5.6), (5.4, 3.8), (11.4, 3.9), (11.4, 7.4), n=22)
            c2 = bezier((11.4, 7.4), (11.3, 10.2), (8.6, 11.4), (6.5, 11.5), n=18)
            c3 = bezier((6.5, 11.5), (10.2, 11.6), (12.2, 13.3), (11.9, 16.2), n=20)
            c4 = bezier((11.9, 16.2), (11.5, 19.3), (7.6, 20.4), (3.1, 19.7), n=20)
            return np.minimum.reduce([sd_polyline(x, y, c1) - 1.32, sd_polyline(x, y, c2) - 1.25,
                                      sd_polyline(x, y, c3) - 1.36, sd_polyline(x, y, c4) - 1.36])
        if d == 4:
            return np.minimum.reduce([
                sd_seg(x, y, 7.55, 4.75, 2.55, 16.65) - 1.32,
                sd_rrect_box(x, y, 1.9, 15.55, 13.9, 18.05, 0.55),
                sd_rrect_box(x, y, 8.75, 8.45, 11.35, 20.1, 0.55),
            ])
        if d == 5:
            c1 = bezier((3.85, 11.2), (6.8, 10.6), (12.1, 11.6), (12.0, 15.6), n=22)
            c2 = bezier((12.0, 15.6), (11.8, 19.2), (8.2, 20.4), (3.5, 19.7), n=20)
            return np.minimum.reduce([
                sd_rrect_box(x, y, 3.3, 3.95, 12.0, 6.25, 0.55),
                sd_seg(x, y, 4.45, 4.9, 3.85, 11.2) - 1.28,
                sd_polyline(x, y, c1) - 1.34, sd_polyline(x, y, c2) - 1.36,
            ])
        if d == 6:
            tail = bezier((9.7, 3.7), (5.8, 5.6), (3.1, 10.2), (3.1, 14.8), n=24)
            return np.minimum(sd_polyline(x, y, tail) - 1.34,
                              np.maximum(sd_ellipse(x, y, 7.65, 15.05, 5.55, 4.95), -sd_ellipse(x, y, 7.65, 15.05, 2.70, 2.25)))
        if d == 7:
            leg = bezier((12.5, 5.6), (10.4, 10.4), (8.4, 15.2), (7.0, 19.8), n=20)
            return np.minimum(sd_rrect_box(x, y, 2.95, 4.15, 13.8, 6.55, 0.55), sd_polyline(x, y, leg) - 1.38)
        if d == 8:
            t = np.maximum(sd_ellipse(x, y, 7.45, 7.65, 4.65, 3.85), -sd_ellipse(x, y, 7.45, 7.65, 2.05, 1.55))
            b = np.maximum(sd_ellipse(x, y, 7.75, 15.55, 5.55, 4.65), -sd_ellipse(x, y, 7.75, 15.55, 2.65, 2.05))
            return np.minimum(t, b)
        raise ValueError(d)

    def render_timer_digit(d: int, fill_top, fill_bot, outline_col) -> np.ndarray:
        dy, dx = grid(16, 24)
        sdf = timer_digit_sdf(d, dx, dy)
        dbuf = canvas(16, 24)
        paint(dbuf, outline_col, aa(sdf - 2.12, 0.20))
        paint(dbuf, mix(fill_top, fill_bot, smoothstep(4.0, 20.0, dy)), aa(sdf, 0.18))
        return downsample(dbuf)

    black_style = ((12, 10, 12), (24, 20, 24), (255, 255, 255))
    red_style = ((232, 22, 22), (186, 8, 12), (255, 255, 255))
    # Only replace the verified black-in-white and red-in-white timer digit tables!
    timer_tables = [
        (black_style, [
            (0, 0x7cf6ef69af939527, None, "0"),
            (1, 0x6c55eea44b635434, 0xb61a4b187931442d, "n"),
            (2, 0x99f999404e991880, 0xfdd926ce99ed3296, "n"),
            (3, 0xc4e835991fd18599, 0xcf9a0350850fed84, "n"),
            (4, 0x980070c4c714d19c, 0x495c1de40ee0fa1b, "n"),
            (5, 0xdb6518f929253b97, 0xdaab54ea9459de6f, "n"),
            (6, 0x9fd105b4b4d1793f, 0x942b3bc4ee30280c, "6"),
            (7, 0x1c8c45802ca3eb6e, 0xf0d7d0b97ee5d466, "n"),
            (8, 0xea467389cedf6491, 0x1484e1e3ee1ca9ee, "n"),
        ]),
        (black_style, [
            (0, 0x3a2df6be6995e08f, None, "0"),
            (1, 0x37ca991981804102, 0xc400b225dfc6f5b3, "n"),
            (2, 0x8d96ee158a0b1952, 0x871a1107f39fc382, "n"),
            (3, 0x94abc77edfe10279, 0x08f40093d211822a, "n"),
            (4, 0xe1d6e66d5374bec2, 0xebdba9b9dbb71be7, "n"),
            (5, 0x0aca0e77079d14cd, 0x9a0e62c7871cbc3f, "n"),
            (6, 0x18dae0b6530cbbf1, 0xb0d2c67f50eb26fa, "6"),
            (7, 0x5169add9f5e8457c, 0xc8840da462b4d51c, "n"),
            (8, 0xa16338895ecbcef5, 0x89784238c9021ea6, "n"),
        ]),
        (red_style, [
            (0, 0x9c965e664786be37, None, "0"),
            (1, 0xf39c6a2ae19207ed, 0x91d976bec8a1bf8d, "n"),
            (2, 0xfe02634ce7e511ef, 0x9b030e38592a1385, "n"),
            (3, 0xf3166b8a6b55383d, 0xe46f00f42df4a5fd, "n"),
            (4, 0x13c0b1ef9cb26dbe, 0x91a9f71d2db04468, "n"),
            (5, 0xcf0198d2d83558aa, 0xc5c116dd5ed7fcee, "n"),
            (6, 0x61fd2ec2bf727d40, 0xa147232c489d5d4a, "6"),
            (7, 0x271902c608f7f045, 0xcded7e21db116ee5, "n"),
            (8, 0xad28d2ef1678f195, 0x06e8073456f97056, "n"),
        ]),
    ]
    cache = {}
    for style, rows in timer_tables:
        for d, h1, h2, mode in rows:
            if (style, d) not in cache:
                cache[(style, d)] = render_timer_digit(d, *style)
            img = cache[(style, d)]
            if mode == "0":
                out[h1] = slice_hd(img, 0, 0, 16, 16)
            elif mode == "n":
                out[h1] = slice_hd(img, 0, 0, 16, 16)
                out[h2] = slice_hd(img, 0, 16, 16, 8)
            elif mode == "6":
                out[h1] = slice_hd(img, 0, 0, 16, 8, hf=True, vf=True)
                out[h2] = slice_hd(img, 0, 8, 16, 16, hf=True, vf=True)
    return out


# ---------------------------------------------------------------------------
# 5. BOTON VOLVER (CmnM + CmnS, normal & pulsado)
# ---------------------------------------------------------------------------

def build_back_button() -> dict[int, np.ndarray]:
    def render_back(pressed: bool) -> np.ndarray:
        W, H = 32, 32
        yy, xx = grid(W, H)
        buf = canvas(W, H)
        sd_tile = sd_rrect_box(xx, yy, 2.2, 2.2, 29.0, 29.0, 3.2)
        sd_sh = sd_rrect_box(xx, yy, 3.2, 3.3, 30.2, 30.2, 3.4)
        paint(buf, (0, 0, 0), aa(sd_sh, 0.22))
        paint(buf, (0, 0, 0), aa(sd_tile, 0.20))

        sd_in = sd_rrect_box(xx, yy, 3.1, 3.1, 28.1, 28.1, 2.4)
        bevel_col = np.where((xx + yy < 31.2)[..., None], np.array([247, 239, 198], np.float32), np.array([156, 140, 90], np.float32))
        bevel_col = mix(bevel_col, (115, 99, 74), smoothstep(46.0, 52.0, xx + yy))
        paint(buf, bevel_col, aa(sd_in, 0.20))

        sd_face = sd_rrect_box(xx, yy, 4.9, 4.9, 26.5, 26.5, 1.5)
        band = 0.5 + 0.5 * np.sin((yy - 5.0) * 0.72)
        face_col = mix((198, 181, 115), (212, 196, 142), band * 0.65)
        face_col = mix(face_col, (226, 212, 162), smoothstep(18.0, 5.5, yy) * 0.35)
        paint(buf, face_col, aa(sd_face, 0.22))

        upper_pts = [
            (17.5, 6.7), (21.0, 7.4), (23.6, 9.1), (24.8, 11.4), (24.7, 14.3),
            (21.5, 14.3), (20.8, 12.2), (18.8, 11.1), (16.8, 10.7),
        ]
        front_pts = [
            (24.8, 12.8), (24.7, 16.0), (23.0, 18.4), (19.6, 19.8), (13.2, 19.8),
            (13.2, 24.8), (11.9, 24.8), (4.8, 17.1), (4.8, 15.9), (11.9, 8.5),
            (13.2, 8.5), (13.2, 13.6), (19.5, 13.6), (21.7, 13.1), (23.1, 12.0),
        ]
        sd_up = sd_poly(xx, yy, upper_pts)
        sd_fr = sd_poly(xx, yy, front_pts)
        sd_arr = np.minimum(sd_up, sd_fr)
        sd_arr_sh = sd_poly(xx - 0.5, yy - 1.35, front_pts)
        paint(buf, (152, 136, 86), aa(sd_arr_sh - 0.65, 0.30) * 0.72 * aa(sd_in, 0.20))
        paint(buf, mix((132, 33, 0), (14, 8, 6), smoothstep(14.0, 19.5, yy)), aa(sd_arr - 0.88, 0.18))

        if pressed:
            c_up0, c_up1, c_fr0, c_fr1 = (242, 164, 12), (204, 112, 0), (255, 224, 36), (244, 152, 0)
        else:
            c_up0, c_up1, c_fr0, c_fr1 = (196, 68, 0), (156, 44, 0), (252, 116, 12), (222, 76, 0)
        paint(buf, mix(c_up0, c_up1, smoothstep(7.0, 13.5, yy)), aa(sd_up, 0.16))
        fr_col = mix(c_fr0, c_fr1, smoothstep(10.0, 23.0, yy))
        fr_hi = smoothstep(1.2, 0.15, -sd_fr) * smoothstep(17.5, 10.5, yy)
        fr_col = mix(fr_col, (255, 240, 150) if pressed else (255, 168, 72), fr_hi * 0.35)
        paint(buf, fr_col, aa(sd_fr, 0.16))
        return downsample(buf)

    nrm, prs = render_back(False), render_back(True)
    return {
        0x24855d098beeacad: nrm,
        0xc959577000f2794b: nrm.copy(),
        0xcc2642006e07ef60: prs,
        0xa2a072746394a9a6: prs.copy(),
    }


# ---------------------------------------------------------------------------
# 6. PALANCA DE VELOCIDAD DEL TREN (Rail + 4 posiciones)
# ---------------------------------------------------------------------------

def _speed_icon_sdf(kind: str, x, y):
    """Centered at (0, 0), fits inside ~[-4.6, +4.6] DS px."""
    if kind == "fast":
        # Stylized double-tiered upward arrow (tree/pine shape in DS!)
        top = sd_poly(x, y, [(0.0, -4.4), (3.8, -0.4), (1.7, -0.4), (3.6, 2.2), (1.3, 2.2), (1.3, 4.0),
                             (-1.3, 4.0), (-1.3, 2.2), (-3.6, 2.2), (-1.7, -0.4), (-3.8, -0.4)])
        return top
    if kind == "normal":
        return sd_poly(x, y, [(0.0, -3.5), (4.2, 2.6), (1.8, 2.6), (0.0, 0.8), (-1.8, 2.6), (-4.2, 2.6)])
    if kind == "stop":
        return np.minimum(sd_rrect_box(x, y, -3.4, -3.0, 3.4, -0.7, 0.35),
                          sd_rrect_box(x, y, -3.4, 0.7, 3.4, 3.0, 0.35))
    if kind == "rev":
        # Curved crescent cup pointing down
        return sd_poly(x, y, [(-3.6, -2.5), (-1.8, -1.0), (0.0, -0.4), (1.8, -1.0), (3.6, -2.5),
                              (3.8, 0.2), (2.4, 2.4), (0.0, 3.3), (-2.4, 2.4), (-3.8, 0.2)])
    raise ValueError(kind)


def build_train_lever() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}

    # A) Curved wooden rail track (assembled 32x96: 3bd98d4adf477ce3 H + 440fce001fa9bc23 H)
    W, H = 32, 96
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    # Arc center far left at (-124, 48) -> gentle convex curve bulging to the right at y=48
    cx_a, cy_a = -124.0, 48.0
    rad = np.hypot(xx - cx_a, yy - cy_a)
    ang = np.arctan2(yy - cy_a, xx - cx_a)  # approx -0.25 .. +0.25 rad

    # Main vertical curved wooden track body (between top cap & bottom cap)
    sd_body = np.maximum.reduce([rad - 151.8, 124.0 - rad, 10.5 - yy, yy - 85.5])
    # Top angled endcap & bottom angled endcap (wider beveled wood plates!)
    cap_top = sd_poly(xx, yy, [(-1.0, 12.0), (20.2, 2.4), (25.5, 11.4), (-1.0, 19.0)])
    cap_bot = sd_poly(xx, yy, [(-1.0, 77.0), (25.5, 84.5), (20.2, 92.6), (-1.0, 84.0)])
    sd_all = np.minimum(sd_body, np.minimum(cap_top, cap_bot))

    # Crisp dark crimson-brown outline
    paint(buf, (66, 12, 8), aa(sd_all - 0.95, 0.22))

    # Recessed dark maroon rail channel on the far left (rad < 130.5)
    body_col = mix((168, 86, 18), (112, 34, 10), smoothstep(148.0, 134.0, rad))
    # Bright outer curved wooden ridge (rad = 148..151.5)
    ridge = smoothstep(147.2, 149.2, rad) * smoothstep(152.0, 150.4, rad)
    body_col = mix(body_col, (228, 128, 18), ridge * 0.85)
    # Dark inner track slot on left side (rad < 131.5)
    slot_l = smoothstep(132.5, 130.5, rad)
    body_col = mix(body_col, (82, 14, 10), slot_l)
    # Vertical wood grain strip along rail
    grain = smoothstep(145.0, 147.0, rad) * smoothstep(148.0, 146.5, rad)
    body_col = mix(body_col, (92, 28, 8), grain * 0.85)
    paint(buf, body_col, aa(sd_body, 0.20))

    # 4 recessed square icon wells along the curve!
    slots = [
        ("fast", 25.0, -0.14),
        ("normal", 40.5, -0.05),
        ("stop", 56.0, 0.05),
        ("rev", 70.5, 0.14),
    ]
    for kind, sy, s_ang in slots:
        # Center of well lies along rad = 140.2
        sx = cx_a + math.sqrt(max(1.0, 140.2**2 - (sy - cy_a) ** 2))
        ca, sa = math.cos(s_ang), math.sin(s_ang)
        lx = (xx - sx) * ca + (yy - sy) * sa
        ly = -(xx - sx) * sa + (yy - sy) * ca
        sd_well_out = sd_rrect(lx, ly, 0.0, 0.0, 6.2, 6.2, 0.9)
        sd_well_in = sd_rrect(lx, ly, 0.0, 0.0, 4.9, 4.9, 0.6)
        paint(buf, (82, 22, 8), aa(sd_well_out, 0.20))
        well_bg = mix((198, 114, 16), (148, 72, 14), smoothstep(-4.8, 4.8, ly))
        paint(buf, well_bg, aa(sd_well_in, 0.18))
        d_ic = _speed_icon_sdf(kind, lx, ly)
        paint(buf, (16, 48, 8), aa(d_ic - 0.55, 0.18))
        paint(buf, (36, 118, 14), aa(d_ic, 0.16))

    # Top and bottom beveled wooden endcaps (drawn on top of track ends)
    for cap, is_top in ((cap_top, True), (cap_bot, False)):
        paint(buf, (66, 12, 8), aa(cap - 0.85, 0.20))
        t_c = smoothstep(3.0, 16.0, yy) if is_top else smoothstep(79.0, 92.0, yy)
        ccol = mix((232, 134, 18), (154, 68, 14), t_c)
        hi = smoothstep(2.2, 0.3, -cap) * (smoothstep(14.0, 4.0, yy) if is_top else smoothstep(90.0, 80.0, yy))
        ccol = mix(ccol, (248, 178, 46), hi * 0.45)
        paint(buf, ccol, aa(cap, 0.18))

    hd_rail = downsample(buf)
    # In cell 3:4:6:0, both sprites have H-flip!
    out[0x3bd98d4adf477ce3] = slice_hd(hd_rail, 0, 0, 32, 64, hf=True)
    out[0x440fce001fa9bc23] = slice_hd(hd_rail, 0, 64, 32, 32, hf=True)

    # B) Lever handles for ALL 4 positions (Normal, Fast, Stop, Reverse)
    def render_lever_handle(w, h, cx, cy, angle_deg, kind, icon_col_top, icon_col_bot):
        ly_g, lx_g = grid(w, h)
        lbuf = canvas(w, h)
        a_rad = math.radians(angle_deg)
        ca, sa = math.cos(a_rad), math.sin(a_rad)
        # Rotate into handle local space centered at (cx, cy), where x in [-23, +23], y in [-14, +14]
        ux = (lx_g - cx) * ca + (ly_g - cy) * sa
        uy = -(lx_g - cx) * sa + (ly_g - cy) * ca

        # 1) Golden square indicator box on left: ux in [-22.5, -1.0], uy in [-11.5, +11.5]
        sd_sq = sd_rrect_box(ux, uy, -22.8, -11.4, -0.8, 11.4, 1.4)
        # 2) Wooden collar stem: ux in [-1.5, +6.2], uy in [-12.6, +12.6]
        sd_col = sd_rrect_box(ux, uy, -1.8, -12.6, 6.2, 12.6, 2.2)
        # 3) Rounded wooden grip knob + green band: ux in [4.5, 22.0], uy in [-13.2, +13.2]
        sd_knob = sd_rrect_box(ux, uy, 4.2, -13.2, 22.2, 13.2, 7.6)

        sd_union = np.minimum(sd_sq, np.minimum(sd_col, sd_knob))
        # Crisp dark crimson-brown outer outline
        paint(lbuf, (72, 16, 8), aa(sd_union - 1.10, 0.22))

        # Wooden collar fill
        col_c = mix((198, 92, 16), (124, 38, 10), smoothstep(-10.0, 10.5, uy))
        col_c = mix(col_c, (92, 24, 8), smoothstep(2.0, 6.0, ux) * 0.55)
        paint(lbuf, col_c, aa(sd_col, 0.18))

        # Wooden barrel knob fill with smooth grain rings & warm specular highlight at top-right!
        knob_g = smoothstep(-11.5, 11.5, uy)
        knob_c = mix((186, 84, 18), (118, 34, 10), knob_g)
        # Subtle concentric wood rings near right face
        ring_d = np.hypot((ux - 16.5) * 1.15, (uy + 1.0) * 0.85)
        rings = 0.5 + 0.5 * np.sin(ring_d * 1.35)
        knob_c = mix(knob_c, (148, 56, 12), rings * 0.35 * smoothstep(9.5, 13.0, ux))
        # Bright warm wood specular highlight on top-right dome
        k_hi = np.exp(-(((ux - 16.2) / 4.2) ** 2 + ((uy + 6.8) / 3.4) ** 2))
        knob_c = mix(knob_c, (242, 166, 62), np.clip(k_hi * 0.85, 0, 1))
        # Vibrant lime-green vertical band around grip (ux in [6.2, 11.6])!
        d_gband = np.abs(ux - 8.9) - 2.65
        gband_c = mix((188, 244, 24), (116, 204, 0), smoothstep(-11.0, 11.0, uy))
        gband_c = mix(gband_c, (220, 255, 110), np.exp(-((uy + 6.0) / 3.2) ** 2) * 0.55)
        knob_c = mix(knob_c, gband_c, aa(d_gband, 0.22))
        paint(lbuf, knob_c, aa(sd_knob, 0.18))
        # Crisp dark seam on both sides of the green band
        paint(lbuf, (86, 22, 8), aa(np.abs(ux - 6.1) - 0.55, 0.20) * aa(sd_knob, 0.20))
        paint(lbuf, (86, 22, 8), aa(np.abs(ux - 11.6) - 0.50, 0.20) * aa(sd_knob, 0.20))

        # Golden-yellow beveled square frame on left
        sq_c = mix((255, 224, 24), (242, 178, 12), smoothstep(-11.0, 11.0, uy))
        sq_c = mix(sq_c, (255, 244, 128), smoothstep(-9.0, -11.4, uy) * 0.65)
        paint(lbuf, sq_c, aa(sd_sq, 0.18))
        # Recessed brown bevel + dark inner window
        sd_win_rim = sd_rrect_box(ux, uy, -19.2, -7.8, -4.4, 7.8, 0.8)
        sd_win = sd_rrect_box(ux, uy, -17.6, -6.2, -6.0, 6.2, 0.5)
        paint(lbuf, (132, 46, 10), aa(sd_win_rim, 0.18))
        paint(lbuf, mix((98, 32, 8), (68, 18, 6), smoothstep(-6.0, 6.0, uy)), aa(sd_win, 0.18))

        # Crisp bright speed icon inside window!
        d_ic = _speed_icon_sdf(kind, ux + 11.8, uy)
        paint(lbuf, (12, 8, 6), aa(d_ic - 0.88, 0.18))
        paint(lbuf, mix(icon_col_top, icon_col_bot, smoothstep(-3.8, 3.8, uy)), aa(d_ic, 0.16))
        return downsample(lbuf)

    # Normal speed (3:4:6:2, 48x32) — used in slot 4!
    hd_nrm = render_lever_handle(48, 32, 24.0, 16.0, -2.5, "normal", (222, 255, 68), (156, 232, 16))
    out[0xe4661708ad90e6d1] = slice_hd(hd_nrm, 16, 0, 32, 32, hf=True)
    out[0xd5b3ff5a0e9ab377] = slice_hd(hd_nrm, 0, 0, 16, 32, hf=True)
    out[0x041718e98cf45632] = slice_hd(hd_nrm, 4, 9, 16, 16, hf=True)

    # Fast speed (3:4:6:1, 48x40)
    hd_fst = render_lever_handle(48, 40, 24.0, 18.5, -13.0, "fast", (102, 255, 224), (24, 214, 178))
    out[0x8ec97002c97e2b53] = slice_hd(hd_fst, 16, 0, 32, 32, hf=True)
    out[0xf6593136e279f243] = slice_hd(hd_fst, 8, 0, 8, 8, hf=True)
    out[0x55d627e6351620d0] = slice_hd(hd_fst, 0, 8, 16, 16, hf=True)
    out[0xbf33397c18e0e797] = slice_hd(hd_fst, 0, 24, 16, 8, hf=True)
    out[0x55d43a3963a1b320] = slice_hd(hd_fst, 0, 32, 16, 8, hf=True)
    out[0x18e63e328b9d9705] = slice_hd(hd_fst, 3, 12, 16, 16, hf=True)

    # Stop (3:4:6:3, 48x32)
    hd_stp = render_lever_handle(48, 32, 24.0, 16.0, 0.0, "stop", (255, 242, 48), (242, 198, 10))
    out[0x1289a2cdb74f8a5b] = slice_hd(hd_stp, 16, 0, 32, 32, hf=True)
    out[0xb705f2036cd8079e] = slice_hd(hd_stp, 0, 0, 16, 32, hf=True)
    out[0x346b662a530a0365] = slice_hd(hd_stp, 4, 9, 16, 16, hf=True)

    # Reverse (3:4:6:4, 49x33)
    hd_rev = render_lever_handle(49, 33, 24.5, 16.2, 4.5, "rev", (255, 178, 28), (236, 118, 0))
    out[0xfbff4ee32326c982] = slice_hd(hd_rev, 33, 1, 16, 32, hf=True)
    out[0xf71bd29f16aec776] = slice_hd(hd_rev, 25, 1, 8, 32, hf=True)
    out[0x6122260987b83bd4] = slice_hd(hd_rev, 0, 0, 32, 32, hf=True, vf=True)
    out[0xee62a16f704aaf75] = slice_hd(hd_rev, 4, 7, 16, 16, hf=True)
    return out


# ---------------------------------------------------------------------------
# 7. CUERDA DEL SILBATO DEL TREN (TrainM_L.bin:18:19:6:*)
# ---------------------------------------------------------------------------

def build_train_whistle() -> dict[int, np.ndarray]:
    """Faceted whistle cord: chunky leather strap, metal clasps, plump faceted crimson grip, hooked leather hand."""
    out: dict[int, np.ndarray] = {}

    def render_whistle_canvas(slope_x: float = 0.0, top_x: float = 12.0, hand_curl: float = 0.0) -> np.ndarray:
        """Render full whistle on 32x70 canvas in exact unflipped screen coords (matching slot 4/5)."""
        W, H = 32, 70
        yy, xx = grid(W, H)
        buf = canvas(W, H)

        dy_p = yy - 14.0
        xc = top_x + slope_x * dy_p
        dx = xx - xc

        # 1) Chunky carved leather top strap with angled top wedge (matching DS)
        sd_rope = sd_poly(dx, yy, [
            (-3.2, 10.6), (0.6, 6.6), (3.4, 7.6), (3.6, 17.4), (-3.6, 17.4),
        ])
        # 2) Chunky faceted metallic ferrules (upper y=16.0..22.0, lower y=38.0..43.4)
        sd_c1 = sd_rrect_box(dx, yy, -4.85, 16.0, 4.85, 21.9, 0.70)
        sd_c2 = sd_rrect_box(dx, yy, -4.85, 38.1, 4.85, 43.4, 0.70)
        # 3) Plump turned-wood crimson grip (cinched at ferrules ~3.7, bulging out to ~5.85 in belly!)
        t_grip = np.clip((yy - 21.5) / 16.8, 0.0, 1.0)
        bulge = np.maximum(np.sin(t_grip * math.pi), 0.0) ** 0.78
        half_w_l = 3.7 + 2.15 * bulge
        half_w_r = 3.7 + 1.85 * bulge
        sd_bulb = np.maximum.reduce([dx - half_w_r, -dx - half_w_l, 21.2 - yy, yy - 38.6])
        # 4) Chunky rounded leather wrist knob (y=43.0..50.8)
        sd_wrist = sd_ellipse(dx, yy, 0.0, 46.8, 4.75, 4.05)
        # 5) Cinched red wrist band (y=50.0..53.2)
        sd_tie = sd_rrect_box(dx, yy, -3.35, 50.0, 3.35, 53.2, 0.75)
        # 6) Chunky stylized hooked leather hand (thumb/finger curling inward to the left in unflipped coords!)
        hx = dx + hand_curl * np.maximum(yy - 52.0, 0.0)
        # Main rounded palm/fingers body curving down-left with distinct thumb & finger cleft
        palm_pts = (
            bezier((-3.0, 52.4), (-5.2, 54.0), (-5.5, 56.6), (-3.6, 58.6), n=14)
            + bezier((-3.6, 58.6), (-1.4, 60.2), (1.8, 60.0), (3.6, 58.0), n=14)[1:]
            + bezier((3.6, 58.0), (5.0, 56.2), (4.6, 53.6), (2.8, 52.4), n=12)[1:]
        )
        sd_palm = sd_poly(hx, yy, palm_pts)
        # Crisp thumb-cleft notch on bottom-left & inner finger groove so it reads unmistakably as a curved leather hand!
        notch1 = sd_poly(hx, yy, [(-2.2, 56.2), (-0.8, 59.8), (-2.6, 61.0)])
        notch2 = sd_poly(hx, yy, [(1.6, 56.6), (2.8, 59.4), (1.0, 60.8)])
        sd_hand = np.maximum(sd_palm, -np.minimum(notch1, notch2))

        sd_all = np.minimum.reduce([sd_rope, sd_c1, sd_bulb, sd_c2, sd_wrist, sd_tie, sd_hand])
        # Crisp constant-width dark crimson-brown outline matching DS (66, 16, 8)
        paint(buf, (64, 16, 8), aa(sd_all - 1.02, 0.20))

        # --- Top Leather Strap (clean bold angled facets, matching DS!) ---
        rope_col = np.broadcast_to(np.array([196, 114, 64], np.float32)[None, None, :], dx.shape + (3,)).copy()
        rope_col = mix(rope_col, (226, 160, 68), aa(dx + 0.2, 0.40) * smoothstep(16.2, 9.5, yy))
        rope_col = mix(rope_col, (142, 82, 48), smoothstep(1.2, 2.4, dx))
        # Single clean diagonal leather fold crease
        d_fold = np.abs((yy - 11.4) + dx * 0.45) - 0.38
        rope_col = mix(rope_col, (104, 52, 28), aa(d_fold, 0.24) * 0.72)
        paint(buf, rope_col, aa(sd_rope, 0.18))

        # --- Plump Sculpted Faceted Crimson Grip ---
        bulb_col = np.broadcast_to(np.array([154, 38, 22], np.float32)[None, None, :], dx.shape + (3,)).copy()
        # Rich oxblood shading on lower belly and right side
        bulb_col = mix(bulb_col, (132, 20, 6), smoothstep(31.2, 36.8, yy) * 0.78)
        bulb_col = mix(bulb_col, (98, 20, 14), smoothstep(1.2, 2.3, dx))
        bulb_col = mix(bulb_col, (92, 18, 12), smoothstep(-3.8, -5.0, dx))
        # Sculpted coral-red vertical highlight facet on upper-left swell!
        d_facet = sd_ellipse(dx, yy, -2.05, 28.0, 1.35, 5.25)
        bulb_col = mix(bulb_col, (218, 84, 74), aa(d_facet, 0.26) * 0.94)
        d_fhi = sd_ellipse(dx, yy, -2.15, 26.8, 0.72, 2.85)
        bulb_col = mix(bulb_col, (238, 130, 114), aa(d_fhi, 0.30) * 0.50)
        # Neck shadow bands under/above ferrules
        bulb_col = mix(bulb_col, (76, 16, 10), smoothstep(23.2, 21.6, yy) * 0.70)
        bulb_col = mix(bulb_col, (76, 16, 10), smoothstep(36.8, 38.4, yy) * 0.62)
        paint(buf, bulb_col, aa(sd_bulb, 0.18))

        # --- Chunky 3-Facet Metallic Ferrules ---
        for sd_c, yc in ((sd_c1, 18.95), (sd_c2, 40.75)):
            paint(buf, (62, 18, 12), aa(sd_c - 0.75, 0.18))
            c_col = np.broadcast_to(np.array([144, 126, 112], np.float32)[None, None, :], dx.shape + (3,)).copy()
            c_col = mix(c_col, (224, 202, 186), aa(np.abs(dx + 1.95) - 1.35, 0.26))
            c_col = mix(c_col, (94, 70, 60), smoothstep(1.5, 2.4, dx))
            c_col = mix(c_col, (82, 66, 58), smoothstep(-3.4, -4.3, dx))
            c_col = mix(c_col, (240, 222, 208), smoothstep(yc - 1.2, yc - 2.6, yy) * 0.28)
            c_col = mix(c_col, (70, 54, 46), smoothstep(yc + 1.2, yc + 2.6, yy) * 0.58)
            paint(buf, c_col, aa(sd_c, 0.18))

        # --- Chunky Leather Wrist Knob ---
        w_col = np.broadcast_to(np.array([196, 114, 62], np.float32)[None, None, :], dx.shape + (3,)).copy()
        w_col = mix(w_col, (226, 160, 68), aa(dx + 0.2, 0.45) * smoothstep(49.2, 45.0, yy))
        w_col = mix(w_col, (140, 80, 46), smoothstep(1.4, 2.8, dx) * 0.85)
        w_col = mix(w_col, (124, 64, 34), smoothstep(48.0, 50.8, yy) * 0.78)
        paint(buf, w_col, aa(sd_wrist, 0.18))

        # --- Red Leather Wrist Band ---
        paint(buf, (64, 16, 8), aa(sd_tie - 0.62, 0.18))
        tie_c = mix((168, 42, 22), (104, 20, 10), smoothstep(-1.6, 2.6, dx))
        paint(buf, tie_c, aa(sd_tie, 0.18))

        # --- Stylized Hooked Leather Hand ---
        hc = np.broadcast_to(np.array([198, 116, 62], np.float32)[None, None, :], dx.shape + (3,)).copy()
        hc = mix(hc, (228, 162, 68), smoothstep(57.8, 53.5, yy) * smoothstep(2.0, -2.5, hx))
        hc = mix(hc, (140, 80, 44), smoothstep(56.5, 59.8, yy) * 0.72 + smoothstep(1.6, 3.6, hx) * 0.55)
        paint(buf, hc, aa(sd_hand, 0.16))
        # Crisp dark finger-separation creases inside hand
        cleft1 = sd_seg(hx, yy, -2.2, 55.6, -1.6, 59.0) - 0.38
        cleft2 = sd_seg(hx, yy, 1.4, 56.2, 2.0, 58.8) - 0.35
        paint(buf, (72, 20, 10), aa(np.minimum(cleft1, cleft2), 0.16) * aa(sd_hand, 0.16))

        return downsample(buf)

    hd_sw8 = render_whistle_canvas(slope_x=0.135, top_x=11.3, hand_curl=0.10)
    out[0xd3742d3fdebb3f4b] = slice_hd(hd_sw8, 3, 5, 16, 16)
    out[0xf6d4d116c75455ac] = slice_hd(hd_sw8, 5, 13, 16, 32)
    out[0x1fc8d46fe6ed69f4] = slice_hd(hd_sw8, 7, 43, 16, 8)
    out[0x76be358a78329b69] = slice_hd(hd_sw8, 10, 49, 16, 16)

    hd_0 = render_whistle_canvas(slope_x=0.0, top_x=12.5, hand_curl=0.0)
    out[0x2790a77ee2bc699c] = slice_hd(hd_0, 5, 13, 16, 32)
    out[0x8569d458d969c040] = slice_hd(hd_0, 5, 49, 16, 16)

    hd_sw3 = render_whistle_canvas(slope_x=-0.145, top_x=15.0, hand_curl=-0.10)
    out[0xff2f6dd4d5ede6c7] = slice_hd(hd_sw3, 5, 13, 16, 32)
    hd_sw2 = render_whistle_canvas(slope_x=-0.10, top_x=14.3, hand_curl=-0.06)
    out[0x1c23c62b4ebd76bb] = slice_hd(hd_sw2, 5, 13, 16, 32)
    out[0x523bff6b74091884] = slice_hd(hd_sw3, 2, 49, 16, 16)
    hd_sw7 = render_whistle_canvas(slope_x=0.10, top_x=11.6, hand_curl=0.08)
    out[0x7ac3be1a3a57ab70] = slice_hd(hd_sw7, 5, 13, 16, 32)
    return out


# ---------------------------------------------------------------------------
# 8. MENU ABIERTO (Barra de madera/verde/naranja + iconos Guardar/Inventario/Mapa + flecha)
# ---------------------------------------------------------------------------

def build_opened_menu() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}

    # A) Seamless wooden + green + orange item tray bar tiles (horizontal-invariant so ZERO tile seams!)
    def wood_bg(xx, yy):
        col = np.broadcast_to(np.array([116, 50, 24], np.float32)[None, None, :], xx.shape + (3,)).copy()
        w1 = np.exp(-(((yy - 13.0) / 3.4) ** 2))
        w2 = np.exp(-(((yy - 26.5) / 3.0) ** 2))
        col = mix(col, (128, 76, 42), np.clip(w1 * 0.85 + w2 * 0.85, 0, 1))
        col = mix(col, (176, 76, 18), smoothstep(2.8, 1.6, yy))
        col = mix(col, (12, 8, 6), smoothstep(1.2, 0.6, yy))
        return col

    # 1) MenuItemTray 64x32 (dd281caa3684c8c3): opaque x=0..58, y=0..32 (2 circular slots!)
    W, H = 64, 32
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    sd_box = sd_rrect_box(xx, yy, -4.0, 0.0, 58.5, 32.0, 0.1)
    paint(buf, wood_bg(xx, yy), aa(sd_box, 0.18))
    sd_tray = sd_rrect_box(xx, yy, -6.0, 4.4, 62.0, 29.6, 0.1)
    tray_c = mix((255, 198, 44), (255, 168, 22), smoothstep(4.5, 10.0, yy))
    tray_c = mix(tray_c, (248, 136, 14), smoothstep(24.0, 29.5, yy))
    for scx in (15.5, 42.5):
        d_slot = sd_circle(xx, yy, scx, 17.0, 9.65)
        slot_c = mix((255, 128, 12), (242, 114, 8), smoothstep(8.0, 25.0, yy))
        tray_c = mix(tray_c, slot_c, aa(d_slot, 0.24))
    paint(buf, tray_c, aa(sd_tray, 0.20) * aa(sd_box, 0.18))
    out[0xdd281caa3684c8c3] = downsample(buf)

    # 2) MenuItemEnd 32x32 (83f891867bc072bd): right rounded cap matching MenuItemTray seamlessly
    W, H = 32, 32
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    paint(buf, wood_bg(xx, yy), np.ones_like(xx))
    sd_end = sd_rrect_box(xx, yy, -8.0, 4.4, 29.2, 29.6, 4.8)
    end_c = mix((255, 198, 44), (255, 168, 22), smoothstep(4.5, 10.0, yy))
    end_c = mix(end_c, (248, 136, 14), smoothstep(24.0, 29.5, yy))
    # Subtle endcap bevel ONLY near the rounded right tip (xx > 25), keeping left join 100% seamless!
    end_c = mix(end_c, (238, 126, 12), smoothstep(24.5, 29.2, xx) * 0.45)
    paint(buf, end_c, aa(sd_end, 0.22))
    out[0x83f891867bc072bd] = downsample(buf)

    # 3) MenuGreenTile 32x32 (5b3db81e73c4bf27) & MenuGreen64 64x32 (828f65170deb45aa) — seamless horizontal sheen!
    for hs, gw in ((0x5b3db81e73c4bf27, 32), (0x828f65170deb45aa, 64)):
        gy, gx = grid(gw, 32)
        gbuf = canvas(gw, 32)
        wc = wood_bg(gx, gy)
        wc = mix(wc, (226, 118, 12), smoothstep(2.6, 1.4, gy))
        wc = mix(wc, (12, 8, 6), smoothstep(1.1, 0.5, gy))
        paint(gbuf, wc, np.ones_like(gx))
        sd_gp = sd_rrect_box(gx, gy, -8.0, 4.2, gw - 2.6, 29.4, 5.2)
        paint(gbuf, (54, 144, 0), aa(sd_gp - 0.6, 0.22))
        gp_c = mix((164, 236, 10), (144, 228, 0), smoothstep(5.0, 14.5, gy))
        gp_c = mix(gp_c, (122, 206, 0), smoothstep(24.0, 29.2, gy))
        # Smooth horizontal specular sheen (invariant across tile boundaries -> ZERO seams!)
        sheen = np.exp(-(((gy - 16.5) / 4.2) ** 2))
        gp_c = mix(gp_c, (186, 244, 24), sheen * 0.48)
        paint(gbuf, gp_c, aa(sd_gp + 0.5, 0.22))
        out[hs] = downsample(gbuf)

    # 4) MenuWoodEnd 32x32 (78458ffd9c4741ad) & MenuWood64 64x32 (e3142e8cea91de7f)
    for hs, gw in ((0x78458ffd9c4741ad, 32), (0xe3142e8cea91de7f, 64)):
        gy, gx = grid(gw, 32)
        gbuf = canvas(gw, 32)
        sd_w = sd_rrect_box(gx, gy, 0.0, 0.0, gw + 8.0, 40.0, 7.5)
        wc = wood_bg(gx, gy)
        paint(gbuf, (12, 8, 6), np.ones_like(gx))
        paint(gbuf, wc, aa(sd_w + 0.9, 0.22))
        out[hs] = downsample(gbuf)

    # 5) Bottle silhouette (b7b67ee58c539cb9, 16x32)
    by, bx = grid(16, 32)
    bbuf = canvas(16, 32)
    # Plump amphora flask with top lip, two curved ear handles, round belly, flat base
    d_belly = sd_ellipse(bx, by, 7.5, 19.5, 6.2, 5.8)
    d_neck = sd_rrect_box(bx, by, 5.2, 7.2, 9.8, 15.0, 1.0)
    d_lip = sd_ellipse(bx, by, 7.5, 7.3, 2.9, 1.8)
    d_hl = np.maximum(sd_ellipse(bx, by, 4.3, 11.6, 2.7, 2.6), -sd_ellipse(bx, by, 4.5, 11.6, 1.0, 1.0))
    d_hr = np.maximum(sd_ellipse(bx, by, 10.7, 11.6, 2.7, 2.6), -sd_ellipse(bx, by, 10.5, 11.6, 1.0, 1.0))
    d_bot = np.minimum.reduce([d_belly, d_neck, d_lip, d_hl, d_hr])
    d_bot = np.maximum(d_bot, by - 25.0)
    paint(bbuf, (255, 130, 14), aa(d_bot, 0.20))
    # Cute little golden sparkle star on left belly (matches DS!)
    d_sp = np.minimum(sd_seg(bx, by, 5.5, 16.4, 5.5, 18.4) - 0.42, sd_seg(bx, by, 4.5, 17.4, 6.5, 17.4) - 0.42)
    paint(bbuf, (255, 198, 42), aa(d_sp, 0.18))
    out[0xb7b67ee58c539cb9] = downsample(bbuf)

    # 6) Down-Arrows (24x16 -> 16x16 + 8x16, orange & green)
    def render_down_arrow(c_top, c_bot, h_left, h_right):
        ay, ax = grid(24, 16)
        abuf = canvas(24, 16)
        tri = [(1.4, 1.2), (19.6, 1.2), (10.5, 14.8)]
        d_tri = sd_poly(ax, ay, tri) - 0.55
        d_sh = sd_poly(ax - 1.7, ay - 0.8, tri) - 0.55
        paint(abuf, (10, 10, 10), aa(d_sh, 0.22))
        paint(abuf, (38, 36, 30), aa(d_tri - 0.55, 0.20))
        ac = mix(c_top, c_bot, smoothstep(1.2, 14.8, ay))
        ac = mix(ac, (255, 255, 210), smoothstep(3.2, 1.2, ay) * 0.28)
        paint(abuf, ac, aa(d_tri, 0.18))
        hd = downsample(abuf)
        out[h_left] = slice_hd(hd, 0, 0, 16, 16)
        out[h_right] = slice_hd(hd, 16, 0, 8, 16)

    render_down_arrow((255, 192, 22), (242, 128, 0), 0xa070373d002baeb8, 0x192f402f4e462884)
    render_down_arrow((168, 242, 16), (112, 206, 0), 0x151f361f9933ce83, 0x058a8a4a93f460e3)

    # 7) "Guardar" button (40x32 -> 32x32 + 8x32): chamfered tile + curved open book with spine + crisp label!
    def render_guardar(active: bool, h1: int, h2: int):
        gy, gx = grid(40, 32)
        gbuf = canvas(40, 32)

        # Octagonal 45°-chamfered tile (x=1.4..36.4, y=2.6..27.4, chamfer 4.0)
        def sd_chamfer(x, y, x0, y0, x1, y1, ch):
            pts = [
                (x0 + ch, y0), (x1 - ch, y0), (x1, y0 + ch), (x1, y1 - ch),
                (x1 - ch, y1), (x0 + ch, y1), (x0, y1 - ch), (x0, y0 + ch),
            ]
            return sd_poly(x, y, pts)

        sd_tile = sd_chamfer(gx, gy, 1.5, 2.7, 36.2, 27.2, 4.2)
        sd_sh = sd_chamfer(gx, gy, 2.7, 4.0, 37.5, 28.5, 4.4)
        paint(gbuf, (0, 0, 0) if active else (41, 90, 0), aa(sd_sh, 0.22))
        paint(gbuf, (0, 0, 0) if active else (41, 90, 0), aa(sd_tile - 0.85, 0.20))

        # Beveled rim + emerald/lime interior matching exact DS shading!
        if active:
            rim_c = mix((33, 189, 107), (41, 90, 49), smoothstep(4.0, 26.5, gy))
            cen_c = mix((38, 198, 114), (0, 148, 66), smoothstep(4.5, 22.0, gy))
        else:
            rim_c = mix((156, 231, 0), (66, 132, 0), smoothstep(4.0, 26.5, gy))
            cen_c = mix((158, 228, 108), (115, 198, 64), smoothstep(4.5, 22.0, gy))
        paint(gbuf, rim_c, aa(sd_tile, 0.20))
        sd_in = sd_chamfer(gx, gy, 3.6, 4.7, 34.1, 25.2, 3.1)
        paint(gbuf, cen_c, aa(sd_in, 0.22))
        # Subtle inner glossy top highlight bevel
        hi_top = smoothstep(7.8, 3.8, gy) * aa(sd_tile + 0.6, 0.22)
        paint(gbuf, (110, 226, 162) if active else (198, 247, 82), hi_top * 0.42)

        # Open book with TWO gracefully curved billowing Bezier pages, page stack & chestnut spine!
        # Spine crease curves from top (19.6, 6.2) down to bottom (16.4, 13.6)
        spine_curve = bezier((19.6, 6.2), (18.4, 9.6), (16.4, 13.6), n=16)

        # Left curved page (arches UP and LEFT like an open book!)
        pl_top = bezier((19.6, 6.2), (16.8, 2.3), (13.4, 2.2), (8.2, 7.8), n=22)
        pl_bot = bezier((8.2, 7.8), (10.8, 11.4), (13.8, 12.8), (16.4, 13.6), n=18)
        page_l_pts = pl_top + pl_bot[1:] + list(reversed(spine_curve))[1:-1]

        # Right curved page (arches gently UP and RIGHT from the spine!)
        pr_top = bezier((19.6, 6.2), (23.8, 5.2), (27.4, 6.2), (29.8, 9.6), n=22)
        pr_bot = bezier((29.8, 9.6), (26.4, 12.6), (21.6, 13.4), (16.4, 13.6), n=18)
        page_r_pts = pr_top + pr_bot[1:] + list(reversed(spine_curve))[1:-1]

        # Layered page-block thickness peeking under both curved pages
        stack_bot = bezier((8.0, 8.8), (11.2, 12.6), (14.0, 13.9), (16.4, 14.7), n=16) + \
                    bezier((16.4, 14.7), (22.0, 14.6), (26.8, 13.5), (29.8, 10.4), n=16)[1:]
        stack_pts = [(8.2, 7.8), (16.4, 13.5), (29.8, 9.5)] + list(reversed(stack_bot))

        # Warm brown leather cover & spine peeking under the page stack
        cov_bot = bezier((7.6, 9.4), (11.2, 13.4), (14.2, 14.8), (16.4, 15.8), n=16) + \
                  bezier((16.4, 15.8), (22.2, 15.6), (27.4, 14.2), (30.4, 11.0), n=16)[1:]
        cov_pts = [(8.0, 8.4), (16.4, 14.2), (29.8, 10.0)] + list(reversed(cov_bot))

        sd_pl = sd_poly(gx, gy, page_l_pts)
        sd_pr = sd_poly(gx, gy, page_r_pts)
        sd_st = sd_poly(gx, gy, stack_pts)
        sd_cv = sd_poly(gx, gy, cov_pts)
        sd_bk = np.minimum.reduce([sd_pl, sd_pr, sd_st, sd_cv])

        # Crisp dark outline around the whole open book
        paint(gbuf, (0, 0, 0) if active else (41, 90, 0), aa(sd_bk - 0.92, 0.18))

        # Brown leather cover & spine
        cov_c = mix((192, 98, 8), (138, 62, 0), smoothstep(10.0, 15.8, gy)) if active else (82, 148, 22)
        paint(gbuf, cov_c, aa(sd_cv, 0.16))

        # Layered page-stack edge (cool sage-grey shading)
        st_c = mix((189, 214, 189), (123, 148, 140), smoothstep(8.5, 14.8, gy)) if active else mix((178, 224, 128), (115, 165, 99), smoothstep(8.5, 14.8, gy))
        paint(gbuf, st_c, aa(sd_st, 0.16))

        # Curved left page with arching highlight & spine-gutter shadow!
        d_spine = sd_polyline(gx, gy, spine_curve)
        gutter_sh = smoothstep(3.8, 0.2, d_spine)
        if active:
            pl_c = mix((255, 255, 255), (218, 242, 222), smoothstep(3.0, 12.2, gy))
            pl_c = mix(pl_c, (148, 176, 164), gutter_sh * 0.72)
            # Subtle curved page contour lines
            pr_c = mix((246, 255, 246), (206, 232, 214), smoothstep(5.5, 13.0, gy))
            pr_c = mix(pr_c, (128, 154, 146), gutter_sh * 0.85)
        else:
            pl_c = mix((232, 255, 138), (186, 242, 78), smoothstep(3.0, 12.2, gy))
            pl_c = mix(pl_c, (118, 188, 36), gutter_sh * 0.72)
            pr_c = mix((218, 252, 118), (168, 234, 58), smoothstep(5.5, 13.0, gy))
            pr_c = mix(pr_c, (96, 172, 24), gutter_sh * 0.82)

        paint(gbuf, pl_c, aa(sd_pl, 0.16))
        paint(gbuf, pr_c, aa(sd_pr, 0.16))
        # Crisp curved central spine crease line + subtle outer edge crispness
        paint(gbuf, (98, 126, 118) if active else (74, 136, 24), aa(d_spine - 0.38, 0.16) * aa(np.minimum(sd_pl, sd_pr), 0.18))
        # Subtle lower rim crease separating curved top sheet from page block
        d_rim_l = sd_polyline(gx, gy, pl_bot)
        d_rim_r = sd_polyline(gx, gy, pr_bot)
        paint(gbuf, (123, 148, 140) if active else (92, 154, 48), aa(np.minimum(d_rim_l, d_rim_r) - 0.28, 0.16) * 0.75)

        paint_outlined_label(
            gbuf, "Guardar", 40, 32, (4.5, 16.5, 33.5, 24.4),
            outline_px=1.08,
            fill_top=(255, 255, 255) if active else (228, 255, 152),
            fill_bot=(232, 244, 240) if active else (182, 238, 86),
            outline_col=(0, 0, 0) if active else (41, 90, 0),
        )
        hd = downsample(gbuf)
        out[h1] = slice_hd(hd, 0, 0, 32, 32)
        out[h2] = slice_hd(hd, 32, 0, 8, 32)

    render_guardar(True, 0xfdd20d805c426255, 0xdba30f4da640d96f)
    render_guardar(False, 0xc04d709a94dc6147, 0xab04c9475390cff0)

    # 8) "Inventario" icon (40x32 -> 32x32 + 8x16 at (32,16)): pouch with folds, knot, green sash & peeking gems!
    def render_inventario(active: bool, h1: int, h2: int):
        iy, ix = grid(40, 32)
        ibuf = canvas(40, 32)

        # 1) Back pouch mouth & ruffled collar (y=7.5..12.8)
        mouth_pts = [(10.8, 9.6), (13.2, 6.2), (22.6, 6.4), (24.0, 9.8), (22.4, 12.6), (12.2, 12.8)]
        sd_mouth = sd_poly(ix, iy, mouth_pts)

        # 2) Peeking treasures: left golden gem + right tall faceted emerald rupee!
        orb_pts = [(10.8, 7.6), (12.8, 4.6), (16.4, 5.2), (17.0, 9.4), (13.4, 10.6)]
        rup_outer = [(21.2, 1.5), (24.0, 4.2), (22.2, 9.6), (17.4, 10.0), (16.0, 5.6), (18.6, 2.0)]
        rup_table = [(20.6, 3.2), (22.4, 4.8), (21.2, 8.2), (18.4, 8.4), (17.8, 5.8), (19.2, 3.6)]
        sd_orb = sd_poly(ix, iy, orb_pts)
        sd_rup = sd_poly(ix, iy, rup_outer)

        # 3) Plump lower leather pouch belly (organic pear shape, wider at bottom-left, pinched at neck!)
        belly_pts = (
            bezier((12.4, 12.4), (9.6, 15.8), (9.2, 20.5), (12.2, 23.6), n=18)
            + bezier((12.2, 23.6), (16.5, 25.0), (22.2, 24.4), (25.0, 21.2), n=16)[1:]
            + bezier((25.0, 21.2), (26.2, 18.0), (24.6, 13.8), (22.4, 11.4), n=16)[1:]
        )
        sd_belly = sd_poly(ix, iy, belly_pts)

        # 4) Ruffled front collar lip overhanging the gems slightly
        collar_pts = [(10.6, 9.4), (13.8, 11.6), (19.6, 11.0), (23.6, 8.6), (23.2, 11.2), (18.8, 13.0), (12.6, 13.2)]
        sd_collar = sd_poly(ix, iy, collar_pts)

        # 5) Cinched emerald-teal drawstring ribbon + right knot + fluttering ribbon tail!
        band_top = bezier((11.6, 11.8), (16.2, 13.0), (20.4, 12.0), (23.8, 9.8), n=16)
        band_bot = bezier((23.8, 12.0), (20.4, 14.2), (16.0, 15.0), (11.6, 13.8), n=16)
        sd_band = sd_poly(ix, iy, band_top + band_bot)
        sd_knot = sd_ellipse(ix, iy, 23.4, 10.9, 2.0, 1.8)
        tail_pts = [(23.6, 10.6), (27.6, 13.6), (25.2, 18.2), (22.8, 17.0), (24.8, 13.8), (22.6, 12.2)]
        sd_tail = sd_poly(ix, iy, tail_pts)
        sd_sash = np.minimum.reduce([sd_band, sd_knot, sd_tail])

        sd_all = np.minimum.reduce([sd_mouth, sd_orb, sd_rup, sd_belly, sd_collar, sd_sash])
        out_c = (0, 0, 0) if active else (41, 90, 0)
        paint(ibuf, out_c, aa(sd_all - 0.98, 0.20))

        # Paint dark interior pouch mouth
        paint(ibuf, (72, 38, 6) if active else (58, 116, 12), aa(sd_mouth, 0.18))

        # Paint left golden treasure gem
        paint(ibuf, out_c, aa(sd_orb - 0.72, 0.18))
        if active:
            oc = mix((255, 242, 42), (192, 104, 0), smoothstep(5.0, 10.2, iy))
            oc = mix(oc, (255, 255, 236), np.exp(-(((ix - 12.6) / 1.4) ** 2 + ((iy - 6.6) / 1.4) ** 2)) * 0.90)
        else:
            oc = mix((222, 255, 123), (115, 214, 0), smoothstep(5.0, 10.2, iy))
        paint(ibuf, oc, aa(sd_orb, 0.16))

        # Paint right faceted emerald rupee!
        paint(ibuf, out_c, aa(sd_rup - 0.78, 0.18))
        if active:
            rc = mix((33, 189, 107), (0, 138, 60), smoothstep(2.0, 9.6, iy))
            # Left bright facet
            rc = mix(rc, (186, 255, 214), smoothstep(20.6, 18.2, ix) * smoothstep(7.5, 3.0, iy) * 0.85)
            # Luminous center table facet
            rc = mix(rc, mix((240, 255, 245), (115, 255, 165), smoothstep(3.2, 8.2, iy)), aa(sd_poly(ix, iy, rup_table), 0.16))
        else:
            rc = mix((198, 255, 115), (82, 198, 0), smoothstep(2.0, 9.6, iy))
            rc = mix(rc, (222, 255, 123), aa(sd_poly(ix, iy, rup_table), 0.16) * 0.85)
        paint(ibuf, rc, aa(sd_rup, 0.16))

        # Paint plump leather belly with realistic curved creases/folds & soft leather sheen!
        if active:
            bc = mix((244, 180, 6), (178, 88, 0), smoothstep(13.0, 23.2, iy) * 0.72 + smoothstep(12.0, 25.0, ix) * 0.35)
            # Bright golden highlight swell on upper-left cheek
            sw_l = np.exp(-(((ix - 14.2) / 3.4) ** 2 + ((iy - 16.8) / 2.8) ** 2))
            bc = mix(bc, (255, 236, 48), np.clip(sw_l * 0.82, 0, 1))
            # Curved leather folds radiating from cinched neck!
            fold1 = bezier((16.0, 13.8), (13.4, 16.4), (12.2, 19.6), n=16)
            fold2 = bezier((20.4, 13.2), (22.4, 16.0), (23.2, 19.2), n=16)
            d_f1, d_f2 = sd_polyline(ix, iy, fold1), sd_polyline(ix, iy, fold2)
            bc = mix(bc, (148, 68, 0), aa(np.minimum(d_f1, d_f2) - 0.55, 0.24) * 0.75)
            # Soft highlight ridge beside fold 1
            fold1_hi = bezier((17.0, 14.4), (14.8, 17.0), (14.0, 20.0), n=16)
            bc = mix(bc, (255, 232, 68), aa(sd_polyline(ix, iy, fold1_hi) - 0.65, 0.35) * 0.55)
            # Deep underside shadow under ribbon
            bc = mix(bc, (124, 56, 4), smoothstep(16.2, 13.5, iy) * 0.55)
        else:
            bc = mix((126, 198, 22), (56, 120, 8), smoothstep(13.0, 23.2, iy) * 0.72 + smoothstep(12.0, 25.0, ix) * 0.35)
            sw_l = np.exp(-(((ix - 14.2) / 3.4) ** 2 + ((iy - 16.8) / 2.8) ** 2))
            bc = mix(bc, (182, 236, 62), np.clip(sw_l * 0.72, 0, 1))
            fold1 = bezier((16.0, 13.8), (13.4, 16.4), (12.2, 19.6), n=16)
            bc = mix(bc, (48, 102, 6), aa(sd_polyline(ix, iy, fold1) - 0.55, 0.24) * 0.75)
        paint(ibuf, bc, aa(sd_belly, 0.18))

        # Paint ruffled leather lip collar
        col_lip = mix((255, 226, 38), (206, 118, 0), smoothstep(9.0, 13.0, iy)) if active else mix((198, 247, 82), (115, 198, 28), smoothstep(9.0, 13.0, iy))
        paint(ibuf, col_lip, aa(sd_collar, 0.16))

        # Paint emerald-teal drawstring ribbon, knot & fluttering tail!
        paint(ibuf, (24, 62, 34) if active else (41, 90, 0), aa(sd_sash - 0.58, 0.18))
        if active:
            sc_tail = mix((33, 189, 107), (0, 128, 56), smoothstep(10.5, 18.0, iy))
            sc_band = mix((54, 214, 132), (0, 148, 66), smoothstep(10.5, 14.8, iy))
            sc_knot = mix((115, 255, 165), (0, 148, 66), smoothstep(9.4, 12.6, iy))
        else:
            sc_tail = mix((148, 218, 82), (66, 132, 0), smoothstep(10.5, 18.0, iy))
            sc_band = mix((168, 236, 98), (82, 178, 18), smoothstep(10.5, 14.8, iy))
            sc_knot = mix((198, 255, 115), (82, 178, 18), smoothstep(9.4, 12.6, iy))
        paint(ibuf, sc_tail, aa(sd_tail, 0.16))
        paint(ibuf, sc_band, aa(sd_band, 0.16))
        paint(ibuf, sc_knot, aa(sd_knot, 0.16))

        paint_outlined_label(
            ibuf, "Inventario", 40, 32, (1.0, 19.6, 36.0, 26.8),
            outline_px=1.05,
            fill_top=(255, 255, 255) if active else (218, 252, 132),
            fill_bot=(232, 238, 242) if active else (168, 228, 72),
            outline_col=(0, 0, 0) if active else (41, 90, 0),
            shadow_col=(115, 49, 24) if active else None,
            shadow_dy=0.9,
        )
        hd = downsample(ibuf)
        out[h1] = slice_hd(hd, 0, 0, 32, 32)
        out[h2] = slice_hd(hd, 32, 16, 8, 16)

    render_inventario(True, 0xadd918821b9b751f, 0xf69726e718903067)
    render_inventario(False, 0xccb2bbef428f63ed, 0xa96bfcfa6683ee50)

    # 9) "Mapa" icon (32x32, active & inactive): wavy unrolled parchment + grey map inset + curled right cylinder!
    def render_mapa(active: bool, hs: int):
        my, mx = grid(32, 32)
        mbuf = canvas(32, 32)

        # Wavy unrolled left parchment sheet (dipping top edge, slightly curved left edge)
        sh_top = bezier((3.8, 3.8), (10.5, 5.8), (15.0, 5.2), (19.2, 4.4), n=18)
        sh_left = bezier((3.8, 3.8), (5.8, 9.8), (5.8, 14.5), (4.6, 19.6), n=16)
        sh_bot = bezier((4.6, 19.6), (10.5, 20.4), (15.5, 20.2), (19.6, 19.6), n=16)
        sheet_pts = sh_top + [(19.6, 19.6)] + list(reversed(sh_bot))[1:] + list(reversed(sh_left))[1:-1]
        sd_sheet = sd_poly(mx, my, sheet_pts)

        # Right curled cylindrical roll (x=18.4..27.4, y=2.6..20.4)
        roll_pts = (
            bezier((18.6, 4.4), (20.4, 2.2), (24.8, 2.2), (27.4, 4.6), n=16)
            + [(27.2, 17.8)]
            + bezier((27.2, 17.8), (25.4, 20.4), (21.0, 20.8), (18.6, 19.6), n=14)[1:]
        )
        sd_roll = sd_poly(mx, my, roll_pts)
        sd_sc = np.minimum(sd_sheet, sd_roll)

        # Crisp dark brown/black outer contour
        paint(mbuf, (115, 49, 24) if active else (41, 90, 0), aa(sd_sc - 1.15, 0.22))
        paint(mbuf, (28, 12, 6) if active else (49, 90, 0), aa(sd_sc - 0.65, 0.18))

        # 1) Paint unrolled parchment sheet with glowing gold top rim & grey map area!
        if active:
            sh_c = mix((255, 189, 33), (255, 132, 16), smoothstep(4.2, 19.5, my))
            # Bright cream-gold highlight rim along wavy top edge
            sh_c = mix(sh_c, (255, 231, 132), aa(sd_polyline(mx, my, sh_top) - 1.35, 0.35) * 0.85)
            # Soft shadow approaching the vertical roll crease
            sh_c = mix(sh_c, (198, 96, 18), smoothstep(16.0, 19.2, mx) * 0.65)
        else:
            sh_c = mix((198, 247, 82), (115, 206, 0), smoothstep(4.2, 19.5, my))
            sh_c = mix(sh_c, (222, 255, 123), aa(sd_polyline(mx, my, sh_top) - 1.35, 0.35) * 0.75)
        paint(mbuf, sh_c, aa(sd_sheet, 0.18))

        # Inner recessed grey map drawing area (x=7.2..18.6, y=7.6..17.8)
        map_inset = [
            (7.4, 7.6), (12.8, 8.4), (18.4, 7.8), (18.8, 17.6), (12.6, 18.0), (7.6, 17.2), (8.2, 12.2),
        ]
        sd_inset = sd_poly(mx, my, map_inset)
        if active:
            in_c = mix((236, 236, 238), (168, 168, 174), smoothstep(7.8, 17.6, my) * 0.65 + smoothstep(8.0, 18.4, mx) * 0.45)
            in_c = mix(in_c, (123, 123, 128), smoothstep(15.2, 18.6, mx) * 0.72)
            # Subtle inner dark-gold border at top of grey zone
            in_c = mix(in_c, (165, 118, 64), smoothstep(1.0, 0.0, -sd_inset) * 0.55)
            # Curved golden-orange landmass peninsula in lower-right of grey map!
            land_pts = [(12.2, 17.8), (13.4, 14.0), (15.8, 12.4), (18.8, 13.0), (18.8, 17.8)]
            d_land = sd_poly(mx, my, land_pts)
            in_c = mix(in_c, (148, 84, 24), aa(d_land - 0.55, 0.20) * 0.75)
            in_c = mix(in_c, mix((255, 196, 56), (236, 132, 18), smoothstep(12.5, 17.6, my)), aa(d_land, 0.18))
        else:
            in_c = mix((198, 255, 115), (148, 198, 132), smoothstep(7.8, 17.6, my))
            land_pts = [(12.2, 17.8), (13.4, 14.0), (15.8, 12.4), (18.8, 13.0), (18.8, 17.8)]
            in_c = mix(in_c, (115, 214, 0), aa(sd_poly(mx, my, land_pts), 0.18))
        paint(mbuf, in_c, aa(sd_inset, 0.20))

        # 2) Paint right curled cylinder roll with vertical crease & open spiral top end!
        paint(mbuf, (115, 49, 24) if active else (49, 90, 0), aa(sd_roll - 0.58, 0.18))
        if active:
            rc = mix((255, 189, 33), (255, 132, 16), smoothstep(19.0, 27.2, mx))
            # Cylindrical vertical specular highlight stripe near x=20.8
            rc = mix(rc, (255, 236, 148), np.exp(-((mx - 20.8) / 1.45) ** 2) * 0.78)
            # Deep right edge curvature shadow
            rc = mix(rc, (176, 82, 22), smoothstep(24.6, 27.4, mx) * 0.85)
        else:
            rc = mix((198, 247, 82), (82, 198, 0), smoothstep(19.0, 27.2, mx))
            rc = mix(rc, (222, 255, 123), np.exp(-((mx - 20.8) / 1.45) ** 2) * 0.65)
        paint(mbuf, rc, aa(sd_roll, 0.18))

        # Spiral top-face opening of the curled scroll (centered at (23.0, 5.1))
        sd_cap = sd_ellipse(mx, my, 23.0, 5.1, 4.1, 2.2)
        paint(mbuf, (255, 224, 118) if active else (198, 255, 115), aa(sd_cap, 0.20) * 0.55)
        # Inward-curling dark spiral line (1.3 turns!)
        th = np.linspace(0.25, 2.35 * math.pi, 48)
        rx_s = 3.6 * (1.0 - th / (2.9 * math.pi))
        ry_s = 1.9 * (1.0 - th / (2.9 * math.pi))
        sp_pts = list(zip((23.0 + rx_s * np.cos(th)).tolist(), (5.1 + ry_s * np.sin(th)).tolist()))
        d_sp = sd_polyline(mx, my, sp_pts)
        paint(mbuf, (92, 34, 12) if active else (41, 90, 0), aa(d_sp - 0.45, 0.16))
        # Vertical dark crease separating sheet and cylinder
        d_crease = sd_seg(mx, my, 18.8, 5.4, 19.2, 19.6)
        paint(mbuf, (115, 49, 24) if active else (49, 90, 0), aa(d_crease - 0.42, 0.16))

        paint_outlined_label(
            mbuf, "Mapa", 32, 32, (4.5, 16.9, 27.5, 25.7),
            outline_px=1.10,
            fill_top=(255, 255, 255) if active else (218, 252, 132),
            fill_bot=(236, 242, 246) if active else (168, 228, 72),
            outline_col=(0, 0, 0) if active else (41, 90, 0),
            shadow_col=(115, 49, 24) if active else None,
            shadow_dy=1.0,
        )
        out[hs] = downsample(mbuf)

    render_mapa(True, 0xd402df30f7503f9d)
    render_mapa(False, 0x1490b0f473dc8818)
    return out


# ---------------------------------------------------------------------------
# 9. SELECTOR DE PARTIDA (SelectM.bin)
# ---------------------------------------------------------------------------

def build_file_select() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}

    # A) Top Header Bar "Seleccionar partida" (232x32, symmetric!)
    # Cell 10:11:13:0: 54c89e1f0109a1a7 (32x32 at x=0, H at x=200), 2f0685313725a1c5 (64x32 at x=24, 88, 152)
    W, H = 232, 32
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    # Symmetric coordinate u = distance from left/right edge
    u = np.minimum(xx, W - xx)
    # Pointed hexagonal outer wooden plaque: x=1..231, y=4..28, pointed ends at (1.5, 16)
    plaque_pts = [(1.5, 16.0), (10.5, 4.5), (W - 10.5, 4.5), (W - 1.5, 16.0), (W - 10.5, 27.5), (10.5, 27.5)]
    sd_pl = sd_poly(xx, yy, plaque_pts)
    paint(buf, (48, 24, 4), aa(sd_pl, 0.22))

    # Olive-gold outer bevel trim along angled left/right tips
    sd_olive = sd_poly(xx, yy, [(6.0, 16.0), (13.0, 4.8), (W - 13.0, 4.8), (W - 6.0, 16.0), (W - 13.0, 27.2), (13.0, 27.2)])
    olive_c = mix((168, 184, 16), (108, 118, 6), smoothstep(5.0, 27.0, yy))
    paint(buf, olive_c, aa(sd_olive, 0.20) * smoothstep(26.0, 21.0, u))

    # Main warm-brown beveled frame (u > 14, y=4.8..27.2)
    sd_frame = sd_rrect_box(xx, yy, 14.0, 4.8, W - 14.0, 27.2, 4.5)
    fr_c = mix((186, 134, 78), (112, 74, 38), smoothstep(5.0, 27.0, yy))
    fr_c = mix(fr_c, (212, 174, 122), smoothstep(7.5, 5.0, yy) * 0.65)
    paint(buf, fr_c, aa(sd_frame, 0.20))

    # Dark chocolate inner bar (u > 23, y=7.6..24.4)
    sd_inner = sd_rrect_box(xx, yy, 23.0, 7.6, W - 23.0, 24.4, 3.2)
    in_c = mix((58, 32, 6), (48, 24, 2), smoothstep(8.0, 24.0, yy))
    in_c = mix(in_c, (86, 52, 20), np.exp(-((yy - 16.0) / 5.5) ** 2) * 0.45)
    paint(buf, in_c, aa(sd_inner, 0.20))

    # Crisp teal angled inlays flanking the chocolate bar (u in 22..31)
    for sx in (1, -1):
        px_ = (lambda x: x) if sx == 1 else (lambda x: W - x)
        teal_pts = [(px_(24.5), 7.4), (px_(31.5), 7.4), (px_(26.8), 16.0), (px_(31.5), 24.6), (px_(24.5), 24.6), (px_(20.2), 16.0)]
        d_tl = sd_poly(xx, yy, teal_pts)
        paint(buf, (18, 96, 86), aa(d_tl, 0.20))
        paint(buf, (4, 62, 54), aa(d_tl + 0.9, 0.20))

    # Circular wooden slotted rivets at both ends (x=16.5 and W-16.5, y=16.0)
    for rcx in (16.5, W - 16.5):
        d_riv = sd_circle(xx, yy, rcx, 16.0, 5.4)
        paint(buf, (64, 38, 16), aa(d_riv - 0.7, 0.20))
        rv_c = mix((206, 172, 124), (118, 78, 42), smoothstep(-5.0, 5.0, (yy - 16.0) * 0.85 + (xx - rcx) * 0.35))
        paint(buf, rv_c, aa(d_riv, 0.18))
        # Subtle inner ring & horizontal screw slot
        paint(buf, (86, 52, 24), aa(np.abs(d_riv + 1.5) - 0.32, 0.18) * 0.55)
        d_slot = sd_rrect_box(xx, yy, rcx - 3.6, 15.3, rcx + 3.6, 16.7, 0.4)
        paint(buf, (74, 42, 18), aa(d_slot, 0.18))

    hd_hdr = downsample(buf)
    out[0x54c89e1f0109a1a7] = slice_hd(hd_hdr, 0, 0, 32, 32)
    out[0x2f0685313725a1c5] = slice_hd(hd_hdr, 84, 0, 64, 32)  # pure middle uniform section!

    # B) Seamless File Slot Card (224x64: 5a8f50e3688e6183, c67455c84a6f8a04, 820e091c17cc074d)
    W, H = 224, 64
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    # Notched parchment ticket x=4..220, y=2..62, corner notch radius 9.8
    sd_card = sd_notched_box(xx, yy, 4.2, 2.0, 219.8, 62.0, 9.6)
    paint(buf, (56, 44, 14), aa(sd_card - 1.1, 0.22))

    # Outer tan beveled frame
    sd_b1 = sd_notched_box(xx, yy, 5.5, 3.3, 218.5, 60.7, 10.6)
    b1_c = mix((188, 140, 80), (146, 102, 58), smoothstep(3.0, 61.0, yy))
    # Subtle side bevels
    b1_c = mix(b1_c, (202, 158, 96), smoothstep(14.0, 5.5, np.minimum(xx, W - xx)) * 0.35)
    paint(buf, b1_c, aa(sd_b1, 0.22))

    # Middle lighter tan inner rim
    sd_b2 = sd_notched_box(xx, yy, 11.2, 8.0, 212.8, 56.0, 6.2)
    b2_c = mix((216, 188, 122), (178, 134, 76), smoothstep(8.0, 56.0, yy))
    paint(buf, b2_c, aa(sd_b2, 0.22))

    # Inner cream parchment face (x=15..209, y=10.5..53.5)
    sd_parch = sd_rrect_box(xx, yy, 15.0, 10.5, 209.0, 53.5, 1.8)
    parch_c = mix((226, 210, 154), (218, 198, 138), smoothstep(11.0, 53.0, yy))
    # Phase-aligned to symmetry axis x = 112.0 so H-flip of c67455c84a6f8a04 is 100% seamless!
    tri_w = np.abs(((xx - 112.0) % 16.0) - 8.0)  # symmetric around x=112.0 (valley at 112)
    zig_y = 33.5 + tri_w * 1.15
    zig_band = smoothstep(2.1, 0.4, np.abs(yy - zig_y)) + smoothstep(2.1, 0.4, np.abs(yy - (zig_y + 7.2)))
    zig_mask = smoothstep(31.5, 33.0, yy) * smoothstep(52.5, 50.5, yy)
    parch_c = mix(parch_c, (238, 224, 174), np.clip(zig_band * zig_mask * 0.65, 0, 1))
    paint(buf, parch_c, aa(sd_parch, 0.22))

    hd_card = downsample(buf)
    # Symmetrically sliced from single seamless 224x64 render!
    # IMPORTANT: zero transparent internal-seam columns so ui2d.c pass 1 never bleeds over "Player" text!
    out[0x5a8f50e3688e6183] = slice_hd(hd_card, 0, 0, 64, 64)
    c_mid = slice_hd(hd_card, 64, 0, 64, 64)
    c_mid[:, 48 * 4 :] = 0  # DS opaque bbox is x=0..47 (192 HD px)
    out[0xc67455c84a6f8a04] = c_mid
    c_end = slice_hd(hd_card, 191, 0, 32, 64)
    c_end[:, : 16 * 4] = 0  # DS opaque bbox is x=16..30
    out[0x820e091c17cc074d] = c_end

    # C) Diamond "1" and "2" Badges (48x48 seamless!)
    def render_badge(digit: str, rim_top, rim_bot, dark_rim, inner_c0, inner_c1, hashes):
        by, bx = grid(48, 48)
        bbuf = canvas(48, 48)
        cx, cy = 23.5, 24.5
        # Rotated 45° diamond coordinates
        u = np.abs(bx - cx) + np.abs(by - cy)
        d_out = (u - 21.5) * 0.7071
        paint(bbuf, dark_rim, aa(d_out - 0.85, 0.22))
        # Outer glowing beveled diamond frame
        rim_col = mix(rim_top, rim_bot, smoothstep(4.0, 44.0, by))
        paint(bbuf, rim_col, aa(d_out + 0.5, 0.20))
        # Inner dark frame groove
        paint(bbuf, dark_rim, aa(d_out + 2.6, 0.20))
        # Woven diagonal diamond center
        d_cen = d_out + 4.1
        # Diagonal crosshatch weave
        weave = 0.5 + 0.5 * np.sin((bx + by) * 0.95) * np.sin((bx - by) * 0.95)
        cen_col = mix(inner_c0, inner_c1, weave * 0.55 + smoothstep(10.0, 38.0, by) * 0.45)
        paint(bbuf, cen_col, aa(d_cen, 0.20))

        # Bold crisp white serif "1" or "2" with thick dark outline & drop shadow!
        if digit == "1":
            d_num = np.minimum.reduce([
                sd_rrect_box(bx, by, 21.3, 12.6, 26.7, 34.4, 0.6),
                sd_rrect_box(bx, by, 18.3, 31.8, 29.3, 35.6, 0.7),
                sd_poly(bx, by, [(16.0, 16.4), (22.3, 12.2), (26.7, 12.2), (26.7, 17.6), (17.2, 19.6)]),
            ])
        else:
            c1 = bezier((16.5, 17.2), (17.5, 11.4), (29.8, 11.2), (30.2, 18.2), n=26)
            c2 = bezier((30.2, 18.2), (30.4, 23.4), (23.2, 27.6), (16.8, 33.2), n=26)
            d_num = np.minimum.reduce([
                sd_polyline(bx, by, c1) - 2.45,
                sd_polyline(bx, by, c2) - 2.45,
                sd_rrect_box(bx, by, 15.2, 31.4, 31.2, 35.6, 0.8),
            ])
        # Deep shadow offset down-right
        d_sh = np.roll(np.roll(d_num, int(1.6 * SCALE), axis=0), int(1.5 * SCALE), axis=1)
        paint(bbuf, (18, 28, 6) if digit == "1" else (48, 18, 4), aa(d_sh - 1.6, 0.24) * 0.85)
        paint(bbuf, (16, 24, 6) if digit == "1" else (58, 16, 4), aa(d_num - 1.75, 0.20))
        paint(bbuf, mix((255, 255, 255), (232, 238, 232), smoothstep(13.0, 35.0, by)), aa(d_num, 0.18))

        hd = downsample(bbuf)
        h_tl, h_tr, h_bl, h_br = hashes
        out[h_tl] = slice_hd(hd, 0, 0, 32, 32)
        out[h_tr] = slice_hd(hd, 32, 0, 16, 32)
        out[h_bl] = slice_hd(hd, 0, 32, 32, 16)
        out[h_br] = slice_hd(hd, 32, 32, 16, 16)

    render_badge("1", (196, 236, 16), (132, 178, 8), (36, 68, 8), (168, 118, 66), (112, 72, 28),
                 (0xd5d74cb5a95ccb24, 0x809856848468af72, 0xbab8c23532db73d1, 0x983f4bc594b14fb6))
    render_badge("2", (252, 162, 16), (206, 94, 8), (82, 28, 4), (174, 118, 62), (116, 68, 26),
                 (0x2cb9ba5f3e84b67e, 0xfd597b62497aa3cd, 0xee42758aedb461ee, 0xf2f4a137f4e493a0))

    # D) Seamless Green "Comenzar" Button (192x64: eaf1bbb983921fd7, 6f06148b1c415c50, 75770530d3f03fa8)
    W, H = 192, 64
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    # Tapered gently arched ribbon polygon (matching DS exact op_bbox (2,10)..(184,53))
    # Top edge dips slightly in center (y=10.5 at ends -> 13.0 at center); bottom arches (49.5 at ends -> 46.5 at center)
    def ribbon_sdf(x, y, inset=0.0):
        # Normalized horizontal u in [-1, 1] around cx=92.5, half-width ~89.5 at top, ~86.0 at bottom
        u = (x - 92.5) / 89.0
        y_top = 12.6 - 2.1 * (u * u) + inset
        y_bot = 46.4 + 2.6 * (u * u) - inset
        # Slanted left & right edges (wider at top)
        t_v = (y - 11.0) / 38.0
        x_l = 3.2 + 4.2 * t_v + inset
        x_r = 181.2 - 3.6 * t_v - inset
        return np.maximum.reduce([y_top - y, y - y_bot, x_l - x, x - x_r])

    d_white = ribbon_sdf(xx, yy, 0.0)
    d_sh = ribbon_sdf(xx - 2.4, yy - 2.3, 0.3)
    paint(buf, (28, 38, 6), aa(d_sh, 0.26) * 0.88)
    paint(buf, (255, 255, 255), aa(d_white, 0.22))

    # Bright lime-green inner bevel frame
    d_lime = ribbon_sdf(xx, yy, 3.0)
    lime_c = mix((186, 236, 18), (126, 210, 0), smoothstep(12.0, 48.0, yy))
    paint(buf, lime_c, aa(d_lime, 0.22))

    # Mid green inner frame
    d_mid = ribbon_sdf(xx, yy, 6.0)
    paint(buf, mix((72, 162, 0), (48, 128, 0), smoothstep(16.0, 44.0, yy)), aa(d_mid, 0.22))

    # Deep glossy emerald interior with smooth horizontal sheen bands!
    d_deep = ribbon_sdf(xx, yy, 9.2)
    deep_c = mix((26, 98, 0), (14, 72, 0), smoothstep(18.0, 42.0, yy))
    # Subtle horizontal wood/glass light bands
    h_band = np.exp(-((yy - 24.5) / 3.8) ** 2) * 0.45 + np.exp(-((yy - 34.5) / 2.6) ** 2) * 0.30
    deep_c = mix(deep_c, (54, 134, 8), np.clip(h_band, 0, 1))
    paint(buf, deep_c, aa(d_deep, 0.22))

    hd_grn = downsample(buf)
    out[0xeaf1bbb983921fd7] = slice_hd(hd_grn, 0, 0, 64, 64)
    out[0x6f06148b1c415c50] = slice_hd(hd_grn, 64, 0, 64, 64)
    out[0x75770530d3f03fa8] = slice_hd(hd_grn, 128, 0, 64, 64)

    # E) Orange "Copiar" / "Borrar" Buttons (96x32 at x=3..99 -> 65e74ff6b4165b53 64x32 + 5efe3f8cd9656dc0 32x32)
    W, H = 96, 32
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    sd_btn = sd_notched_box(xx, yy, 0.8, 3.2, 92.8, 27.2, 3.6)
    sd_bsh = sd_notched_box(xx, yy, 2.2, 4.6, 94.4, 28.8, 3.8)
    paint(buf, (12, 8, 4), aa(sd_bsh, 0.22))
    # Bright golden-yellow outer rim
    rim_c = mix((255, 222, 16), (242, 166, 0), smoothstep(3.2, 27.2, yy))
    paint(buf, rim_c, aa(sd_btn, 0.20))
    # Inner orange beveled face
    sd_bin = sd_notched_box(xx, yy, 2.8, 5.2, 90.8, 25.2, 2.4)
    paint(buf, (186, 92, 0), aa(sd_bin - 0.65, 0.20))
    or_c = mix((255, 168, 8), (232, 114, 0), smoothstep(5.5, 25.0, yy))
    or_c = mix(or_c, (255, 198, 56), smoothstep(9.0, 5.4, yy) * 0.45)
    paint(buf, or_c, aa(sd_bin + 0.35, 0.20))

    hd_org = downsample(buf)
    out[0x65e74ff6b4165b53] = slice_hd(hd_org, 0, 0, 64, 32)
    out[0x5efe3f8cd9656dc0] = slice_hd(hd_org, 64, 0, 32, 32)

    # F) Copy Icon (32x32: fb67fdcd572e1704) — crisp white pages + bold orange arrow!
    cy, cx = grid(32, 32)
    cbuf = canvas(32, 32)
    # Back paper sheet & front curled paper sheet
    p_back = [(7.0, 10.5), (15.0, 10.5), (15.0, 25.2), (5.6, 25.2)]
    p_front = [(12.2, 5.2), (24.6, 5.2), (24.6, 17.5), (20.2, 21.8), (11.6, 21.8)]
    d_pages = np.minimum(sd_poly(cx, cy, p_back), sd_poly(cx, cy, p_front))
    d_psh = np.minimum(sd_poly(cx - 1.2, cy - 1.3, p_back), sd_poly(cx - 1.2, cy - 1.3, p_front))
    paint(cbuf, (68, 40, 8), aa(d_psh - 0.7, 0.24) * 0.85)
    paint(cbuf, (72, 42, 8), aa(d_pages - 0.9, 0.20))
    paint(cbuf, mix((244, 240, 224), (214, 206, 178), smoothstep(10.0, 25.0, cy)), aa(sd_poly(cx, cy, p_back), 0.18))
    paint(cbuf, mix((255, 255, 252), (232, 226, 204), smoothstep(5.5, 21.5, cy)), aa(sd_poly(cx, cy, p_front), 0.18))
    # Bold orange curved downward copy arrow on top of sheets
    arr = [(15.2, 9.6), (18.8, 10.6), (18.0, 15.2), (20.8, 15.2), (14.4, 21.4), (9.0, 15.2), (12.2, 15.2), (13.0, 10.8)]
    d_ar = sd_poly(cx, cy, arr)
    paint(cbuf, (158, 42, 12), aa(d_ar - 0.8, 0.20))
    paint(cbuf, mix((255, 138, 14), (226, 78, 0), smoothstep(10.0, 21.0, cy)), aa(d_ar, 0.16))
    out[0xfb67fdcd572e1704] = downsample(cbuf)

    # G) Blue Isometric Eraser Icon (32x32: 61b04d19b08044ff)
    out[0x61b04d19b08044ff] = _render_blue_eraser(32, 32, cx0=15.0, cy0=16.0, scale=1.0)
    return out


def _render_blue_eraser(W: int, H: int, cx0: float, cy0: float, scale: float = 1.0) -> np.ndarray:
    """Reusable crisp 3D isometric blue-and-white eraser (File Select & Map toolbar)."""
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    # Local isometric coordinates centered at (cx0, cy0)
    x = (xx - cx0) / scale
    y = (yy - cy0) / scale

    # Whole eraser body rotated -45 deg (length along (+x, -y) diagonal!)
    c45 = 0.70710678
    u = (x - y) * c45   # along eraser length (-9.2 white tip .. +9.2 blue back)
    v = (x + y) * c45   # across eraser width (-5.0 .. +5.0)

    # Rounded isometric capsule silhouette
    sd_body = sd_rrect(u, v, 0.0, 0.0, 9.6, 5.2, 2.2)
    sd_sh = sd_rrect(u - 0.4, v - 1.3, 0.0, 0.0, 9.6, 5.2, 2.2)
    paint(buf, (42, 36, 48), aa(sd_sh - 0.5, 0.24) * 0.78)
    paint(buf, (28, 28, 52), aa(sd_body - 0.95, 0.20))

    # White rubber tip (u < -2.4) vs periwinkle-blue paper sleeve (u >= -2.4)
    is_blue = smoothstep(-2.6, -2.2, u)
    # Top bright face vs bottom-right 3D side bevel (v > 1.8)
    side_bevel = smoothstep(1.4, 2.6, v)

    white_c = mix((255, 255, 255), (222, 228, 240), smoothstep(-4.5, 2.2, v))
    white_c = mix(white_c, (186, 192, 214), side_bevel * 0.85)

    blue_c = mix((106, 108, 255), (82, 84, 238), smoothstep(-4.5, 2.0, v))
    blue_c = mix(blue_c, (54, 54, 178), side_bevel * 0.92)
    # Subtle glossy sheen across top of sleeve
    glint = np.exp(-(((u - 2.2) / 3.8) ** 2 + ((v + 2.2) / 1.8) ** 2))
    blue_c = mix(blue_c, (158, 162, 255), np.clip(glint * 0.55, 0, 1))

    col = mix(white_c, blue_c, is_blue)
    # Crisp sleeve edge seam at u = -2.4
    seam = smoothstep(0.45, 0.0, np.abs(u + 2.4))
    col = mix(col, (48, 48, 138), seam * 0.65)
    paint(buf, col, aa(sd_body, 0.18))
    return downsample(buf)


# ---------------------------------------------------------------------------
# 10. BARRA LATERAL DEL MAPA (CmnS.bin:29:30:11:* y 12:*)
# ---------------------------------------------------------------------------

def _render_map_purple_eraser() -> np.ndarray:
    """Faithful 3D isometric PURPLE eraser with BOTH white rubber ends, strictly inside x=1..19.5, y=3.5..21.5."""
    W, H = 24, 24
    yy, xx = grid(W, H)
    buf = canvas(W, H)

    # Centered cleanly at (10.1, 12.6) so TR (x<=20), BL (y<=22), BR (x=16,y=16) never clip!
    c45 = 0.70710678
    dx = xx - 10.1
    dy = yy - 12.6
    u = (dx - dy) * c45   # length axis: -8.2 (bottom-left white end) .. +8.2 (top-right white tip)
    v = (dx + dy) * c45   # width axis: -4.4 (top-left) .. +4.4 (bottom-right)

    # Crisp isometric rectangular block with gently rounded rubber corners
    sd_body = sd_rrect(u, v, 0.0, 0.0, 8.2, 4.35, 1.35)
    # Clean offset drop shadow hugging bottom-right (stays strictly inside x<=20, y<=22!)
    sd_sh = sd_rrect(u - 0.15, v - 1.35, 0.0, 0.0, 8.0, 4.15, 1.35)
    paint(buf, (107, 90, 66), aa(sd_sh - 0.35, 0.24) * 0.78)
    # Crisp uniform dark outline (24, 24, 33) matching DS
    paint(buf, (24, 24, 33), aa(sd_body - 0.88, 0.18))

    # Material zones along length u:
    #   u < -3.0: bottom-left white rubber end
    #   -3.0 <= u <= +6.1: vibrant PURPLE paper sleeve
    #   u > +6.1: top-right white rubber tip peeking cleanly out of sleeve!
    in_sleeve = smoothstep(-3.2, -2.8, u) * smoothstep(6.3, 5.9, u)
    # 3D isometric side bevel along bottom-right edge (v > 1.55)
    side_bevel = smoothstep(1.35, 2.15, v)

    white_c = mix((255, 255, 255), (218, 224, 220), smoothstep(-3.8, 1.8, v))
    white_c = mix(white_c, (176, 180, 182), side_bevel * 0.90)

    # Exact DS purple palette: (132,82,255) top bright violet -> (99,49,247) mid -> (49,8,173) deep purple side!
    purp_c = mix((142, 92, 255), (104, 54, 248), smoothstep(-4.0, 1.6, v))
    purp_c = mix(purp_c, (52, 10, 178), side_bevel * 0.95)
    glint = np.exp(-(((u - 1.2) / 3.6) ** 2 + ((v + 1.8) / 1.5) ** 2))
    purp_c = mix(purp_c, (176, 136, 255), np.clip(glint * 0.50, 0, 1))

    col = mix(white_c, purp_c, in_sleeve)
    # Crisp dark-violet paper sleeve edge seams at BOTH ends (u = -3.0 and u = +6.1)!
    seam_l = smoothstep(0.42, 0.0, np.abs(u + 3.0))
    seam_r = smoothstep(0.42, 0.0, np.abs(u - 6.1))
    col = mix(col, (48, 12, 148), np.clip(seam_l + seam_r, 0, 1) * 0.72)

    paint(buf, col, aa(sd_body, 0.16))
    return downsample(buf)


def build_map_toolbar() -> dict[int, np.ndarray]:
    out: dict[int, np.ndarray] = {}

    # A) Parchment sidebar tile (32x32: d6d7608c851b9bdb) — tiled vertically with V-flip!
    yy, xx = grid(32, 32)
    buf = canvas(32, 32)
    # Parchment occupies x=0..29.5 with decorative right dark-brown border & triangular notch at y=16
    notch = sd_poly(xx, yy, [(26.8, 16.0), (31.5, 13.0), (31.5, 19.0)])
    sd_strip = np.maximum(xx - 29.6, -notch)
    # Warm cream parchment with subtle horizontal paper bands (symmetric top/bottom for seamless V-flip!)
    p_c = mix((236, 224, 174), (222, 206, 150), 0.5 + 0.5 * np.cos(yy * math.pi / 16.0))
    # Subtle right-edge tan shading + crisp dark brown right border line
    p_c = mix(p_c, (186, 156, 102), smoothstep(26.5, 29.0, xx))
    p_c = mix(p_c, (62, 40, 18), smoothstep(28.4, 29.2, xx))
    p_c = mix(p_c, (96, 62, 28), aa(notch - 0.85, 0.20) * (1.0 - aa(notch, 0.20)))
    paint(buf, p_c, aa(sd_strip, 0.20))
    out[0xd6d7608c851b9bdb] = downsample(buf)

    # B) Recessed brown tool well (32x32: 498d727bb7501ad5)
    buf = canvas(32, 32)
    sd_w = sd_rrect_box(xx, yy, 2.2, 3.0, 29.8, 28.6, 2.2)
    w_c = mix((168, 128, 72), (146, 106, 54), smoothstep(3.0, 28.5, yy))
    w_c = mix(w_c, (124, 86, 40), smoothstep(25.5, 28.6, yy))
    w_c = mix(w_c, (188, 148, 92), smoothstep(6.5, 3.0, yy) * 0.55)
    paint(buf, w_c, aa(sd_w, 0.22))
    out[0x498d727bb7501ad5] = downsample(buf)

    # C) Active yellow selection square (32x32, 4-way mirrored 16x16: 06c235518f8093fb)
    buf = canvas(32, 32)
    sd_y = sd_rrect_box(xx, yy, 1.4, 1.4, 30.6, 30.6, 3.2)
    y_c = mix((255, 232, 16), (255, 214, 0), smoothstep(2.0, 30.0, yy))
    y_c = mix(y_c, (242, 178, 0), smoothstep(-2.4, 0.0, sd_y) * 0.75)
    paint(buf, y_c, aa(sd_y, 0.22))
    out[0x06c235518f8093fb] = slice_hd(downsample(buf), 0, 0, 16, 16)

    # D) "Escribir" label (32x16: 145b11806b9eb1ab) & "Borrar" label (32x16: e8a5e9876044ecd6)
    def render_map_label(text: str, box):
        ly, lx = grid(32, 16)
        lbuf = canvas(32, 16)
        paint_outlined_label(lbuf, text, 32, 16, box, outline_px=1.08,
                             fill_top=(255, 255, 255), fill_bot=(238, 242, 246), outline_col=(0, 0, 0))
        return downsample(lbuf)

    out[0x145b11806b9eb1ab] = render_map_label("Escribir", (1.2, 4.6, 29.8, 12.8))
    out[0xe8a5e9876044ecd6] = render_map_label("Borrar", (1.4, 4.4, 29.8, 12.8))

    # E) Fountain Pen icon (24x24 -> 16x16 + 8x16 + 16x8): round yellow nib with ink slit + glossy red barrel + clean shadow!
    py, px = grid(24, 24)
    pbuf = canvas(24, 24)
    # Exact diagonal placement matching DS bbox (TL 1..15, TR 16..22 y=0..13, BL x=1..11 y=16..20)
    c45 = 0.70710678
    dx_p = px - 11.4
    dy_p = py - 11.4
    u = (dx_p - dy_p) * c45   # -10.8 (nib tip bottom-left) .. +11.6 (barrel butt top-right)
    v = (dx_p + dy_p) * c45   # perpendicular width

    # Round yellow-gold nib (oval/teardrop centered at u=-6.6, smoothly touching writing tip at u=-10.2!)
    nib_oval = sd_ellipse(u, v, -6.5, 0.0, 3.65, 3.25)
    nib_tip = sd_poly(u, v, [(-10.6, 0.0), (-7.8, -2.5), (-6.2, 0.0), (-7.8, 2.5)])
    sd_nib = np.minimum(nib_oval, nib_tip)

    # Plump tapered crimson-lacquer barrel (u in [-3.4, +11.2], widest ~3.45 in mid, gently tapered at both ends)
    sd_barrel = sd_ellipse(u, v, 3.8, 0.0, 7.6, 3.35)
    # Slightly blend collar neck smoothly into nib
    sd_collar = sd_rrect(u, v, -2.8, 0.0, 1.4, 2.45, 0.8)
    sd_pen = np.minimum.reduce([sd_barrel, sd_collar, sd_nib])

    # Clean offset shadow hugging bottom-right (shifted +1.4 along v, matching DS (107,90,66)!)
    sd_psh = np.minimum(sd_ellipse(u - 0.15, v - 1.45, 3.8, 0.0, 7.4, 3.15),
                        sd_ellipse(u - 0.15, v - 1.45, -6.5, 0.0, 3.45, 3.05))
    paint(pbuf, (107, 90, 66), aa(sd_psh - 0.35, 0.24) * 0.75)

    # Crisp dark charcoal outline (24, 24, 33)
    paint(pbuf, (24, 24, 33), aa(sd_pen - 0.92, 0.18))

    # Round yellow-gold nib fill (exact DS palette: (255,222,0) bright yellow -> (189,165,16) gold shadow)
    nib_c = mix((255, 228, 12), (189, 162, 16), smoothstep(-2.4, 2.6, v))
    nib_hi = np.exp(-(((u + 6.0) / 1.9) ** 2 + ((v + 1.35) / 1.1) ** 2))
    nib_c = mix(nib_c, (255, 255, 210), np.clip(nib_hi * 0.78, 0, 1))
    paint(pbuf, nib_c, aa(sd_nib, 0.16))

    # Crisp black ink slit from writing tip (-10.2, 0) to round breather hole (-6.0, 0)!
    d_slit = np.minimum(sd_seg(u, v, -10.3, 0.0, -6.0, 0.0) - 0.40, sd_circle(u, v, -5.8, 0.0, 0.95))
    paint(pbuf, (16, 14, 18), aa(d_slit, 0.16) * aa(sd_nib, 0.16))

    # Dark collar rim separating nib and crimson barrel
    paint(pbuf, (56, 16, 8), aa(np.minimum(sd_barrel, sd_collar) - 0.55, 0.18) * aa(sd_pen, 0.18))

    # Glossy crimson-lacquer barrel with glowing peach-white specular streak (exact DS colors!)
    bar_c = mix((204, 68, 16), (144, 38, 8), smoothstep(-2.4, 1.4, v))
    bar_c = mix(bar_c, (104, 16, 0), smoothstep(1.2, 3.1, v))
    # Elongated bright peach-white specular streak along upper-left flank
    b_hi = np.exp(-(((u - 3.6) / 4.8) ** 2 + ((v + 1.35) / 0.92) ** 2))
    bar_c = mix(bar_c, (255, 146, 78), np.clip(b_hi * 0.95, 0, 1))
    bar_c = mix(bar_c, (255, 248, 240), np.clip((b_hi - 0.52) * 1.9, 0, 1))
    paint(pbuf, bar_c, aa(np.minimum(sd_barrel, sd_collar), 0.16))

    hd_pen = downsample(pbuf)
    for h_tl, h_tr, h_bl in (
        (0xecdd1e04af77b0f7, 0xdfebf1eaeaabeecd, 0x059aad6411a6429a),
        (0x4551d1cf806b038f, 0x697a83e6f1c6a865, 0xc3f548081cf41ae7),
    ):
        out[h_tl] = slice_hd(hd_pen, 0, 0, 16, 16)
        out[h_tr] = slice_hd(hd_pen, 16, 0, 8, 16)
        out[h_bl] = slice_hd(hd_pen, 0, 16, 16, 8)

    # F) Purple Eraser icon on Map toolbar (both white ends, ZERO edge cuts!)
    hd_er = _render_map_purple_eraser()
    out[0xf0bad67da5ff9e6b] = slice_hd(hd_er, 0, 0, 16, 16)
    for h_tr, h_bl, h_br in (
        (0x82727144e8b96292, 0x2d02e925dae64f8a, 0xf13ca1d1e9ceb80e),
        (0x93d2dea49f39618e, 0x31431d4956e1d86f, 0x6076205ae7c1eba3),
    ):
        out[h_tr] = slice_hd(hd_er, 16, 0, 8, 16)
        out[h_bl] = slice_hd(hd_er, 0, 16, 16, 8)
        out[h_br] = slice_hd(hd_er, 16, 16, 8, 8)
    return out


# ---------------------------------------------------------------------------
# Alpha Safety & PAK Patching (Byte-for-byte preservation of untouched pieces)
# ---------------------------------------------------------------------------

def clamp_to_ds_reach(hd: np.ndarray, ds_rgba: np.ndarray) -> np.ndarray:
    """Ensure zero stray alpha outside ui2d.c's 1-DS-pixel neighbor reach & clean RGB=0 on alpha=0."""
    ds_op = ds_rgba[..., 3] > 0
    reach = nd.binary_dilation(ds_op, structure=np.ones((3, 3), bool))
    reach_4x = np.repeat(np.repeat(reach, 4, axis=0), 4, axis=1)
    q = hd.copy()
    q[~reach_4x] = 0
    q[q[..., 3] == 0] = 0
    return q


def build_inventory_extras() -> dict[int, np.ndarray]:
    """Screen-swap teal button (48x32 -> f9761c07afc7cc6a + 20443721cc808e37) on Inventory screen."""
    W, H = 48, 32
    yy, xx = grid(W, H)
    buf = canvas(W, H)
    sd_btn = sd_rrect_box(xx, yy, 1.3, 2.3, 41.8, 28.8, 3.6)
    sd_sh = sd_rrect_box(xx, yy, 2.5, 3.6, 43.2, 30.2, 3.8)
    paint(buf, (0, 0, 0), aa(sd_sh, 0.22))
    paint(buf, (0, 0, 0), aa(sd_btn, 0.20))

    sd_in = sd_rrect_box(xx, yy, 2.2, 3.2, 40.9, 27.9, 2.8)
    teal = mix((0, 194, 178), (0, 148, 116), smoothstep(3.2, 25.0, yy))
    teal = mix(teal, (0, 102, 70), smoothstep(24.5, 27.9, yy))
    teal = mix(teal, (36, 218, 198), smoothstep(6.2, 3.2, yy) * 0.55)
    paint(buf, teal, aa(sd_in, 0.20))

    # Central dual-DS screen icon (x=12..32, y=4.5..26.5) with dark rim + gold frame + white/grey panels
    sd_sc_out = sd_rrect_box(xx, yy, 12.0, 4.5, 32.0, 26.8, 0.8)
    sd_sc_gld = sd_rrect_box(xx, yy, 13.0, 5.4, 31.0, 25.9, 0.5)
    sd_top_p = sd_rrect_box(xx, yy, 14.6, 6.2, 29.4, 14.6, 0.4)
    sd_bot_p = sd_rrect_box(xx, yy, 14.6, 16.8, 29.4, 25.1, 0.4)
    paint(buf, (44, 62, 62), aa(sd_sc_out, 0.18))
    paint(buf, (255, 174, 8), aa(sd_sc_gld, 0.18))
    paint(buf, (232, 232, 236), aa(sd_top_p, 0.18))
    paint(buf, (255, 255, 255), aa(sd_bot_p, 0.18))

    # Crisp orange double-headed vertical arrow centered at x=22.0, y=15.7
    arr_pts = [
        (22.0, 7.6), (26.4, 12.2), (23.7, 12.2), (23.7, 19.2), (26.4, 19.2),
        (22.0, 23.8), (17.6, 19.2), (20.3, 19.2), (20.3, 12.2), (17.6, 12.2),
    ]
    d_ar = sd_poly(xx, yy, arr_pts)
    paint(buf, (176, 68, 8), aa(d_ar - 0.85, 0.18))
    paint(buf, mix((255, 118, 12), (236, 86, 0), smoothstep(8.0, 23.5, yy)), aa(d_ar, 0.16))

    hd = downsample(buf)
    return {
        0xf9761c07afc7cc6a: slice_hd(hd, 0, 0, 32, 32),
        0x20443721cc808e37: slice_hd(hd, 32, 0, 16, 32),
    }


# Piezas dejadas fuera con honestidad: la cuerda del silbato (10 sprites) queda mas rigida en SDF parametrico
# que el trazo asimetrico original (y rompe continuidad con los 7 tramos estirados 18:19:6:13..15).
# Las otras 24 piezas (Guardar, Inventario, Mapa, pluma, goma morada y rotulo Borrar) han sido rehechas y activadas.
FUERA: set[int] = {
    0xd3742d3fdebb3f4b, 0xf6d4d116c75455ac, 0x1fc8d46fe6ed69f4, 0x76be358a78329b69, 0x2790a77ee2bc699c,
    0x8569d458d969c040, 0xff2f6dd4d5ede6c7, 0x1c23c62b4ebd76bb, 0x523bff6b74091884, 0x7ac3be1a3a57ab70,
}


def build_all_pieces() -> dict[int, np.ndarray]:
    pieces: dict[int, np.ndarray] = {}
    for fn in (
        build_menu_button,
        build_hearts,
        build_rupee_and_digits,
        build_train_timer,
        build_back_button,
        build_train_lever,
        build_train_whistle,
        build_opened_menu,
        build_file_select,
        build_map_toolbar,
        build_inventory_extras,
    ):
        pieces.update(fn())
    return {h: a for h, a in pieces.items() if h not in FUERA}


def patch_ui2d_pak(in_pak: Path, out_pak: Path, replacements: dict[int, np.ndarray]) -> dict:
    with open(in_pak, "rb") as f:
        magic = f.read(4)
        if magic != b"UI2E":
            raise ValueError(f"Unexpected magic {magic!r} in {in_pak}")
        n, nt = struct.unpack("<II", f.read(8))
        entries = [struct.unpack("<QHHII", f.read(20)) for _ in range(n)]
        tiles_raw = f.read(nt * 12)
        blobs = []
        for h, w, hh, off, ln in entries:
            f.seek(off)
            blobs.append(f.read(ln))

    new_blobs = []
    replaced = 0
    for (h, w, hh, off, ln), raw in zip(entries, blobs):
        if h in replacements:
            hd = replacements[h]
            if hd.shape != (hh * 4, w * 4, 4):
                raise ValueError(f"Hash {h:016x}: expected {(hh*4, w*4, 4)}, got {hd.shape}")
            orig_im = np.array(Image.open(io.BytesIO(raw)).convert("RGBA"))
            ds_strip = orig_im[hh * 4 :]
            ds_rgba = ds_strip.reshape(hh, w, 4)
            hd_clean = clamp_to_ds_reach(hd, ds_rgba)
            combined = np.concatenate([hd_clean, ds_strip], axis=0)
            bio = io.BytesIO()
            Image.fromarray(combined, "RGBA").save(bio, "PNG", compress_level=6)
            new_blobs.append(bio.getvalue())
            replaced += 1
        else:
            new_blobs.append(raw)

    out_pak.parent.mkdir(parents=True, exist_ok=True)
    off = 12 + 20 * n + len(tiles_raw)
    with open(out_pak, "wb") as f:
        f.write(b"UI2E" + struct.pack("<II", n, nt))
        for (h, w, hh, _, _), b in zip(entries, new_blobs):
            f.write(struct.pack("<QHHII", h, w, hh, off, len(b)))
            off += len(b)
        f.write(tiles_raw)
        for b in new_blobs:
            f.write(b)

    untouched_ok = 0
    for (h, w, hh, _, _), b_old, b_new in zip(entries, blobs, new_blobs):
        if h not in replacements:
            assert b_old == b_new, f"Untouched piece {h:016x} changed!"
            untouched_ok += 1

    missing = [f"{h:016x}" for h in replacements if h not in {e[0] for e in entries}]
    return {
        "total": n,
        "replaced": replaced,
        "untouched_identical": untouched_ok,
        "missing": missing,
        "out_mb": out_pak.stat().st_size / (1024 * 1024),
    }


def main():
    in_dir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else DEFAULT_IN
    out_dir = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else DEFAULT_OUT
    out_dir.mkdir(parents=True, exist_ok=True)

    pieces = build_all_pieces()
    stats = patch_ui2d_pak(in_dir / "ui2d.pak", out_dir / "ui2d.pak", pieces)
    print(
        f"ui2d.pak -> {out_dir / 'ui2d.pak'} "
        f"({stats['replaced']} redibujadas, {stats['untouched_identical']} intactas byte a byte, "
        f"{stats['out_mb']:.1f} MB)"
    )
    if stats["missing"]:
        print(f"AVISO: {len(stats['missing'])} huellas no encontradas: {stats['missing'][:10]}")


if __name__ == "__main__":
    main()
