#!/bin/sh
# Bring up MT6739 CONSYS Wi-Fi and start the ApacheOS hotspot (ap0, 192.168.50.1/24).
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
MOD=/lib/modules
AP_IP=192.168.50.1

log() { echo "apacheos-wifi: $*"; echo "apacheos-wifi: $*" > /dev/kmsg 2>/dev/null; }

wait_for() {
    i=0
    while [ ! -e "$1" ] && [ "$i" -lt "${2:-50}" ]; do
        sleep 0.2
        mdev -s
        i=$((i + 1))
    done
    [ -e "$1" ]
}

insmod "$MOD/wmt_drv.ko" || log "wmt_drv insmod failed"
wait_for /dev/wmtdetect || { log "no /dev/wmtdetect"; exit 1; }

setsid /usr/bin/wmt_init /vendor/firmware/ROMv2_lm_patch_1_1_hdr.bin 0x23 >/var/log/wmt_init.log 2>&1 &
wait_for /dev/stpwmt || { log "no /dev/stpwmt"; exit 1; }
sleep 2

insmod "$MOD/wmt_chrdev_wifi.ko" || log "wmt_chrdev_wifi insmod failed"
insmod "$MOD/wlan_drv_gen2.ko" || log "wlan_drv_gen2 insmod failed"
wait_for /dev/wmtWifi || { log "no /dev/wmtWifi"; exit 1; }

n=0
until echo 1 > /dev/wmtWifi 2>/dev/null; do
    n=$((n + 1))
    [ "$n" -ge 3 ] && { log "Wi-Fi power on failed"; exit 1; }
    sleep 2
done
wait_for /sys/class/net/wlan0 || { log "no wlan0"; exit 1; }

echo AP > /dev/wmtWifi || { log "AP mode switch failed"; exit 1; }
wait_for /sys/class/net/ap0 || { log "no ap0"; exit 1; }

ip addr add "$AP_IP/24" dev ap0 2>/dev/null
ip link set ap0 up
mkdir -p /run/hostapd /var/lib/misc
touch /var/lib/misc/udhcpd.leases
hostapd -B -t /etc/hostapd/hostapd.conf >/var/log/hostapd.log 2>&1 || { log "hostapd failed"; exit 1; }
udhcpd /etc/udhcpd.conf || log "udhcpd failed"
log "hotspot up on ap0 ($AP_IP)"
