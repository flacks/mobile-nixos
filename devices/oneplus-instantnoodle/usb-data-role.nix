{ lib, ... }:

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
}
