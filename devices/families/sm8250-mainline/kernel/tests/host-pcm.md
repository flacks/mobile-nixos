# CVP host PCM development

Patches 0090 and 0091 provide the event and packet foundations for a host PCM
bridge. They are not selected in `kernel/default.nix` yet. There is no mapped
buffer owner, ALSA/PipeWire endpoint or qualified Bluetooth modem speech.

The wire reference is the [pinned OnePlus SM8250 GPL audio
driver](https://github.com/OnePlusOSS/android_vendor_qcom_opensource_audio_kernel_sm8250/tree/a66ddbf7203bd7d88f17472175db72b70b19cd2f).
`include/dsp/q6voice.h` defines start `0x11339`, stop `0x1100b`, push `0x1133a`
and notify `0x1133b`. `asoc/msm-pcm-host-voice-v2.c` supplies the buffer/cache
contract and VoiceMMode1 RX capture / TX playback reference.

Run from the Mobile NixOS repository:

```sh
python3 -B devices/families/sm8250-mainline/kernel/tests/q6voice-event-test.py
python3 -B devices/families/sm8250-mainline/kernel/tests/q6cvp-host-pcm-test.py
python3 -B devices/families/sm8250-mainline/kernel/tests/q6cvp-media-test.py
```

The first two tests also accept `--source /path/to/patched/kernel` and
`--work-dir /path/to/writable/build`. Their default temporary workspace is
`/dev/shm`; a Nix build must pass its own build directory for linker purity.
The compiler comes from `CC`, or `cc` if unset.

The event test executes the actual common-session implementation. It checks
packet identity and exact payload size, callback removal with real locks, and a
push during an actual command transaction whose mutex remains held. The push
must neither wait for nor complete that command. The wire test uses literal
stock protocol bytes for packed start/push layouts and checks invalid taps,
rates, masks, buffer sizes, alignment and transport errors.

Native verification must use the exact kernel configuration, full
`Module.symvers`, ARM64 toolchain and persistent ccache. Compile the common
module and all five voice ABI consumers through Kbuild, require clean modpost,
and check the new exports and vermagic. `modules_prepare` alone cannot supply
the complete symbol table. The session structure changes: never replace these
shared modules live. Integration requires a complete kernel/image and reboot.

Before a hardware trial, implement and check these remaining contracts:

- Own and validate the mapped range for every DSP address. Initialize and
  synchronize input padding as well as the reported frame: a 320-byte 8 kHz
  frame needs at least 384 bytes for 128-byte DSP block reads.
- Copy notification payloads before queuing work. Remove the listener, drain
  work, then release the session and cookie.
- Keep mapped buffers until acknowledged PCM stop and CVD unmap. A missing
  reply or reset does not establish safe release; retain uncertain ownership.
- Confirm TX replacement versus mixing and RX placement relative to volume
  and mute. Qualify the real headset speech path and disconnect fallback.
- Restrict access to the active call. Keep audio in memory and retain only
  aggregate state/timing diagnostics.
