"""Slice Mart_animatedNEW.gif into a packed frame blob for the overlay.

Output format (little endian):
  u32 magic 'MART', u32 width, u32 height, u32 frame_count, u32 frame_ms
  then frame_count * (width*height*4) bytes of PREMULTIPLIED BGRA.
GIF alpha is 1-bit, so we bleed colour outward and soften the alpha edge to
avoid jaggies / dark fringes when the sprite is scaled and rotated.
"""
import struct, sys
import numpy as np
from PIL import Image, ImageSequence, ImageFilter

SRC, OUT, PREVIEW = sys.argv[1], sys.argv[2], sys.argv[3]
im = Image.open(SRC)
frames = [f.convert("RGBA").copy() for f in ImageSequence.Iterator(im)]
frame_ms = im.info.get("duration", 40)

# union bbox over all frames
x0 = y0 = 10**9; x1 = y1 = -1
for f in frames:
    bb = f.getchannel("A").point(lambda v: 255 if v > 0 else 0).getbbox()
    x0, y0 = min(x0, bb[0]), min(y0, bb[1]); x1, y1 = max(x1, bb[2]), max(y1, bb[3])
PAD = 3
x0, y0 = max(0, x0 - PAD), max(0, y0 - PAD)
x1, y1 = min(200, x1 + PAD), min(200, y1 + PAD)
W, H = x1 - x0, y1 - y0
print(f"crop {x0},{y0}-{x1},{y1} -> {W}x{H}, {len(frames)} frames @ {frame_ms}ms")

def bleed(rgb, mask, iters=4):
    """Fill transparent pixels with the average colour of opaque neighbours."""
    rgb = rgb.astype(np.float32); mask = mask.copy()
    for _ in range(iters):
        acc = np.zeros_like(rgb); cnt = np.zeros(mask.shape, np.float32)
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                if dx == 0 and dy == 0: continue
                m = np.roll(np.roll(mask, dy, 0), dx, 1)
                c = np.roll(np.roll(rgb, dy, 0), dx, 1)
                acc += c * m[..., None]; cnt += m
        fill = (~mask) & (cnt > 0)
        rgb[fill] = acc[fill] / cnt[fill][:, None]
        mask = mask | fill
    return rgb

blob = bytearray(struct.pack("<5I", 0x5452414D, W, H, len(frames), frame_ms))
for f in frames:
    f = f.crop((x0, y0, x1, y1))
    a = np.array(f.getchannel("A")) > 0
    rgb = bleed(np.array(f.convert("RGB")), a)
    # soften the 1-bit alpha into a ~1px antialiased edge
    alpha_img = Image.fromarray((a * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.9))
    alpha = np.array(alpha_img).astype(np.float32) / 255.0
    alpha = np.clip((alpha - 0.18) / 0.64, 0, 1)          # re-sharpen so the body doesn't shrink
    pm = rgb * alpha[..., None]
    out = np.dstack([pm[..., 2], pm[..., 1], pm[..., 0], alpha * 255.0])  # BGRA premultiplied
    blob += np.clip(out + 0.5, 0, 255).astype(np.uint8).tobytes()
open(OUT, "wb").write(blob)
print("wrote", OUT, len(blob) // 1024, "KiB")

# preview: 8 evenly spaced frames on a dark purple bg
cols = 8; idxs = np.linspace(0, len(frames) - 1, cols).astype(int)
sheet = Image.new("RGBA", (W * cols, H), (40, 12, 70, 255))
data = np.frombuffer(bytes(blob[20:]), np.uint8).reshape(len(frames), H, W, 4)
for c, i in enumerate(idxs):
    b, g, r, a = [data[i][..., k].astype(np.float32) for k in range(4)]
    af = np.maximum(a / 255.0, 1e-6)
    rgba = np.dstack([r / af, g / af, b / af, a]).clip(0, 255).astype(np.uint8)
    sheet.alpha_composite(Image.fromarray(rgba, "RGBA"), (c * W, 0))
sheet.convert("RGB").save(PREVIEW)
