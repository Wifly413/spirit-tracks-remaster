"""personajes.py <carpeta textures> <salida>: texturas HD cel-shading para los personajes principales y el tren inicial.

Genera PNG reproducibles a 8x-16x (maximo 512 px por lado, multiplo entero del original de DS) conservando exactamente
el dibujo, proporciones, UVs, colores y alfa binario (o alfa suave en texturas DS fmt=6) de las texturas originales.

Grupos cubiertos:
  1. Link maquinista (Player/link/loco.nsbtx + Train/driver/deep_blue.nsbtx): ojos, cejas, bocas, gorra, uniforme, armas.
  2. Link tunica verde (Player/link/green.nsbtx + Train/driver/green.nsbtx).
  3. Zelda (Player/zelda/common.nsbtx + Npc/DMZ2.nsbtx).
  4. Alfonzo (Npc/SIRO.nsbtx), Niko (Npc/NICO.nsbtx) y aldeanos de la primera aldea (NCCA, NCCB, NCMB, NCWA).
  5. Tren inicial de madera (Train/*/wood.nsbtx).
"""
from __future__ import annotations

import math
import os
import sys
from multiprocessing import Pool
from pathlib import Path
from typing import Callable, Iterable, Sequence

import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy import ndimage as nd
from hilos import cuantos

# ============================================================================
# Utilidades geometricas, SDF, splines y acabado pictorico cel-shading
# ============================================================================

