{ lib }:
let
  arguments = {
    inherit lib;
    buildPackages = {
      python3 = "/python";
      kmod = "/kmod";
    };
    fetchFromGitHub = _: "/source";
    kernelBuilder = attrs: attrs;
    voiceAudio = true;
  };
  default = import ../default.nix arguments;
  disabled = import ../default.nix (arguments // { voiceHostPCM = false; });
  enabled = import ../default.nix (arguments // { voiceHostPCM = true; });
  invalid = builtins.tryEval (
    import ../default.nix (
      arguments
      // {
        voiceHostPCM = true;
        voiceAudio = false;
      }
    )
  );
  patches = [
    ../patches/0090-ASoC-qdsp6-voice-session-events.patch
    ../patches/0091-ASoC-qdsp6-cvp-host-pcm-packets.patch
    ../patches/0092-ASoC-qdsp6-host-pcm-buffer-owner.patch
    ../patches/0093-ASoC-qdsp6-voice-session-clients.patch
    ../patches/0094-ASoC-qdsp6-host-pcm-playback-completion.patch
    ../patches/0095-ASoC-codecs-lpass-tx-clocked-zero.patch
  ];
in
assert disabled == default;
assert enabled.patches == default.patches ++ patches;
assert !(invalid.success);
assert
  builtins.removeAttrs enabled [
    "patches"
    "preBuild"
  ] == builtins.removeAttrs default [
    "patches"
    "preBuild"
  ];
assert lib.hasInfix "q6voice-client-test.py" enabled.preBuild;
assert lib.hasInfix "q6voice-pcm.o" enabled.preBuild;
assert lib.hasInfix "lpass-tx-zero-test.py" enabled.preBuild;
{
  defaultDisabled = true;
  requiresVoiceAudio = true;
  selectsCompleteProtocolAndOwner = true;
  nativeLifecycleTestsEnabled = true;
  unrelatedBuildArgumentsUnchanged = true;
}
