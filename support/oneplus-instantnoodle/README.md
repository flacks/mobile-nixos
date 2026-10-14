# OnePlus 8 owner tools

These tools work independently of any personal NixOS configuration. They cover
read-only boot-policy inspection and a bounded part of owner-supplied firmware
acquisition. They do not flash, unlock, relock, repartition, enroll keys, or reboot.
No proprietary firmware or device identifiers are included in this directory.

## Inspect a running phone

Run with Python 3.11 or newer and permission to read the block devices:

```sh
sudo python3 oneplus8_oem.py probe > boot-policy.json
```

From a workstation with an already trusted SSH connection:

```sh
ssh phone 'sudo -n python3 - probe' < oneplus8_oem.py > boot-policy.json
```

Use the installed Python path if the target's `sudo` PATH does not include it.
The probe requires the `oneplus,instantnoodle` and `qcom,sm8250` device-tree
compatibles. It does not independently establish the retail SKU or detect every
possible stock Android device-tree spelling. An already locked handset may not
provide this access: the probe is not a method for obtaining it.

Nix callers can package this optional tool with
`pkgs.callPackage ./support/oneplus-instantnoodle { }`, using their pinned
Nixpkgs. Its `oneplus8-owner-tools` command accepts the same subcommands. The
package runs all tests, including real FAT and ext4 cases, during its build. Nothing
here automatically adds the tool or its export dependencies to phone profiles.

The JSON contains filtered public boot fields, full partition digests for both
ABL/XBL/XBL_CONFIG slots, and only bit 0 of the final FRP byte. It does not export
the FRP partition, full boot arguments, host name, serial, IMEI, SIM identifiers,
NV, calibration, root keys, or efuse contents. Missing/inconsistent project
identity or an unknown ABL digest produces an unknown result for that predicate.
An acquisition error exits unsuccessfully without a partial report.

The following distinctions matter:

| Observation | What it establishes |
| --- | --- |
| Known full ABL digest | The reviewed executable's identity, including padding |
| Runtime `androidboot.prj_version` | The project value used by the current ABL's project predicate |
| FRP eligibility bit | The current stored OEM-unlock eligibility bit |
| `token_required_in_traced_predicate: false` | That one traced predicate skips the token check |
| Matching signing model/root in archived firmware | Embedded signing-chain consistency; not hardware fuse policy |

Neither token exemption nor an eligibility bit proves that an unlock will
complete, that replacement firmware will boot, or that owner-signed AVB is
enforced. Both transition/replacement qualification fields deliberately remain
false. These tools expose no executable transition workflow.

### Verified policy differences

Seven complete 8 MiB ABL identities are catalogued in the script. Four newer
images check runtime projects **19855, 19861, 19863 and 20809**. Project 19821
skips that predicate. Two older carrier images identify as `instantnoodlet` and
reach their product-token check. The signed older global image identifies as
`instantnoodle` and skips that product-token check.

Live checks on two development handsets on 2026-10-08 found different runtime
projects, **19821 and 19855**, despite identical ABL/XBL/XBL_CONFIG digests and
enabled FRP eligibility. Firmware filenames and signing MODEL_ID=19821 therefore
cannot select a universal IN2017 unlock recipe.

The older global ABL initializes its project record through SMEM item **136**,
requesting 92 bytes, and parses the leading ASCII project string. The current ABL
requests item **135**, 100 bytes, and reads the project integer at offset 4.
Retained older XBLs request 96 or 128 bytes for item 136 and 256 bytes for item
135. These are separate records. Differences are a compatibility question, not
proof that a mixed set succeeds or fails. No old ABL/current XBL combination has
been physically qualified by this work.

The old ABL can reconstruct the legacy project string from a saved device-info
field at offset `0x9cc`; its six-row table includes 19855. Its verified-boot
protocol GUID also exists in the current XBL. These facts narrow the next checks,
but do not prove that the stored record and full protocol semantics are compatible.
The old ABL's device-info initialization reads 2,520 bytes and can write defaults
if the stored `ANDROID-BOOT!` header does not match. **Do not assume that merely
booting the old candidate is read-only.** Preserve the device-info/TEE state and
qualify initialization before any candidate boot, as well as before unlock.

## Export the qualified generic stock firmware

The exporter requires Linux, Python 3.11 or newer and `mtools`. It accepts only the
536,870,912-byte stock `modem_b` image with SHA-256
`37c8b68992f843f5eecf7b488b25cc56a4c45b6a17e31eb521d870af612a7227`.
Unknown revisions fail before creating an output directory. Adding support for
another revision requires independent review of its contents and a new manifest;
do not bypass the digest check by relabelling an image.

