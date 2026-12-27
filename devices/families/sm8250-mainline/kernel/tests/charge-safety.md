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

The BQ27411 full flag can be set below 80%. On another battery with
0/100 thresholds, the gauge reported 100% and Full at +492 mA. The PMIC
continued charging for 1057 seconds. The reported percentage stayed at
100% while signed battery current integrated to another +143.55 mAh.

For BQ27411, positive current means Charging and negative current means
Discharging. At zero current require both the full flag and 100% to
report Full. Otherwise report Not charging. The capacity level still
describes the gauge estimate. It may read Full while status reads
Charging or Discharging. Preserve the low and critical indicators.
The driver reads current in both the cached and direct status paths.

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

The paired test runs identical inputs under 75/80 and 0/100 on a cycle
already in progress. At 73%, changing just the PMIC status from 0x03
to 0x45 must stop both policies, even with a positive gauge current.
At 80% with 0x03 only the 75/80 policy should stop. A separate row uses
the actual 73% termination sample at 4.358 V and +580 mA. Gauge updates
can lag the hardware decision.

The Maximum Charge replay holds the 84% sample at 4.359 V, +714 mA and
32.2 °C while varying only the status byte. It compares the preceding
taper state (0x04), a synthetic taper state with bit 6 set (0x44) and
the observed termination (0x45). Only the last should latch a stop. At
zero current and 4.242 V the test allows a pending rate change to settle
before checking charge enable. This distinguishes a temporary pause in
the optional 500 mA experiment from a hardware stop. The test supplies
the PMIC status and cannot determine what caused it on the phone.

For physical comparisons, test the 75/80 stop, hold and restart on Linux.
Compare a stock full charge only with Linux Maximum Charge on the same
phone and supply. Record starting voltage, load and temperature alongside
the percentage. Compare net battery current, counter changes, time of
first displayed 100%, end of charging and behavior after unplugging.
Keep unavailable PMIC readings unknown. A differing final percentage
alone cannot identify the cause of termination.

For an already charging OnePlus 8, run `python3 -IBS observe-pm8150b-charge.py`
as root with regmap debugfs available. This prints a configuration record,
one sample and a completion record as JSON lines. Use `--samples 120` for
about a minute at two samples per second. Save stdout on the controller.
The observer opens the register file read-only and leaves charging settings
and suspend behavior alone. Check the completion count, boot clock spacing
and time spent reading each row. Samples can span a transition or a sleep.

If the charger ADC times out on USB voltage or current, the observer
tries that field once more. A successful retry lists the property in
`charger.adc_retries`. Its time is included in the sample duration.
A second timeout ends the capture. A missing completion record means
the trace is incomplete. Keep subsequent captures separate.

For a slow taper, `--samples 12000 --post-termination 60` allows a single
recording of about 100 minutes at 2 Hz. Either status read can catch
termination. The observer then keeps up to 60 more samples (about 30 s)
within the total limit. The optional tail accepts 0 to 3,600 samples.
These are sample counts. Slow reads or suspend can extend elapsed time.
If the capture ends before a stop, the final charge level remains unknown.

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

### Interpreting the USB source

With `--input-context`, the observer also brackets each sample with the
physical plug bit, detection status and result, input suspend and current
limit registers, Type-C role and orientation,
and the USB controller's current allowance and link state when available.
It checks the controller against the charger's device tree reference.
`identity_available` reports whether both partner vendor and product fields
are nonzero. The observer omits the values. A missing field gives null.
Neither the flag nor a charger class identifies a particular adapter.

The report groups consecutive stable samples in `input_windows`. Compare
`budget_from`, the input limit, the measured input and the net battery
current. Each mean is an arithmetic mean in microamps. The observer can
miss changes between reads. Old captures without detection data omit these
windows.

