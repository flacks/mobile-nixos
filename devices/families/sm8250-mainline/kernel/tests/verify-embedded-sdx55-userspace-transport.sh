#!/usr/bin/env bash
set -euo pipefail

kernel_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
patch_dir="$kernel_dir/patches"
route_patch="$patch_dir/0011-bus-mhi-route-embedded-sahara-to-userspace.patch"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -n ${LINUX_SRC:-} && -f $LINUX_SRC/Makefile ]] ||
  fail "LINUX_SRC must name the exact pinned Linux source"
[[ -f $route_patch ]] || fail "missing userspace Sahara transport patch"

tmpdir=$(mktemp -d)
trap 'chmod -R u+w "$tmpdir" 2>/dev/null || true; rm -rf "$tmpdir"' EXIT
mkdir -p "$tmpdir/Documentation" "$tmpdir/drivers/accel" \
  "$tmpdir/drivers/bus" "$tmpdir/drivers/net" "$tmpdir/include/linux"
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
git -C "$tmpdir" apply "$patch_dir/0009-bus-mhi-harden-sahara-transfer.patch"
git -C "$tmpdir" apply "$route_patch"

pci="$tmpdir/drivers/bus/mhi/host/pci_generic.c"
ctrl="$tmpdir/drivers/net/wwan/mhi_wwan_ctrl.c"
sahara="$tmpdir/drivers/bus/mhi/host/clients/sahara/sahara.c"

embedded_channels=$(perl -0777 -ne 'print $1 if /(static const struct mhi_channel_config modem_embedded_sdx55_channels\[\] = \{.*?\n\};)/s' "$pci")
[[ -n $embedded_channels ]] || fail "could not extract embedded SDX55 channel table"
[[ $(grep -Fc 'MHI_CHANNEL_CONFIG_UL_SBL(2, "FIREHOSE", 128, 1)' <<<"$embedded_channels") == 1 ]] ||
  fail "embedded SBL uplink is not routed to one userspace firehose port"
[[ $(grep -Fc 'MHI_CHANNEL_CONFIG_DL_SBL(3, "FIREHOSE", 128, 1)' <<<"$embedded_channels") == 1 ]] ||
  fail "embedded SBL downlink is not routed to one userspace firehose port"
[[ $(grep -Fc 'MHI_CHANNEL_CONFIG_UL(10, "FIREHOSE", 64, 1)' <<<"$embedded_channels") == 1 ]] ||
  fail "embedded AMSS EFS uplink is not routed to the userspace firehose port"
[[ $(grep -Fc 'MHI_CHANNEL_CONFIG_DL(11, "FIREHOSE", 64, 1)' <<<"$embedded_channels") == 1 ]] ||
  fail "embedded AMSS EFS downlink is not routed to the userspace firehose port"
if grep -Fq '"SAHARA"' <<<"$embedded_channels"; then
  fail "embedded boot channel still binds the kernel Sahara client"
fi
grep -Fq '{ .chan = "FIREHOSE", .driver_data = WWAN_PORT_FIREHOSE }' "$ctrl" ||
  fail "WWAN control driver lacks firehose userspace transport"
if perl -0777 -ne 'exit !(/static const struct mhi_pci_dev_info mhi_embedded_sdx55_info = \{(.*?)\n\};/s && $1 =~ /sahara_fw/)' "$pci"; then
  fail "embedded PCI profile still assigns an in-kernel Sahara policy table"
fi
grep -Fq '{ .chan = "SAHARA"}' "$sahara" ||
  fail "generic kernel Sahara support was removed from unrelated devices"

printf 'PASS: embedded SDX55 boot transport is userspace-owned and identity-scoped\n'
