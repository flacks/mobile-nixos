# OnePlus 8 charging with higher current from standard USB-C sources

Author: Jean Lucas <jean@4ray.co>

Status: proposed source design, awaiting owner approval. No implementation or new hardware action is authorized by this document.

## Intent and decisions

The owner prioritized higher charging current over boot-argument cleanup and selected the stock-referenced target: up to **1.8 A USB input and 2 A battery FCC at fixed 5 V**. Preserve the user's 75/80 thresholds, power mode, radios and suspend settings. Qualify on Chimera before Crystal.

Improve on the qualified approximately 4.27 W input and 0.60–0.62 A net battery current. A 1.8 A input allowance gives a nominal 9 W input ceiling; actual battery power/current still depend on conversion, cable loss, battery voltage and phone load. Do not promise 9 W into the battery or measured 2 A charging.

## Approaches

- **Selected:** 1.8 A input /2 A FCC, with the real stock charging-skin sensor, separate active/holding budgets and verified lower-rate fallback. This reaches the next useful stock reference with additional thermal/source qualification.
- **Not selected:** 1.5 A input /1 A FCC first. Smaller electrical step, but it still needs phase-dependent input handling and another qualification before the selected target. The owner explicitly chose the larger target.

No 3 A input, higher-voltage PPS, Warp, charging UI, Android removal or bootloader work. Task #36 remains independent: no additional kernel command-line parameter is needed for this feature.

## Evidence and present behavior

Foundation is Mobile NixOS `a7c928ec`. Both phones qualified the guarded 1 A FCC /900 mA input canary. The driver separates legacy/held 500 mA FCC from active 1 A, verifies FCC programming, preserves logical charging through policy changes and drains old averaged current for five seconds before reopening input.

`smb_source_round_limit()` currently admits only 100/150/500/900 mA. `smb_source_apply_limit()` treats a changed programmed input budget as a source change and ends the charging cycle. Reusing that effect for thermal/phase selection would incorrectly stop charging within the 75–80% band. The existing hold probe also requires the 900 mA ceiling. Raising one shared scalar is insufficient.

Stock reference: OnePlusOSS/android_kernel_oneplus_sm8250 commit `cad09e061ef6cf689a4a1e54d27562e0f042236a`. `kona-oem.dtsi` supplies normal 2 A FCC /1.8 A input. `instantnoodle.dtsi` supplies PD skin thresholds 38/36°C. The PD worker votes 2 A input when hot, or 1.8 A during calls. These are input votes, not an OEM FCC cutoff curve.

Stock charging skin is **PM8150B, USID2, AMUX THM1, channel 0x4d, 100 kΩ pull-up**. Current images lack this channel on that PMIC; their existing `skin_therm` labels refer to different inputs. Use a distinct `charging_skin_therm` label, not a relabeled substitute.

Stock/mainline match 1:1 prescaling, ratiometric calibration, 200 µs settling, 1.875 V reference and full-scale code 0x70e4. Their 34-point NTCG104EF104 curves agree after microvolt/millivolt normalization. Source-derived enumeration of 32768 raw codes finds mainline minus stock 0–85 milli°C over stock 0–60°C, and 0–52 milli°C near 35–39°C; rounding never reports cooler. This establishes conversion compatibility, not physical calibration of an individual phone.

The old unused contingency `input_current_limit=0` would be rejected by the existing setter. Do not copy it into the new packet. The current **STATUS=0** manual cutoff is supported, serialized and covered by actual-C tests; power-supply sysfs accepts numeric enums. Use that existing route and verify both cutoffs for containment. Public status-ABI redesign is outside this change.

## Proposed behavior

### Three rates and an initially conservative request

Preserve these distinct limits:

| State | Battery FCC allowance | USB input ceiling |
|---|---:|---:|
| Legacy/threshold holding | 500 mA | at most 900 mA |
| Already-qualified active mode | 1 A | at most 900 mA |
| New higher mode | 2 A | at most 1.8 A |

Every input limit is additionally clamped by actual source capability and user request. Lower-budget sources retain their qualified behavior. Holding positive-current and unobserved-tail bounds stay 500 mA, the debt budget stays 1.8e9 µA-ms, and the one-second sample cadence /1.5-second maximum gap do not change.

