# OnePlus 8 Android-independence inventory

Source audit: 2026-10-19. This describes the current development port, with shared services in the public `nixos-instantnoodle` companion configuration.
It is a preservation and provisioning inventory, **not a partition deletion
script or a complete public installer**. Keep the existing OEM firmware and
unlocked bootloader; replacing ABL or adding U-Boot is outside this work.

Removing Android means retiring its OS and user-data storage. It does not mean
removing Qualcomm/OnePlus firmware, trusted applications or handset calibration.
Linux-owned copies already supply many services. A missing public extraction
recipe does not imply that Android must run for that service to function.

## Runtime inputs and acquisition gaps

| Component | Current Linux input | What must be preserved or completed |
| --- | --- | --- |
| Boot, power and trusted execution | Retained OEM boot chain, TEE and board firmware; Mobile NixOS kernel and stage 1 | Preserve the exact working OEM set, board records and secure storage. Unlock/relock and firmware upgrades can change key usability; none is part of Android removal. |
| GPU, Wi-Fi, Bluetooth and SM8250 remote processors | Immutable device firmware package, defined in `devices/oneplus-instantnoodle/firmware/default.nix` | `export-platform` acquires 56 fixed stock files from pinned modem, Bluetooth and resolved vendor images. The two Bluetooth files and GPU GMU match the current package; other compared versions differ. Finish logical-image acquisition, split-image/board-data conversion, runtime version selection and qualification before substituting the stock set. Do not mistake a shared blob for per-device calibration. |
| SDX55 boot and SLPI | Private firmware input, copied into Linux firmware lookup paths | `export` reproduces the accepted 15 SDX55 and 23 SLPI generic files. Keep this firmware revision paired with the qualified driver and sensor SMEM layout. |
| Modem runtime and subscriber state | Separate runtime firmware input and EFS service | `export-modem-runtime` reproduces all five accepted RF/MCFG files from the pinned stock modem FAT image. EFS/NV is handset-specific and remains outside the generic package. Preserve the physical EFS partitions and the qualified EFS service's private state; generic firmware is not a replacement for them. |
| AudioPD call-audio libraries | Provisioned `/var/lib/oneplus8-audio-pd/root` | `export-audio-pd` reproduces all four accepted files. `export-android-inputs` extracts its accepted AVS input directly from the pinned resolved vendor image; `acquire-android-images` materializes the qualified logical/persistent-snapshot view offline. `oneplus8-provision-audio-pd` verifies and installs the result without an Android mount. |
| Voice topology and calibration | Private, hash-pinned `oneplus8-voice-calibration-v1.tar.xz`, compiled into the voice helper | `export-voice-calibration` regenerates the three accepted headers and their exact private archive from the pinned resolved ODM Global/Speaker ACDB files. Unknown versions and offloaded parameters fail closed. Preserve original sources and per-handset state. These generic factory-derived tables contain no subscriber identities; do not generalize that to every calibration file. |
| Motion, light, proximity and compass | `/var/lib/oneplus8-sensors`, prepared by `oneplus8-provision-sensors` | `export-sensors` acquires the exact registry and configuration inputs from this handset's clean offline persist image and a pinned stock vendor image. Per-image/file hashes remain in its private receipt. The existing provisioner refuses replacement; fresh installation/runtime qualification and custody of the correct handset's bundle remain required. The runtime does not mount Android `persist`. |
| Optical fingerprint | `/var/lib/oneplus8-fingerprint-development/{firmware,state}`, fprintd state and handset-local credentials | `export-android-inputs` reads the nine accepted G5 files directly from the pinned resolved ODM image; `export-fingerprint` produces the firmware bundle from that output. `acquire-android-images` covers the qualified embedded persistent-snapshot layout. Private calibration provisioning remains separate. Preserve this sensor's calibration, Linux enrollments and Gatekeeper state; never use another handset's calibration or credentials. |
| Camera focus and shading | Shared processing profiles plus per-module factory focus and shading data supplied by owner configuration | Retain the original EEPROM-derived evidence and generate the correct per-handset inputs. Do not use another phone's lens bounds or shading table. No Android userspace runs in the current camera pipeline. |
| Encrypted root and automatic unlock | LUKS image, Keymaster material, stage-1 configuration and an independent password slot | Back up the LUKS header and owner recovery material privately. Physically exercise password entry with automatic release unavailable before removing the old recovery route. An unlocked bootloader does not authenticate the code requesting automatic key release. |
| Desktop, apps and user services | Nix closures plus Linux user/state directories | Package a lean public companion configuration with owner values supplied separately. Preserve user data and match tested source pins; extraction tools are optional workstation dependencies, not mandatory phone packages. |

