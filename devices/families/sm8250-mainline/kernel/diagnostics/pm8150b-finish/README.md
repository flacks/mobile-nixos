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
Neither trial exercised Maximum Charge or a natural restart at 75% after
an 80% hold on the same connection. Keep the diagnostic separate pending
those checks.
