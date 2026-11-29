# OnePlus 8 owner tools

Use these workstation tools to inspect OnePlus 8 boot policy and recover
specific firmware, voice and sensor inputs from owner-supplied stock images.
The exporters verify pinned inputs and write their results to a new directory.
The [Android-independence inventory](ANDROID-INDEPENDENCE.md) maps each Linux
component to its inputs and lists the remaining provisioning gaps.

From the repository root, build the tools and run their host tests using the
pinned Nixpkgs on Linux.

```sh
nix-build --no-out-link -E '(import ./pkgs.nix {}).callPackage ./support/oneplus-instantnoodle {}'
```

The output contains `bin/oneplus8-owner-tools`. To run the scripts directly,
change to `support/oneplus-instantnoodle` and use Python 3.11 or newer.
In the SSH examples, replace `phone` with the SSH alias of your handset.
Keep the source images, extracted files and receipts in a private directory.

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
selection of the stock platform versions and per-device camera/sensor/audio
calibration still need complete provisioning recipes. Logical-image acquisition is limited to the pinned embedded-snapshot layout below. The
[Android-independence inventory](ANDROID-INDEPENDENCE.md) distinguishes current
runtime ownership from these installation gaps. Private calibration and
subscriber state must remain separate from generic firmware. Never collect `modemst1`, `modemst2`,
`fsg`, `fsc`, `persist`, QCN/NV or dumps into a public firmware bundle. Owner
extraction does not establish redistribution permission for proprietary files.

## Export the generic modem runtime inputs

`export-modem-runtime` reads the same pinned 536,870,912-byte stock `modem_b`
FAT image used by `export`. It reproduces five accepted runtime files totaling
620,597 bytes: the RF module `/image/modem_pr/so/662_0_0.mbn` (output name
`firmware.bin`) and `mbn_hw.{dig,txt}` / `mbn_sw.{dig,txt}` under the corresponding
`/image/modem_pr/mcfg/configs/mcfg_{hw,sw}` directories.

```sh
oneplus8-owner-tools export-modem-runtime \
  --modem-image owner-firmware/modem_b.img \
  --output owner-firmware/modem-runtime
```

Every source/output identity and the exact five FAT paths are pinned in
`stock-modem-runtime.json`. This reproduces all five working runtime payloads
from stock rather than depending on a development backup. The files are generic
RF code and MCFG indices; EFS/NV, subscriber configuration, credentials and
handset calibration remain outside this allowlist. The command preserves sources
and existing destinations, uses private directories/read-only payloads and emits
its completion receipt only after rechecking the source. It does not install
runtime state, replace firmware or export other MCFG payloads.

## Export the qualified AudioPD voice files

`export-audio-pd` requires `e2fsprogs` (`debugfs`) as well as Python. It accepts
the 67,108,864-byte stock DSP image with SHA-256
`f529fec691f6d35ce3b763678f1b398f103f84255727ad77103633200058116b`
and the 1,284-byte vendor AVS configuration with SHA-256
`6f8111f6894a4ec59450a3ca170dcace5043f5a5c63ecb11b567a74a9c42ec90`.
The configuration's original path is
`/vendor/etc/acdbdata/adsp_avs_config.acdb`. Preserve the actual file from the
owner's matching vendor image; an ODM symlink to it is not its contents.
`acquire-android-images` handles the pinned embedded persistent-snapshot layout
below; `export-android-inputs` then obtains this configuration file.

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

These are AudioPD runtime files. The separate factory voice tables are covered
below; this handset's microphone, sensor and fingerprint private state are not.

## Regenerate the accepted factory voice table archive

`export-voice-calibration` reads only `/etc/acdbdata/Global_cal.acdb` and
`/etc/acdbdata/Speaker_cal.acdb` from the complete resolved ODM image pinned in
`stock-voice-calibration.json` (198,942,720 bytes, SHA-256
`33da4cef023e93e4fff0035256917037c6c896bc419af2c95c7dbfdb83413f08`).
Use the output of `acquire-android-images` for the qualified snapshot layout:

```sh
oneplus8-owner-tools export-voice-calibration \
  --odm-image owner-firmware/android-images/odm.img \
  --output owner-firmware/voice-calibration
nix-store --add-fixed sha256 \
  owner-firmware/voice-calibration/oneplus8-voice-calibration-v2.tar.xz
```