Add two explicit higher-mode DT properties for 1.8 A input and 2 A FCC, required together with the named skin IIO channel and existing safety/AFP/hold capabilities. Exact property names are a builder choice. Keep the existing qualified active-FCC property at 1 A and existing normal input property at 900 mA. The battery-info absolute FCC ceiling becomes 2 A only on the opted-in candidate; validate against the new higher field while retaining independent qualified and legacy targets. Configurations without the new opt-in must retain prior behavior.

**Every boot starts with requested input 900 mA.** The new sensor and driver therefore cannot request higher current merely by booting. After exact image attribution and physical sensor/source checks, a later approved canary may make **one explicit 1.8 A `input_current_limit` request** using the existing power-supply setter. Extend request validation only to the opted-in maximum and serialize it with the same charge-control lock. Keep requested and programmed limits separate; the getter continues reporting effective programmed input, and an accepted request does not guarantee higher admission.

A successful canary may retain the higher request for its current boot. The next boot returns to 900 mA until a later qualified persistent policy is integrated. Do not add a new daemon or repeated write loop now. A smaller user request must be honored immediately through verified rate transition; ordinary mode changes preserve the active-cycle latch.

### Source admission and phase

Require a complete stable fixed-5 V explicit Type-C or PD contract, source capability at least 1.8 A and user request allowing 1.8 A for the new mode. Preserve all voltage/type/presence checks, the existing 3 A source-value sanity bound and full supplier revalidation immediately before input release. USB generation, charger wattage or a source label alone is insufficient.

Add the 1.8 A rounding level without rounding a 1.5 A advertisement upward. For this first target, sources below the full higher-mode budget keep at most the qualified 900 mA path; optimized 1.5 A operation is a later qualification. Default-Rp/SDP still uses 100 mA before enumeration and the actual configured allowance afterward. Keep the gadget provider's independent 0–900 mA validation unchanged. CDP/DCP/default handling must not gain the new mode merely because a board maximum increased.

Read one validated capacity sample and derive desired logical charging/holding phase once. Select FCC/ICL from that phase, source, request and thermal admission. A genuine detach/reset/contract loss or intentional suspension ends the old cycle. A policy-only ICL/FCC change must not call a source-change path that resets the latch. Preserve ongoing charging at 76% through thermal rate changes; never restart it at 80% because the rate changed.

### Sensor and thermal policy

Add the passive PM8150B THM1 channel using the stock mapping/configuration and existing mainline conversion. No guessed curve, ambient substitute, new thermal governor or background sampling daemon. The charger reads processed milli°C through normal IIO ownership when evaluating higher mode; the ordinary 900 mA path gains no extra thermal polling.

Physically validate plausible readings under the qualified 900 mA policy **before** the explicit higher request. Do not program ADC registers outside the IIO owner or unbind the shared ADC/charger. The DT change requires a rebuilt, attributed boot image.

Builder proposal for the first qualification envelope:

- Give higher admission its own hysteresis state. Enter with cell **18 ≤ T <43°C** and skin **0 ≤ T <36°C**. Once admitted, retain only with cell **16 ≤ T <45°C** and skin **0 ≤ T <38°C**. The qualified 1 A mode keeps its existing temperature behavior independently.
- Leaving this region selects qualified 1 A /900 mA only if that mode's own checks pass; otherwise legacy charging or the existing hard cutoff applies.
- Missing, failed, stale or implausible skin data clears higher admission. Never replace invalid data with stock's synthetic 25°C. Such data deny the new mode; lower charging remains possible when its independent checks pass.
- Source change/removal, request below 1.8 A, holding entry, sleep preparation or hard fault clears higher admission. Resumption needs fresh source/thermal/watchdog evidence; a cached pre-sleep temperature cannot grant it.

The 36/38°C thresholds with fallback to 1 A /900 mA are a **new conservative rate policy**, not a claim to reproduce the OEM 2 A input vote or an OEM FCC curve. These details need owner design approval. Room-temperature qualification will not establish the whole thermal range.

