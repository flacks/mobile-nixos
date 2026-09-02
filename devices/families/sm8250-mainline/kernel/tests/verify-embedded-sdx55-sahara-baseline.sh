#!/usr/bin/env bash
set -euo pipefail

kernel_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
patch="$kernel_dir/patches/0008-bus-mhi-host-support-embedded-sdx55-sahara.patch"
loader="$kernel_dir/../modem/mhi-sahara-readonly.c"
default_nix="$kernel_dir/default.nix"
guard_checker="$kernel_dir/tests/sdx55_poll_guard.py"
hello_mode_test="$kernel_dir/tests/mhi-sahara-hello-mode.c"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -f "$patch" ]] || fail "missing scoped embedded-SDX55 SAHARA patch"
[[ -f "$guard_checker" ]] || fail "missing reconstructed-source poll guard checker"
[[ -n ${LINUX_SRC:-} ]] || fail "LINUX_SRC must name the exact pinned Linux source"
[[ -f "$LINUX_SRC/Makefile" ]] || fail "LINUX_SRC is not a Linux source tree"
grep -Fq './patches/0008-bus-mhi-host-support-embedded-sdx55-sahara.patch' "$default_nix" ||
  fail "embedded-SDX55 patch is not in the SM8250 kernel patch list"

# Soldered SM8250 SDX55 endpoints use the Qualcomm subsystem ID. They must
# not inherit the self-booting Foxconn profile.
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
grep -Fq 'MHI_EVENT_CONFIG_SW_DATA(1, 256)' "$patch" ||
  fail "SAHARA event ring must use the unmoderated software-data profile"
if grep -Fq 'MHI_EVENT_CONFIG_DATA(1, 256)' "$patch"; then
  fail "SAHARA event ring must not retain generic interrupt moderation"
fi
grep -Fq 'MHI_CHANNEL_CONFIG_DL(21, "IPCR", 8, 0)' "$patch" ||
  fail "IPCR downlink must use the current 7.1.9 channel API"
if grep -Fq 'MHI_CHANNEL_CONFIG_DL_AUTOQUEUE' "$patch"; then
  fail "obsolete pre-7.1 autoqueue helper is not supported"
fi
if grep -Fq '.auto_queue = true' "$patch"; then
  fail "obsolete pre-7.1 auto_queue field is not supported"
fi
grep -Fq 'MHI_PCI_DEV_POLL_ENABLED' "$patch" ||
  fail "poll worker has no stop bit to prevent rearming during teardown"
grep -Fq 'static void mhi_pci_poll_stop(struct mhi_pci_device *mhi_pdev)' "$patch" ||
  fail "polling has no synchronous stop helper"
grep -Fq 'clear_bit(MHI_PCI_DEV_POLL_ENABLED, &mhi_pdev->status);' "$patch" ||
  fail "poll stop does not fence worker rearming"
grep -Fq 'mhi_pci_poll_stop(mhi_pdev);' "$patch" ||
  fail "polling is not stopped through the fenced helper"
grep -Fq 'static void mhi_pci_poll_start(struct mhi_pci_device *mhi_pdev)' "$patch" ||
  fail "polling has no restart helper"
grep -Fq 'if (test_bit(MHI_PCI_DEV_POLL_ENABLED, &mhi_pdev->status))' "$patch" ||
  fail "poll worker can rearm after teardown begins"

# Embedded-SDX55 shortcuts must never change generic MHI behavior.
grep -Fq 'bool embedded_sbl;' "$patch" ||
  fail "missing controller quirk for embedded SBL behavior"
grep -Fq '.embedded_sbl = true' "$patch" ||
  fail "embedded SBL quirk is not selected by the scoped PCI profile"
grep -q '^-static const struct mhi_pci_dev_info mhi_foxconn_sdx55_info' "$patch" ||
  fail "obsolete unreferenced Foxconn SDX55 profile is not removed"
if grep -q '^+static const struct mhi_pci_dev_info mhi_foxconn_sdx55_info' "$patch"; then
  fail "obsolete unreferenced Foxconn SDX55 profile is added"
fi
grep -Fq 'if (mhi_cntrl->embedded_sbl) {' "$patch" ||
  fail "embedded MMIO workarounds are not quirk scoped"
grep -Fq 'Fence embedded warm-reboot context clearing.' "$patch" ||
  fail "warm-reboot context clearing is not PM/MMIO fenced"
grep -Fq 'Skipping embedded context clear while registers are inaccessible' "$patch" ||
  fail "warm-reboot context clearing lacks register-access validation"
