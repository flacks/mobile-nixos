# OnePlus 8 Higher Current Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Prepare an explicitly opted-in, fixed-5 V 1.8 A input /2 A FCC candidate without changing either phone.

**Architecture:** Extend the existing serialized charger owner. Separate source capability from policy-selected current; use one capacity decision and one FCC/ICL transaction, with fresh skin readings and existing cutoff, watchdog and accounting machinery.

**Tech Stack:** Linux C, actual-C injected-I/O fixtures, device tree/YAML, Nix native ARM builds with persistent ccache.

**Spec:** ../specs/2026-11-12-oneplus8-higher-current-design.md (approved SHA ad1c6cf22a9261c9c776a85844d9fb711c01a62e40ecfbcc17c24e1d6bec9705).

## Global Constraints

- Fixed 5 V; input 1.8 A /FCC 2 A only with explicit paired opt-in. Each boot requests 900 mA.
- Existing 1 A /900 mA and legacy/held 500 mA remain independent. Held accounting bounds, watchdog deadlines and five-second drain remain unchanged.
- Higher entry: cell 18–<43°C /skin 0–<36°C; retention: cell 16–<45°C /skin 0–<38°C. Invalid skin denies higher mode.
- Preserve 75/80 thresholds and owner settings; no phone deployment, current change or reboot authorized.
- Author Jean Lucas <jean@4ray.co>; native ARM only Ideal/Pyrocene with production persistent ccache and local jobs disabled.

## Review Focus

- Supplier changes between initial and final reads must prevent enable/release; test in Task 2.
- ICL policy derating at 76% must preserve the active cycle, while detach ends it; test in Task 2.
- High current averages during holding entry cannot accrue debt/credit or reopen input; test in Task 2.
- Missing/slow skin conversions must deny higher mode without weakening watchdog deadlines; test in Task 2.
- Partially specified opt-in or mismatched battery ceiling must reject behind verified cutoffs; test in Task 1.

---

### Task 1: Explicit configuration and source budgets

**Files:** new `devices/families/sm8250-mainline/kernel/patches/0104-power-supply-qcom-smbx-higher-current.patch`; modify `kernel/default.nix`, `kernel/tests/qcom-smbx-charge-control-mocks.h`, `kernel/tests/qcom-smbx-probe-cases.c`, and `kernel/tests/qcom-smbx-charge-control-cases.c` under the same family directory.

**Interfaces:** `struct smb_chip` gains `higher_input_ua`, `higher_fcc_ua`, `higher_temperature_ready`, and `charging_skin_chan`. DT properties `qcom,higher-input-current-microamp` and `qcom,higher-charge-current-microamp` must equal 1800000 and 2000000 together. `smb_source_get_limit(chip, unsigned int *limit)` returns the stable admissible source/request budget, reserving >900 mA for explicit Type-C/PD only. Existing normal input ceiling remains 900000. Runtime setter maximum uses the higher field only when opted in.

- [ ] Add one actual-C case for paired opt-in, initial 900 mA request and battery ceiling 2 A; run against baseline and observe failure.
- [ ] Implement configuration parsing/validation and ceiling selection; keep inherited tests green.
- [ ] Add then implement source/request cases: 1.8 A, 1.5 A→900 mA, legacy DCP/CDP→≤900 mA, provider allowance independently ≤900 mA; reject incomplete or invalid pair.
- [ ] Run `rtk proxy python3 devices/families/sm8250-mainline/kernel/tests/verify-charge-safety.py --kernel-source /nix/store/61n56xm0f99hn5rzpl9nhj77malkcmzq-source`; expected exit 0, every actual-C check passes. Commit source/fixtures with Jean identity.

### Task 2: Serialized phase and thermal transactions

**Files:** extend 0104, `kernel/tests/verify-charge-safety.py`, mocks/cases/sleep-cases, and `kernel/tests/charge-safety.md`.

**Interfaces:** `smb_higher_rate_prepare(chip, source_limit, capacity, cell_temp, cell_current, audit_started, bool *ready)` owns high-opt-in FCC/ICL transactions; ordinary configurations retain `smb_active_fcc_prepare`. `smb_higher_rate_select` derives target FCC/ICL from one phase snapshot and fresh `iio_read_channel_processed`. Revalidation uses the same phase snapshot and fresh thermal/source evidence before enable/release. Lifecycle cutoff clears higher hysteresis.

- [ ] Add one end-to-end actual-C admission case; observe baseline failure, implement one transaction under `charge_control_lock` with both cutoffs verified, FCC/ICL/mode readbacks and five-second drain, then verify green.
- [ ] Add/implement vertical cases for cell and skin hysteresis boundaries, failed/implausible/slow skin, source <1.8 A, user lowering request, and opt-out with zero skin reads.
- [ ] Add/implement transitions at 75/76/80%, preserved active latch and held debt, stale high-current drain, detach/reset, sleep preparation/resume and hard fault. Higher admission clears on these lifecycle boundaries.
- [ ] Inject FCC/ICL/mode/cutoff/readback failures and final source/temperature/deadline changes. Assert both cutoffs, coherent selectors/config-invalid state, unchanged held budgets. Confirm numeric STATUS=0 containment.
- [ ] Run the complete actual-C command from Task 1; expected all inherited/new cases pass with UBSan and warning-as-error compilation. Commit.

### Task 3: Passive sensor, binding and native verification

**Files:** new 0105 binding patch; new 0106 passive sensor DTS patch; register in `kernel/default.nix`; update fixture documentation and canary build inputs under external evidence directory (no normal high opt-in).

**Interfaces:** passive PM8150B USID2 THM1 `channel@4d` (`ADC5_AMUX_THM1_100K_PU`), label `charging_skin_therm`, 1:1 prescale, ratiometric, `qcom,hw-settle-time = <200>`. Higher canary adds charger IIO name `charging_skin`, paired properties, and battery ceiling 2 A; shared normal policy remains unchanged.

- [ ] Add failing binding/DTS reconstruction checks, then implement the passive channel and paired-property schema, retaining existing channel names and old configuration compatibility.
- [ ] Run actual-C suite and available binding/DT checks; expected exact reconstruction, valid mapping, no new boot argument.
- [ ] Compile focused Kbuild/modpost on Ideal/Pyrocene with verified production persistent ccache (`--max-jobs 0`); preserve each device's qualified configuration. Expected clean native build; save hashes/logs.
- [ ] Obtain one independent exact-source review, resolve important findings with failing regression tests followed by green suite, commit. Prepare concrete full-image build/inspection only from canonical reviewed source; any phone action remains a later approval.
