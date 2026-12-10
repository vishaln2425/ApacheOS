"""Run a shell command on the tablet over the USB serial shell and print its output + exit code.

  tsh.py 'uname -a; cat /var/log/apacheos-ui.log' [timeout_s]
"""
import sys
import time
import uuid

from serial_shell import open_shell

cmd = sys.argv[1]
timeout = float(sys.argv[2]) if len(sys.argv) > 2 else 20

s = open_shell()
s.reset_input_buffer()
tag = "END_" + uuid.uuid4().hex[:8]
s.write(("{ " + cmd + "\n} 2>&1; echo \"" + tag[:4] + "\"\"" + tag[4:] + "_rc$?\"\n").encode())
buf = b""
t0 = time.time()
while time.time() - t0 < timeout:
    d = s.read(4096)
    if d:
        buf += d
        if (tag + "_rc").encode() in buf[-200:]:
            time.sleep(0.1)
            buf += s.read(4096)
            break
parts = buf.decode(errors="replace").split(tag + "_rc")
print(parts[0].rstrip())
if len(parts) > 1:
    print("[rc=" + parts[-1].strip().split()[0] + "]")
    sys.exit(0)
print("[timeout]")
sys.exit(1)
