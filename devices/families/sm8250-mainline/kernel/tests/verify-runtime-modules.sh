#!/usr/bin/env bash
set -euo pipefail

family_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)}
firmware_nix="$family_dir/../../oneplus-instantnoodle/firmware/default.nix"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

repo_root=$(realpath "$family_dir/../../..")

semantic_result=$(
  cd "$repo_root"
  nix-instantiate --eval --strict -E '
    let
      evaluation = import ./lib/eval-with-configuration.nix {
        device = "oneplus-instantnoodle";
        system = "aarch64-linux";
        configuration = [];
      };
      modules = evaluation.config.mobile.boot.stage-1.kernel.modules;
      xzThreads = evaluation.config.mobile.boot.stage-1.xzThreads;
      expectedPrefix = [
        "qcom_pon"
        "phy_qcom_qmp_pcie"
        "pwrseq_qcom_wcn"
        "pci_pwrctrl_pwrseq"
        "qrtr_mhi"
        "ath11k_pci"
        "hci_uart"
      ];
      actualPrefix = builtins.genList (index: builtins.elemAt modules index) (builtins.length expectedPrefix);
      indexOf = needle: list:
        let
          go = index: remaining:
            if remaining == [] then -1
            else if builtins.head remaining == needle then index
            else go (index + 1) (builtins.tail remaining);
        in go 0 list;
      tcpmIndex = indexOf "qcom_pmic_tcpm" modules;
      chargerIndex = indexOf "qcom_smbx" modules;
      refgenIndex = indexOf "qcom_refgen_regulator" modules;
      forbidden = [
        "icc_osm_l3"
        "qcom_q6v5_mss"
        "mhi_pci_generic"
        "mhi_wwan_ctrl"
        "mhi_net"
        "ipa"
      ];
      forbiddenPresent = builtins.filter (module: builtins.elem module modules) forbidden;
    in
      assert actualPrefix == expectedPrefix;
      assert tcpmIndex >= 0;
      assert chargerIndex == tcpmIndex + 1;
      assert refgenIndex == chargerIndex + 1;
      assert xzThreads == 1;
      assert forbiddenPresent == [];
      true
  '
)
[[ "$semantic_result" == true ]] ||
  fail "semantic module evaluation returned unexpected result: $semantic_result"

# These are intentional literal fragments from the Nix build script.
# shellcheck disable=SC2016
for required in \
  'cp -a "$source/ath11k" "$out/lib/firmware/"' \
  'cp -a ${bluetoothFirmware}/bluetooth/. "$out/lib/firmware/qca/"'; do
  grep -Fq -- "$required" "$firmware_nix" ||
    fail "firmware package does not retain required content: $required"
done

# Cellular stays outside this hardware-enumeration slice. QRTR-over-MHI is
# required by the QCA6390 Wi-Fi endpoint itself; generic MHI PCI/WWAN, IPA,
# modem remoteproc, executable modem firmware, and EFS remain forbidden until
# those boundaries are independently proven. The evaluated-list assertions
# also pin the charger after TCPM, before regulator consumers, and exclude the
# separately rejected ICC preload from the accepted-base charger candidate.

printf 'PASS: ordered PON, QCA6390, and PM8150B charger stage-1 contract verified\n'
