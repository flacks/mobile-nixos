{ ... }:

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
    supportLevel = "best-effort";
  };

  mobile.hardware = {
    ram = 1024 * 8;
    screen = {
      width = 1080;
      height = 2400;
    };
  };

  mobile.system.android.device_name = "OnePlus8TMO";
}
