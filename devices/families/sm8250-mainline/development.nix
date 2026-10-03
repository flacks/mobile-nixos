{ lib, ... }:

{
  options.mobile.development.voiceAudio = lib.mkOption {
    type = lib.types.bool;
    default = false;
    description = ''
      Build the experimental Q6 multimode voice services and OnePlus 8 audio
      frontend. Hardware and call qualification are still required. This
      does not enable IMS, make calls or select audio routes by itself.
    '';
  };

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