def smoothstep(a: float, b: float, v: np.ndarray) -> np.ndarray:
    t = np.clip((v - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def catmull_rom(pts: Sequence[tuple[float, float]], samples_per_seg: int = 24, closed: bool = False) -> np.ndarray:
    """Spline Catmull-Rom suave pasando por todos los puntos de control (en unidades DS)."""
    p = [np.asarray(pt, dtype=np.float64) for pt in pts]
    n = len(p)
    if n < 2:
        return np.asarray(p, dtype=np.float64)
    if n == 2:
        t = np.linspace(0.0, 1.0, samples_per_seg + 1)[:, None]
        return p[0] * (1.0 - t) + p[1] * t
    if closed:
        ext = [p[-1]] + p + [p[0], p[1]]
        segs = n
    else:
        ext = [2.0 * p[0] - p[1]] + p + [2.0 * p[-1] - p[-2]]
        segs = n - 1
    out = []
    for i in range(segs):
        p0, p1, p2, p3 = ext[i], ext[i + 1], ext[i + 2], ext[i + 3]
        ts = np.linspace(0.0, 1.0, samples_per_seg, endpoint=(not closed and i == segs - 1))
        t2 = ts * ts
        t3 = t2 * ts
        c = 0.5 * (
            (2.0 * p1)
            + (-p0 + p2) * ts[:, None]
            + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2[:, None]
            + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3[:, None]
        )
        out.append(c)
    return np.vstack(out)


def dist_polyline(xx: np.ndarray, yy: np.ndarray, poly: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Distancia minima y parametro normalizado t in [0,1] a una polilinea."""
    n = len(poly)
    d2_min = np.full(xx.shape, 1e18, dtype=np.float32)
    t_best = np.zeros(xx.shape, dtype=np.float32)
    segs = np.diff(poly, axis=0)
    seg_lens = np.hypot(segs[:, 0], segs[:, 1])
    cum = np.concatenate([[0.0], np.cumsum(seg_lens)])
    tot = max(float(cum[-1]), 1e-6)
    for i in range(n - 1):
        ax, ay = float(poly[i, 0]), float(poly[i, 1])
        bx, by = float(poly[i + 1, 0]), float(poly[i + 1, 1])
        dx, dy = bx - ax, by - ay
        l2 = dx * dx + dy * dy
        if l2 < 1e-10:
            continue
        proj = np.clip(((xx - ax) * dx + (yy - ay) * dy) / l2, 0.0, 1.0)
        px = ax + proj * dx
        py = ay + proj * dy
        d2 = (xx - px) ** 2 + (yy - py) ** 2
        m = d2 < d2_min
        d2_min = np.where(m, d2, d2_min)
        t_seg = (cum[i] + proj * seg_lens[i]) / tot
        t_best = np.where(m, t_seg, t_best)
    return np.sqrt(d2_min), t_best


def bleed_rgb(rgb: np.ndarray, opaque_mask: np.ndarray) -> np.ndarray:
    """Rellena pixeles transparentes con el color RGB del borde opaco mas cercano (sin halos)."""
    if opaque_mask.all() or not opaque_mask.any():
        return rgb
    _, idx = nd.distance_transform_edt(~opaque_mask, return_indices=True)
    return rgb[idx[0], idx[1]]


def soft_noise(h: int, w: int, sigma_y: float, sigma_x: float, seed: int, wrap: bool = False) -> np.ndarray:
    """Ruido suave de media 0 y desviacion ~1 para variacion pictorica sutil."""
    rng = np.random.default_rng(seed)
    gh, gw = max(8, h // 2), max(8, w // 2)
    r = rng.standard_normal((gh, gw)).astype(np.float32)
    mode = "wrap" if wrap else "reflect"
    r = nd.gaussian_filter(r, (max(0.5, sigma_y * 0.5), max(0.5, sigma_x * 0.5)), mode=mode)
    s = float(r.std())
    if s > 1e-6:
        r /= s
    im = Image.fromarray(r, mode="F").resize((w, h), Image.BILINEAR)
    return np.asarray(im, dtype=np.float32)


class Canvas:
    """Lienzo vectorial/SDF en coordenadas DS (0..w_ds, 0..h_ds) con sobremuestreo SSAA."""

    def __init__(self, w_ds: int, h_ds: int, scale: int = 8, ss: int = 2, bg=(0, 0, 0)):
        self.w_ds = w_ds
        self.h_ds = h_ds
        self.scale = scale
        self.ss = ss
        self.W = w_ds * scale * ss
        self.H = h_ds * scale * ss
        self.k = scale * ss
        self.rgb = np.empty((self.H, self.W, 3), dtype=np.float32)
        self.rgb[:] = np.asarray(bg, dtype=np.float32)
        self.alpha = np.full((self.H, self.W), 1.0, dtype=np.float32)
        yy, xx = np.mgrid[: self.H, : self.W]
        self.xx = (xx.astype(np.float32) + 0.5) / self.k
        self.yy = (yy.astype(np.float32) + 0.5) / self.k
        self.aa = 0.85 / self.k  # suavizado antialias de 1 subpixel

    def set_alpha_mask(self, mask: np.ndarray) -> None:
        self.alpha = np.clip(mask.astype(np.float32), 0.0, 1.0)

    def blend(self, mask: np.ndarray, col, opacity: float = 1.0) -> None:
        m = np.clip(mask.astype(np.float32) * opacity, 0.0, 1.0)[..., None]
        c = np.asarray(col, dtype=np.float32)
        if c.ndim == 1:
            c = c[None, None, :]
        self.rgb = self.rgb * (1.0 - m) + c * m

    def rect_mask(self, x0: float, y0: float, x1: float, y1: float, r: float = 0.0, aa: float | None = None) -> np.ndarray:
        a = self.aa if aa is None else aa
        cx, cy = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        hx, hy = 0.5 * (x1 - x0) - r, 0.5 * (y1 - y0) - r
        qx = np.abs(self.xx - cx) - max(0.0, hx)
        qy = np.abs(self.yy - cy) - max(0.0, hy)
        d = np.hypot(np.maximum(qx, 0.0), np.maximum(qy, 0.0)) + np.minimum(np.maximum(qx, qy), 0.0) - r
        return smoothstep(a, -a, d)

    def rect(self, x0: float, y0: float, x1: float, y1: float, col, r: float = 0.0, opacity: float = 1.0) -> None:
        self.blend(self.rect_mask(x0, y0, x1, y1, r), col, opacity)

    def ellipse_sdf(self, cx: float, cy: float, rx: float, ry: float, angle_deg: float = 0.0) -> np.ndarray:
        dx = self.xx - cx
        dy = self.yy - cy
        if angle_deg != 0.0:
            th = math.radians(angle_deg)
            ca, sa = math.cos(th), math.sin(th)
            dx, dy = dx * ca + dy * sa, -dx * sa + dy * ca
        nx, ny = dx / max(rx, 1e-5), dy / max(ry, 1e-5)
        r = np.hypot(nx, ny)
        return (r - 1.0) * min(rx, ry)

    def ellipse_mask(self, cx: float, cy: float, rx: float, ry: float, angle_deg: float = 0.0, aa: float | None = None) -> np.ndarray:
        a = self.aa if aa is None else aa
        return smoothstep(a, -a, self.ellipse_sdf(cx, cy, rx, ry, angle_deg))

    def ellipse(self, cx: float, cy: float, rx: float, ry: float, col, angle_deg: float = 0.0, opacity: float = 1.0) -> None:
        self.blend(self.ellipse_mask(cx, cy, rx, ry, angle_deg), col, opacity)

    def circle(self, cx: float, cy: float, r: float, col, opacity: float = 1.0) -> None:
        self.ellipse(cx, cy, r, r, col, 0.0, opacity)

    def poly_mask(self, pts: Sequence[tuple[float, float]], smooth_px: float = 0.0) -> np.ndarray:
        im = Image.new("L", (self.W, self.H), 0)
        ImageDraw.Draw(im).polygon([(x * self.k, y * self.k) for x, y in pts], fill=255)
        m = np.asarray(im, dtype=np.float32) / 255.0
        if smooth_px > 0.0:
            m = nd.gaussian_filter(m, smooth_px * self.k)
            m = smoothstep(0.42, 0.58, m)
        return m

    def spline_mask(self, pts: Sequence[tuple[float, float]], samples: int = 24, closed: bool = True) -> np.ndarray:
        cr = catmull_rom(pts, samples_per_seg=samples, closed=closed)
        return self.poly_mask([(float(x), float(y)) for x, y in cr])

    def spline_fill(self, pts: Sequence[tuple[float, float]], col, samples: int = 24, opacity: float = 1.0) -> None:
        self.blend(self.spline_mask(pts, samples=samples, closed=True), col, opacity)

    def stroke_mask(
        self,
        pts: Sequence[tuple[float, float]],
        width: float | Callable[[np.ndarray], np.ndarray],
        samples: int = 24,
        closed: bool = False,
        aa: float | None = None,
    ) -> np.ndarray:
        cr = catmull_rom(pts, samples_per_seg=samples, closed=closed)
        if closed:
            cr = np.vstack([cr, cr[0:1]])
        d, t = dist_polyline(self.xx, self.yy, cr)
        rad = width(t) * 0.5 if callable(width) else float(width) * 0.5
        a = self.aa if aa is None else aa
        return smoothstep(a, -a, d - rad)

    def stroke(
        self,
        pts: Sequence[tuple[float, float]],
        width: float | Callable[[np.ndarray], np.ndarray],
        col,
        samples: int = 24,
        closed: bool = False,
        opacity: float = 1.0,
        clip_mask: np.ndarray | None = None,
    ) -> None:
        m = self.stroke_mask(pts, width, samples=samples, closed=closed)
        if clip_mask is not None:
            m = m * clip_mask
        self.blend(m, col, opacity)

    def cel_button(self, cx: float, cy: float, r: float, base_col, rim_col, hi_col=(255, 255, 255)) -> None:
        """Boton redondo cel-shading nitido con reborde oscuro, sombreado y brillo superior."""
        self.circle(cx, cy, r + 0.35, rim_col)
        m = self.ellipse_mask(cx, cy, r, r)
        dx = (self.xx - cx) / max(r, 1e-5)
        dy = (self.yy - cy) / max(r, 1e-5)
        shade = np.clip((dx * 0.45 + dy * 0.65) * 0.5 + 0.35, 0.0, 1.0)
        b = np.asarray(base_col, dtype=np.float32)[None, None, :]
        sh = b * np.array([0.74, 0.75, 0.82], dtype=np.float32)[None, None, :]
        col = b * (1.0 - shade[..., None] * 0.55) + sh * (shade[..., None] * 0.55)
        self.blend(m, col)
        # Brillo superior izquierdo
        hi = self.ellipse_mask(cx - r * 0.30, cy - r * 0.30, r * 0.36, r * 0.26, angle_deg=-35.0) * m
        self.blend(hi, hi_col, 0.65)

    def add_fabric_grain(self, mask: np.ndarray, strength: float = 6.0, scale_u: float = 1.4, scale_v: float = 1.4, seed: int = 1) -> None:
        """Variacion pintada sutil de tela/pincelada sobre una zona."""
        n1 = soft_noise(self.H, self.W, scale_v * self.k * 0.35, scale_u * self.k * 0.35, seed)
        n2 = soft_noise(self.H, self.W, scale_v * self.k * 1.4, scale_u * self.k * 1.4, seed + 17)
        delta = (n1 * 0.55 + n2 * 0.45) * strength
        self.rgb = np.clip(self.rgb + (delta * mask)[..., None], 0.0, 255.0)

    def add_brush_variation(self, mask: np.ndarray, strength: float = 4.0, seed: int = 11) -> None:
        """Variacion pictorica muy suave para piel, pelo o superficies cel-shading."""
        n = soft_noise(self.H, self.W, 1.6 * self.k, 1.6 * self.k, seed)
        self.rgb = np.clip(self.rgb + (n * strength * mask)[..., None], 0.0, 255.0)

    def finalize(self, alpha_mode: str = "opaque", alpha_threshold: float = 0.5) -> Image.Image:
        """Reduce del lienzo SSAA a la resolucion final y aplica alfa binario/suave + sangrado RGB."""
        fw, fh = self.w_ds * self.scale, self.h_ds * self.scale
        if alpha_mode == "opaque":
            rgb_out = self.rgb.reshape(fh, self.ss, fw, self.ss, 3).mean(axis=(1, 3))
            a_out = np.full((fh, fw), 255.0, dtype=np.float32)
        elif alpha_mode == "binary":
            a_ds = self.alpha.reshape(fh, self.ss, fw, self.ss).mean(axis=(1, 3))
            opaque = a_ds >= alpha_threshold
            # Promedio ponderado por alfa dentro de cada bloque SSAA para evitar contaminar bordes con el fondo
            w = np.maximum(self.alpha, 1e-4)[..., None]
            num = (self.rgb * w).reshape(fh, self.ss, fw, self.ss, 3).sum(axis=(1, 3))
            den = w.reshape(fh, self.ss, fw, self.ss, 1).sum(axis=(1, 3))
            rgb_out = num / np.maximum(den, 1e-4)
            rgb_out = bleed_rgb(rgb_out, opaque)
            a_out = np.where(opaque, 255.0, 0.0).astype(np.float32)
        else:  # 'semi' (solo texturas DS fmt=6 con alfa semitransparente nativo)
            rgb_out = self.rgb.reshape(fh, self.ss, fw, self.ss, 3).mean(axis=(1, 3))
            a_out = np.clip(self.alpha.reshape(fh, self.ss, fw, self.ss).mean(axis=(1, 3)) * 255.0, 0.0, 255.0)
        rgba = np.clip(np.dstack([rgb_out, a_out]) + 0.5, 0.0, 255.0).astype(np.uint8)
        return Image.fromarray(rgba, mode="RGBA")


ORIG_DS_DIR = Path(os.environ.get("ST_ORIGINALES", "D:/STBuild/tex/orig"))


def _bilateral_rgb(img: np.ndarray, sigma_s: float, sigma_r: float, passes: int = 2) -> np.ndarray:
    """Filtro bilateral RGB que preserva bordes y alisa contornos cel-shading sin emborronar."""
    out = img.copy()
    rad = max(1, int(round(sigma_s * 1.8)))
    offsets = []
    for dy in range(-rad, rad + 1):
        for dx in range(-rad, rad + 1):
            d2 = dx * dx + dy * dy
            if d2 <= rad * rad:
                offsets.append((dy, dx, math.exp(-d2 / (2.0 * sigma_s * sigma_s))))
    inv_2sr2 = 1.0 / (2.0 * sigma_r * sigma_r)
    H, W = out.shape[:2]
    for _ in range(passes):
        p = np.pad(out, ((rad, rad), (rad, rad), (0, 0)), mode="edge")
        acc = np.zeros_like(out)
        wsum = np.zeros((H, W, 1), dtype=np.float32)
        for dy, dx, ws in offsets:
            nb = p[rad + dy : rad + dy + H, rad + dx : rad + dx + W]
            diff = nb - out
            c2 = diff[..., 0] ** 2 * 0.30 + diff[..., 1] ** 2 * 0.59 + diff[..., 2] ** 2 * 0.11
            w = (ws * np.exp(-c2 * inv_2sr2))[..., None]
            acc += nb * w
            wsum += w
        out = acc / np.maximum(wsum, 1e-6)
    return out


def _smooth_shock_cel(rgb: np.ndarray, scale: int, iters: int = 5, strength: float = 0.58) -> np.ndarray:
    """Realce de contornos cel-shading sin halos (acotado al rango local [min, max] de la entrada)."""
    cur = rgb.copy()
    rad_env = max(2, int(round(0.30 * scale)))
    yy, xx = np.ogrid[-rad_env : rad_env + 1, -rad_env : rad_env + 1]
    fp_env = (xx * xx + yy * yy) <= rad_env * rad_env
    lo_env = np.stack([nd.minimum_filter(cur[..., ch], footprint=fp_env) for ch in range(3)], axis=-1)
    hi_env = np.stack([nd.maximum_filter(cur[..., ch], footprint=fp_env) for ch in range(3)], axis=-1)

    rad = max(1, int(round(0.18 * scale)))
    yy, xx = np.ogrid[-rad : rad + 1, -rad : rad + 1]
    fp = (xx * xx + yy * yy) <= rad * rad
    sig_guide = max(0.9, 0.22 * scale)

    for _ in range(iters):
        gmag = np.zeros(cur.shape[:2], dtype=np.float32)
        smoothed = []
        for ch in range(3):
            cs = nd.gaussian_filter(cur[..., ch], sigma=sig_guide)
            smoothed.append(cs)
            gmag = np.maximum(gmag, np.hypot(nd.sobel(cs, axis=1), nd.sobel(cs, axis=0)))
        edge_w = np.clip((gmag - 10.0) / 38.0, 0.0, 1.0)[..., None] * strength
        dil = np.stack([nd.maximum_filter(cur[..., ch], footprint=fp) for ch in range(3)], axis=-1)
        ero = np.stack([nd.minimum_filter(cur[..., ch], footprint=fp) for ch in range(3)], axis=-1)
        tgt = np.empty_like(cur)
        for ch in range(3):
            cs = smoothed[ch]
            lap = nd.gaussian_filter(cs, sigma=sig_guide * 0.8) - cs
            t = 0.5 * (1.0 - np.tanh(lap / 1.6))
            tgt[..., ch] = ero[..., ch] * (1.0 - t) + dil[..., ch] * t
        cur = cur * (1.0 - edge_w) + tgt * edge_w
        cur = np.clip(cur, lo_env, hi_env)
    return cur


def refine_cel_hd(
    tex_dir: Path,
    huella: str,
    scale: int | None = None,
    alpha_mode: str = "opaque",
    shock_iters: int = 5,
    shock_strength: float = 0.58,
) -> Image.Image:
    """Lleva la textura 4x de <tex_dir> a 8x-16x (max 512 px) limpiando contornos sin halos y ajustando fidelidad DS."""
    b_im = Image.open(tex_dir / f"{huella}.png").convert("RGBA")
    b = np.asarray(b_im, dtype=np.float32)
    h_ds, w_ds = b.shape[0] // 4, b.shape[1] // 4
    if scale is None:
        scale = 16 if max(w_ds, h_ds) <= 16 else 8
    while max(w_ds * scale, h_ds * scale) > 512 and scale > 8:
        scale //= 2
    fh, fw = h_ds * scale, w_ds * scale

    o_path = ORIG_DS_DIR / f"{huella}.png"
    if o_path.exists():
        o = np.asarray(Image.open(o_path).convert("RGBA"), dtype=np.float32)
    else:
        o = b.reshape(h_ds, 4, w_ds, 4, 4).mean(axis=(1, 3))

    # 1) Sangrado RGB previo sobre la base 4x si tiene transparencia
    b_rgb = b[..., :3]
    if alpha_mode != "opaque":
        b_rgb = bleed_rgb(b_rgb, b[..., 3] > 127)

    # 2) Escalado suave bicubico 4x -> 8x/16x
    rgb_up = np.stack(
        [np.asarray(Image.fromarray(b_rgb[..., ch], mode="F").resize((fw, fh), Image.BICUBIC), dtype=np.float32) for ch in range(3)],
        axis=-1,
    )
    rgb_up = np.clip(rgb_up, 0.0, 255.0)

    # 3) Correccion de baja frecuencia previa para igualar el color medio por texel al original DS
    o_rgb_bled = bleed_rgb(o[..., :3], o[..., 3] > 127) if alpha_mode != "opaque" else o[..., :3]
    vp = np.pad(o_rgb_bled, ((1, 1), (1, 1), (0, 0)), mode="edge")
    nb_stack = np.stack([vp[1 + dy : 1 + dy + h_ds, 1 + dx : 1 + dx + w_ds] for dy in (-1, 0, 1) for dx in (-1, 0, 1)], axis=0)
    nb_lo = np.stack([np.asarray(Image.fromarray(nb_stack.min(0)[..., ch], mode="F").resize((fw, fh), Image.BILINEAR)) for ch in range(3)], axis=-1) - 6.0
    nb_hi = np.stack([np.asarray(Image.fromarray(nb_stack.max(0)[..., ch], mode="F").resize((fw, fh), Image.BILINEAR)) for ch in range(3)], axis=-1) + 6.0

    cur_ds = rgb_up.reshape(h_ds, scale, w_ds, scale, 3).mean(axis=(1, 3))
    err_up = np.stack(
        [np.asarray(Image.fromarray((o_rgb_bled - cur_ds)[..., ch].astype(np.float32), mode="F").resize((fw, fh), Image.BICUBIC), dtype=np.float32) for ch in range(3)],
        axis=-1,
    )
    rgb_al = np.clip(rgb_up + err_up * 0.55, np.maximum(0.0, nb_lo), np.minimum(255.0, nb_hi))

    # 4) Pulido bilateral que limpia manchas del 4x y suaviza la curvatura de bordes
    rgb_sm = _bilateral_rgb(rgb_al, sigma_s=max(1.2, 0.22 * scale), sigma_r=16.0, passes=2)

    # 5) Realce cel-shading de contornos sin halos
    rgb_hd = _smooth_shock_cel(rgb_sm, scale=scale, iters=shock_iters, strength=shock_strength)

    # 6) Ajuste final de baja frecuencia solo en interiores planos (sin re-emborronar bordes nitidos)
    g_edge = np.zeros((fh, fw), dtype=np.float32)
    for ch in range(3):
        g_edge = np.maximum(g_edge, np.hypot(nd.sobel(rgb_hd[..., ch], axis=1), nd.sobel(rgb_hd[..., ch], axis=0)))
    flat_mask = (1.0 - np.clip((g_edge - 12.0) / 36.0, 0.0, 1.0))[..., None]
    cur_ds2 = rgb_hd.reshape(h_ds, scale, w_ds, scale, 3).mean(axis=(1, 3))
    err_up2 = np.stack(
        [np.asarray(Image.fromarray((o_rgb_bled - cur_ds2)[..., ch].astype(np.float32), mode="F").resize((fw, fh), Image.BICUBIC), dtype=np.float32) for ch in range(3)],
        axis=-1,
    )
    rgb_hd = np.clip(rgb_hd + err_up2 * 0.45 * flat_mask, np.maximum(0.0, nb_lo), np.minimum(255.0, nb_hi))

    # 7) Alfa (opaco, binario con curva suavizada + sangrado RGB, o suave nativo fmt=6)
    if alpha_mode == "opaque":
        a_hd = np.full((fh, fw), 255.0, dtype=np.float32)
    elif alpha_mode == "binary":
        a_up = np.asarray(Image.fromarray(b[..., 3], mode="F").resize((fw, fh), Image.BICUBIC), dtype=np.float32)
        a_sm = nd.gaussian_filter(a_up, sigma=max(1.2, 0.26 * scale))
        opaque = a_sm >= 127.5
        a_hd = np.where(opaque, 255.0, 0.0).astype(np.float32)
        rgb_hd = bleed_rgb(rgb_hd, opaque)
    else:  # 'semi' (fmt=6 como light)
        a_up = np.asarray(Image.fromarray(b[..., 3], mode="F").resize((fw, fh), Image.BICUBIC), dtype=np.float32)
        for _ in range(2):
            cur_a = a_up.reshape(h_ds, scale, w_ds, scale).mean(axis=(1, 3))
            err_a = np.asarray(Image.fromarray((o[..., 3] - cur_a).astype(np.float32), mode="F").resize((fw, fh), Image.BICUBIC), dtype=np.float32)
            a_up = np.clip(a_up + err_a * 0.80, 0.0, 255.0)
        a_hd = a_up
        if (o[..., :3][o[..., 3] > 0] > 245).all():
            rgb_hd[:] = 255.0

    rgba = np.clip(np.dstack([rgb_hd, a_hd]) + 0.5, 0, 255).astype(np.uint8)
    return Image.fromarray(rgba, mode="RGBA")


def refine_from_base(tex_dir: Path, huella: str, w_ds: int, h_ds: int, scale: int, alpha_mode: str = "opaque", grain: float = 3.5, seed: int = 1) -> Canvas:
    """Carga la textura base 4x, la lleva a resolucion 8x con contorno cel-shading nitido y variacion pictorica."""
    c = Canvas(w_ds, h_ds, scale=scale, ss=2)
    p = tex_dir / f"{huella}.png"
    im = Image.open(p).convert("RGBA")
    arr = np.asarray(im, dtype=np.float32)
    # Sangrar antes de escalar si tiene transparencia
    if alpha_mode != "opaque":
        m0 = arr[..., 3] > 127
        arr[..., :3] = bleed_rgb(arr[..., :3], m0)
    rgb_im = Image.fromarray(np.clip(arr[..., :3], 0, 255).astype(np.uint8), mode="RGB")
    up = np.asarray(rgb_im.resize((c.W, c.H), Image.LANCZOS), dtype=np.float32)
    # Realce limpio de contornos cel-shading (sin halos): unsharp dirigido a bordes
    blur = np.stack([nd.gaussian_filter(up[..., ch], sigma=c.k * 0.22) for ch in range(3)], axis=-1)
    diff = up - blur
    sharp = np.clip(up + diff * 0.65, 0.0, 255.0)
    # Suavizado ligero en zonas planas para quitar ruido residual
    lum_grad = np.hypot(nd.sobel(up.mean(-1), axis=1), nd.sobel(up.mean(-1), axis=0))
    edge_w = smoothstep(8.0, 32.0, lum_grad)[..., None]
    flat = np.stack([nd.gaussian_filter(up[..., ch], sigma=c.k * 0.14) for ch in range(3)], axis=-1)
    c.rgb = flat * (1.0 - edge_w) + sharp * edge_w
    if grain > 0.0:
        c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=grain, seed=seed)
    if alpha_mode == "binary":
        a_im = Image.fromarray(arr[..., 3].astype(np.uint8), mode="L").resize((c.W, c.H), Image.BICUBIC)
        a_f = nd.gaussian_filter(np.asarray(a_im, dtype=np.float32) / 255.0, sigma=c.k * 0.18)
        c.set_alpha_mask(a_f)
    elif alpha_mode == "semi":
        a_im = Image.fromarray(arr[..., 3].astype(np.uint8), mode="L").resize((c.W, c.H), Image.BICUBIC)
        c.set_alpha_mask(np.asarray(a_im, dtype=np.float32) / 255.0)
    return c


# ============================================================================
# GRUPO 1 y 2: LINK MAQUINISTA (loco) Y LINK TUNICA VERDE (green)
# ============================================================================

LINK_SKIN = (255, 214, 156)
LINK_SKIN_SH = (232, 178, 122)
LINK_SKIN_EAR = (242, 156, 126)
LINK_SKIN_HI = (255, 238, 192)
LINK_HAIR = (255, 239, 16)
LINK_HAIR_SH = (224, 196, 18)
LINK_HAIR_HI = (255, 250, 118)
LINK_BOOT = (138, 72, 10)
LINK_BOOT_DK = (96, 46, 6)
LINK_BOOT_HI = (172, 98, 22)
LINK_BOOT_SOLE = (176, 142, 48)


def _link_eye_outer_and_inner(c: Canvas, wide: bool = False, half: bool = False) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Silueta exterior, esclerotica (sin contorno negro abajo, fiel a Toon Link) y mascara de pestana superior."""
    if not wide:
        # Contorno exterior compartido por eye.0, 1, 2, 8 (bbox DS: x=3..28, y=7..29)
        outer_pts = [
            (3.1, 19.5), (3.8, 14.2), (7.6, 9.6), (14.6, 7.1),
            (21.4, 9.2), (25.4, 14.0), (27.4, 21.0), (26.6, 24.6),
            (22.4, 27.9), (15.2, 28.8), (8.6, 26.8), (4.4, 22.8),
        ]
        # Esclerotica: abre hasta el borde inferior (sin linea negra debajo) y sube bajo la pestana gruesa
        sclera_pts = [
            (4.8, 20.4), (6.5, 14.8), (10.2, 11.4), (14.8, 10.3),
            (19.6, 11.3), (23.0, 14.8), (25.2, 20.6), (25.8, 25.0),
            (22.4, 28.6), (15.2, 29.4), (8.2, 27.6), (4.0, 23.2),
        ]
    else:
        # Ojo abierto sorprendido / mareado (eye.6, eye.7: bbox DS x=3..28, y=6..29)
        outer_pts = [
            (3.2, 18.2), (4.2, 12.2), (8.4, 7.8), (15.0, 6.0),
            (21.6, 7.8), (25.6, 12.4), (27.2, 18.8), (25.8, 24.4),
            (21.6, 28.0), (15.0, 28.8), (8.4, 27.2), (4.4, 23.2),
        ]
        sclera_pts = [
            (5.2, 19.0), (6.4, 13.6), (10.2, 10.2), (15.0, 9.2),
            (19.8, 10.2), (23.4, 13.6), (25.0, 19.2), (24.8, 25.0),
            (21.6, 28.6), (15.0, 29.4), (8.2, 27.8), (4.2, 23.6),
        ]

    outer = c.spline_mask(outer_pts, samples=32, closed=True)
    sclera = c.spline_mask(sclera_pts, samples=32, closed=True) * outer
    if half:
        # Parpado superior bajado a y~16..18 (eye.3), conservando la parte inferior exacta
        lid_outer = smoothstep(-c.aa, c.aa, c.yy - (16.1 + 0.024 * (c.xx - 13.5) ** 2))
        lid_inner = smoothstep(-c.aa, c.aa, c.yy - (18.8 + 0.024 * (c.xx - 13.5) ** 2))
        outer = outer * lid_outer
        sclera = sclera * lid_inner
    lash = np.clip(outer - sclera, 0.0, 1.0)
    return outer, sclera, lash


def paint_link_eye(variant: int) -> Image.Image:
    """Dibuja las 9 expresiones de ojos de Link (Link_eye.0..8) a 256x256 (8x)."""
    c = Canvas(32, 32, scale=8, ss=2, bg=(0, 0, 0))

    if variant == 4:
        # Ojo cerrado parpadeo/feliz hacia abajo (fmt=6 alfa suave, negro puro)
        pts = [(3.4, 21.0), (7.5, 25.0), (13.0, 27.2), (19.5, 27.2), (26.4, 25.4)]
        m = c.stroke_mask(pts, lambda t: 1.5 + 1.5 * np.sin(np.pi * t) ** 0.75, samples=36)
        c.rgb[:] = (10.0, 10.0, 10.0)
        c.set_alpha_mask(m)
        return c.finalize("semi")

    if variant == 5:
        # Ojo cerrado arco hacia arriba (fmt=6 alfa suave, negro puro)
        pts = [(2.8, 21.5), (7.2, 19.2), (14.2, 18.6), (21.5, 19.8), (27.6, 23.6)]
        m = c.stroke_mask(pts, lambda t: 1.4 + 1.6 * np.sin(np.pi * t) ** 0.7, samples=36)
        c.rgb[:] = (10.0, 10.0, 10.0)
        c.set_alpha_mask(m)
        return c.finalize("semi")

    wide = variant in (6, 7)
    half = variant == 3
    outer, sclera, lash = _link_eye_outer_and_inner(c, wide=wide, half=half)

    # Esclerotica blanca limpia con sombreado cel gris suave arriba/abajo (sin contorno negro abajo!)
    c.rgb[:] = (8.0, 10.0, 8.0)
    top_sh = smoothstep(14.0, 9.8, c.yy) * 0.22
    bot_sh = smoothstep(24.2, 28.6, c.yy) * 0.24
    side_sh = smoothstep(9.8, 13.4, np.abs(c.xx - 15.2)) * 0.16
    sh = np.clip(top_sh + bot_sh + side_sh, 0.0, 0.36)
    sc_col = np.array([255.0, 255.0, 255.0], dtype=np.float32) * (1.0 - sh[..., None]) + np.array([182.0, 186.0, 182.0], dtype=np.float32) * sh[..., None]
    c.blend(sclera, sc_col)

    if variant == 7:
        # Espiral mareada nitida (Link_eye.7)
        th = np.linspace(0.35, 4.15 * np.pi, 180)
        r = 0.7 + 7.4 * (th / (4.15 * np.pi)) ** 0.92
        sx = 15.2 + r * np.cos(th + 0.4) * 1.04
        sy = 18.6 + r * np.sin(th + 0.4) * 0.94
        pts = list(zip(sx.tolist(), sy.tolist()))
        sp = c.stroke_mask(pts, lambda t: 1.35 + 0.55 * t, samples=4) * sclera
        c.blend(sp, (32, 42, 26))
        c.blend(sp * smoothstep(22.0, 12.0, c.yy), (58, 70, 48), 0.45)
    else:
        # Iris / pupila de Link (altos y ovalados como en Wind Waker / Spirit Tracks, tocando el borde inferior)
        if variant == 0:
            ix, iy, rx, ry = 15.1, 19.8, 5.5, 10.6
        elif variant == 1:
            ix, iy, rx, ry = 11.4, 19.8, 5.5, 10.6
        elif variant == 2:
            ix, iy, rx, ry = 18.4, 19.8, 5.5, 10.6
        elif variant == 3:
            ix, iy, rx, ry = 15.0, 23.4, 5.6, 8.2
        elif variant == 6:
            ix, iy, rx, ry = 15.0, 18.2, 4.7, 5.3
        else:  # variant == 8 (mirando arriba)
            ix, iy, rx, ry = 15.0, 16.4, 5.6, 8.0

        # Sombra gris suave junto al borde del iris (fiel a DS)
        iris_halo = c.ellipse_mask(ix, iy, rx + 0.9, ry + 0.7) * sclera
        c.blend(iris_halo, (176, 178, 174), 0.55)

        iris = c.ellipse_mask(ix, iy, rx, ry) * sclera
        t_y = np.clip((c.yy - (iy - ry)) / max(2.0 * ry, 1.0), 0.0, 1.0)
        oliva_hi = np.array([82.0, 96.0, 64.0], dtype=np.float32)
        oliva_mid = np.array([36.0, 46.0, 28.0], dtype=np.float32)
        oliva_dk = np.array([14.0, 22.0, 14.0], dtype=np.float32)
        g1 = smoothstep(0.06, 0.46, t_y)[..., None]
        g2 = smoothstep(0.40, 0.74, t_y)[..., None]
        iris_col = oliva_hi * (1.0 - g1) + oliva_mid * g1
        iris_col = iris_col * (1.0 - g2) + oliva_dk * g2
        d_edge = c.ellipse_sdf(ix, iy, rx, ry)
        rim = smoothstep(-1.0, -0.1, d_edge)[..., None]
        iris_col = iris_col * (1.0 - rim * 0.45) + np.array([8.0, 14.0, 8.0], dtype=np.float32) * (rim * 0.45)
        c.blend(iris, iris_col)

        # Brillo superior sutil y nitido en el iris
        hi_r = 1.25 if variant != 6 else 0.95
        glint = c.ellipse_mask(ix - rx * 0.18, iy - ry * 0.44, hi_r * 1.2, hi_r * 0.75, angle_deg=-12.0) * iris
        c.blend(glint, (128, 144, 102), 0.48)

    # Pestana negra gruesa SOLO en arco superior y lados
    c.blend(lash, (6, 8, 6))
    c.set_alpha_mask(outer)
    return c.finalize("binary")


def paint_link_mayu(side: str, variant: int) -> Image.Image:
    """Dibuja las cejas de Link (Link_mayuL.0..3, Link_mayuR.0..3) a 256x256 (16x) con trazos angulares Wind Waker."""
    c = Canvas(16, 16, scale=16, ss=2, bg=LINK_SKIN)

    # Poligonos spline exactos para las cejas (forma de cuña expresiva de Toon Link)
    if side == "L":
        hair_pts = [(-2, -2), (14.5, -2), (14.5, 2.5), (11.5, 6.5), (7.5, 10.2), (3.0, 12.2), (-2, 12.8)]
        shadow_pts = [(15.2, 2.2), (12.2, 6.9), (8.0, 10.9), (3.4, 12.8), (-1.5, 13.3)]
        brow_polys = {
            0: [(3.0, 12.0), (5.5, 9.2), (9.5, 6.4), (13.8, 5.1), (14.5, 8.6), (9.8, 9.2), (5.8, 10.8)],
            1: [(3.4, 13.6), (5.4, 10.2), (7.8, 5.8), (11.2, 3.3), (13.8, 3.8), (13.6, 5.5), (10.6, 6.6), (7.6, 10.4), (5.0, 13.4)],
            2: [(2.4, 2.0), (3.6, 3.8), (7.6, 4.2), (11.6, 5.6), (14.2, 8.0), (14.2, 10.6), (11.8, 9.4), (8.5, 6.6), (4.5, 5.2), (2.2, 4.4)],
            3: [(6.4, 2.6), (9.2, 1.5), (12.2, 2.1), (14.4, 4.6), (13.6, 6.4), (11.6, 4.4), (9.2, 3.4), (6.6, 3.4)],
        }
    else:
        hair_pts = [(18, -2), (-2, -2), (-2, 11.6), (4.5, 11.2), (9.5, 11.0), (13.2, 8.2), (16.5, 5.0), (18, 4.0)]
        shadow_pts = [(-1.5, 12.1), (4.5, 11.8), (9.8, 11.5), (13.8, 8.8), (17.0, 5.8)]
        # Espejo horizontal exacto (x -> 16 - x) para perfecta simetria facial en el modelo 3D
        brow_polys = {
            0: [(13.0, 12.0), (10.5, 9.2), (6.5, 6.4), (2.2, 5.1), (1.5, 8.6), (6.2, 9.2), (10.2, 10.8)],
            1: [(12.6, 13.6), (10.6, 10.2), (8.2, 5.8), (4.8, 3.3), (2.2, 3.8), (2.4, 5.5), (5.4, 6.6), (8.4, 10.4), (11.0, 13.4)],
            2: [(13.6, 2.0), (12.4, 3.8), (8.4, 4.2), (4.4, 5.6), (1.8, 8.0), (1.8, 10.6), (4.2, 9.4), (7.5, 6.6), (11.5, 5.2), (13.8, 4.4)],
            3: [(9.6, 2.6), (6.8, 1.5), (3.8, 2.1), (1.6, 4.6), (2.4, 6.4), (4.4, 4.4), (6.8, 3.4), (9.4, 3.4)],
        }

    # Sombra suave del flequillo sobre la piel
    c.stroke(shadow_pts, 1.5, LINK_SKIN_SH, samples=28, opacity=0.65)
    hair_m = c.spline_mask(hair_pts, samples=28, closed=True)
    g = smoothstep(1.0, 12.0, c.yy)[..., None]
    hair_col = np.asarray(LINK_HAIR, np.float32) * (1.0 - g * 0.10) + np.asarray(LINK_HAIR_SH, np.float32) * (g * 0.10)
    c.blend(hair_m, hair_col)
    hi_m = hair_m * smoothstep(5.5, 0.5, c.yy)
    c.blend(hi_m, LINK_HAIR_HI, 0.18)

    if side == "L":
        c.stroke([(1.2, 2.2), (1.0, 6.0)], 1.2, LINK_HAIR_SH, opacity=0.45)
    else:
        c.stroke([(15.0, 5.2), (10.5, 11.2), (15.5, 11.2)], 1.4, LINK_HAIR, opacity=0.85)
        c.stroke([(14.8, 10.6), (11.8, 13.0), (8.8, 13.4)], 1.1, LINK_SKIN_SH, opacity=0.55)

    # Ceja angular Wind Waker con suave sombra calida inferior
    poly = brow_polys[variant]
    c.spline_fill([(x, y + 0.5) for x, y in poly], (148, 124, 42), samples=20, opacity=0.35)
    c.spline_fill(poly, (10, 10, 8), samples=24)
    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=2.2, seed=20 + variant)
    return c.finalize("opaque")


def paint_link_mouth(variant: int) -> Image.Image:
    """Dibuja las 6 expresiones de boca de Link (Link_mouth.0..5) a 256x256 (8x). Borde x=32 es eje de simetria."""
    c = Canvas(32, 32, scale=8, ss=2, bg=LINK_SKIN)

    # Sombra bajo la nariz en esquina superior derecha (identica en todas las bocas para que no baile)
    nose_sh = c.ellipse_mask(31.5, 3.8, 6.2, 3.8)
    c.blend(nose_sh, LINK_SKIN_SH, 0.65)
    nose_core = c.ellipse_mask(31.8, 4.4, 3.8, 1.9)
    c.blend(nose_core, (206, 138, 106), 0.72)

    lip_col = (74, 41, 24)
    lip_soft = (165, 120, 84)
    mouth_dk = (168, 46, 54)
    tongue_col = (244, 78, 102)
    tongue_hi = (255, 122, 144)
    teeth_col = (246, 246, 250)

    if variant == 0:
        # Sonrisa neutra cerrada en onda (entra horizontal en x=32)
        pts = [(6.5, 14.5), (7.5, 17.6), (11.5, 17.5), (16.5, 15.5), (21.5, 14.2), (26.5, 15.4), (33.0, 15.6)]
        c.stroke([(x, y + 1.5) for x, y in pts], 2.0, LINK_SKIN_HI, samples=32, opacity=0.75)
        c.stroke(pts, lambda t: 1.1 + 0.55 * np.sin(np.pi * np.clip(t * 1.1, 0, 1)), lip_col, samples=32)
        c.stroke([(x, y - 0.8) for x, y in pts[2:]], 1.1, lip_soft, samples=24, opacity=0.35)

    elif variant == 1:
        # Boca abierta feliz con dientes superiores y lengua (simetrica en x=32)
        cav_pts = [(8.5, 16.5), (10.5, 12.8), (18.5, 11.2), (34.0, 11.0), (34.0, 22.0), (20.0, 21.8), (11.8, 20.4)]
        cav = c.spline_mask(cav_pts, samples=32, closed=True)
        # Sombra y brillo de labios alrededor
        c.stroke([(8.5, 16.5), (11.2, 21.2), (20.0, 23.0), (33.0, 23.0)], 2.2, LINK_SKIN_HI, opacity=0.7)
        c.stroke([(8.5, 16.5), (11.2, 12.0), (19.0, 10.6), (33.0, 10.5)], 1.6, lip_soft, opacity=0.75)
        c.blend(cav, mouth_dk)
        # Lengua curvada en la mitad inferior
        tong = c.ellipse_mask(26.5, 20.5, 13.5, 4.8) * cav
        c.blend(tong, tongue_col)
        tong_h = c.ellipse_mask(27.5, 19.6, 10.0, 2.2) * tong
        c.blend(tong_h, tongue_hi, 0.45)
        # Dientes superiores
        teeth = smoothstep(14.5, 13.6, c.yy) * cav
        c.blend(teeth, teeth_col)
        c.blend(smoothstep(12.2, 11.0, c.yy) * teeth, (215, 215, 220), 0.5)
        # Sombra sutil bajo labio inferior
        c.stroke([(24.0, 27.6), (33.0, 27.6)], 1.4, LINK_SKIN_SH, opacity=0.55)

    elif variant == 2:
        # Gran sonrisa/risa abierta (mas ancha y profunda)
        cav_pts = [(5.2, 12.2), (10.0, 13.2), (18.5, 12.0), (34.0, 11.8), (34.0, 24.4), (22.5, 23.8), (14.5, 21.2), (9.5, 16.5)]
        cav = c.spline_mask(cav_pts, samples=32, closed=True)
        c.stroke([(9.5, 17.5), (14.8, 22.5), (23.0, 25.2), (33.0, 25.5)], 2.4, LINK_SKIN_HI, opacity=0.75)
        c.stroke([(5.0, 12.0), (10.5, 13.0), (19.0, 11.6), (33.0, 11.4)], 1.5, lip_soft, opacity=0.8)
        c.blend(cav, mouth_dk)
        tong = c.ellipse_mask(27.5, 21.2, 14.5, 6.2) * cav
        c.blend(tong, tongue_col)
        c.blend(c.ellipse_mask(28.5, 20.5, 10.5, 3.2) * tong, tongue_hi, 0.55)
        teeth = smoothstep(14.6, 13.7, c.yy) * cav
        c.blend(teeth, teeth_col)

    elif variant == 3:
        # Dientes apretados (tension / esfuerzo)
        cav_pts = [(8.4, 17.5), (10.2, 13.2), (14.5, 11.4), (34.0, 11.4), (34.0, 17.6), (14.0, 17.6)]
        cav = c.spline_mask(cav_pts, samples=28, closed=True)
        c.stroke([(8.2, 18.2), (15.0, 18.5), (33.0, 18.4)], 2.0, LINK_SKIN_HI, opacity=0.7)
        c.blend(cav, (238, 238, 242))
        # Borde marron de la boca alrededor de los dientes
        border = c.stroke_mask([(8.4, 17.5), (10.2, 13.2), (14.5, 11.4), (33.0, 11.4)], 1.5, samples=28)
        c.blend(border, lip_soft, 0.85)
        c.stroke([(8.4, 17.5), (14.0, 17.6), (33.0, 17.6)], 1.1, lip_soft, opacity=0.75)
        # Lineas verticales entre dientes
        for tx in (15.5, 24.0):
            c.stroke([(tx, 11.8), (tx, 17.2)], 1.2, (165, 142, 122), clip_mask=cav)
        c.stroke([(23.0, 22.4), (33.0, 22.0)], 1.4, LINK_SKIN_SH, opacity=0.6)

    elif variant == 4:
        # Sonrisa abierta amplia mostrando dientes
        cav_pts = [(4.8, 11.5), (11.5, 13.2), (20.5, 12.6), (34.0, 12.6), (34.0, 19.6), (21.5, 19.4), (12.5, 16.8)]
        cav = c.spline_mask(cav_pts, samples=32, closed=True)
        c.stroke([(12.0, 17.8), (21.5, 20.5), (33.0, 20.6)], 2.0, LINK_SKIN_HI, opacity=0.75)
        c.stroke([(4.8, 11.5), (11.8, 13.0), (21.0, 12.4), (33.0, 12.4)], 1.3, lip_soft, opacity=0.8)
        c.blend(cav, mouth_dk)
        tong = c.ellipse_mask(27.0, 18.8, 11.0, 2.8) * cav
        c.blend(tong, tongue_col)
        teeth = smoothstep(14.8, 14.0, c.yy) * cav
        c.blend(teeth, teeth_col)

    else:  # variant == 5
        # Mueca / boca cerrada curvada hacia arriba en comisura
        pts = [(9.2, 9.0), (7.5, 12.6), (10.5, 15.2), (18.5, 16.2), (33.0, 16.2)]
        c.stroke([(x, y + 1.6) for x, y in pts[1:]], 2.2, LINK_SKIN_HI, samples=28, opacity=0.75)
        c.stroke(pts, lambda t: 1.0 + 0.9 * np.exp(-((t - 0.18) / 0.16) ** 2), lip_col, samples=32)

    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.8, seed=30 + variant)
    return c.finalize("opaque")


def _paint_link_common_regions(c: Canvas, is_loco: bool) -> None:
    """Pinta las regiones compartidas por mainL (loco) y main (green): oreja, patilla, flequillo y botas."""
    # 1) Cuadrante superior izquierdo (0..26, 0..26): oreja y patilla
    ear_outer = [(18.5, 4.8), (11.5, 4.8), (5.5, 5.6), (2.4, 8.2), (2.2, 12.4), (5.0, 15.6)]
    ear_inner = [(10.5, 6.2), (10.2, 9.6), (7.6, 11.0), (4.6, 10.6)]
    c.stroke(ear_outer, lambda t: 1.1 + 1.0 * np.sin(np.pi * t), LINK_SKIN_EAR, samples=32)
    c.stroke(ear_inner, lambda t: 1.1 + 0.6 * np.sin(np.pi * t), LINK_SKIN_EAR, samples=24)

    # Triangulo de patilla rubia (8,24) -> (24,8) -> (24,24)
    sh_tri = [(6.5, 24.5), (24.5, 6.8), (24.5, 24.5)]
    c.blend(c.poly_mask(sh_tri), LINK_SKIN_SH, 0.55)
    hair_tri = [(8.4, 24.5), (24.2, 8.4), (24.2, 24.5)]
    ht = c.poly_mask(hair_tri)
    hg = smoothstep(9.0, 24.5, c.yy)[..., None]
    c.blend(ht, np.asarray(LINK_HAIR_SH, np.float32) * (1.0 - hg * 0.5) + np.asarray(LINK_HAIR, np.float32) * (hg * 0.5 + 0.5))
    c.blend(ht * smoothstep(21.5, 24.5, c.yy), LINK_HAIR_HI, 0.25)

    # 2) Cuadrante inferior derecho (32..56, 26..64): frente piel + flequillo rubio (estricto y >= 26.0, sin sangrar a la gorra!)
    quad_br = (c.xx >= 32.0) & (c.xx < 56.0) & (c.yy >= 26.0)
    c.blend(quad_br.astype(np.float32), LINK_SKIN)
    bang_sh_pts = [(33.5, 25.0), (33.5, 30.0), (40.0, 38.0), (46.8, 43.2), (46.8, 56.8), (50.5, 57.8), (54.8, 56.5), (54.8, 44.0), (57.0, 43.5), (57.0, 25.0)]
    c.blend(c.spline_mask(bang_sh_pts, samples=24, closed=True) * quad_br, LINK_SKIN_SH, 0.55)
    bang_pts = [(34.0, 25.0), (34.4, 29.5), (41.0, 37.5), (47.8, 42.6), (48.0, 56.0), (51.0, 56.8), (53.8, 55.8), (54.0, 43.5), (57.0, 43.0), (57.0, 25.0)]
    bm = c.spline_mask(bang_pts, samples=28, closed=True) * quad_br
    bg_g = smoothstep(26.0, 55.0, c.yy)[..., None]
    c.blend(bm, np.asarray(LINK_HAIR, np.float32) * (1.0 - bg_g * 0.14) + np.asarray(LINK_HAIR_SH, np.float32) * (bg_g * 0.14))
    c.blend(bm * smoothstep(38.0, 27.0, c.yy) * smoothstep(38.0, 48.0, c.xx), LINK_HAIR_HI, 0.22)

    # 3) Franja derecha (56..64, 30..64): bota de cuero marron con sombreado y suela dorada (estricto x >= 56.0)
    boot_m = ((c.xx >= 56.0) & (c.yy >= 30.0) & (c.yy < 62.2)).astype(np.float32)
    bx = np.clip((c.xx - 56.0) / 8.0, 0.0, 1.0)
    by = np.clip((c.yy - 30.0) / 32.2, 0.0, 1.0)
    # Luz cilíndrica en la bota + sombra en el talon (y~54..61)
    cyl = 1.0 - 0.22 * np.abs(bx - 0.42) ** 1.4
    heel = smoothstep(48.0, 58.0, c.yy) * smoothstep(62.5, 57.5, c.yy) * 0.28
    bcol = np.asarray(LINK_BOOT, np.float32)[None, None, :] * (cyl - heel)[..., None]
    c.blend(boot_m, np.clip(bcol, 0, 255))
    # Costura sutil horizontal de la bota
    c.rect(56.0, 30.0, 64.0, 31.0, LINK_BOOT_DK, opacity=0.6)
    c.rect(56.0, 62.0, 64.0, 64.0, LINK_BOOT_SOLE)
    c.add_fabric_grain(boot_m, strength=4.5, scale_u=1.2, scale_v=2.0, seed=41 if is_loco else 42)


def paint_link_main_loco() -> Image.Image:
    """Link maquinista (mainL, f3243e05bcab590f) a 512x512 (8x)."""
    c = Canvas(64, 64, scale=8, ss=2, bg=LINK_SKIN)

    # --- Cuadrante superior derecho (26..56, 0..26): GORRA DE MAQUINISTA + EMBLEMA ALADO (recorte UV exacto!) ---
    hat_box = ((c.xx >= 26.0) & (c.xx < 56.0) & (c.yy < 26.0)).astype(np.float32)
    hat_top = hat_box * smoothstep(6.2, 5.8, c.yy)
    hat_band = hat_box * smoothstep(5.8, 6.2, c.yy) * smoothstep(14.2, 13.8, c.yy)
    hat_brim = hat_box * smoothstep(13.8, 14.2, c.yy)

    c.blend(hat_top, (76, 18, 16))
    c.blend(hat_top * smoothstep(5.5, 1.0, c.yy), (96, 26, 22), 0.35)
    c.blend(hat_band, (22, 22, 26))
    c.blend(hat_brim, (128, 24, 18))
    c.blend(hat_brim * smoothstep(14.5, 24.5, c.yy), (104, 18, 14), 0.35)
    c.blend(hat_box * c.rect_mask(26.0, 5.7, 56.0, 6.4), (45, 12, 12))
    c.blend(hat_box * c.rect_mask(26.0, 13.7, 56.0, 14.4), (52, 14, 14))
    c.add_fabric_grain(hat_box, strength=4.5, scale_u=1.2, scale_v=1.2, seed=101)

    # Emblema blanco alado/pajaro de maquinista en la gorra (exacto sobre x=35..48, y=5..20)
    # Dibujado con spline limpio: cabeza y pico a la derecha, cuerpo estilizado y ala izquierda
    emb_pts = [
        (45.2, 6.4), (47.8, 8.8), (47.8, 10.2), (45.2, 10.0), (44.8, 12.5),
        (44.8, 16.8), (43.6, 20.2), (42.6, 17.8), (42.5, 14.2), (41.0, 13.4),
        (39.8, 15.8), (38.8, 18.8), (36.8, 18.4), (35.0, 16.0), (34.4, 14.6),
        (37.0, 14.6), (37.2, 10.6), (38.6, 7.2), (41.5, 5.5),
    ]
    emb_m = c.spline_mask(emb_pts, samples=32, closed=True)
    # Sombra ligera bajo el emblema
    c.blend(c.spline_mask([(x + 0.5, y + 0.5) for x, y in emb_pts], samples=24), (40, 12, 12), 0.35)
    eg = smoothstep(6.0, 19.5, c.yy)[..., None]
    emb_col = np.array([248.0, 246.0, 232.0], np.float32) * (1.0 - eg * 0.12) + np.array([218.0, 212.0, 194.0], np.float32) * (eg * 0.12)
    c.blend(emb_m, emb_col)
    # Detalle oscuro interior sutil en el ala (como el pixel oscuro en (37,16) del original)
    c.circle(37.4, 16.2, 0.72, (132, 46, 38), opacity=0.75)

    # --- Franja superior derecha (56..64, 0..30): mangas, piel, guante, pantalon ---
    c.rect(56.0, 0.0, 64.0, 5.2, (28, 32, 46))
    c.rect(56.0, 5.0, 64.0, 10.2, (112, 134, 150))
    c.rect(56.0, 9.6, 64.0, 10.3, (78, 96, 112))
    c.rect(56.0, 10.0, 64.0, 17.0, LINK_SKIN)
    glove_m = c.rect_mask(56.0, 17.0, 64.0, 24.0)
    c.blend(glove_m, (152, 134, 58))
    c.rect(56.0, 17.0, 64.0, 17.8, (124, 106, 42))
    c.add_fabric_grain(glove_m, strength=4.0, scale_u=1.0, scale_v=1.0, seed=103)
    c.rect(56.0, 24.0, 64.0, 30.2, (28, 32, 46))

    # --- Cuadrante inferior izquierdo (0..32, 26..64): UNIFORME AZUL MARINO, CINTURON Y BOTON (recorte UV exacto!) ---
    quad_bl = ((c.xx < 32.0) & (c.yy >= 26.0)).astype(np.float32)
    jacket_pts = [(14.2, 26.0), (32.0, 26.0), (32.0, 64.0), (0.0, 64.0), (0.0, 48.2)]
    jacket_m = c.poly_mask(jacket_pts) * quad_bl
    c.stroke([(14.2, 26.0), (0.0, 48.2)], 1.6, LINK_SKIN_SH, opacity=0.65, clip_mask=quad_bl)
    # Chaqueta azul marino con sombreado y trama textil
    jg = smoothstep(26.0, 62.0, c.yy)[..., None]
    j_col = np.array([34.0, 40.0, 58.0], np.float32) * (1.0 - jg * 0.18) + np.array([24.0, 28.0, 44.0], np.float32) * (jg * 0.18)
    c.blend(jacket_m, j_col)
    # Panel central oscuro de solapa (x=18..32, y=26..38.5)
    lapel_m = c.rect_mask(18.0, 26.0, 32.0, 38.5)
    c.blend(lapel_m, (22, 20, 30))
    # Borde fino de la solapa
    c.rect(17.7, 26.0, 18.4, 64.0, (16, 18, 28), opacity=0.75)
    # Franja gris-azulada sobre el cinturon (x=18..32, y=38.2..41.2)
    c.rect(18.0, 38.2, 32.0, 41.2, (74, 76, 92))
    c.rect(18.0, 38.2, 32.0, 39.0, (96, 98, 114), opacity=0.7)
    c.add_fabric_grain(jacket_m, strength=4.2, scale_u=1.2, scale_v=1.2, seed=105)

    # Cinturon de cuero marron (x=19..28, y=41..60) con costuras y brillo de cuero
    belt_m = c.rect_mask(19.0, 41.0, 28.0, 60.0)
    bx = np.clip((c.xx - 19.0) / 9.0, 0.0, 1.0)
    b_hi = 1.0 - 0.30 * np.abs(bx - 0.45) ** 1.5
    c.blend(belt_m, np.array([124.0, 62.0, 14.0], np.float32)[None, None, :] * b_hi[..., None])
    c.rect(19.0, 41.0, 19.6, 60.0, (62, 28, 8))
    c.rect(27.4, 41.0, 28.0, 60.0, (62, 28, 8))
    c.rect(19.0, 41.0, 28.0, 41.7, (72, 34, 10))
    c.add_fabric_grain(belt_m, strength=3.5, scale_u=0.9, scale_v=1.8, seed=107)

    # Hebilla metalica plateada en el borde inferior del cinturon (x=18..28, y=60..64)
    buck_m = c.rect_mask(18.0, 60.0, 28.0, 64.0, r=0.5)
    bg_x = np.clip((c.xx - 18.0) / 10.0, 0.0, 1.0)
    buck_col = np.array([156.0, 160.0, 168.0], np.float32) * (1.0 - bg_x[..., None] * 0.25) + np.array([104.0, 108.0, 116.0], np.float32) * (bg_x[..., None] * 0.25)
    c.blend(buck_m, buck_col)
    c.rect(18.5, 60.2, 27.5, 61.0, (205, 210, 218), opacity=0.65)
    c.rect(28.0, 41.0, 32.0, 64.0, (24, 28, 42))

    # Boton redondo plateado/blanco nitido en el uniforme (cx=6.4, cy=58.5, r=2.45)
    c.cel_button(6.4, 58.5, 2.45, (236, 232, 240), (16, 18, 28))

    # Regiones compartidas (oreja, patilla, flequillo, botas)
    _paint_link_common_regions(c, is_loco=True)
    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.6, seed=109)
    return c.finalize("opaque")


