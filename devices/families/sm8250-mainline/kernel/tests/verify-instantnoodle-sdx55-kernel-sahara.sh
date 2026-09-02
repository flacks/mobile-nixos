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
  'bool force_image_tx;' \
  'u32 unavailable_image_reset_id;' \
  'u32 unavailable_image_reset_offset;' \
  'u32 unavailable_image_reset_length;'; do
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
  '.unavailable_image_reset_id = 16' \
  '.unavailable_image_reset_offset = 0' \
  '.unavailable_image_reset_length = 40' \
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
grep -Pzq 'ret = sahara_find_image\(context, image_id\);\s*if \(ret\) \{\s*if \(!context->force_image_tx\)\s*sahara_send_reset\(context\);\s*else\s*sahara_report_unavailable_image\(context,\s*image_id,\s*data_offset,\s*data_len,\s*ret\);\s*return;\s*\}' "$sahara" ||
  fail "Chimera unavailable-image handling is not isolated from generic RESET behavior"
grep -Pzq 'if \(ret != -EACCES \|\|\s*image_id != context->unavailable_image_reset_id \|\|\s*data_offset != context->unavailable_image_reset_offset \|\|\s*data_len != context->unavailable_image_reset_length\)\s*return;' "$sahara" ||
  fail "Chimera RESET is not restricted to exact ID 16 offset 0 length 40 refusal"
grep -Pzq 'mutex_lock\(&state->lock\);\s*if \(state->sent\)\s*goto out_unlock;\s*state->sent = true;\s*ret = sahara_send_reset\(context\);[^}]*chimera_sahara_reset_attempt[^}]*out_unlock:\s*mutex_unlock\(&state->lock\);' "$sahara" ||
  fail "unavailable-image RESET is not controller-scoped, single-shot, and recorded"
grep -Pzq 'return devres_get\(dev, state, sahara_unavailable_reset_match, NULL\);' "$sahara" ||
  fail "single-shot RESET state is not atomically retained by the MHI controller"
grep -Pzq 'static void sahara_report_unavailable_image\([^}]*\{\s*struct device \*dev = &context->mhi_dev->mhi_cntrl->mhi_dev->dev;' "$sahara" ||
  fail "single-shot RESET state is not owned by the MHI controller device"
grep -Pzq 'static int sahara_unavailable_reset_match\([^}]*\{\s*return 1;\s*\}' "$sahara" ||
  fail "controller RESET state resources do not match for atomic reuse"
grep -Pzq 'struct sahara_unavailable_reset_state \{\s*struct mutex lock;\s*bool sent;\s*bool event_logged;\s*\};' "$sahara" ||
  fail "controller RESET state does not bound first-event observability"
grep -Pzq 'context->ctrl_tx->cmd = cpu_to_le32\(SAHARA_RESET_CMD\);\s*context->ctrl_tx->length = cpu_to_le32\(SAHARA_RESET_LENGTH\);\s*ret = mhi_queue_buf\([^;]*context->ctrl_tx,\s*SAHARA_RESET_LENGTH, MHI_EOT\);' "$sahara" ||
  fail "unavailable-image response does not reuse the standard eight-byte Sahara RESET encoder"
reset_fn=$(perl -0777 -ne 'print $1 if /(static int sahara_send_reset\(.*?\n}\n)/s' "$sahara")
[[ -n $reset_fn ]] || fail "could not extract Sahara RESET encoder"
grep -Pzq '(?s)spin_lock_irqsave\(&context->image_state_lock, flags\);.*?context->read_data_offset = 0;.*?context->read_data_length = 0;.*?context->request_failed = true;.*?spin_unlock_irqrestore' <<<"$reset_fn" ||
  fail "RESET does not serialize transfer-state invalidation"
[[ $(grep -Fc 'state->sent = false;' "$sahara") == 1 &&
   $(grep -Fc 'state->sent = true;' "$sahara") == 1 ]] ||
  fail "single-shot RESET state has an unexpected re-arm or extra consume path"
if grep -Eq 'devres_release\([^;]*sahara_unavailable_reset' "$sahara"; then
  fail "controller RESET devres can be released and rearmed before controller teardown"
fi
[[ $(grep -Ec 'context->rx_size[[:space:]]*=[^=]' "$sahara") == 1 ]] ||
  fail "rx_size can be overwritten outside the MHI downlink completion"
grep -Fq 'context->rx_size = mhi_result->bytes_xferd;' "$sahara" ||
  fail "MHI downlink completion does not own rx_size"
