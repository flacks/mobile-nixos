#!/usr/bin/env bash
set -euo pipefail

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)
kernel_default="$repo_root/families/sm8250-mainline/kernel/default.nix"
patch_file="$repo_root/families/sm8250-mainline/kernel/patches/0008-bus-mhi-host-restore-foxconn-sdx55-firmware.patch"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -f "$patch_file" ]] || fail "missing scoped Foxconn SDX55 host-firmware patch"

[[ $(grep -Fxc '      ./patches/0008-bus-mhi-host-restore-foxconn-sdx55-firmware.patch' "$kernel_default") -eq 1 ]] \
  || fail "kernel patch list must contain the SDX55 host-firmware patch exactly once"

[[ $(grep -Fxc $'+\t.fw = "qcom/sdx55m/sbl1.mbn",' "$patch_file") -eq 1 ]] \
  || fail "patch must add exactly one qcom/sdx55m/sbl1.mbn firmware assignment"

grep -Fq ' static const struct mhi_pci_dev_info mhi_foxconn_sdx55_info = {' "$patch_file" \
  || fail "firmware assignment must be scoped to mhi_foxconn_sdx55_info"

if grep -Eq '^\+.*(mhi_foxconn_t99w175_info|mhi_foxconn_dw5930e_info|mhi_qcom_sdx55_info)' "$patch_file"; then
  fail "patch modifies an unrelated SDX55 product profile"
fi

printf 'PASS: instantnoodle SDX55 host firmware is narrowly enabled\n'
