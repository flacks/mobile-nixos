{
  buildPackages,
  dockedDataHost ? false,
  fetchFromGitHub,
  lib,
  mobile-nixos,
  ...
}:

mobile-nixos.kernel-builder {
  version = "7.1.9";
  configfile = ./config.aarch64;

  src = fetchFromGitHub {
    owner = "gregkh";
    repo = "linux";
    rev = "ffc82ed665314ccf141abc4710830f3f424d98ea";
    hash = "sha256-iwctF1cRcwV7+WUTw96F7S9FjvrbeNi5OmIwre3km+0=";
  };

  patches = [
    ./patches/0001-arm64-dts-qcom-add-minimal-OnePlus-8-support.patch
    ./patches/0002-drm-panel-add-Samsung-AMB655UV01-support.patch
    ./patches/0003-ASoC-codecs-add-TFA9872-and-TFA9874-support.patch
    ./patches/0004-drm-panel-update-AMB655UV01-command-sequence.patch
    ./patches/0005-power-supply-qcom-smbx-add-pm8150b-smb5.patch
  ];

  isCompressed = "gz";
  nativeBuildInputs = [ buildPackages.python3 ];
  postPatch = lib.optionalString dockedDataHost ''
    substituteInPlace arch/arm64/boot/dts/qcom/sm8250-oneplus-instantnoodle.dts \
      --replace-fail 'data-role = "dual";' 'try-power-role = "sink";\n\t\tdata-role = "host";'
  '';
  postInstall = ''
    ${buildPackages.kmod}/bin/depmod -b "$out" "7.1.9"
  '';
}
