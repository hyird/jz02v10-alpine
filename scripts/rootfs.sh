#!/usr/bin/env bash
# Called by build.sh. Never populate from an installed system or live data.
set -euo pipefail
: "${WORK:?}" "${REPO:?}" "${DIST:?}"
source "$REPO/scripts/sources.sh"
cd "$WORK"
export R="$WORK/root" T="$WORK/host"
mkdir "$R" "$T" extras sysroot vim
mkdir -p "$T/usr/bin"
cp "$(command -v qemu-aarch64-static)" "$T/usr/bin/"
tar xzf "$DIST/$MINI_ARCHIVE" --numeric-owner -C "$R"
mirror=${APK_MIRROR:-https://dl-cdn.alpinelinux.org/alpine}
[[ "$mirror" == https://* ]]
printf '%s\n' "$mirror/$ALPINE_BRANCH"/{main,community} > "$R/etc/apk/repositories"
mapfile -t packages < "$REPO/overlay/etc/apk/world"
apkcmd=(apk --root "$R" --arch aarch64 --keys-dir "$R/etc/apk/keys")
isolated() { bash "$REPO/scripts/apk-isolated.sh" "$@"; }
isolated "${apkcmd[@]}" add "${packages[@]}"
"${apkcmd[@]}" fetch -o "$WORK/extras" musl-dev linux-headers glib-dev tzdata vim vim-common xxd
apk --keys-dir "$R/etc/apk/keys" verify extras/*.apk
cp -a "$R/lib" "$R/usr" sysroot/
for f in extras/{musl-dev,linux-headers,glib-dev}-*.apk; do
    tar --warning=no-unknown-keyword -xzf "$f" -C sysroot usr
done
unset TEST_BUILD
bash "$REPO/scripts/build-jz.sh" "$WORK/sysroot" "$DIST/$LIBQMI_ARCHIVE" "$WORK/jz-build"
install -D -m755 jz-build/jz "$R/usr/local/sbin/jz"

# Keep the terminal editor and common syntax definitions out of the build sysroot.
for f in extras/{vim-*,xxd-*}.apk; do
    tar --warning=no-unknown-keyword -xzf "$f" -C vim usr
done
install -D -m755 vim/usr/bin/vim "$R/usr/local/libexec/vim"
install -D -m755 vim/usr/bin/xxd "$R/usr/local/bin/xxd"
runtime="$R/usr/local/share/vim/vim92"
mkdir -p "$runtime"/{syntax,doc,ftplugin,indent,colors,autoload,plugin}
(
    cd vim/usr/share/vim/vim92
    cp -a LICENSE README.txt defaults.vim filetype.vim ftoff.vim ftpl*.vim indent.vim indoff.vim scripts.vim import "$runtime/"
    cp -a colors/{default,desert,habamax}.vim "$runtime/colors/"
    mkdir -p "$runtime/colors/lists"
    cp colors/lists/default.vim "$runtime/colors/lists/"
    cp syntax/{python2,ruby,eruby,jinja,dtd,vb,scheme,perl,tcl}.vim "$runtime/syntax/"
    cp autoload/{htmlcomplete,htmlfold,javascriptcomplete,csscomplete,xmlcomplete,xmlformat}.vim "$runtime/autoload/"
    cp -a autoload/{dist,ccomplete.vim,paste.vim,python.vim,python3complete.vim,syntaxcomplete.vim,vimcomplete.vim,gzip.vim,tar.vim,zip.vim} "$runtime/autoload/"
    cp plugin/{gzip,matchparen,tarPlugin,zipPlugin}.vim "$runtime/plugin/"
    cp doc/{help,uganda}.txt "$runtime/doc/"
    for s in bash c cfg conf cpp crontab css diff dnsmasq dosini fstab gitcommit html javascript json lua make manual markdown nginx nosyntax passwd python resolv sh sshconfig sshdconfig syncolor synload syntax toml udevrules vim xml yaml; do
        for dir in syntax ftplugin indent; do
            if [[ -f "$dir/$s.vim" ]]; then cp "$dir/$s.vim" "$runtime/$dir/"; fi
        done
    done
)
cat > "$R/usr/local/bin/vim" <<'EOF'
#!/bin/sh
export VIM=/usr/local/share/vim VIMRUNTIME=/usr/local/share/vim/vim92
exec /usr/local/libexec/vim "$@"
EOF
chmod 755 "$R/usr/local/bin/vim"
echo 'export EDITOR=vim VISUAL=vim' > "$R/etc/profile.d/90-jz-vim.sh"
tar --warning=no-unknown-keyword -xzf extras/tzdata-*.apk -C vim usr/share/zoneinfo
for zone in UTC Asia/Shanghai; do
    install -D -m644 "vim/usr/share/zoneinfo/$zone" "$R/usr/share/zoneinfo/$zone"
done

# Firmware is mounted before udev. Only the regular file names become symlinks.
tar -xzf kernel/modules.tar.gz -C "$R"
(cd "$R" && sha256sum -c "$WORK/kernel/modules.sha256" > "$WORK/modules.check")
install -m644 "$REPO/board/radio.sqfs" "$R/lib/radio.sqfs"
mkdir -p "$R/lib/jz02-radio" "$R/lib/firmware"
unsquashfs -no-progress -quiet -d radio "$R/lib/radio.sqfs"
for f in radio/*; do
    [[ -f "$f" && ! -L "$f" ]]
    ln -s "../jz02-radio/${f##*/}" "$R/lib/firmware/${f##*/}"
done
install -D -m644 "$REPO/board/venus.mbn" "$R/lib/firmware/qcom/venus-1.8/venus.mbn"
mkdir -p "$R/mnt/persist" "$R/lib/firmware/wlan/prima"
ln -s /mnt/persist/WCNSS_qcom_wlan_nv.bin "$R/lib/firmware/wlan/prima/WCNSS_qcom_wlan_nv.bin"
test -z "$(find "$R" -type f \( -name WCNSS_qcom_wlan_nv.bin -o -name .bt_nv.bin \) -print -quit)"

# Leave the target's stock OpenRC scripts intact. Install only this board's overlay.
# Git archives may contain group-writable files. Preserve APK directory ownership.
while IFS= read -r -d '' entry; do
    path=${entry#"$REPO/overlay/"}
    mode=644
    if [[ "$path" == etc/init.d/* ]]; then mode=755; fi
    install -D -m "$mode" "$entry" "$R/$path"
done < <(find "$REPO/overlay" -type f -print0)
chmod 755 "$R"
printf '%s\n' '::sysinit:/sbin/openrc sysinit' '::sysinit:/sbin/openrc boot' \
    '::wait:/sbin/openrc default' 'ttyGS0::respawn:/sbin/getty -L 115200 ttyGS0 vt100' \
    '::ctrlaltdel:/sbin/reboot' '::shutdown:/sbin/openrc shutdown' > "$R/etc/inittab"
printf '%s\n' 'jz02-alpine' > "$R/etc/hostname"
printf '%s\n' '127.0.0.1 localhost' '127.0.1.1 jz02-alpine' '::1 localhost' > "$R/etc/hosts"
sed -i 's/^root:[^:]*:/root::/' "$R/etc/shadow"
sed -i 's/^Subsystem[[:space:]].*/Subsystem sftp internal-sftp/' "$R/etc/ssh/sshd_config"
printf '\nAllowTcpForwarding no\nGatewayPorts no\nX11Forwarding no\n' >> "$R/etc/ssh/sshd_config.d/10-jz02.conf"
if [[ -n "${SSH_PUBKEY:-}" ]]; then
    install -d -m700 "$R/root/.ssh"
    python3 "$REPO/scripts/provision.py"
    sed -i 's/^root::/root:NP:/' "$R/etc/shadow"
    sed -i -e 's/^PermitRootLogin yes$/PermitRootLogin prohibit-password/' \
        -e 's/^PasswordAuthentication yes$/PasswordAuthentication no/' \
        -e 's/^PermitEmptyPasswords yes$/PermitEmptyPasswords no/' "$R/etc/ssh/sshd_config.d/10-jz02.conf"
    echo 'AuthenticationMethods publickey' >> "$R/etc/ssh/sshd_config.d/10-jz02.conf"
else
    grep -q '^root::' "$R/etc/shadow"
fi
for level in sysinit boot default shutdown; do
    case "$level" in
        sysinit) services='devfs dmesg procfs sysfs jz02-radio udev udev-trigger udev-settle';;
        boot) services='modules fsck root localmount bootmisc hostname loopback machine-id sysctl seedrng udev-postmount syslog swclock';;
        default) services='jz02-usb dnsmasq sshd rmtfs jz-qmid ntpd jz02-ap';;
        shutdown) services='killprocs savecache mount-ro';;
    esac
    for s in $services; do
        test -x "$R/etc/init.d/$s"
        ln -sfn "/etc/init.d/$s" "$R/etc/runlevels/$level/$s"
    done
done
touch "$R/var/lib/misc/openrc-shutdowntime"
find "$R/var/cache/apk" -type f -name 'APKINDEX.*' -delete
test ! -e "$R/etc/machine-id" || truncate -s0 "$R/etc/machine-id"
test -z "$(find "$R/etc/ssh" -name 'ssh_host_*' -print -quit)"
isolated chroot "$R" /bin/sh -ec '
    /usr/local/sbin/jz help
    /usr/sbin/dnsmasq --test
    grep -qx ttyGS0 /etc/securetty
    test -x /sbin/getty
    /usr/local/bin/vim --version >/dev/null
    for ft in sh c conf python vim html markdown nginx xml; do
        /usr/local/bin/vim -Nu NONE -n -i NONE -es -c "filetype plugin indent on" -c "syntax on" -c "set ft=$ft" -c "qall!"
    done
    test -x /sbin/init
    test -x /usr/bin/rmtfs
    test -x /usr/sbin/ntpd
    test -x /usr/sbin/hostapd
    sed "s/^driver=nl80211$/driver=none/" /etc/jz02/hostapd.conf >/tmp/hostapd-check.conf
    timeout 2 /usr/sbin/hostapd /tmp/hostapd-check.conf 2>&1 | grep "AP-ENABLED"
    rm /tmp/hostapd-check.conf
    /usr/sbin/sshd -G | grep -iqx "listenaddress 192.168.68.1:22"
    if test -s /root/.ssh/authorized_keys; then
        /usr/sbin/sshd -G | grep -iqx "authenticationmethods publickey"
    else
        /usr/sbin/sshd -G | grep -iqx "permitemptypasswords yes"
        /usr/sbin/sshd -G | grep -iqx "permitrootlogin yes"
        /usr/sbin/sshd -G | grep -iqx "passwordauthentication yes"
    fi
    test -x /usr/sbin/sshd
'
blocks=$(python3 "$REPO/scripts/firmware.py" blocks)
mke2fs -q -t ext4 -F -b 4096 -L JZ02-ALPINE -m 1 -O ^orphan_file \
    -E lazy_itable_init=0,lazy_journal_init=0 -d "$R" rootfs.ext4 "$blocks"
e2fsck -fn rootfs.ext4
img2simg rootfs.ext4 rootfs.img 4096
simg2img rootfs.img roundtrip.ext4
cmp rootfs.ext4 roundtrip.ext4
e2fsck -fn roundtrip.ext4
debugfs -R 'stat /usr/local/sbin/jz' roundtrip.ext4 2>/dev/null | grep 'Type: regular'
echo 'Sparse image round-trip OK'
