{
  config,
  lib,
  pkgs,
  ...
}:

{
  imports = [
    ../families/sm8250-mainline
    ./usb-data-role.nix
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

  # instantnoodle has dedicated recovery_a/recovery_b partitions. Treating every
  # A/B device as "boot as recovery" makes normal boots stop at the recovery
  # generation chooser whenever the Android cmdline lacks skip_initramfs.
  mobile.system.android = {
    device_name = "OnePlus8TMO";
    boot_as_recovery = false;
  };
  mobile.boot.stage-1.xzThreads = 1;

  # Declare the USB 2.0 configured-device budget instead of configfs's 2 mA
  # default. Source detection and charging safety remain the charger's job.
  mobile.usb.gadgetfs.maxPower = lib.mkDefault 500;
}
