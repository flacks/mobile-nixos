{ stdenv
, pkgs
, lib
, fetchFromGitHub
, pkg-config
, freetype
, SDL2
, libdrm
, libevdev
, libinput
, libxkbcommon
, python3
, withSimulator ? false
}:

let
  inherit (lib) optional optionals;
  simulatorDeps = [
    SDL2
  ];
in
  stdenv.mkDerivation {
    pname = "lvgui";
    version = "2025-08-03";

    src = fetchFromGitHub {
      repo = "lvgui";
      owner = "mobile-nixos";
      rev = "4d1c176c2cfdf11a1e9624ae702c1dafd694c33c";
      hash = "sha256-6gHTdu8TMn7JQ7dSdCPi2/VXeq+p8iHnmojm+cHbew8=";
    };

    patches = [ ./display-power.patch ./wake-keys.patch ];

    # Document `LVGL_ENV_SIMULATOR` in the built headers.
    # This allows the mrbgem to know about it.
    # (In reality this should be part of a ./configure step or something similar.)
    postPatch = ''
      sed -i"" '/^#define LV_CONF_H/a #define LVGL_ENV_SIMULATOR ${if withSimulator then "1" else "0"}' lv_conf.h
    '';

    nativeBuildInputs = [
      pkg-config
    ];

    buildInputs = [
      freetype
      libevdev
      libdrm
      libinput
      libxkbcommon
    ]
    ++ optionals withSimulator simulatorDeps
    ;

    makeFlags = [
      "PREFIX=${placeholder "out"}"
    ]
    ++ optional withSimulator "LVGL_ENV_SIMULATOR=1"
    ++ optional (!withSimulator) "LVGL_ENV_SIMULATOR=0"
    ;

    enableParallelBuilding = true;

    doCheck = stdenv.buildPlatform.canExecute stdenv.hostPlatform;
    nativeCheckInputs = [ python3 ];
    checkPhase = ''
      runHook preCheck
      mkdir display-power-tests
      cp ${../../../tests/lvgui-display-power.py} display-power-tests/lvgui-display-power.py
      cp ${../../../tests/lvgui-display-power.c} display-power-tests/lvgui-display-power.c
      python3 display-power-tests/lvgui-display-power.py . --cc "$CC"
      cp ${../../../tests/lvgui-wake-keys.py} display-power-tests/lvgui-wake-keys.py
      cp ${../../../tests/lvgui-wake-keys.c} display-power-tests/lvgui-wake-keys.c
      python3 display-power-tests/lvgui-wake-keys.py . --cc "$CC"
      runHook postCheck
    '';

    # https://github.com/mobile-nixos/lvgui/issues/23
    env.NIX_CFLAGS_COMPILE = "-Wno-error";
  }
