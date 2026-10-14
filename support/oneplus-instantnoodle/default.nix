{
  lib,
  stdenvNoCC,
  python3,
  mtools,
  e2fsprogs,
  erofs-utils,
  makeWrapper,
}:

stdenvNoCC.mkDerivation {
  pname = "oneplus8-owner-tools";
  version = "0.5";

  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./oneplus8_oem.py
      ./test_oneplus8_oem.py
      ./test_platform_export.py
      ./test_android_inputs.py
      ./stock-firmware.json
      ./stock-audio-pd.json
      ./stock-fingerprint.json
      ./stock-platform.json
      ./stock-android-inputs.json
      ./README.md
      ./ANDROID-INDEPENDENCE.md
    ];
  };
  nativeBuildInputs = [ makeWrapper ];
  nativeCheckInputs = [
    python3
    mtools
    e2fsprogs
    erofs-utils
  ];
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    ${python3.interpreter} -m unittest discover -v
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p "$out/share/oneplus8-owner-tools"
    cp oneplus8_oem.py stock-firmware.json stock-audio-pd.json stock-fingerprint.json stock-platform.json stock-android-inputs.json \
      README.md ANDROID-INDEPENDENCE.md \
      "$out/share/oneplus8-owner-tools/"
    makeWrapper ${python3.interpreter} "$out/bin/oneplus8-owner-tools" \
      --add-flags "$out/share/oneplus8-owner-tools/oneplus8_oem.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          mtools
          e2fsprogs
          erofs-utils
        ]
      }
    runHook postInstall
  '';

  meta = {
    description = "Read-only OnePlus 8 boot-policy inspection and owner firmware export";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
    mainProgram = "oneplus8-owner-tools";
  };
}
