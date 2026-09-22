{ lib }:
let
  # Inspect the actual package arguments without realizing a kernel.
  arguments = {
    inherit lib;
    buildPackages = {
      python3 = "/python";
      kmod = "/kmod";
    };
    fetchFromGitHub = _: "/source";
    kernelBuilder = attrs: attrs;
  };
  default = import ../default.nix arguments;
  disabled = import ../default.nix (arguments // { mhiResumeTracing = false; });
  enabled = import ../default.nix (arguments // { mhiResumeTracing = true; });
  trace = ../patches/0068-bus-mhi-trace-embedded-resume-state.patch;
in
assert !(builtins.elem trace default.patches);
assert disabled == default;
assert enabled.patches == default.patches ++ [ trace ];
assert builtins.removeAttrs enabled [ "patches" ] == builtins.removeAttrs default [ "patches" ];
{
  defaultDisabled = true;
  onlyAddsTracePatch = true;
  unrelatedBuildArgumentsUnchanged = true;
}