The current shared implementations are named `sdx55-modem`, `audio-pd`,
`sensors`, `camera`, `encrypted-root` and `oneplus8-fingerprint-development`.
Their private provisioning inputs are separate from the Mobile NixOS firmware
package. The private companion configuration is not a public installation
dependency contract until those modules and acquisition steps are exported.

## Partition disposition

This is conservative classification, not a universal GPT layout. Before a
storage migration, record the target phone's exact partition geometry and
dependencies and build a reviewed allowlist of changes. Unlisted partitions
default to **keep**.

| Class | Disposition |
| --- | --- |
| OEM boot/TEE/board firmware, including ABL, XBL, XBL_CONFIG, TZ, HYP, AOP, Keymaster and their applicable slots | Keep the working set. Do not repurpose space based on an Android-looking name. |
| Boot/recovery slots and boot-selection metadata | Keep until an exact new boot/recovery layout is independently qualified. “Android B removed” is not permission to erase `boot_b` or recovery. |
| Modem and DSP firmware partitions | Keep through this milestone even where Linux has exported copies; future removal requires a separate dependency and recovery decision. |
| `persist`, EFS/NV partitions, `modemst1`, `modemst2`, `fsg`, `fsc`, board/configuration records, secure state and RPMB | Keep intact and preserve appropriate private backups. RPMB and device-bound keys are not restored by copying a generic partition image. |
| Linux backing filesystem, LUKS image/header, generation images, private firmware/calibration and Linux user data | Preserve and verify before any resize or move. Remove plaintext rollback copies only under the separate encrypted-data cleanup plan. |
| Android OS logical volumes in `super`, and Android `userdata` | Candidates for later reclamation after all required files have independent, verified acquisition/provisioning paths and recovery has passed. No reclamation is authorized by this inventory. |
| Android encryption/snapshot metadata | Keep until exact snapshot, logical-volume and boot dependencies are resolved in the migration plan. Do not infer that unused userspace means unused metadata. |

## Completion evidence required

1. Each enabled hardware path has a source manifest, a tested acquisition step,
   and a Linux-owned runtime destination. Check service mount namespaces as well
   as the host mount table; a clean snapshot alone is not proof of every path.
2. Private backups cover calibration, firmware originals, EFS/NV, boot/GPT,
   encrypted root and independent recovery material, with verified custody.
3. Independent password boot and USB recovery work with the installed Linux
   image unavailable. Accepted generation rollback tests are reused unless the
   implementation changes.
4. A fresh provision reproduces the intended lean configuration without copying
   another handset's private state. Builds and source manifests alone do not
   establish physical hardware acceptance.
5. A device-specific migration is reviewed and qualified on the test handset
   before the second phone. Check the retained call/data, input, camera and
   recovery paths after that actual storage change.

Spontaneous reset investigation and modem recovery remain operational work.
Keep bootable Android while it remains useful for the planned hardware
comparisons, calibration and reverse engineering; portable extraction can
progress independently of the decision to reclaim its space.
Full suspend, NFC, auxiliary cameras, ABL replacement and owner verified boot
are separate milestones rather than implicit prerequisites for deleting Android.
