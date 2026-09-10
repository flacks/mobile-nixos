{
  config,
  lib,
  pkgs,
  ...
}:

let
  inherit (config.boot.initrd) luks;
  providers = config.mobile.boot.stage-1.luks.unlockProviders;
in

{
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
              boot.initrd.luks.devices entry enables fallbackToPassword.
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
      assertions = lib.mapAttrsToList (name: _: {
        assertion = builtins.hasAttr name luks.devices;
        message = "LUKS unlock provider '${name}' has no boot.initrd.luks.devices entry.";
      }) providers;
    }
    (lib.mkIf (luks.devices != { } || luks.forceLuksSupportInInitrd) {
      mobile.boot.stage-1 = {
        bootConfig = {
          luksDevices = luks.devices;
          luksUnlockProviders = providers;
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