grep -Fq 'Fence polling diagnostics against PM/MMIO teardown.' "$patch" ||
  fail "poll diagnostic MMIO reads are not PM fenced"
tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT
hello_mode_test_bin="$tmpdir/mhi-sahara-hello-mode"
for source in \
  drivers/bus/mhi/host/boot.c \
  drivers/bus/mhi/host/internal.h \
  drivers/bus/mhi/host/main.c \
  drivers/bus/mhi/host/pci_generic.c \
  drivers/bus/mhi/host/pm.c \
  drivers/net/wwan/mhi_wwan_ctrl.c \
  include/linux/mhi.h; do
  mkdir -p "$tmpdir/$(dirname "$source")"
  cp "$LINUX_SRC/$source" "$tmpdir/$source"
done
git -C "$tmpdir" apply --unsafe-paths "$patch"
if ! python3 "$guard_checker" \
  "$tmpdir/drivers/bus/mhi/host/pci_generic.c"; then
  fail "event-ring poll is not inside validated PM read-side critical section"
fi
grep -Fq 'bhi_valid = !mhi_cntrl->read_reg(' "$patch" ||
  fail "poll diagnostics ignore the BHI register callback result"
grep -Fq 'mhi_cntrl->read_reg(' "$patch" ||
  fail "poll diagnostics bypass the PCI controller register callback"
grep -Fq 'mhi_cntrl->regs + MHISTATUS, &mhistatus)' "$patch" ||
  fail "poll MHISTATUS callback does not pass a computed register address"
grep -Fq 'mhi_cntrl->bhi + BHI_EXECENV, &bhi_ee)' "$patch" ||
  fail "poll BHI callback does not pass a computed register address"
if grep -q '^+.*mhi_read_reg(mhi_cntrl, mhi_cntrl->' "$patch"; then
  fail "PCI module calls unexported MHI-core mhi_read_reg helper"
fi
grep -Fq 'mhi_pci_poll_stop(mhi_pdev); /* freeze fence */' "$patch" ||
  fail "hibernation freeze does not synchronously stop event polling"
grep -Fq 'mhi_cntrl->embedded_sbl && current_ee == MHI_EE_SBL' "$patch" ||
  fail "SBL power-up capability is not gated by the embedded quirk"
if grep -Fq 'Embedded modem SBL does not process command-ring START requests.' "$patch" ||
  grep -q '^+.*mhi_chan->ch_state = MHI_CH_STATE_ENABLED' "$patch"; then
  fail "embedded SBL channels must use the normal command-ring START handshake"
fi
grep -Fq 'if (mhi_cntrl->embedded_sbl &&' "$patch" ||
  fail "embedded SBL state transitions are not quirk gated"
grep -Fq 'current_ee = mhi_get_exec_env(mhi_cntrl);' "$patch" ||
  fail "serialized SBL transition does not revalidate hardware EE"
grep -Fq 'current_ee != MHI_EE_SBL' "$patch" ||
  fail "stale SBL transitions are not discarded"

# Every transferable image must be declared by the canonical manifest. Firmware
# is confined beneath its configured directory and partition sources are bound
# to an exact read-only block device by label and kernel identity.
[[ -f "$loader" ]] || fail "missing read-only SAHARA userspace loader"
grep -Fq 'sahara-image-manifest-v1' "$loader" ||
  fail "loader does not require the canonical manifest header"
grep -Fq 'IMAGE_SOURCE_FIRMWARE' "$loader" ||
  fail "loader does not distinguish regular firmware sources"
grep -Fq 'IMAGE_SOURCE_BLOCK' "$loader" ||
  fail "loader does not distinguish exact block sources"
grep -Fq '"/dev/disk/by-partlabel"' "$loader" ||
  fail "partition sources do not use the stable by-partlabel namespace"
grep -Fq 'BLKGETSIZE64' "$loader" ||
  fail "partition source size is not checked exactly"
grep -Fq 'S_ISBLK(st.st_mode)' "$loader" ||
  fail "partition sources are not restricted to block devices"
grep -Fq 'major(device)' "$loader" ||
  fail "partition source major number is not derived from the opened device"
grep -Fq 'ops->partname_matches(st.st_rdev' "$loader" ||
  fail "partition source identity is not derived from the opened descriptor"
grep -Fq '"PARTNAME=%s"' "$loader" ||
  fail "partition source identity is not bound to the manifest label"
grep -Fq 'O_RDONLY | O_CLOEXEC' "$loader" ||
  fail "loader does not open image sources read-only"
