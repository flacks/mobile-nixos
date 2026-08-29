#!/usr/bin/env bash
set -euo pipefail

kernel_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
dts_patch="$kernel_dir/patches/0001-arm64-dts-qcom-add-OnePlus-8-support.patch"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -f "$dts_patch" ]] || fail "missing OnePlus 8 DTS patch"

fcc_count=$(grep -Fc 'constant-charge-current-max-microamp = <500000>;' "$dts_patch" || true)
[[ $fcc_count -eq 1 ]] ||
  fail "expected exactly one temporary 500 mA battery FCC declaration, found $fcc_count"

grep -Fq 'constant-charge-voltage-max-microvolt = <4400000>;' "$dts_patch" ||
  fail "conservative 4.400 V float target changed or disappeared"

if grep -Fq 'constant-charge-current-max-microamp = <1500000>;' "$dts_patch"; then
  fail "original 1.5 A FCC declaration remains"
fi

printf 'PASS: temporary OnePlus 8 PM8150B FCC candidate is 500 mA at unchanged 4.400 V\n'
