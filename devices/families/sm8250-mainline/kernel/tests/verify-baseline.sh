#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
default_nix="$kernel_dir/default.nix"
config="$kernel_dir/config.aarch64"
patch_dir="$kernel_dir/patches"
expected_rev=ffc82ed665314ccf141abc4710830f3f424d98ea

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
require_literal() {
  local needle=$1 file=$2
  grep -Fq -- "$needle" "$file" || fail "$file does not contain: $needle"
}

require_literal 'version = "7.1.9";' "$default_nix"
require_literal "rev = \"$expected_rev\";" "$default_nix"
require_literal 'hash = "sha256-iwctF1cRcwV7+WUTw96F7S9FjvrbeNi5OmIwre3km+0=";' "$default_nix"
if grep -Eq 'Xo666|mainline-instantnoodle|408762bfe17332622560658f394f9cdbb1c9902e' "$default_nix"; then
  fail 'kernel source still pins the squashed Xo666 fork'
fi
require_literal 'owner = "gregkh";' "$default_nix"
require_literal 'repo = "linux";' "$default_nix"

mapfile -t declared_patches < <(sed -nE 's|^[[:space:]]*\./(patches/[0-9]{4}-[^[:space:]]+\.patch)[[:space:]]*$|\1|p' "$default_nix")
((${#declared_patches[@]} > 0)) || fail 'no ordered local patch list declared'
mapfile -t sorted_patches < <(printf '%s\n' "${declared_patches[@]}" | LC_ALL=C sort)
[[ "${declared_patches[*]}" == "${sorted_patches[*]}" ]] || fail 'local patches are not declared in numeric order'

for rel in "${declared_patches[@]}"; do
  [[ -f "$kernel_dir/$rel" ]] || fail "declared patch missing: $rel"
  git apply --numstat "$kernel_dir/$rel" >/dev/null 2>&1 ||
    fail "declared patch is malformed: $rel"
done
mapfile -t disk_patches < <(find "$patch_dir" -maxdepth 1 -type f -name '*.patch' -printf 'patches/%f\n' | LC_ALL=C sort)
[[ "${declared_patches[*]}" == "${disk_patches[*]}" ]] || fail 'patch directory and declared patch list differ'

if find "$patch_dir" -type f \( -name '*.rej' -o -name '*.orig' -o -name '*~' -o -name '.#*' -o -name '#*#' -o -name '*.swp' -o -name '*.tmp' \) -print -quit | grep -q .; then
  fail 'patch stack contains reject/editor/temp artifacts'
fi

combined=$(mktemp)
trap 'rm -f "$combined"' EXIT
cat "${declared_patches[@]/#/$kernel_dir/}" > "$combined"
require_literal 'sm8250-oneplus-instantnoodle.dtb' "$combined"
require_literal 'sm8250-oneplus-instantnoodle.dts' "$combined"
require_literal 'samsung,amb655uv01' "$combined"
require_literal 'panel-samsung-amb655uv01' "$combined"
require_literal 'samsung,s6sy761' "$combined"
require_literal 'nxp,tfa9874' "$combined"

smb5_patch="$patch_dir/0005-power-supply-qcom-smbx-add-pm8150b-smb5.patch"
[[ -f "$smb5_patch" ]] || fail 'explicit PM8150B SMB5 backport patch missing'
require_literal 'qcom,pm8150b-charger' "$smb5_patch"
require_literal 'int (*init)(struct power_supply *psy);' "$smb5_patch"
for rel in "${declared_patches[@]}"; do
  [[ $rel == 'patches/0005-power-supply-qcom-smbx-add-pm8150b-smb5.patch' ]] && continue
  if grep -Fq -- 'qcom_smbx' "$kernel_dir/$rel"; then
    fail "charger code escaped explicit SMB5 backport patch: $rel"
  fi
done

for required_config in \
  'CONFIG_PREEMPT_LAZY=y' \
  'CONFIG_SCSI_UFS_QCOM=m' \
  'CONFIG_PHY_QCOM_QMP_UFS=m' \
  'CONFIG_DRM_MSM=m' \
  'CONFIG_DRM_PANEL_SAMSUNG_AMB655UV01=m' \
  'CONFIG_TOUCHSCREEN_S6SY761=m' \
  'CONFIG_USB_CONFIGFS_F_FS=y' \
  'CONFIG_USB_CONFIGFS_RNDIS=y' \
  'CONFIG_ATH11K=m' \
  'CONFIG_BATTERY_BQ27XXX=y' \
  'CONFIG_CHARGER_QCOM_SMB2=m' \
  'CONFIG_TYPEC_QCOM_PMIC=m' \
  'CONFIG_POWER_RESET_QCOM_PON=m' \
  'CONFIG_SND_SOC_TFA9872=m' \
  'CONFIG_SUSPEND=y' \
  'CONFIG_PSTORE_RAM=y'; do
  require_literal "$required_config" "$config"
done

# Drop generic changes already upstream and keep deferred subsystems separate.
for forbidden in \
  'bq27xxx_battery_i2c_read' \
  'drivers/regulator/qcom-refgen-regulator.c' \
  'sound/soc/qcom/qdsp6/' \
  'sony,imx471' \
  'nxp,nxp-nci-i2c'; do
  if grep -Fq -- "$forbidden" "$combined"; then
    fail "patch stack carries forbidden upstream/deferred content: $forbidden"
  fi
done

printf 'PASS: Linux 7.1.9 instantnoodle baseline metadata and patch stack verified\n'
