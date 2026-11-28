{
  config,
  lib,
  pkgs,
  ...
}:

let
  stage1 = config.mobile.boot.stage-1;
  inherit (stage1.luks) unlockProviders;
  inherit (config.boot.initrd) luks;
  # Older Mobile configurations may still declare NixOS initrd devices.
  # Read only the fields the Mobile init uses.
  devices = lib.mapAttrs (_: device: {
    inherit (device) device allowDiscards bypassWorkqueues;
    fallbackToPassword = device.fallbackToPassword or false;
  }) luks.devices // stage1.luks.devices;
  enabled = devices != { } || luks.forceLuksSupportInInitrd;
in

{
  options.mobile.boot.stage-1.luks.devices = lib.mkOption {
    default = { };
    type = lib.types.attrsOf (lib.types.submodule {
      options = {
        device = lib.mkOption {
          type = lib.types.str;
          description = "Path of the encrypted volume to open.";
        };
        allowDiscards = lib.mkOption {
          type = lib.types.bool;
          default = false;
          description = "Allow discards on the unlocked mapping.";
        };
        bypassWorkqueues = lib.mkOption {
          type = lib.types.bool;
          default = false;
          description = "Bypass dm-crypt's read and write workqueues.";
        };
        fallbackToPassword = lib.mkOption {
          type = lib.types.bool;
          default = false;
          description = "Prompt for a recovery passphrase if the unlock provider fails.";
        };
      };
    });
    description = "LUKS volumes opened by Mobile NixOS stage 1, indexed by mapping name.";
  };

  options.mobile.boot.stage-1.luks.unlockProviders = lib.mkOption {
    default = { };
    type = lib.types.attrsOf (
      lib.types.submodule {
        options = {
          command = lib.mkOption {
            type = lib.types.addCheck (lib.types.listOf lib.types.str) (
              command: command != [ ] && builtins.head command != ""
            );
            description = ''
              Executable and fixed arguments which open this LUKS mapping.
              Stage 1 appends the source device, mapping name, and configured
              discard/workqueue flags. The command receives no passphrase and
              must not print a key. It must create the mapping before returning
              success. No shell is used; include the executable in extraUtils.
              Failure prompts for a passphrase only when the corresponding
              Mobile LUKS device enables fallbackToPassword.
            '';
          };
          mounts = lib.mkOption {
            type = lib.types.listOf lib.types.str;
            default = [ ];
            description = ''
              Stage-1 mount points needed by the provider, for example a volume
              containing a wrapped key. Do not depend on the encrypted mapping
              being opened here. A missing key file must be handled by the
              provider so that configured passphrase recovery remains reachable.
            '';
          };
        };
      }
    );
    description = "Optional key-release programs indexed by LUKS mapping name.";
  };

  config = lib.mkMerge [
    {
      assertions = lib.optional stage1.enable {
        assertion = stage1.gui.enable || !enabled;
        message = "With the Mobile NixOS stage-1, the boot GUI needs to be enabled to use LUKS.";
      } ++ lib.mapAttrsToList (name: _: {
        assertion = builtins.hasAttr name devices;
        message = "LUKS unlock provider '${name}' has no stage-1 LUKS device.";
      }) unlockProviders;
    }
    (lib.mkIf enabled {
      mobile.boot.stage-1 = {
        bootConfig = {
          luksDevices = devices;
          luksUnlockProviders = unlockProviders;
        };
        kernel = {
          modules = [ "dm_mod" ];
          additionalModules = [
            "dm_mod"
            "dm_crypt"
            "cryptd"
            "input_leds"
          ]
          ++ luks.cryptoModules;
        };

        extraUtils = [
          { package = pkgs.cryptsetup; }
          # dmsetup is required for device mapper stuff to work in stage-1.
          {
            package = lib.getBin pkgs.lvm2;
            binaries = [
              "lvm"
              "dmsetup"
            ];
          }
        ];
      };
    })
  ];
}
