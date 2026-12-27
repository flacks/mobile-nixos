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

The host test compiles the kernel's read, checksum, update and write
functions with simulated transfers. It checks the sequence, error codes,
buffer validity and log output for each failure and a successful read.
It exercises design capacity, design energy and termination voltage
independently using the BQ27411 register table. Each field must accept
a change in a valid test buffer. For a failed read the same change must
leave the bytes intact, the buffer clean and the write path idle.
All checks run offline. The test never commits a changed buffer.

The BQ27411 driver uses RAM settings. A successful read can allow
configuration changes even with `CONFIG_BATTERY_BQ27XXX_DT_UPDATES_NVM`
disabled. Retrying the initialization is therefore a different experiment
from observing its result.

Only the existing failure message changes. The optional build identifies
the failed step without logging block contents. A data read failure can
include a short transfer. A checksum mismatch identifies a disagreement
after both reads returned successfully. Neither establishes the cause of
a percentage correction. The patch adds no transactions or retries and
leaves existing startup configuration and charging behavior intact.

This code is built into the phone kernel. A live diagnosis requires a
separately verified boot image. Do not reload a bus or force another
configuration attempt to collect the log.

## Compare nominal and remaining charge

The BQ27411 provides two estimates in mAh. Linux reads nominal available
capacity (0x08) for `charge_now`. The stock phone's charge counter instead
tracks remaining capacity (0x0c). The percentage used by the charger is
a separate gauge reading (0x1c). On one OnePlus 8, the nominal estimate
rose by 28 mAh within half a second of a disabled interval at 80%, while
the measured current integral was −0.046 mAh. That observation alone
cannot identify a jump in the percentage or in the stock counter.

Apply `compare-capacities.patch` to a disposable kernel tree with the
production patches, optionally alongside `read-error.patch`. Check the
real C read paths and the observer with simulated data.

```sh
patch -d "$src" -p1 --fuzz=0 < compare-capacities.patch
python3 -IB test-capacities.py "$src"
python3 -IB ../../tests/bq27411-status.py "$src/drivers/power/supply/bq27xxx_battery.c"
python3 -IB ../../../tools/test-observe-pm8150b-charge.py
python3 -IB ../../../tools/test-report-pm8150b-charge.py
```

Only a separately built diagnostic kernel exposes
`/sys/class/power_supply/bq27411-0/bq27411_capacities`. Each root read
makes five standard reads through the gauge driver under its mutex. It
returns fresh SOC in percent, nominal, remaining and full charge in µAh.
Full charge here is 0x0e. The vendor's separate FCC field can use 0x2c.
The operation leaves the cache, alerts, thresholds and gauge settings
alone. None of these estimates measures actual battery health independently.

On a verified diagnostic boot, use the observer as root. The example
captures up to ten minutes. Copy the output to the host for reporting.

```sh
python3 -IB observe-pm8150b-charge.py --samples 1200 --input-context --gauge-snapshot > charge.jsonl
python3 -IB report-pm8150b-charge.py < charge.jsonl
```

The reads are sequential. Different SOC readings on either side of the
three capacities invalidate that snapshot. The observer records a null
and continues on EAGAIN without retrying. Other read errors stop capture.
The report counts valid snapshots and compares the fresh percentage with
each estimate divided by full charge, rounded up to whole percent. In 420
archived readings on one phone, remaining charge agreed 420 times and
nominal charge agreed 32 times. Treat agreement as a consistency check.
Do not infer that the gauge is calibrated or apply a fixed offset.

For the largest rise in `charge_now` while disabled, compare the adjacent
fresh SOC and capacity changes with the current integral. Samples on both
sides must have valid snapshots. The ordinary observer also records the
raw 0x1063 selector at start, separate from 0x1067–0x106a. The selector
alone cannot establish the active termination path.

For each continuous segment with at least two valid snapshots,
`gauge_interval` compares changes in all three capacities with integrated
battery current between the first and last valid snapshot. Compare the
counters with the integral **inside** that interval. The segment integral
can cover a longer time if either end lacks a snapshot. Current samples
between the endpoints still contribute even when the corresponding snapshot
is unavailable. Positive values mean net charge into the battery.

Check the input windows and transition counts before attributing changes
to one charger or state. The interval can span a cable change or cutoff.
A policy change, a long read or a sampling gap over one second starts a
new segment. Both the current and the capacity estimates come from the same
gauge, with sequential reads and different update timing.

## Test whether a fixed rounding rule fits the percentage

Run this check on the host, using a complete observer recording with
fresh gauge snapshots. It uses the same framing and segment checks as
the charge report. It rejects a missing completion record.

```sh
python3 -IBS test-ratio.py
python3 -IBS ratio.py < wall.jsonl
```

For each segment, compare the fresh gauge percentage with
`min(100, floor(100 × remaining / full + offset))`. The offset is
constant within a segment, from zero inclusive to one exclusive.
Each reading constrains that range. The result gives the intersection
as exact fractions and the boot times of the tightest constraints.
Matching bounds already contradict one another because the upper bound
is exclusive. A successful fit can have many explanations.

The mismatch counts separately test floor, nearest with halves rounded
up, and ceiling. The exact checks use the reported integers. The 1 mAh
checks allow each counter to vary independently by up to 1 mAh in either
direction on every read. This tests sensitivity to small errors. It
does not bound gauge accuracy.

