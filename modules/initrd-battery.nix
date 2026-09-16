{ config, lib, ... }:

let
  cfg = config.mobile.boot.stage-1.battery;
  supplyName = lib.types.strMatching "[A-Za-z0-9_][A-Za-z0-9_.:@+-]*";
in
{
  options.mobile.boot.stage-1.battery = {
    enable = lib.mkEnableOption "battery admission before normal root unlock and mounting";
    battery = lib.mkOption {
      type = supplyName;
      description = "Exact system battery name in /sys/class/power_supply.";
    };
    inputs = lib.mkOption {
      type = lib.types.listOf supplyName;
      description = ''
        Power supply names covering physical charger attachment. All must
        report offline before unplugged poweroff is permitted. Include the
        Type-C supply when PMIC input can be disabled while still attached.
      '';
    };
    minimumCapacity = lib.mkOption {
      type = lib.types.ints.between 1 99;
      description = "Minimum reported battery percentage for initial boot admission.";
    };
    resumeCapacity = lib.mkOption {
      type = lib.types.ints.between 2 100;
      description = "Higher percentage required after a low or unknown battery reading.";
    };
    minimumVoltage = lib.mkOption {
      type = lib.types.ints.positive;
      description = ''
        Minimum battery voltage in microvolts for boot admission. This is a
        device-specific startup policy, not a replacement for kernel cutoffs.
      '';
    };
    stableSeconds = lib.mkOption {
      type = lib.types.ints.between 5 120;
      default = 10;
      description = "Continuous recovery interval required before releasing a charge hold.";
    };
    unplugGraceSeconds = lib.mkOption {
      type = lib.types.ints.between 5 120;
      default = 10;
      description = "Time all configured inputs must remain offline before low-battery poweroff.";
    };
    backlights = lib.mkOption {
      type = lib.types.listOf supplyName;
      default = [ ];
      description = "Exact backlight names to dim while normal boot is held.";
    };
    brightnessPercent = lib.mkOption {
      type = lib.types.ints.between 1 100;
      default = 5;
      description = "Maximum backlight percentage during a charge hold; restored before continuing.";
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = cfg.inputs != [ ];
        message = "The stage-1 battery gate requires explicit charger attachment supplies.";
      }
      {
        assertion = cfg.resumeCapacity > cfg.minimumCapacity;
        message = "The stage-1 battery recovery capacity must exceed initial boot capacity.";
      }
    ];
    mobile.boot.stage-1.bootConfig.bootBattery = cfg;
  };
}
