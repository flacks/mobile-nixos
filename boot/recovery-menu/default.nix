{ lib, mobile-nixos }:

mobile-nixos.mkLVGUIApp {
  name = "boot-recovery-menu.mrb";
  executablePath = "libexec/boot-recovery-menu.mrb";
  src = lib.cleanSource ./.;
  rubyFiles = [
    "${../lib}/hal/reboot_modes.rb"
    "${../lib}/init/configuration.rb"
    "${../lib}/linux/input_event_codes.rb"
    "${../lib}/evdev/__init.rb"
    "countdown.rb"
    "selection.rb"
    "layout.rb"
    "main.rb"
  ];
}