Retain hard cell 5–45°C bounds, 4.4 V float, independent 4.435 V cutoff, valid cell presence/voltage/current, die/connector protections, powered-input qualification, and verified watchdog AFP/deadlines. No new comfort or equivalent-skin claim.

### One owner for rate transactions

Under the existing charge-control lock:

1. Validate physical input, cell/hard protections, watchdog and one capacity sample; determine source and desired phase/rate.
2. Before changing FCC/ICL, verify main charging off and input suspended. Preserve logical cycle state only for a policy transition.
3. Program representable FCC/ICL and all mode bits; read back each before publishing expected selectors. A partial/uncertain write keeps both cutoffs with coherent invalid/fault state. Never assume the old setting survived.
4. On reductions/holding entry, keep both paths off through the five-second averaged-current drain and require fresh eligible current. A stale 2 A average must not become held debt/credit or permission to reopen. The larger uncertainty bound is usable only while both cutoffs are verified off, outside held admission.
5. Preserve existing debt, tail bounds and deadlines. Only a truly admitted new active cycle may reset the account; reprogramming and failed retries must not erase it.
6. Revalidate source/rate eligibility and watchdog immediately before main enable/input release. Every later failure takes the existing verified two-control cutoff path. Never disarm AFP behind uncertain cutoffs.

Use existing source/safety/sleep/user-intent lifecycle, not another rate-owning worker. Include extra IIO latency in deadline checks rather than relaxing them.

## Source and build boundaries

Develop in a descriptive worktree based on `a7c928ec`. Driver work is in reconstructed `qcom_smbx.c`; extend its maintained patches and actual-C fixtures, not a disconnected copy. Extend the existing `qcom,smb2` binding conditionally. Add the real passive sensor to OnePlus8 DTS; higher opt-in and 2 A battery ceiling belong to the canary first.

Preserve each device's exact qualified configuration and USB/Wi-Fi/Waydroid flavor. No new command-line flag. Author patches as **Jean Lucas <jean@4ray.co>**. Review exact source and integrate into the canonical checkout before deployment builds. Compile ARM only on Ideal/Pyrocene with verified production persistent ccache and local jobs disabled. Focused Kbuild may precede the complete image; no live replacement of shared ADC/charger owners.

## Verification and later canary

Use vertical actual-C regression cases, retaining inherited legacy/1 A cases. Cover source rounding and request clamps, default USB/explicit PD/Type-C, phase decisions at 75/80 and in the band, both hysteresis boundaries, invalid/stale skin, lower requests and opt-in absence. Inject every FCC/ICL/mode-bit/cutoff/readback error, stale high current, source change at final admission, deadline expiry and sleep/resume. Assert actual register ordering, expected selectors, both cutoff states and unchanged held accounting. Verify the numeric sysfs STATUS=0 containment route, not the unsupported zero-input-limit command.

Validate bindings, exact source reconstruction and DT mapping; run focused native Kbuild/modpost; obtain independent source review; build/inspect a concrete system/image. Inspect the packed DTB/modules/loader/generation selector, source guards and retained fallback before any phone approval request.

A **separate later hardware packet** will scope one Chimera install/reboot, initially at the qualified 900 mA request. With natural SOC ≤75%, unchanged thresholds, suitable wall source and USB recovery available, validate the new skin readings at the lower rate first. Only after attribution and sensor/source checks may that packet permit one 1.8 A request. Collect bounded input/net battery power, current and temperature data; verify lower-request restoration, fallback and owner preferences. Disclose whether higher current remains for this boot.

No deliberate overheating, voltage injection, forced SOC/threshold changes or unrelated modem/sleep/call tests. Exercise fault/thermal boundaries in fixtures. Crystal needs a later scoped qualification; Chimera success does not imply its physical sensor calibration. Source-design approval grants no phone installation/reset/current change or publication.

## Completion and builder choices

Source completion means reviewed reproducible code, native build and a concrete independently inspected test package. Hardware success means a measured useful increase inside the stated bounds, correct fallback/lifecycle and preserved settings. Keep the broader charging/UI task open after a single room-temperature rate sample.

The builder may settle names, helper decomposition and fixture structure. It must not change electrical limits, the thermal envelope, fallback semantics, the initial 900 mA request or owner hardware scope without updating this design.
