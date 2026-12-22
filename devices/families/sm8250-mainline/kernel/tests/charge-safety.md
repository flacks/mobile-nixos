# Charger safety regression tests

Run from this directory with Python 3, a C compiler, and `patch` available:

```sh
python3 verify-charge-safety.py --kernel-source /path/to/pristine/pinned/linux
```

The runner reconstructs `qcom_smbx.c` using every driver patch listed in
`../default.nix`, in package order, with patch fuzz disabled. Alternatively,
pass `--source /path/to/patched/qcom_smbx.c` to test a candidate. Scratch files
are removed on exit; the default location is `$TMPDIR` or `/dev/shm`.
`--report /path/to/result.json` optionally saves source and patch identities.

The harness compiles the actual driver functions with injected power-supply
properties, register errors, cutoff readbacks, source changes and elapsed
time. Undefined-behavior sanitization is enabled. Cases cover hysteresis,
GNOME threshold transitions, manual stop/resume, suspend, source budgets,
thermal and voltage guards, watchdog deadlines, and optional charge balance
accounting. The default-off path and enabled accounting are both exercised.
USB current cases cover zero and suspend allowances, missing or busy
providers, reference cleanup, source changes before input release and
preservation of immediate notifications during periodic work. The provider
is read only for default-current SDP sources; explicit Type-C, fixed PD
and other charging ports retain their independent budgets.
Low-SOC cases exercise 0%, 1% and 3% under Preserve and Maximize policy
values, with configured USB, ordinary OCP fallback and fixed 5 V PD. They
verify the inherited-charge startup cutoff, the complete initial audit
interval, automatic admission and recovery after a transient source error,
and refusal to bypass or clear the independent overvoltage latch. Injected
capacity and voltage values do not establish physical low-energy boot recovery.
The old `verify-charge-threshold.sh` covers the initial patch only; it does
not represent the current safety implementation.

`qcom_smbx.hold_balance=1` is an experimental, default-off boot/module option.
It requires USB holding and `qcom_smbx.watchdog_afp=1`; deployments must opt in
explicitly. Signed gauge estimates use a provisional 0.5 mAh allowance
and bounded discharge credit. Input stops at the allowance until observed
discharge repays the debt. Reconnects and deliberate stops preserve debt;
missed active samples and uncertain cutoffs fault the account. Successful,
policy-permitted active charging starts a new account. The 500 and 900 mA
input settings use the tested HC mode when opted in.

The separate `qcom_smbx.sleep_monitor=1` option requires watchdog AFP, an RTC
alarm and wake-capable source detection. It can retain independently budgeted
active charging until a five-second audit alarm. Threshold holding cuts input
before sleep and uses a 60-second recovery alarm; uninterrupted system-power
holding during sleep is not implemented. Without the option, suspend cuts input.
The driver wakes the system to audit it but does not initiate another suspend.

Repeated-cycle cases exercise five sleep intervals at each of the 500 and
900 mA fixed-source input budgets. They preserve both empty and positive charge
accounts across unobserved intervals, require observed repayment before
readmission, and cross the lower threshold during the final sleep interval.
These cases do not establish physical sleep-time discharge, wake latency or
net energy over repeated system suspend. Those require a target measurement.

Host tests do not calibrate the gauge, prove battery charge accuracy, model
kernel concurrency, or qualify physical charging sources. Exact-kernel
compilation, bounded trials on a development handset, normal boot and lifecycle
checks, and source qualification remain necessary before enabling this option
on another handset.

The separate DWC3 provider tests run against its patched source:

```sh
python3 verify-dwc3-current.py --source /path/to/patched/drivers/usb/dwc3/current.c
```

These compile the actual provider with address and undefined-behavior
sanitizers and mocked kernel services. Cases cover role and run/stop
transitions, repeated notifications, overflow, registration failures and
both explicit and managed cleanup. They do not simulate concurrent IRQs.

`mobile.hardware.usb.gadgetCurrentBudget` is disabled by default. Enabling
it builds the DWC3 provider and adds the optional charger reference to the
OnePlus 8 device tree. It requires a rebuilt kernel and reboot. A temporary
power-supply read holds the provider's platform device lock through
lookup/read/put, so a bound driver cannot be removed during the read.
Contention returns an error to the safety worker and cuts SDP input. USB
driver removal is not a substitute for physically testing cable detach.

The charger fixture also executes the actual property-validation portion of
`smb_probe`, starting with firmware-established input and main charging on.
It checks invalid limits, missing suppliers/gauge, incompatible accounting
options and property-read failures, plus independent cutoff write/read faults.
Software safety on recognized SMB5 must stop inherited charging before those
configuration checks can return an error. Unsupported hardware and the legacy
opt-out remain separate. This fixture does not cover allocation or hardware
identification failures before a register map, base and match are available,
nor does it prove that a failing physical register access can stop charging.

