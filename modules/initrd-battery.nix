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
      description = "Percentage required after a low or unknown reading; may equal initial boot capacity.";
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
    deferredMounts = lib.mkOption {
      type = lib.types.listOf lib.types.str;
      default = [ ];
      description = ''
        Additional stage-1 special mounts to hold until battery admission,
        such as the writable backing filesystem of a file-based LUKS root.
        These must not provide drivers, firmware or USB recovery needed by
        the gate itself. Normal boot filesystems and LUKS unlock are already
        gated without this list.
      '';
    };
    brightnessPercent = lib.mkOption {
      type = lib.types.ints.between 1 100;
      default = 5;
      description = "Maximum backlight percentage during a charge hold; restored before continuing.";
    };
    displayTimeoutSeconds = lib.mkOption {
      type = lib.types.ints.between 0 120;
      default = 10;
      description = ''
        Turn off the waiting screen after this many seconds. Power or either
        volume key shows it again for the same interval. Zero disables the
        timeout. Requires reversible DRM blanking and a working wake input;
        otherwise the screen stays dim. This does not suspend the system or
        alter battery admission, root unlocking or charger policy.
      '';
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = cfg.inputs != [ ];
        message = "The stage-1 battery gate requires explicit charger attachment supplies.";
      }
      {
        assertion = cfg.resumeCapacity >= cfg.minimumCapacity;
        message = "The stage-1 battery recovery capacity must not be below initial boot capacity.";
      }
      {
        assertion = lib.all (
          mount:
          builtins.hasAttr mount config.boot.specialFileSystems
          && !(builtins.elem mount [
            "/"
            "/dev"
            "/proc"
            "/sys"
            "/run"
            "/sys/kernel/config"
            "/vendor"
          ])
        ) cfg.deferredMounts;
        message = "Deferred battery-gate mounts must exist and must not be essential initrd or USB mounts.";
      }
    ];
    mobile.boot.stage-1.bootConfig.bootBattery = cfg;
  };
}
