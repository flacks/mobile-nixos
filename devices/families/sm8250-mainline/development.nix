{ lib, ... }:

{
  options.mobile.development.mhiResumeTracing = lib.mkOption {
    type = lib.types.bool;
    default = false;
    description = ''
      Build the optional embedded PCI MHI resume snapshot tracepoint.
      Kernel tracing support is needed to use the event. It remains disabled
      at runtime until an investigation enables it through tracefs; selecting
      this option does not change modem recovery or start a recorder.
    '';
  };
}
