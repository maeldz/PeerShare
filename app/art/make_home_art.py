"""Draws PeerShare's PS5 home-screen art and writes it as the console reads it.

    python3 app/art/make_home_art.py        (from PeerShare/, with numpy and Pillow; needs rsvg-convert)

Hovering an app on the PS5 home screen shows sce_sys/pic0.dds behind it; pic1.dds is the splash shown until the app
draws its first frame. Both are 3840x2160 BC7 textures in a DDS file with a DX10 header and one mip level. This
writes sce_sys/pic0.dds and pic1.dds, and 1920x1080 PNG copies (pic0.png, pic1.png) for everything that wants a PNG.

The art is drawn from the logo in media/splash-source.svg (the two controllers and the exchange arrows) on the app's
canvas color. The BC7 encoder (encode_bc7 and the DDS writer) is adapted from Jobee'sLair's
packaging/brand/make_home_art.py (GPL-3.0, Copyright (C) 2026 JVK3R), as Pillow cannot write BC7.
"""
import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

APP = Path(__file__).resolve().parent.parent
W, H = 3840, 2160
CANVAS, BLUE, WHITE = "#05070d", "#008aff", "#ffffff"

PAD = ("M0 -171 H66 C94 -171 83 -198 146 -198 C206 -198 230 -157 260 -76 C309 56 312 198 240 198 C166 198 174 72 80 72 "
       "H-80 C-174 72 -166 198 -240 198 C-312 198 -309 56 -260 -76 C-230 -157 -206 -198 -146 -198 C-83 -198 -94 -171 -66 -171 Z")
HOLES = ('<rect x="-163" y="-117" width="46" height="138" rx="17"/><rect x="-209" y="-71" width="138" height="46" rx="17"/>'
         '<circle cx="142" cy="-96" r="25"/><circle cx="94" cy="-48" r="25"/><circle cx="190" cy="-48" r="25"/>'
         '<circle cx="142" cy="0" r="25"/>')
ARC = "M164 -362 A167 167 0 0 1 331 -195 V-146"
HEAD = "M255 -149 H407 Q429 -149 414 -129 L343 -36 Q331 -20 319 -36 L248 -129 Q233 -149 255 -149Z"


def pad(x, y, color, key):
    """A controller whose buttons are cut out, so whatever lies behind shows through them."""
    return (f'<mask id="m{key}"><g transform="translate({x} {y})"><path fill="#fff" d="{PAD}"/><g fill="#000">{HOLES}</g></g></mask>'
            f'<rect x="-600" y="-600" width="1200" height="1200" fill="{color}" mask="url(#m{key})"/>')


def arrow(color, turn):
    return (f'<g transform="rotate({turn})"><path d="{ARC}" fill="none" stroke="{color}" stroke-width="69" stroke-linecap="round"/>'
            f'<path d="{HEAD}" fill="{color}"/></g>')


def solid_pad(x, y, color, holes):
    """A controller with its buttons in a flat color, as on the icon: nothing behind shows through."""
    return f'<g transform="translate({x} {y})"><path fill="{color}" d="{PAD}"/><g fill="{holes}">{HOLES}</g></g>'


def logo(key):
    return pad(-205, -219, WHITE, f"w{key}") + pad(205, 219, BLUE, f"b{key}") + arrow(WHITE, 0) + arrow(BLUE, 180)


def solid_logo():
    return solid_pad(-205, -219, WHITE, CANVAS) + solid_pad(205, 219, BLUE, CANVAS) + arrow(WHITE, 0) + arrow(BLUE, 180)


def wordmark():
    """'PeerShare' in curves, the group of the source SVG as it is (drawn in its 1920x1080 frame)."""
    source = (APP / "media/splash-source.svg").read_text()
    start = source.index('<g fill="white" transform="translate(960 744)')
    return source[start:source.index("</g>", start) + 4]


