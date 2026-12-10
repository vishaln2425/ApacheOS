#!/usr/bin/env python3
"""Convert a picture into the Home map background (map.amap) read by apacheos-ui.

Usage: tools/make_map_image.py <image> [out.amap] [--size=WxH]

macOS only (uses `sips` to decode/resize). The image is cover-cropped to the size
(default 1600x1100, the map world at 1x; pass --size=3200x2200 for a sharp Mac preview,
the device downsamples it). Output defaults to rootfs/usr/share/apacheos/map.amap, which
the build copies into the boot image.
Format: b"AMAP", u32 width, u32 height (little endian), then width*height RGB bytes.
"""
import os
import struct
import subprocess
import sys
import tempfile


def sips_size(path):
    out = subprocess.check_output(["sips", "-g", "pixelWidth", "-g", "pixelHeight", path], text=True)
    vals = {l.split(":")[0].strip(): int(l.split(":")[1]) for l in out.splitlines()[1:] if ":" in l}
    return vals["pixelWidth"], vals["pixelHeight"]


def read_bmp(path):
    data = open(path, "rb").read()
    if data[:2] != b"BM":
        sys.exit("sips did not produce a BMP")
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp not in (24, 32):
        sys.exit(f"unsupported BMP depth {bpp}")
    bottom_up = h > 0
    h = abs(h)
    step = bpp // 8
    stride = (w * step + 3) & ~3
    rows = []
    for y in range(h):
        sy = h - 1 - y if bottom_up else y
        row = data[off + sy * stride: off + sy * stride + w * step]
        bgr = bytearray(w * 3)
        bgr[0::3] = row[2::step]
        bgr[1::3] = row[1::step]
        bgr[2::3] = row[0::step]
        rows.append(bytes(bgr))
    return w, h, b"".join(rows)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--size")]
    size = next((a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--size=")), "1600x1100")
    if not args:
        sys.exit(__doc__)
    src = args[0]
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = args[1] if len(args) > 1 else os.path.join(root, "rootfs/usr/share/apacheos/map.amap")
    tw, th = (int(v) for v in size.lower().split("x"))

    with tempfile.TemporaryDirectory() as tmp:
        sw, sh = sips_size(src)
        sc = max(tw / sw, th / sh)
        rw, rh = max(tw, round(sw * sc)), max(th, round(sh * sc))
        work = os.path.join(tmp, "map.bmp")
        subprocess.check_call(["sips", "-s", "format", "bmp", "-z", str(rh), str(rw), src, "--out", work],
                              stdout=subprocess.DEVNULL)
        subprocess.check_call(["sips", "-c", str(th), str(tw), work], stdout=subprocess.DEVNULL)
        w, h, rgb = read_bmp(work)

    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "wb") as f:
        f.write(b"AMAP" + struct.pack("<II", w, h) + rgb)
    print(f"{out}: {w}x{h}, {os.path.getsize(out) / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
