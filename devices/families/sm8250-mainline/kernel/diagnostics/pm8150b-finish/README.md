# Optional PM8150B late taper experiment

This diagnostic is outside the production patch series. Its purpose is
to test whether a smaller battery current near the end of charging can
prevent hardware termination below the requested percentage.

On the OnePlus 8, the external gauge first reached 4.340 V while the
charger was enabled about 84, 96 and 33 seconds before three observed
hardware terminations at 73%, 81% and 85%. In a separate successful
75–80% cycle the highest observed voltage with charging enabled was
4.335 V. These are a few observations on two phones. They suggest a
point to test, with no guarantee of a particular final percentage.

With the existing 4.250 V taper option, a fresh reading at or above
4.340 V on either admission check caps battery FCC at the existing
500 mA fallback until verified physical removal. The driver still chooses
the USB input allowance separately. It still checks the source, cuts
charging and input for a selector change, verifies the programmed values
and waits for current to settle. A lower rate may take longer, including
on further charge cycles during the same attachment. A hardware stop below
target still inhibits charging until unplugged.

## Offline check

Set `src` to a disposable, fully patched kernel source tree. Start with
the unmodified test directory from this revision. On 7.3.7 include its
existing fixture adaptation as shown. Run from this directory.

```sh
set -eu
work=$(mktemp -d)
cp -R ../../tests "$work/tests"
patch -d "$work/tests" -p1 --fuzz=0 < cases.patch
# Only for Linux 7.3.7
patch -d "$work/tests" -p1 --fuzz=0 < ../../linux-7.3/tests/driver-api.patch
check_driver() {
    UBSAN_OPTIONS=halt_on_error=1 python3 -IB "$work/tests/verify-charge-safety.py" \
        --source "$src/drivers/power/supply/qcom_smbx.c" --scratch-dir "$work"
}
if check_driver > "$work/before.log" 2>&1; then exit 1; fi
grep -F 'FAIL: 73 percent sample reduces only FCC behind cutoffs' "$work/before.log"
patch -d "$src" -p1 --fuzz=0 < finish.patch
check_driver
```

The cases exercise the real selector and cutoff functions under simulated
I/O. They cannot predict how voltage and current respond on a worn cell.
The fixture adaptation changes the expected 4.346 V step in the 0/100
test and retains the subsequent 0x45 termination and hold checks.

## Physical comparison

Use a separately verified temporary build on the same phone at a
comparable starting charge, temperature and load on the same ordinary
USB-C supply. Use the existing charge observer with input context. Confirm
the 4.400 V float setting, input budget, FCC change from selector 20 to
10, and net battery gain after the transition. A valid 75–80% stop has
the requested threshold inhibit with no preceding enabled termination.
Check USB power during the hold, natural resume, and discharge on removal.
If hardware terminates early again, save the trace and respect the stop.
Do not force recharge, relax a cutoff, or adjust the reported percentage.

## First hardware result

One temporary boot on a OnePlus 8 with Linux 7.3.7 reached the requested
80% stop from 74% in 15 minutes 4 seconds on the same ordinary USB-C PD
supply used for an earlier 73% stop. The observer sampled twice a second.

| Elapsed from charge enable | Observation |
| --- | --- |
| 131 s | At 75% the external gauge reached 4.340 V and the PMIC gauge read 4.385 V. |
| 133 s | The driver cut input and charging, selected 500 mA battery current and retained the 1.5 A input limit. |
| 138 s | Charging resumed. After five seconds of settling, net battery current averaged +473 mA for 760 s. |
| 904 s | The threshold stopped charging at 80%. Neither status read showed hardware termination during the run. |
| 914 s | The gauge settled at 79%. |
| 919 s | USB input resumed with charging still disabled. |

The reduced step contributed about 100 mAh by integration of battery
current. Float remained at 4.400 V. The battery stayed inhibited during
the observed hold and after a 14-second disconnect and reconnect at 79%.
On returning to the installed driver both post-boot observation windows
also showed 79% with USB online and charging disabled.

The reported remaining charge rose 17 mAh in one half-second interval
after cutoff while signed current integrated to −0.032 mAh. The displayed
percentage moved by at most one point per sample. Check these quantities
separately when evaluating gauge accuracy.

## Repeat from 73%

A second temporary boot used the same image, phone and supply. Compare
both marked voltages and percentages before attributing an improvement
to this change. Voltage readings at enable can still reflect the input
pause. Times below start with the first enabled reading on the wall supply.

