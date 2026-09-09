{ config, lib, pkgs, extendModules, ... }:

# This module provides the `recovery` build output.
# It is the same configuration, with minor customizations.

let
  inherit (lib)
    mkOption
  ;
in
{
  options = {
    mobile = {
      boot.stage-1.standaloneRecovery = lib.mkEnableOption ''
        a recovery menu running entirely from the initrd, without opening
        configured LUKS devices or mounting the installed system. Remote access
        must be configured separately
      '';
      outputs = {
        recovery = mkOption {
          internal = true;
          description = ''
            The configuration, re-evaluated with assumptions for recovery use.
          '';
        };
      };
    };
  };

  config = {
    assertions = lib.mkIf config.mobile.boot.stage-1.standaloneRecovery [
      {
        assertion = config.mobile.boot.stage-1.gui.enable;
        message = "Standalone Mobile NixOS recovery requires the boot GUI.";
      }
      {
        assertion = lib.all (fs: builtins.elem fs.fsType [
          "proc" "sysfs" "devtmpfs" "devpts" "tmpfs" "ramfs"
          "securityfs" "cgroup" "cgroup2" "pstore" "debugfs" "tracefs"
          "configfs" "efivarfs" "fusectl" "mqueue" "binfmt_misc"
        ]) (builtins.attrValues config.boot.specialFileSystems);
        message = "Standalone Mobile NixOS recovery only permits virtual special filesystems; bundle required firmware in the initrd.";
      }
    ];

    mobile.boot.stage-1.bootConfig = lib.mkIf config.mobile.boot.stage-1.standaloneRecovery {
      standaloneRecovery = true;
      is_recovery = true;
      bootFileSystems = lib.mkForce {};
      luksDevices = lib.mkForce {};
    };

    mobile.outputs.recovery = (extendModules {
      modules = [
        {
          mobile.system.android.bootimg.name = "recovery.img";
          mobile.boot.stage-1.bootConfig = {
            is_recovery = true;
          };
        }
      ];
    }).config;
  };
}
