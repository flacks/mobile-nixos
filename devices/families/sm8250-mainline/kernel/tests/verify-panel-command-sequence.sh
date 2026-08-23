#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
default_nix="$kernel_dir/default.nix"
patch="$kernel_dir/patches/0004-drm-panel-update-AMB655UV01-command-sequence.patch"
expected_sha=7194c21c1cde1c342173fe3e5672f447bba885ec2a46b062e5b938dacd620e9c

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -f "$patch" ]] || fail "physically accepted panel patch is missing: $patch"
actual_sha=$(sha256sum "$patch" | cut -d' ' -f1)
[[ "$actual_sha" == "$expected_sha" ]] ||
  fail "panel patch identity mismatch: expected $expected_sha, got $actual_sha"

grep -Fq -- './patches/0004-drm-panel-update-AMB655UV01-command-sequence.patch' "$default_nix" ||
  fail 'kernel package does not declare the physically accepted panel patch'

for marker in \
  $'+\tmipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x8b, 0x00);' \
  $'+\tmipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x81, 0x31, 0x02);' \
  $'+\tmipi_dsi_dcs_write_seq_multi(&dsi_ctx, MIPI_DCS_ENTER_NORMAL_MODE);' \
  $'+\tmipi_dsi_msleep(&dsi_ctx, 150);' \
  $'+\t\t.brightness = 400,' \
  $'+\t\t.max_brightness = 1023,'; do
  grep -Fq -- "$marker" "$patch" || fail "accepted panel marker absent: $marker"
done

printf 'PASS: reviewed AMB655UV01 command patch identity and declaration verified\n'
