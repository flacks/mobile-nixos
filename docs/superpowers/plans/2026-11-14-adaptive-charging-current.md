# OnePlus 8 adaptive 5 V input current implementation plan

> For agentic workers: REQUIRED SUB-SKILL: Use superpowers:executing-plans for inline execution of this approved source work.

**Goal:** Admit an advertised 1.5 A fixed 5 V source at 1.5 A input and the existing 1 A battery allowance, retaining the qualified 1.8 A / 2 A maximum and every existing admission guard.

**Architecture:** Extend the current serialized SMB5 rate owner. Source rounding selects 1.5 A; the same temperature-qualified selector prepares either intermediate or highest rate behind both cutoffs. Thermal retention belongs to a physically admitted elevated input rate, including 1.5 A. No second policy daemon or new boot argument.

**Tech Stack:** Kernel C delivered as ordered Mobile NixOS patches; actual patched-C fixture with injected I/O and UBSan; native aarch64 production kernel toolchain with persistent ccache.

**Spec:** Owner-approved `nixos-instantnoodle/docs/superpowers/specs/2026-11-14-oneplus8-adaptive-current-pd-warp-design.md`, design commit `1151f68256a9775331708dac29f54a4c2bfb0abe`, SHA256 `dabe4df96c860aac7e31c1b609068fff117df6e4e8f8a42c641e0d35cea7a946`.

## Global Constraints

- Start from Mobile commit `4fd4a70282c8298f31c174f0aab97daa4835089b` in the `adaptive-charging-current` worktree. Preserve canonical checkouts and unrelated changes.
- Author commits as Jean Lucas <jean@4ray.co>.
- Approval covers source, tests and native builds. No phone installation, reboot, current/voltage request or Warp command.
- Retain 75/80 policy, legacy/default USB budgets, full cutoff/readback/watchdog handling, current drain and suspend derating. Without the existing higher opt-in, behavior stays unchanged.
- Below-reserve boot still requires effective input >=1.8 A; 1.5 A must not satisfy it. Actual below-5% qualification remains deferred.
- PD/Warp are subsequent capability-gated work under the approved overall design. This slice does not enable higher voltage or an MCU charging path.
- Before any kernel realization, verify the exact production-derived build uses `ccache-links-wrapper`, persistent `/var/cache/ccache`, native Ideal/Pyrocene and `--max-jobs 0`. No ARM emulation or local cross compilation.

## Review Focus

Check transitions as well as scalar rounding: guard ownership for intermediate FCC=1 A, source replacement within the 75–80 band, user requests versus physical source changes, entry versus retained thermal limits, failed/stale final reads, cutoff and selector readbacks, stale current averages and sleep preparation. Verify that a higher-off configuration cannot inherit a 1.5 A admission. Kernel locking/concurrency and physical thermal calibration remain outside host fixtures.

### Task 1: Extend and verify the existing rate owner

**Files:**
- Modify `devices/families/sm8250-mainline/kernel/tests/qcom-smbx-higher-current-cases.c`.
- Add `devices/families/sm8250-mainline/kernel/patches/0110-power-supply-qcom-smbx-adaptive-input-current.patch`.
- Modify the ordered patch list in `devices/families/sm8250-mainline/kernel/default.nix`.
- Update `devices/families/sm8250-mainline/kernel/tests/charge-safety.md`.

**Interfaces:** `smb_source_round_limit`, `smb_higher_rate_select`, and final `higher_temperature_ready` publication in `smb_charge_control_apply_locked`. Keep function signatures and properties unchanged. Existing sysfs setter already accepts requests throughout 100 mA..1.8 A; no new setter ABI is needed.

1. Add actual-C cases for explicit Type-C and fixed PD 1.5 A sources, intermediate numeric request on a 3 A source, below-step rounding, and highest-rate preservation. Add lifecycle cases for initial preparation/drain, physical admission, 36/38 C skin hysteresis, sensor failure/staleness, reductions at 76%, 80% holding, sleep derating and source replacement. Inject selector/cutoff failures for the intermediate path.
2. Run `rtk proxy python3 -I devices/families/sm8250-mainline/kernel/tests/verify-charge-safety.py --kernel-source /nix/store/61n56xm0f99hn5rzpl9nhj77malkcmzq-source --report <artifact-root>/red.json`.
   Expected: new 1.5 A behavior fails against the reconstructed current production driver; existing cases still pass. Inspect the named failures, not only the exit code.
3. Reconstruct the driver using every listed patch with fuzz disabled. Produce a minimal follow-on patch: round budgets >=1.5 A down to 1.5 A; allow temperature-qualified elevated input when rounded budget is at least 1.5 A; keep FCC at the lower qualified 1 A for intermediate input and at 2 A for the full configured high input. Publish higher hysteresis after a fully successful elevated-input admission, not after preparation. Do not alter lower-rate fallback.
4. Add that patch after the existing boot-request charger patch in `default.nix`; run the same actual-C suite and the higher-current binding verifier. Expected: all tests pass, no warnings or sanitizer errors, every patch applies with zero fuzz.
5. Document software-only scope and the unchanged below-reserve gate. Commit tests, patch, patch list and documentation.

### Task 2: Compile and review the exact changed driver

**Files:** Build/review evidence under the external artifact directory; no product behavior beyond Task 1.

**Interfaces:** The exact production kernel derivation supplies the native build environment, normalized config, module ABI and persistent ccache. The changed driver is compiled with warnings as errors and linked with MODPOST; source identities must match Task 1.

1. Inspect the production build and previous focused-module build recipes. Construct the smallest production-derived native build that applies the new patch and compiles/links `qcom_smbx.ko`; do not launch a cold generic kernel build.
2. Save the exact derivation/compiler/ccache gate and realize only on Ideal/Pyrocene with local jobs disabled. Expected: driver object and module link succeed, no compilation warnings, source SHA matches the host-tested patched driver. If production-derived focused build is unavailable, use the exact production kernel build with the same gate.
3. Request one fresh-context review of the committed branch, approved spec, actual-C results and native build evidence. Address important findings with a failing regression before the correction and rerun the affected suite. Preserve review limitations honestly.
4. Record the verified source state and remaining physical qualification in Vikunja task 22 (Doing), memory and project notes. No phone mutation or publication is implied by this plan.

## Next independent slice

Complete the pinned OEM PD voltage-selection and Warp GPIO/MCU ownership map against the board configuration. Use proven board capability to choose a bounded PD implementation, then a default-off Warp transport/policy port. New physical modes get a separate concrete test packet; the present source approval does not authorize phone trials.
