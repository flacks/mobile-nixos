# OnePlus 8 preemptive charging taper

Status: proposed for owner approval; source implementation and phone deployment have not started.

## Intent and evidence

Preserve useful fast bulk charging while preventing the repeated hardware termination/recharge seen near75–77% on the development OnePlus8. Keep the existing conservative4.4V float,2A maximum battery allowance, source-current accounting, thermal limits, independent watchdog,75/80 user threshold behavior and settings persistence.

A same-device comparison at fixed5V supports a current-dependent voltage boundary. The2A profile repeatedly terminated before80%; under sustained taper, the external gauge saw about1.965A/4.303V while PMIC voltage was4.412V. At the already supported1.5A-input/1A-battery profile, all585 settled pre80 samples remained in fast-charge state3 with positive current (median991mA), including320 in the former75–77% failure range. It then reached80% and stopped under software control. The loaded voltage separation was approximately109mV at1.965A and55mV at0.991A. This is consistent with a load-dependent sensing/path drop, not proof of comparator calibration.

The sensing-channel experiment produced no useful FG-current response and is finished. Stock selects ADC ITERM. Preserve that selection, thresholds and recharge configuration. This design does not claim to repair or qualify the comparator's current/calibration path, complete CV charging,100% charging, natural threshold resume, higher-voltage PD or Warp.

## Approaches and recommendation

1. Recommended: retain fast bulk charging, then switch once per physical source session to the tested lower profile before approaching float. This preserves the user's on-the-go charging goal and uses an existing guarded transition.
2. Make1A the permanent battery ceiling. This is simpler but gives up the useful faster bulk phase.
3. Pursue comparator-routing/calibration reconstruction first. Keep that research open; its unresolved hardware boundary does not currently provide a concrete production fix.

The recommendation is the implementer's proposal, not a previously approved owner decision.

## Proposed behavior

Add an opt-in board setting for a preemptive taper point, initially4.25V measured by the existing external gauge. This experimental starting point leaves about150mV below the4.4V float target; the observed2A path rise uses roughly110mV of that margin. The value must be validated against the configured battery float and limits. It is not a new battery-full threshold or a gauge-calibration correction.

Below the point, existing source/temperature/current admission may select the existing higher profile. Once a fresh validated voltage reaches the point, latch the lower-profile decision. Limit the pair to at most1.5A USB input and1A battery FCC; existing weaker-source, thermal, safety and user-request limits can reduce it further. Keep the user's original3A requested ceiling unchanged.

Initialize every unknown source session conservatively, including a reboot with USB already attached. Prime through the tested lower pair and its existing drain/admission sequence. Higher current may initially be admitted only after two successful steady lower-profile snapshots at least five seconds apart, with positive battery current near its1A allowance and voltage at or below4.15V. The4.15V entry value is a proposed100mV hysteresis below the4.25V taper point; both are experimental candidate values. Qualify measured current freshness and voltage before the transition, not a post-cutoff relaxed voltage alone. Heavy load or a weak source may therefore retain the conservative profile rather than satisfying bulk entry.

Once the session has admitted bulk charging, fresh voltage reaching4.25V latches taper for the remainder of that physical session. Retain this latch across temporary charge cutoffs, thermal transitions, sleep/resume, failed reads, source renegotiation and uncertain source events. Clear it only after positively observing physical USB absence; fresh initialization starts priming, never assumes that a retained latch was absent. A voltage drop caused by lowering current must not promote the phone again. A below5% boot on sufficient power can still reach the existing high-input boot gate after conservative priming; it must not remain permanently limited to1.5A solely because boot began with USB attached.

Use the existing serialized cutoff/program/readback/drain/release transaction. Fresh voltage belongs to a timestamped safety snapshot with temperature/current. A final voltage read must occur after potentially blocking skin, source and mode validation; credit its boottime before the read. The proposed final sample-to-enable budget is at most one second, includes the read's own time, and is never extended by later I/O or suspend. Re-evaluate the selected pair immediately before enable and require the budget still valid. If the threshold crossed or the snapshot became stale, keep cutoffs asserted and prepare the conservative pair through the existing drain sequence. Failed or inconsistent reads retain existing cutoff behavior. Tests must inject threshold crossings and delay into every trailing I/O boundary, rather than only adding an earlier voltage output.

Independently audit raw SMB5 charger state while active. If TERMINATE appears below the configured software end threshold, latch an unexpected-termination hold for this source session. Stop battery charging and permit USB system power only through the existing verified, accounted hold path; otherwise cut input. Do not automatically restart charging in that session, regardless of SOC, temporary stops or setting changes. Expose a clear bounded diagnostic reason. Clear this hold only on verified physical removal. This containment is separate from proving the taper or fixing comparator calibration.

Preserve80% inhibition and ordinary natural resume semantics; the taper latch can keep later same-source resume at the lower rate. No periodic charger-enable restart or new recovery loop.

## Code boundaries

The Mobile NixOS SM8250 kernel patch stack owns the charger logic and binding. Extend the existing qcom_smbx higher-rate selector, safety snapshot, physical-detach handling, DT validation and actual-C injected-I/O suite. Enable the opt-in for the shared OnePlus8 DT. The binding is higher-current-only and requires SMB5, the complete existing source/safety/active-FCC/higher-FCC configuration, a valid battery description and a taper point conservatively below its float target. Reject a partial or incompatible opt-in under early verified cutoffs before returning probe failure; absence of another safety property must not leave inherited charging uncontrolled. Default/other-board behavior stays unchanged. Keep the public nixos-instantnoodle charging configuration at its current requested ceiling; do not add boot arguments to the constrained OEM command line. No per-device calibration, modem/audio/app changes or new service.

## Verification and authority

Source work requires RED/GREEN tests using the actual patched C: absent/invalid/partial opt-in and early cutoff, initial conservative priming, both proposed voltage boundaries, distinct fresh entry samples, latched demotion, failed/stale voltage, late final-admission races/deadlines, unexpected state5 containment, verified removal/reconnect, sleep, early-boot usable-power progression, existing source/thermal limits,80% stop and user-request preservation. Validate the full patch stack and binding; independently review before native ARM compilation on Ideal/Pyrocene with persistent ccache. Author patches as Jean Lucas <jean@4ray.co>.

This approval would cover design, code, focused offline tests and native builds only. Publication and phone actions need later concrete requests. A later reviewed candidate should first be qualified on Chimera, then Crystal, with exact image/fallback identities and bounded charging checks. Physical acceptance requires higher bulk admission, one observed lower transition before hardware termination, continuous positive current through the previous failure range,80% policy cutoff, stable input-powered holding and later natural75% resume. No unrelated manual touch/call/audio checklist.
