#!/usr/bin/env python3
"""Convert a picture into the Home map background (map.jpg) read by apacheos-ui.

Usage: tools/make_map_image.py <image> [out.jpg] [--size=WxH] [--quality=N] [--align=left|center|right]

macOS only (uses `sips`). The image is cover-cropped to the size (default 1600x1100, the
map world at 1x; pass --size=3200x2200 for a sharp Mac preview, the device downsamples it)
and saved as a baseline JPEG (default quality 88). Output defaults to
rootfs/usr/share/apacheos/map.jpg, which the build copies into the boot image.
"""
import os
import subprocess
import sys
import tempfile


def sips_size(path):
    out = subprocess.check_output(["sips", "-g", "pixelWidth", "-g", "pixelHeight", path], text=True)
    vals = {l.split(":")[0].strip(): int(l.split(":")[1]) for l in out.splitlines()[1:] if ":" in l}
    return vals["pixelWidth"], vals["pixelHeight"]


def opt(name, default):
    return next((a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith(f"--{name}=")), default)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args:
        sys.exit(__doc__)
    src = args[0]
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = args[1] if len(args) > 1 else os.path.join(root, "rootfs/usr/share/apacheos/map.jpg")
    tw, th = (int(v) for v in opt("size", "1600x1100").lower().split("x"))
    quality = opt("quality", "88")

    sw, sh = sips_size(src)
    sc = max(tw / sw, th / sh)
    rw, rh = max(tw, round(sw * sc)), max(th, round(sh * sc))
    with tempfile.TemporaryDirectory() as tmp:
        work = os.path.join(tmp, "map.png")
        subprocess.check_call(["sips", "-s", "format", "png", "-z", str(rh), str(rw), src, "--out", work],
                              stdout=subprocess.DEVNULL)
        crop = ["sips", "-c", str(th), str(tw)]
        align = opt("align", "center")
        if align != "center":
            ox = 0 if align == "left" else rw - tw
            crop += ["--cropOffset", str((rh - th) // 2), str(ox)]
        subprocess.check_call(crop + [work], stdout=subprocess.DEVNULL)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        subprocess.check_call(["sips", "-s", "format", "jpeg", "-s", "formatOptions", quality, work, "--out", out],
                              stdout=subprocess.DEVNULL)
    print(f"{out}: {tw}x{th}, {os.path.getsize(out) / 1e3:.0f} KB")


if __name__ == "__main__":
    main()