An owner who already has privileged access can acquire that image read-only:

```sh
umask 077
mkdir owner-firmware
ssh phone 'sudo dd if=/dev/disk/by-partlabel/modem_b bs=1048576 status=none' \
  > owner-firmware/modem_b.img
python3 oneplus8_oem.py export \
  --modem-image owner-firmware/modem_b.img \
  --output owner-firmware/generic
```

Keep the source image private: it also contains adjacent EFS files. The exporter
opens the source read-only, pins its full size/digest, and invokes `mtype` only for
the fixed FAT paths in `stock-firmware.json`. It validates every output size and
digest and rechecks the source after extraction. Handled errors remove partial
exports; abrupt termination can leave an incomplete directory, which must not
be treated as a release. Existing output directories and symlinks are never reused.

The result contains **15 SDX55 files and 23 SLPI files**, plus a deterministic
manifest. The SLPI set expects SMEM item 130's 4,768-byte/two-hardware-choice
layout. Do not substitute firmware that expects a different sensor layout.
The 38-file set has been re-extracted from a running handset's preserved stock B
partition and checked against the manifest.

This is **not yet all firmware required for the complete port**. AudioPD, G5
fingerprint and stock platform inputs have separate exporters below. Runtime
selection of the stock platform versions, modem runtime configuration and
per-device camera/sensor/audio calibration still need complete provisioning
recipes. Acquisition of Android logical images also remains incomplete. The
[Android-independence inventory](ANDROID-INDEPENDENCE.md) distinguishes current
runtime ownership from these installation gaps. Private calibration and
subscriber state must remain separate from generic firmware. Never collect `modemst1`, `modemst2`,
`fsg`, `fsc`, `persist`, QCN/NV or dumps into a public firmware bundle. Owner
extraction does not establish redistribution permission for proprietary files.

## Export the qualified AudioPD voice files

`export-audio-pd` requires `e2fsprogs` (`debugfs`) as well as Python. It accepts
the 67,108,864-byte stock DSP image with SHA-256
`f529fec691f6d35ce3b763678f1b398f103f84255727ad77103633200058116b`
and the 1,284-byte vendor AVS configuration with SHA-256
`6f8111f6894a4ec59450a3ca170dcace5043f5a5c63ecb11b567a74a9c42ec90`.
The configuration's original path is
`/vendor/etc/acdbdata/adsp_avs_config.acdb`. Preserve the actual file from the
owner's matching vendor image; an ODM symlink to it is not its contents.
Automated acquisition of vendor logical extents and Android snapshot handling
is still pending; this command takes an already acquired configuration file.

```sh
umask 077
ssh phone 'sudo dd if=/dev/disk/by-partlabel/dsp_b bs=1048576 status=none' \
  > owner-firmware/dsp_b.img
python3 oneplus8_oem.py export-audio-pd \
  --dsp-image owner-firmware/dsp_b.img \
  --avs-config owner-firmware/adsp_avs_config.acdb \
  --output owner-firmware/audio-pd
```

The exporter opens both sources read-only, checks their complete size/digests,
uses `debugfs` without write mode or a kernel filesystem mount, and rechecks the
sources afterward. Only the three allowlisted `/adsp/` libraries and AVS
configuration are copied: **four files, 943,844 bytes**. Every output is checked
against `stock-audio-pd.json`. No firmware contents or private input paths appear
in the receipt. A matching generic hash does not authorize redistributing a blob.

`audio-pd/root/` is a private directory tree with read-only files, suitable for
the existing `oneplus8-provision-audio-pd --source /path/to/audio-pd/root` helper
when copied privately with root ownership to the target. The receipt lives
outside that served tree. The exporter does not install or replace live state.
Keep the receipt with the output and check it before provisioning: an abrupt
termination can leave an incomplete directory. Unknown sources fail closed,
and an existing destination is never overwritten.

These are AudioPD runtime files, not the separate voice topology/calibration
tables or this handset's microphone, sensor or fingerprint private state.

## Export the qualified Goodix G5 trusted application

`export-fingerprint` accepts an owner's already extracted ODM directory. Its
fixed source paths are `vendor/firmware/gfp9608.mdt` and segments `gfp9608.b00`
through `gfp9608.b07`. Each of the **nine files, 7,024,944 bytes total**, must
match the accepted G5 version in `stock-fingerprint.json`. The preserved stock
ODM set matches the currently qualified fingerprint service's firmware manifest.
This does not qualify G6 sensors or another trusted-app revision.

```sh
python3 oneplus8_oem.py export-fingerprint \
  --odm-root owner-firmware/extracted/odm \
  --output owner-firmware/fingerprint
```

