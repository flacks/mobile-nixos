{
  buildPackages,
  dockedDataHost ? false,
  usbCurrentBudget ? false,
  higherCurrentCharging ? false,
  higherInputCurrent ? 1800000,
  bootInputCurrent ? 900000,
  fetchFromGitHub,
  fetchzip,
  kernelVersion ? "7.1.9",
  kernelBuilder,
  lib,
  mhiResumeTracing ? false,
  useCcache ? false,
  voiceAudio ? false,
  voiceHostPCM ? false,
  ...
}:

let
  release = import ./linux-7.3 { version = kernelVersion; inherit lib buildPackages; };
  tests = release.fixtures ./linux-7.3/tests/driver-api.patch ./tests;
in
assert !voiceHostPCM || voiceAudio;
assert builtins.elem higherInputCurrent [
  1800000
  3000000
];
assert higherInputCurrent == 1800000 || higherCurrentCharging;
assert builtins.elem bootInputCurrent [
  900000
  1800000
];
assert bootInputCurrent == 900000 || higherCurrentCharging;
kernelBuilder (
  {
    version = kernelVersion;
    configfile =
      if voiceAudio then
        builtins.path {
          name = "config.aarch64";
          path = builtins.toFile "config.aarch64" (
            builtins.replaceStrings
              [ "CONFIG_SND_SOC_QDSP6=m\n" ]
              [ "CONFIG_SND_SOC_QDSP6=m\nCONFIG_SND_SOC_QDSP6_Q6VOICE_DAI=m\nCONFIG_SND_SOC_QDSP6_Q6VOICE=m\n" ]
              (builtins.readFile ./config.aarch64)
          );
        }
      else
        ./config.aarch64;

    src = if release.stable then fetchzip {
      name = "source";
      url = "https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.3.7.tar.xz";
      hash = "sha256-T+xJcFaoFPctbpDyShE0BMDYvJ+zsGgQU46mf0MoURU=";
    } else fetchFromGitHub {
      owner = "gregkh";
      repo = "linux";
      rev = "ffc82ed665314ccf141abc4710830f3f424d98ea";
      hash = "sha256-iwctF1cRcwV7+WUTw96F7S9FjvrbeNi5OmIwre3km+0=";
    };

    patches = release.patches ([
      ./patches/0001-arm64-dts-qcom-add-OnePlus-8-support.patch
      ./patches/0097-arm64-dts-qcom-instantnoodle-reserve-secure-memory.patch
      ./patches/0098-power-sequencing-qca6390-bluetooth-asd.patch
      ./patches/0099-ASoC-qdsp6-publish-clock-owner-before-registration.patch
      ./patches/0100-misc-fastrpc-resume-interrupted-invokes.patch
      ./patches/0002-drm-panel-add-Samsung-AMB655UV01-support.patch
      ./patches/0003-ASoC-codecs-add-TFA9872-and-TFA9874-support.patch
      ./patches/0004-power-supply-qcom-smbx-add-pm8150b-smb5.patch
    ]
    ++ lib.optional dockedDataHost ./patches/0005-arm64-dts-qcom-instantnoodle-docked-data-host.patch
    ++ [
      ./patches/0006-drm-msm-preserve-command-mode-handoff.patch
      ./patches/0007-drm-msm-disable-ubwc-scanout-on-instantnoodle.patch
      ./patches/0008-01-upstream-mhi-document-sahara-protocol.patch
      ./patches/0008-02-upstream-mhi-move-sahara-client.patch
      ./patches/0008-03-upstream-mhi-centralize-sahara-firmware-tables.patch
      ./patches/0008-04-upstream-mhi-add-qdu100-sahara-variant.patch
      ./patches/0008-05-upstream-mhi-load-ddr-training-by-serial.patch
      ./patches/0008-06-upstream-mhi-capture-ddr-training.patch
      ./patches/0008-07-upstream-mhi-expose-ddr-training-sysfs.patch
      ./patches/0008-bus-mhi-host-support-embedded-sdx55-sahara.patch
      ./patches/0009-bus-mhi-harden-sahara-transfer.patch
      ./patches/0010-arm64-dts-qcom-route-sm8250-pcie2-msi-via-gic-mbi.patch
      ./patches/0011-bus-mhi-route-embedded-sahara-to-userspace.patch
      ./patches/0012-bus-mhi-restore-embedded-event-polling.patch
      ./patches/0013-bus-mhi-recover-lost-amss-event.patch
      ./patches/0014-bus-mhi-log-bounded-poll-boundaries.patch
      ./patches/0015-soc-qcom-add-instantnoodle-sdx55-lifecycle.patch
      ./patches/0016-bus-mhi-match-embedded-sdx55-ipcr-ring-layout.patch
      ./patches/0017-net-wwan-expose-embedded-sdx55-efs-channel.patch
      ./patches/0019-bus-mhi-add-efs-character-transport.patch
      ./patches/0020-firmware-qcom-log-bounded-pas18-status.patch
      ./patches/0021-arm64-dts-qcom-instantnoodle-vote-cdsp-interconnect.patch
      ./patches/0022-bus-mhi-extend-bounded-shutdown-samples.patch
      ./patches/0023-bus-mhi-capture-embedded-sdx55-failure-reason.patch
      ./patches/0024-arm64-dts-qcom-instantnoodle-enable-dmic-clock.patch
      ./patches/0025-power-supply-bq27xxx-report-discharge-with-full-flag.patch
      ./patches/0026-power-supply-qcom-smbx-report-input-while-inhibited.patch
      ./patches/0027-power-supply-qcom-smbx-guard-battery-safety.patch
      ./patches/0028-power-supply-bq27xxx-reject-short-i2c-reads.patch
      ./patches/0029-dt-bindings-power-supply-qcom-smbx-charge-safety.patch
      ./patches/0030-arm64-dts-qcom-instantnoodle-charge-safety.patch
      ./patches/0031-power-supply-qcom-smbx-select-input-current-mode.patch
      ./patches/0032-power-supply-qcom-smbx-suspend-input-at-charge-limit.patch
      ./patches/0033-power-supply-qcom-smbx-report-latched-measurements.patch
      ./patches/0034-power-supply-qcom-smbx-identify-pmic-safety-cutoffs.patch
      ./patches/0035-power-supply-qcom-smbx-enable-guarded-watchdog-bark.patch
      ./patches/0036-power-supply-qcom-smbx-hold-input-before-first-audit.patch
      ./patches/0037-power-supply-qcom-smbx-restart-hysteresis-on-usb.patch
      ./patches/0038-arm64-dts-qcom-instantnoodle-limit-pd-input-voltage.patch
      ./patches/0039-power-supply-qcom-smbx-coordinate-source-current.patch
      ./patches/0040-dt-bindings-power-supply-qcom-smbx-source-current.patch
      ./patches/0041-arm64-dts-qcom-instantnoodle-source-current.patch
      ./patches/0042-power-supply-qcom-smbx-distinguish-pd-contract.patch
      ./patches/0043-power-supply-qcom-smbx-monitor-usb-charge-hold.patch
      ./patches/0044-dt-bindings-power-supply-qcom-smbx-usb-charge-hold.patch
      ./patches/0045-arm64-dts-qcom-instantnoodle-usb-charge-hold.patch
      ./patches/0046-power-supply-qcom-smbx-use-fixed-pd-current.patch
      ./patches/0047-power-supply-qcom-smbx-selectively-arm-watchdog-afp.patch
      ./patches/0048-power-supply-qcom-smbx-latch-missed-watchdog-deadlines.patch
      ./patches/0049-dt-bindings-pinctrl-qcom-sm8250-allow-gpio-hogs.patch
      ./patches/0050-arm64-dts-qcom-instantnoodle-normal-charge-switches.patch
      ./patches/0051-power-supply-qcom-smbx-admit-default-current-sources.patch
      ./patches/0052-power-supply-qcom-smbx-use-typec-and-bc12-budgets.patch
      ./patches/0053-power-supply-qcom-smbx-account-usb-hold-charge.patch
      # Upstream 7c87ef27: let USB probe before its optional power supply.
      # A separate source-aware USB current budget still needs integration.
      ./patches/0054-usb-dwc3-discover-power-supply-asynchronously.patch
      ./patches/0055-arm64-dts-qcom-sm8250-flatten-primary-usb.patch
      ./patches/0056-usb-dwc3-provide-gadget-current-budget.patch
      ./patches/0057-power-supply-qcom-smbx-consume-gadget-current.patch
      ./patches/0058-dt-bindings-power-supply-qcom-smbx-usb-current.patch
    ]
    ++ lib.optional usbCurrentBudget ./patches/0059-arm64-dts-qcom-instantnoodle-usb-current.patch
    ++ [
      ./patches/0060-power-supply-qcom-smbx-cut-input-before-validation.patch
      ./patches/0061-power-supply-qcom-smbx-use-hc-mode-for-accounted-900ma.patch
      ./patches/0062-power-supply-qcom-smbx-use-boottime-watchdog-deadline.patch
      ./patches/0063-usb-typec-qcom-wake-on-port-and-pd-interrupts.patch
      ./patches/0064-power-supply-qcom-smbx-monitor-system-sleep.patch
      ./patches/0065-power-supply-qcom-smbx-defer-input-off-sleep-notifications.patch
      ./patches/0066-power-supply-qcom-smbx-defer-independent-usb-sleep-notifications.patch
      ./patches/0101-power-supply-qcom-smbx-gate-thermal-on-input.patch
      ./patches/0102-power-supply-qcom-smbx-guard-active-current.patch
      ./patches/0103-dt-bindings-power-supply-qcom-smbx-active-current.patch
      ./patches/0104-power-supply-qcom-smbx-higher-current.patch
      ./patches/0105-dt-bindings-power-supply-qcom-smbx-higher-current.patch
      ./patches/0106-arm64-dts-qcom-instantnoodle-charging-skin.patch
      ./patches/0108-power-supply-qcom-smbx-boot-current-request.patch
      ./patches/0108-02-dt-bindings-power-supply-qcom-smbx-boot-current-request.patch
      ./patches/0110-power-supply-qcom-smbx-adaptive-input-current.patch
      ./patches/0111-power-supply-qcom-smbx-5v-input-profile.patch
      ./patches/0113-power-supply-qcom-smbx-preemptive-voltage-taper.patch
      ./patches/0114-dt-bindings-power-supply-qcom-smbx-voltage-taper.patch
    ]
    ++ lib.optionals higherCurrentCharging [
      ./patches/0107-arm64-dts-qcom-instantnoodle-higher-current-opt-in.patch
      ./patches/0115-arm64-dts-qcom-instantnoodle-voltage-taper.patch
    ]
    ++ lib.optional (
      bootInputCurrent == 1800000
    ) ./patches/0109-arm64-dts-qcom-instantnoodle-boot-higher-request.patch
    ++ lib.optional (
      higherCurrentCharging && higherInputCurrent == 3000000
    ) ./patches/0112-arm64-dts-qcom-instantnoodle-3a-input-profile.patch
    ++ [
      ./patches/0067-bus-mhi-preserve-embedded-clients-on-duplicate-mission.patch
    ]
    ++ lib.optional mhiResumeTracing ./patches/0068-bus-mhi-trace-embedded-resume-state.patch
    ++ lib.optionals voiceAudio [
      ./patches/0069-01-dt-bindings-sound-qcom-q6voice.patch
      ./patches/0069-ASoC-qdsp6-import-experimental-voice.patch
      ./patches/0070-ASoC-qdsp6-bound-voice-session-lifecycle.patch
      ./patches/0071-ASoC-qdsp6-route-codec-dma-voice.patch
      ./patches/0072-arm64-dts-qcom-instantnoodle-voice.patch
      ./patches/0073-ASoC-qdsp6-omit-downstream-internal-mi2s.patch
      ./patches/0074-ASoC-qdsp6-pin-voice-callback-service.patch
      ./patches/0075-ASoC-qdsp6-global-voice-command.patch
      ./patches/0076-bus-mhi-allow-bidirectional-offload.patch
      ./patches/0077-bus-mhi-embedded-sdx55-voice-channel.patch
      ./patches/0078-ASoC-qdsp6-create-passive-voice-stream.patch
      ./patches/0079-arm64-dts-qcom-sm8250-audiopd-memory.patch
      ./patches/0080-ASoC-qdsp6-q6core-serialize-service-removal.patch
      ./patches/0081-ASoC-qdsp6-q6core-register-topologies.patch
      ./patches/0082-ASoC-qdsp6-voice-memory-responses.patch
      ./patches/0083-ASoC-qdsp6-voice-path-calibration.patch
      ./patches/0084-ASoC-qdsp6-prepare-calibration-with-voice-processor.patch
      ./patches/0085-ASoC-qdsp6-fix-voice-stereo-channel-maps.patch
      ./patches/0086-ASoC-qdsp6-expose-calibrated-voice-volume.patch
      ./patches/0087-ASoC-qdsp6-expose-voice-microphone-switch.patch
      ./patches/0088-ASoC-qcom-sm8250-preserve-instantnoodle-mic-gain.patch
      ./patches/0089-ASoC-codecs-tfa9874-routing-controls.patch
    ]
    ++ lib.optionals voiceHostPCM [
      ./patches/0090-ASoC-qdsp6-voice-session-events.patch
      ./patches/0091-ASoC-qdsp6-cvp-host-pcm-packets.patch
      ./patches/0092-ASoC-qdsp6-host-pcm-buffer-owner.patch
      ./patches/0093-ASoC-qdsp6-voice-session-clients.patch
      ./patches/0094-ASoC-qdsp6-host-pcm-playback-completion.patch
      ./patches/0095-ASoC-codecs-lpass-tx-clocked-zero.patch
    ]
    ++ lib.optional voiceAudio ./patches/0096-ASoC-qdsp6-inhibit-transmit-during-route-changes.patch);

    isCompressed = "gz";
    nativeBuildInputs = [ buildPackages.python3 ];
    postPatch = ''
      HOST_CC=${buildPackages.stdenv.cc}/bin/cc \
        python3 -B ${./tests}/bq27411-status.py "$PWD/drivers/power/supply/bq27xxx_battery.c"
      python3 -B ${./tests}/q6dsp-clock-registration-test.py \
        --source "$PWD" --work-dir "$TMPDIR"
      python3 -B ${tests}/fastrpc-interrupted-invoke-test.py \
        "$PWD"
    ''
    + lib.optionalString release.stable ''
      HOST_CC=${buildPackages.stdenv.cc}/bin/cc \
        python3 -B ${./linux-7.3/tests/mdss-handoff}/test.py "$PWD"
      python3 -B ${tests}/verify-charge-safety.py \
        --source "$PWD/drivers/power/supply/qcom_smbx.c"
    '';
    postInstall = ''
      ${buildPackages.kmod}/bin/depmod -b "$out" "${kernelVersion}"
    ''
    + lib.optionalString release.stable ''
      # A missing link silently gives TCPM a dummy regulator.
      dtb="$out/dtbs/qcom/sm8250-oneplus-instantnoodle.dtb"
      pmic=/soc@0/spmi@c440000/pmic@2
      vbus="$pmic/usb-vbus-regulator@1100"
      fdtget=${buildPackages.dtc}/bin/fdtget
      supply=$("$fdtget" -t x "$dtb" "$pmic/typec@1500/connector" vbus-supply)
      test -n "$supply"
      test "$supply" = "$("$fdtget" -t x "$dtb" "$vbus" phandle)"
      test "$("$fdtget" "$dtb" "$vbus" status)" = okay
    '';
  }
  // lib.optionalAttrs voiceAudio {
    # Compile the new driver objects before the broader image/module build so
    # API drift in the experimental port fails promptly on the native builder.
    preBuild = ''
      python3 -B ${./tests}/q6voice-path-test.py --source "$buildRoot/.." --work-dir "$buildRoot"
      python3 -B ${./tests}/q6voice-mute-test.py --source "$buildRoot/.." --work-dir "$buildRoot"
      python3 -B ${./tests}/tfa9874-routing.py "$buildRoot/.."
      make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" KCFLAGS=-Werror \
        sound/soc/codecs/tfa9872.o \
        drivers/bus/mhi/host/init.o \
        drivers/bus/mhi/host/main.o \
        drivers/bus/mhi/host/pci_generic.o \
        sound/soc/qcom/qdsp6/q6core.o \
        sound/soc/qcom/qdsp6/q6voice-dai.o \
        sound/soc/qcom/qdsp6/q6voice.o \
        sound/soc/qcom/qdsp6/q6voice-common.o \
        sound/soc/qcom/qdsp6/q6mvm.o \
        sound/soc/qcom/qdsp6/q6cvs.o \
        sound/soc/qcom/qdsp6/q6cvp.o
    ''
    + lib.optionalString voiceHostPCM ''
      python3 -B ${./tests}/q6voice-event-test.py --source "$buildRoot/.." --work-dir "$buildRoot"
      python3 -B ${./tests}/q6cvp-host-pcm-test.py --source "$buildRoot/.." --work-dir "$buildRoot"
      python3 -B ${./tests}/q6voice-pcm-test.py --source "$buildRoot/.." --work-dir "$buildRoot"
      python3 -B ${./tests}/q6voice-client-test.py --source "$buildRoot/.." --work-dir "$buildRoot"
      python3 -B ${./tests}/lpass-tx-zero-test.py --source "$buildRoot/../sound/soc/codecs/lpass-tx-macro.c"
      make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" KCFLAGS=-Werror \
        sound/soc/qcom/qdsp6/q6voice-pcm.o \
        sound/soc/codecs/lpass-tx-macro.o
    '';
  }
  // lib.optionalAttrs useCcache {
    # Nixpkgs normally derives this seed from the output path. That changes for
    # every source patch and defeats cross-derivation ccache hits. Keep one
    # deterministic seed across this exact kernel/toolchain's development builds.
    NIX_OUTPATH_USED_AS_RANDOM_SEED = "0330b62srs";
  }
)
