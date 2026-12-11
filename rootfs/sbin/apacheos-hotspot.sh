#!/bin/sh
# Switch the ApacheOS hotspot (ap0) on or off at runtime: apacheos-hotspot.sh on|off
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
AP_IP=192.168.50.1

log() { echo "apacheos-hotspot: $*"; echo "apacheos-hotspot: $*" > /dev/kmsg 2>/dev/null; }

case "$1" in
off)
    killall hostapd udhcpd 2>/dev/null
    ip link set ap0 down 2>/dev/null
    log "hotspot off"
    ;;
on)
    if [ ! -e /sys/class/net/ap0 ]; then
        exec /sbin/apacheos-wifi.sh
    fi
    pidof hostapd >/dev/null && { log "hotspot already on"; exit 0; }
    ip link set ap0 up
    ip addr add "$AP_IP/24" dev ap0 2>/dev/null
    mkdir -p /run/hostapd /var/lib/misc
    touch /var/lib/misc/udhcpd.leases
    hostapd -B -t /etc/hostapd/hostapd.conf >/var/log/hostapd.log 2>&1 || { log "hostapd failed"; exit 1; }
    pidof udhcpd >/dev/null || udhcpd /etc/udhcpd.conf || log "udhcpd failed"
    log "hotspot on"
    ;;
*)
    echo "usage: $0 on|off" >&2
    exit 2
    ;;
esac
