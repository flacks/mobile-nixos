{
  version,
  lib,
  buildPackages ? null,
}:
let
  stable = version == "7.3.7";
  retired = [
    "0054-usb-dwc3-discover-power-supply-asynchronously.patch"
    "0079-arm64-dts-qcom-sm8250-audiopd-memory.patch"
  ];
  patch =
    original:
    let
      candidate = ./patches + "/${baseNameOf original}";
    in
    if stable && builtins.pathExists candidate then candidate else original;
in
{
  inherit stable patch;
  patches =
    originals:
    if stable then
      map patch (builtins.filter (p: !(builtins.elem (baseNameOf p) retired)) originals)
      ++ [
        ./patches/oneplus8-usb-vbus.patch
        ./patches/sm8250-adsp-no-map.patch
        ./patches/oneplus8-mdss-firmware-handoff.patch
      ]
    else
      originals;
  fixtures =
    delta: original:
    if stable then
      buildPackages.applyPatches {
        name = "oneplus8-linux-7.3-${lib.removeSuffix ".patch" (baseNameOf delta)}";
        src = original;
        patches = [ delta ];
        patchFlags = [
          "-p1"
          "--fuzz=0"
        ];
      }
    else
      original;
}
