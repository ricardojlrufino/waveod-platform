#!/bin/sh
# Source of the test kernel in ../../../.local/kernel: kernel.org 6.18.55 + devmfc's S4 patches (branch meson64-6.14).
# Left out: the S4 display series (0004-0015, does not apply on 6.18: this kernel has no HDMI picture), SC2's clock
# meter (0028) and a Broadcom ID (0031).
set -e
K=$(cd "$(dirname "$0")/../../../.local/kernel" && pwd)
cd "$K/linux-6.18.55"
git checkout -q . && git clean -qfd
for p in ../patches/*.patch; do
    case ${p##*/} in 000[4-9]-*|001[0-5]-*|0028-*|0031-*) continue ;; esac
    git apply --whitespace=nowarn "$p" 2>/dev/null || git apply --whitespace=nowarn -C1 "$p"
done
