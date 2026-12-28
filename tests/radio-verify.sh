#!/bin/sh
# JZ02_V10 runtime checks. Run as root after normal AP and modem startup.
set -eu
export NO_COLOR=1 LC_ALL=C PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
test "$(uname -r)" = 6.18.71-jz02v10
cat /proc/uptime
dbg=/sys/kernel/debug
reg=$dbg/regulator/regulator_summary
grep -E ' l7 | l13 |a204000.remoteproc-vddpx|ci_hdrc.0.ulpi-v3p3' "$reg"
awk '$1=="l7" {on=1;next} $1 ~ /^l[0-9]+$/ {on=0} on && $1=="a204000.remoteproc-vddpx" && /1800mV/ {ok=1} END {exit !ok}' "$reg"
! grep -q 'a204000.remoteproc-vddcx' "$reg" || exit 1
grep -Eq ' l13 .*3075mV' "$reg"
awk '/^clock:/ {r=$2} /^actual clock:/ {a=$3} END {print "requested_hz=" r, "actual_hz=" a;exit !(r==a && a==177777777)}' "$dbg/mmc0/ios"
test "$(cat /sys/fs/ext4/mmcblk0p14/errors_count)" = 0
test "$(cat /sys/class/block/mmcblk0p12/start)" = 19528
test "$(cat /sys/class/block/mmcblk0p12/size)" = 64
test "$(cat /sys/class/block/mmcblk0p13/start)" = 19592
test "$(cat /sys/class/block/mmcblk0p13/size)" = 32768
test "$(cat /sys/class/block/mmcblk0p14/start)" = 52360
grep -q '^/dev/mmcblk0p12 /mnt/persist squashfs ro,' /proc/mounts
test "$(stat -c '%s:%u:%g:%a' /mnt/persist/WCNSS_qcom_wlan_nv.bin)" = 29816:0:0:644
test "$(stat -c '%s:%u:%g:%a' /mnt/persist/.bt_nv.bin)" = 9:1002:1002:600
test "$(readlink /lib/firmware/wlan/prima/WCNSS_qcom_wlan_nv.bin)" = /mnt/persist/WCNSS_qcom_wlan_nv.bin
test "$(wc -l <"$dbg/devices_deferred")" = 0
test "$(cat /proc/sys/kernel/tainted)" = 0
test "$(cat /sys/class/udc/*/state)" = configured
test "$(grep -l '^running$' /sys/class/remoteproc/remoteproc*/state |wc -l)" = 2
test "$(cat /sys/class/net/wlan0/carrier)" = 1
iw dev wlan0 info | grep 'type AP'
iw dev wlan0 info | grep -E 'ssid JZ02-V10|width:'
test -c /dev/ttyGS0
test "$(cat /proc/sys/net/ipv4/ip_forward)" = 1
nft list chain ip jz02_usb postrouting | grep -F 'ip saddr 192.168.68.0/24 oifname "wwan*" masquerade'
nft list chain ip jz02_ap postrouting | grep -F 'ip saddr 192.168.78.0/24 oifname "wwan*" masquerade'
test "$(pidof dnsmasq | wc -w)" = 1
if [ -d /sys/class/net/usb0 ]; then
    ip -4 addr show dev usb0 | grep '192.168.68.1/24'
else
    grep -qx off /etc/jz02/rndis
fi
nft list chain ip jz02_usb input | grep -F 'iifname != "usb0" ip daddr 192.168.68.1 drop'
/usr/sbin/sshd -G | grep -ix 'listenaddress 192.168.68.1:22'
grep -E 'wcn36xx_(tx|rx)|smsm .*bam-dmux' /proc/interrupts
log=$(busybox dmesg -r)
printf '%s\n' "$log" | grep -F 'WCNSS acknowledged ssr:modem:after_powerup'
printf '%s\n' "$log" | awk '/^<[0-3]>/ {n++} /^<4>/ {w++;if(!/KASLR disabled due to lack of seed/)u++} END{printf "priority_0_to_3=%d warnings=%d other_warnings=%d\n",n,w,u;exit n||u}'
if printf '%s\n' "$log" | grep -Ei 'Oops:|Kernel panic|Call trace:|WARNING: CPU:|I/O error|remoteproc.*crash|EXT4-fs error'; then exit 1;fi
echo 'PASS WCNSS PX supply, modem ACK, AP, USB, eMMC, kernel health'
