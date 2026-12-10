#!/bin/sh
# Write a boot image to the tablet's boot partition over the USB serial shell, then read it back
# and compare md5. Refuses unless the target partition's PARTNAME is "boot".
#   tools/dev/flash_boot.sh boot.img
set -eu
IMG=$1
D=$(cd "$(dirname "$0")" && pwd)
PY=${PY:-$D/../mtkvenv/bin/python}
PART=${APACHEOS_BOOT_PART:-mmcblk0p23}
SZ=$(stat -f %z "$IMG" 2>/dev/null || stat -c %s "$IMG")
[ "$SZ" -le 16777216 ] || { echo "$IMG is $SZ bytes, over the 16 MiB boot partition"; exit 1; }
LOCAL=$(md5 -q "$IMG" 2>/dev/null || md5sum "$IMG" | cut -d' ' -f1)

NAME=$("$PY" "$D/tsh.py" "grep PARTNAME /sys/class/block/$PART/uevent" 20 | grep PARTNAME= | cut -d= -f2 | tr -d '\r')
[ "$NAME" = boot ] || { echo "/dev/$PART is '$NAME', not 'boot'; not flashing"; exit 1; }

"$PY" "$D/tpush.py" "$IMG" /tmp/boot-flash.img
OUT=$("$PY" "$D/tsh.py" "dd if=/tmp/boot-flash.img of=/dev/$PART bs=1M conv=fsync 2>&1 | tail -1; sync; echo 3 > /proc/sys/vm/drop_caches; head -c $SZ /dev/$PART | md5sum; rm -f /tmp/boot-flash.img" 180)
echo "$OUT"
echo "$OUT" | grep -q "$LOCAL" && echo "flashed and verified ($LOCAL)" || { echo "READBACK MISMATCH (expected $LOCAL)"; exit 1; }
