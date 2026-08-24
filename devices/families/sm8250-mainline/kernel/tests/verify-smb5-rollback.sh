#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
patch_file="$kernel_dir/patches/0005-power-supply-qcom-smbx-add-pm8150b-smb5.patch"

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
[[ -f "$patch_file" ]] || fail "missing SMB5 patch: $patch_file"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

awk '
  /^\+static void smb_restore_charge_state\(void \*data\)$/ { capture = 1 }
  capture {
    line = $0
    sub(/^\+/, "", line)
    print line
    if ($0 == "+}") exit
  }
' "$patch_file" > "$work/function.c"
grep -Fq 'static void smb_restore_charge_state(void *data)' "$work/function.c" ||
  fail 'could not extract rollback helper from patch'

{
  cat <<'EOF'
#include <stdio.h>
#include <stdlib.h>

#define SMB5 5
#define CHARGING_ENABLE_CMD 0x42
#define CHARGING_ENABLE_CMD_BIT 0x01
#define USBIN_CMD_IL 0x40
#define USBIN_SUSPEND_BIT 0x02

struct smb_chip {
  void *regmap;
  void *dev;
  int base;
  int gen;
  int initial_charge_enable;
  int initial_usb_suspend;
};

static int calls;
static int fail_call;
static unsigned int addresses[2];

static int regmap_update_bits(void *regmap, unsigned int address,
                              unsigned int mask, unsigned int value)
{
  (void)regmap;
  (void)mask;
  (void)value;
  if (calls < 2)
    addresses[calls] = address;
  calls++;
  return calls == fail_call ? -5 : 0;
}

#define dev_err(...) ((void)0)
EOF
  cat "$work/function.c"
  cat <<'EOF'

static void run_case(int injected_failure)
{
  struct smb_chip chip = {
    .base = 0x1000,
    .gen = SMB5,
    .initial_charge_enable = CHARGING_ENABLE_CMD_BIT,
    .initial_usb_suspend = 0,
  };

  calls = 0;
  fail_call = injected_failure;
  addresses[0] = addresses[1] = 0;
  smb_restore_charge_state(&chip);

  if (calls != 2) {
    fprintf(stderr, "rollback stopped after %d call(s) when call %d failed\n",
            calls, injected_failure);
    exit(1);
  }
  if (addresses[0] != 0x1000 + CHARGING_ENABLE_CMD ||
      addresses[1] != 0x1000 + USBIN_CMD_IL) {
    fprintf(stderr, "rollback register order mismatch: 0x%x 0x%x\n",
            addresses[0], addresses[1]);
    exit(1);
  }
}

int main(void)
{
  run_case(1);
  run_case(2);
  puts("PASS: both SMB5 rollback writes attempted under injected failures");
  return 0;
}
EOF
} > "$work/harness.c"

${CC:-cc} -std=c11 -Wall -Wextra -Werror "$work/harness.c" -o "$work/harness"
"$work/harness"