Source-aware thermal cases cover input-absent die/connector flags and read
failures with both charging paths held off, a complete powered audit after
reconnection, each upper/reset/shutdown bit, detached battery overvoltage,
and a contract change immediately before release without a USB provider.
These do not change current ceilings or qualify faster charging.

## Explicit higher-current candidate

The paired 1.8 A input /2 A FCC opt-in retains the 900 mA boot request. Its rate owner derives one logical phase from one validated capacity sample, programs FCC and ICL behind both verified cutoffs, and drains averaged current for five seconds. Fresh charging-skin and cell temperature checks have separate higher hysteresis; invalid skin denies only the higher rate. Full hard protections, source and watchdog are revalidated before enable/release. Thermal/user-request reductions preserve a charge cycle inside the threshold band; a changed supplier contract ends it.

`qcom-smbx-higher-current-cases.c` exercises the actual owner with sensor, source, current, register and clock injection. Cases cover paired opt-in, conservative startup, stable explicit budgets, independent thermal boundaries, lower requests, 76% derating, 80% holding with stale high current, sleep admission, STATUS=0 containment, every rate/mode programming failure and final-admission source/hard-temperature changes. Host UBSan fixtures establish software behavior only; they do not qualify physical sensors or charging rates.

Independent review added regressions for repeated real prepare/alarm/complete callbacks, omitted software-safety prerequisites and entry-to-retention temperatures before first release. The higher-only drain uses elapsed boottime with a fresh eligible current sample; a five-second awake interval after resume prevents short monitor wakes from restarting a higher transaction. Only a fully verified physical admission grants higher thermal retention. Legacy drain behavior is unchanged.

Final hardware admission also re-reads the actual input selector and all three mode/override controls after the drain and thermal conversion. Drift or read failure retains cutoffs and marks the input configuration uncertain; a later eligible audit must reprogram and verify both rate selectors before a fresh drain. Actual-C cases inject all four register failures and prove guarded recovery.

Explicit fixed 5 V Type-C and PD source budgets between 1.5 A and 1.8 A
now select a guarded 1.5 A input step with the existing 1 A battery allowance.
Both steps use the same fresh skin/cell checks, cutoff/readback transaction
and current drain. Temperature retention is granted only after physical
admission at that input step; moving to another elevated step needs entry
temperatures again. A lower numeric user request preserves an active charge
cycle, while a changed physical contract still ends it. Default-current USB
and configurations without the paired higher opt-in keep their old ceilings.
Threshold holding and sleep preparation return to the qualified lower rate.

With voltage taper enabled, compare the input setting after applying the
voltage cap. A 3 A source may already be delivering a qualified 1.5 A step
before bulk charging or after taper. The driver can retain that step from
36 °C up to, but excluding, 38 °C on the charging skin sensor. At 38 °C
it falls back to 900 mA. A new step must pass the below-36 °C entry check,
both cutoff checks and the current settling interval. The battery limit
on the tapered step remains 1 A.

The taper tests cover a 36.041 °C reading at 77% with a 32.6 °C cell,
the exact entry and retention boundaries, cooling, a failed sensor read
and transitions in both directions between the 1.5 A and bulk settings.
For a hardware comparison, record the input limit, signed cell current
and both temperatures on a single supply. Separate the brief input cutoff
during a rate change from steady demand above the 900 mA fallback budget.

The actual-C cases exercise advertised and requested budgets around both
steps, thermal retention and re-entry, 76% transitions, 80% holding, missing
or stale sensors, sleep preparation and uncertain selector/cutoff writes.
These software checks do not qualify a physical 1.5 A source or higher
voltage. The early-boot below-reserve proof still requires effective input
of at least 1.8 A; a 1.5 A allowance does not satisfy it.

An explicit `oneplus8InputCurrentCeiling = 3000000` hardware profile adds
fixed-5 V input steps of 2 A and 3 A, while keeping battery FCC at 2 A
and early-boot intent at 1.8 A. The default ceiling remains 1.8 A. Weaker
sources still select 1.5 A /1 A battery or 1.8 A /2 A battery as permitted;
the higher hardware maximum does not reduce the accepted weaker-source FCC.
Probe accepts only the two declared hardware ceilings. Higher-voltage and
active programmable contracts remain rejected. This profile requires its
own physical qualification; its declaration does not establish actual draw.

## BQ27411 status and capacity level

