#!/usr/bin/env bash
set -euo pipefail

kernel_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
patch="$kernel_dir/patches/0008-bus-mhi-host-support-embedded-sdx55-sahara.patch"
loader="$kernel_dir/../modem/mhi-sahara-readonly.c"
default_nix="$kernel_dir/default.nix"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -f "$patch" ]] || fail "missing scoped embedded-SDX55 SAHARA patch"
grep -Fq './patches/0008-bus-mhi-host-support-embedded-sdx55-sahara.patch' "$default_nix" ||
  fail "embedded-SDX55 patch is not in the SM8250 kernel patch list"

# Chimera and other soldered SM8250 SDX55 endpoints use the Qualcomm
# subsystem ID. They must not inherit the self-booting Foxconn profile.
grep -Fq '.name = "embedded-sdx55m"' "$patch" ||
  fail "missing embedded SDX55 profile"
grep -Fq '.fw = "qcom/sdx55m/sbl1.mbn"' "$patch" ||
  fail "embedded profile must BHI-load signed sbl1.mbn"
grep -Fq 'PCI_DEVICE_SUB(PCI_VENDOR_ID_QCOM, 0x0306, PCI_VENDOR_ID_QCOM, 0x010c)' "$patch" ||
  fail "patch does not scope behavior to 17cb:0306/17cb:010c"
grep -Fq '&mhi_embedded_sdx55_info' "$patch" ||
  fail "Qualcomm subsystem ID is not mapped to the embedded profile"

# SBL transport required for the host-loaded, flashless modem.
[[ $(grep -Fc 'MHI_CHANNEL_CONFIG_UL_SBL(2, "SAHARA"' "$patch" || true) -eq 1 ]] ||
  fail "expected exactly one SAHARA uplink channel 2"
[[ $(grep -Fc 'MHI_CHANNEL_CONFIG_DL_SBL(3, "SAHARA"' "$patch" || true) -eq 1 ]] ||
  fail "expected exactly one SAHARA downlink channel 3"
grep -Fq 'MHI_CHANNEL_CONFIG_DL(21, "IPCR", 8, 0)' "$patch" ||
  fail "IPCR downlink must use the current 7.1.9 channel API"
if grep -Fq 'MHI_CHANNEL_CONFIG_DL_AUTOQUEUE' "$patch"; then
  fail "obsolete pre-7.1 autoqueue helper is not supported"
fi
if grep -Fq '.auto_queue = true' "$patch"; then
  fail "obsolete pre-7.1 auto_queue field is not supported"
fi
[[ $(grep -Fc 'cancel_delayed_work_sync(&mhi_pdev->poll_work)' "$patch" || true) -ge 4 ]] ||
  fail "polling is not synchronously stopped before every MHI teardown path"
[[ $(grep -Fc 'schedule_delayed_work(&mhi_pdev->poll_work' "$patch" || true) -ge 4 ]] ||
  fail "polling is not restarted after every successful MHI bring-up path"

# The boot loader may read factory EFS block devices and send their contents
# to the modem, but must have no host-file persistence or runtime writeback.
[[ -f "$loader" ]] || fail "missing read-only SAHARA userspace loader"
for mapping in \
  '{ 16, "/dev/disk/by-partlabel/mdm1m9kefs1", false }' \
  '{ 17, "/dev/disk/by-partlabel/mdm1m9kefs2", false }' \
  '{ 20, "/dev/disk/by-partlabel/mdm1m9kefs3", false }'; do
  grep -Fq "$mapping" "$loader" || fail "missing direct read-only EFS mapping: $mapping"
done

grep -Fq 'open(path, O_RDONLY' "$loader" ||
  fail "loader does not open image sources read-only"
grep -Fq 'case SAHARA_HELLO_CMD:' "$loader" || fail "loader does not handle SAHARA HELLO"
grep -Fq 'packet_length != (uint32_t)received' "$loader" ||
  fail "SAHARA control packets must consume exactly one WWAN packet"
grep -Fq 'packet_length != 48' "$loader" ||
  fail "SAHARA HELLO fields are not protected by a 48-byte length check"
grep -Fq 'packet_length != 12' "$loader" ||
  fail "SAHARA DONE_RESP mode is not protected by a 12-byte length check"
grep -Fq 'SAHARA_MODE_IMAGE_TX_PENDING 0' "$loader" ||
  fail "SAHARA pending mode is not defined"
grep -Fq 'SAHARA_MODE_IMAGE_TX_COMPLETE 1' "$loader" ||
  fail "SAHARA complete mode is not defined"
grep -Fq '#define MHI_WWAN_MAX_MTU 0x8000u' "$loader" ||
  fail "loader does not cap writes to the MHI WWAN transport MTU"
grep -Fq 'uint8_t buffer[MHI_WWAN_MAX_MTU]' "$loader" ||
  fail "image transfer buffer exceeds the MHI WWAN transport MTU"
grep -Fq 'if (mode == SAHARA_MODE_IMAGE_TX_COMPLETE)' "$loader" ||
  fail "loader does not exit only on explicit image-transfer completion"
grep -Fq 'if (chdb_off >= mhi_cntrl->reg_len - (8 * MHI_DEV_WAKE_DB))' "$patch" ||
  fail "Mission-mode CHDB offset is not range checked"
grep -Fq 'if (erdb_off >= mhi_cntrl->reg_len - (8 * mhi_cntrl->total_ev_rings))' "$patch" ||
  fail "Mission-mode ERDB offset is not range checked"
grep -Fq 'mhi_cntrl->wake_db = base + chdb_off + (8 * MHI_DEV_WAKE_DB);' "$patch" ||
  fail "Mission-mode wake doorbell is not refreshed"

for forbidden in \
  'O_WRONLY' \
  'O_CREAT' \
  'O_TRUNC' \
  'kernel_write(' \
  'filp_open(' \
  'efs_dump_' \
  'SAHARA_MEMORY_READ_CMD'; do
  if grep -Fq "$forbidden" "$loader"; then
    fail "unsafe host persistence/writeback path present: $forbidden"
  fi
done

for forbidden in \
  'MHI_CHANNEL_CONFIG_UL(10, "EFS"' \
  'MHI_CHANNEL_CONFIG_DL(11, "EFS"'; do
  if grep -Fq "$forbidden" "$patch"; then
    fail "unsafe runtime EFS channel present: $forbidden"
  fi
done

# The patch must apply to the exact immutable Linux source selected by this
# Mobile NixOS kernel expression, not an unrelated local checkout.
if [[ -n ${LINUX_SRC:-} ]]; then
  [[ -f "$LINUX_SRC/Makefile" ]] || fail "LINUX_SRC is not a Linux source tree"
  git -C "$LINUX_SRC" apply --check "$patch" ||
    fail "patch does not apply to exact pinned Linux source"
fi

printf 'PASS: embedded SDX55 SAHARA boot path is scoped and has no EFS persistence/writeback\n'