def paint_link_main_green() -> Image.Image:
    """Link con tunica verde (main, 7d4e960234238490) a 512x512 (8x)."""
    c = Canvas(64, 64, scale=8, ss=2, bg=LINK_SKIN)

    TUNIC = (96, 174, 72)
    TUNIC_DK = (62, 134, 44)
    TUNIC_UNDER = (168, 228, 66)
    TUNIC_UNDER_DK = (138, 198, 52)

    # --- Cuadrante superior derecho (26..56, 0..26): tunica verde + cinturon + HEBILLA ESPIRAL DORADA (recorte UV exacto!) ---
    tun_top = ((c.xx >= 26.0) & (c.xx < 56.0) & (c.yy < 26.0)).astype(np.float32)
    c.blend(tun_top, TUNIC)
    # Cinturon marron horizontal (y=6.0..18.0)
    belt_m = c.rect_mask(26.0, 6.0, 56.0, 18.0)
    by = np.clip((c.yy - 6.0) / 12.0, 0.0, 1.0)
    b_sh = 1.0 - 0.25 * np.abs(by - 0.45) ** 1.6
    c.blend(belt_m, np.array([106.0, 48.0, 12.0], np.float32)[None, None, :] * b_sh[..., None])
    c.rect(26.0, 6.0, 56.0, 6.9, (68, 28, 8))
    c.rect(26.0, 17.1, 56.0, 18.0, (68, 28, 8))
    c.add_fabric_grain(tun_top, strength=4.2, scale_u=1.3, scale_v=1.3, seed=201)

    # Hebilla circular dorada con espiral (cx=41.2, cy=13.0, r=9.8)
    cx, cy, R = 41.2, 13.0, 9.7
    # Sombra bajo la hebilla
    c.circle(cx + 0.4, cy + 0.6, R + 0.3, (56, 72, 24), opacity=0.45)
    disc_m = c.ellipse_mask(cx, cy, R, R)
    dx, dy = (c.xx - cx) / R, (c.yy - cy) / R
    # Degradado metalico dorado vibrante (fiel al amarillo dorado brillante del original)
    g_gold = np.clip(0.45 + 0.35 * dx + 0.42 * dy, 0.0, 1.0)[..., None]
    gold_hi = np.array([255.0, 248.0, 74.0], np.float32)
    gold_dk = np.array([218.0, 174.0, 14.0], np.float32)
    gold_col = gold_hi * (1.0 - g_gold) + gold_dk * g_gold
    c.blend(disc_m, gold_col)
    # Bisel exterior dorado oscuro
    d_disc = c.ellipse_sdf(cx, cy, R, R)
    rim_m = smoothstep(-1.4, -0.2, d_disc) * disc_m
    c.blend(rim_m, (176, 132, 10), 0.78)

    # Espiral de Arquimedes grabada en la hebilla (fiel al diseno Wind Waker / Spirit Tracks)
    th = np.linspace(0.3, 4.35 * np.pi, 180)
    sr = 0.7 + 7.7 * (th / (4.35 * np.pi)) ** 0.94
    spx = cx + sr * np.cos(th - 1.1)
    spy = cy + sr * np.sin(th - 1.1)
    spts = list(zip(spx.tolist(), spy.tolist()))
    c.stroke([(x - 0.45, y - 0.45) for x, y in spts], 1.25, (255, 252, 165), samples=3, opacity=0.72, clip_mask=disc_m)
    c.stroke(spts, 1.15, (182, 138, 12), samples=3, opacity=0.90, clip_mask=disc_m)

    # --- Franja derecha superior (56..64, 0..30): manga lima, verde oscuro, puño blanco ---
    c.rect(56.0, 0.0, 60.2, 24.0, TUNIC_UNDER)
    c.rect(60.0, 0.0, 64.0, 24.0, TUNIC)
    c.rect(60.0, 20.0, 64.0, 24.0, (24, 140, 24))
    c.rect(62.0, 12.0, 64.0, 20.0, (52, 14, 10))
    c.rect(56.0, 24.0, 64.0, 30.2, (248, 248, 250))
    c.rect(56.0, 29.3, 64.0, 30.2, (214, 218, 224))

    # --- Cuadrante inferior izquierdo (0..32, 26..64): cuello en V y tunica verde ---
    tun_bot = c.rect_mask(0.0, 26.0, 32.0, 64.0)
    c.blend(tun_bot, TUNIC)
    # Pliegue sombreado inferior de la tunica (y~54..61)
    fold = smoothstep(50.0, 58.0, c.yy) * smoothstep(63.5, 58.5, c.yy) * smoothstep(2.0, 10.0, c.xx) * smoothstep(31.0, 22.0, c.xx)
    c.blend(fold * tun_bot, TUNIC_DK, 0.58)
    # Triangulo interior verde lima de la camiseta (x=7..26, y=32..47)
    under_pts = [(7.0, 32.0), (26.0, 32.0), (16.5, 47.0)]
    um = c.poly_mask(under_pts)
    c.blend(um, TUNIC_UNDER)
    c.stroke([(7.0, 32.0), (16.5, 47.0), (26.0, 32.0)], 0.9, TUNIC_UNDER_DK, opacity=0.6)
    # Cuello de piel arriba en V (x=3..30, y=26..32.5)
    neck_pts = [(3.2, 25.5), (29.8, 25.5), (26.0, 32.2), (7.0, 32.2)]
    nm = c.poly_mask(neck_pts)
    c.stroke([(3.2, 26.0), (7.0, 32.2), (26.0, 32.2), (29.8, 26.0)], 1.2, (74, 140, 54), opacity=0.55)
    c.blend(nm, LINK_SKIN)
    c.add_fabric_grain(tun_bot * (1.0 - nm), strength=4.5, scale_u=1.3, scale_v=1.3, seed=205)

    # Regiones compartidas (oreja, patilla, flequillo, botas)
    _paint_link_common_regions(c, is_loco=False)
    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.6, seed=209)
    return c.finalize("opaque")