Windows also split on changes to the PM8150B charge state, battery
fast-charge current setting (`battery_fcc_ua`) or float setting
(`float_uv`). The last two fields require registers 0x1061 and 0x1070
respectively. To check a smaller current step, compare windows with
the same USB allowance and float voltage. Look for `charging_enabled`
with `charge_state` 3 (full-on) or 4 (taper) and sustained positive
`mean_battery_ua`. A 500 mA setting seen only after state 5 (termination)
or during state 7 (disabled) gives no evidence of charging at 500 mA.

* An explicit fixed 5 V contract with positive current takes precedence over
  charger detection. A PD capability such as `[PD_PPS]` can appear on a
  fixed contract. A zero PD offer supplies no usable budget.
* For default Type-C current with no explicit offer, use the completed
  detection result. On a standard data port (SDP) the linked USB controller
  provides the allowance. Its value on a wall charger is irrelevant.
* Linux can display DCP for several raw results. The OnePlus 8 profile
  limits an Other Charging Port (OCP, `0x02`) to 500 mA and a Dedicated
  Charging Port (DCP, `0x08`) to 900 mA. Float and mixed results provide
  no legacy budget. A reconnect can change detection on the same adapter.

The injected driver tests change the legacy result at the last audit,
check both cutoffs and repeat admission with the new limit. They also
withdraw a 3 A PD offer before returning to a default-current OCP source.
These checks leave the phone's charging policy unchanged.

### Checking gauge corrections and threshold stops

Run `python3 -IBS report-pm8150b-charge.py < capture.jsonl` on the controller
and `python3 -IBS test-report-pm8150b-charge.py` for its regression cases.
Feed it a single completed recording. The report separates intervals when
the boot clock gap exceeds one second, a read takes more than half a second
or the charge limits change. Check the time range of each segment before
comparing it with logs. A gap can hide a correction or a hardware event.

The report measures the largest rise and fall from an earlier extreme in
each segment. Compare the duration and single-step size with the signed
battery current integral and the change in nominal available charge.
The integral is approximate. Repeated gauge samples, current averaging
and the battery model limit its accuracy. These data cannot calibrate
the cell or prove its usable capacity.

Review all enable-to-disable edges. A port change can create an earlier
edge than the one of interest. The PMIC can drop offline briefly while
TCPM still sees the source. Use the source field where available and the
kernel log to check what caused the stop. Transition rows are skipped for
event detection. Times mark observations, so a short event can be missed.
In a 75/80 trace compare the first reading at or above the target with
subsequent edges and the hold. For 0/100 the software ceiling is disabled.
The optional `termination_before_disable` on an edge gives the last stable
hardware termination reading with charging still enabled. It requires an
adjacent disable or one intervening read that caught the switch from
enabled termination to disabled. A change in the observed supply breaks
the association. Older traces may lack supply data. The percentage on the
edge can differ from the termination reading. The absence of this field
does not establish why charging stopped.

Review `enable_edges` for the first stable enabled sample after each
disabled interval. Compare the first and lowest stable disabled percentages
with the percentage at re-enable. When available, `prior_enabled_fcc_ua`
and `enabled_fcc_ua` show the battery settings on each side. A recording
that starts during a hold has no earlier enabled setting.

The `attachment` field covers all samples from the previous stable enable
through re-enable, including transition rows. If the recording starts
disabled, coverage begins at the start of the segment. A physical unplug
bit read as disconnected gives `detached`. Consistent plug, port and
upstream supply readings give `continuous` even if the PMIC briefly
suspends its own input. Missing or changing evidence gives `unknown`.
A disconnect between samples can go undetected.

For a 75/80 cycle, look for an 80% stop followed by a hold down to 75%
on the same supply and sustained net charging after re-enable. The driver
can also pause charging for a current change at 75%. One such pause
lasted five seconds with a 1 A to 500 mA step and a steady 75% reading.
That pause cannot establish a threshold restart.

`largest_disabled_charge_rise` compares the largest positive step in
nominal available charge with the current integral between two consecutive
stable disabled readings. An increase during net discharge can reflect a
gauge estimate update. Keep it separate from the displayed percentage.
Do not use the report to change charging limits or suppress battery alerts.