read_data_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_read_data\(.*?\n}\n)/s' "$sahara")
[[ -n $read_data_fn ]] || fail "could not extract sahara_read_data"
grep -Pzq 'if \(context->rx_size != SAHARA_READ_DATA_LENGTH\) \{[^}]*return;\s*\}\s*dev_dbg' <<<"$read_data_fn" ||
  fail "READ_DATA tuple fields can be read before exact MHI completion-length validation"
grep -Pzq 'data_len = le32_to_cpu\(context->rx->read_data.length\);\s*if \(!data_len\) \{[^}]*return;\s*\}' <<<"$read_data_fn" ||
  fail "zero-length READ_DATA can authorize protocol output"
read_data_resets=$(perl -0777 -ne '$n = () = /sahara_send_reset\(context\)/g; print $n' <<<"$read_data_fn")
generic_reset_guards=$(perl -0777 -ne '$n = () = /if \(!context->force_image_tx\)\s*sahara_send_reset\(context\)/g; print $n' <<<"$read_data_fn")
[[ $read_data_resets == 4 && $generic_reset_guards == 4 ]] ||
  fail "generic missing-image or malformed READ_DATA paths can emit RESET for Chimera"
grep -Fq 'if (context->force_image_tx)' "$sahara" ||
  fail "HELLO mode is not forced to image transfer for Chimera"
hello_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_hello\(.*?\n}\n)/s' "$sahara")
[[ -n $hello_fn ]] || fail "could not extract sahara_hello"
grep -Pzq 'if \(context->rx_size != SAHARA_HELLO_LENGTH\) \{[^}]*return;\s*\}\s*dev_dbg' <<<"$hello_fn" ||
  fail "HELLO fields can be read before exact MHI completion-length validation"
grep -Pzq 'if \(requested_mode == SAHARA_MODE_COMMAND &&\s*!context->allow_command_mode && !context->force_image_tx\) \{[^}]*return;\s*\}' <<<"$hello_fn" ||
  fail "generic disabled command-mode HELLO is not rejected output-free"
grep -Pzq '(?s)if \(context->force_image_tx\).*?hello_resp.mode = cpu_to_le32\(SAHARA_MODE_IMAGE_TX_PENDING\)' <<<"$hello_fn" ||
  fail "forced image-transfer policy cannot convert a known command-mode HELLO"
if grep -Fq 'sahara_send_reset(context)' <<<"$hello_fn"; then
  fail "debug or unsupported HELLO modes do not fail output-free"
fi
end_image_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_end_of_image\(.*?\n}\n)/s' "$sahara")
[[ -n $end_image_fn ]] || fail "could not extract sahara_end_of_image"
grep -Pzq 'if \(context->rx_size != SAHARA_END_OF_IMAGE_LENGTH\) \{[^}]*return;\s*\}\s*dev_dbg' <<<"$end_image_fn" ||
  fail "END_OF_IMAGE fields can be read before exact MHI completion-length validation"
grep -Pzq '(?s)if \(context->force_image_tx &&\s*\(.*?context->active_image_id == SAHARA_IMAGE_ID_NONE.*?context->request_bytes_queued == 0.*?context->request_failed.*?image != context->active_image_id\)' <<<"$end_image_fn" ||
  fail "Chimera can authorize EOI without queued bytes for the exact active approved image"
if grep -Fq 'image_data_sent' "$sahara"; then
  fail "racy image_data_sent authorization remains"
fi
grep -Eq 'struct sahara_packet[[:space:]]+\*ctrl_tx;' "$sahara" ||
  fail "control and READ_DATA transfers do not have separate buffers"
if grep -Fq 'context->tx[0]' "$sahara"; then
  fail "control transfer still aliases the first READ_DATA buffer"
fi
if grep -Fq 'sahara_send_reset(context)' <<<"$end_image_fn"; then
  fail "EOI validation can emit RESET"
fi
for required in \
  'spinlock_t[[:space:]]+image_state_lock;' \
  'u32[[:space:]]+tx_inflight;' \
  'u64[[:space:]]+request_bytes_queued;' \
  'bool[[:space:]]+request_failed;' \
  'bool[[:space:]]+eoi_pending;' \
  'struct work_struct[[:space:]]+eoi_work;'; do
  grep -Eq "$required" "$sahara" || fail "missing serialized image-transfer state: $required"