def paint_link_driver_eye() -> Image.Image:
    """Ojo de Link conduciendo el tren (Link_D_eye, 16x16 -> 256x256, 16x)."""
    c = Canvas(16, 16, scale=16, ss=2, bg=(8, 10, 8))
    outer_pts = [(1.5, 10.5), (2.2, 6.8), (4.5, 4.3), (7.6, 3.5), (11.2, 4.5), (13.4, 7.6), (14.4, 11.2), (12.8, 14.0), (8.2, 14.8), (3.8, 13.5)]
    sclera_pts = [(2.6, 10.8), (3.5, 7.5), (5.5, 5.6), (7.8, 5.0), (10.4, 5.8), (12.2, 8.2), (13.2, 11.4), (12.8, 14.6), (8.2, 15.4), (3.6, 14.2)]
    outer = c.spline_mask(outer_pts, samples=28, closed=True)
    sclera = c.spline_mask(sclera_pts, samples=28, closed=True) * outer
    c.blend(sclera, (250, 250, 250))
    iris = c.ellipse_mask(7.9, 10.4, 3.0, 5.2) * sclera
    t_y = np.clip((c.yy - 5.2) / 10.4, 0.0, 1.0)[..., None]
    c.blend(iris, np.array([78.0, 92.0, 62.0], np.float32) * (1.0 - t_y) + np.array([14.0, 20.0, 12.0], np.float32) * t_y)
    c.blend(np.clip(outer - sclera, 0.0, 1.0), (6, 8, 6))
    c.set_alpha_mask(outer)
    return c.finalize("binary")


# ============================================================================
# GRUPO 3: ZELDA (Player/zelda/common.nsbtx + Npc/DMZ2.nsbtx)
# ============================================================================

ZELD_SKIN = (255, 234, 218)
ZELD_SKIN_SH = (232, 198, 184)
ZELD_HAIR = (214, 255, 0)
ZELD_HAIR_SH = (168, 206, 10)
ZELD_BROW = (154, 182, 24)
ZELD_SHADOW = (146, 202, 252)  # sombra azul celeste caracteristica de Zelda