On an instrumented 5 V charge, the BQ27411 full flag appeared at 79%
with +991 mA of battery current. The counter continued to rise beyond 80%
with the hardware charger still active and thresholds at 0/100. Check the
reported percentage together with the flag when displaying Full. Preserve
signed current, the measured percentage and the low/critical indicators.

Run `python3 tests/bq27411-status.py /path/to/patched/drivers/power/supply/bq27xxx_battery.c`
from this kernel directory. The package also runs this test after patching.
It compiles the real reporting functions with simulated current, flags and
capacity, including a refresh with the previous percentage still cached.

For hardware verification, compare the gauge status, capacity level, charge
counter, signed current and thresholds with the PMIC status and UPower
state across a charge. A gauge flag and a charger termination are separate
events. Check the kernel log for early hardware termination and verify the
existing hold remains in effect. Check discharge on detach and the normal
75/80 threshold mode separately. This change cannot extend a charge or
recalibrate reported capacity.

## Observing a Maximum Charge stop

Run `python3 -IB test-observe-pm8150b-charge.py` from the adjacent `tools`
directory to exercise the observer with fake files. The regression in
`qcom-smbx-taper-cases.c` feeds a 0/100 cycle through the driver, including
the upper bit of the raw termination status and the later voltage drop.

For an already charging OnePlus 8, run `python3 -IBS observe-pm8150b-charge.py`
as root with regmap debugfs available. This prints a configuration record,
one sample and a completion record as JSON lines. Use `--samples 120` for
about a minute at two samples per second. Save stdout on the controller.
The observer opens the register file read-only and leaves charging settings
and suspend behavior alone. Check the completion count, boot clock spacing
and time spent reading each row. Samples can span a transition or a sleep.

Compare the external battery values with the PMIC fuel gauge only when
`fg` is present. A null value means a shadow mismatch. Treat rows marked
`state_changed` as transitions. The last three bits of register 1006 give
the charger state. A value of 5 with 1042 bit 0 still set indicates the
hardware termination decision occurred before software disabled charging.
Inspect earlier samples to distinguish this from a stop at the configured
threshold. The internal fuel gauge and the termination comparator may use
different current measurements. Keep the hardware cutoff in place.

### Comparing input power with load

Add `--input-context` to record the charging skin sensor in millidegrees
Celsius alongside the battery temperature in tenths of a degree. The
observer reads the TCPM source before and after each sample. It reports
`input_context.source` only when both reads agree. A change or a lost
reading sets `source_changed` to true. Two unavailable readings give null
for both fields. A missing or ambiguous sensor gives null for
`charging_skin_mc`. Discard transition rows when comparing steady loads.

Compare the source's `current_max`, the charger's `input_current_limit` and
measured `current_now`, and the battery's signed `current_now` separately.
The source advertises available input. The charger supplies both system
load and battery charging. The higher-current path checks its own skin
sensor and the cell temperature. A warm phone can draw less than the
source allows. Record a cool baseline, the workload and cooldown on the
same source. Leave charge and thermal controls unchanged.

## OnePlus 8 thermal retention trial, 21 December 2026

A temporary boot on Linux 7.3.7 used the charger driver from `3b59105c`
in both initrd module trees. The installed policy correctly rejected the
new module build ID. The trial used the same policy code with the expected
build ID taken from the candidate module. Both the start and stop actions
used that package. The running module, device tree, protection settings
and active service were verified before the load test.

With Maximum Charge selected and a fixed 5 V source advertising 3 A, the
phone retained the 1.5 A input limit across 282 readings of the charging
skin sensor from 36.041 to 37.968 °C (141 s at 2 Hz). The battery current
limit stayed at 1 A. The first 38.020 °C reading preceded the 900 mA
fallback by 2.0 s. Input paused for 5.0 s during the change. The input
limit remained at 900 mA as the sensor cooled to 36.822 °C. This run did
not reach the re-entry threshold.

| Workload | Duration | Input limit | Mean net battery current |
| --- | ---: | ---: | ---: |
| Locked before test | 120 s | 1.5 A | +960 mA |
| Maps and music before reaching 38 °C | 21 s | 1.5 A | +541 mA |
| Maps and music after fallback settled | 64 s | 900 mA | +59 mA |
| Locked after test | 120 s | 900 mA | +505 mA |

Positive current means the battery gained charge. Ten of the 128 samples
after fallback showed discharge. Load varied, and the earlier installed
run used 75/80 limits at a different charge level. These samples establish
the thermal transition on one handset. They cannot quantify a battery-life
gain or show that sustained heavy use will always leave power for charging.

A normal restart restored the installed driver and policy. The boot
partition digest was unchanged. Maximum Charge persisted across both
restarts and charging continued past 80%. Full charge remains unverified.
