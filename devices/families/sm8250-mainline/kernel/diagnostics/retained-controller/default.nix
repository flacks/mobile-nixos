# Retained-controller composition; sealed diagnostics may bind an exact build.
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
  tests = release.fixtures ../../linux-7.3/tests/retained-controller.patch (builtins.path {
    path = ./.;
    name = "retained-controller-tests";
    filter = path: type: type == "directory" || lib.hasSuffix ".c" path || lib.hasSuffix ".py" path;
  });
in
assert import ../../recovery/baseline.nix { inherit kernel lib expectedKernelDrv; };
assert kernel.system == "aarch64-linux";
assert builtins.length compilerFlags == 1 && lib.hasInfix "ccache" compiler;
kernel.overrideAttrs (old: {
  preConfigure = ''
    # Fail before Kbuild unless this is native ARM with the persistent cache.
    test "$(uname -m)" = aarch64
    test -x ${lib.escapeShellArg compiler}
    test -d /var/cache/ccache
    test -w /var/cache/ccache
    stat -c 'retained build ccache: %a %U %G' /var/cache/ccache
    ${lib.escapeShellArg compiler} --version
    CCACHE_DIR=/var/cache/ccache ${buildPackages.ccache}/bin/ccache --show-stats
  ''
  + (old.preConfigure or "");
  postPatch = (old.postPatch or "") + ''
    patch -p1 --fuzz=0 < ${release.patch ./retained-controller.patch}
    HOST_CC=${buildPackages.stdenv.cc}/bin/cc \
      ${python3}/bin/python3 -B ${tests}/test.py "$PWD"
    printf '%s\n' 'CFLAGS_probe.o += -Werror' >> drivers/pci/Makefile
    printf '%s\n' 'CFLAGS_main.o += -Werror' >> kernel/power/Makefile
    printf '%s\n' 'CFLAGS_pcie-qcom.o += -Werror' >> drivers/pci/controller/dwc/Makefile
    printf '%s\n' 'CFLAGS_pci_generic.o += -Werror' >> drivers/bus/mhi/host/Makefile
    printf '%s\n' 'CFLAGS_init.o += -Werror' 'CFLAGS_main.o += -Werror' 'CFLAGS_pm.o += -Werror' >> drivers/bus/mhi/host/Makefile
  '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    grep -qx 'CONFIG_PCIE_QCOM=y' "$buildRoot/.config"
    grep -qx 'CONFIG_CRYPTO_LIB_SHA256=y' "$buildRoot/.config"
  '';
})
