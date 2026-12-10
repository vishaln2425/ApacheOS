"""Copy a file from the tablet to the Mac over the serial shell.

  tpull.py /var/log/apacheos-ui.log local_copy.log
"""
import base64
import hashlib
import sys

from serial_shell import open_shell, read_until

src, dst = sys.argv[1], sys.argv[2]
s = open_shell(timeout=0.5)
s.write(("echo PULL\"\"BEGIN; base64 '%s'; echo PULL\"\"END\n" % src).encode())
buf = read_until(s, b"PULLEND", 600)
body = buf.split(b"PULLBEGIN", 1)[1].split(b"PULLEND", 1)[0]
data = base64.b64decode(b"".join(body.split()))
open(dst, "wb").write(data)
print(dst, len(data), hashlib.md5(data).hexdigest())