This command does not walk the ODM tree. It opens only the fixed directories
and nine files, refuses symlinks and nonregular files, verifies all inputs before
creating output, and rechecks their identities afterward. Output is a private
`firmware/` directory with read-only files and a separate receipt. Existing
destinations are never overwritten; handled errors remove partial output.
As with the other exporters, an abrupt termination can leave an incomplete
directory and must not be treated as a successful release.

The exporter does **not** provision a working fingerprint service by itself.
Current Linux setup additionally needs this sensor's private factory files
`gf_persist_unlock.so` and `gf_preprocess_unlock.so`, despite their library-like
names. Preserve those from the same handset through a separate private workflow.
They must not be added to the generic firmware bundle. Existing Linux templates,
Gatekeeper credentials and secure storage are separate state as well; no Android
enrollments or credentials are imported by this exporter.

The supplied ODM tree is an acquisition prerequisite. Raw `super`/logical-volume
and snapshot-aware extraction remains a separate installer task, not something
this file-copy command claims to perform. The accepted blobs stay owner-supplied
and are not committed to this repository or automatically installed on a phone.

## Acquire stock GPU, DSP, Wi-Fi and Bluetooth inputs

`export-platform` reads three complete, digest-pinned images using `mtools` and
`erofs-utils`, without mounting a filesystem or creating device-mapper mappings:

| Input | Bytes | SHA-256 |
| --- | ---: | --- |
| `modem_b` FAT image | 536,870,912 | `37c8b68992f843f5eecf7b488b25cc56a4c45b6a17e31eb521d870af612a7227` |
| `bluetooth_b` FAT image | 1,048,576 | `65708199ba72bddc45231ae38cb765aae989a1844c6a15d0c07b5d33832f2e63` |
| Resolved vendor EROFS image | 960,290,816 | `7dccb4a4f114f6f6c465e9011ce9d0b9eb5cae35e3fe39b196e97136c1a8af3d` |

The vendor input is a standalone logical filesystem image acquired from the
matching owner installation. It is **not** the raw `super` partition or a sparse
Android image. Resolving logical extents and any pending snapshots is still an
acquisition prerequisite; this command does not assume a base extent view is the
current Android filesystem. Unknown images fail before output is created.

```sh
umask 077
ssh phone 'sudo dd if=/dev/disk/by-partlabel/bluetooth_b bs=1048576 status=none' \
  > owner-firmware/bluetooth_b.img
python3 oneplus8_oem.py export-platform \
  --modem-image owner-firmware/modem_b.img \
  --bluetooth-image owner-firmware/bluetooth_b.img \
  --vendor-image owner-firmware/vendor.img \
  --output owner-firmware/platform
```

The output contains **56 files, 26,115,014 bytes**, under `firmware/`: ADSP, CDSP
and Venus metadata/segments; three DSP service descriptions; Wi-Fi firmware and
stock board data; two QCA6390 Bluetooth files; and four GPU/IPA inputs. Fixed
paths and complete input/output hashes are in `stock-platform.json`. The tool
never walks the source filesystems or reads EFS, `persist`, subscriber data,
enrollment or handset calibration. Output directories are private and payloads
read-only. Existing destinations are refused, handled failures remove partial
output, and each held source is checked again before writing the receipt.
An interrupted export without its completion receipt is not usable output.

This is an **acquisition bundle, not a replacement firmware package**. The
receipt deliberately reports `runtime_substitution_qualified: false`. The
October 2026 development port uses a different firmware mix: stock
`a650_gmu.bin`, `htbtfw20.tlv` and `htnv20.bin` match its pinned files exactly,
but the compared SQE, ZAP, IPA and Wi-Fi firmware differ. ADSP/CDSP/Venus remain
in stock split form; the current device configuration requests monolithic
images. Stock `bdwlan.elf` is not a mainline `board-2.bin` container. A separate
conversion/version-selection and hardware qualification step is required before
using differing inputs. No image is flashed and no running service is changed.

Keep original inputs and receipts privately. These files are generic factory
inputs, not substitutes for each handset's calibration or secure state. Their
extraction does not grant permission to redistribute proprietary payloads.

## Extract fingerprint and audio inputs from resolved Android images

`export-android-inputs` reads ten fixed files from complete, resolved vendor and
ODM EROFS images. It supplies the directory layout consumed by
`export-fingerprint` and the AVS file consumed by `export-audio-pd`, replacing
manual filesystem extraction. It uses the same descriptor, identity, output
permission and failure-cleanup checks as `export-platform`.

