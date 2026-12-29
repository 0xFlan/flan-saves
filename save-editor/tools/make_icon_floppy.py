#!/usr/bin/env python3
"""Render the Save Editor icon: a 3D floppy disk with a flan sticker.

A small signed-distance ray marcher in numpy (no 3D software needed).
Writes a 512x512 RGBA PNG (PS5 icon0.png size).

Usage: python3 make_icon_floppy.py OUTPUT.png [--size 512] [--ss 2]
"""
import math
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

# ---------------------------------------------------------------------------
# Flan sticker texture (label is 72 x 54 mm -> 1440 x 1080 px)
# ---------------------------------------------------------------------------

def flan_emoji(size):
    """Glossy flan (custard pudding) drawn with smooth shading, emoji style."""
    n = size
    ys, xs = np.mgrid[0:n, 0:n].astype(np.float32) / n
    rgba = np.zeros((n, n, 4), np.float32)

    def over(col, a):
        a = np.clip(a, 0, 1)[..., None]
        rgba[..., :3] = rgba[..., :3] * (1 - a) + col * a
        rgba[..., 3:] = rgba[..., 3:] * (1 - a) + a

    def soft(d, px=1.5):
        return np.clip(0.5 - d * n / px, 0, 1)

    cx = 0.5
    # plate
    pd = np.sqrt(((xs - cx) / 0.47) ** 2 + ((ys - 0.80) / 0.115) ** 2) - 1
    plate = np.zeros((n, n, 3), np.float32) + np.array([0.80, 0.86, 0.94])
    plate += (0.18 * np.clip(1 - (ys - 0.70) / 0.2, 0, 1))[..., None]
    over(np.clip(plate, 0, 1), soft(pd * 0.115))
    inner = np.sqrt(((xs - cx) / 0.37) ** 2 + ((ys - 0.785) / 0.075) ** 2) - 1
    over(np.array([0.95, 0.97, 1.0]), soft(inner * 0.075) * 0.9)
    # custard body: truncated cone with rounded silhouette
    top, bot = 0.36, 0.78
    t = np.clip((ys - top) / (bot - top), 0, 1)
    half = 0.25 + 0.085 * t
    inside = (ys > top) & (ys < bot)
    dx = np.abs(xs - cx) - half
    body_mask = soft(dx) * ((ys >= top) & (ys <= bot + 0.03))
    bottom_ell = np.sqrt(((xs - cx) / (half + 0.0001)) ** 2 + ((ys - bot) / 0.05) ** 2) - 1
    body_mask = np.maximum(body_mask * (ys <= bot), soft(bottom_ell * 0.05) * (ys > bot - 0.06))
    u = np.clip((xs - cx) / half, -1, 1)  # -1 left .. 1 right
    shade = 0.5 + 0.5 * np.cos((u + 0.45) * 1.25)  # light from the left
    base = np.array([1.0, 0.80, 0.30])
    dark = np.array([0.86, 0.52, 0.10])
    col = dark[None, None] + (base - dark)[None, None] * shade[..., None]
    col *= (0.92 + 0.08 * (1 - t))[..., None]
    over(col, body_mask)
    # glossy vertical highlight on the body
    hl = np.exp(-((u + 0.55) / 0.12) ** 2) * (ys > top + 0.05) * (ys < bot - 0.06)
    over(np.array([1.0, 0.97, 0.85]), hl * 0.75 * body_mask)
    # caramel top (ellipse) + drips
    te = np.sqrt(((xs - cx) / 0.255) ** 2 + ((ys - top) / 0.075) ** 2) - 1
    car_mask = soft(te * 0.075)
    drips = np.zeros_like(xs)
    for ox, length, wdt in [(-0.19, 0.11, 0.035), (-0.09, 0.07, 0.03), (0.0, 0.15, 0.04),
                            (0.10, 0.09, 0.032), (0.19, 0.12, 0.034)]:
        x0 = cx + ox
        lane = soft(np.abs(xs - x0) - wdt) * (ys > top) * (ys < top + length)
        tip = soft(np.sqrt((xs - x0) ** 2 + (ys - (top + length)) ** 2) - wdt)
        drips = np.maximum(drips, np.maximum(lane, tip))
    drips *= body_mask > 0.01
    caramel_mask = np.maximum(car_mask, drips)
    cr = np.sqrt(((xs - cx + 0.06) / 0.25) ** 2 + ((ys - top + 0.01) / 0.08) ** 2)
    car_col = np.array([0.36, 0.14, 0.04])[None, None] + np.array([0.30, 0.16, 0.05])[None, None] \
        * np.clip(1 - cr, 0, 1)[..., None]
    over(car_col, caramel_mask)
    # caramel specular highlight
    sh = np.sqrt(((xs - cx + 0.09) / 0.09) ** 2 + ((ys - top + 0.025) / 0.022) ** 2) - 1
    over(np.array([1.0, 0.86, 0.66]), soft(sh * 0.022, 3) * 0.85)
    sh2 = np.sqrt(((xs - cx - 0.12) / 0.03) ** 2 + ((ys - top + 0.01) / 0.012) ** 2) - 1
    over(np.array([1.0, 0.86, 0.66]), soft(sh2 * 0.012, 3) * 0.6)
    img = Image.fromarray((np.clip(rgba, 0, 1) * 255).astype(np.uint8), "RGBA")
    return img


