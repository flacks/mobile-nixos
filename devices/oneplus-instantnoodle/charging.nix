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

  config.assertions = [
    {
      assertion =
        config.mobile.hardware.charging.oneplus8BootInputCurrent == 900000
        || config.mobile.hardware.charging.oneplus8HigherCurrent;
      message = "Higher boot input requires OnePlus 8 guarded higher-current hardware support.";
    }
  ];
}
