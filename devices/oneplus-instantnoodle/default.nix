{
  config,
  lib,
  pkgs,
  ...
}:

{
  imports = [
    ../families/sm8250-mainline
    ./charging.nix
    ./usb-data-role.nix
  ];

  networking.hostName = lib.mkDefault "instantnoodle";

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

  # Since Linux 7.2, building Iris removes SM8250 support from Venus.
  # The OnePlus 8 camera stack uses the Venus H.264 encoder and decoder.
  mobile.kernel.structuredConfig = [
    (helpers: {
      VIDEO_QCOM_IRIS = helpers.whenAtLeast "7.2" helpers.no;
      VIDEO_QCOM_VENUS = helpers.whenAtLeast "7.2" helpers.module;
    })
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

  # Opt-in startup headroom policy, pending physical low-battery qualification.
  # These are not vendor-calibrated cutoff values. Kernel charge and thermal
  # protections remain active independently, including in GNOME Maximize mode.
  mobile.boot.stage-1.battery = {
    battery = "bq27411-0";
    inputs = [
      "pm8150b-charger"
      "tcpm-source-psy-c440000.spmi:pmic@2:typec@1500"
    ];
    minimumCapacity = lib.mkDefault 5;
    # Voltage and continuous stable readings provide startup headroom without
    # requiring a depleted phone to charge another five percentage points.
    resumeCapacity = lib.mkDefault 5;
    minimumVoltage = lib.mkDefault 3600000;
    backlights = [ "ae94000.dsi.0" ];
  };
}