| Run | External voltage at enable | First enabled reading at 4.340 V | Outcome |
| --- | --- | --- | --- |
| Installed driver from 73% | 4.145 V | 24 s at 73% | Hardware termination at 108 s at 73% |
| First trial from 74% | 4.057 V | 131 s at 75% | Threshold stop at 904 s |
| Repeat from 73% | 4.047 V | 395 s at 77% | Threshold stop at 947 s |

The repeat passed 73% before the lower step engaged. At 77% the
driver paused for 10.5 s with the supply attached. It resumed with a
500 mA battery setting and the same 1.5 A input limit. Net current
averaged +473 mA after settling. Integration gave +70.5 mAh during the
lower step and +174.8 mAh from initial enable to cutoff. Peak reported
cell temperature was 31.0 °C. The 4.400 V float setting stayed unchanged.

The observer saw 80% for five seconds, then 79%. Charging stayed disabled
for the remaining 813 s after cutoff. The largest nominal increase after
cutoff was 28 mAh in 0.50 s with an integrated −0.046 mAh. The displayed
percentage stayed at 80% across that interval.

Both trials demonstrate a working lower step and threshold stop. The
installed driver has also completed a cycle to 80%. A matching initial
percentage alone does not reproduce the earlier voltage trajectory.
The two threshold runs did not exercise a natural restart at 75% after
an 80% hold on the same connection. Keep the diagnostic separate pending
that check. The later Maximum Charge comparison is below.

## Comparing voltages at the two battery settings

Use one complete 2 Hz recording from `observe-pm8150b-charge.py --input-context`.
The offline tool reads the saved file and uses the same framing, supply
checks and PMIC voltage decoder as the observer and its general report.
Run these commands in this directory.

```sh
python3 -IB test-voltage.py
python3 -IB voltage.py < wall.jsonl
```

The comparison targets the observed 5 V PD supply advertising 3 A,
1.5 A input limit and 4.400 V float setting. It uses enabled fast or
taper rows after five seconds at the same setting. It excludes reads
over 250 ms, status or enable changes and inconsistent input detection.
A gap over 550 ms or a policy change invalidates the comparison. Each
accepted PMIC reading must agree with its shadow and stored decoding.
When two complete hardware reads differ and the observer reports a null
value, the pair is omitted from voltage statistics and counted by rate
in `unavailable_in_band`. The row remains in timing and supply checks.
Invalid lengths and disagreement with the recorded decoding still fail.

At the 1000 and 500 mA settings, take net battery current within 30 mA of
970 and 470 mA respectively. Compute PMIC voltage minus BQ27411 voltage
on each row. For each external millivolt value seen at both settings,
subtract the median gap at 500 mA from the median gap at 1000 mA. Give
each shared value one vote in the final median. Matching requires continuous
supply evidence across the step. Older single-rate recordings may report
unknown attachment. A missing match gives `null`.

| Run | 1000 mA samples and median gap | 500 mA samples and median gap | Matched BQ levels | Median reduction |
| --- | ---: | ---: | ---: | ---: |
| Maximum Charge, termination at 81% | 243, 45.49 mV | — | — | — |
| 75/80, termination at 73% | 191, 45.50 mV | — | — | — |
| First trial, stop at 80% | 227, 45.39 mV | 1506, 23.18 mV | 18 in 4289–4318 mV | 22.52 mV |
| Repeat, stop at 80% | 694, 45.16 mV | 1054, 23.08 mV | 32 in 4266–4299 mV | 22.16 mV |

All four recordings came from one phone. The recorder reads both sensors
in sequence. Equal voltages can occur at different charge levels and
temperatures. Neither lower-current period reached the 4357–4358 mV
external readings at the earlier terminations. Do not apply a fixed
voltage correction to a gauge or use the observed gap to raise float.

## Maximum Charge endpoint

Use `python3 -IB endpoint.py < wall.jsonl` for a 0/100 trial with input
context. Run its offline tests with `python3 -IB test-endpoint.py`. The
earlier Maximum Charge comparison ended at a BQ27411 reading of 4.359 V.
Measure how much net charge entered the battery from the first reading
at or above that voltage until the first enabled termination. This is
a comparison point on one phone. It is not a control threshold.

