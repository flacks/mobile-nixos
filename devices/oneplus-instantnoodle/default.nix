{
  config,
  pkgs,
  ...
}:

{
  imports = [
    ../families/sm8250-mainline
  ];

  networking.hostName = "chimera";

  mobile.device = {
    name = "oneplus-instantnoodle";
    identity = {
      name = "OnePlus 8 5G";
      manufacturer = "OnePlus";
    };
    firmware = pkgs.callPackage ./firmware { };
    supportLevel = "best-effort";
  };

  mobile.boot.stage-1.firmware = [
    config.mobile.device.firmware
  ];

  mobile.hardware = {
    ram = 1024 * 8;
    screen = {
      width = 1080;
      height = 2400;
    };
  };

  mobile.system.android.device_name = "OnePlus8TMO";
  mobile.boot.stage-1.xzThreads = 1;
}
