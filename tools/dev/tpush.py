"""Copy a local file to the tablet over the serial shell (base64), verified by md5.

  tpush.py local_file /tmp/remote_path
"""
import base64
import hashlib
import os
import sys
import time

from serial_shell import open_shell, read_until

src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()
b64 = base64.b64encode(data).decode()
lines = [b64[i:i + 76] for i in range(0, len(b64), 76)]

s = open_shell()
tmp = dst + ".b64"
s.write(("rm -f '%s'\n" % tmp).encode())
BLOCK = 400
for i in range(0, len(lines), BLOCK):
    chunk = "\n".join(lines[i:i + BLOCK])
    s.write(("cat >> '%s' <<'__B64__'\n%s\n__B64__\n" % (tmp, chunk)).encode())
    s.flush()
    time.sleep(0.05)
    s.read(65536)
s.write(("base64 -d '%s' > '%s' && rm -f '%s' && md5sum '%s'; echo PUSH\"\"DONE\n" % (tmp, dst, tmp, dst)).encode())
remote = read_until(s, b"PUSHDONE", 60).decode(errors="replace")
local = hashlib.md5(data).hexdigest()
ok = local in remote
print("%s -> %s %d bytes md5 %s %s" % (os.path.basename(src), dst, len(data), local, "OK" if ok else "MISMATCH\n" + remote))
sys.exit(0 if ok else 1)
