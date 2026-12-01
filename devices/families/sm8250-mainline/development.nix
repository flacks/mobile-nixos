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

  options.mobile.development.sm8250KernelVersion = lib.mkOption {
    type = lib.types.enum [
      "7.1.9"
      "7.3.7"
    ];
    default = "7.1.9";
    description = "Linux release used for the SM8250 mainline kernel and its device patches.";
  };

  options.mobile.development.voiceHostPCM = lib.mkOption {
    type = lib.types.bool;
    default = false;
    description = ''
      Build the experimental Q6 voice host-PCM protocol, DMA owner and active
      session client interface. This requires voiceAudio and a complete kernel
      reboot. It does not load an ALSA endpoint or select a Bluetooth route.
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
