# Retained-controller kernel composition, restricted to the qualified baseline.
{
  kernel,
  lib,
  python3,
  buildPackages,
  expectedKernelDrv ? null,
}:
let
  release = import ../../linux-7.3 { version = kernel.version; inherit lib buildPackages; };
  compilerFlags = builtins.filter (lib.hasPrefix "CC=") kernel.makeFlags;
  compiler = lib.removePrefix "CC=" (builtins.head compilerFlags);
  tests = release.fixtures ../../linux-7.3/tests/operational-modem.patch (builtins.path {
    path = ./.;
    name = "operational-modem-tests";
    filter =
      path: type:
      type == "directory"
      || lib.hasSuffix ".c" path
      || lib.hasSuffix ".py" path
      || lib.hasSuffix ".json" path;
  });
  oldTests = release.fixtures ../../linux-7.3/tests/retained-controller.patch (builtins.path {
    path = ../../diagnostics/retained-controller;
    name = "retained-controller-compatibility-tests";
    filter = path: type: type == "directory" || lib.hasSuffix ".c" path || lib.hasSuffix ".py" path;
  });
in
assert import ../baseline.nix { inherit kernel lib expectedKernelDrv; };
assert kernel.system == "aarch64-linux";
assert builtins.length compilerFlags == 1 && lib.hasInfix "ccache" compiler;
kernel.overrideAttrs (old: {
  passthru = (old.passthru or { }) // {
    features = (old.passthru.features or { }) // {
      operationalModemRecovery = true;
      operationalPmicReset = true;
      wwanCloseOwnership = true;
    };
  };
  preConfigure = ''
    test "$(uname -m)" = aarch64
    test -x ${lib.escapeShellArg compiler}
    test -d /var/cache/ccache
    test -w /var/cache/ccache
    stat -c 'operational modem ccache: %a %U %G' /var/cache/ccache
  ''
  + (old.preConfigure or "");
  postPatch = (old.postPatch or "") + ''
    patch -p1 --fuzz=0 < ${release.patch ./recovery.patch}
    patch -p1 --fuzz=0 < ${release.patch ./wwan-close.patch}
    export HOST_CC=${buildPackages.stdenv.cc}/bin/cc
    export MHI_COMPAT_TESTS=${oldTests}
    ${python3}/bin/python3 -B ${oldTests}/test.py "$PWD"
    ${python3}/bin/python3 -B ${tests}/test.py "$PWD" \
      --workdir "$NIX_BUILD_TOP/operational-epoch"
    ${python3}/bin/python3 -B ${tests}/test.py "$PWD" \
      --suite buffer --workdir "$NIX_BUILD_TOP/operational-buffer"
    for suite in header-scope controller controller-offline lifecycle channels clients client-remove efs-close wwan-close runtime irqs fence shutdown contexts quiescence generation-race bhi drain controller-retirement owner-frame recovery-action normal-start mission-ready pci-errors async-start admin-guards lifetime-pin dma-transactions dma-admission state-queue irq-registration pci-resources producers driver-teardown owner-invalidation pm-callbacks first-start bootstrap-frame private-probe current-start start-recovery-chain shutdown-action control probe-selection control-chain; do
      ${python3}/bin/python3 -B ${tests}/test-$suite.py "$PWD" \
        --workdir "$NIX_BUILD_TOP/operational-$suite"
    done
  '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    grep -qx 'CONFIG_PCIE_QCOM=y' "$buildRoot/.config"
    grep -qx 'CONFIG_TREE_SRCU=y' "$buildRoot/.config"
  '';
})
