#!/usr/bin/env bash
set -euo pipefail

kernel_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
patch="$kernel_dir/patches/0010-arm64-dts-qcom-route-sm8250-pcie2-msi-via-gic-mbi.patch"
default_nix="$kernel_dir/default.nix"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -n ${LINUX_SRC:-} ]] || fail "LINUX_SRC must name the exact pinned Linux source"
[[ -f "$LINUX_SRC/Makefile" ]] || fail "LINUX_SRC is not a Linux source tree"
[[ -f "$patch" ]] || fail "missing SM8250 PCIe2 GIC MBI routing patch"
grep -Fq './patches/0010-arm64-dts-qcom-route-sm8250-pcie2-msi-via-gic-mbi.patch' "$default_nix" ||
  fail "SM8250 PCIe2 GIC MBI patch is not in the kernel patch list"
if grep -Fq './patches/0009-pci-dwc-avoid-cfg0-imsi-target.patch' "$default_nix"; then
  fail "falsified global DWC iMSI target patch is still enabled"
fi

added_code=$(grep '^+' "$patch" | grep -v '^+++' || true)
for forbidden in \
  'iommu_map(' \
  'iommu_map_sg(' \
  'IOMMU_DOMAIN_IDENTITY' \
  'IOMMU_RESV_DIRECT' \
  'iommu-map' \
  '0x64100000' \
  'drivers/pci/controller/dwc'; do
  if grep -Fq "$forbidden" <<<"$added_code"; then
    fail "patch adds forbidden identity/fixed-address/DWC workaround: $forbidden"
  fi
done

# The exact pinned generic GICv3 MBI path must provide the endpoint-IOMMU
# preparation and translated MSI-message composition that DWC iMSI lacked.
mbi_source="$LINUX_SRC/drivers/irqchip/irq-gic-v3-mbi.c"
grep -Fq 'iommu_dma_prepare_msi(info->desc,' "$mbi_source" ||
  fail "pinned GICv3 MBI path does not prepare an endpoint IOMMU MSI mapping"
grep -Fq 'msi_msg_set_addr(irq_data_get_msi_desc(data), &msg[0],' "$mbi_source" ||
  fail "pinned GICv3 MBI path does not compose the endpoint-visible MSI address"
grep -Fq 'mbi_phys_base + GICD_SETSPI_NSR' "$mbi_source" ||
  fail "pinned GICv3 MBI path does not target the SETSPI doorbell"

# Apply the candidate to a reconstructed exact source file so assertions inspect
# resulting DTS rather than matching added/deleted lines in unified diff text.
tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT
mkdir -p "$tmpdir/arch/arm64/boot/dts/qcom"
cp "$LINUX_SRC/arch/arm64/boot/dts/qcom/sm8250.dtsi" \
  "$tmpdir/arch/arm64/boot/dts/qcom/sm8250.dtsi"
git -C "$tmpdir" apply --unsafe-paths "$patch"
source="$tmpdir/arch/arm64/boot/dts/qcom/sm8250.dtsi"

# Qualcomm downstream assigns PCIe2 GIC_SPI 832..863. GIC Device Tree SPI
# numbers exclude the first 32 private interrupts, while mbi-ranges uses full
# GIC interrupt IDs, hence upstream range 864..895.
grep -Fq 'mbi-ranges = <864 32>;' "$source" ||
  fail "GIC MBI range is not the normalized PCIe2 INTID range 864..895"
grep -Fq 'mbi-alias = <0x0 0x17a10000>;' "$source" ||
  fail "GIC MBI alias frame does not produce downstream doorbell 0x17a10040"

extract_node() {
  local start=$1 line active=false
  while IFS= read -r line; do
    if [[ $line == *"$start"* ]]; then
      active=true
    fi
    if $active; then
      printf '%s\n' "$line"
      [[ $line == $'\t\t};' ]] && return 0
    fi
  done < "$source"
  return 1
}

gic_node=$(extract_node 'intc: interrupt-controller@17a00000 {') ||
  fail "GIC node is missing from reconstructed source"
grep -Fq $'\t\t\tmsi-controller;' <<<"$gic_node" ||
  fail "GIC is not exposed as an MSI controller"
grep -Fq 'mbi-ranges = <864 32>;' <<<"$gic_node" ||
  fail "PCIe2 MBI range is not owned by the GIC node"
grep -Fq 'mbi-alias = <0x0 0x17a10000>;' <<<"$gic_node" ||
  fail "PCIe2 MBI alias is not owned by the GIC node"

pcie2_node=$(extract_node 'pcie2: pcie@1c10000 {') ||
  fail "PCIe2 node is missing from reconstructed source"
grep -Fq 'msi-parent = <&intc>;' <<<"$pcie2_node" ||
  fail "PCIe2 is not routed through the GIC MBI MSI parent"

# Keep this one-controller-at-a-time: Wi-Fi PCIe0 remains on its existing path.
pcie0_node=$(extract_node 'pcie0: pcie@1c00000 {') ||
  fail "PCIe0 node is missing from reconstructed source"
if grep -Fq 'msi-parent' <<<"$pcie0_node"; then
  fail "candidate also changes PCIe0 MSI routing"
fi

# The patch must apply directly to the exact immutable Linux source selected by
# the Mobile NixOS kernel expression.
git -C "$LINUX_SRC" apply --check "$patch" ||
  fail "patch does not apply to exact pinned Linux source"

printf 'PASS: SM8250 PCIe2 uses endpoint-IOMMU-aware GIC MBI routing only\n'