def flan_label(w=1440, h=1080):
    img = Image.new("RGB", (w, h), (247, 243, 233))
    d = ImageDraw.Draw(img)
    # Ruled writing lines and a red top rule, like a real floppy label.
    d.rectangle([0, 0, w, 70], fill=(236, 92, 74))
    for y in range(150, 330, 58):
        d.line([(70, y), (w - 70, y)], fill=(176, 196, 222), width=5)

    # Die-cut flan sticker in a glossy emoji-like style (original drawing).
    cx, cy = w // 2, int(h * 0.63)
    flan = flan_emoji(930)
    fw, fh = flan.size
    sticker = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    # white die-cut border around the shape
    alpha = flan.split()[3]
    border = alpha.filter(ImageFilter.MaxFilter(41)).filter(ImageFilter.GaussianBlur(2))
    white = Image.new("RGBA", flan.size, (255, 255, 255, 255))
    white.putalpha(border)
    sticker.alpha_composite(white, (cx - fw // 2, cy - fh // 2))
    sticker.alpha_composite(flan, (cx - fw // 2, cy - fh // 2))
    # light sheen across the sticker
    sheen = Image.new("L", (w, h), 0)
    ImageDraw.Draw(sheen).polygon([(cx - fw // 2, cy - fh * 0.05), (cx - fw * 0.05, cy - fh // 2),
                                   (cx + fw * 0.08, cy - fh // 2), (cx - fw // 2, cy + fh * 0.1)], fill=55)
    from PIL import ImageChops
    full_alpha = Image.new("L", (w, h), 0)
    full_alpha.paste(border, (cx - fw // 2, cy - fh // 2))
    sheen = ImageChops.multiply(sheen.filter(ImageFilter.GaussianBlur(28)), full_alpha)
    sticker.paste((255, 255, 255, 255), (0, 0), sheen)

    # Sticker drop shadow onto the paper.
    alpha = sticker.split()[3]
    shadow = Image.new("RGBA", (w, h), (60, 40, 30, 0))
    shadow.putalpha(alpha.filter(ImageFilter.GaussianBlur(10)).point(lambda v: int(v * 0.35)))
    base = img.convert("RGBA")
    base.alpha_composite(shadow, (6, 10))
    base.alpha_composite(sticker)
    # sRGB -> linear for shading
    return (np.asarray(base.convert("RGB"), dtype=np.float32) / 255.0) ** 2.2


# ---------------------------------------------------------------------------
# SDF scene (millimetres; floppy centred at origin, front face +z)
# ---------------------------------------------------------------------------

def sd_round_box(p, center, half, r):
    q = np.abs(p - center) - (np.asarray(half) - r)
    outside = np.linalg.norm(np.maximum(q, 0.0), axis=-1)
    inside = np.minimum(np.max(q, axis=-1), 0.0)
    return outside + inside - r


def sd_box(p, center, half):
    return sd_round_box(p, center, half, 0.0)


T_BODY = 1.65  # half thickness

SHUTTER_C = np.array([-3.0, 33.0, 0.0])
SHUTTER_H = (25.0, 14.2, T_BODY + 0.32)
WINDOW_C = np.array([3.0, 36.0, 0.0])
WINDOW_H = (5.2, 9.6, 4.0)
LABEL_C = np.array([0.0, -17.5, T_BODY + 0.05])
LABEL_H = (36.0, 27.0, 0.09)
WP_C = np.array([-39.0, -41.0, 0.0])


def scene(p):
    body = sd_round_box(p, np.zeros(3), (45.0, 47.0, T_BODY), 1.4)
    # cut corner (top-right)
    body = np.maximum(body, (p[..., 0] + p[..., 1]) * 0.70710678 - 62.0)
    # shutter recess on both faces
    recess = sd_box(p, np.array([-3.0, 33.0, 0.0]), (26.5, 15.2, 4.0))
    recess_depth = np.abs(p[..., 2]) - (T_BODY - 0.45)
    body = np.maximum(body, -np.maximum(recess, recess_depth))
    # write-protect hole
    body = np.maximum(body, -sd_box(p, WP_C, (2.6, 2.9, 4.0)))
    shutter = sd_round_box(p, SHUTTER_C, SHUTTER_H, 0.35)
    shutter = np.maximum(shutter, -sd_box(p, WINDOW_C, WINDOW_H))
    shutter = np.maximum(shutter, -sd_box(p, np.array([-3.0, 33.0, 0.0]), (24.4, 13.4, T_BODY - 0.1)))
    # thin hollow shutter: keep only the two outer plates and the top fold
    label = sd_round_box(p, LABEL_C, LABEL_H, 0.06)
    d = np.minimum(np.minimum(body, shutter), label)
    mat = np.where(d == body, 0, np.where(d == shutter, 1, 2))
    return d, mat


def normal(p):
    e = 0.02
    n = np.stack([
        scene(p + np.array([e, 0, 0]))[0] - scene(p - np.array([e, 0, 0]))[0],
        scene(p + np.array([0, e, 0]))[0] - scene(p - np.array([0, e, 0]))[0],
        scene(p + np.array([0, 0, e]))[0] - scene(p - np.array([0, 0, e]))[0],
    ], axis=-1)
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)


def rot(ax, ay, az):
    cx, sx = math.cos(ax), math.sin(ax)
    cy, sy = math.cos(ay), math.sin(ay)
    cz, sz = math.cos(az), math.sin(az)
    rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
    ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
    return rz @ ry @ rx


def sky(dirs):
    """Simple studio environment for reflections."""
    y = dirs[..., 1]
    top = np.array([0.95, 0.93, 1.0])
    mid = np.array([0.42, 0.40, 0.55])
    low = np.array([0.08, 0.07, 0.14])
    t = np.clip(y * 0.5 + 0.5, 0, 1)[..., None]
    col = np.where(t > 0.5, mid + (top - mid) * np.clip((t - 0.5) * 2, 0, 1) ** 1.5, low + (mid - low) * (t * 2))
    # a bright softbox strip
    strip = np.exp(-((dirs[..., 0] + 0.35) / 0.18) ** 2) * np.clip(y, 0, 1)
    return col + strip[..., None] * 1.6


def render(size=512, ss=2):
    n = size * ss
    label_tex = flan_label()

    # Camera: perspective looking down -z; object rotated for a 3/4 view.
    R = rot(math.radians(-24), math.radians(-30), math.radians(24))
    Rinv = R.T
    cam = np.array([0.0, 0.0, 284.0])
    fov = math.radians(26.0)
    js, is_ = np.meshgrid(np.arange(n), np.arange(n))
    u = ((js + 0.5) / n * 2 - 1) * math.tan(fov / 2)
    v = (1 - (is_ + 0.5) / n * 2) * math.tan(fov / 2)
    dirs = np.stack([u + 0.005, v + 0.01, -np.ones_like(u)], axis=-1)
    dirs /= np.linalg.norm(dirs, axis=-1, keepdims=True)
    # transform rays into object space
    ro = (Rinv @ cam).reshape(1, 1, 3) + np.zeros((n, n, 3))
    rd = dirs @ R  # (R^T d) per pixel

    t = np.full((n, n), 150.0)
    hit = np.zeros((n, n), bool)
    alive = np.ones((n, n), bool)
    for _ in range(140):
        p = ro + rd * t[..., None]
        d, _m = scene(p)
        newly = alive & (d < 0.004)
        hit |= newly
        alive &= ~newly
        t = np.where(alive, t + d * 0.9, t)
        alive &= t < 380.0
        if not alive.any():
            break

    p = ro + rd * t[..., None]
    _, mat = scene(p)
    nrm = normal(p)
    # back to camera space for lighting
    nw = nrm @ R.T
    pw = p @ R.T
    view = -dirs

    def light_dir(x, y, z):
        v_ = np.array([x, y, z], float)
        return v_ / np.linalg.norm(v_)

    key = light_dir(-0.55, 0.75, 0.55)
    rim = light_dir(0.8, 0.25, -0.4)
    fill = light_dir(0.6, -0.2, 0.75)

    # soft shadow for key light (march in object space)
    key_obj = Rinv @ key
    sh = np.ones((n, n))
    ts = np.full((n, n), 0.08)
    for _ in range(40):
        q = p + nrm * 0.01 + key_obj * ts[..., None]
        d, _m = scene(q)
        sh = np.minimum(sh, np.clip(10.0 * d / ts, 0, 1))
        ts += np.clip(d, 0.05, 2.0)
    sh = np.clip(sh, 0.0, 1.0)

    # ambient occlusion
    ao = np.zeros((n, n))
    for k in range(1, 6):
        h = 0.12 * k
        d, _m = scene(p + nrm * h)
        ao += (h - d) / (2 ** k)
    ao = np.clip(1.0 - 3.0 * ao, 0.25, 1.0)

    # base colours
    base = np.zeros((n, n, 3))
    plastic = np.array([0.018, 0.030, 0.085])  # deep navy plastic (linear)
    base[mat == 0] = plastic
    # magnetic disk seen through the shutter window
    in_window = (np.abs(p[..., 0] - WINDOW_C[0]) < WINDOW_H[0]) & (np.abs(p[..., 1] - WINDOW_C[1]) < WINDOW_H[1])
    disk = (mat == 0) & in_window
    base[disk] = np.array([0.20, 0.12, 0.08])
    base[mat == 1] = np.array([0.80, 0.82, 0.86])  # aluminium
    # label texture (front face only)
    lu = (p[..., 0] - (LABEL_C[0] - LABEL_H[0])) / (2 * LABEL_H[0])
    lv = 1.0 - (p[..., 1] - (LABEL_C[1] - LABEL_H[1])) / (2 * LABEL_H[1])
    lab = mat == 2
    tx = np.clip((lu * (label_tex.shape[1] - 1)).astype(int), 0, label_tex.shape[1] - 1)
    ty = np.clip((lv * (label_tex.shape[0] - 1)).astype(int), 0, label_tex.shape[0] - 1)
    base[lab] = label_tex[ty[lab], tx[lab]]
    # the slider in the write-protect hole
    wp = (mat == 0) & (np.abs(p[..., 0] - WP_C[0]) < 2.7) & (np.abs(p[..., 1] - WP_C[1]) < 3.0)
    base[wp] = np.array([0.02, 0.02, 0.03])

    ndl = np.clip((nw * key).sum(-1), 0, 1)
    ndf = np.clip((nw * fill).sum(-1), 0, 1)
    ndr = np.clip((nw * rim).sum(-1), 0, 1)
    half = key + view
    half /= np.linalg.norm(half, axis=-1, keepdims=True)
    ndh = np.clip((nw * half).sum(-1), 0, 1)

    refl = dirs - 2 * (dirs * nw).sum(-1, keepdims=True) * nw
    env = sky(refl)
    fres = 0.04 + 0.96 * (1 - np.clip((nw * view).sum(-1), 0, 1)) ** 5

    col = base * (0.10 * ao[..., None] + 1.15 * (ndl * sh)[..., None] + 0.22 * ndf[..., None]) \
        + 0.22 * (ndr ** 2)[..., None] * np.array([0.55, 0.6, 1.0])
    # materials: plastic gloss, brushed metal, satin paper
    spec_plastic = (ndh ** 90) * sh * 0.9
    gloss = np.where(mat == 1, 0.0, np.where(mat == 2, 0.12, 1.0))
    col += (spec_plastic * gloss)[..., None]
    col += (fres * np.where(mat == 0, 0.45, np.where(mat == 2, 0.06, 0.0)))[..., None] * env * 0.5
    # clear-coat gloss on the plastic: reflect the studio softbox
    clear = np.where(mat == 0, 0.07, np.where(mat == 2, 0.03, 0.0))
    col += clear[..., None] * env * (0.15 + 0.85 * fres[..., None])
    # metal: mostly reflection, tinted
    metal = mat == 1
    brushed = 1.0 + 0.025 * np.sin(p[..., 0] * 23.0)
    col[metal] = (env[metal] * 0.55 * base[metal] + base[metal] * 0.35 * ndl[metal, None] * sh[metal, None]) \
        * (ao[metal, None]) * brushed[metal, None] + (ndh[metal] ** 40 * sh[metal] * 0.8)[:, None]

    col = np.clip(col, 0, None)
    # tone map + gamma
    col = col / (1 + col * 0.25)
    col = np.clip(col, 0, 1) ** (1 / 2.2)

    rgba = np.zeros((n, n, 4))
    rgba[..., :3] = col
    rgba[..., 3] = hit.astype(float)
    return rgba


def compose(rgba, size):
    """Transparent tile: the disk plus a faint soft shadow."""
    n = rgba.shape[0]
    obj = Image.fromarray((rgba * 255).astype(np.uint8), "RGBA")
    base = Image.new("RGBA", obj.size, (0, 0, 0, 0))
    alpha = obj.split()[3]
    shadow = Image.new("RGBA", obj.size, (0, 0, 0, 0))
    shadow.putalpha(alpha.filter(ImageFilter.GaussianBlur(n * 0.025)).point(lambda v: int(v * 0.35)))
    base.alpha_composite(shadow, (int(n * 0.015), int(n * 0.035)))
    base.alpha_composite(obj)
    return base.resize((size, size), Image.LANCZOS)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "icon0.png"
    size = 512
    ss = 2
    if "--size" in sys.argv:
        size = int(sys.argv[sys.argv.index("--size") + 1])
    if "--ss" in sys.argv:
        ss = int(sys.argv[sys.argv.index("--ss") + 1])
    img = compose(render(size, ss), size)
    img.save(out)
    print("wrote", out, img.size)


if __name__ == "__main__":
    main()
