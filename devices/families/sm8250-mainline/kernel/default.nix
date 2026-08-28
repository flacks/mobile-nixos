{
  buildPackages,
  dockedDataHost ? false,
  fetchFromGitHub,
  kernelBuilder,
  lib,
  useCcache ? false,
  ...
}:

kernelBuilder ({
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
    ./patches/0007-drm-msm-dpu-instrument-inherited-handoff.patch
    ./patches/0008-drm-msm-dsi-instrument-pll-handoff.patch
    ./patches/0009-drm-msm-preserve-mdss-handoff-state.patch
    ./patches/0010-drm-msm-dsi-bracket-pll-clock-registration.patch
    ./patches/0011-drm-msm-dsi-preserve-inherited-pll-bias.patch
    ./patches/0012-drm-msm-dsi-preserve-pll-bias-during-state-save.patch
    ./patches/0013-drm-msm-dsi-bracket-vco-prepare-unprepare.patch
    ./patches/0014-drm-msm-dsi-preserve-provider-balance-unprepare.patch
    ./patches/0015-drm-msm-dpu-map-inherited-framebuffer.patch
    ./patches/0016-arm64-dts-qcom-match-inherited-framebuffer-stride.patch
    ./patches/0017-video-simplefb-clear-inherited-framebuffer.patch
    ./patches/0018-drm-msm-dpu-wait-inherited-frame-boundary.patch
    ./patches/0019-drm-msm-defer-mdss-reset-on-stopped-handoff.patch
  ]
  ++ lib.optional dockedDataHost ./patches/0006-arm64-dts-qcom-instantnoodle-docked-data-host.patch;

  isCompressed = "gz";
  nativeBuildInputs = [ buildPackages.python3 ];
  postInstall = ''
    ${buildPackages.kmod}/bin/depmod -b "$out" "7.1.9"
  '';
}
// lib.optionalAttrs useCcache {
  # Nixpkgs normally derives this seed from the output path. That changes for
  # every source patch and defeats cross-derivation ccache hits. Keep one
  # deterministic seed across this exact kernel/toolchain's development builds.
  NIX_OUTPATH_USED_AS_RANDOM_SEED = "0330b62srs";
})