def paint_zelda_eye(variant: int) -> Image.Image:
    """Dibuja las 11 expresiones de ojos de Zelda (zeld_eye.0..10) a 256x256 (8x), alineadas entre si."""
    c = Canvas(32, 32, scale=8, ss=2, bg=(0, 0, 0))

    if variant == 3:
        # Ojo cerrado hacia abajo (sonrisa / parpadeo, pal zeld_eye2)
        lash_pts = [(5.2, 19.5), (10.5, 22.6), (17.5, 23.0), (24.5, 20.5), (29.4, 15.2)]
        sh_pts = [(6.5, 18.8), (11.8, 21.3), (18.2, 21.3), (24.4, 18.8), (28.8, 14.5)]
        m_sh = c.stroke_mask(sh_pts, lambda t: 1.4 + 1.1 * np.sin(np.pi * t), samples=32)
        m_la = c.stroke_mask(lash_pts, lambda t: 1.3 + 1.4 * np.sin(np.pi * t) ** 0.7, samples=32)
        outer = np.clip(np.maximum(m_sh, m_la), 0.0, 1.0)
        c.blend(m_sh, ZELD_SHADOW)
        c.blend(m_la, (8, 8, 12))
        c.set_alpha_mask(outer)
        return c.finalize("binary")

    if variant == 6:
        # Ojo cerrado arco hacia arriba (feliz / guino, pal zeld_eye2)
        lash_pts = [(5.2, 21.6), (9.5, 16.5), (15.5, 13.4), (22.5, 13.0), (29.2, 15.6)]
        sh_pts = [(6.5, 19.2), (10.8, 14.6), (16.5, 11.4), (23.0, 11.4), (28.4, 14.0)]
        m_sh = c.stroke_mask(sh_pts, lambda t: 1.4 + 1.2 * np.sin(np.pi * t), samples=32)
        m_la = c.stroke_mask(lash_pts, lambda t: 1.3 + 1.9 * np.sin(np.pi * t) ** 0.65, samples=32)
        outer = np.clip(np.maximum(m_sh, m_la), 0.0, 1.0)
        c.blend(m_sh, ZELD_SHADOW)
        c.blend(m_la, (8, 8, 12))
        c.set_alpha_mask(outer)
        return c.finalize("binary")

    if variant == 10:
        # Ojo poseido estrecho (Malladus, pal zeld_eye3 — sin linea negra inferior)
        outer_pts = [(5.0, 18.2), (10.0, 12.2), (17.5, 9.4), (24.5, 10.2), (29.8, 13.4), (25.0, 15.8), (16.5, 18.0), (9.0, 18.8)]
        scl_pts = [(6.5, 18.4), (11.5, 13.8), (18.0, 11.6), (24.5, 12.2), (29.2, 13.8), (25.4, 16.4), (16.5, 18.8), (8.6, 19.4)]
        sh_pts = [(7.5, 12.4), (13.0, 10.0), (19.5, 9.4), (26.2, 10.6), (29.4, 12.6)]
        outer = c.spline_mask(outer_pts, samples=32, closed=True)
        scl = c.spline_mask(scl_pts, samples=32, closed=True) * outer
        c.blend(outer, (10, 10, 14))
        c.blend(c.stroke_mask(sh_pts, 1.8, samples=28) * outer, ZELD_SHADOW)
        c.blend(scl, (132, 12, 20))
        iris = c.ellipse_mask(18.5, 15.0, 5.2, 4.0) * scl
        c.blend(iris, (248, 240, 68))
        c.blend(c.ellipse_mask(18.5, 15.0, 0.9, 2.8) * iris, (10, 10, 10))
        c.set_alpha_mask(outer)
        return c.finalize("binary")

    # Contorno comun de ojo abierto de Zelda (bbox DS: x=4..30, y=3..24 — SIN linea negra inferior!)
    if variant == 2:
        outer_pts = [
            (4.8, 17.5), (8.2, 11.2), (14.5, 7.6), (21.5, 7.4), (27.2, 10.2),
            (30.0, 13.8), (27.8, 19.6), (22.2, 23.6), (15.5, 24.0), (9.2, 22.0),
        ]
        scl_pts = [
            (5.4, 18.0), (9.6, 13.0), (15.4, 10.4), (21.6, 10.4), (26.6, 12.6),
            (30.4, 15.0), (28.6, 20.2), (22.4, 24.6), (15.5, 25.0), (8.6, 23.0),
        ]
        sh_pts = [(7.5, 11.2), (13.5, 8.0), (20.5, 7.6), (26.8, 10.0), (29.4, 12.4)]
    else:
        outer_pts = [
            (4.2, 18.2), (6.5, 11.2), (11.5, 5.8), (18.2, 3.6), (24.6, 5.5),
            (28.8, 10.4), (30.0, 15.2), (27.6, 20.6), (21.8, 23.8), (15.0, 24.0), (8.5, 22.2),
        ]
        scl_pts = [
            (4.6, 18.8), (8.0, 12.6), (12.8, 8.4), (18.4, 7.3), (23.8, 8.6),
            (27.8, 12.6), (30.6, 16.0), (28.4, 21.4), (22.0, 24.8), (15.0, 25.0), (7.8, 23.0),
        ]
        sh_pts = [(7.2, 9.6), (12.2, 5.3), (18.5, 3.9), (24.8, 5.6), (28.8, 9.8)]

    outer = c.spline_mask(outer_pts, samples=32, closed=True)
    scl = c.spline_mask(scl_pts, samples=32, closed=True) * outer
    c.rgb[:] = (8.0, 10.0, 14.0)

    # Sombra azul celeste en el borde superior del ojo
    sh_m = c.stroke_mask(sh_pts, lambda t: 1.6 + 1.0 * np.sin(np.pi * t), samples=32) * outer
    c.blend(sh_m, ZELD_SHADOW)

    # Esclerotica + iris segun variante
    if variant == 8:
        # Ojo poseido (Malladus, pal zeld_eye3)
        c.blend(scl, (132, 12, 22))
        c.blend(scl * smoothstep(10.5, 7.0, c.yy), (72, 6, 12), 0.65)
        iris = c.ellipse_mask(18.0, 15.4, 5.6, 7.6) * scl
        c.blend(iris, (250, 242, 74))
        c.blend(c.ellipse_mask(18.0, 15.4, 5.6, 7.6) * smoothstep(-1.4, 0.0, c.ellipse_sdf(18.0, 15.4, 5.6, 7.6)) * iris, (210, 165, 22), 0.7)
        pupil = c.ellipse_mask(18.0, 15.2, 1.8, 3.8) * iris
        c.blend(pupil, (8, 8, 8))
    else:
        # Esclerotica blanca con tinte melocoton muy suave en el parpado inferior
        bot_tint = smoothstep(20.5, 23.8, c.yy) * 0.45
        top_sh = smoothstep(11.0, 7.5, c.yy) * 0.16
        sc_col = np.array([255.0, 255.0, 255.0], np.float32) * (1.0 - bot_tint[..., None] - top_sh[..., None])
        sc_col = sc_col + np.array([248.0, 206.0, 194.0], np.float32) * bot_tint[..., None] + np.array([175.0, 192.0, 212.0], np.float32) * top_sh[..., None]
        c.blend(scl, sc_col)

        if variant in (0, 1):
            ix, iy, rx, ry = 17.5, 15.6, 6.4, 8.2
        elif variant == 2:
            ix, iy, rx, ry = 17.8, 16.5, 6.2, 7.4
        elif variant == 4:
            ix, iy, rx, ry = 12.8, 15.6, 6.2, 8.2
        elif variant == 5:
            ix, iy, rx, ry = 21.8, 15.6, 6.2, 8.2
        elif variant == 7:
            ix, iy, rx, ry = 17.6, 15.6, 5.3, 7.0
        else:  # variant == 9 (sorprendida)
            ix, iy, rx, ry = 17.5, 14.8, 4.1, 5.8

        iris = c.ellipse_mask(ix, iy, rx, ry) * scl
        t_y = np.clip((c.yy - (iy - ry)) / max(2.0 * ry, 1.0), 0.0, 1.0)[..., None]
        blue_hi = np.array([28.0, 92.0, 164.0], np.float32)
        blue_mid = np.array([12.0, 48.0, 104.0], np.float32)
        blue_dk = np.array([4.0, 16.0, 40.0], np.float32)
        g1 = smoothstep(0.10, 0.55, t_y)
        g2 = smoothstep(0.50, 0.88, t_y)
        icol = blue_hi * (1.0 - g1) + blue_mid * g1
        icol = icol * (1.0 - g2) + blue_dk * g2
        c.blend(iris, icol)
        # Pupila oscura suave en el centro-abajo del iris + brillo celeste nitido arriba
        pup = c.ellipse_mask(ix, iy + ry * 0.14, rx * 0.48, ry * 0.45) * iris
        c.blend(pup, (4, 10, 24), 0.72)
        glint = c.ellipse_mask(ix - rx * 0.28, iy - ry * 0.36, max(1.0, rx * 0.24), max(0.8, ry * 0.17), angle_deg=-15.0) * iris
        c.blend(glint, (165, 218, 255), 0.62)

    # Pestana negra nitida separando la sombra azul de la esclerotica
    lash_pts = [(p[0], p[1] + 2.2) for p in sh_pts]
    c.blend(c.stroke_mask(lash_pts, lambda t: 1.5 + 0.9 * np.sin(np.pi * t), samples=32) * outer, (8, 8, 14))

    if variant == 9:
        # Pequena arruga de susto bajo el parpado inferior izquierdo (fiel a zeld_eye.9)
        worry = c.stroke_mask([(6.5, 20.4), (11.5, 22.8), (15.8, 24.4)], 1.3, samples=20)
        c.blend(worry, (242, 186, 170))
        outer = np.clip(np.maximum(outer, worry), 0.0, 1.0)

    c.set_alpha_mask(outer)
    return c.finalize("binary")


def paint_zelda_mayu(side: str, variant: int) -> Image.Image:
    """Dibuja las cejas de Zelda (zeld_mayuL/R.0..3) a 256x256 (16x), perfectamente alineadas."""
    c = Canvas(16, 16, scale=16, ss=2, bg=ZELD_SKIN)
    if side == "L":
        hair_pts = [(-2, -2), (18, -2), (18, 10.6), (15.5, 10.4), (13.0, 6.2), (11.0, 3.8), (6.5, 6.2), (1.5, 8.2), (-2, 8.5)]
        brows = {
            0: [(6.8, 9.2), (9.8, 7.8), (13.2, 7.8)],
            1: [(6.4, 7.2), (9.0, 10.6), (12.8, 10.8)],
            2: [(6.2, 8.2), (9.8, 7.5), (13.4, 7.6)],
            3: [(4.4, 14.5), (7.2, 10.8), (9.6, 8.6), (12.2, 8.6)],
        }
    else:
        hair_pts = [(-2, -2), (18, -2), (18, 8.4), (12.5, 9.2), (7.5, 10.8), (-2, 11.2)]
        brows = {
            0: [(3.8, 7.4), (6.8, 7.6), (10.5, 8.8)],
            1: [(3.5, 10.4), (7.5, 10.2), (11.2, 8.2)],
            2: [(3.4, 8.6), (6.4, 6.8), (9.6, 7.6)],
            3: [(4.5, 8.8), (8.2, 9.2), (10.2, 11.8), (11.6, 14.5)],
        }
    hm = c.spline_mask(hair_pts, samples=28, closed=True)
    # Sombra ligera del flequillo
    c.blend(c.spline_mask([(x, y + 0.65) for x, y in hair_pts], samples=24), ZELD_SKIN_SH, 0.45)
    c.blend(hm, ZELD_HAIR)
    c.blend(hm * smoothstep(6.0, 11.0, c.yy), ZELD_HAIR_SH, 0.25)
    # Ceja fina olivacea/rubia oscura
    c.stroke(brows[variant], lambda t: 0.95 + 0.45 * np.sin(np.pi * t), ZELD_BROW, samples=24)
    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.8, seed=40 + variant)
    return c.finalize("opaque")


def paint_zelda_mouth(variant: int) -> Image.Image:
    """Dibuja las 8 bocas de Zelda (zeld_mouth.0..7) a 256x256 (16x). Eje de simetria en x=16."""
    c = Canvas(16, 16, scale=16, ss=2, bg=ZELD_SKIN)
    lip_dk = (168, 112, 122)
    lip_pk = (232, 174, 190)
    cav_dk = (118, 4, 8)
    teeth = (224, 232, 238)

    if variant == 0:
        c.stroke([(7.0, 7.2), (11.5, 7.2), (17.0, 7.2)], 1.0, lip_dk)
        c.ellipse(14.5, 9.0, 3.8, 1.8, lip_pk, opacity=0.45)
    elif variant == 1:
        cav = c.spline_mask([(8.6, 7.6), (11.0, 5.4), (17.0, 5.0), (17.0, 11.4), (11.2, 10.8)], closed=True)
        c.ellipse(14.5, 11.5, 4.2, 2.2, lip_pk, opacity=0.55)
        c.blend(cav, cav_dk)
        c.blend(smoothstep(6.6, 6.0, c.yy) * cav, teeth)
    elif variant == 2:
        cav = c.spline_mask([(9.6, 6.4), (12.4, 5.4), (17.0, 5.2), (17.0, 12.2), (12.8, 10.6)], closed=True)
        c.ellipse(14.8, 12.2, 3.8, 2.2, lip_pk, opacity=0.55)
        c.blend(cav, cav_dk)
        c.blend(smoothstep(6.6, 6.0, c.yy) * cav, teeth)
    elif variant == 3:
        c.stroke([(7.4, 8.6), (11.5, 7.2), (17.0, 6.8)], 1.0, lip_dk)
        c.ellipse(14.8, 9.6, 2.8, 1.4, lip_pk, opacity=0.42)
    elif variant == 4:
        c.stroke([(5.8, 5.4), (7.6, 6.8), (11.8, 7.4), (17.0, 7.5)], 1.0, lip_dk)
        c.ellipse(14.8, 9.5, 3.2, 1.6, lip_pk, opacity=0.45)
    elif variant == 5:
        cav = c.ellipse_mask(15.6, 7.8, 5.0, 1.4)
        c.ellipse(15.2, 9.2, 3.8, 2.0, lip_pk, opacity=0.50)
        c.blend(cav, cav_dk)
    elif variant == 6:
        cav = c.spline_mask([(7.6, 9.2), (8.6, 5.5), (12.5, 3.8), (17.0, 3.8), (17.0, 12.8), (11.2, 12.6)], closed=True)
        c.blend(cav, cav_dk)
        c.blend(smoothstep(5.4, 4.8, c.yy) * cav, teeth)
        c.blend(smoothstep(10.8, 11.4, c.yy) * cav, teeth)
        c.stroke([(7.6, 9.2), (8.6, 5.5), (12.5, 3.8), (17.0, 3.8)], 0.9, lip_dk, opacity=0.75)
    else:  # variant == 7 (dientes apretados)
        cav = c.spline_mask([(8.4, 8.4), (10.5, 5.6), (17.0, 5.2), (17.0, 11.2), (10.5, 10.6)], closed=True)
        c.blend(c.ellipse_mask(14.5, 8.4, 6.8, 4.2), lip_pk, 0.55)
        c.blend(cav, (214, 224, 232))
        c.stroke([(8.4, 8.4), (10.5, 5.6), (17.0, 5.2)], 0.85, (162, 152, 170), opacity=0.8)
        c.stroke([(8.4, 8.4), (10.5, 10.6), (17.0, 11.2)], 0.85, (162, 152, 170), opacity=0.8)

    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.5, seed=50 + variant)
    return c.finalize("opaque")


def paint_zelda_body(tex_dir: Path, huella: str, is_dm: bool = False) -> Image.Image:
    """Vestido, pelo, tiara y bordados de Zelda (zeld_all / zeld_all_dm) a 512x512 (8x)."""
    c = refine_from_base(tex_dir, huella, 64, 64, scale=8, alpha_mode="opaque", grain=3.2, seed=401 if not is_dm else 402)
    if not is_dm:
        # Superponer elementos vectoriales nitidos sobre el vestido real de Zelda (zeld_all):
        # 1) Zig-zag azul real del vestido (x=36..54, y=2..11)
        zz = [(36.5, 4.0), (38.2, 10.2), (41.2, 3.8), (43.5, 10.4), (46.2, 3.8), (48.6, 10.2), (51.5, 3.8), (53.2, 9.4)]
        c.rect(36.0, 1.5, 53.6, 12.2, (238, 176, 240))
        c.stroke(zz, 1.95, (42, 104, 168), samples=8)
        # 2) Marco morado nitido del faldón azul + Trifuerza dorada
        c.rect(22.0, 47.0, 59.8, 49.0, (148, 68, 122))
        c.rect(22.0, 49.0, 23.0, 64.0, (112, 36, 90))
        # Trifuerza dorada nitida en el centro-abajo del faldón (base x=38..46, pico (44.5,56))
        tri_pts = [(38.0, 64.0), (44.8, 55.6), (45.8, 64.0)]
        c.blend(c.poly_mask(tri_pts), (248, 224, 16))
        c.stroke([(38.0, 64.0), (44.8, 55.6), (45.8, 64.0)], 0.55, (192, 152, 18), opacity=0.75)
        # 3) Medallon circular dorado (cx=17.5, cy=30.0) y joya purpura (cx=62.5, cy=31.0)
        c.circle(17.5, 30.0, 2.4, (170, 140, 10))
        c.circle(17.5, 30.0, 1.3, (242, 224, 24))
        c.ellipse(62.8, 31.0, 2.4, 4.2, (132, 34, 104))
        c.ellipse(62.2, 29.6, 0.9, 1.5, (218, 122, 188), opacity=0.75)
        # Trama sutil de tela real en todo el vestido
        c.add_fabric_grain(c.rect_mask(0.0, 43.0, 64.0, 64.0), strength=3.6, scale_u=1.3, scale_v=1.3, seed=405)
    return c.finalize("opaque")


# ============================================================================
# GRUPO 4: ALFONZO (SIRO), NIKO (NICO) Y ALDEANOS DE ABODA (NCCA..NCWA)
# ============================================================================

SIRO_SKIN = (188, 134, 72)
SIRO_SKIN_SH = (154, 104, 48)
SIRO_SKIN_DK = (102, 60, 18)


