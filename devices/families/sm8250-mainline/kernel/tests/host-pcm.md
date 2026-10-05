# CVP host PCM development

Patches 0090–0094 provide event dispatch, stock PCM packets, a DMA buffer owner,
active-session client attachment and TX completion reporting. They are selected
only by `mobile.development.voiceHostPCM`, which defaults to false and requires
`voiceAudio`. The owner is preloaded in stage 1 and the native lifecycle tests
run before the complete kernel build. An experimental out-of-tree ALSA endpoint is developed
in the phone configuration repository; PipeWire policy and live Bluetooth modem
speech remain unfinished.

The wire reference is the [pinned OnePlus SM8250 GPL audio
driver](https://github.com/OnePlusOSS/android_vendor_qcom_opensource_audio_kernel_sm8250/tree/a66ddbf7203bd7d88f17472175db72b70b19cd2f).
`include/dsp/q6voice.h` defines start `0x11339`, stop `0x1100b`, push `0x1133a`
and notify `0x1133b`. `asoc/msm-pcm-host-voice-v2.c` supplies the buffer/cache
contract and VoiceMMode1 RX capture / TX playback reference.

Run from the Mobile NixOS repository:

```sh
python3 -B devices/families/sm8250-mainline/kernel/tests/q6voice-event-test.py
python3 -B devices/families/sm8250-mainline/kernel/tests/q6cvp-host-pcm-test.py
python3 -B devices/families/sm8250-mainline/kernel/tests/q6voice-pcm-test.py
python3 -B devices/families/sm8250-mainline/kernel/tests/q6voice-client-test.py
python3 -B devices/families/sm8250-mainline/kernel/tests/q6cvp-media-test.py
```

The first four tests also accept `--source /path/to/patched/kernel` and
`--work-dir /path/to/writable/build`. Their default temporary workspace is
`/dev/shm`; a Nix build must pass its own build directory for linker purity.
The compiler comes from `CC`, or `cc` if unset.

The event test executes the actual common-session implementation. It checks
packet identity and exact payload size, callback removal with real locks, and a
push during an actual command transaction whose mutex remains held. The push
must neither wait for nor complete that command. The wire test uses literal
stock protocol bytes for packed start/push layouts and checks invalid taps,
rates, masks, buffer sizes, alignment and transport errors.

The DMA-owner test executes the actual implementation with synthetic DMA,
IOMMU, APR, reset and workqueue boundaries. Its 39 cases include allocation and
mapping failures, exact CVD map bytes, copied notifications, returned-address
bounds, duplicate queued completions, padded input initialization, timed-out
map/start/stop/unmap, resets at device-lock boundaries, callback cancellation
and release retry. Fifty deterministic callback/drain interleavings prove
teardown waits for an active callback. ASan/UBSan run on the host and native
ARM builder. Expected
quarantine cases deliberately retain resources until process exit; leak
detection is disabled and explicit allocation/module/device counters assert
retention and balanced successful release.

The owner pins its DMA device and both implementation/endpoint modules. Create
allocates two pages and maps them locally without publishing to firmware.
Start publishes a 4 KiB data mapping, then requests RX capture and TX playback.
Each returned buffer is claimed at notification ingress and carries the
publication epoch into deferred work. A duplicate cannot claim a newly reused
buffer. The owner synchronizes 384/768-byte footprints for 8/16 kHz frames,
including initialized padding; the reported input frame stays 320/640 bytes.

The caller must qualify the DMA device and DSP address tag and retain borrowed
MVM/CVP sessions until destroy succeeds. Destroy stops ingress, drains work and
detaches callbacks even if a firmware command fails. Published mappings remain
pinned until acknowledged PCM stop and CVD unmap. Reset, unknown map handles or
changed IOMMU ownership require quarantine. Retrying destroy after a lost stop
or unmap acknowledgement is supported; restarting a detached owner is not.
The experimental endpoint turns owner faults into stopped ALSA streams and
preserves the quarantined owner/session lifetime.

Patch 0093 lends configured MVM/CVP sessions to a client only after voice
startup. It pins the client module and drains it before MVM stop or calibration
and session release. A failed start with a cookie also receives stop; callbacks
must drain even when releasing DSP resources fails. Failed release quarantines
the client and all sessions. Calls without a registered client keep the
existing path. Nine actual-C cases exercise registration, ordering, module
ownership, failed startup/teardown, calibration coexistence and the absent
client. Real callback threads must finish before mocked MVM shutdown.

Patch 0094 reports a previously submitted TX buffer only when its valid INPUT
return arrives. Filling the next frame is not playback completion. The ALSA
endpoint keeps queued and completed offsets separate, allowing a short final
tail to drain without racing its submission against close. A combined test in
the endpoint package executes both actual implementations: the DSP consumes the
tail, completion wakes an immediate close, and cancellation prevents the next
push while releasing resources after work drains.

Native verification must use the exact kernel configuration, full
`Module.symvers`, ARM64 toolchain and persistent ccache. Compile the common
module, all five voice ABI consumers and the PCM owner through Kbuild, require
clean modpost, and check the new exports and vermagic. `modules_prepare` alone cannot supply
the complete symbol table. The session structure changes: never replace these
shared modules live. Integration requires a complete kernel/image and reboot.

Patch 0095 gives each DMIC mux's hardware ZERO selection an internal DAPM
signal source. Without that route, isolating the phone microphone powers down
the TX decimator and stops host PCM transmit requests even with the modem gate
enabled. A same-pair local DMIC1 / ZERO / DMIC1 comparison measured 16 kHz TX,
stalled TX with the decimator off, then recovered 16 kHz TX without a call.
The patch is selected only with the host PCM development option.

`lpass-tx-zero-test.py --source /path/to/lpass-tx-macro.c` checks all three AIFs
and eight decimators against the reconstructed source. ZERO must remain an
internal source on both ordinary and fully routed cards, without a physical
microphone dependency; disabling the mixer must still disconnect every input.
The graph check and native Kbuild do not prove hardware silence or pacing.
Qualify direct ZERO startup, DMIC / ZERO transitions, zero-valued native capture,
and post-close power-down before enabling this route automatically.

Before a hardware trial, implement and check these remaining contracts:

- Select the client/owner patches in a complete kernel and image, and integrate
  the experimental ALSA endpoint with paired PipeWire call policy.
- Qualify the live DMA device, address tag, notification pacing and reset
  handling. Host mocks and native compilation do not prove DSP acceptance.
- Confirm TX replacement versus mixing and RX placement relative to volume
  and mute. Qualify the real headset speech path and disconnect fallback.
- Restrict access to the active call. Keep audio in memory and retain only
  aggregate state/timing diagnostics.