The report counts absent or null snapshots as unavailable. All valid
snapshots enter the full comparison, including fresh percentages that
disagree with the Linux cache. A second comparison uses only the middle
sample of each run of five identical snapshots with matching cached
percentages. Overlapping windows count separately. The five reads must
not overlap and must start 400–600 ms apart. A null result means no
eligible sample. The observer reads the fields in sequence, so even
these checks cannot establish a simultaneous hardware snapshot.

## Changes that accumulate over many samples

A counter can gain several hundred mAh through many small changes with
little change in measured current. To find the largest such discrepancy
within each timing and policy segment, use a complete capture.

```sh
python3 -IB test-correction.py
python3 -IB correction.py < charge.jsonl
```

The report compares every valid pair of remaining charge estimates with
the signed integral of current over the same interval. It returns the
interval with the largest absolute difference in each segment, or
`null` with fewer than two valid snapshots. A positive `difference_mAh`
means the estimated change in remaining charge exceeds the integrated
current. A negative value means it falls short. Missing snapshots never
serve as endpoints. The intervening current readings still count.

The calculation tracks the minimum and maximum of remaining capacity
minus cumulative integrated current in one pass. It deliberately selects
extreme intervals. Inspect the source history and signed current before
interpreting them. Both channels come from the gauge. This comparison
does not measure absolute error, identify a cause or justify changing
the displayed percentage.

For example, in one uninterrupted 580-sample window the gauge moved
from 84% to 100% in 289.7 seconds. Its nominal and remaining estimates
both rose by 587 mAh. Integrating its current over that same window
gave +39.12 mAh. The largest change between adjacent percentages was
one point. A check for abrupt single-sample jumps would miss this.
The maximum discrepancy over the recording can have different endpoints
from this window, which ends at the first fresh 100% reading.

## Check for an existing OxygenOS gauge report

A device tree compatible string and Linux manufacturer label describe
the configured driver. They cannot identify the silicon. On an already
authorized OnePlus8TMO Android 13 boot, the ordinary shell may expose
the primary gauge label or the stock driver's startup message.

Run the local tests with `python3 -IB test-stock-gauge.py`. To collect a
report on a verified stock boot, send the contents of `stock-gauge.sh`
to `sh -s` over the selected device's authorized shell. Pipe its output
to `python3 -IB stock-gauge.py` on the host and check both exit statuses.
The filter runs on the phone. It emits only recognized gauge fields
and a completion line. The report assumes a single gauge. Avoid using
it to attribute a probe to one of several devices.

* A numeric probe records the model code and firmware reported by
  the vendor kernel. The driver does not check both bus results here.
  Zero replies, mixed probes and disagreements with a label are rejected.
* A label alone supplies no firmware value. The vendor driver can
  report `bq27541` for another device type or after a read error.
* Missing or restricted fields leave identity unknown. On one production
  Android 13 phone, both proc files denied access and the kernel log
  gave no matching entry. A stock boot solely for this check is unlikely
  to help on that build.

The mappings follow `oplus_bq27541.c` and its header under
`vendor/oplus/kernel/charger/gauge_ic` at vendor modules revision
`01fb3921`. The boot probe and `register_gauge_devinfo` have different
fallback behavior. Neither establishes capacity, health or calibration.

## One-time Linux identity diagnostic

`identity.patch` is a separate experiment for a temporary kernel.
It stays outside the production patch list. Apply it alone after the
phone patches, including 0028 for complete I²C reads. Test the same
patched tree used for the build.

```sh
patch -d "$src" -p1 --fuzz=0 < identity.patch
python3 -IB test-identity.py "$src"
```

On the OnePlus 8 device tree with a TI BQ27411 node, the diagnostic
replaces the normal startup settings pass with a single identity check
before the power supply is registered. It skips that settings pass on
failure and on repeat probes too. It uses the driver's existing bus
operations to send word selectors for status, type and firmware.
There is no user-triggered interface, configuration update or reset.
No charger setting is changed by this patch.

The [TI BQ27411-G1 manual, sections 4.1–4.4](https://www.ti.com/lit/ug/sluuas7b/sluuas7b.pdf#page=18)
describes the three queries and status bits. The vendor driver reads
the device type before applying family-specific status definitions.
In particular, a different gauge can report its sealed state on
another bit. Only a 0x0421 reply with acceptable status and battery
flags proceeds to a firmware query. Any other plausible type is
reported as a single unverified word. A failed check is inconclusive.

Check the new boot's kernel log for `gauge identity:` on the bound
fuel gauge. Verify the running kernel and installed rollback image
separately. This diagnostic temporarily skips the normal settings
comparison, so do not use this boot to qualify a charging policy.

An inconclusive result now names the check and reports one of three
reasons. `I/O` means a transfer returned an error. `invalid reply`
means a value failed the identity checks, such as a type reply that
repeated the status word. `state` means the status or flags did not
pass the readiness checks. Neither status words nor flags appear in
the failure message. Stop after this result. Keep the same checks on
subsequent tests.

The earlier diagnostic in `914c7b1d` returned only `unavailable` on
one phone. That result cannot identify a specific failure or establish
the model or firmware. The more detailed message uses the same transfers,
timing and acceptance rules. It has been tested with simulated failures.
