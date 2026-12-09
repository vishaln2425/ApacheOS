#!/bin/sh
set -eu

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
IMG_DIR="${1:-$ROOT_DIR/build/latest}"
PY="$ROOT_DIR/tools/mtkvenv/bin/python"
MTK="$ROOT_DIR/tools/mtkclient/mtk.py"

BOOT_IMG="$IMG_DIR/apacheos-boot.img"
SYS_IMG="$IMG_DIR/apacheos-system.img"

if [ ! -f "$BOOT_IMG" ] || [ ! -f "$SYS_IMG" ]; then
    echo "Missing images in $IMG_DIR"
    echo "Expected:"
    echo "  $BOOT_IMG"
    echo "  $SYS_IMG"
    exit 1
fi

echo "Power off the Lenovo Tab M7, hold Vol+ (or Vol-) and plug in USB..."
"$PY" "$MTK" w boot,system "$BOOT_IMG","$SYS_IMG"
echo "Done! Unplug/reboot the tablet to boot ApacheOS with OpenAuto + AASDK."