grep -Fq 'command != SAHARA_HELLO_CMD' "$loader" || fail "loader does not require SAHARA HELLO first"
grep -Fq 'packet_length != (uint32_t)received' "$loader" ||
  fail "SAHARA control packets must consume exactly one WWAN packet"
grep -Fq 'packet_length != 48' "$loader" ||
  fail "SAHARA HELLO fields are not protected by a 48-byte length check"
grep -Fq 'packet_length != 12' "$loader" ||
  fail "SAHARA DONE_RESP mode is not protected by a 12-byte length check"
grep -Fq 'SAHARA_MODE_IMAGE_TX_PENDING  0u' "$loader" ||
  fail "SAHARA pending mode is not defined"
grep -Fq 'SAHARA_MODE_IMAGE_TX_COMPLETE 1u' "$loader" ||
  fail "SAHARA complete mode is not defined"
grep -Eq '^#define MHI_WWAN_MAX_MTU +0x8000u$' "$loader" ||
  fail "loader does not cap writes to the MHI WWAN transport MTU"
grep -Fq 'uint8_t buffer[MHI_WWAN_MAX_MTU]' "$loader" ||
  fail "image transfer buffer exceeds the MHI WWAN transport MTU"
grep -Pzq '(?s)if \(status == SAHARA_MODE_IMAGE_TX_COMPLETE\) \{\s*phase = COMPLETE;' "$loader" ||
  fail "loader does not exit only on explicit image-transfer completion"
if grep -Fq 'send_simple(modem_fd, SAHARA_RESET_CMD)' "$loader"; then
  fail "rejected or unsupported packets must not emit a generic reset"
fi
grep -Fq 'size_t chdb_span = 8 * (MHI_DEV_WAKE_DB + 1);' "$patch" ||
  fail "Mission-mode CHDB span omits the complete wake doorbell"
grep -Fq 'size_t erdb_span;' "$patch" ||
  fail "Mission-mode ERDB span is not explicit"
grep -Fq 'check_mul_overflow((size_t)mhi_cntrl->total_ev_rings,' "$patch" ||
  fail "Mission-mode ERDB span multiplication is not overflow checked"
grep -Fq 'if (!mhi_cntrl->embedded_sbl)' "$patch" ||
  fail "Mission-mode doorbell refresh is not restricted to embedded SBL"
grep -Fq 'Mission-mode MMIO registers are inaccessible' "$patch" ||
  fail "Mission-mode refresh does not validate locked PM state before MMIO"
grep -Fq 'new_state = mhi_tryset_pm_state(mhi_cntrl, MHI_PM_M0);' "$patch" ||
  fail "embedded SBL PM transition return is ignored"
grep -Fq 'new_state != MHI_PM_M0' "$patch" ||
  fail "embedded SBL PM transition failure is not handled"
grep -Fq 'chdb_span > mhi_cntrl->reg_len ||' "$patch" ||
  fail "Mission-mode CHDB range check can underflow"
grep -Fq 'chdb_off > mhi_cntrl->reg_len - chdb_span' "$patch" ||
  fail "Mission-mode CHDB range check does not permit exact fit"
grep -Fq 'erdb_span > mhi_cntrl->reg_len ||' "$patch" ||
  fail "Mission-mode ERDB range check can underflow"
grep -Fq 'erdb_off > mhi_cntrl->reg_len - erdb_span' "$patch" ||
  fail "Mission-mode ERDB range check does not permit exact fit"
grep -Fq 'Fence Mission-mode MMIO reads and doorbell publication.' "$patch" ||
  fail "Mission-mode MMIO refresh is not fenced by pm_lock"
grep -Fq 'write_lock_irqsave(&mhi_chan->lock, flags);' "$patch" ||
  fail "Mission-mode channel doorbell publication is not locked"
grep -Fq 'spin_lock_irqsave(&mhi_event->lock, flags);' "$patch" ||
  fail "Mission-mode event doorbell publication is not locked"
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
git -C "$LINUX_SRC" apply --check "$patch" ||
  fail "patch does not apply to exact pinned Linux source"

cc -std=gnu11 -Wall -Wextra -Werror "$hello_mode_test" -o "$hello_mode_test_bin" ||
  fail "failed to compile SAHARA HELLO mode regression"
"$hello_mode_test_bin" ||
  fail "SAHARA HELLO mode regression failed"

printf 'PASS: embedded SDX55 Sahara boot path uses manifest-bound read-only sources with no writeback\n'
