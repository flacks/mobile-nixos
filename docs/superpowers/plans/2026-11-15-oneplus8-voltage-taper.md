# OnePlus 8 voltage-aware taper implementation plan

> **For agentic workers:** Use superpowers:executing-plans to implement this plan task by task. Steps use checkbox tracking.

**Goal:** Keep useful fast bulk charging, then enter the qualified lower pair before the loaded voltage reaches float, without restart oscillation.

**Architecture:** An opt-in SMB5 state belongs to the physical source session, separately from thermal, FCC-transition and SOC state. Conservative priming earns bulk admission; taper or unexpected termination cannot be undone by relaxed voltage or routine lifecycle cleanup. Reuse the existing serialized programming/drain/release transaction and independent protections.

**Tech stack:** Kernel C, Nix patch ordering, DT YAML, actual-C injected-I/O fixtures, native aarch64 Nix builds.

**Spec:** `../specs/2026-11-15-oneplus8-voltage-taper-design.md`, owner-approved SHA `ef1e93cbfb066d8f57c04aac4d8763bc2050ceb3989c8c21a69d711b9ac82dec`; fresh design review and implementation criteria are in the voltage-taper artifact directory.

## Global constraints

- Preserve 4.4 V float, 2 A maximum FCC, thermal/OV/current/watchdog protections, requested 3 A ceiling, user thresholds and settings.
- Opt-in candidate taper is 4,250,000 uV; entry is 4,150,000 uV. Both are experimental, not calibrated compensation.
- Priming/taper pair is at most 1,500,000 uA input / 1,000,000 uA FCC; weaker existing limits win. No hybrid high-input/low-FCC pair.
- Prime only from exact, enabled, physically verified lower hardware with 800,000..1,000,000 uA positive current. Two distinct samples need 5,000..15,000 ms spacing; invalid/interrupted samples discard incomplete priming.
- Fresh late voltage-to-final-enable/input-release budget is strictly less than 1,000 boottime ms, credited before acquisition and checked after trailing I/O. No timestamp extension.
- Taper/termination reset requires successful direct physical USB-absence evidence. Unknown initialization starts conservatively. Suspend, cutoff, user settings or supplier notifications alone do not clear a latch.
- Source scope: implementation, tests, local commits/integration and native builds. No push, phone connection/action, reset, reboot or current request is authorized by this plan.
- ARM compilation only on Ideal/Pyrocene, persistent `/var/cache/ccache`, exact derivation gate and local jobs zero. Author/committer Jean Lucas <jean@4ray.co>.

## Review focus

- A rapid notification burst must not count the same loaded interval twice; task 1 tests exact minimum/maximum spacing and source interruption.
- Main-enable/input-release readbacks can block past the late voltage deadline; task 1 injects each tail I/O delay/failure and requires final cutoffs.
- A pre-threshold state 5 can occur before the proposed voltage point; task 1 verifies contained holding and no repeated restart across setting/source events.
- Property-alone or parse failures can occur while firmware left charging on; task 2 tests both cutoff failures before rejecting malformed opt-in.
- USB-attached low-SOC boot needs eventual high input without relying on root userspace; task 1 tests priming and the existing at-least-1.8 A boot-intent progression.

## Files and interfaces

Kernel package root: `devices/families/sm8250-mainline/kernel/`.

- Create `patches/0113-power-supply-qcom-smbx-preemptive-voltage-taper.patch`: changes actual `drivers/power/supply/qcom_smbx.c`.
- Create `patches/0114-dt-bindings-power-supply-qcom-smbx-voltage-taper.patch`: changes `Documentation/devicetree/bindings/power/supply/qcom,pmi8998-charger.yaml`.
- Create `patches/0115-arm64-dts-qcom-instantnoodle-voltage-taper.patch`: adds the property only to selected higher-current DTS.
- Modify `default.nix`: driver/binding unconditional, DTS adjacent to 0107 under `higherCurrentCharging`; ordinary DTS remains absent.
- Create `tests/qcom-smbx-taper-cases.c`; modify actual-C extraction, private fixture fields/I/O hooks, probe cases and focused binding checks. Do not mirror a rewritten algorithm in Python.

Planned private helpers (all `static`, consumed only by the opt-in driver):

- `void smb_taper_invalidate_prime(struct smb_chip *chip)`: discards incomplete or interrupted bulk eligibility, preserves session latches.
- `void smb_taper_reset_source(struct smb_chip *chip)`: resets session state only after verified physical absence.
- `int smb_taper_read_voltage(struct smb_chip *chip, int *uv, u64 *started_ms)`: validates an acquisition against existing battery limits; timestamps before the getter.
- `int smb_taper_observe(struct smb_chip *chip, bool active, int capacity, int current_ua)`: observes exact verified lower operation, updates priming/taper/termination; returns I/O errors through existing cutoff handling.
- `void smb_taper_cap(struct smb_chip *chip, unsigned int *fcc, unsigned int *input)`: pure conservative cap on the already source/thermal-bounded pair.
- `int smb_taper_final_admit(struct smb_chip *chip, unsigned int source_limit, bool active, int cell_temp, u64 *deadline_ms)`: late voltage-only admission recheck without promotion from a post-cutoff relaxed voltage.
- `int smb_taper_deadline(struct smb_chip *chip, u64 deadline_ms)`: checks the same deadline through main and input release, then invokes existing error containment on expiry.

