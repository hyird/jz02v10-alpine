#!/bin/bash
set -eu
if [[ "$1" != inner ]]; then
 exec unshare --user --map-users=0:0:65536 --map-groups=0:0:65536 --mount --pid --fork --mount-proc bash "$0" inner "$@"
fi
shift
mount -t binfmt_misc none /proc/sys/fs/binfmt_misc
[[ ! -e /proc/sys/fs/binfmt_misc/WSLInterop && ! -e /proc/sys/fs/binfmt_misc/jz02arm ]]
printf '%s\n' ':jz02arm:M::\x7fELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\xb7\x00:\xff\xff\xff\xff\xff\xff\xff\x00\xff\xff\xff\xff\xff\xff\xff\xff\xfe\xff\xff\xff:'"$T"'/usr/bin/qemu-aarch64-static:F' >/proc/sys/fs/binfmt_misc/register
# Package checks use these devices only inside this private mount namespace.
if [[ "$1" == chroot ]]; then
    test -d "$R/dev" && test ! -L "$R/dev"
    mount -t tmpfs -o size=64k,nosuid,noexec tmpfs "$R/dev"
    for node in null urandom; do
        touch "$R/dev/$node"
        mount --bind "/dev/$node" "$R/dev/$node"
    done
fi
chroot "$R" /bin/sh -c 'echo "Alpine $(cat /etc/alpine-release) / $(uname -m)"; true'
exec "$@"