The start requires positive battery current and five seconds at a
consistent programmed setting as in the voltage comparison. Integrate
all subsequent signed currents through the stop, including pauses and
voltage dips. Compare remaining capacity only if both endpoint snapshots
exist. A missing crossing gives a null interval. A complete recording
without an enabled termination returns null for the whole result.

The report requires a single timing and policy segment. From the first
qualifying PD setting through the tail it checks continuous attachment
and a fixed float setting. It accepts either enabled status read for
termination. The last minute lists consecutive status pairs and counts
with times relative to the first observed stop. The final taper duration
runs from the first consecutive enabled pair in state 4 through the time
of the stop. A transition row breaks that sequence. All event times
reflect sampling precision. Neither status pairs nor fuel gauge current
reveal the charger's internal termination measurement.

## Maximum Charge comparison on December 27

The same phone and regular wall supply ran the 0/100 policy twice.
The first run used the usual 1000 mA limit in taper. The second changed
only the late battery current limit in the charging logic. Both had
read-only BQ27411 diagnostics, fixed 4.400 V float and 1.5 A USB input
limit during the active steps. The initial charge, temperature and load
varied. These are two observations on an aging battery.

| Measurement | 1000 mA | 500 mA finish |
| --- | ---: | ---: |
| First enabled BQ reading at 4.340 V | 83%, 2468 mAh | 81%, 2421 mAh |
| Battery temperature then | 32.3 °C | 31.0 °C |
| Net charge from that reading to first enabled termination | 49.60 mAh | 299.00 mAh |
| Time over that same interval | 3 min 08 s | 38 min 08 s |
| First enabled 0x45 | 84%, 2518 mAh | 92%, 2720 mAh |
| PMIC / BQ voltage then | 4404.3 / 4359 mV | 4403.8 / 4380 mV |
| Final uninterrupted taper status | 4.01 s | 5.50 s |
| First observed clear enable bit after termination | 1.50 s | 1.50 s |

After the 4.340 V observation it took two seconds to see the new
selector. Charging resumed ten seconds later. The median PMIC minus BQ
gap was 45.07 mV at the higher setting and 23.62 mV at the lower setting
over 1,343 and 4,496 pairs. One PMIC shadow mismatch was excluded before
the step. The median reduction at 73 shared BQ levels was 21.73 mV.
After the first settled crossing of 4.359 V the battery gained another
60.64 mAh by integration and 61 mAh by remaining capacity over 461 s.
The external readings dipped below that voltage again during the interval.

The last taper and first termination samples both read +474 mA at 4.380 V.
The fixture now replays those observations on the lower setting and
checks that the termination holds as the battery voltage relaxes.
Both runs stopped below the requested 100%. Neither the measured voltage
gap nor the added charge establishes the internal cause of termination.
Keep all cutoffs in place.

## A second battery at 100%

On another handset the reported percentage reached 100% while the
PM8150B still reported state 3 with +492 mA at the battery. The first
observed enabled 0x45 followed the kernel Full status by 1057 seconds.
Measured battery current reached zero another two seconds later. The
enable bit stayed set for the entire 30-second follow-up. Here a null
`disable_delay_s` means no observed software disable. The hardware stop
is visible in the status and current even with the enable bit set.

The fixture replays the observed 82% transition, continued charging at
100%, taper, termination and zero current. It checks that the lower
battery ceiling and the 1.5 A input allowance persist. The driver only
latches early termination when the gauge is below the target. The 92%
example above covers that case. The replay injects the hardware status
separately and cannot predict when it will change.

## One attachment through two threshold stops

Use the same ordinary PD adapter throughout a 75–80% recording. Keep
the cable connected after the first stop. A locked phone may draw almost
all its power from USB during hold. If ordinary use draws enough to reach
75%, let the phone idle again while it charges. Otherwise record the
partial result and leave the limits in place.

Run the observer locally on the phone so a lost SSH connection cannot
truncate the recording. Use a fresh private file, a fixed sample count
and time and size limits. For example, 12,000 samples take about 100
minutes at 2 Hz. Allow time for startup and check free space before
recording. Verify the completion record and sample count after transfer.
A partial file is useful for diagnosis only.

```sh
python3 -IB test-cycle.py
python3 -IB cycle.py < wall.jsonl
```

The report gives the last observed stage. It requires a complete capture
with input context at 2 Hz. It ignores host-port startup before the first
steady 1 A PD setting. From there it rejects supply changes, enabled
termination on either status read, a charger fault or a changed float
setting. A gap over 550 ms invalidates the capture.

