{ config, lib, ... }:

{
  options.mobile.hardware.usb.dockedDataHost = lib.mkOption {
    type = lib.types.bool;
    default = false;
    description = ''
      Fix the USB-C connector data role to host while retaining dual power-role
      negotiation. This supports a docked sink-power/host-data profile without
      changing the ordinary phone profile's ADB-capable dual-role behavior.
    '';
  };

  options.mobile.hardware.usb.gadgetCurrentBudget = lib.mkEnableOption ''
    experimental USB gadget current permission for the monitored charger.
    Requires physical qualification of reset, suspend and cable transitions
  '';

  config.mobile.kernel.structuredConfig = lib.mkIf config.mobile.hardware.usb.gadgetCurrentBudget [
    (helpers: { USB_DWC3_POWER_SUPPLY = lib.mkForce helpers.yes; })
  ];
}
