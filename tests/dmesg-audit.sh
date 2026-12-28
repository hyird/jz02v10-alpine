#!/bin/sh
# Read-only report for Alpine BusyBox. No dmesg -c, mounting, network probes or power transitions.
set -eu
export LC_ALL=C PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
printf 'UTC=%s kernel=%s uptime_s=%s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" "$(uname -r)" "$(cut -d' ' -f1 /proc/uptime)"
log=$(busybox dmesg -r)
printf '%s\n' "$log" | awk '
/^<[0-7]>/ {
   p=substr($0,2,1)+0
   n[p]++
   if (p <= 4) {
      if ($0 ~ /KASLR disabled|qcom-smsm smsm: mbox_request_channel|msm_hsusb .*Failed to create device link|check access for rdinit=\/init|mmc0: Card appears overclocked|qcom-wcnss-pil .*supply vddcx|l13: voltage operation not allowed|qcom-wcnss-pil .*unexpected response to sysmon event/) print
      else {hidden++; print substr($0,1,3) " other message (inspect locally with busybox dmesg -r)"}
   } else if ($0 ~ /psci: .*failed to set PC mode|CPUidle PSCI: Initialized|VFS: Mounted root|WCNSS acknowledged|sync-only link|Run \/sbin\/init as init process|random: crng init done/) print
   if (tolower($0) ~ /kernel panic|oops:|call trace:|watchdog:.*lockup|warning: cpu:|remoteproc.*crash|ext4-fs error|i\/o error|mmc0:.*(error|timeout)/) fatal++
}
END {
   printf "emerg=%d alert=%d crit=%d err=%d warn=%d other_redacted=%d crash_or_io_markers=%d\n",n[0],n[1],n[2],n[3],n[4],hidden,fatal
}'
show() {
    if test -r "$1"; then printf '%s=%s\n' "$1" "$(cat "$1")"; fi
}
show /proc/sys/kernel/tainted
show /proc/sys/kernel/randomize_va_space
show /sys/fs/ext4/mmcblk0p14/errors_count
show /sys/devices/system/cpu/online
show /sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq
show /sys/devices/system/cpu/cpufreq/boost
for st in /sys/devices/system/cpu/cpu[0-9]*/cpuidle/state*; do
    test -r "$st/usage" || continue
    printf '%s %s usage=%s rejected=%s\n' "$st" "$(cat "$st/name")" "$(cat "$st/usage")" "$(cat "$st/rejected")"
done
debug=/sys/kernel/debug
if test -r "$debug/devices_deferred"; then
    printf 'devices_deferred=%s\n' "$(wc -l <"$debug/devices_deferred")"
fi
if test -r "$debug/mmc0/ios"; then grep 'clock:\|timing spec:' "$debug/mmc0/ios" || :; fi
if test -r "$debug/regulator/regulator_summary"; then
    grep -E '^( +l(7|13) +| +ci_hdrc\.0\.ulpi-| +a204000\.remoteproc-vdd)' "$debug/regulator/regulator_summary" || :
fi
for d in /sys/bus/platform/devices/smsm /sys/bus/platform/devices/78d9000.usb /sys/bus/ulpi/devices/ci_hdrc.0.ulpi /sys/bus/platform/devices/remoteproc; do
    printf '%s driver=%s\n' "$d" "$(readlink "$d/driver" || echo unbound)"
done
for r in /sys/class/remoteproc/remoteproc*; do show "$r/name"; show "$r/state"; done
for u in /sys/class/udc/*; do show "$u/state"; done
if command -v iw >/dev/null; then
    iw dev wlan0 info 2>/dev/null | awk '/type AP/ {print "wlan0=AP"}'
fi