A 500 mA selector during hold is also normal on the installed driver.
Look for the loaded 4.340 V crossing followed by at least five seconds
of positive current with 500 mA selected and a 1.5 A input budget before
the first stop. The gauge can reach 80% one sample either side of the
enable change. Both stops require evidence for that edge. During hold
look for USB supplying the phone with the main charging command off.
Check signed net charge separately from any changes to the gauge model.

A warm restart keeps the USB limit at 900 mA. Charging can resume
immediately if the battery limit stays at 500 mA. A change to 1 A
requires a five-second pause with charging disabled and USB input
suspended, even though the USB limit stays the same. A cool restart
raises the USB limit to 1.5 A and requires the same pause.

At each stop the driver also waits five seconds to discard
the old current average before USB powers the phone again. That makes
ten seconds when the limits change and five if already at 500/900 mA.

Both modes check the entire pause, allowing 550 ms of timing uncertainty
at 2 Hz. A read can span cutoff or release. In between, the command,
status, input suspension and limits must agree with the expected state
on every reading. Both hardware input limit reads must match the new
setting when input resumes.

The report requires positive net charge after restart and another settled
500 mA interval with the higher input allowance. The final stage,
`second hold`, also requires five seconds of continuous USB supply
with no net cell gain at the end. Review the reported times, current
integrals, fresh gauge counters where available and device logs before
drawing a conclusion. Sampling cannot prove the state of an internal
driver flag or exclude changes between readings.

### Check the thresholds independently of the lower step

When the rise ends before the recorder sees a loaded 4.340 V reading,
the default report cannot verify a retained 500 mA finish. Review the
threshold cycle separately on the same complete recording.

```sh
python3 -IB cycle.py --threshold-only < wall.jsonl
```

A result marked `scope: threshold only` uses the same attachment, timing,
fault, guard and threshold checks. It requires a net battery gain on
each rise, with five seconds of positive current within the selected
500 mA or 1 A limit on a 1.5 A input budget. During the first USB hold
it requires a net loss before restart. The `restart` entry distinguishes
the programmed battery current limit (`battery_limit_ma`) from the USB
input limit (`input_ma`). Read the measured currents separately.

Only `second hold` documents a complete 80 → 75 → 80 cycle. Even that
result in this mode cannot verify that a lower finish was retained.
Never join interrupted recordings to fill in a missing restart.

### A stop just below the test voltage

On December 27 another 75–80% run reached 80% with a maximum observed
BQ voltage of 4.339 V while enabled. The cutoff sample spanned the
change from enabled to disabled. The driver selected 500 mA with charging
off, then restored USB input at a 900 mA limit. The gauge settled at 79%.
The recorder saw no active 500 mA finish on wall power. Its voltage reads
are independent of the driver's, so a crossing between samples is possible.

The paired cases in `finish_at_cutoff` vary the voltage at the 80% audit
by one millivolt. Both start at 4.339 V and both inhibit charging with
the same selectors. On the same attachment, with all subsequent reads
below 4.340 V, simulated warm and cool restarts at 75% reveal the
difference. The 4.339 V case resumes at 1 A and the 4.340 V case at
500 mA. Whenever either limit changes, the fixture checks that both
paths are still off at 4,999 ms and enabled at 5,000 ms. These are
offline driver results. An idle selector alone cannot establish which
case occurred on the phone.

## Power during threshold holding

For a complete 75–80% capture, select the interval of interest by sample
number. Count the first measurement as 1 and include both endpoints.
For example, compare three minutes of app use with a later idle minute.

```sh
python3 -IB test-hold-power.py
python3 -IB hold-power.py 1721 2081 < wall.jsonl
python3 -IB hold-power.py 2231 2351 < wall.jsonl
```

The selected window must show the same 5 V, 3 A PD source throughout,
900 mA input enabled, charging off and the 500 mA battery selector.
Supply changes, transitions, missing time and offline input invalidate
the window. Compare the result with other windows on the same device.
A current of at least 880 mA counts toward `near_limit_samples` to show
how often input approached its ceiling within 20 mA.

The report integrates the product of measured voltage and current at
each input over time. Positive battery power indicates a net gain in the
cell. Negative means the battery helped run the phone. Voltage and current
are sampled sequentially. The estimates do not separate conversion losses from
system use. They cannot identify which app drew power or predict how
much a higher ceiling would save.
