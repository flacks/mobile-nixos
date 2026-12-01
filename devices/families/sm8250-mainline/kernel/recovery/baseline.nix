# Exact diagnostic packets retain their build identity. Normal composition is
# qualified against the pinned source and the contracts exercised by the native
# source suites; optional app/configuration choices need not share a drv hash.
{
  kernel,
  lib,
  expectedKernelDrv ? null,
}:
let
  features = [
    "embeddedMhiAsyncRecovery"
    "embeddedMhiResumePolling"
    "qcomPcieControllerRebind"
    "sdx55ResetSequence"
    "sdx55D3hotShutdown"
    "mhiResumeRegisterValidity"
    "qrtrMhiResumeLifecycle"
  ];
in
if expectedKernelDrv != null then
  kernel.drvPath == expectedKernelDrv
else
  kernel.system == "aarch64-linux"
  &&
    toString kernel.src == {
      "7.1.9" = "/nix/store/61n56xm0f99hn5rzpl9nhj77malkcmzq-source";
      "7.3.7" = "/nix/store/0vhcr475jcpl06s05nbxwbim3j9aajyi-source";
    }
    .${kernel.version} or null
  && lib.all (feature: kernel.features.${feature} or false) features