The command regenerates the three accepted stream/device/processor C headers
and their deterministic private archive. It preserves the current CVD 1.1
serializer, TX 11 / RX 15 device configuration, 48 kHz processor lookup keys,
fixed column definitions, formatting, USTAR metadata and XZ settings. Complete
source files, generated headers and archive are independently digest-pinned.
The v2 archive is 7,856 bytes with SHA-256
`78bbc7b8c39e69ab466d8f8676b8cf386030d7c239470f7dad286c45fb3607e5`.
The stream header has a new provenance comment. The three headers contain
the same calibration arrays as v1. For the companion configuration, select
the new archive in your NixOS module.

```nix
mobile.oneplus8.voiceRuntime.calibrationArchiveVersion = 2;
```

The companion defaults to v1 for existing profiles. For v1, keep the original
`oneplus8-voice-calibration-v1.tar.xz`. Verify and import that file from
its directory.

```sh
echo '6a55ad2215c4518acd606ebccf73cf0b12611830d0eed8901aca5acf274a0e85  oneplus8-voice-calibration-v1.tar.xz' | sha256sum -c - &&
  nix-store --add-fixed sha256 oneplus8-voice-calibration-v1.tar.xz
```

The output contains only three read-only headers, the archive and its completion
receipt in a private directory. Raw ACDB files stay in a temporary private tree
and are removed on exit. Unknown source versions, unsupported compressed ACDB,
offloaded parameters, malformed references and mismatched generated identities
fail closed before publication. Existing output directories are preserved and
handled write failures remove only newly created output. No firmware/table bytes
are included in this repository or the workstation package.

These are the qualified model's generic factory tables, not EFS/NV, a subscriber
profile or per-handset microphone/sensor/fingerprint calibration. No Android
runtime delta is merged, no DSP registration occurs and nothing is installed on
a phone. A new device or changed factory version still needs runtime
qualification; this export does not authorize substituting unknown calibration.
Keep output private and outside the source tree; owner extraction does not
confer redistribution rights. Other hardware's private provisioning remains
separate.

## Export each handset's private sensor state

`export-sensors` produces the two archives consumed by the shared
`oneplus8-provision-sensors` command. It accepts a **regular, offline 32 MiB
persist image from the handset being provisioned** and one of the qualified
resolved vendor images. It does not mount or modify either image. A persist
filesystem needing journal replay or repair is rejected; do not bypass this by
editing its clean-state flags.

```sh
oneplus8-owner-tools export-sensors \
  --persist-image /private/this-phone/persist.img \
  --vendor-image /private/this-phone/android-images/vendor.img \
  --output /private/this-phone/sensor-bundle
```

Use `acquire-android-images` for the supported stock vendor snapshot layout.
`stock-sensors.json` pins the complete accepted vendor images and the exact
588-byte `/etc/sensors/sns_reg_config` file. The persist image is intentionally
not pinned to another handset: its private receipt records its complete digest
and every exported file's digest. Input descriptors remain read-only, and source
identity checks reject changes during extraction.

Only these persist paths are read for file contents:

- regular direct children of `/sensors/registry/registry`;
- `/sensors/registry/sns_reg_version`;
- `/engineermode/cali_coe`.

The reader resolves each directory component by inode and rejects links,
nested registry directories, unsafe names, missing configuration and excessive
file counts/sizes. Empty registry files are preserved. It never performs a
recursive dump of persist. The new private output directory contains only
`sensor-registry.tar.gz`, `sensor-config.tar.gz` and `manifest.json`; all files
are mode 0600 in a mode 0700 directory. Existing output is refused, and handled
failures remove only newly created output. The console reports counts/status;
per-handset file and image digests stay in the private receipt.

Keep the bundle and original backup associated with that same handset. The
receipt identifies the input image; it does not establish physical ownership or
allow substitution from a different phone. Private sensor calibration never
belongs in a public manifest, source repository or generic firmware package.

For a new installation on the **same** handset, the existing provisioner takes:

```sh
sudo oneplus8-provision-sensors \
  /private/this-phone/sensor-bundle/sensor-registry.tar.gz \
  /private/this-phone/sensor-bundle/sensor-config.tar.gz
```

The exporter itself does not provision anything. Existing private runtime state
must be preserved; the provisioner refuses to replace it. New-installation and
runtime qualification, fingerprint credentials/calibration and camera EEPROM
acquisition remain separate work. Retain Android and recovery while those
remaining gates are open.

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