done
read_helper_fn=$(perl -0777 -ne 'print $1 if /(static int read_data_helper\(.*?\n}\n)/s' "$sahara")
[[ -n $read_helper_fn ]] || fail "could not extract read_data_helper"
[[ $(grep -Fc 'context->tx_inflight++;' <<<"$read_helper_fn") == 1 &&
   $(grep -Fc 'context->request_bytes_queued += pkt_data_len;' <<<"$read_helper_fn") == 1 ]] ||
  fail "TX ownership accounting has duplicate or missing transitions"
perl -0777 -e '
  $s = <>;
  $l = index($s, "spin_lock_irqsave(&context->image_state_lock, flags);");
  $u1 = index($s, "spin_unlock_irqrestore(&context->image_state_lock, flags);", $l);
  $u2 = index($s, "spin_unlock_irqrestore(&context->image_state_lock, flags);", $u1 + 1);
  $i = index($s, "context->tx_inflight++;");
  $b = index($s, "context->request_bytes_queued += pkt_data_len;");
  $q = index($s, "ret = mhi_queue_buf");
  exit !($l >= 0 && $l < $u1 && $u1 < $i && $i < $b && $b < $u2 && $u2 < $q);
' <<<"$read_helper_fn" || fail "TX ownership is not recorded inside the normal pre-doorbell critical section"
grep -Pzq '(?s)if \(ret\) \{.*?spin_lock_irqsave\(&context->image_state_lock, flags\);.*?context->tx_inflight--;.*?context->request_bytes_queued -= pkt_data_len;.*?context->request_failed = true;.*?finish_eoi = context->eoi_pending && !context->tx_inflight;.*?spin_unlock_irqrestore.*?if \(finish_eoi\)\s*schedule_work\(&context->eoi_work\);' <<<"$read_helper_fn" ||
  fail "MHI queue failure does not roll back ownership and retire pending EOI"
eoi_work_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_eoi_processing\(.*?\n}\n)/s' "$sahara")
[[ -n $eoi_work_fn ]] || fail "could not extract deferred EOI worker"
if grep -Fq 'context->eoi_pending = false;' <<<"$eoi_work_fn"; then
  fail "deferred EOI exposes a READ_DATA admission window before firmware release"
fi
[[ $(grep -Fc 'context->eoi_pending = false;' "$sahara") == 1 ]] ||
  fail "EOI pending state can clear outside image release"
grep -Pzq 'if \(context->tx_inflight \|\| context->read_data_length\)\s*goto out_unlock;' <<<"$eoi_work_fn" ||
  fail "EOI worker can release firmware while TX remains owned"
grep -Pzq 'sahara_release_image\(context\);[^}]*if \(!status && !failed\)\s*sahara_send_done\(context\);' <<<"$eoi_work_fn" ||
  fail "deferred EOI does not own release and conditional DONE"
grep -Pzq '(?s)static void sahara_release_image\(.*?spin_lock_irqsave.*?context->eoi_pending = true;.*?spin_unlock_irqrestore.*?context->active_image_id = SAHARA_IMAGE_ID_NONE;.*?release_firmware\(firmware\);.*?spin_lock_irqsave.*?context->request_bytes_queued = 0;.*?context->request_failed = false;.*?context->eoi_pending = false;.*?spin_unlock_irqrestore' "$sahara" ||
  fail "image release does not hold READ_DATA admission closed across firmware release"
grep -Pzq '(?s)static void sahara_mhi_ul_xfer_cb\(.*?context->tx_inflight--;.*?context->eoi_pending.*?schedule_work\(&context->eoi_work\);' "$sahara" ||
  fail "UL completion cannot retire deferred EOI ownership"
grep -Pzq '(?s)static bool sahara_is_data_tx\(.*?context->tx\[i\] == buf_addr.*?return true;.*?return false;' "$sahara" ||
  fail "UL callback lacks data-buffer ownership identification"
grep -Pzq '(?s)static void sahara_mhi_ul_xfer_cb\(.*?if \(!sahara_is_data_tx\(context, mhi_result->buf_addr\)\)\s*return;.*?spin_lock_irqsave' "$sahara" ||
  fail "non-data UL completion can consume READ_DATA ownership"
grep -Pzq 'case SAHARA_MEM_DEBUG64_CMD:\s*if \(context->allow_memory_dump\)\s*sahara_memory_debug64\(context\);\s*break;' "$sahara" ||
  fail "disabled memory-dump commands do not fail output-free"
