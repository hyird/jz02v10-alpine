#!/usr/bin/env bash
# Fresh build only. All output stays in the directory supplied by the caller.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
tarball=$(realpath "${1:?usage: build-kernel.sh linux-6.18.71.tar.xz NEW_OUTPUT_DIR}")
out=$(realpath -m "${2:?provide an unused output directory}")
printf '%s  %s\n' d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536 "$tarball" | sha256sum -c -
mkdir "$out"
src=$out/linux
obj=$out/obj
stage=$out/stage
mkdir "$src" "$obj" "$stage"
tar -xJf "$tarball" --strip-components=1 -C "$src"
for patchfile in "$repo"/kernel/patches/*.patch; do
    patch -d "$src" -p1 --batch --fuzz=0 < "$patchfile"
done
board=msm8916-thwc-jz02v10
cp "$repo/kernel/$board.dts" "$src/arch/arm64/boot/dts/qcom/"
cp "$repo/kernel/config" "$obj/.config"
export ARCH=arm64 CROSS_COMPILE=${CROSS_COMPILE:-aarch64-linux-gnu-}
export LOCALVERSION='' KBUILD_BUILD_TIMESTAMP='2026-12-23 00:00:00 UTC'
export KBUILD_BUILD_USER=builder KBUILD_BUILD_HOST=jz02 KBUILD_BUILD_VERSION=1
kmake() { make -s -C "$src" O="$obj" "$@"; }
kmake olddefconfig
"$src/scripts/diffconfig" "$repo/kernel/config" "$obj/.config" | tee "$out/config.diff"
kmake -j"${JOBS:-$(nproc)}" Image.gz modules "qcom/$board.dtb"
kmake INSTALL_MOD_STRIP=1 INSTALL_MOD_PATH="$stage" modules_install
rel=$(cat "$obj/include/config/kernel.release")
test "$rel" = '6.18.71-jz02v10'
tree="$stage/lib/modules/$rel"
if [[ -L "$tree/build" ]]; then unlink "$tree/build"; fi
# Keep drivers used during early firmware setup uncompressed.
while IFS= read -r -d '' module; do
    case "$module" in
        */fs/squashfs/*|*/remoteproc/*|*/soc/qcom/*|*/rpmsg/*|*/wcn36xx/*|*/net/wwan/*|*/net/ethernet/qualcomm/*) continue;;
    esac
    gzip -9nc "$module" > "$module.gz"
    if (( $(stat -c %b "$module.gz") >= $(stat -c %b "$module") )); then
        rm -- "$module.gz"
    else
        gzip -dc "$module.gz" | cmp - "$module"
        rm -- "$module"
    fi
done < <(find "$tree/kernel" -type f -name '*.ko' -print0)
depmod -e -F "$obj/System.map" -b "$stage" "$rel" 2>"$out/depmod.log"
if [[ -s "$out/depmod.log" ]]; then cat "$out/depmod.log" >&2; exit 1; fi
for driver in squashfs qcom_wcnss_pil wcn36xx qcom_q6v5_mss qcom_bam_dmux rpmsg_wwan_ctrl venus_core venus_enc venus_dec nft_chain_nat btqcomsmd btqca nft_socket nft_tproxy nf_tproxy_ipv4 nf_tproxy_ipv6; do
    modprobe -d "$stage" -S "$rel" --show-depends "$driver"
done > "$out/dependencies.log"
cp "$obj/arch/arm64/boot/Image.gz" "$out/"
cp "$obj/arch/arm64/boot/dts/qcom/$board.dtb" "$out/board.dtb"
(
    cd "$stage"
    find "lib/modules/$rel" -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > "$out/modules.sha256"
    tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -cf - "lib/modules/$rel" | gzip -9nc > "$out/modules.tar.gz"
)
(cd "$out" && sha256sum Image.gz board.dtb modules.tar.gz)
