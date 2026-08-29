#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
patch_file="$kernel_dir/patches/0004-power-supply-qcom-smbx-add-pm8150b-smb5.patch"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -f $patch_file ]] || fail "missing SMB5 patch: $patch_file"

python3 - "$patch_file" <<'PY'
import pathlib
import sys

patch = pathlib.Path(sys.argv[1]).read_text()

for marker in (
    '#define CHGR_ADC_TERM_CFG',
    '#define TERM_BASED_ON_SAMPLE_CNT_BIT',
):
    if marker not in patch:
        raise SystemExit(f'FAIL: missing PM8150B ITERM marker: {marker}')

start = patch.index('+static const struct smb_init_register smb5_init_seq[] = {')
end = patch.index('+};', start)
smb5 = patch[start:end]
expected = '''+\t{ .addr = CHGR_ADC_TERM_CFG,
+\t  .mask = TERM_BASED_ON_SAMPLE_CNT_BIT,
+\t  .val = TERM_BASED_ON_SAMPLE_CNT_BIT },'''
if expected not in smb5:
    raise SystemExit('FAIL: SMB5 init does not select sample-count ADC termination')

smb2_start = patch.index('+static const struct smb_init_register smb2_init_seq[] = {')
smb2_end = patch.index(' };', smb2_start)
smb2 = patch[smb2_start:smb2_end]
if 'CHGR_ADC_TERM_CFG' in smb2:
    raise SystemExit('FAIL: PM8150B ITERM programming leaked into SMB2 init')

if patch.count('.addr = CHGR_ADC_TERM_CFG') != 1:
    raise SystemExit('FAIL: PM8150B ITERM mode must be programmed exactly once')
PY

printf 'PASS: PM8150B ADC termination requires sample-count qualification\n'
