#!/bin/sh
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export LD_LIBRARY_PATH=/usr/local/lib:/usr/lib:/lib
export HOME=/root
export XDG_RUNTIME_DIR=/tmp/xdg-openauto
mkdir -p "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"

# Qt5 LinuxFB + GStreamer + Fontconfig
export QT_QPA_PLATFORM=linuxfb:fb=/dev/fb0
export QT_QPA_FONTDIR=/usr/share/fonts/ttf-dejavu
export GST_PLUGIN_SYSTEM_PATH=/usr/lib/gstreamer-1.0

# Auto-detect touchscreen evdev node (prefer gt9xx on Lenovo Tab M7)
TOUCH_DEV=""
for ev in /sys/class/input/event*; do
    [ -e "$ev/device/name" ] || continue
    NAME=$(cat "$ev/device/name" 2>/dev/null || true)
    NODE="/dev/input/$(basename "$ev")"
    case "$NAME" in
        *gt9xx*|*touch*|*Touch*|*goodix*|*fts*)
            TOUCH_DEV="$NODE"
            break
            ;;
    esac
done
if [ -z "$TOUCH_DEV" ] && [ -e /dev/input/event0 ]; then
    TOUCH_DEV="/dev/input/event0"
fi
if [ -n "$TOUCH_DEV" ]; then
    export QT_QPA_GENERIC_PLUGINS="evdevtouch:${TOUCH_DEV}"
fi

# Wake framebuffer and ensure backlight is on
echo 0 > /sys/class/graphics/fb0/blank 2>/dev/null || true

exec /usr/local/bin/autoapp