The vendor image is the one pinned above. The ODM image is 186,847,232 bytes,
SHA-256 `8107b14c4760dc6672cd94df766e39e8421cff3a0cd136725c2949e3160541a5`.
The output is nine G5 firmware files and the 1,284-byte
`adsp_avs_config.acdb`, totaling 7,026,228 bytes. These are the same accepted
payload identities as the existing exporters, not additional firmware versions.

```sh
python3 oneplus8_oem.py export-android-inputs \
  --vendor-image owner-firmware/vendor.img \
  --odm-image owner-firmware/odm.img \
  --output owner-firmware/android-inputs
python3 oneplus8_oem.py export-fingerprint \
  --odm-root owner-firmware/android-inputs/odm \
  --output owner-firmware/fingerprint
python3 oneplus8_oem.py export-audio-pd \
  --dsp-image owner-firmware/dsp_b.img \
  --avs-config owner-firmware/android-inputs/vendor/etc/acdbdata/adsp_avs_config.acdb \
  --output owner-firmware/audio-pd
```

This does not resolve raw `super`, sparse images or Android snapshots. Full
input hashes reject an unknown base/snapshot view instead of treating it as the
installed filesystem. Obtaining the resolved image remains a separate step.
No whole directory is walked or exported. Factory fingerprint calibration must
come from the same handset; Android templates, credentials and private state
are not imported. Keep Android available while its remaining hardware comparison
and calibration work is useful; completing these exports alone is not a reason
to erase it.

## Verify the tools

```sh
python3 -m unittest -v test_oneplus8_oem.py
```

The suite checks variant selection with identical firmware, unknown/conflicting
identity, filtering of private arguments, the one-byte FRP read, and real FAT
extraction with adjacent private EFS data. It also checks wrong source/payload
digests, refusal to overwrite existing data, and output-path containment. Install
`mtools`, `e2fsprogs` and `erofs-utils` to run the filesystem tests rather than
skipping them. Use `python3 -m unittest discover -v` to include the platform tests.
AudioPD tests also cover source changes during extraction, nonblocking rejection
of FIFO inputs, missing ext4 files, and provisioner-compatible permissions.
Fingerprint tests check the actual opened path allowlist, source and destination
symlinks, wrong/missing segments, source changes, private permissions and cleanup
after write failure. Adjacent private state and other sensor firmware stay unread.
Platform tests use real FAT and EROFS images, verify the actual extraction path
allowlist, and exercise bad source/output identities, missing payloads, FIFO
sources, changed sources, destination escapes and preservation of existing data.
Resolved Android input tests also pass the output through the existing
fingerprint exporter and check the production AVS/G5 manifest identities.

## Before automating a bootloader replacement

The next qualification gates are:

1. Pin a matched ABL/XBL/XBL_CONFIG/TEE set and establish the relevant hardware
   root, rollback/revocation policy and shared-memory interfaces.
2. Establish exact-device locked recovery. EDL access alone does not establish
   acceptance of a Firehose programmer or permission to write protected firmware.
3. Preserve independently verified data, private NV/calibration, partition-table
   and key-recovery custody. Ordinary OEM lock/unlock transitions in the traced
   firmware delete Keymaster keys and request data formatting.
4. Qualify the signed replacement and Android-independent unlock on a development
   handset, including the failure/recovery path. Record exact image hashes and
   distinguish temporary testing from retained firmware.
5. Only then add an explicit operator-controlled, resumable executor with power,
   identity, preservation and recovery checks. Do not infer recovery guarantees
   or authenticated boot from a shared embedded signing root.

An unsigned local patch of ABL is not a substitute for an OEM-signed candidate
under an enforcing earlier boot stage. Keep currently working firmware until the
replacement and recovery gates are supported by evidence.

## Separate public configuration

The intended public companion repository should contain a small reproducible
flake using standard `nixosConfigurations`, reusable OnePlus 8 hardware modules,
an optional Phosh/reference-app profile and owner-controlled options. It should
be built from native ARM builders and contain no private fleet history.

Move shared modules and their maintained source pins into that boundary before
claiming parity with the current development systems. Keep host names, users,
SSH keys, network/cache trust, filesystem UUIDs, credentials and device-local
calibration in owner configuration. Provide owner-firmware provisioning with
manifests rather than embedding privately acquired blobs or subscriber state.
Kernel/boot support belongs in Mobile NixOS; the companion configuration should
compose it, not duplicate it. First public installation should produce the same
lean closure, generation menu, updater and recovery behavior for both handsets.

Publication still needs clean-room installation qualification on an IN2017,
license review and complete acquisition recipes. Retain Android B until the
dependency and independent-recovery gates in the inventory pass. Bootloader
replacement and relocking are separate projects; neither is required to retire
Android on a currently unlocked handset.
