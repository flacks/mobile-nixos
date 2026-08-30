#!/usr/bin/env bash
set -euo pipefail

kernel_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
patch="$kernel_dir/patches/0009-pci-dwc-avoid-cfg0-imsi-target.patch"
default_nix="$kernel_dir/default.nix"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -n ${LINUX_SRC:-} ]] || fail "LINUX_SRC must name the exact pinned Linux source"
[[ -f "$LINUX_SRC/Makefile" ]] || fail "LINUX_SRC is not a Linux source tree"
[[ -f "$patch" ]] || fail "missing DWC iMSI target regression patch"
grep -Fq './patches/0009-pci-dwc-avoid-cfg0-imsi-target.patch' "$default_nix" ||
  fail "DWC iMSI target patch is not in the SM8250 kernel patch list"
grep -Fq 'Fixes: 68ac85fb42cf' "$patch" ||
  fail "patch does not identify the cfg0-based iMSI regression"

added_code=$(grep '^+' "$patch" | grep -v '^+++' || true)
for forbidden in \
  'iommu_map(' \
  'iommu_map_sg(' \
  'IOMMU_DOMAIN_IDENTITY' \
  'IOMMU_RESV_DIRECT' \
  'iommu-map' \
  '0x64100000'; do
  if grep -Fq "$forbidden" <<<"$added_code"; then
    fail "patch adds forbidden identity/fixed-address workaround: $forbidden"
  fi
done

tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT
mkdir -p "$tmpdir/drivers/pci/controller/dwc"
cp "$LINUX_SRC/drivers/pci/controller/dwc/pcie-designware-host.c" \
  "$tmpdir/drivers/pci/controller/dwc/pcie-designware-host.c"
git -C "$tmpdir" apply --unsafe-paths "$patch"
source="$tmpdir/drivers/pci/controller/dwc/pcie-designware-host.c"

if grep -Fq 'pp->msi_data = pp->cfg0_base;' "$source"; then
  fail "cfg0 aperture is still selected as the iMSI target"
fi
grep -Fq 'ret = dma_set_coherent_mask(dev, DMA_BIT_MASK(32));' "$source" ||
  fail "iMSI target does not first request a 32-bit DMA address"
grep -Fq 'msi_vaddr = dmam_alloc_coherent(dev, sizeof(u64), &pp->msi_data,' "$source" ||
  fail "iMSI target is not backed by a coherent allocation"
grep -Fq 'if (!msi_vaddr)' "$source" ||
  fail "coherent allocation failure is not handled"
grep -Fq 'dev_warn(dev, "Failed to allocate 32-bit MSI address\n");' "$source" ||
  fail "32-bit allocation fallback is not diagnosed"
grep -Fq 'dma_set_coherent_mask(dev, DMA_BIT_MASK(64));' "$source" ||
  fail "existing 64-bit allocation fallback was not preserved"

# The patch must apply directly to the exact immutable Linux source selected by
# the Mobile NixOS kernel expression.
git -C "$LINUX_SRC" apply --check "$patch" ||
  fail "patch does not apply to exact pinned Linux source"

printf 'PASS: DWC iMSI target avoids cfg0 without adding an identity map\n'
