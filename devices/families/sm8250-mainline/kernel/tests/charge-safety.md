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
The old `verify-charge-threshold.sh` covers the initial patch only; it does
not represent the current safety implementation.

`qcom_smbx.hold_balance=1` is an experimental, default-off boot/module option.
It requires USB holding and `qcom_smbx.watchdog_afp=1`; neither phone enables
it by default. Signed gauge estimates use a provisional 0.5 mAh allowance
and bounded discharge credit. Input stops at the allowance until observed
discharge repays the debt. Reconnects and deliberate stops preserve debt;
missed active samples and uncertain cutoffs fault the account. Successful,
policy-permitted active charging starts a new account. Full suspend still
cuts input. The 500 mA input setting uses the tested HC mode when opted in.

Host tests do not calibrate the gauge, prove battery charge accuracy, model
kernel concurrency, or qualify physical charging sources. Exact-kernel
compilation, bounded Chimera trials, normal boot/lifecycle checks and source
qualification remain necessary before enabling this option or promoting it
to Crystal.
