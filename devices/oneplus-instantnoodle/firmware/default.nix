{
  fetchFromGitHub,
  lib,
  runCommand,
}:

let
  baseFirmware = fetchFromGitHub {
    owner = "Xo666";
    repo = "linux-oneplus-instantnoodle";
    rev = "9e645da0ce76ccb7594d5b2da6fb43fe374b6897";
    hash = "sha256-PkxaPL7vHNYfXT5pDw+1TrnGU8rpB9Q0s+aWex2KsgY=";
  };

  bluetoothFirmware = fetchFromGitHub {
    owner = "pangwalla";
    repo = "oneplus-instantnoodlep-firmware";
    rev = "2dce2681689fcf615198c663555c5a7c7b3650ba";
    hash = "sha256-JjKQGJXEkUe1uq/bDaTqFGyAelnicfefY3zRqo4HJmw=";
  };
in
runCommand "oneplus-instantnoodle-firmware"
  {
    meta = {
      description = "Firmware for the OnePlus 8 (instantnoodle)";
      license = lib.licenses.unfree;
    };
  }
  ''
    source=${baseFirmware}/firmware-oneplus-instantnoodle/usr/lib/firmware
    mkdir -p "$out/lib/firmware/qcom/sm8250" "$out/lib/firmware/qca"

    # GPU, Wi-Fi, and SM8250 remoteproc firmware. Deliberately exclude the
    # SDX55 EFS/modem tree: modem support is not part of this port, and those
    # files must not become an accidental calibration or identity source.
    cp -a "$source/ath11k" "$out/lib/firmware/"
    cp -a "$source/qcom/a650_gmu.bin" "$out/lib/firmware/qcom/"
    cp -a "$source/qcom/a650_sqe.fw" "$out/lib/firmware/qcom/"
    cp -a "$source/qcom/sm8250/OnePlus8" "$out/lib/firmware/qcom/sm8250/"

    # The mainline DT names qcom/sm8250/OnePlus/*.mbn, while the source bundle
    # calls the same device OnePlus8. Preserve both lookup paths.
    cp -a "$source/qcom/sm8250/OnePlus8" "$out/lib/firmware/qcom/sm8250/OnePlus"

    # QCA6390 Bluetooth firmware from the same-chip OnePlus 8 Pro bundle.
    cp -a ${bluetoothFirmware}/bluetooth/. "$out/lib/firmware/qca/"
  ''
