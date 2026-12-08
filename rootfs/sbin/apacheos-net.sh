#!/sbin/busybox sh
exec >> /dev/kmsg 2>&1
echo "ApacheOS: apacheos-net.sh starting"
sleep 5
echo "ApacheOS: stopping zygote/surfaceflinger if running"
stop surfaceflinger 2>/dev/null || true
stop zygote 2>/dev/null || true
stop bootanim 2>/dev/null || true
setprop sys.usb.config adb 2>/dev/null || true
echo "ApacheOS: memory status:"
/sbin/busybox free -m
echo "ApacheOS: wmt/wlan/bt status:"
/sbin/busybox ls -l /dev/wmtWifi /dev/stpbt /dev/fb0 2>/dev/null || true
/sbin/busybox ip link 2>/dev/null || true
