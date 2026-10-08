{
  lib,
  stdenvNoCC,
  python3,
  mtools,
  makeWrapper,
}:

stdenvNoCC.mkDerivation {
  pname = "oneplus8-owner-tools";
  version = "0.1";

  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./oneplus8_oem.py
      ./test_oneplus8_oem.py
      ./stock-firmware.json
      ./README.md
    ];
  };
  nativeBuildInputs = [ makeWrapper ];
  nativeCheckInputs = [
    python3
    mtools
  ];
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    ${python3.interpreter} -m unittest -v test_oneplus8_oem.py
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p "$out/share/oneplus8-owner-tools"
    cp oneplus8_oem.py stock-firmware.json README.md "$out/share/oneplus8-owner-tools/"
    makeWrapper ${python3.interpreter} "$out/bin/oneplus8-owner-tools" \
      --add-flags "$out/share/oneplus8-owner-tools/oneplus8_oem.py" \
      --prefix PATH : ${lib.makeBinPath [ mtools ]}
    runHook postInstall
  '';

  meta = {
    description = "Read-only OnePlus 8 boot-policy inspection and owner firmware export";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
    mainProgram = "oneplus8-owner-tools";
  };
}