def pic0():
    """Behind the app on the home screen: the logo large on the right, with a soft halo, on the splash's flat canvas
    color, leaving the left and the bottom (where the console draws the tiles and the title) dark."""
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">
  <defs>
    <radialGradient id="glow" cx="2720" cy="1040" r="1500" gradientUnits="userSpaceOnUse">
      <stop offset="0" stop-color="{BLUE}" stop-opacity="0.34"/><stop offset="0.45" stop-color="{BLUE}" stop-opacity="0.12"/>
      <stop offset="1" stop-color="{BLUE}" stop-opacity="0"/></radialGradient>
    <radialGradient id="fade" cx="2720" cy="1040" r="1700" gradientUnits="userSpaceOnUse">
      <stop offset="0" stop-color="#fff" stop-opacity="1"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></radialGradient>
    <linearGradient id="floor" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0.7" stop-color="{CANVAS}" stop-opacity="0"/><stop offset="1" stop-color="{CANVAS}" stop-opacity="0.75"/></linearGradient>
    <pattern id="dots" width="72" height="72" patternUnits="userSpaceOnUse"><circle cx="36" cy="36" r="3.2" fill="#9fc8ff"/></pattern>
    <mask id="dotfade"><rect width="{W}" height="{H}" fill="url(#fade)"/></mask>
    <filter id="blur" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="70"/></filter>
  </defs>
  <rect width="{W}" height="{H}" fill="{CANVAS}"/>
  <g transform="translate(2720 1040) scale(1.5)" filter="url(#blur)" opacity="0.35">{logo("glow")}</g>
  <g transform="translate(2720 1040) scale(1.5)">{solid_logo()}</g>
</svg>'''


def pic1():
    """Until the app's first frame: the same picture the app's splash starts on, logo and wordmark centered."""
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 1920 1080">
  <rect width="1920" height="1080" fill="{CANVAS}"/>
  <g transform="translate(960 464) scale(.36)">{logo("splash")}</g>
  {wordmark()}
</svg>'''


def render(svg):
    with tempfile.TemporaryDirectory() as tmp:
        src, out = Path(tmp, "art.svg"), Path(tmp, "art.png")
        src.write_text(svg)
        subprocess.run(["rsvg-convert", "-w", str(W), "-h", str(H), "-o", str(out), str(src)], check=True)
        return Image.open(out).convert("RGB")


# ---- BC7, mode 6 (adapted from Jobee'sLair, GPL-3.0) -----------------------------------------------------------------

WEIGHTS = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64], np.float32) / 64.0


