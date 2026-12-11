#!/usr/bin/env python3
"""Replace or add files in an Android v0/v1 boot image's ramdisk, keeping kernel and header as-is.

  boot_swap.py IN.img OUT.img usr/bin/apacheos-ui=ui/apacheos-ui [more ramdisk/path=local/file ...]
  boot_swap.py IN.img OUT.img -usr/bin/old_binary   (a leading "-" removes that ramdisk entry)
  boot_swap.py IN.img --list

Ramdisk compression (xz or gzip) is kept. Entry order and metadata are preserved, so swapping a
file and swapping it back gives a byte-identical image. Missing parent dirs are created.
"""
import gzip
import hashlib
import os
import stat
import struct
import subprocess
import sys

BASE = "<8s10I16s512s32s1024s"
V1_TAIL = "<IQI"


def pad(n, page):
    return (n + page - 1) // page * page


def read_image(path):
    img = open(path, "rb").read()
    if img[:8] != b"ANDROID!":
        sys.exit(f"{path}: not an Android boot image")
    f = list(struct.unpack_from(BASE, img))
    hv = f[9]
    if hv > 1:
        sys.exit(f"{path}: header v{hv} not supported")
    tail = list(struct.unpack_from(V1_TAIL, img, struct.calcsize(BASE))) if hv == 1 else None
    page = f[8]
    off = page
    parts = {}
    for name, size in (("kernel", f[1]), ("ramdisk", f[3]), ("second", f[5])):
        parts[name] = img[off:off + size]
        off += pad(size, page)
    if hv == 1:
        parts["recovery_dtbo"] = img[off:off + tail[0]]
    return f, tail, parts


def image_id(hv, parts):
    sha = hashlib.sha1()
    names = ["kernel", "ramdisk", "second"] + (["recovery_dtbo"] if hv == 1 else [])
    for n in names:
        sha.update(parts[n])
        sha.update(struct.pack("<I", len(parts[n])))
    return sha.digest().ljust(32, b"\0")


def write_image(path, f, tail, parts):
    page = f[8]
    hv = f[9]
    f[3] = len(parts["ramdisk"])
    f[13] = image_id(hv, parts)
    hdr = struct.pack(BASE, *f) + (struct.pack(V1_TAIL, *tail) if hv == 1 else b"")
    out = bytearray(hdr.ljust(page, b"\0"))
    for n in ("kernel", "ramdisk", "second") + (("recovery_dtbo",) if hv == 1 else ()):
        out += parts[n].ljust(pad(len(parts[n]), page), b"\0")
    open(path, "wb").write(out)


def decompress(rd):
    if rd[:6] == b"\xfd7zXZ\x00":
        return "xz", subprocess.run(["xz", "-dc"], input=rd, capture_output=True, check=True).stdout
    if rd[:2] == b"\x1f\x8b":
        return "gz", gzip.decompress(rd)
    return "raw", rd


def compress(kind, data):
    if kind == "xz":
        return subprocess.run(["xz", "--check=crc32", "-9e", "-T1", "-c"], input=data, capture_output=True, check=True).stdout
    if kind == "gz":
        return subprocess.run(["gzip", "-9", "-n", "-c"], input=data, capture_output=True, check=True).stdout
    return data


def parse_cpio(data):
    entries, off = [], 0
    while True:
        h = data[off:off + 110]
        if h[:6] != b"070701":
            sys.exit(f"bad cpio header at {off}")
        f = [int(h[6 + i * 8:14 + i * 8], 16) for i in range(13)]
        ns, fs = f[11], f[6]
        name = data[off + 110:off + 110 + ns - 1].decode()
        boff = (off + 110 + ns + 3) & ~3
        body = data[boff:boff + fs]
        off = (boff + fs + 3) & ~3
        if name == "TRAILER!!!":
            return entries, f
        entries.append([name, f, body])


def build_cpio(entries, trailer):
    out = bytearray()
    for name, f, body in entries + [["TRAILER!!!", trailer, b""]]:
        nb = name.encode() + b"\0"
        f = list(f)
        f[6], f[11] = len(body), len(nb)
        out += ("070701" + "".join("%08X" % v for v in f)).encode() + nb
        out += b"\0" * (-len(out) % 4)
        out += body
        out += b"\0" * (-len(out) % 4)
    return bytes(out)


def main():
    if len(sys.argv) == 3 and sys.argv[2] == "--list":
        _, _, parts = read_image(sys.argv[1])
        kind, data = decompress(parts["ramdisk"])
        for name, f, body in parse_cpio(data)[0]:
            print("%06o %9d %s" % (f[1], len(body), name))
        print(f"[{kind} ramdisk]")
        return
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    src, dst, swaps = sys.argv[1], sys.argv[2], sys.argv[3:]
    f, tail, parts = read_image(src)
    if image_id(f[9], parts) != f[13]:
        sys.exit("input image id does not match the mkbootimg SHA1 scheme; refusing to repack")
    if swaps:
        kind, data = decompress(parts["ramdisk"])
        entries, trailer = parse_cpio(data)
        by = {e[0]: e for e in entries}
        ino = max([e[1][0] for e in entries] + [1000]) + 1

        def add(name, mode, body):
            nonlocal ino
            e = [name, [ino, mode, 0, 0, 2 if stat.S_ISDIR(mode) else 1, 0, 0, 0, 0, 0, 0, 0, 0], body]
            ino += 1
            entries.append(e)
            by[name] = e
            return e

        for s in swaps:
            if s.startswith("-"):
                name = s[1:].lstrip("/")
                if name in by:
                    entries.remove(by.pop(name))
                    print(f"remove  {name}")
                continue
            name, path = s.split("=", 1)
            name = name.lstrip("/")
            parts_ = name.split("/")
            for i in range(1, len(parts_)):
                d = "/".join(parts_[:i])
                if d not in by:
                    add(d, stat.S_IFDIR | 0o755, b"")
            body = open(path, "rb").read()
            perm = 0o755 if os.access(path, os.X_OK) else 0o644
            if name in by:
                by[name][2] = body
                print(f"replace {name} ({len(body)} bytes)")
            else:
                add(name, stat.S_IFREG | perm, body)
                print(f"add     {name} ({len(body)} bytes, mode {perm:o})")
        parts["ramdisk"] = compress(kind, build_cpio(entries, trailer))
    write_image(dst, f, tail, parts)
    print(f"{dst}: {os.path.getsize(dst)} bytes, md5 {hashlib.md5(open(dst, 'rb').read()).hexdigest()}")
    if os.path.getsize(dst) > 16 * 1024 * 1024:
        print("WARNING: image is larger than the 16 MiB boot partition limit")


if __name__ == "__main__":
    main()