def paint_siro_eye(variant: int) -> Image.Image:
    """Ojos de Alfonzo (siro_eye.0..2, 32x16 -> 256x128, 8x)."""
    c = Canvas(32, 16, scale=8, ss=2, bg=SIRO_SKIN)
    # Linea de expresion en mejilla inferior (igual en los 3 frames)
    c.stroke([(4.0, 6.2), (9.5, 11.8), (14.2, 15.6)], 1.35, SIRO_SKIN_SH, samples=24, opacity=0.85)
    # Sombra superior bajo la visera/ceja
    c.rect(0.0, 0.0, 32.0, 2.2, (62, 34, 12), opacity=0.85)

    if variant == 2:
        # Ojo cerrado / sonriente de Alfonzo
        arc = [(4.2, 1.0), (8.2, 6.6), (14.5, 9.6), (21.5, 9.0), (26.5, 4.5), (28.2, 1.0)]
        c.stroke(arc, 2.1, (72, 46, 20), samples=32)
        c.stroke([(x, y + 1.1) for x, y in arc], 1.2, SIRO_SKIN_SH, samples=24, opacity=0.55)
    else:
        # Ojo abierto (0: pupila arriba, 1: pupila centrada con brillo)
        eye_pts = [(5.0, 0.5), (27.8, 0.5), (26.2, 5.2), (22.0, 8.8), (15.8, 9.8), (9.8, 8.2), (6.0, 4.6)]
        rim_pts = [(5.2, 1.2), (6.5, 5.2), (10.2, 8.8), (15.8, 10.2), (22.4, 9.2), (26.8, 5.4), (28.0, 1.2)]
        c.stroke(rim_pts, 2.0, (108, 60, 22), samples=32)
        scl = c.spline_mask(eye_pts, samples=32, closed=True)
        # Esclerotica blanca con sombra superior
        top_sh = smoothstep(3.5, 0.8, c.yy)[..., None] * 0.25
        c.blend(scl, np.array([255.0, 255.0, 255.0], np.float32) * (1.0 - top_sh) + np.array([170.0, 165.0, 160.0], np.float32) * top_sh)
        if variant == 0:
            px, py, rx, ry = 16.5, 2.0, 2.8, 2.5
        else:
            px, py, rx, ry = 17.5, 4.4, 2.4, 2.6
        pup = c.ellipse_mask(px, py, rx, ry) * scl
        c.blend(pup, (12, 12, 16))
        # Brillo nitido en la pupila
        c.blend(c.ellipse_mask(px - 0.5, py - 0.5, 0.75, 0.75) * pup, (240, 244, 250), 0.78 if variant == 1 else 0.55)
        c.rect(0.0, 0.0, 32.0, 1.5, (52, 28, 10), opacity=0.9)

    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=2.2, seed=60 + variant)
    return c.finalize("opaque")


def paint_siro_mouth(variant: int) -> Image.Image:
    """Bocas de Alfonzo (siro_mouth.0..1, 16x16 -> 256x256, 16x). Simetria en x=16."""
    c = Canvas(16, 16, scale=16, ss=2, bg=SIRO_SKIN)
    if variant == 0:
        pts = [(5.0, 10.4), (8.2, 7.6), (12.0, 5.2), (17.0, 4.4)]
        c.stroke([(x, y - 0.9) for x, y in pts[1:]], 1.2, SIRO_SKIN_SH, opacity=0.6)
        c.stroke(pts, 1.4, (112, 62, 18), samples=28)
        c.stroke([(11.5, 9.2), (17.0, 9.0)], 1.4, SIRO_SKIN_SH, opacity=0.7)
    else:
        cav = c.spline_mask([(5.2, 10.2), (9.0, 6.8), (12.2, 5.2), (17.0, 4.8), (17.0, 9.8), (10.5, 10.8)], closed=True)
        c.stroke([(5.2, 10.2), (9.0, 6.8), (12.2, 5.2), (17.0, 4.8)], 1.8, (112, 62, 18))
        c.stroke([(5.2, 10.2), (10.5, 10.8), (17.0, 9.8)], 1.8, (112, 62, 18))
        c.blend(cav, (162, 42, 52))
        c.blend(c.ellipse_mask(14.5, 8.8, 5.2, 1.8) * cav, (218, 68, 86))
        c.blend(smoothstep(6.6, 6.0, c.yy) * cav, (246, 246, 250))
        c.stroke([(11.2, 13.5), (17.0, 13.2)], 1.4, SIRO_SKIN_SH, opacity=0.75)
    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=2.2, seed=65 + variant)
    return c.finalize("opaque")


def paint_siro_all() -> Image.Image:
    """Alfonzo completo (siro_all, 369da65338a0bf5e) a 512x512 (8x)."""
    c = Canvas(64, 64, scale=8, ss=2, bg=SIRO_SKIN)

    # Sombra superior en frente/cuello (y=0..2)
    c.rect(13.0, 0.0, 35.0, 2.2, (112, 76, 34), opacity=0.8)
    # Detalle de oreja marron oscuro (x=2..10, y=6..17)
    ear_pts = [(9.2, 6.0), (5.5, 9.0), (2.2, 12.8), (2.8, 16.5), (6.5, 16.2), (8.8, 10.2)]
    c.spline_fill(ear_pts, (96, 52, 14), samples=24)
    # Brillo calido en mejilla/menton (x=22..34, y=10..18)
    c.stroke([(22.5, 17.5), (28.5, 15.5), (33.5, 10.2)], lambda t: 1.8 * np.sin(np.pi * t) + 0.4, (226, 182, 100), opacity=0.8)

    # Tatuaje espiral azul marino en el pecho (x=49..64, y=4..19)
    th = np.linspace(0.0, 2.55 * np.pi, 100)
    r = 1.6 + 6.4 * (th / (2.55 * np.pi))
    tx = 55.2 - r * np.cos(th - 0.6)
    ty = 9.0 + r * np.sin(th - 0.6)
    tpts = list(zip(tx.tolist(), ty.tolist())) + [(58.5, 15.8), (64.5, 15.6)]
    c.stroke(tpts, lambda t: 2.0 + 1.8 * t, (72, 76, 118), samples=4)

    # Zona media izquierda (0..19, 23..38): detalle cuello/hebilla/nariz roja
    c.rect(0.0, 23.0, 14.0, 24.8, (32, 16, 20))
    c.rect(0.0, 24.6, 4.2, 33.2, (148, 150, 156))
    c.rect(4.2, 24.6, 14.0, 33.2, (146, 52, 12))
    c.rect(14.0, 24.6, 19.2, 38.2, (206, 86, 66))
    c.rect(0.0, 33.2, 14.0, 38.2, (46, 20, 22))

    # --- Cuadrante inferior izquierdo (0..29, 38..64): GORRA MARRON-ROJIZA + EMBLEMA PALOMA BLANCA ---
    hat_m = c.rect_mask(0.0, 38.0, 29.2, 64.0)
    hg = smoothstep(38.0, 64.0, c.yy)[..., None]
    c.blend(hat_m, np.array([132.0, 18.0, 12.0], np.float32) * (1.0 - hg * 0.28) + np.array([84.0, 10.0, 8.0], np.float32) * (hg * 0.28))
    c.add_fabric_grain(hat_m, strength=4.5, scale_u=1.3, scale_v=1.3, seed=501)

    # Paloma blanca alada nitida (mirando a la izquierda, cola a la derecha, exacto x=6..22, y=45..57)
    dove_pts = [
        (5.8, 48.2), (8.2, 46.2), (11.2, 46.6), (12.2, 49.6), (14.2, 50.2),
        (16.0, 45.4), (17.8, 47.0), (18.2, 51.6), (19.6, 53.6), (22.0, 53.2),
        (20.0, 55.6), (16.4, 57.4), (11.2, 57.2), (8.8, 54.4), (8.6, 50.4), (8.0, 48.8),
    ]
    dm = c.spline_mask(dove_pts, samples=32, closed=True)
    c.blend(c.spline_mask([(x + 0.5, y + 0.5) for x, y in dove_pts], samples=24), (58, 10, 8), 0.4)
    c.blend(dm, (242, 232, 206))
    c.circle(9.4, 47.6, 0.72, (132, 40, 28), opacity=0.8)  # ojo sutil de la paloma

    # --- Mitad derecha inferior (31..64, 24..64): UNIFORME OSCURO, CINTURON, MEDALLA Y BOTON ---
    coat_pts = [(40.5, 24.0), (64.0, 24.0), (64.0, 64.0), (29.2, 64.0), (29.2, 47.0), (31.2, 45.0), (31.2, 30.0)]
    coat_m = c.poly_mask(coat_pts)
    cg = smoothstep(24.0, 64.0, c.yy)[..., None]
    c.blend(coat_m, np.array([46.0, 22.0, 24.0], np.float32) * (1.0 - cg * 0.25) + np.array([28.0, 12.0, 14.0], np.float32) * (cg * 0.25))
    c.add_fabric_grain(coat_m, strength=4.2, scale_u=1.3, scale_v=1.3, seed=503)

    # Cinturon vertical y hebilla dorada (x=34..42, y=35..64)
    c.rect(31.2, 45.0, 34.0, 64.0, (112, 96, 68))
    c.rect(31.2, 45.0, 34.0, 50.0, (158, 140, 128))
    belt_m = c.rect_mask(34.2, 35.2, 42.2, 62.0)
    bx = np.clip((c.xx - 34.2) / 8.0, 0.0, 1.0)
    c.blend(belt_m, np.array([162.0, 56.0, 18.0], np.float32)[None, None, :] * (1.0 - 0.25 * np.abs(bx - 0.45))[..., None])
    c.rect(34.2, 35.2, 35.0, 62.0, (92, 28, 10))
    c.rect(41.4, 35.2, 42.2, 62.0, (92, 28, 10))
    c.rect(34.2, 61.8, 42.2, 64.0, (226, 186, 56))

    # Insignia dorada con gema roja en el pecho derecho (x=53..64, y=28..48)
    badge_pts = [(64.0, 27.6), (61.2, 28.0), (60.4, 32.0), (54.0, 35.8), (54.0, 40.6), (60.4, 44.0), (61.2, 48.0), (64.0, 48.0)]
    bm = c.poly_mask(badge_pts)
    c.blend(bm, (238, 224, 98))
    c.stroke([(61.2, 28.0), (60.4, 32.0), (54.0, 35.8), (54.0, 40.6), (60.4, 44.0), (61.2, 48.0)], 1.0, (164, 146, 46))
    c.ellipse(62.2, 38.2, 2.4, 4.2, (236, 16, 26))
    c.ellipse(61.5, 36.8, 0.9, 1.4, (255, 130, 136), opacity=0.7)

    # Boton redondo plateado nitido (cx=54.6, cy=57.0, r=2.55)
    c.cel_button(54.6, 57.0, 2.55, (228, 232, 238), (22, 12, 14))

    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.8, seed=505)
    return c.finalize("opaque")


NICO_SKIN = (232, 198, 158)
NICO_SKIN_SH = (186, 148, 114)


def paint_nico_eye(variant: int) -> Image.Image:
    """Ojos de Niko (nico_eye.0..1, 32x32 -> 256x256, 8x)."""
    c = Canvas(32, 32, scale=8, ss=2, bg=NICO_SKIN)
    # Dos pequenas arrugas/fosas en esquina inferior izquierda (x=3..10, y=23..28)
    c.stroke([(5.0, 24.0), (3.6, 27.6)], 1.4, (132, 92, 66))
    c.stroke([(9.4, 24.4), (9.4, 27.8)], 1.4, (132, 92, 66))
    # Contorno marron del ojo pegado al borde derecho (espejado)
    eye_pts = [(32.8, 6.2), (24.5, 6.8), (20.2, 11.0), (19.6, 16.5), (22.6, 21.0), (28.5, 22.8), (32.8, 22.8)]
    c.stroke(eye_pts, 2.1, (138, 96, 70), samples=28)
    scl = c.spline_mask(eye_pts, samples=28, closed=True)
    c.blend(scl, (252, 252, 250))
    ix = 29.0 if variant == 0 else 29.6
    iris = c.ellipse_mask(ix, 14.5, 4.4, 5.2) * scl
    c.blend(iris, (18, 62, 58))
    pup = c.ellipse_mask(ix + 0.4, 14.5, 2.2, 2.8) * iris
    c.blend(pup, (8, 18, 18))
    c.blend(c.ellipse_mask(ix - 1.2, 12.6, 0.9, 0.9) * iris, (235, 248, 246), 0.72)
    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.8, seed=70 + variant)
    return c.finalize("opaque")


def paint_nico_mouth(variant: int) -> Image.Image:
    """Bocas de Niko (nico_mouth.0..3, 32x32 -> 256x256, 8x). Eje de simetria en x=0."""
    c = Canvas(32, 32, scale=8, ss=2, bg=NICO_SKIN)
    if variant == 0:
        c.stroke([(-1.0, 14.5), (6.5, 14.0), (12.0, 12.0), (14.5, 9.8)], 1.6, (124, 84, 54))
        c.stroke([(10.0, 5.4), (13.6, 8.6), (15.8, 11.4)], 1.3, (176, 134, 102), opacity=0.7)
    else:
        depths = {1: (13.0, 19.6, 12.4), 2: (13.4, 22.8, 12.6), 3: (13.0, 21.8, 14.5)}
        y0, y1, x1 = depths[variant]
        cav = c.spline_mask([(-2.0, y0), (6.5, y0 + 0.5), (x1, y0 + 3.5), (x1 - 1.5, y1), (4.5, y1 + 0.6), (-2.0, y1 + 0.4)], closed=True)
        c.stroke([(-1.0, y0), (6.5, y0 + 0.5), (x1, y0 + 3.5), (x1 - 1.5, y1), (4.5, y1 + 0.6), (-1.0, y1 + 0.4)], 1.8, (144, 96, 68))
        c.blend(cav, (164, 48, 56))
        c.blend(c.ellipse_mask(3.0, y1 - 2.0, 7.5, 3.2) * cav, (238, 92, 114))
        if variant == 3:
            c.blend(smoothstep(y0 + 2.2, y0 + 1.4, c.yy) * cav, (226, 234, 240))
        # Arruga curva de mejilla al hablar
        cx_w = 17.5 if variant != 3 else 17.0
        cy_w = 20.5 if variant != 3 else 14.0
        c.stroke([(cx_w - 1.5, cy_w - 3.5), (cx_w + 0.6, cy_w), (cx_w - 1.0, cy_w + 3.5)], 1.4, (176, 134, 102), opacity=0.75)
    c.add_brush_variation(np.ones((c.H, c.W), dtype=np.float32), strength=1.8, seed=75 + variant)
    return c.finalize("opaque")


def paint_nico_body(tex_dir: Path) -> Image.Image:
    """Cuerpo de Niko (nico, 060938a26659064b) a 512x512 (8x): rayas nitidas y calavera pirata."""
    c = refine_from_base(tex_dir, "060938a26659064b", 64, 64, scale=8, alpha_mode="opaque", grain=3.0, seed=520)
    # Camisa a rayas rojas y blancas perfectamente nitidas (x=0..43, y=0..34)
    shirt = c.rect_mask(0.0, 0.0, 42.5, 34.0)
    stripe_x = (c.xx >= 0.0) & (c.xx < 42.5)
    # Rayas rojas en los mismos intervalos exactos del original
    red_bars = np.zeros_like(shirt)
    for x0, x1 in [(0.0, 1.5), (5.5, 10.5), (14.5, 19.5), (23.5, 28.5), (32.5, 37.5), (41.0, 42.5)]:
        red_bars = np.maximum(red_bars, c.rect_mask(x0, 0.0, x1, 34.0))
    # Preservar la curva blanca del cuello arriba izquierda (y<6, x<22)
    neck_white = c.ellipse_mask(10.5, 1.5, 11.5, 5.5)
    shirt_valid = shirt * (1.0 - neck_white) * smoothstep(34.5, 33.5, c.yy)
    # Recortar la parte inferior derecha donde acaba la camisa en escalon
    shirt_valid = shirt_valid * (1.0 - c.rect_mask(35.0, 30.0, 43.0, 34.5))
    c.blend(shirt_valid, (242, 236, 230))
    c.blend(shirt_valid * red_bars, (148, 44, 52))
    c.add_fabric_grain(shirt_valid, strength=4.0, scale_u=1.2, scale_v=1.2, seed=521)
    # Calavera blanca nitida en la esquina inferior derecha (cx=61.5, cy=50.5)
    skull_m = np.maximum(c.ellipse_mask(61.5, 49.5, 5.5, 6.2), c.rect_mask(58.5, 53.5, 64.0, 58.2, r=1.0))
    c.blend(skull_m, (246, 246, 248))
    c.ellipse(59.6, 50.8, 1.8, 2.2, (26, 24, 28))
    c.ellipse(63.4, 50.8, 1.4, 2.0, (26, 24, 28))
    return c.finalize("opaque")


