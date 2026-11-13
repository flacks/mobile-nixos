{ lib, ... }:

{
  options.mobile.hardware.charging.oneplus8HigherCurrent = lib.mkEnableOption ''
    paired OnePlus 8 guarded higher-current hardware support. This preserves
    the 900 mA initial request and needs watchdog AFP, held-current accounting
    and sleep monitoring. A separately configured stage-2 policy requests
    higher current; this hardware option alone does not request it
  '';
}
