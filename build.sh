#!/usr/bin/env bash
# Linux x86_64 host. Rebuild without a running stick, raw disk or previous image.
set -euo pipefail
umask 022
export LC_ALL=C PYTHONUTF8=1
export REPO=$(cd "$(dirname "$0")" && pwd)
cd "$REPO"
[[ $EUID == 0 && $(uname -m) == x86_64 ]] || { echo 'Requires Linux x86_64 root (APK owners and ARM package scripts)' >&2; exit 1; }
export DIST=$(realpath -m "${DISTFILES:-$REPO/downloads}")
build=$(realpath -m "${BUILD_ROOT:-$REPO/build}")
out=$(realpath -m "${1:-$REPO/out}")
[[ ! -e "$out" && ! -L "$out" ]] || { echo "Use a fresh output directory: $out" >&2; exit 1; }
for tool in apk unshare qemu-aarch64-static curl make aarch64-linux-gnu-gcc mkbootimg mke2fs e2fsck debugfs img2simg simg2img unsquashfs depmod modprobe meson ninja python3; do
    command -v "$tool" >/dev/null || { echo "Missing $tool" >&2; exit 1; }
done
mkdir -p "$DIST" "$build" "$(dirname "$out")"
export WORK=$(mktemp -d "$build/jz02.XXXXXXXX")
[[ "$WORK" != *" "* ]] || { echo 'Use a native Linux path without spaces' >&2; exit 1; }
echo "Private build directory: $WORK"
export JOBS=${JOBS:-$(nproc)}
if [[ -n "${SSH_PUBKEY:-}" ]]; then
    export SSH_PUBKEY=$(realpath "$SSH_PUBKEY")
    [[ -s "$SSH_PUBKEY" ]]
fi
(cd partitions && sha256sum -c SHA256SUMS)
(cd board && sha256sum -c SHA256SUMS)
python3 scripts/firmware.py check
fetch() {
    local name=${1##*/} path="$DIST/${1##*/}"
    if [[ ! -s "$path" ]]; then
        curl -fLSs --proto '=https' --proto-redir '=https' --retry 3 -o "$WORK/$name.part" "$1"
        printf '%s  %s\n' "$2" "$WORK/$name.part" | sha256sum -c -
        install -m644 "$WORK/$name.part" "$path"
    fi
    printf '%s  %s\n' "$2" "$path" | sha256sum -c -
}
kernel=linux-6.18.71.tar.xz
export MINI=alpine-minirootfs-3.25.1-aarch64.tar.gz
export QMI=libqmi-1cad48593c8335b9b18992f97bf5320b110a112a.tar.gz
fetch "https://cdn.kernel.org/pub/linux/kernel/v6.x/$kernel" d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536
fetch "https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/aarch64/$MINI" ec3045bc27d4fdb0a6f4405f7f8a71058477832225c03f853f062e949d442964
fetch "https://distfiles.alpinelinux.org/distfiles/v3.25/$QMI" ba4e7f208f9cce14408bc186c2d9b6d9d6354bc1e47b77f8a477432826b98052
bash scripts/build-kernel.sh "$DIST/$kernel" "$WORK/kernel"
bash scripts/rootfs.sh
python3 scripts/firmware.py package "$WORK" "$out"
echo "Build complete: $out"
