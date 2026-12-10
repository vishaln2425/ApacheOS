#!/usr/bin/env python3
"""
Packs the bike turntable (frames captured from the Tripo viewer, RGBA PNG, one every N degrees)
into rootfs/usr/share/apacheos/bike.frames for the UI's car stage (ui/car3d.c, sprite mode).

Each frame is re-centred (the viewer orbits a point that isn't the bike's middle, so the bike
swings; a fitted sinusoid removes that), scaled into the stage, lightly sharpened and stored as a
premultiplied full-chroma (4:4:4) colour JPEG plus a 1-bit mask cropped to the bike. The UI softens
the mask edge and draws the ground shadow itself, so the file stays small enough for the 16 MiB boot
partition (baseline, not progressive: the tablet decodes frames while the bike turns).

File layout (little endian):
    "BKF2" u16 w, u16 h, u16 n, u16 step_centideg
    n records: u32 jpeg_off, u32 jpeg_len, u32 mask_off, u16 mx, my, mw, mh,
               i16 shadow_cx, shadow_cy, shadow_rx, shadow_ry, u32 patch_off   (32 bytes)
    blobs. The colour JPEG is mw x mh and the mask is mh rows of ceil(mw/8) bytes, MSB first;
    both are placed at (mx, my) in the stage. patch_off (0 = none) points at u8 count, then per
    patch u16 x, y, w, h and w*h premultiplied RGBA bytes, composited over the frame: the number
    plates, kept out of the JPEG so the lettering stays sharp. The UI adds their backlit glow.
    A patch whose x has bit 15 set is self-lit (the tail lamp): it has its bloom baked in, as colour
    with no alpha that adds over the frame, and gets no plate glow.

Needs Pillow and NumPy:  python3 -m venv build/imgvenv && build/imgvenv/bin/pip install pillow numpy
    build/imgvenv/bin/python -I tools/make_bike_frames.py assets/bike_src/bike_turntable
"""
import argparse
import gzip
import io
import json
import struct
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont


def bbox(a, thr=8):
    ys, xs = np.nonzero(a > thr)
    return xs.min(), ys.min(), xs.max(), ys.max()


def fit_swing(theta, v):
    m = np.stack([np.ones_like(theta), np.cos(theta), np.sin(theta)], 1)
    k, *_ = np.linalg.lstsq(m, v, rcond=None)
    return m[:, 1:] @ k[1:]


# Tripo viewer camera at capture time: orbits the origin at distance 7, projection from the page's
# projectionMatrix (fx, fy in NDC) on a 2108x1322 canvas.
CAM_DIST, CAM_FX, CAM_FY = 7.0, 2.6122, 4.1653


def cam_pos(az, el):
    a, e = np.radians(az), np.radians(el)
    return CAM_DIST * np.array([np.sin(a) * np.cos(e), np.sin(e), np.cos(a) * np.cos(e)])


def project(pts, az, el, meta):
    p = cam_pos(az, el)
    z = p / np.linalg.norm(p)
    x = np.cross([0.0, 1.0, 0.0], z)
    x /= np.linalg.norm(x)
    r = np.stack([x, np.cross(z, x), z])
    c = (np.asarray(pts) - p) @ r.T
    cw, ch = meta["canvas"]
    u = (CAM_FX * c[:, 0] / -c[:, 2] + 1) / 2 * cw - meta["crop"][0]
    v = (1 - CAM_FY * c[:, 1] / -c[:, 2]) / 2 * ch - meta["crop"][1]
    return np.stack([u, v], 1)


def perspective_coeffs(dst, src):
    a, b = [], []
    for (x, y), (u, v) in zip(dst, src):
        a += [[x, y, 1, 0, 0, 0, -u * x, -u * y], [0, 0, 0, x, y, 1, -v * x, -v * y]]
        b += [u, v]
    return np.linalg.solve(np.array(a, float), np.array(b, float)).tolist()


PLATE_FONT = "/System/Library/Fonts/Supplemental/DIN Condensed Bold.ttf"


def fit_text(d, text, font_path, box_w, box_h):
    size = 600
    while size > 8:
        f = ImageFont.truetype(font_path, size)
        l, t, r, b = d.textbbox((0, 0), text, font=f)
        if r - l <= box_w and b - t <= box_h:
            return f, (l, t, r, b)
        size -= 2
    return f, d.textbbox((0, 0), text, font=f)


