# OnePlus 8 (instantnoodle) kernel

The default kernel uses Linux stable `v7.1.9` commit
`ffc82ed665314ccf141abc4710830f3f424d98ea` and applies the ordered patch series
in [default.nix](default.nix). Patches 0001–0007 establish the device tree, display, audio codec,
charger and optional dock mode. Later patches add embedded modem support,
charging controls and optional voice features. Use the order and option
conditions in the Nix expression when reconstructing a kernel.

To build Linux 7.3.7, set this option in the phone configuration.

```nix
mobile.development.sm8250KernelVersion = "7.3.7";
```

The 7.3.7 series uses the stable release tarball and applies the device patches
in the same order, omitting changes already upstream. Version-specific patch and
test updates live under `linux-7.3/`. Device configurations that import
`nixos-instantnoodle` also need its corresponding kernel changes. Both tested
configurations cross-compile to an ARM64 kernel image, modules and a device
tree. Suspend, charging and modem operation still need physical qualification.

Check that the panel lights during cold boot and after waking the screen on a
temporary boot before installing 7.3.7. A 7.1.9 test boot with the upstream
DSI operating-point change `06b7ba206561` had a black panel while the
compositor reported an active display. Linux 7.3.7 includes that change.
The cause of the black panel is still under investigation.

## Patch derivation

The Xo666 `6.16.7` squash at
`408762bfe17332622560658f394f9cdbb1c9902e` was compared with pristine Linux
`v6.16.7`. Its device-specific pieces were then re-derived on pristine Linux
`v7.1.9`. The baseline retains the device DTS/DTB entry, exact AMB655UV01 panel,
upstream S6SY761 touch binding/driver use, and the TFA9872/TFA9874 codec needed
by the retained audio graph. The simple-framebuffer stride fix is folded into
the DTS patch.

Linux 7.1.9 already has the BQ27xxx `-EBUSY` retry, SM8250 display refgen/reset
plumbing, and current QDSP6 interfaces, so none is duplicated locally. Rejects,
editor temporaries, the generic-tree fork delta, and the fork's generated
configuration are deliberately excluded.

## Configuration normalization

`config.aarch64` is the output of Mobile NixOS `normalizedConfig`, evaluated
and built natively for `aarch64-linux`.
Relative to the accepted 6.16.7 config, normalization records Linux 7.1 Kconfig
surface churn and dependency-driven value changes. Notable changes are:

- binutils version metadata follows the current native builder (`2.44` to
  `2.46`);
- `BOOTPARAM_HUNG_TASK_PANIC` is represented as integer `0` instead of unset;
- `CRYPTO_KPP2`, `V4L2_CCI`, and `V4L2_CCI_I2C` normalize from built-in to
  modules under the 7.1 dependency graph;
- `IPQ_APSS_PLL`, `MULTIPLEXER`, `PCI_PWRCTRL`, and `POWER_SEQUENCING` normalize
  built-in because selected 7.1 dependencies require them;
- `IPV6` normalizes built-in while its firewall leaf graph remains modular;
- arm64's `ARCH_HAS_PREEMPT_LAZY` makes `PREEMPT_VOLUNTARY` unavailable in
  Linux 7.1, so the mobile baseline selects `PREEMPT_LAZY`.

The device-scoped structured configuration marks `IP6_NF_RAW` and
`PREEMPT_VOLUNTARY` off so the generic Mobile NixOS validator does not demand
symbols unavailable under this Linux 7.1 dependency graph. Critical
UFS/QMP, MSM DRM/DPU/DSI and panel, S6SY761, USB configfs FunctionFS/RNDIS,
QCA6390/ATH11K, BQ27411, PM8150B SMB5, PMIC Type-C, TFA9874, and suspend
options remain present in the normalized config. The charger exposes standard
battery start/end threshold properties on the BQ27411 supply. Instantnoodle
boots with 75% restart / 80% stop thresholds; userspace may temporarily select
100% through the same ABI, and reboot restores the bounded board default.

## Scope of the initial boot baseline

The initial seven-patch baseline deferred work on these subsystems.

- camera (IMX471/eeprom), NFC, and modem endpoint support;
- additional sensors, haptics, and rear cameras;
- any further audio adaptation not required to compile the retained DTS and
  codec path.

Host verification cannot replace a physical rebase acceptance run. Display,
touch/resume, USB role switching, Wi-Fi, gauge behavior, audio, charging,
storage integrity, and cold-boot reliability remain hardware risks until the
existing device acceptance procedure is repeated.

## Embedded modem Mission initialization regression

`tests/verify-mhi-mission.py <unpatched-kernel-source>` reconstructs the selected
MHI source from this package's ordered patches and compiles the actual Mission
transition, device creation and destruction functions against a small bus fixture.
It checks that duplicate initialization preserves embedded clients and event rings,
failed initialization can retry, hardware state is validated, and generic MHI
controllers retain their behavior. It injects allocation failure before the first
client and after partial creation, and checks that duplicate events retry missing
clients with balanced wake references, without disturbing existing clients or
transport rings. Four mutations must fail the behavioral checks. Power-up,
shutdown and recovery reset placement is checked separately
in source; the fixture does not execute those complete hardware lifecycles.
Bus operations and reference accounting are mocked. Allocation retry coverage
does not establish recovery from the creator's separate `device_add()` failures.

Patch 0067 addresses destructive duplicate initialization when polling and the
hardware EE event both queue Mission mode. Two retained failed OnePlus 8 boots
show this duplication; five successful comparisons initialize once. The host
regression demonstrates the software defect, but modem startup reliability and
charging qualification still require testing the resulting kernel on a OnePlus 8.
This patch does not establish a cause or fix for the separate resume timeout.
