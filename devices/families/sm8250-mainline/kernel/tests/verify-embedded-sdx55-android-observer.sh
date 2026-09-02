#!/usr/bin/env bash
set -euo pipefail
family_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
observer="$family_dir/tools/observe-embedded-sdx55-android.sh"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -x $observer ]] || fail "missing executable Android observer"

# These are literal source fragments, not local-shell expansions.
# shellcheck disable=SC2016
for required in \
  'vendor.mdm_helper' \
  'vendor.rmt_storage' \
  '/vendor/bin/ks' \
  '/vendor/bin/mdm_helper' \
  '/vendor/bin/rmt_storage' \
  '/vendor/lib64/libmdmimgload.so' \
  '/vendor/lib64/liboemnvbk_img_helper.so' \
  '/odm/etc/init/hw/init.at.target.rc' \
  '/sys/firmware/fdt' \
  '/sys/bus/mhi/devices' \
  '/sys/bus/esoc/devices' \
  '/proc/$pid/fd'; do
  grep -Fq "$required" "$observer" || fail "observer omits: $required"
done

for forbidden in \
  'adb reboot' \
  'adb root' \
  'adb remount' \
  'fastboot' \
  'reboot edl' \
  'dd if=' \
  'cat /dev/block' \
  'pull /dev/block' \
  'mdm1m9kefs1' \
  'mdm1m9kefs2' \
  'mdm1m9kefs3' \
  'modemst1' \
  'modemst2'; do
  if grep -Fq "$forbidden" "$observer"; then
    fail "observer contains forbidden operation or sensitive source: $forbidden"
  fi
done

# shellcheck disable=SC2016
grep -Fq 'adb -s "$serial" get-state' "$observer" ||
  fail "observer is not bound to one explicit ADB serial"
grep -Fq 'sha256sum' "$observer" || fail "observer does not hash pulled artifacts"
grep -Fq 'readelf -Ws' "$observer" || fail "observer does not extract dynamic symbols"
grep -Fq 'strings -a' "$observer" || fail "observer does not extract binary strings"

printf 'PASS: Android observer is bounded to non-sensitive modem-loader metadata\n'