def plate_image(lines, w, h, font_path):
    """An Indian HSRP-style plate: black rim, white face, hologram disc and IND on the left,
    navy condensed lettering."""
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    one = len(lines) == 1
    r = int(h * (0.12 if one else 0.07))
    bw = max(3, int(h * (0.07 if one else 0.035)))
    d.rounded_rectangle([0, 0, w - 1, h - 1], radius=r, fill=(12, 12, 14, 255))
    d.rounded_rectangle([bw, bw, w - 1 - bw, h - 1 - bw], radius=max(2, r - bw), fill=(250, 251, 252, 255))
    ix, iy, iw, ih = bw * 2, bw * 2, w - bw * 4, h - bw * 4
    left = int(iw * (0.10 if one else 0.16))
    cr = int(min(left, ih) * 0.28)
    top = iy + int(ih * 0.10)
    d.ellipse([ix + left // 2 - cr, top, ix + left // 2 + cr, top + 2 * cr], fill=(200, 206, 214, 255))
    f, bb = fit_text(d, "IND", font_path, int(left * 0.8), int(ih * (0.32 if one else 0.13)))
    d.text((ix + left // 2 - (bb[2] - bb[0]) // 2 - bb[0], iy + int(ih * (0.62 if one else 0.48)) - bb[1]),
           "IND", font=f, fill=(30, 70, 170, 255))
    tx, tw, lh = ix + left, iw - left - int(iw * 0.02), ih / len(lines)
    for k, line in enumerate(lines):
        f, bb = fit_text(d, line, font_path, tw, int(lh * 0.86))
        d.text((tx + (tw - (bb[2] - bb[0])) // 2 - bb[0], iy + int(k * lh + (lh - (bb[3] - bb[1])) / 2) - bb[1]),
               line, font=f, fill=(18, 34, 78, 255))
    return im


def load_plates(d, font_path):
    cfg = json.loads((d / "plates.json").read_text())
    for p in cfg.values():
        w, h = p["size"]
        p["img"] = plate_image(p["lines"], 1200, round(1200 * h / w), font_path)
        for k in ("center", "up", "normal"):
            p[k] = np.array(p[k], float)
    return cfg


def warp_to_stage(img, c, up, normal, size, az, el, meta, to_stage, sw, sh, ss=4):
    right = np.cross(up, normal)
    w, h = size
    corners = [c - right * w / 2 + up * h / 2, c + right * w / 2 + up * h / 2,
               c + right * w / 2 - up * h / 2, c - right * w / 2 - up * h / 2]
    quad = to_stage(project(corners, az, el, meta))
    src = [(0, 0), (img.width, 0), (img.width, img.height), (0, img.height)]
    big = img.transform((sw * ss, sh * ss), Image.PERSPECTIVE, perspective_coeffs(quad * ss, src), Image.BICUBIC)
    return big.reduce(ss)


def facing_of(c, normal, az, el):
    view = cam_pos(az, el) - c
    return float(normal @ view / np.linalg.norm(view))


# Tail lamp on the Tripo model (same units and axes as plates.json). The capture has the tail cowl
# but no lit lens, so the packer draws the RTR 160 4V lamp itself: a clear-rimmed lens whose top is
# split by a dark V wedge of bodywork into two crystal-cut LED halves, lit orange-red, with bloom.
TAIL_CENTER = np.array([0.0, 0.392, -0.745])
TAIL_NORMAL = np.array([0.0, 0.25, -1.0]) / np.linalg.norm([0.0, 0.25, -1.0])
TAIL_UP = np.array([0.0, 1.0, 0.0]) - TAIL_NORMAL * TAIL_NORMAL[1]
TAIL_UP /= np.linalg.norm(TAIL_UP)
TAIL_SIZE = (0.16, 0.057)
LIT_FLAG = 0x8000

# Lens outline, normalised to the lamp box, traced from the reference photo.
TAIL_LENS = [(0.03, 0.22), (0.12, 0.05), (0.31, 0.0), (0.48, 0.60), (0.65, 0.0), (0.87, 0.05),
             (0.97, 0.24), (1.0, 0.60), (0.94, 0.93), (0.50, 0.99), (0.06, 0.93), (0.0, 0.60)]


def erode(mask, px):
    for _ in range(round(px)):
        mask = mask.filter(ImageFilter.MinFilter(3))
    return mask


def tail_images(w=1400, h=500, seed=7):
    """Returns (lamp RGBA, lit-area L mask) for the tail lamp, drawn flat at w x h."""
    rng = np.random.default_rng(seed)
    lamp = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    outer = Image.new("L", (w, h), 0)
    ImageDraw.Draw(outer).polygon([(x * w, y * h) for x, y in TAIL_LENS], fill=255)
    rim = erode(outer, h * 0.03)
    lit = erode(rim, h * 0.06)
    ImageDraw.Draw(lamp).polygon([(0.29 * w, 0), (0.67 * w, 0), (0.48 * w, 0.66 * h)], fill=(20, 20, 22, 255))
    lamp.paste((96, 92, 94, 255), (0, 0), outer)
    lamp.paste((150, 138, 136, 255), (0, 0), rim)
    tex = Image.new("RGB", (w, h), (232, 64, 26))
    td = ImageDraw.Draw(tex)
    for _ in range(2600):
        x, y = rng.uniform(0, w), rng.uniform(0, h)
        r = rng.uniform(h * 0.012, h * 0.035)
        col = [(255, 120, 40), (255, 150, 60), (210, 36, 18), (255, 205, 150), (180, 24, 14)][rng.integers(5)]
        k = rng.integers(3, 6)
        a0 = rng.uniform(0, np.pi)
        td.polygon([(x + r * np.cos(a0 + j * 2 * np.pi / k), y + r * np.sin(a0 + j * 2 * np.pi / k)) for j in range(k)], fill=col)
    lamp.paste(tex, (0, 0), lit)
    return lamp, lit


def tail_patch(az, el, meta, tail, to_stage, sw, sh):
    """The lit tail lamp at stage resolution with its red bloom baked in. Bloom pixels carry colour
    but no alpha, so they add light over the frame instead of covering it."""
    facing = facing_of(TAIL_CENTER, TAIL_NORMAL, az, el)
    if facing < 0.05:
        return None
    lamp_img, lit_img = tail
    args = (TAIL_CENTER + TAIL_NORMAL * 0.006, TAIL_UP, TAIL_NORMAL, TAIL_SIZE, az, el, meta, to_stage, sw, sh)
    lamp = np.asarray(warp_to_stage(lamp_img, *args)).astype(np.float32)
    lit = warp_to_stage(lit_img.convert("RGBA"), *args)
    t = min(1.0, (facing - 0.05) / 0.25)
    fade = t * t * (3 - 2 * t)
    a = lamp[..., 3] / 255.0 * fade
    col = lamp[..., :3] * a[..., None]
    la = np.asarray(lit)[..., 3]
    near = np.asarray(Image.fromarray(la).filter(ImageFilter.GaussianBlur(2.5))).astype(np.float32) / 255
    far = np.asarray(Image.fromarray(la).filter(ImageFilter.GaussianBlur(9))).astype(np.float32) / 255
    bloom = (np.minimum(near * 1.6, 1.0) * 0.45 + np.minimum(far * 2.2, 1.0) * 0.22) * fade * (0.5 + 0.5 * facing)
    glow = np.array([255.0, 52.0, 22.0]) * bloom[..., None] * (1 - a[..., None])
    rgba = np.concatenate([col + glow, (a * 255)[..., None]], 2)
    ys, xs = np.nonzero(rgba.max(2) > 1.5)
    if not len(xs):
        return None
    x0, y0, x1, y1 = xs.min(), ys.min(), xs.max() + 1, ys.max() + 1
    return x0 | LIT_FLAG, y0, np.clip(rgba[y0:y1, x0:x1] + 0.5, 0, 255).astype(np.uint8)


def plate_patches(az, el, meta, plates, to_stage, sw, sh, ss=4):
    """Renders each plate facing the camera straight at stage resolution (supersampled) and returns
    premultiplied RGBA patches (x, y, array)."""
    out = []
    for p in plates.values():
        c = p["center"] + p["normal"] * p["offset"]
        facing = facing_of(c, p["normal"], az, el)
        if facing < 0.08:
            continue
        size = np.array(p["size"]) * p.get("enlarge", 1.0)
        plate = warp_to_stage(p["img"], c, p["up"], p["normal"], size, az, el, meta, to_stage, sw, sh, ss)
        rgb = plate.convert("RGB").filter(ImageFilter.UnsharpMask(radius=0.7, percent=70, threshold=0))
        a = np.asarray(plate)[..., 3].astype(np.float32) / 255.0
        col = np.asarray(rgb).astype(np.float32) * (0.88 + 0.12 * facing)
        t = min(1.0, (facing - 0.08) / 0.22)
        fade = t * t * (3 - 2 * t)
        out_a = a * fade
        out_c = col * out_a[..., None]
        ys, xs = np.nonzero(out_a > 1 / 255)
        if not len(xs):
            continue
        x0, y0, x1, y1 = xs.min(), ys.min(), xs.max() + 1, ys.max() + 1
        rgba = np.concatenate([out_c, out_a[..., None] * 255], 2)[y0:y1, x0:x1]
        out.append((x0, y0, np.clip(rgba + 0.5, 0, 255).astype(np.uint8)))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src", type=Path)
    ap.add_argument("--out", type=Path, default=Path("rootfs/usr/share/apacheos/bike.frames"))
    ap.add_argument("--size", default="560x280", help="stage size in pixels")
    ap.add_argument("--ground", type=int, default=236, help="ground line y in the stage")
    ap.add_argument("--top", type=int, default=8, help="highest y the bike may reach")
    ap.add_argument("--every", type=int, default=2, help="keep every Nth captured frame")
    ap.add_argument("--quality", type=int, default=56)
    ap.add_argument("--subsampling", type=int, default=0, choices=(0, 1, 2), help="JPEG chroma: 0 = 4:4:4, 2 = 4:2:0")
    ap.add_argument("--sharpen", type=int, default=50, help="unsharp-mask strength (percent) after downscaling")
    ap.add_argument("--preview", type=Path, help="write a contact sheet PNG here")
    ap.add_argument("--plates", type=Path, help="directory with plates.json (plate lines, size and place on the model)")
    ap.add_argument("--plate-font", default=PLATE_FONT)
    ap.add_argument("--no-tail", action="store_true", help="leave out the lit tail lamp")
    args = ap.parse_args()

    sw, sh = map(int, args.size.split("x"))
    meta = json.loads((args.src / "meta.json").read_text())
    step = float(meta["stepDeg"]) * args.every
    files = sorted(args.src.glob("f*.png"))[:: args.every]
    frames = [np.asarray(Image.open(f).convert("RGBA")) for f in files]
    plates = load_plates(args.plates, args.plate_font) if args.plates else None
    tail = None if args.no_tail else tail_images()
    poses = [meta["poses"][int(p.stem[1:])] for p in files]
    n = len(frames)
    theta = np.radians(np.arange(n) * step)

    boxes = np.array([bbox(f[..., 3]) for f in frames], dtype=np.float64)
    cx = (boxes[:, 0] + boxes[:, 2]) / 2
    by = boxes[:, 3]
    dx = -fit_swing(theta, cx)
    dy = -fit_swing(theta, by)
    gx, gy = np.mean(cx + dx), np.mean(by + dy)
    half_w = max(np.max(gx - (boxes[:, 0] + dx)), np.max((boxes[:, 2] + dx) - gx))
    up = np.max(gy - (boxes[:, 1] + dy))
    scale = min((args.ground - args.top) / up, (sw / 2 - 6) / half_w)

    h0, w0 = frames[0].shape[:2]
    nw, nh = round(w0 * scale), round(h0 * scale)
    recs, blobs, sheet = [], [], []
    for i, f in enumerate(frames):
        a = f[..., 3:4].astype(np.float32) / 255.0
        pm = np.concatenate([f[..., :3].astype(np.float32) * a, a * 255.0], 2)
        img = Image.fromarray(np.clip(pm + 0.5, 0, 255).astype(np.uint8), "RGBA").resize((nw, nh), Image.LANCZOS)
        ox = round(sw / 2 - (gx - dx[i]) * scale)
        oy = round(args.ground - (gy - dy[i]) * scale)
        stage = Image.new("RGBA", (sw, sh), (0, 0, 0, 0))
        stage.paste(img, (ox, oy))
        if args.sharpen:
            rgb = stage.convert("RGB").filter(ImageFilter.UnsharpMask(radius=0.8, percent=args.sharpen, threshold=1))
            stage = Image.merge("RGBA", (*rgb.split(), stage.getchannel("A")))
        arr = np.asarray(stage)
        patches = []
        k = nw / w0
        to_stage = lambda q: q * k + [ox, oy]
        if plates:
            patches = plate_patches(*poses[i], meta, plates, to_stage, sw, sh)
        if tail:
            tp = tail_patch(*poses[i], meta, tail, to_stage, sw, sh)
            if tp:
                patches.append(tp)

        m = arr[..., 3] >= 128
        x0, y0, x1, y1 = bbox(arr[..., 3], 127)
        cb = io.BytesIO()
        Image.fromarray(np.ascontiguousarray(arr[y0:y1 + 1, x0:x1 + 1, :3]), "RGB").save(
            cb, "JPEG", quality=args.quality, optimize=True, subsampling=args.subsampling)
        sub = m[y0:y1 + 1, x0:x1 + 1]
        bits = np.packbits(sub, axis=1).tobytes()

        # Ground shadow follows the lowest 6% of the silhouette (wheels / stand feet).
        foot = m[int(y1 - (y1 - y0) * 0.06): y1 + 1]
        fx = np.nonzero(foot.any(0))[0]
        scx = (fx.min() + fx.max()) / 2
        srx = (fx.max() - fx.min()) / 2 + 12
        sry = 5 + 0.10 * srx
        pblob = b""
        if patches:
            pblob = struct.pack("<B", len(patches)) + b"".join(
                struct.pack("<HHHH", px, py, pa.shape[1], pa.shape[0]) + pa.tobytes() for px, py, pa in patches)
        recs.append((len(blobs), cb.getvalue(), bits, (x0, y0, x1 - x0 + 1, y1 - y0 + 1),
                     (round(scx), y1 - 1, round(srx), round(sry)), pblob))
        blobs += [cb.getvalue(), bits]
        if args.preview and i % max(1, n // 8) == 0:
            shown = np.asarray(stage).astype(np.float32)
            shown = np.concatenate([shown[..., :3] * shown[..., 3:4] / 255, shown[..., 3:4]], 2)
            for px, py, pa in patches:
                px &= ~LIT_FLAG
                ph, pw = pa.shape[:2]
                a = pa[..., 3:4].astype(np.float32) / 255
                reg = shown[py:py + ph, px:px + pw]
                reg[..., :3] = reg[..., :3] * (1 - a) + pa[..., :3]
                reg[..., 3:4] = reg[..., 3:4] * (1 - a) + a * 255
            sheet.append(np.clip(shown, 0, 255))

    head = b"BKF2" + struct.pack("<HHHH", sw, sh, n, round(step * 100))
    pos = len(head) + 32 * n
    table, data = b"", b""
    for _, jpg, bits, (mx, my, mw, mh), (scx, scy, srx, sry), pblob in recs:
        joff = pos + len(data)
        data += jpg
        moff = pos + len(data)
        data += bits
        poff = pos + len(data) if pblob else 0
        data += pblob
        table += struct.pack("<IIIHHHHhhhhI", joff, len(jpg), moff, mx, my, mw, mh, scx, scy, srx, sry, poff)
    blob = head + table + data
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob)
    jpg_total = sum(len(r[1]) for r in recs)
    print(f"{args.out}: {n} frames, {sw}x{sh}, step {step:g} deg, scale {scale:.3f}, "
          f"{len(blob) / 1024:.0f} KiB (jpeg {jpg_total / 1024:.0f}, plates {sum(len(r[5]) for r in recs) / 1024:.0f}), gzip {len(gzip.compress(blob, 9)) / 1024:.0f} KiB")

    if args.preview:
        cols = 4
        rows = (len(sheet) + cols - 1) // cols
        out = np.zeros((sh * rows, sw * cols, 3), np.float32) + [40, 44, 52]
        for k, s in enumerate(sheet):
            reg = out[(k // cols) * sh:(k // cols + 1) * sh, (k % cols) * sw:(k % cols + 1) * sw]
            reg[:] = np.minimum(reg * (1 - s[..., 3:4] / 255) + s[..., :3], 255)
        Image.fromarray(out.astype(np.uint8), "RGB").save(args.preview)


if __name__ == "__main__":
    main()