def paint_villager(tex_dir: Path, huella: str, kind: str) -> Image.Image:
    """Aldeanos de la primera aldea (NCCA, NCCB, NCMB, NCWA) a 512x512 (8x) con rasgos nitidos vectoriales."""
    c = refine_from_base(tex_dir, huella, 64, 64, scale=8, alpha_mode="opaque", grain=3.0, seed=600 + hash(kind) % 97)
    if kind == "NCCA":
        # Nino de Aboda: ojo azul redondo exactamente alineado con el original (cx=46.6, cy=23.8) y joya azul
        scl = c.ellipse_mask(46.2, 23.6, 6.2, 5.4) * smoothstep(20.6, 21.8, c.yy + 0.14 * (c.xx - 46.0))
        c.blend(scl, (250, 250, 252))
        iris = c.ellipse_mask(46.8, 23.5, 2.9, 3.1) * scl
        c.blend(iris, (38, 112, 206))
        c.blend(c.ellipse_mask(46.9, 23.7, 1.35, 1.45) * iris, (14, 34, 72))
        c.blend(c.ellipse_mask(45.8, 22.6, 0.85, 0.85) * iris, (240, 248, 255), 0.88)
        c.stroke([(40.2, 22.4), (46.2, 20.8), (52.4, 19.6)], 1.05, (108, 74, 46))
        c.cel_button(10.2, 50.6, 2.4, (78, 118, 226), (34, 44, 78), (225, 238, 255))
        c.add_fabric_grain(c.rect_mask(0.0, 0.0, 31.0, 64.0), strength=3.5, scale_u=1.3, scale_v=1.3, seed=601)
    elif kind == "NCCB":
        # Nina de Aboda: ojo azul marino nitido (exacto en 49.0, 25.0), flor roja/dorada, broche y cenefa
        c.circle(49.0, 25.0, 2.55, (44, 62, 118))
        c.circle(49.0, 25.0, 1.2, (16, 22, 46))
        c.circle(48.1, 24.0, 0.72, (242, 246, 255), 0.9)
        for ang in range(0, 360, 60):
            px = 31.2 + 2.3 * math.cos(math.radians(ang))
            py = 22.0 + 2.3 * math.sin(math.radians(ang))
            c.circle(px, py, 1.65, (228, 36, 28))
        c.circle(31.2, 22.0, 1.5, (250, 228, 38))
        c.cel_button(38.6, 58.6, 3.6, (218, 234, 152), (112, 116, 108))
        c.circle(38.6, 58.6, 1.4, (206, 62, 168))
        for qx in (1.5, 6.5, 11.5, 16.5, 21.5, 26.5, 31.5):
            c.rect(qx - 1.3, 57.6, qx + 1.3, 60.4, (250, 250, 248), r=0.35)
        c.add_fabric_grain(c.rect_mask(0.0, 20.0, 34.0, 64.0), strength=3.5, scale_u=1.3, scale_v=1.3, seed=602)
    elif kind == "NCMB":
        # Hombre de Aboda: ojo redondo azul marino nitido exactamente en (54.4, 19.6)
        c.circle(54.4, 19.6, 2.45, (18, 46, 94))
        c.circle(54.4, 19.6, 1.15, (8, 16, 36))
        c.circle(53.6, 18.7, 0.72, (238, 246, 255), 0.88)
        c.add_fabric_grain(c.rect_mask(0.0, 38.0, 48.0, 64.0), strength=4.0, scale_u=1.3, scale_v=1.3, seed=603)
    elif kind == "NCWA":
        # Mujer de Aboda: ojo azul exactamente sobre la posicion real del original (cx=50.4, cy=36.0)
        # Limpiamos suavemente la zona del globo ocular antes de redibujar el ojo limpio (sin doble ojo!)
        scl = c.ellipse_mask(50.2, 36.2, 5.2, 3.8) * smoothstep(33.2, 34.0, c.yy)
        c.blend(scl, (250, 250, 252))
        iris = c.ellipse_mask(50.6, 36.0, 2.65, 2.85) * scl
        c.blend(iris, (22, 62, 134))
        c.blend(c.ellipse_mask(50.6, 36.0, 1.2, 1.3) * iris, (8, 20, 46))
        c.blend(c.ellipse_mask(49.6, 35.0, 0.75, 0.75) * iris, (240, 248, 255), 0.90)
        c.stroke([(45.2, 34.6), (50.4, 33.2), (55.8, 34.4)], 1.05, (108, 78, 52))
        c.stroke([(43.2, 17.2), (49.2, 15.8), (54.8, 18.6), (57.6, 21.6)], 1.75, (88, 66, 46))
        c.cel_button(8.4, 39.6, 1.65, (222, 198, 64), (168, 168, 128), (255, 248, 165))
        c.cel_button(17.8, 39.6, 1.65, (222, 198, 64), (168, 168, 128), (255, 248, 165))
        c.add_fabric_grain(c.rect_mask(0.0, 32.0, 22.0, 64.0), strength=3.4, scale_u=1.3, scale_v=1.3, seed=604)
    return c.finalize("opaque")


# ============================================================================
# GRUPO 5: TREN INICIAL DE MADERA (Train/*/wood.nsbtx)
# ============================================================================

def _paint_wood_planks(
    c: Canvas,
    x0: float,
    y0: float,
    x1: float,
    y1: float,
    plank_splits: Sequence[float],
    vertical: bool = True,
    base_col=(136, 108, 66),
    dark_col=(72, 52, 26),
    hi_col=(168, 138, 92),
    seed: int = 700,
) -> np.ndarray:
    """Pinta tablones de madera cel-shading con veta pintada, biseles y sombra de juntas."""
    m = c.rect_mask(x0, y0, x1, y1)
    if vertical:
        grain = soft_noise(c.H, c.W, 2.2 * c.k, 0.25 * c.k, seed)
        broad = soft_noise(c.H, c.W, 4.0 * c.k, 1.4 * c.k, seed + 13)
        coord = c.xx
    else:
        grain = soft_noise(c.H, c.W, 0.25 * c.k, 2.2 * c.k, seed)
        broad = soft_noise(c.H, c.W, 1.4 * c.k, 4.0 * c.k, seed + 13)
        coord = c.yy

    # Variacion de tono por tablon
    edges = [x0 if vertical else y0] + list(plank_splits) + [x1 if vertical else y1]
    plank_var = np.zeros_like(c.xx)
    seam_d = np.full_like(c.xx, 99.0)
    rng = np.random.default_rng(seed + 31)
    for i in range(len(edges) - 1):
        a, b = edges[i], edges[i + 1]
        in_p = (coord >= a) & (coord < b)
        plank_var = np.where(in_p, float(rng.uniform(-0.08, 0.08)), plank_var)
    for s in plank_splits:
        seam_d = np.minimum(seam_d, np.abs(coord - s))

    base = np.asarray(base_col, np.float32)[None, None, :]
    dk = np.asarray(dark_col, np.float32)[None, None, :]
    hi = np.asarray(hi_col, np.float32)[None, None, :]
    t_grain = np.clip(0.5 + grain * 0.18 + broad * 0.14 + plank_var, 0.0, 1.0)[..., None]
    col = base * (1.0 - np.abs(t_grain - 0.5) * 0.4) + np.where(t_grain > 0.5, hi, dk) * (np.abs(t_grain - 0.5) * 0.52)
    # Juntas oscuras definidas entre tablones + ligero bisel luminoso al lado
    seam_m = smoothstep(0.65, 0.15, seam_d)[..., None]
    col = col * (1.0 - seam_m * 0.65) + dk * (seam_m * 0.65)
    c.blend(m, np.clip(col, 0, 255))
    return m


def paint_train_wheel_wood() -> Image.Image:
    """Rueda de madera del tren inicial (wheel_wood, 139bf5eaad220e0d, 32x32 -> 256x256, 8x, alfa binario)."""
    c = Canvas(32, 32, scale=8, ss=2, bg=(128, 86, 36))
    # Cuarto de rueda centrado en (0, 32) — se espeja 4 veces en el modelo 3D
    dx, dy = c.xx - 0.0, c.yy - 32.0
    rad = np.hypot(dx, dy)
    ang = np.arctan2(-dy, dx)  # 0 a la derecha (abajo), pi/2 arriba

    # Aro exterior de madera (r = 21.0 .. 31.8)
    rim = smoothstep(31.8 + c.aa, 31.8 - c.aa, rad) * smoothstep(20.9 - c.aa, 20.9 + c.aa, rad)
    # Radio horizontal inferior (y = 26.8 .. 32.0, x = 0 .. 22.0)
    spoke_h = c.rect_mask(-1.0, 26.8, 22.5, 33.0)
    # Radio diagonal a ~58 grados desde (0, 32) hasta el aro
    spoke_d = c.stroke_mask([(0.0, 32.0), (13.8, 11.2)], lambda t: 7.4 - 0.8 * t, samples=16) * smoothstep(24.5, 22.5, rad)
    # Cubo central pequeño en (0, 32)
    hub = smoothstep(10.2 + c.aa, 10.2 - c.aa, rad)

    wheel_m = np.clip(np.maximum.reduce([rim, spoke_h, spoke_d, hub]), 0.0, 1.0)

    # Veta de madera curvada a lo largo del aro + veta recta en radios
    wood_hi = np.array([152.0, 106.0, 42.0], np.float32)
    wood_mid = np.array([124.0, 82.0, 32.0], np.float32)
    wood_dk = np.array([76.0, 48.0, 16.0], np.float32)

    n_rad = np.sin(rad * 1.9 + soft_noise(c.H, c.W, 1.5 * c.k, 1.5 * c.k, 710) * 1.4) * 0.5 + 0.5
    rim_col = wood_mid * (1.0 - n_rad[..., None] * 0.35) + wood_hi * (n_rad[..., None] * 0.35)
    # Sombreado de volumen en el aro (claro arriba-izquierda, oscuro en bordes)
    rim_edge = np.maximum(smoothstep(30.4, 31.8, rad), smoothstep(22.2, 20.9, rad))
    rim_col = rim_col * (1.0 - rim_edge[..., None] * 0.55) + wood_dk * (rim_edge[..., None] * 0.55)

    n_sp = soft_noise(c.H, c.W, 1.2 * c.k, 1.2 * c.k, 711) * 0.5 + 0.5
    sp_col = wood_mid * 0.88 + wood_dk * 0.12 + (n_sp[..., None] - 0.5) * 18.0
    # Pintar radios primero y luego aro encima para junta limpia
    c.blend(np.maximum(spoke_h, spoke_d), sp_col)
    # Sombra bajo la union radio-aro
    c.blend(np.maximum(spoke_h, spoke_d) * smoothstep(18.5, 21.5, rad), wood_dk, 0.42)
    c.blend(rim, rim_col)
    # Dos remaches metalicos sutiles en el aro de madera
    for a_deg in (24.0, 66.0):
        rx = 26.2 * math.cos(math.radians(a_deg))
        ry = 32.0 - 26.2 * math.sin(math.radians(a_deg))
        c.circle(rx, ry, 1.15, wood_dk, 0.55)
        c.circle(rx - 0.25, ry - 0.25, 0.6, wood_hi, 0.45)

    c.set_alpha_mask(wheel_m)
    return c.finalize("binary")


def paint_train_loco_wood() -> Image.Image:
    """Locomotora de madera (loco_wood, 2f31721337ae8c6e, 32x64 -> 256x512, 8x, alfa binario en parachoques)."""
    c = Canvas(32, 64, scale=8, ss=2, bg=(128, 102, 64))
    alpha = np.ones((c.H, c.W), dtype=np.float32)

    # Panel derecho (10..32, 0..64): tablones verticales de madera
    pm = _paint_wood_planks(c, 10.0, 0.0, 32.0, 64.0, [14.5, 20.5, 26.5], vertical=True,
                            base_col=(130, 104, 66), dark_col=(66, 48, 24), hi_col=(158, 130, 86), seed=720)
    # Sombra superior bajo techo y sombra inferior
    c.blend(pm * smoothstep(11.0, 0.0, c.yy), (36, 26, 14), 0.52)
    c.blend(pm * smoothstep(58.0, 64.0, c.yy), (42, 30, 16), 0.55)

    # Panel superior izquierdo (0..10, 0..32): hierro forjado gris oscuro con remaches
    iron_m = c.rect_mask(0.0, 0.0, 10.0, 32.0)
    c.blend(iron_m, (64, 62, 72))
    c.add_fabric_grain(iron_m, strength=5.0, scale_u=1.0, scale_v=1.5, seed=721)
    c.rect(7.6, 0.0, 9.2, 32.0, (44, 42, 52))
    c.rect(0.0, 15.2, 10.0, 16.6, (44, 42, 52))

    # Panel medio izquierdo (0..10, 32..48): chapa metalica gris claro
    plate_m = c.rect_mask(0.0, 32.0, 10.0, 48.0)
    px = np.clip(c.xx / 10.0, 0.0, 1.0)[..., None]
    c.blend(plate_m, np.array([154.0, 158.0, 164.0], np.float32) * (1.0 - px * 0.25) + np.array([204.0, 208.0, 214.0], np.float32) * (px * 0.25))
    c.add_fabric_grain(plate_m, strength=3.5, scale_u=1.0, scale_v=1.8, seed=722)

    # Parte inferior izquierda (0..10, 48..64): parachoques/reja naranja con alfa binario
    bumper_area = c.rect_mask(0.0, 48.0, 10.0, 64.0)
    bar_top = c.rect_mask(0.0, 48.0, 10.0, 50.6)
    bar_right = c.rect_mask(7.8, 48.0, 10.0, 64.0)
    bar_diag = c.stroke_mask([(0.5, 63.5), (9.0, 49.5)], 2.3, samples=16) * bumper_area
    bars = np.clip(np.maximum.reduce([bar_top, bar_right, bar_diag]), 0.0, 1.0)
    c.blend(bars, (238, 146, 16))
    c.blend(bars * smoothstep(50.2, 48.2, c.yy), (255, 188, 56), 0.45)
    alpha = np.where(bumper_area > 0.5, bars, alpha)

    c.set_alpha_mask(alpha)
    return c.finalize("binary")


def paint_train_pass_wood() -> Image.Image:
    """Vagon de pasajeros de madera (pass_wood, 54567a0a7e5f6a61, 64x64 -> 512x512, 8x, alfa binario en barandilla)."""
    c = Canvas(64, 64, scale=8, ss=2, bg=(128, 102, 66))
    alpha = np.ones((c.H, c.W), dtype=np.float32)

    # 1) Mitad derecha (32..64, 0..64): tablones verticales de madera del vagon
    pm_l = _paint_wood_planks(c, 32.0, 0.0, 48.0, 64.0, [36.0, 41.0, 45.0], vertical=True,
                              base_col=(140, 114, 74), dark_col=(72, 54, 28), hi_col=(168, 142, 96), seed=730)
    pm_r = _paint_wood_planks(c, 48.0, 0.0, 64.0, 64.0, [53.0, 59.0], vertical=True,
                              base_col=(104, 82, 50), dark_col=(48, 36, 18), hi_col=(132, 106, 68), seed=731)
    c.blend(pm_l * smoothstep(10.0, 0.0, c.yy), (46, 34, 18), 0.48)
    c.blend(pm_r * smoothstep(14.0, 0.0, c.yy), (28, 20, 10), 0.65)
    c.rect(47.4, 0.0, 48.6, 64.0, (46, 34, 18))

    # Ventana con marco de madera y reflejo de cristal (x=54..64, y=13.5..41)
    c.rect(54.2, 13.5, 64.0, 41.0, (148, 94, 34), r=0.4)
    c.rect(55.2, 14.5, 64.0, 40.0, (98, 62, 22))
    glass = c.rect_mask(56.6, 16.5, 64.0, 39.2)
    # Mitad superior izquierda calida (interior), mitad inferior derecha reflejo azul cielo diagonal
    diag = smoothstep(-0.6, 0.6, (c.xx - 56.5) * 1.9 + (c.yy - 32.5))
    warm_g = np.array([188.0, 128.0, 68.0], np.float32) * (1.0 - smoothstep(16.5, 22.0, c.yy)[..., None] * 0.25)
    sky_g = np.array([154.0, 174.0, 186.0], np.float32)
    c.blend(glass, warm_g * (1.0 - diag[..., None]) + sky_g * diag[..., None])
    c.blend(glass * smoothstep(19.5, 16.5, c.yy), (82, 54, 24), 0.55)

    # 2) Cuadrante inferior izquierdo (0..32, 32..64): TECHO AZUL DE LONA ACANALADO
    roof_top = c.rect_mask(0.0, 32.0, 32.0, 39.2)
    roof_main = c.rect_mask(0.0, 39.0, 32.0, 64.0)
    c.blend(roof_top, (28, 46, 76))
    c.blend(roof_main, (64, 94, 140))
    # Costuras / nervaduras verticales del toldo azul
    rib = np.sin(c.xx * (2.0 * math.pi / 4.6)) * 0.5 + 0.5
    c.blend(roof_main, np.array([52.0, 80.0, 124.0], np.float32) * (1.0 - rib[..., None] * 0.35) + np.array([92.0, 124.0, 172.0], np.float32) * (rib[..., None] * 0.35))
    c.blend(roof_top, np.array([22.0, 38.0, 66.0], np.float32) * (1.0 - rib[..., None] * 0.25) + np.array([42.0, 64.0, 100.0], np.float32) * (rib[..., None] * 0.25))
    c.rect(0.0, 38.6, 32.0, 39.6, (20, 34, 58))
    c.add_fabric_grain(np.maximum(roof_top, roof_main), strength=4.5, scale_u=0.8, scale_v=1.6, seed=732)

    # 3) Franja metalica/gris de transicion (x=22..32, y=0..27 y x=0..32, y=27..32)
    c.rect(22.0, 0.0, 32.0, 16.2, (162, 152, 154))
    c.rect(22.0, 0.0, 32.0, 2.0, (48, 44, 46))
    c.rect(22.0, 16.0, 32.0, 27.5, (52, 48, 66))
    c.rect(0.0, 27.2, 32.0, 32.0, (108, 102, 118))
    c.rect(0.0, 27.2, 32.0, 28.4, (64, 58, 76))
    c.add_fabric_grain(c.rect_mask(22.0, 0.0, 32.0, 32.0), strength=3.5, scale_u=1.1, scale_v=1.1, seed=733)

    # 4) Cuadrante superior izquierdo (0..22, 0..27): BARANDILLA DE MADERA CON ALFA BINARIO
    rail_box = c.rect_mask(0.0, 0.0, 22.0, 27.0)
    post = c.rect_mask(15.2, 5.2, 19.0, 26.2, r=0.3)
    finial = c.poly_mask([(17.1, 0.4), (20.8, 3.8), (19.6, 5.6), (14.6, 5.6), (13.4, 3.8)])
    bar = c.stroke_mask([(0.0, 11.2), (6.0, 11.2), (11.5, 9.6), (16.5, 9.2)], 2.6, samples=12) * rail_box
    rail_m = np.clip(np.maximum.reduce([post, finial, bar]), 0.0, 1.0)
    rx = np.clip((c.xx - 15.0) / 4.0, 0.0, 1.0)[..., None]
    rail_col = np.array([154.0, 122.0, 74.0], np.float32) * (1.0 - np.abs(rx - 0.45) * 0.45)
    c.blend(rail_m, rail_col)
    c.blend(finial * smoothstep(5.5, 1.0, c.yy), (196, 162, 104), 0.55)
    c.blend(post * (smoothstep(16.0, 15.2, c.xx) + smoothstep(18.2, 19.0, c.xx)), (68, 48, 22), 0.65)
    c.blend(bar * smoothstep(10.5, 12.2, c.yy), (64, 44, 20), 0.55)
    alpha = np.where(rail_box > 0.5, rail_m, alpha)

    c.set_alpha_mask(alpha)
    return c.finalize("binary")


