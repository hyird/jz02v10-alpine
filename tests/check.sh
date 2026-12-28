#!/usr/bin/env bash
# Quick host-side checks. No board, network or root required.
set -euo pipefail
cd "$(dirname "$0")/.."
for s in build.sh scripts/*.sh tests/check.sh; do bash -n "$s"; done
for s in overlay/etc/init.d/* tests/dmesg-audit.sh tests/radio-verify.sh; do sh -n "$s"; done

source scripts/sources.sh
for sha in "$KERNEL_SHA256" "$MINI_SHA256" "$LIBQMI_SHA256"; do
    [[ $sha =~ ^[0-9a-f]{64}$ ]] || { echo "Invalid SHA-256 in scripts/sources.sh" >&2; exit 1; }
done

python3 -E tests/check-config.py "$KERNEL_VERSION" "$ALPINE_BRANCH"
python3 -EB tests/check-factory.py
(cd partitions && sha256sum --quiet -c SHA256SUMS)
(cd board && sha256sum --quiet -c SHA256SUMS)
python3 scripts/firmware.py check
cc -O2 -Wall -Werror -fsyntax-only tests/venus-proof.c
if [[ -n "${1:-}" ]]; then
    for f in kernel/patches/*.patch; do
        patch -d "$1" -p1 --dry-run --batch --fuzz=0 < "$f"
    done
fi
