{
  config,
  lib,
  pkgs,
  ...
}:

let
  inherit (lib) mkOption types;
  device_name = config.mobile.device.name;
  cfg = config.mobile.boot.stage-1.ssh;
  banner = pkgs.writeText "${device_name}-banner" ''
    Mobile NixOS recovery on ${device_name}
  '';
  authorizedKeys = pkgs.writeText "${device_name}-initrd-authorized-keys" (
    lib.concatStringsSep "\n" cfg.authorizedKeys + "\n"
  );
  address =
    if lib.hasInfix ":" cfg.listenAddress then "[${cfg.listenAddress}]" else cfg.listenAddress;
  startScript = pkgs.writeScript "stage-1-sshd" ''
    #!/bin/sh
    set -eu
    mkdir -p /etc/dropbear /run/boot /root/.ssh
    chmod 0700 /etc/dropbear /root /root/.ssh
    ${
      if cfg.allowUnauthenticated then
        ''
          passwd -d root
        ''
      else
        ''
          cp /etc/boot/ssh_authorized_keys /root/.ssh/authorized_keys
          chmod 0600 /root/.ssh/authorized_keys
        ''
    }
    # Host secrets are generated in RAM for this boot, never in the Nix store.
    if ! test -e /etc/dropbear/dropbear_ed25519_host_key; then
      dropbearkey -t ed25519 -f /etc/dropbear/dropbear_ed25519_host_key
    fi
    dropbearkey -y -f /etc/dropbear/dropbear_ed25519_host_key > /run/boot/ssh-host-key
    exec dropbear -E ${if cfg.allowUnauthenticated then "-B" else "-s"} -j -k \
      -r /etc/dropbear/dropbear_ed25519_host_key \
      -p ${lib.escapeShellArg "${address}:${toString cfg.port}"} -b /etc/banner
  '';
in
{
  options.mobile.boot.stage-1.ssh = {
    enable = lib.mkEnableOption "SSH during stage 1";
    authorizedKeys = mkOption {
      type = types.listOf types.str;
      default = [ ];
      description = "Public keys permitted to access the initrd as root. Password login is disabled.";
    };
    allowUnauthenticated = mkOption {
      type = types.bool;
      default = false;
      description = ''
        Explicitly permit passwordless root access for development images.
        This must not be enabled in a recovery image protecting private data.
      '';
    };
    listenAddress = mkOption {
      type = types.str;
      default = config.mobile.boot.stage-1.networking.IP;
      description = "Local address on which the initrd SSH server listens.";
    };
    port = mkOption {
      type = types.port;
      default = 22;
      description = "TCP port for the initrd SSH server.";
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = cfg.allowUnauthenticated || cfg.authorizedKeys != [ ];
        message = "Stage-1 SSH requires authorizedKeys, or explicit allowUnauthenticated for development only.";
      }
      {
        assertion = !cfg.allowUnauthenticated || cfg.authorizedKeys == [ ];
        message = "Do not combine stage-1 SSH authorizedKeys with unauthenticated access.";
      }
      {
        assertion = config.mobile.boot.stage-1.networking.enable;
        message = "Stage-1 SSH requires stage-1 networking.";
      }
    ];
    mobile.boot.stage-1 = {
      tasks = [
        (pkgs.writeText "dropbear-sshd-task.rb" ''
          class Tasks::DropbearSSHD < SingletonTask
            def initialize()
              add_dependency(:Target, :Environment)
              add_dependency(:Task, Tasks::LoginEnvironment.instance)
              add_dependency(:Target, :Networking)
              add_dependency(:Mount, "/run")
              Targets[:SwitchRoot].add_dependency(:Task, self)
            end

            def run()
              # Complete key setup and listener binding before showing recovery.
              System.run("/stage1-sshd")
            end
          end
        '')
      ];
      contents = [
        {
          object = banner;
          symlink = "/etc/banner";
        }
        {
          object = startScript;
          symlink = "/stage1-sshd";
        }
        {
          object = authorizedKeys;
          symlink = "/etc/boot/ssh_authorized_keys";
        }
      ];
      bootConfig.ssh = {
        inherit (cfg) listenAddress port;
        enabled = true;
      };
      extraUtils = [
        {
          package = pkgs.dropbear;
          extraCommand = "cp -fpv ${pkgs.glibc.out}/lib/libnss_files.so.* $out/lib";
        }
      ];
    };
  };
}
