{ config, lib, ... }:

{
  options.mobile.hardware.charging.oneplus8HigherCurrent = lib.mkEnableOption ''
    paired OnePlus 8 guarded higher-current hardware support. This preserves
    the 900 mA initial request and needs watchdog AFP, held-current accounting
    and sleep monitoring. A separately configured stage-2 policy requests
    higher current; this hardware option alone does not request it
  '';

  options.mobile.hardware.charging.oneplus8BootInputCurrent = lib.mkOption {
    type = lib.types.enum [
      900000
      1800000
    ];
    default = 900000;
    description = ''
      Initial requested USB input current in microamps. The higher request
      requires paired guarded higher-current hardware support and all safety
      monitors; it never bypasses source or temperature qualification.
    '';
  };

  options.mobile.hardware.charging.oneplus8InputCurrentCeiling = lib.mkOption {
    type = lib.types.enum [
      1800000
      3000000
    ];
    default = 1800000;
    description = ''
      Guarded fixed-5 V input capability in microamps. The 3 A profile is
      explicit and requires separate hardware qualification. Battery current
      stays capped at 2 A and early-boot intent remains at most 1.8 A.
    '';
  };

  config.assertions = [
    {
      assertion =
        config.mobile.hardware.charging.oneplus8InputCurrentCeiling == 1800000
        || config.mobile.hardware.charging.oneplus8HigherCurrent;
      message = "The OnePlus 8 3 A input profile requires guarded higher-current hardware support.";
    }
    {
      assertion =
        config.mobile.hardware.charging.oneplus8BootInputCurrent == 900000
        || config.mobile.hardware.charging.oneplus8HigherCurrent;
      message = "Higher boot input requires OnePlus 8 guarded higher-current hardware support.";
    }
  ];
}
