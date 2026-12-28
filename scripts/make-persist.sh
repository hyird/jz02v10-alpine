#!/usr/bin/env bash
# Extract this unit's calibration to a private image, never into a release.
set -euo pipefail
umask 077
export LC_ALL=C
[[ $EUID == 0 && $# == 2 ]] || { echo 'usage: sudo bash scripts/make-persist.sh STOCK_EMMC_OR_P24.img NEW_PERSIST.img' >&2; exit 1; }
src=$(realpath "$1")
out=$(realpath -m "$2")
[[ -f "$src" && ! -e "$2" && ! -L "$2" && -d $(dirname "$out") ]]
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
case $(stat -c %s "$src") in
    33554432) img="$src";;
    3909091328)
        python3 - "$src" <<'PY'
import sys,struct,zlib
with open(sys.argv[1],'rb') as f:
    d=f.read(17408)
h=bytearray(d[512:604])
crc=struct.unpack_from('<I',h,16)[0]
h[16:20]=bytes(4)
pos,n,size,c=struct.unpack_from('<QIII',h,72)
t=d[1024:1024+n*size]
p=t[23*128:24*128]
if not (h[:8]==b'EFI PART' and zlib.crc32(h)==crc and (pos,n,size)==(2,28,128)
        and zlib.crc32(t)==c and p[56:].decode('utf-16le').rstrip('\0')=='persist'
        and struct.unpack_from('<QQ',p,32)==(2067552,2133087)):
    sys.exit('not the expected factory GPT / p24')
PY
        dd if="$src" of=stock.ext4 bs=512 skip=2067552 count=65536 status=none
        img=stock.ext4;;
    *) echo 'Expected stock 32 MiB ext4 persist or a factory eMMC backup' >&2; exit 1;;
esac
mkdir files
check_files() {
    [[ $(stat -c '%s:%u:%g:%a' "$1/WCNSS_qcom_wlan_nv.bin") == 29816:0:0:644 ]]
    [[ $(stat -c '%s:%u:%g:%a' "$1/.bt_nv.bin") == 9:1002:1002:600 ]]
}
for f in WCNSS_qcom_wlan_nv.bin .bt_nv.bin; do
    debugfs -R "dump -p /$f files/$f" "$img"
done
check_files files
chown 1000:1000 files
chmod 0771 files
touch -d @0 files
mksquashfs files fs -comp gzip -b 32768 -noappend -no-xattrs -no-progress -quiet -processors 1 -mkfs-time 0
n=$(stat -c %s fs)
(( n <= 32768 )) || { echo "SquashFS too large ($n bytes)" >&2; exit 1; }
truncate -s 32768 fs
unsquashfs -quiet -no-progress -d check fs
check_files check
cmp files/WCNSS_qcom_wlan_nv.bin check/WCNSS_qcom_wlan_nv.bin
cmp files/.bt_nv.bin check/.bt_nv.bin
# Exclusive creation prevents accidentally replacing a calibration image.
( set -C; cat fs > "$out" )
cmp fs "$out"
echo "Verified private p12 image. SquashFS $n bytes padded to 32768 bytes."
