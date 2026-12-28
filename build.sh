#!/usr/bin/env bash
# Linux x86_64 host. Rebuild without a running stick, raw disk or previous image.
set -euo pipefail
umask 022
export LC_ALL=C PYTHONUTF8=1
REPO=$(cd "$(dirname "$0")" && pwd)
cd "$REPO"
source scripts/sources.sh
[[ $EUID == 0 && $(uname -m) == x86_64 ]] || { echo 'Requires Linux x86_64 root (APK owners and ARM package scripts)' >&2; exit 1; }
DIST=$(realpath -m "${DISTFILES:-$REPO/downloads}")
build=$(realpath -m "${BUILD_ROOT:-$REPO/build}")
out=$(realpath -m "${1:-$REPO/out}")
[[ ! -e "$out" && ! -L "$out" ]] || { echo "Use a fresh output directory: $out" >&2; exit 1; }
for tool in apk unshare qemu-aarch64-static curl make aarch64-linux-gnu-gcc mkbootimg mke2fs e2fsck debugfs img2simg simg2img unsquashfs depmod modprobe meson ninja python3; do
    command -v "$tool" >/dev/null || { echo "Missing $tool" >&2; exit 1; }
done
mkdir -p "$DIST" "$build" "$(dirname "$out")"
WORK=$(mktemp -d "$build/jz02.XXXXXXXX")
export REPO DIST WORK
[[ "$WORK" != *" "* ]] || { echo 'Use a native Linux path without spaces' >&2; exit 1; }
echo "Private build directory: $WORK"
export JOBS=${JOBS:-$(nproc)}
if [[ -n "${SSH_PUBKEY:-}" ]]; then
    SSH_PUBKEY=$(realpath "$SSH_PUBKEY")
    export SSH_PUBKEY
    [[ -s "$SSH_PUBKEY" ]]
fi
(cd partitions && sha256sum -c SHA256SUMS)
(cd board && sha256sum -c SHA256SUMS)
python3 scripts/firmware.py check

fetch() {
    local name=${1##*/} path="$DIST/${1##*/}"
    if [[ ! -s "$path" ]]; then
        curl -fLSs --proto '=https' --proto-redir '=https' --retry 3 -o "$WORK/$name.part" "$1"
        verify_archive "$2" "$WORK/$name.part"
        install -m644 "$WORK/$name.part" "$path"
    fi
    verify_archive "$2" "$path"
}

fetch "https://cdn.kernel.org/pub/linux/kernel/v${KERNEL_VERSION%%.*}.x/$KERNEL_ARCHIVE" "$KERNEL_SHA256"
fetch "https://dl-cdn.alpinelinux.org/alpine/$ALPINE_BRANCH/releases/aarch64/$MINI_ARCHIVE" "$MINI_SHA256"
fetch "https://distfiles.alpinelinux.org/distfiles/$ALPINE_BRANCH/$LIBQMI_ARCHIVE" "$LIBQMI_SHA256"

bash scripts/build-kernel.sh "$DIST/$KERNEL_ARCHIVE" "$WORK/kernel"
bash scripts/rootfs.sh
python3 scripts/firmware.py package "$WORK" "$out"
echo "Build complete: $out"