grep -Pzq 'case SAHARA_CMD_READY_CMD:\s*if \(context->allow_command_mode\)\s*sahara_command_ready\(context\);\s*break;' "$sahara" ||
  fail "disabled command mode does not fail output-free"
processing_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_processing\(.*?\n}\n)/s' "$sahara")
[[ -n $processing_fn ]] || fail "could not extract sahara_processing"
if grep -Fq 'sahara_send_reset(context)' <<<"$processing_fn"; then
  fail "command dispatcher can emit unconditional RESET"
fi
grep -Pzq 'sahara_log_unavailable_reset_event\(context\);\s*if \(context->rx_size < sizeof\(context->rx->cmd\) \+\s*sizeof\(context->rx->length\)\)\s*goto requeue;\s*switch' <<<"$processing_fn" ||
  fail "first post-RESET event is not logged before bounded header validation"
grep -Pzq 'case SAHARA_DONE_RESP_CMD:\s*/\* Intentional do nothing as we don.t need to exit an app \*/\s*break;' <<<"$processing_fn" ||
  fail "DONE_RESP can emit prohibited protocol output"
grep -Pzq 'case SAHARA_RESET_RESP_CMD:\s*/\* Intentional do nothing as we don.t need to exit an app \*/\s*break;' <<<"$processing_fn" ||
  fail "RESET_RESP can emit prohibited protocol output"
grep -Pzq 'default:\s*dev_err\(&context->mhi_dev->dev, "Unknown command %d\\n",\s*le32_to_cpu\(context->rx->cmd\)\);\s*break;' <<<"$processing_fn" ||
  fail "unknown Sahara commands can emit prohibited protocol output"
event_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_log_unavailable_reset_event\(.*?\n}\n)/s' "$sahara")
[[ -n $event_fn ]] || fail "could not extract bounded first-event logger"
grep -Pzq '(?s)state->event_logged = true;.*?if \(context->rx_size < sizeof\(context->rx->cmd\) \+.*?sizeof\(context->rx->length\)\).*?return;.*?cmd = le32_to_cpu\(context->rx->cmd\);' <<<"$event_fn" ||
  fail "first-event logger reads a command before bounded header validation"
grep -Pzq '(?s)cmd == SAHARA_READ_DATA_CMD &&\s*context->rx_size == SAHARA_READ_DATA_LENGTH.*?chimera_sahara_reset_event cmd=%u image=%u offset=%u length=%u.*?return;' <<<"$event_fn" ||
  fail "first-event logger reads READ_DATA tuple fields without exact length"
grep -Fq 'chimera_sahara_reset_event cmd=%u bytes=%zu' <<<"$event_fn" ||
  fail "first-event logger lacks bounded generic command metadata"
report_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_report_unavailable_image\(.*?\n}\n)/s' "$sahara")
[[ -n $report_fn ]] || fail "could not extract unavailable-image reporter"
grep -Pzq '(?s)state->sent = true;.*?ret = sahara_send_reset\(context\);.*?chimera_sahara_reset_attempt image=%u offset=%u length=%u result=%d.*?mutex_unlock\(&state->lock\);' <<<"$report_fn" ||
  fail "one RESET attempt is not consumed and positively recorded with bounded metadata"
disconnect_fn=$(perl -0777 -ne 'print $1 if /(static void sahara_log_unavailable_reset_disconnect\(.*?\n}\n)/s' "$sahara")
[[ -n $disconnect_fn ]] || fail "could not extract bounded disconnect logger"
grep -Pzq '(?s)state->sent && !state->event_logged.*?state->event_logged = true;.*?chimera_sahara_reset_event disconnect' <<<"$disconnect_fn" ||
  fail "transport removal cannot provide a bounded terminal event"
grep -Pzq 'static void sahara_mhi_remove\([^}]*mhi_unprepare_from_transfer\(mhi_dev\);\s*cancel_work_sync\(&context->fw_work\);\s*cancel_work_sync\(&context->dump_work\);\s*cancel_work_sync\(&context->read_data_work\);\s*cancel_work_sync\(&context->cmd_work\);\s*cancel_work_sync\(&context->eoi_work\);\s*sahara_log_unavailable_reset_disconnect\(context\);\s*vfree\(context->mem_dump\);\s*sahara_release_image\(context\);' "$sahara" ||
  fail "Sahara remove does not quiesce MHI transfers before synchronously cancelling every queued worker"

printf 'PASS: embedded SDX55 uses the upstream kernel Sahara client with strict no-EFS policy\n'
