{
  config,
  lib,
  pkgs,
  ...
}:

let
  useCcache = pkgs ? kernelCcacheStdenv;
  higherCurrentCharging = config.mobile.hardware.charging.oneplus8HigherCurrent or false;
  higherInputCurrent = config.mobile.hardware.charging.oneplus8InputCurrentCeiling or 1800000;
  bootInputCurrent = config.mobile.hardware.charging.oneplus8BootInputCurrent or 900000;
  kernelBuilder =
    if useCcache then
      pkgs.mobile-nixos.kernel-builder.override {
        stdenv = pkgs.kernelCcacheStdenv;
      }
    else
      pkgs.mobile-nixos.kernel-builder;
  kernelPackage =
    (pkgs.callPackage ./kernel {
      dockedDataHost = config.mobile.hardware.usb.dockedDataHost;
      usbCurrentBudget = config.mobile.hardware.usb.gadgetCurrentBudget;
      inherit higherCurrentCharging higherInputCurrent bootInputCurrent;
      kernelVersion = config.mobile.development.sm8250KernelVersion;
      mhiResumeTracing = config.mobile.development.mhiResumeTracing;
      voiceAudio = config.mobile.development.voiceAudio;
      voiceHostPCM = config.mobile.development.voiceHostPCM;
      inherit kernelBuilder useCcache;
    }).overrideAttrs
      (old: {
        # Configuration can require this capability before emitting the
        # experimental parameter. Passthru does not alter the kernel build.
        passthru = (old.passthru or { }) // {
          # Extended voice kernels may select hardware after capturing this
          # package. Their apply hook uses this owned, deduplicated DTS delta.
          qcomSmbxHigherCurrentDtbPatch = ./kernel/patches/0107-arm64-dts-qcom-instantnoodle-higher-current-opt-in.patch;
          qcomSmbxTaperDtbPatch = ./kernel/patches/0115-arm64-dts-qcom-instantnoodle-voltage-taper.patch;
          qcomSmbxInput3ADtbPatch = ./kernel/patches/0112-arm64-dts-qcom-instantnoodle-3a-input-profile.patch;
          qcomSmbxInputCurrentCeiling = higherInputCurrent;
          qcomSmbxBootInputDtbPatch = ./kernel/patches/0109-arm64-dts-qcom-instantnoodle-boot-higher-request.patch;
          qcomSmbxBootInputCurrent = bootInputCurrent;
          features = (old.passthru.features or { }) // {
            qcomSmbxChargeBalance = true;
            qcomSmbxSleepMonitor = true;
            qcomSmbxHigherCurrent = true;
            qcomSmbxInput3A = true;
            qcomSmbxHigherCurrentDtb = higherCurrentCharging;
            qcomSmbxVoltageTaper = true;
            qcomSmbxVoltageTaperDtb = higherCurrentCharging;
            qcomSmbxBootInputRequest = true;
          };
        };
      });
  saharaProtocolTests = lib.fileset.toSource {
    root = ./modem;
    fileset = lib.fileset.unions [
      ./modem/mhi-sahara-readonly.c
      ./modem/tests/test-sahara-protocol.c
      ./modem/tests/test-sahara-transport-fd.c
    ];
  };
  saharaLoader = pkgs.stdenv.mkDerivation {
    pname = "mhi-sahara-manifest-loader";
    version = "1";
    src = ./modem/mhi-sahara-readonly.c;
    dontUnpack = true;
    hardeningEnable = [
      "bindnow"
      "fortify3"
      "pic"
      "relro"
      "stackprotector"
      "stackclashprotection"
    ];
    strictDeps = true;
    passthru.features.inheritedSaharaTransport = true;
    buildPhase = ''
      runHook preBuild
      $CC -std=gnu11 -O2 -Wall -Wextra -Wpedantic -Werror \
        "$src" -o mhi-sahara-readonly
      runHook postBuild
    '';
    doCheck = pkgs.stdenv.buildPlatform.canExecute pkgs.stdenv.hostPlatform;
    checkPhase = ''
      runHook preCheck
      $CC -std=gnu11 -O2 -Wall -Wextra -Wpedantic -Werror -pthread \
        ${saharaProtocolTests}/tests/test-sahara-protocol.c -o test-sahara-protocol
      ./test-sahara-protocol
      $CC -std=gnu11 -O2 -Wall -Wextra -Wpedantic -Werror \
        ${saharaProtocolTests}/tests/test-sahara-transport-fd.c -o test-sahara-transport-fd
      ./test-sahara-transport-fd
      runHook postCheck
    '';
    installPhase = ''
      runHook preInstall
      install -Dm0555 mhi-sahara-readonly "$out/bin/mhi-sahara-readonly"
      runHook postInstall
    '';
  };
  efsVerifier = pkgs.stdenv.mkDerivation {
    pname = "mhi-efs-verify";
    version = "1";
    src = ./modem/mhi-efs-sync.c;
    dontUnpack = true;
    hardeningEnable = [
      "bindnow"
      "fortify3"
      "pic"
      "relro"
      "stackprotector"
      "stackclashprotection"
    ];
    strictDeps = true;
    buildPhase = ''
      runHook preBuild
      $CC -std=gnu11 -O2 -Wall -Wextra -Wpedantic -Werror \
        "$src" -o mhi-efs-verify
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      install -Dm0555 mhi-efs-verify "$out/bin/mhi-efs-verify"
      runHook postInstall
    '';
  };
