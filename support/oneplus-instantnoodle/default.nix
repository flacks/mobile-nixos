{
  lib,
  stdenvNoCC,
  python3,
  mtools,
  e2fsprogs,
  erofs-utils,
  android-tools,
  makeWrapper,
}:

stdenvNoCC.mkDerivation {
  pname = "oneplus8-owner-tools";
  version = "0.8";

  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./oneplus8_oem.py
      ./test_oneplus8_oem.py
      ./test_platform_export.py
      ./test_android_inputs.py
      ./android_snapshots.py
      ./test_android_snapshots.py
      ./stock-android-logical.json
      ./test_modem_runtime_export.py
      ./stock-modem-runtime.json
      ./test_sensor_export.py
      ./sensor_export.py
      ./stock-sensors.json
      ./test_voice_calibration.py
      ./stock-voice-calibration.json
      ./voice_calibration/__init__.py
      ./voice_calibration/acdb.py
      ./voice_calibration/cvd.py
      ./voice_calibration/processor.py
      ./voice_calibration/tables.py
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
    android-tools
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
    cp oneplus8_oem.py android_snapshots.py sensor_export.py stock-sensors.json stock-android-logical.json stock-modem-runtime.json stock-voice-calibration.json \
      stock-firmware.json stock-audio-pd.json stock-fingerprint.json stock-platform.json stock-android-inputs.json \
      README.md ANDROID-INDEPENDENCE.md \
      "$out/share/oneplus8-owner-tools/"
    mkdir -p "$out/share/oneplus8-owner-tools/voice_calibration"
    cp voice_calibration/*.py "$out/share/oneplus8-owner-tools/voice_calibration/"
    makeWrapper ${python3.interpreter} "$out/bin/oneplus8-owner-tools" \
      --add-flags "$out/share/oneplus8-owner-tools/oneplus8_oem.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          mtools
          e2fsprogs
          erofs-utils
          android-tools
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
