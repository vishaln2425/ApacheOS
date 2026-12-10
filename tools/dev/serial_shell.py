import os
import time

import serial

PORT = os.environ.get("APACHEOS_TTY", "/dev/cu.usbmodemHA1AD60G1")


def open_shell(timeout=0.2):
    s = serial.Serial(PORT, 115200, timeout=timeout)
    s.write(b"stty -echo 2>/dev/null\n")
    time.sleep(0.3)
    s.read(65536)
    return s


def read_until(s, marker, timeout):
    buf, t0 = b"", time.time()
    while time.time() - t0 < timeout and marker not in buf:
        buf += s.read(65536)
    return buf
