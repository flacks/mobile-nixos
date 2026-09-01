#!/usr/bin/env bash
set -euo pipefail

kernel_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
patch_dir="$kernel_dir/patches"
followup="$patch_dir/0009-bus-mhi-sahara-add-chimera-policy.patch"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -n ${LINUX_SRC:-} && -f $LINUX_SRC/Makefile ]] ||
  fail "LINUX_SRC must name the exact pinned Linux source"

tmpdir=$(mktemp -d)
trap 'chmod -R u+w "$tmpdir" 2>/dev/null || true; rm -rf "$tmpdir"' EXIT
mkdir -p \
  "$tmpdir/Documentation" \
  "$tmpdir/drivers/accel" \
  "$tmpdir/drivers/bus" \
  "$tmpdir/drivers/net" \
  "$tmpdir/include/linux"
cp -a "$LINUX_SRC/Documentation/mhi" "$tmpdir/Documentation/"
cp -a "$LINUX_SRC/Documentation/ABI" "$tmpdir/Documentation/"
cp -a "$LINUX_SRC/drivers/accel/qaic" "$tmpdir/drivers/accel/"
cp -a "$LINUX_SRC/drivers/bus/mhi" "$tmpdir/drivers/bus/"
cp -a "$LINUX_SRC/drivers/net/wwan" "$tmpdir/drivers/net/"
cp -a "$LINUX_SRC/include/linux/mhi.h" "$tmpdir/include/linux/"
chmod -R u+w "$tmpdir"

for patch in "$patch_dir"/0008-0?-upstream-mhi-*.patch; do
  git -C "$tmpdir" apply "$patch"
done
git -C "$tmpdir" apply "$patch_dir/0008-bus-mhi-host-support-embedded-sdx55-sahara.patch"
if [[ -f $followup ]]; then
  git -C "$tmpdir" apply "$followup"
fi

sahara="$tmpdir/drivers/bus/mhi/host/clients/sahara/sahara.c"
pci="$tmpdir/drivers/bus/mhi/host/pci_generic.c"
main="$tmpdir/drivers/bus/mhi/host/main.c"
internal="$tmpdir/drivers/bus/mhi/host/internal.h"
ctrl="$tmpdir/drivers/net/wwan/mhi_wwan_ctrl.c"
header="$tmpdir/include/linux/mhi.h"

for required in \
  'bool allow_unknown_id_fallback;' \
  'bool allow_memory_dump;' \
  'bool allow_command_mode;' \
  'bool force_image_tx;'; do
  grep -Fq "$required" "$header" || fail "missing Sahara policy field: $required"
done

for mapping in \
  '[23] = "qcom/sdx55m/aop.mbn"' \
  '[25] = "qcom/sdx55m/tz.mbn"' \
  '[33] = "qcom/sdx55m/hyp.mbn"' \
  '[34] = "qcom/sdx55m/mdmddr.mbn"' \
  '[36] = "qcom/sdx55m/multi_image_qti.mbn"' \
  '[37] = "qcom/sdx55m/multi_image.mbn"' \
  '[40] = "qcom/sdx55m/apdp.mbn"' \
  '[41] = "qcom/sdx55m/devcfg.mbn"' \
  '[42] = "qcom/sdx55m/sec.elf"'; do
  grep -Fq "$mapping" "$pci" || fail "missing Chimera Mission mapping: $mapping"
done

if grep -Eq '\[(16|17|20)\].*sdx55m' "$pci"; then
  fail "Chimera Sahara table contains an EFS image ID"
fi
for required in \
  '.allow_unknown_id_fallback = false' \
  '.allow_memory_dump = false' \
  '.allow_command_mode = false' \
  '.force_image_tx = true' \
  '.sahara_fw = &chimera_sdx55_sahara_fw'; do
  grep -Fq "$required" "$pci" || fail "missing Chimera Sahara policy: $required"
done

if grep -Fq '{ .chan = "SAHARA", .driver_data = WWAN_PORT_FIREHOSE }' "$ctrl"; then
  fail "mhi_wwan_ctrl still competes with the kernel Sahara client"
fi
if grep -Eq 'poll_events|MHI_PCI_DEV_POLL_ENABLED|mhi_pci_poll_(start|stop|worker)|mhi_poll_event_rings' \
  "$pci" "$main" "$internal"; then
  fail "obsolete event-ring polling remains after GIC MBI proof"
fi

grep -Fq 'if (!context->allow_unknown_id_fallback)' "$sahara" ||
  fail "numeric firmware fallback is not policy gated"
grep -Pzq 'if \(!context->allow_unknown_id_fallback\) \{[^}]*return -EACCES;\s*\}' "$sahara" ||
  fail "prohibited or unknown image IDs are not refused without RESET"
grep -Pzq 'ret = sahara_find_image\(context, image_id\);\s*if \(ret\) \{\s*if \(!context->force_image_tx \|\| ret == -ENOENT\)\s*sahara_send_reset\(context\);\s*return;\s*\}' "$sahara" ||
  fail "Chimera RESET is not restricted to a missing approved Mission file"
read_data_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_read_data\(.*?\n}\n)/s' "$sahara")
[[ -n $read_data_fn ]] || fail "could not extract sahara_read_data"
read_data_resets=$(perl -0777 -ne '$n = () = /sahara_send_reset\(context\)/g; print $n' <<<"$read_data_fn")
range_guards=$(perl -0777 -ne '$n = () = /if \(!context->force_image_tx\)\s*sahara_send_reset\(context\)/g; print $n' <<<"$read_data_fn")
[[ $read_data_resets == 4 && $range_guards == 3 ]] ||
  fail "malformed or range READ_DATA paths can emit RESET for Chimera"
grep -Fq 'if (context->force_image_tx)' "$sahara" ||
  fail "HELLO mode is not forced to image transfer for Chimera"
hello_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_hello\(.*?\n}\n)/s' "$sahara")
[[ -n $hello_fn ]] || fail "could not extract sahara_hello"
if grep -Fq 'sahara_send_reset(context)' <<<"$hello_fn"; then
  fail "debug or unsupported HELLO modes do not fail output-free"
fi
grep -Pzq 'case SAHARA_MEM_DEBUG64_CMD:\s*if \(context->allow_memory_dump\)\s*sahara_memory_debug64\(context\);\s*break;' "$sahara" ||
  fail "disabled memory-dump commands do not fail output-free"
grep -Pzq 'case SAHARA_CMD_READY_CMD:\s*if \(context->allow_command_mode\)\s*sahara_command_ready\(context\);\s*break;' "$sahara" ||
  fail "disabled command mode does not fail output-free"
grep -Pzq 'static void sahara_mhi_remove\([^}]*mhi_unprepare_from_transfer\(mhi_dev\);\s*cancel_work_sync\(&context->fw_work\);\s*cancel_work_sync\(&context->dump_work\);\s*cancel_work_sync\(&context->read_data_work\);\s*cancel_work_sync\(&context->cmd_work\);' "$sahara" ||
  fail "Sahara remove does not quiesce MHI transfers before synchronously cancelling every queued worker"

printf 'PASS: embedded SDX55 uses the upstream kernel Sahara client with strict no-EFS policy\n'
