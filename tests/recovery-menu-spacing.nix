{ runCommand, libevdev, mobile-nixos }:

let
  loader = mobile-nixos.script-loader.override { withSimulator = true; };
  menu = mobile-nixos.stage-1.boot-recovery-menu;
in
runCommand "mobile-recovery-menu-spacing"
  {
    LD_LIBRARY_PATH = "${libevdev}/lib";
    SDL_VIDEODRIVER = "dummy";
    SDL_RENDER_DRIVER = "software";
    MENU = "${menu}/${menu.executablePath}";
  }
  ''
    for view in plain waiting ssh; do
      VIEW="$view" ${loader}/bin/loader ${./recovery-menu-spacing.rb} --resolution 1080x2400 >> "$out"
    done
    cat "$out"
  ''
