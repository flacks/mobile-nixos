#!/usr/bin/env bash
set -euo pipefail
kernel_dir=${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
patch_file="$kernel_dir/patches/0004-power-supply-qcom-smbx-add-pm8150b-smb5.patch"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
[[ -f "$patch_file" ]] || fail "missing SMB5 patch: $patch_file"
work=$(mktemp -d /tmp/qcom-smbx-threshold-test-XXXXXX)
trap 'rm -rf "$work"' EXIT
awk '
  /^\+static enum smb_charge_control_action$/ { capture = 1 }
  capture {
    line = $0
    sub(/^\+/, "", line)
    print line
    if ($0 == "+}") exit
  }
' "$patch_file" > "$work/function.c"
grep -Fq 'smb_charge_control_decide(' "$work/function.c" ||
  fail 'could not extract charge-control decision helper'
awk '
  /^\+smb_charge_control_next_inhibited\(/ {
    print "static bool"
    capture = 1
  }
  capture {
    line = $0
    sub(/^\+/, "", line)
    print line
    if ($0 == "+}") exit
  }
' "$patch_file" >> "$work/function.c"
grep -Fq 'smb_charge_control_next_inhibited(' "$work/function.c" ||
  fail 'could not extract charge-control ownership helper'
cat > "$work/test.c" <<'EOF'
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

enum smb_charge_control_action {
  SMB_CHARGE_CONTROL_KEEP,
  SMB_CHARGE_CONTROL_ENABLE,
  SMB_CHARGE_CONTROL_DISABLE,
};
EOF
cat "$work/function.c" >> "$work/test.c"
cat >> "$work/test.c" <<'EOF'
static void expect(const char *name, enum smb_charge_control_action got,
                   enum smb_charge_control_action want)
{
  if (got != want) {
    fprintf(stderr, "%s: got %d want %d\n", name, got, want);
    exit(1);
  }
}

static void expect_bool(const char *name, bool got, bool want)
{
  if (got != want) {
    fprintf(stderr, "%s: got %d want %d\n", name, got, want);
    exit(1);
  }
}

int main(void)
{
  expect("below start remains enabled",
         smb_charge_control_decide(74, 75, 80, false, true), SMB_CHARGE_CONTROL_KEEP);
  expect("at end disables",
         smb_charge_control_decide(80, 75, 80, false, true), SMB_CHARGE_CONTROL_DISABLE);
  expect("above end remains inhibited",
         smb_charge_control_decide(91, 75, 80, true, false), SMB_CHARGE_CONTROL_KEEP);
  expect("hysteresis retains inhibit",
         smb_charge_control_decide(77, 75, 80, true, false), SMB_CHARGE_CONTROL_KEEP);
  expect("hysteresis reasserts a lost inhibit",
         smb_charge_control_decide(77, 75, 80, true, true), SMB_CHARGE_CONTROL_DISABLE);
  expect("at start resumes",
         smb_charge_control_decide(75, 75, 80, true, false), SMB_CHARGE_CONTROL_ENABLE);
  expect("at start already enabled needs no write",
         smb_charge_control_decide(75, 75, 80, true, true), SMB_CHARGE_CONTROL_KEEP);
  expect("disabled threshold restores only its own inhibit",
         smb_charge_control_decide(90, 75, 100, true, false), SMB_CHARGE_CONTROL_ENABLE);
  expect("disabled threshold already enabled needs no write",
         smb_charge_control_decide(90, 75, 100, true, true), SMB_CHARGE_CONTROL_KEEP);
  expect("disabled threshold leaves unrelated state alone",
         smb_charge_control_decide(90, 75, 100, false, false), SMB_CHARGE_CONTROL_KEEP);
  expect_bool("accepted disable owns uncertain readback",
              smb_charge_control_next_inhibited(SMB_CHARGE_CONTROL_DISABLE,
                                                  false, true, false), true);
  expect_bool("failed disable does not invent ownership",
              smb_charge_control_next_inhibited(SMB_CHARGE_CONTROL_DISABLE,
                                                  false, false, false), false);
  expect_bool("uncertain enable retains ownership",
              smb_charge_control_next_inhibited(SMB_CHARGE_CONTROL_ENABLE,
                                                  true, true, false), true);
  expect_bool("verified enable releases ownership",
              smb_charge_control_next_inhibited(SMB_CHARGE_CONTROL_ENABLE,
                                                  true, true, true), false);
  puts("PASS: charge-control hysteresis and ownership state machines");
  return 0;
}
EOF
cc -std=c11 -Wall -Wextra -Werror "$work/test.c" -o "$work/test"
"$work/test"
for marker in \
  POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD \
  POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD \
  power_supply_register_extension \
  devm_power_supply_get_by_reference \
  device_link_add \
  DL_FLAG_AUTOPROBE_CONSUMER \
  smb_get_charging_enabled \
  power_supply_changed \
  smb_charge_control_apply \
  'msecs_to_jiffies(5000)' \
  device_property_read_u32 \
  'long_val < INT_MIN || long_val > INT_MAX' \
  CHARGING_ENABLE_CMD_BIT \
  power_supply_reg_notifier \
  qcom,fuel-gauge; do
  grep -Fq "$marker" "$patch_file" || fail "missing threshold integration marker: $marker"
done

grep -Eq '^\+.*qcom,charge-control-start-threshold = <75>;' "$patch_file" ||
  fail 'missing boot-time 75% restart threshold'
grep -Eq '^\+.*qcom,charge-control-end-threshold = <80>;' "$patch_file" ||
  fail 'missing boot-time 80% stop threshold'

if grep -Fq 'DL_FLAG_AUTOREMOVE_CONSUMER' "$patch_file"; then
  fail "invalid AUTOREMOVE_CONSUMER plus AUTOPROBE_CONSUMER link flags"
fi
threshold_lines=$(awk '/smb_charge_control_decide|smb_charge_control_apply|smb_charge_control_work/{capture=1} capture{print} /power_supply_register_extension/{exit}' "$patch_file")
if grep -Fq USBIN_SUSPEND_BIT <<<"$threshold_lines"; then
  fail 'threshold control must not suspend USB input'
fi
python3 - "$patch_file" <<'PY'
import pathlib
import sys

patch = pathlib.Path(sys.argv[1]).read_text()
start = patch.index("+static void smb_cleanup_charge_control(void *data)")
end = patch.index("+static int smb_init_charge_control", start)
cleanup = patch[start:end]
needles = [
    "power_supply_unreg_notifier",
    "power_supply_unregister_extension",
    "cancel_delayed_work_sync",
]
positions = [cleanup.index(needle) for needle in needles]
if positions != sorted(positions):
    raise SystemExit("FAIL: charge-control cleanup order is unsafe")
PY
printf 'PASS: standard battery threshold ABI uses charger-enable control, not USB suspend\n'
