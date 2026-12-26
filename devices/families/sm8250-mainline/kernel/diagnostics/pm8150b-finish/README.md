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