The supplied ODM tree is an acquisition prerequisite. The separate
`acquire-android-images` and `export-android-inputs` commands cover the qualified
logical/snapshot layout. The accepted blobs stay owner-supplied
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

## Acquire logical vendor/ODM images and embedded snapshots

`acquire-android-images` runs offline on a workstation. It uses AOSP `lpdump`
and `lpunpack` to read only the selected vendor/ODM and their `-cow` logical
volumes from an owner-supplied regular `super` image. A Python reader applies
the observed Linux persistent COW v1 format with 4 KiB chunks. It creates no
mounts or device-mapper mappings and never merges or modifies Android state.

First acquire a quiescent raw `super` image privately through an already trusted
privileged connection, for example while Linux is running and Android is not:

```sh
umask 077
mkdir owner-firmware
ssh phone 'sudo dd if=/dev/disk/by-partlabel/super bs=1048576 status=none' \
  > owner-firmware/super.img
oneplus8-owner-tools acquire-android-images \
  --super-image owner-firmware/super.img --slot b \
  --output owner-firmware/android-images
```

Keep the raw image private: it can include unrelated volumes and private data.
The tool neither hashes the whole `super` nor exports its other partitions.
The image must remain unchanged during acquisition. Slot selection is explicit;
`b` uses metadata slot 1 and the `vendor_b`/`odm_b` names. This is not automatic
selection of Android's active slot. Sparse Android images, split physical super
devices, missing COW volumes, userspace/compressed COW formats and overlays stored
outside `super` are unsupported. Do not remove snapshot files or treat a rejected
view as a valid base image; obtain a supported resolved image separately.

Both output images must match the full size and SHA-256 pins in
`stock-android-logical.json`. The qualified B images acquired on 2026-10-19 are
963,878,912 bytes (vendor) and 198,942,720 bytes (ODM). Their persistent COW stores
were valid and empty; this establishes no changed blocks in those stores,
not a universal Android update/merge-state assessment. Synthetic tests also cover
nonempty stores and the boundary between exception metadata areas. Unknown output
hashes fail closed, including an apparently valid base view missing required data.

Output contains private read-only `vendor.img`/`odm.img` files and a receipt.
Existing destinations are refused, handled failures remove partial output, and
an interrupted directory without its completion receipt is not accepted output.
This is owner acquisition, not a firmware replacement or partition-removal step.
The optional workstation package includes `android-tools`; phone closures do not.

Format references: [AOSP logical partition tools](https://android.googlesource.com/platform/system/core/+/refs/heads/main/fs_mgr/liblp/)
and [Linux persistent snapshot format](https://github.com/torvalds/linux/blob/v6.18/drivers/md/dm-snap-persistent.c).

## Extract fingerprint and audio inputs from resolved Android images

`export-android-inputs` reads ten fixed files from complete, resolved vendor and
ODM EROFS images. It supplies the directory layout consumed by
`export-fingerprint` and the AVS file consumed by `export-audio-pd`, replacing
manual filesystem extraction. It uses the same descriptor, identity, output
permission and failure-cleanup checks as `export-platform`.

The original vendor image is the one pinned above. Its ODM image is 186,847,232 bytes,
SHA-256 `8107b14c4760dc6672cd94df766e39e8421cff3a0cd136725c2949e3160541a5`.
The command also accepts the paired newer images from `acquire-android-images`;
their complete identities are an explicit alternate source set in the manifest.
Mixing source sets or accepting an unknown revision is unsupported. All ten
payload pins are unchanged between the accepted sets.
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

This file exporter does not itself resolve `super` or snapshots; use the
separate acquisition command for the supported layout. Full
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
`mtools`, `e2fsprogs`, `erofs-utils` and `android-tools` to run all tests rather than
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

## Configuring a phone

The [nixos-instantnoodle companion project](https://git.4ray.co/jean/nixos-instantnoodle)
composes the device module with the phone's NixOS profiles. Use its configuration
and provisioning instructions after preparing the inputs for the hardware
features you intend to enable. Keep hostnames, SSH keys, filesystem UUIDs,
credentials, subscriber state and handset-specific calibration in your own
configuration or private storage.

The [Android-independence inventory](ANDROID-INDEPENDENCE.md) lists which stock
inputs and recovery paths still need verification before reclaiming Android
storage. Installing Linux on an already unlocked handset and replacing its
bootloader have separate requirements.
