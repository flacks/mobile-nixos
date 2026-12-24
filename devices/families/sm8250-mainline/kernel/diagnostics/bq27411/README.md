# Optional BQ27411 startup diagnostic

The OnePlus 8 gauge driver can report a memory read failure with errno
−22 for several reasons. All three design settings in the BQ27411 table
use the same block. The error prevents updates from using that buffer.
Ordinary battery telemetry can still work.

This optional patch is outside the production patch list. Apply it to a
disposable copy of the patched kernel source. For an offline test, set
`src` to that tree and run these commands from this directory.

```sh
patch -d "$src" -p1 --fuzz=0 < read-error.patch
python3 -IB test-read-error.py "$src"
python3 -IB ../../tests/bq27411-status.py "$src/drivers/power/supply/bq27xxx_battery.c"
```

The host test compiles the actual read and checksum functions with
simulated transfers. It checks the sequence, error codes, buffer validity
and log output when each step fails and on a successful read. No driver
or handset is required.

Only the existing failure message changes. The optional build identifies
the failed step without logging block contents. A data read failure can
include a short transfer. A checksum mismatch identifies a disagreement
after both reads returned successfully. Neither establishes the cause of
a percentage correction. The patch adds no transactions or retries and
leaves existing startup configuration and charging behavior intact.

This code is built into the phone kernel. A live diagnosis requires a
separately verified boot image. Do not reload a bus or force another
configuration attempt to collect the log.