in
{
  imports = [ ./development.nix ];

  mobile.hardware.soc = "qualcomm-sm8250";

  mobile.boot.stage-1 = {
    compression = "xz";
    kernel = {
      package = kernelPackage;
      modular = true;
      modules =
        lib.optionals config.mobile.development.voiceAudio [
          # Voice services must register before the stage-1 module tree is gone.
          "q6cvp"
          "q6cvs"
          "q6mvm"
          "q6voice_dai"
        ]
        ++ lib.optional config.mobile.development.voiceHostPCM "q6voice_pcm"
        ++ [
          # CPU frequency policies need the EPSS L3 interconnect provider.
          # Load it before a battery hold, rather than stage-2 coldplug.
          "icc_osm_l3"
          # qcom_pon populates the PMIC power-key/resin children. Stage 2 has no
          # module tree, so load the parent while the stage-1 closure is mounted.
          "qcom_pon"
          "phy_qcom_qmp_pcie"

          # QCA6390 shared power sequencing, QRTR-over-MHI transport, PCIe,
          # Wi-Fi, and Bluetooth must bind in dependency order while the stage-1
          # closure is still mounted; stage 2 deliberately has no module tree.
          "pwrseq_qcom_wcn"
          "pci_pwrctrl_pwrseq"
          # Register the stock-semantics EFS client before the MHI PCI
          # controller can enumerate and bind its dedicated channel.
          "mhi_efs"
          "qrtr_mhi"
          "ath11k_pci"
          "hci_uart"

          "fsa4480"
          "i2c_qcom_geni"
          "phy_qcom_qmp_combo"
          "phy_qcom_qmp_ufs"
          "phy_qcom_snps_femto_v2"
          "qcom_pmic_tcpm"
          # SMB5 needs this IIO provider before an initrd battery hold. Waiting
          # for stage-2 coldplug leaves its input disabled after deferred probe.
          "qcom_spmi_adc5"
          "qcom_smbx"
          "qcom_refgen_regulator"
          "qcom_usb_vbus_regulator"
          # Stage 2 intentionally has no kernel module tree. Preload UAS so a
          # docked USB 3 SSD can bind after switch-root; bulk-only usb-storage is
          # built in and remains the enclosure fallback.
          "uas"
          "s6sy761"
          "tfa9872"
          "ufs_qcom"
        ];
    };
    bootConfig.storage.internal = "/dev/disk/by-path/platform-1d84000.ufshc";
  };

  # This kernel keeps the firewall and bridge stacks modular. Mobile NixOS'
  # generic structured configuration currently promotes these options to
  # built-ins as a workaround for non-modular kernels; preserve the coherent
  # upstream module graph instead.
  mobile.kernel.structuredConfig = [
    (
      helpers: with helpers; {
        BACKLIGHT_CLASS_DEVICE = lib.mkForce yes;
        BRIDGE = lib.mkForce module;
        BRIDGE_NETFILTER = lib.mkForce module;
        CEC_CORE = lib.mkForce yes;
        CHARGER_QCOM_SMB2 = module;
        CPU_IDLE = yes;
        CPU_IDLE_GOV_LADDER = yes;
        CPU_IDLE_GOV_MENU = yes;
        DT_IDLE_GENPD = yes;
        DT_IDLE_STATES = yes;
        ARM_PSCI_CPUIDLE = yes;
        ARM_PSCI_CPUIDLE_DOMAIN = yes;
        DRM = lib.mkForce yes;
        DRM_CLIENT_LIB = lib.mkForce yes;
        DRM_CLIENT_SELECTION = lib.mkForce yes;
        DRM_DISPLAY_DP_AUX_BUS = lib.mkForce yes;
        DRM_DISPLAY_HELPER = lib.mkForce yes;
        DRM_EXEC = lib.mkForce yes;
        DRM_GPUVM = lib.mkForce yes;
        DRM_KMS_HELPER = lib.mkForce yes;
        DRM_MSM = lib.mkForce yes;
        DRM_PANEL_SAMSUNG_AMB655UV01 = lib.mkForce yes;
        DRM_PANEL_ORIENTATION_QUIRKS = lib.mkForce yes;
        DRM_SCHED = lib.mkForce yes;
        IP6_NF_IPTABLES = lib.mkForce module;
        MEDIA_TUNER = lib.mkForce yes;
        NETFILTER_XT_MATCH_HASHLIMIT = lib.mkForce module;
        NETFILTER_XT_MATCH_PHYSDEV = lib.mkForce module;
        NETFILTER_XT_MATCH_SOCKET = lib.mkForce module;
        NFT_BRIDGE_META = lib.mkForce module;
        NFT_BRIDGE_REJECT = lib.mkForce module;
        NFT_REJECT = lib.mkForce module;
        NFT_REJECT_IPV4 = lib.mkForce module;
        NFT_REJECT_IPV6 = lib.mkForce module;
        NFT_REJECT_NETDEV = lib.mkForce module;
        NFT_SOCKET = lib.mkForce module;
        NFT_TPROXY = lib.mkForce module;
        NF_TABLES_BRIDGE = lib.mkForce module;
        NF_TPROXY_IPV6 = lib.mkForce module;
        # Linux 7.1 makes PREEMPT_VOLUNTARY unavailable on arm64 because
        # ARCH_HAS_PREEMPT_LAZY is selected. Use the low-latency successor.
        PREEMPT_LAZY = yes;
        PREEMPT_VOLUNTARY = lib.mkForce no;
        QCOM_LLCC = lib.mkForce yes;
        QCOM_MDT_LOADER = lib.mkForce yes;
        QCOM_OCMEM = lib.mkForce yes;
        QCOM_UBWC_CONFIG = lib.mkForce yes;
        SND_SOC_HDMI_CODEC = lib.mkForce yes;
        SND_SOC_TFA9872 = module;
        # Hotplug USB DACs after the stage-1 module tree has gone away.
        SND_USB_AUDIO = yes;
        SND_USB_AUDIO_MIDI_V2 = no;
        SND_SOC_USB = no;
        TOUCHSCREEN_S6SY761 = module;
        # Docked builder mode uses USB 3 SSD enclosures. Keep bulk-only
        # usb-storage as a fallback while enabling queued UAS transport.
        USB_UAS = module;
      }
    )
  ];

  hardware.enableRedistributableFirmware = true;
  environment.systemPackages = [
    saharaLoader
    efsVerifier
  ];

  mobile.system.type = "android";
  mobile.system.android = {
    ab_partitions = true;
    bootimg = {
      dtb = "${kernelPackage}/dtbs/qcom/sm8250-oneplus-instantnoodle.dtb";
      dtb_offset = "0x0000000001f00000";
      header_version = "2";
      flash = {
        offset_base = "0x00000000";
        offset_kernel = "0x00008000";
        offset_ramdisk = "0x01000000";
        offset_second = "0x00000000";
        offset_tags = "0x00000100";
        pagesize = "4096";
      };
    };
  };

  boot.kernelParams = [
    # Keep only parameters consumed by this kernel or Mobile NixOS. Android
    # init properties and downstream-only module options waste the limited
    # command-line space needed for the bootloader's AVB metadata.
    "cgroup.memory=nokmem,nosocket"
    "clk_ignore_unused"
    "loop.max_part=7"
    "msm.handoff_preserve=1"
    "pd_ignore_unused"
    "reboot=panic_warm"
    "regulator_ignore_unused"
    "swiotlb=2048"
  ];

  mobile.usb = {
    mode = "gadgetfs";
    idVendor = "18D1";
    idProduct = "D001";
    gadgetfs.functions = {
      adb = "ffs.adb";
      mass_storage = "mass_storage.0";
      rndis = "rndis.usb0";
    };
  };
}
