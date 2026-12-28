#!/usr/bin/env bash
# Cross-compile against an extracted Alpine aarch64/musl sysroot.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
S=$(realpath "${1:?usage: build-jz.sh ALPINE_SYSROOT LIBQMI_ARCHIVE NEW_OUTPUT_DIR}")
archive=$(realpath "${2:?supply the pinned libqmi distribution tarball}")
L=$(realpath -m "${3:?supply a new build directory}")
U="$S/usr"
test -f "$S/lib/ld-musl-aarch64.so.1"
test -f "$U/include/glib-2.0/glib.h"
test -f "$U/lib/libintl.so.8"
printf '%s  %s\n' ba4e7f208f9cce14408bc186c2d9b6d9d6354bc1e47b77f8a477432826b98052 "$archive" | sha256sum -c -
for cmd in meson ninja glib-genmarshal glib-mkenums pkg-config aarch64-linux-gnu-gcc; do
    command -v "$cmd" >/dev/null || { echo "missing: $cmd" >&2; exit 1; }
done
mkdir "$L"
cd "$L"
mkdir source
tar xzf "$archive" -C source
CC=aarch64-linux-gnu-gcc
q="$L/source/libqmi-1cad48593c8335b9b18992f97bf5320b110a112a"
mkdir -p "$L"/{pc,link}
for f in "$U"/lib/pkgconfig/{glib-2.0,gio-2.0,gio-unix-2.0,gobject-2.0,gmodule-no-export-2.0}.pc;do
  sed '/^Requires.private:/d' "$f" >"pc/${f##*/}"
done
ln -sf "$U/lib/libintl.so.8" link/libintl.so
cat > target.ini <<EOF
[binaries]
c = '$CC'
ar = 'aarch64-linux-gnu-gcc-ar'
strip = 'aarch64-linux-gnu-strip'
pkg-config = '$(command -v pkg-config)'
glib-mkenums = '$(command -v glib-mkenums)'
glib-genmarshal = '$(command -v glib-genmarshal)'
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'cortex-a53'
endian = 'little'
[properties]
needs_exe_wrapper = true
sys_root = '$S'
pkg_config_libdir = '$L/pc'
[built-in options]
c_args = ['-nostdinc','-isystem','$U/include','-isystem','$("$CC" -print-file-name=include)','-mno-outline-atomics','-ffunction-sections','-fdata-sections','-fstack-protector-strong','-Os','-flto']
c_link_args = ['-L$L/link','-L$U/lib','-Wl,-rpath-link,$U/lib:$S/lib']
EOF
cp "$repo/jz/collection.json" "$q/data/qmi-collection-minimal.json"
meson setup qbuild "$q" --prefix=/usr --cross-file=target.ini --default-library=static --buildtype=minsize \
  -Dcollection=minimal -Dfirmware_update=false -Ddeprecated=false -Dmbim_qmux=false -Dmm_runtime_check=false \
  -Dqrtr=false -Drmnet=false -Dudev=false -Dintrospection=false -Dman=false -Dbash_completion=false
ninja -C qbuild -j"${JOBS:-4}" src/libqmi-glib/libqmi-glib.a


cd "$repo/jz"
Q="$L/source/libqmi-1cad48593c8335b9b18992f97bf5320b110a112a/src/libqmi-glib"
G="$L/qbuild/src/libqmi-glib"
opts=()
if [ "${TEST_BUILD:-0}" = 1 ]; then opts=(-DJZ_TEST); fi
"$CC" "${opts[@]}" -std=gnu11 -Os -flto -fPIE -fstack-protector-strong -Wall -Wextra -Werror \
 -Wformat=2 -Wno-unused-parameter -mno-outline-atomics -ffunction-sections -fdata-sections \
 -nostdinc -isystem "$U/include" -isystem "$("$CC" -print-file-name=include)" \
 -DQMI_DISABLE_DEPRECATED -isystem "$Q" -isystem "$G" -isystem "$G/generated" -isystem "$U/include/glib-2.0" -isystem "$U/lib/glib-2.0/include" \
 -isystem "$U/include/gio-unix-2.0" \
 -nostdlib -pie -Wl,-z,max-page-size=4096,--dynamic-linker=/lib/ld-musl-aarch64.so.1,-z,relro,-z,now,--gc-sections \
 "$U/lib/Scrt1.o" "$U/lib/crti.o" jz-qmid.c -L"$U/lib" \
 -Wl,-rpath-link,"$U/lib:$S/lib" "$G/libqmi-glib.a" -lgio-2.0 -lgobject-2.0 -lglib-2.0 -L"$L/link" -lintl -lc -lgcc \
 "$U/lib/crtn.o" -o "$L/jz-qmid"
out="$L/jz"
if [ "${TEST_BUILD:-0}" = 1 ]; then out="$L/jz-test"; fi
aarch64-linux-gnu-strip -o "$out" "$L/jz-qmid"
aarch64-linux-gnu-readelf -d "$out" | grep NEEDED
wc -c "$out"
sha256sum "$out"
