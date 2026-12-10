"""Screenshot the tablet's framebuffer (portrait 600x1024 panel) as a landscape 1024x600 PNG.

  fbshot.py shot.png
"""
import base64
import gzip
import struct
import sys
import zlib

from serial_shell import open_shell, read_until

W, H, STRIDE = 1024, 600, 2432

s = open_shell(timeout=0.5)
s.write(b"echo FB\"\"BEGIN; dd if=/dev/fb0 bs=%d count=%d 2>/dev/null | gzip -1 | base64; echo FB\"\"END\n" % (STRIDE, W))
buf = read_until(s, b"FBEND", 180)
data = buf.split(b"FBBEGIN", 1)[1].split(b"FBEND", 1)[0]
raw = gzip.decompress(base64.b64decode(b"".join(data.split())))

out = bytearray(W * H * 3)
for ly in range(H):
    px = H - 1 - ly
    for lx in range(W):
        o = lx * STRIDE + px * 4
        i = (ly * W + lx) * 3
        out[i], out[i + 1], out[i + 2] = raw[o], raw[o + 1], raw[o + 2]


def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)


rows = b"".join(b"\x00" + bytes(out[y * W * 3:(y + 1) * W * 3]) for y in range(H))
png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
open(sys.argv[1], "wb").write(png)
print("saved", sys.argv[1])
