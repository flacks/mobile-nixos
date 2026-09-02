# Generic Sahara image loader

`mhi-sahara-readonly.c` serves manifest-authorized boot image ranges to a Sahara
character channel. A known image-transfer or command-mode HELLO is answered in
image-transfer-pending mode; subsequent command traffic remains unsupported.
The loader intentionally implements image transfer only; memory-debug, reset,
persistence, writeback, fallback, and runtime filesystem synchronization are
outside its authority.

## Invocation

```text
mhi-sahara-readonly <sahara-character-device> <firmware-directory> <manifest>
```

The manifest is an ASCII, tab-separated file with this exact header:

```text
sahara-image-manifest-v1
```

Each following line has four fields:

```text
<decimal-image-id>\t<firmware|block>\t<source-name>\t<decimal-byte-size>
```

Canonical form requires:

- one final LF on every line; no CR, blank lines, comments, or extra fields;
- strictly increasing, unique image IDs without leading zeroes;
- a nonzero expected size, without leading zeroes, no greater than `INT64_MAX`;
- at most 128 entries and 64 KiB for the complete manifest; and
- source names of at most 255 ASCII alphanumeric, `.`, `_`, `+`, or `-`
  characters, excluding `.` and `..`.

A `firmware` source name is a basename opened beneath the configured firmware
directory with `O_RDONLY|O_CLOEXEC|O_NOFOLLOW`. It must resolve to a regular
file whose size exactly matches the manifest.

A `block` source name is a partition label opened beneath
`/dev/disk/by-partlabel` with `O_RDONLY|O_CLOEXEC`. It must resolve to a block
device, report the exact manifest size through `BLKGETSIZE64`, and have an
exact matching `PARTNAME` in `/sys/dev/block/<major>:<minor>/uevent` for the
opened descriptor.

Run the deterministic native test suite with:

```text
devices/families/sm8250-mainline/modem/tests/run-host-tests.sh
```