def blocks_of(rgb):
    h, w, _ = rgb.shape
    return rgb.reshape(h // 4, 4, w // 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 3).astype(np.float32)


def best_indices(px, e0, e1):
    """Index (0-15) of the nearest of the 16 colors between the endpoints, for every pixel of every block."""
    pal = e0[:, None, :] * (1 - WEIGHTS)[None, :, None] + e1[:, None, :] * WEIGHTS[None, :, None]
    out = np.empty(px.shape[:2], np.uint8)
    for lo in range(0, len(px), 65536):
        sl = slice(lo, lo + 65536)
        out[sl] = ((px[sl, :, None, :] - pal[sl, None, :, :]) ** 2).sum(-1).argmin(-1)
    return out


def quantize(e):
    """Mode 6 shares one p-bit per endpoint between color and alpha; alpha is 255, which needs both p-bits set, so the
    color endpoints are the odd 8-bit values (7 bits of precision per channel)."""
    v7 = np.clip(np.rint((e - 1) / 2.0), 0, 127)
    return v7.astype(np.uint8), (v7 * 2 + 1).astype(np.float32)


def encode_bc7(rgb):
    px = blocks_of(rgb)
    n = len(px)
    mean = px.mean(1, keepdims=True)
    cen = px - mean
    cov = np.einsum("nki,nkj->nij", cen, cen)
    axis = np.tile(np.array([0.58, 0.58, 0.58], np.float32), (n, 1))  # principal axis by power iteration
    for _ in range(6):
        axis = np.einsum("nij,nj->ni", cov, axis)
        axis /= np.linalg.norm(axis, axis=1, keepdims=True) + 1e-9
    proj = np.einsum("nki,ni->nk", cen, axis)
    e0 = mean[:, 0] + axis * proj.min(1, keepdims=True)
    e1 = mean[:, 0] + axis * proj.max(1, keepdims=True)
    for _ in range(3):  # quantize, index, then refit the endpoints to the indices by least squares
        _, r0 = quantize(np.clip(e0, 0, 255))
        _, r1 = quantize(np.clip(e1, 0, 255))
        w = WEIGHTS[best_indices(px, r0, r1)]
        a, b, c = ((1 - w) ** 2).sum(1), ((1 - w) * w).sum(1), (w ** 2).sum(1)
        det = a * c - b * b
        ok = np.abs(det) > 1e-6
        r_a = np.einsum("nk,nkc->nc", 1 - w, px)
        r_b = np.einsum("nk,nkc->nc", w, px)
        e0 = np.where(ok[:, None], (c[:, None] * r_a - b[:, None] * r_b) / np.where(ok, det, 1)[:, None], e0)
        e1 = np.where(ok[:, None], (a[:, None] * r_b - b[:, None] * r_a) / np.where(ok, det, 1)[:, None], e1)
    q0, r0 = quantize(np.clip(e0, 0, 255))
    q1, r1 = quantize(np.clip(e1, 0, 255))
    idx = best_indices(px, r0, r1)
    # The first pixel's index keeps its top bit clear: when it is 8 or more, swap the endpoints and mirror the indices.
    swap = idx[:, 0] >= 8
    q0, q1 = np.where(swap[:, None], q1, q0), np.where(swap[:, None], q0, q1)
    idx = np.where(swap[:, None], 15 - idx, idx).astype(np.uint64)

    lo, hi = np.zeros(n, np.uint64), np.zeros(n, np.uint64)
    pos = 0

    def put(value, bits):
        nonlocal pos
        value = value.astype(np.uint64) if isinstance(value, np.ndarray) else np.uint64(value)
        if pos < 64:
            lo[:] |= value << np.uint64(pos)
            spill = pos + bits - 64
            if spill > 0:
                hi[:] |= value >> np.uint64(bits - spill)
        else:
            hi[:] |= value << np.uint64(pos - 64)
        pos += bits

    put(64, 7)  # mode 6: six zero bits, then a one
    for ch in range(3):
        put(q0[:, ch], 7)
        put(q1[:, ch], 7)
    put(np.full(n, 127, np.uint8), 7)  # alpha endpoints: 255 with both p-bits set
    put(np.full(n, 127, np.uint8), 7)
    put(np.ones(n, np.uint8), 1)
    put(np.ones(n, np.uint8), 1)
    for k in range(16):
        put(idx[:, k], 3 if k == 0 else 4)
    assert pos == 128, pos
    return lo, hi


def write_dds(path, rgb):
    lo, hi = encode_bc7(rgb)
    data = np.empty((len(lo), 2), "<u8")
    data[:, 0], data[:, 1] = lo, hi
    header = bytearray(148)  # DDS + DX10 header: BC7_UNORM, 3840x2160, one mip
    header[0:4] = b"DDS "
    struct.pack_into("<7I", header, 4, 124, 0x000A1007, H, W, W * H, 1, 1)
    struct.pack_into("<2I", header, 76, 32, 4)
    header[84:88] = b"DX10"
    struct.pack_into("<I", header, 108, 0x1000)
    struct.pack_into("<5I", header, 128, 98, 3, 0, 1, 1)
    Path(path).write_bytes(bytes(header) + data.tobytes())


def main():
    sce = APP / "sce_sys"
    for name, svg in (("pic0", pic0()), ("pic1", pic1())):
        image = render(svg)
        write_dds(sce / f"{name}.dds", np.asarray(image))
        image.resize((1920, 1080), Image.LANCZOS).save(sce / f"{name}.png", optimize=True)
        print("wrote", f"sce_sys/{name}.dds", f"sce_sys/{name}.png")


if __name__ == "__main__":
    main()
