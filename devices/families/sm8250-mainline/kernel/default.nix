{
  buildPackages,
  fetchFromGitHub,
  mobile-nixos,
  ...
}:

mobile-nixos.kernel-builder {
  version = "6.16.7";
  configfile = ./config.aarch64;

  src = fetchFromGitHub {
    owner = "Xo666";
    repo = "mainline-instantnoodle";
    rev = "408762bfe17332622560658f394f9cdbb1c9902e";
    hash = "sha256-GS3v6rxVO4mNnHmbrLQWLgoQrEiUl1LxccukXh8fp9w=";
  };

  isCompressed = "gz";
  nativeBuildInputs = [ buildPackages.python3 ];
  postPatch = ''
    substituteInPlace arch/arm64/boot/dts/qcom/sm8250-oneplus-instantnoodle.dts \
      --replace-fail 'stride = <(1080 * 4)>;' 'stride = <4352>;'
  '';
  postInstall = ''
    ${buildPackages.kmod}/bin/depmod -b "$out" "6.16.7"
  '';
}
