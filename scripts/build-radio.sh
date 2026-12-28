#!/usr/bin/env bash
# Rebuild the known radio archive from local, unpacked firmware only.
set -euo pipefail
export LC_ALL=C
src=$(realpath "${1:?usage: build-radio.sh FIRMWARE_DIRECTORY NEW_FILE}")
out=$(realpath -m "${2:?provide an unused output filename}")
[[ ! -e "$out" && ! -L "$out" ]]
d=$(mktemp -d)
trap 'rm -rf -- "$d"' EXIT
mkdir "$d/input"
files=(mba.mbn modem.mdt modem.b{00,01,02,03,04,05,06,07,10,12,13,15,16,17,18,19,20,21,24,25,26,27}
       wcnss.mdt wcnss.b{00,01,02,04,06,09,10,11})
for name in "${files[@]}"; do
    [[ -f "$src/$name" && ! -L "$src/$name" ]] || { echo "Expected a regular file: $name" >&2; exit 1; }
    cp -a "$src/$name" "$d/input/"
done
chmod 755 "$d/input"
touch -d @1798394098 "$d/input"
cd "$d/input"
if [[ $(sha256sum * | sha256sum | cut -d' ' -f1) != 05772949b09a77273cc07a34817be3e88f7fa3c6a25734de6c6f07f5eaf87ee5 ]]; then
    echo 'Firmware differs from the validated JZ02_V10 set' >&2
    exit 1
fi
mksquashfs . "$d/radio.sqfs" -comp xz -b 256K -processors 4 -mkfs-time 1798394099 -noappend -no-progress -quiet -all-root -no-xattrs
unsquashfs -no-progress -quiet -d "$d/check" "$d/radio.sqfs"
diff -qr "$d/input" "$d/check"
install -m 644 "$d/radio.sqfs" "$out"
sha256sum "$out"
