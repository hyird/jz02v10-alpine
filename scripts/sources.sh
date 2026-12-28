# Pinned inputs shared by the full build and standalone component builds.
readonly KERNEL_VERSION=6.18.71
readonly KERNEL_ARCHIVE="linux-$KERNEL_VERSION.tar.xz"
readonly KERNEL_SHA256=d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536

readonly ALPINE_VERSION=3.25.1
readonly ALPINE_BRANCH="v${ALPINE_VERSION%.*}"
readonly MINI_ARCHIVE="alpine-minirootfs-$ALPINE_VERSION-aarch64.tar.gz"
readonly MINI_SHA256=ec3045bc27d4fdb0a6f4405f7f8a71058477832225c03f853f062e949d442964

readonly LIBQMI_SOURCE=libqmi-1cad48593c8335b9b18992f97bf5320b110a112a
readonly LIBQMI_ARCHIVE="$LIBQMI_SOURCE.tar.gz"
readonly LIBQMI_SHA256=ba4e7f208f9cce14408bc186c2d9b6d9d6354bc1e47b77f8a477432826b98052

verify_archive() {
    printf '%s  %s\n' "$1" "$2" | sha256sum -c -
}