Private state must independently distinguish unknown/priming, earned bulk, latched taper and unexpected termination. Keep it separate from `higher_temperature_ready`, source caches, `fcc_resume_active` and SOC inhibition. Helpers are internal implementation boundaries; do not expose a new userspace ABI or boot parameter.

### Task 1: Guarded state and real serialized-path regression tests

**Consumes:** Existing patched charger and actual-C fixture. **Produces:** Opt-in internal behavior and tests, with default behavior unchanged.

- [ ] Add actual-C RED cases before driver implementation: unknown initialization stays lower; 4.15 V plus exact current/hardware and samples at t=0/t=5s earns bulk, while rapid duplicates, gap >15s, stale/failed current/voltage, cutoff, source events and suspend do not.
- [ ] Add RED boundaries at 4,249,999 / 4,250,000 uV: one demotion to exactly the existing lower pair; relaxed voltage, source renegotiation, manual stop, sleep and settings changes cannot clear it. Verified physical removal resets and reconnect re-primes. Preserve an active 76% cycle and the original 3 A request.
- [ ] Add RED active state-5-below-end cases, including voltage below 4.25 V and main enable still set: no automatic restart, safe accounted holding or input cutoff. Normal 80% inhibition and later same-source 75% resume remain distinct.
- [ ] Add RED final-voltage crossings and 1,000 ms expiry at getter, source/mode checks, enable write/readback and input-release write/readback. Independent OV/watchdog faults retain priority; stale data never release the old pair.
- [ ] Run `rtk proxy python3 devices/families/sm8250-mainline/kernel/tests/verify-charge-safety.py --source <artifact candidate driver> --report <artifact RED report>`; observe expected failures against the unchanged parent. New fixture declarations may represent needed private fields; driver behavior remains the actual parent until RED is recorded.
- [ ] Implement the helpers and wire source reset, safety snapshots, selector, final admission and contained holding through the existing lock/transaction. Do not clear latches in generic helpers or promote during late readback. Verify the generic BQ voltage/current property read semantics before calling acquisitions fresh.
- [ ] Add/execute low-SOC software progression: valid 3.6 V+ sufficient fixed source can prime, admit existing high input and satisfy the unchanged early-boot power predicate without root-user-service dependence.
- [ ] Run all existing actual-C cases plus new cases with UBSan/Werror; require GREEN. Generate 0113 against the exact parent and verify the actual driver rebuilt from the patch matches the tested candidate byte for byte.

### Task 2: Binding, early probe and selected shared DT

**Consumes:** Task 1 driver helpers. **Produces:** Complete opt-in validation and selected OnePlus 8 configuration.

- [ ] Add RED schema/probe cases for `qcom,higher-current-taper-microvolt = <4250000>`, missing/partial dependencies, unsupported generation, wrong value, read fault and missing battery data. On SMB5, inherited charging must be cut before a rejection; inject each independent cutoff failure. Absence stays compatible.
- [ ] Validate against the effective quantized float, explicit battery ceiling and complete existing higher-current/source/safety/AFP/hold configuration. Entry must be below taper, conservatively below float. Parameter validation must not assume a safety property was parsed successfully.
- [ ] Implement 0114 and 0115, selecting the DTS property only in the higher-current profile. Keep ordinary DTS absent and add no command-line bytes.
- [ ] Extend focused schema tests and actual probe tests; execute ordinary/higher 1.8 A/higher 3 A/boot-intent configurations. Require GREEN and unchanged baseline behavior.
- [ ] Reconstruct actual configured kernel sources and validate patch application with zero fuzz, binding and selected DTS; validate host Nix formatting and `git diff --check`.

### Task 3: Source acceptance and native build

**Consumes:** Passing task 1/2 artifacts. **Produces:** Reviewed exact source and retained native build evidence, without phone action.

- [ ] Run final full relevant checks once; independently review the concrete branch and all seven fresh-design implementation criteria. Address reproduced findings with RED/GREEN before proceeding.
- [ ] Commit with the required author, then integrate the exact reviewed source into the canonical Mobile checkout without reset/force/push. Preserve unrelated generated files. Verify clean tracked source and ancestry before native build.
- [ ] Evaluate normal production configurations with an explicit local canonical Mobile source override, without writing locks or changing private profiles/pins. Record exact source SHA/NAR, kernel derivations, flags, assertions and the unchanged 5%/1.8 A boot gate and <=511-byte command line.
- [ ] Before every kernel realization, derive the exact ccache wrapper and prove persistent cache/arch/local-jobs-zero. Reuse the verified normal-build gate structure, not a stale recorded approval. Build only native ARM with explicit Ideal/Pyrocene builders and retain outputs with owned GC roots.
- [ ] Inspect final kernel/DT/module/build identities and rerun only checks affected by new changes or failures. Update task22 Doing, evidence, XWiki and notes. Prepare a concrete future hardware packet separately; do not stage or run it under source approval.

## Execution decision and self-review

The owner explicitly approved source implementation, focused tests and native builds. Execute inline in the existing session because the source state, transaction and probe paths are tightly coupled; request independent final review. This is an implementation-method choice within that authorization, not a new permission gate. Design, state/edge timing, DT dependencies, boot progression and native-only limits map to the tasks above. The physical/comparator qualification limitations remain explicit.