def paint_train_flat_wood() -> Image.Image:
    """Vagon plataforma de madera (flat_wood, c055f33b8c93ef78, 32x32 -> 256x256, 8x)."""
    c = Canvas(32, 32, scale=8, ss=2, bg=(134, 106, 68))
    # Mitad izquierda: chapas metalicas grises y marco oscuro
    c.rect(0.0, 0.0, 16.0, 16.0, (158, 150, 152))
    c.rect(0.0, 0.0, 16.0, 1.8, (64, 58, 62))
    c.rect(0.0, 9.5, 16.0, 16.0, (132, 124, 128))
    c.rect(0.0, 16.0, 16.0, 28.0, (56, 52, 72))
    c.rect(0.0, 16.0, 16.0, 18.2, (36, 34, 48))
    c.rect(0.0, 27.8, 16.0, 29.2, (118, 90, 56))
    c.rect(0.0, 29.2, 16.0, 32.0, (152, 146, 148))
    c.add_fabric_grain(c.rect_mask(0.0, 0.0, 16.0, 32.0), strength=4.0, scale_u=1.2, scale_v=1.2, seed=740)
    # Mitad derecha: tablones verticales de madera
    pm = _paint_wood_planks(c, 16.0, 0.0, 32.0, 32.0, [20.5, 25.5, 29.5], vertical=True,
                            base_col=(136, 108, 68), dark_col=(72, 52, 26), hi_col=(166, 138, 92), seed=741)
    c.blend(pm * smoothstep(6.0, 0.0, c.yy), (52, 38, 18), 0.42)
    c.blend(pm * smoothstep(26.0, 32.0, c.yy), (56, 40, 20), 0.45)
    return c.finalize("opaque")


def paint_train_cann_wood() -> Image.Image:
    """Canon de madera del tren inicial (cann_wood, eef16c70a56f2065, 64x32 -> 512x256, 8x)."""
    c = Canvas(64, 32, scale=8, ss=2, bg=(136, 108, 68))
    # Duelas horizontales de madera (x=7.5..64)
    pm = _paint_wood_planks(c, 7.5, 0.0, 64.0, 32.0, [15.8], vertical=False,
                            base_col=(142, 114, 72), dark_col=(76, 54, 26), hi_col=(172, 144, 96), seed=750)
    # Sombreado cilindrico superior/inferior del canon
    cyl = smoothstep(6.0, 0.0, c.yy) * 0.35 + smoothstep(26.0, 32.0, c.yy) * 0.32
    c.blend(pm * cyl, (54, 38, 18))
    # Franjas de la boca del canon a la izquierda (gris hierro + naranja vivo + aro oscuro)
    c.rect(0.0, 0.0, 2.8, 32.0, (74, 88, 108))
    c.rect(2.6, 0.0, 6.4, 32.0, (232, 82, 14))
    c.rect(2.6, 6.0, 6.4, 24.0, (248, 102, 24), opacity=0.45)
    c.rect(6.2, 0.0, 8.0, 32.0, (72, 68, 70))
    return c.finalize("opaque")


def paint_train_cargo_wood() -> Image.Image:
    """Carga de troncos de madera (Train/mat/wood, e8718bc6abc02351, 32x32 -> 256x256, 8x, alfa binario)."""
    c = Canvas(32, 32, scale=8, ss=2, bg=(132, 104, 72))
    alpha = np.ones((c.H, c.W), dtype=np.float32)

    # Mitad derecha (16..32, 0..32): corteza vertical de tronco
    pm = _paint_wood_planks(c, 16.0, 0.0, 32.0, 32.0, [20.5, 25.5, 29.0], vertical=True,
                            base_col=(136, 104, 74), dark_col=(68, 46, 28), hi_col=(172, 142, 110), seed=760)
    c.blend(pm * smoothstep(5.5, 0.0, c.yy), (176, 168, 158), 0.35)

    # Cuadrante superior izquierdo (0..16, 0..16): seccion de tronco con anillos concentricos (alfa binario)
    tl_box = c.rect_mask(0.0, 0.0, 16.0, 16.0)
    r_log = np.hypot(c.xx + 2.0, c.yy + 2.0)
    log_m = smoothstep(18.6 + c.aa, 18.6 - c.aa, r_log) * tl_box
    rings = np.sin(r_log * 1.85 + soft_noise(c.H, c.W, 1.2 * c.k, 1.2 * c.k, 761) * 0.7) * 0.5 + 0.5
    log_col = np.array([154.0, 142.0, 126.0], np.float32) * (1.0 - rings[..., None] * 0.4) + np.array([212.0, 204.0, 192.0], np.float32) * (rings[..., None] * 0.4)
    c.blend(log_m, log_col)

    # Cuadrante inferior izquierdo (0..16, 16..32): hoja/lona verde curva (alfa binario)
    bl_box = c.rect_mask(0.0, 16.0, 16.0, 32.0)
    leaf_m = c.ellipse_mask(-1.0, 24.0, 8.6, 8.6) * bl_box
    c.blend(leaf_m, (14, 146, 52))
    c.blend(leaf_m * smoothstep(4.0, 8.5, np.hypot(c.xx + 1.0, c.yy - 24.0)), (8, 96, 32), 0.65)

    left_box = c.rect_mask(0.0, 0.0, 16.0, 32.0)
    alpha = np.where(left_box > 0.5, np.maximum(log_m, leaf_m), alpha)
    c.set_alpha_mask(alpha)
    return c.finalize("binary")


def paint_train_light() -> Image.Image:
    """Haz de luz del faro del tren (light, 17a2f920b5e0e836, 8x16 -> 128x256, 16x, fmt=6 alfa suave)."""
    c = Canvas(8, 16, scale=16, ss=2, bg=(255, 255, 255))
    c.rgb[:] = (255.0, 255.0, 255.0)
    # Degradado vertical suave fiel al original DS (1.0 arriba -> ~0.06 abajo)
    t = np.clip(c.yy / 16.0, 0.0, 1.0)
    a = np.clip((1.0 - t) ** 1.45 * 0.94 + 0.06 * (1.0 - t), 0.0, 1.0)
    c.set_alpha_mask(a)
    return c.finalize("semi")


# ============================================================================
# Registro completo (87 texturas: 30 aceptadas sin tocar + 57 refinadas 4x->8x/16x)
# ============================================================================

REHACER_SPECS: list[tuple[str, int, str]] = [
    # Link cejas (16x16 -> 256x256) y bocas (32x32 -> 256x256) y cuerpos (64x64 -> 512x512)
    ("01034fa8f2c5b582", 16, "opaque"),  # Link_mayuL.0
    ("56663c80e232847c", 16, "opaque"),  # Link_mayuL.1
    ("8365ee616c721dca", 16, "opaque"),  # Link_mayuL.2
    ("609a0372bcc17f8a", 16, "opaque"),  # Link_mayuL.3
    ("996c5b691f7fb4d2", 16, "opaque"),  # Link_mayuR.0
    ("177b87444cb84f97", 16, "opaque"),  # Link_mayuR.1
    ("9bebecb8e34761f5", 16, "opaque"),  # Link_mayuR.2
    ("d44e0a8a31d5cc0a", 16, "opaque"),  # Link_mayuR.3
    ("07dafd8bad11b44f", 8, "opaque"),   # Link_mouth.0
    ("3903654d55f2f3e0", 8, "opaque"),   # Link_mouth.1
    ("7a2e0050eda3f728", 8, "opaque"),   # Link_mouth.2
    ("2bd9d73e080eace2", 8, "opaque"),   # Link_mouth.3
    ("6ddf4e98984c3740", 8, "opaque"),   # Link_mouth.4
    ("93efa63e1b9c611a", 8, "opaque"),   # Link_mouth.5
    ("f3243e05bcab590f", 8, "opaque"),   # mainL
    ("7d4e960234238490", 8, "opaque"),   # main_green
    # Zelda cuerpo, cejas y bocas
    ("0d481d540362b03a", 8, "opaque"),   # zeld_all
    ("2933787b1c47f284", 16, "opaque"),  # zeld_mayuL.0
    ("c309621664c56929", 16, "opaque"),  # zeld_mayuL.1
    ("d465ed16cb8e7957", 16, "opaque"),  # zeld_mayuL.2
    ("995d3d2cc9afe716", 16, "opaque"),  # zeld_mayuL.3
    ("cc783c26a032a2cf", 16, "opaque"),  # zeld_mayuR.0
    ("2e8a1afbc895d186", 16, "opaque"),  # zeld_mayuR.1
    ("cfae9ead8caae574", 16, "opaque"),  # zeld_mayuR.2
    ("492b8444957056f1", 16, "opaque"),  # zeld_mayuR.3
    ("6d4a772e6d4ebb2e", 16, "opaque"),  # zeld_mouth.0
    ("9851e91e7563575e", 16, "opaque"),  # zeld_mouth.1
    ("76bf5bfc9c60e56b", 16, "opaque"),  # zeld_mouth.2
    ("552a7a2c300da5f0", 16, "opaque"),  # zeld_mouth.3
    ("6e139c666f791056", 16, "opaque"),  # zeld_mouth.4
    ("38b3bdf7210ecf52", 16, "opaque"),  # zeld_mouth.5
    ("841eba4ac1450760", 16, "opaque"),  # zeld_mouth.6
    ("eb8a65c38edff9a5", 16, "opaque"),  # zeld_mouth.7
    # Alfonzo (SIRO), Niko (NICO) y aldeanos de Aboda (NCCA..NCWA)
    ("369da65338a0bf5e", 8, "opaque"),   # siro_all
    ("32b41bf90275dc32", 8, "opaque"),   # siro_eye.0
    ("2cb6d9c4906d5630", 8, "opaque"),   # siro_eye.1
    ("dd1d865f7c642fb3", 8, "opaque"),   # siro_eye.2
    ("bc2109c2832fc21a", 16, "opaque"),  # siro_mouth.0
    ("31b87e340b0c4e7a", 16, "opaque"),  # siro_mouth.1
    ("060938a26659064b", 8, "opaque"),   # nico
    ("d45a1866dc87bf17", 8, "opaque"),   # nico_eye.0
    ("ac4f6c217ed70ee9", 8, "opaque"),   # nico_eye.1
    ("985e7f4db9e8f2d6", 8, "opaque"),   # nico_mouth.0
    ("2d00aa5ebe04c125", 8, "opaque"),   # nico_mouth.1
    ("95f4afaf0c63f56d", 8, "opaque"),   # nico_mouth.2
    ("10d26e2383998c62", 8, "opaque"),   # nico_mouth.3
    ("c01f93423e84f4c3", 8, "opaque"),   # NCCA
    ("bda564e2e0dc86e0", 8, "opaque"),   # NCCB
    ("9a5529084775c0f2", 8, "opaque"),   # NCMB
    ("26b541dc2e4bfb64", 8, "opaque"),   # NCWA
    # Tren inicial de madera (light 17a2f920b5e0e836 excluida: degradado uniforme sin mejora visual apreciable sobre 4x)
    ("2f31721337ae8c6e", 8, "binary"),   # loco_wood
    ("139bf5eaad220e0d", 8, "binary"),   # wheel_wood
    ("54567a0a7e5f6a61", 8, "binary"),   # pass_wood
    ("c055f33b8c93ef78", 8, "opaque"),   # flat_wood
    ("eef16c70a56f2065", 8, "opaque"),   # cann_wood
    ("e8718bc6abc02351", 8, "binary"),   # cargo wood
]
REHACER_SET = {h for h, _, _ in REHACER_SPECS}


def build_jobs(tex_dir: Path) -> list[tuple[str, Callable[[], Image.Image]]]:
    jobs: list[tuple[str, Callable[[], Image.Image]]] = [
        # --- ACEPTADAS (sin cambios): ojos Link, Link_D_eye, ojos Zelda, armas, drivers, zeld_all_dm ---
        ("469b7a08c6724eb7", lambda: paint_link_eye(0)),
        ("00b43624ed983abf", lambda: paint_link_eye(1)),
        ("d8e0f1563be9d8d4", lambda: paint_link_eye(2)),
        ("b75b2e3c9845efc1", lambda: paint_link_eye(3)),
        ("af61c8a346c260bf", lambda: paint_link_eye(4)),
        ("9876e3916c83760f", lambda: paint_link_eye(5)),
        ("e2c8f7dc805f7e3a", lambda: paint_link_eye(6)),
        ("60a7f9acda55f550", lambda: paint_link_eye(7)),
        ("1d61c69e520c6fcd", lambda: paint_link_eye(8)),
        ("481302cabf07039f", paint_link_driver_eye),
        ("e8938c8ffaa36c46", lambda: paint_zelda_eye(0)),
        ("2f8c816912c5f26e", lambda: paint_zelda_eye(1)),
        ("5aae25ec68fe2ce4", lambda: paint_zelda_eye(2)),
        ("9340675b3da21a04", lambda: paint_zelda_eye(3)),
        ("e8737b44355a3ec3", lambda: paint_zelda_eye(4)),
        ("ca34c9ae9f8e132e", lambda: paint_zelda_eye(5)),
        ("53e74569a76c306f", lambda: paint_zelda_eye(6)),
        ("4f15b3493f7fc83c", lambda: paint_zelda_eye(7)),
        ("adf9e8d84d2f7595", lambda: paint_zelda_eye(8)),
        ("dae737db2bcfb077", lambda: paint_zelda_eye(9)),
        ("0118bfea1900f1d3", lambda: paint_zelda_eye(10)),
        ("938f0f3c10639536", lambda: refine_from_base(tex_dir, "938f0f3c10639536", 16, 32, 8, "opaque", 3.5, 301).finalize("opaque")),
        ("09f847de2bfc449c", lambda: refine_from_base(tex_dir, "09f847de2bfc449c", 16, 32, 8, "opaque", 3.0, 302).finalize("opaque")),
        ("3165af521ea3d19e", lambda: refine_from_base(tex_dir, "3165af521ea3d19e", 16, 32, 8, "opaque", 3.5, 303).finalize("opaque")),
        ("3e6f1467e7e18dae", lambda: refine_from_base(tex_dir, "3e6f1467e7e18dae", 16, 32, 8, "opaque", 3.5, 304).finalize("opaque")),
        ("ff04015f54e43be9", lambda: refine_from_base(tex_dir, "ff04015f54e43be9", 32, 16, 8, "opaque", 3.0, 305).finalize("opaque")),
        ("787bef3358d9b535", lambda: refine_from_base(tex_dir, "787bef3358d9b535", 8, 32, 8, "binary", 3.0, 306).finalize("binary")),
        ("30dc79f4c4bcb6e5", lambda: refine_from_base(tex_dir, "30dc79f4c4bcb6e5", 8, 32, 8, "binary", 3.0, 307).finalize("binary")),
        ("b4caabb78814c8d9", lambda: refine_from_base(tex_dir, "b4caabb78814c8d9", 32, 16, 8, "opaque", 3.0, 308).finalize("opaque")),
        ("98c79dc462c2c4ef", lambda: paint_zelda_body(tex_dir, "98c79dc462c2c4ef", True)),
    ]
    # --- REFINADAS 4x->8x/16x CON LIMPIEZA DE CONTORNOS Y FIDELIDAD DS ---
    for h, sc, am in REHACER_SPECS:
        jobs.append((h, lambda h=h, sc=sc, am=am: refine_cel_hd(tex_dir, h, scale=sc, alpha_mode=am)))
    return jobs


def _run_one(args: tuple[str, str, str]) -> str:
    tex_dir_s, out_dir_s, huella = args
    jobs = dict(build_jobs(Path(tex_dir_s)))
    im = jobs[huella]()
    im.save(Path(out_dir_s) / f"{huella}.png")
    return huella


def main() -> None:
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    flags = {a for a in sys.argv[1:] if a.startswith("--")}
    if len(args) < 2:
        print("Uso: personajes.py <carpeta textures> <salida> [lista de huellas] [--solo-rehacer]")
        sys.exit(1)
    tex_dir = Path(args[0])
    out_dir = Path(args[1])
    out_dir.mkdir(parents=True, exist_ok=True)
    jobs = build_jobs(tex_dir)
    if len(args) > 2:  # tercer argumento: archivo con las huellas que se quieren
        quiere = set(Path(args[2]).read_text().split())
        jobs = [(h, fn) for h, fn in jobs if h in quiere]
    if "--solo-rehacer" in flags:
        jobs = [(h, fn) for h, fn in jobs if h in REHACER_SET]
    tasks = [(str(tex_dir), str(out_dir), h) for h, _ in jobs]
    with Pool(cuantos(4, .8)) as pool:
        done = pool.map(_run_one, tasks)
    print(f"{len(done)} texturas HD de personajes generadas en {out_dir}")


if __name__ == "__main__":
    main()
