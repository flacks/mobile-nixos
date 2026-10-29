# Retained SDX55 controller diagnostic (experimental, default off)

Author: Jean Lucas <jean@4ray.co>.

This optional patch is not imported by a production configuration. It targets the
OnePlus 8 embedded SDX55 on RC2/domain 2 only. It is a source/build candidate,
not hardware-qualified recovery. Its original no-DMA mode never prepares MHI
contexts, publishes DMA addresses, loads firmware, or restores data/IMS/voice.
The separately gated cold BHI mode below permits one boot-image DMA transfer.
The modem remains unavailable
until reboot after a consumed attempt. Existing PCI/MSI/IOMMU objects and mailbox
mappings are retained; no remove/rescan or PMIC reset is performed.

`default.nix` requires an explicit exact normal-kernel derivation identity and
native aarch64 build with persistent ccache. Apply the patch after that kernel's
normal patch stack. It compares the final configuration with the normal kernel,
runs actual-C host fixtures, and compiles the changed translation units with
`-Werror` through normal Kbuild and modpost. Nothing enables the module option.

The `mhi_pci_generic.retained_diagnostic` option is false and read-only by default.
When explicitly enabled, a root-only `retained_diagnostic_once` PCI-driver attribute
accepts exactly `1`. This is an interface description, not permission to invoke it.
The root-only readback reports ownership, phase, result, RESET/READY observations
and abort readback. Phases are 1 controller, 2 endpoint restore, 3 reset epoch,
4 final command check, 5 completed diagnostic. Results never mean modem service is
healthy. The controller log identifies its failed subphase and PERST readback.
An unproven PERST assertion or MASTER readback is an unknown hardware fence,
not a successful DMA fence; configuration access stays blocked on failure.

Admission requires an already-offline/unprepared transport, no client children,
no pending MHI state transitions, active PCI/runtime-PM state, exact topology and
a strict DMA domain. Sleep and lifetime locks are trylocks. Recovery, poller and
health work are settled before taking MHI PM ownership. Refusal does not consume
the attempt. Once PERST is attempted, even an ambiguous failure consumes it.

Controller ownership fences kernel configuration readers across unavailable
resources and restores SID/root/iATU state before releasing PERST. After link
validation, endpoint writes permanently mask PCI_COMMAND MASTER. Endpoint saved
state is loaded into a working copy and MASTER is masked before restoration;
the baseline stays untouched. Callback MMIO is drained and blocked, the MHI
primary IRQ stays disabled, normal transport/PM/recovery callbacks are quarantined,
and the module plus its controller dependency remain pinned until reboot.

Runtime-PM disable votes/references intentionally persist after an attempted
transaction, and both drivers refuse system sleep. The diagnostic must not be
followed by manual driver unbind, PCI remove, domain reassignment or controller
removal: those administrative lifetime changes are outside this contract.
The code guards normal remove-time MMIO but does not make PCI removal preserve
objects. No production automatic trigger or Cellular/APN policy is included.

RESET/READY inspection uses validated fresh BAR offsets, BME disabled, and bounded
polling. It requires observing RESET asserted, then cleared, then READY. PBL/SBL
alone is insufficient; firmware may ignore RESET while BME is off, producing an
expected safe timeout. A reset that clears before the assertion read is observed
also fails conservatively. Physical PERST semantics, firmware behavior, restored
MSI delivery and retained-domain translation identity still need separate hardware
qualification. No call test belongs to this diagnostic, since no rearm occurs.

Host fixtures compile the actual function bodies with synthetic hardware peers.
Run `python3 -B test.py <exact-patched-kernel-source> --sanitize`. They cover reset
ordering/failures, admission and lock contention, configuration masking, bounded
epoch validation, callback/MMIO quarantine and the existing ten recovery cases.
The registration fixture also passes the actual MHI driver initializer through
`__pci_register_driver` before checking enabled, disabled and generic-device
visibility. PCI copies its own `dev_groups` field into the embedded device driver;
setting only `driver.dev_groups` loses the attributes during registration.
Models do not prove electrical behavior, hardware reset completion or absence of
all races; independent full-source review and a separately approved exact hardware
packet are required before executing on a phone.

## Cold registration hold (source/build candidate)

The additional readonly `mhi_pci_generic.retained_probe_hold` option defaults to
false and requires `retained_diagnostic`. On the exact OnePlus embedded identity
it registers only controller metadata, with MASTER clear and an immutable core
hold preceding IRQ requests. It never prepares/starts MHI, enables bus mastering,
loads firmware, publishes transfer clients, starts polling or arms health work.
Held callbacks and prepare/start requests return without touching contexts. Generic
MHI sysfs controls, EDL and debugfs are omitted for the deliberately unprepared
controller. Normal controllers keep their existing behavior and controls.

The probe obtains only nonblocking extra lifetime/sleep locks. Runtime-PM votes
and ACTIVE checks are serialized by each device's power lock; no ancestor resume
or PM barrier is invoked while child probe ownership is held. Refusal never
falls through to ordinary startup. Cold-owner references/pin and reset-owner
references/pin are separate; a reset refused before effect preserves the existing
cold ownership and every registration-owned IRQ disable count. Readback appends
`probe_held` and `attempt_consumed`; historical packet parsers remain frozen.

An image using this option must establish first MHI ownership after host binding
has completed, before any transport/firmware loader. A synchronous child probe
during host enumeration can encounter already-owned ancestor/global locks and
will refuse safely. A new controller allocation alone is not proof of cold
provenance. Runtime rebind of a formerly active modem is not a cold qualification.
The future image must suppress boot-transfer/debug recovery, runtime/EFS/online,
ModemManager/IMS and voice owners without overwriting user Cellular/APN policy.
Observers must not D-Bus-autoactivate those services. No such image is enabled
or deployed by this optional source patch.

Cold remove/shutdown frees only registered metadata and cold-owner votes; it does
not run normal transport teardown or release consumed-reset votes. Administrator
unbind/remove remains outside a running diagnostic's contract. Failed setup
releases only completed allocations/references and keeps MASTER masked when the
hardware accepts it; unreadable/stuck hardware is an error, not a proven DMA
fence. The modem remains unavailable until a separately authorized normal reboot.

The actual-C cold fixtures cover IRQ delivery during shared-vector registration,
null unpublished controller/context, prepare/start denial, attribute visibility,
probe/claim failures, reverse unwind and cold/consumed-owner teardown. Host
fixtures and native compilation do not qualify electrical reset or live mailbox
retention. No controller reset or DMA rearm has yet been exercised by this work.

Registration fault tests execute the real MHI register/unregister functions,
tracking wakeup sources independently of controller-device memory. Held
controllers create no wakeup source, including on an early device-add failure.
The ordinary-controller setup and failure paths are unchanged. The PCI fixture
also executes real IRQ-vector/array setup and injects its allocation failures;
managed resource teardown itself remains the existing PCI-core owner.

## Cold-probe failure attribution

The first approved cold-hold trial reached PCI enablement but returned `-EIO`
before publishing a held controller. No diagnostic reset was attempted; the
normal image and modem/data/IMS/voice services were restored. That error alone
does not identify which admission or setup check failed.

The source now reports one `[retained-cold-probe] stage=... result=...` message
for a failed hold after its diagnostic serial lock was acquired. Stage labels
distinguish admission/PM votes, the initial command check, claim, IRQ setup,
saved-state creation/copy, registration, and the final offline/domain/command
checks. Logging occurs after releasing the additional lifetime/sleep locks;
normal and successful probes do not emit this message. This adds no register
reads and changes no guard, return code, resource ownership or retry policy.
It is an attribution aid, not a recovery fix or hardware qualification.

Actual-C fixtures require distinct stage and errno reports at equal-errno
failure leaves, including command faults during claim and after registration.
They retain the success/normal silence and reverse-unwind assertions. The
diagnostic additions still require native compilation, independent source
review and a separately approved packet before another phone trial.

## Wakeup child and strict offline admission

The logging-only cold-v3 hardware trial reported `stage=offline result=-5` after
successful MHI controller registration. The exact source trace shows that
`device_init_wakeup(true)` followed by `device_add()` creates a wakeup-class child
when PM_SLEEP is enabled. The retained offline predicate rejects every child,
so that normal bookkeeping conflicts with the deliberately empty held controller.
The trial did not capture each individual offline predicate operand.

An explicitly held controller now skips optional wakeup-source registration,
consistent with its inert IRQ/power-up/transport contract. Normal controllers
retain wakeup setup. The all-child rejection predicate is unchanged; transport
and unexpected child devices still prevent admission. No DMA, firmware, MMIO,
retry, PM ownership or reset change accompanies this correction.

The core fixture now composes actual registration and actual offline admission,
modeling the device-add boundary that creates an enabled wakeup-source child.
It distinguishes wakeup-class, MHI-transport and foreign children, covers normal
wakeup retention and held child rejection, and retains all resource/IRQ cleanup
checks. The test failed against the prior patch with one wakeup source and one
child after registration. This fixes that source-level integration defect; a
new independently approved artifact is still required for hardware qualification.

## Epoch completion attribution

The approved cold-v4 trial passed cold hold, the retained controller resource
cycle and endpoint configuration restoration, then returned phase3/-ETIMEDOUT
with RESET observed and READY unseen. That result does not distinguish a stuck
RESET bit from a missing READY transition. Normal return and services recovered.

The default-off epoch diagnostic now emits exactly one `[retained-epoch]`
completion record with its stage, return code, RESET-clear/READY poll counts
and the last control/status/EE values already sampled. Unread fields remain
U32_MAX, which must not be interpreted as valid register values. The stage
distinguishes geometry/EE/control/acknowledgement errors, RESET-clear wait,
READY wait and successful completion. There are no extra hardware reads,
writes, polling iterations or delays; the sysfs result schema is unchanged.

Actual-C fixtures distinguish both timeout loops, last-allowed-poll success,
invalid reads, SYSERR and incomplete READY predicates. An exact ordered IO
trace comparison against the previous epoch implementation verifies identical
reads, writes, values and delays across19 synthetic epoch scenarios. These
fixtures qualify attribution and operation invariance, not hardware recovery.

## Cold BHI bootstrap (default off; source/build candidate)

The cold-v5 hardware trace identified a RESET-clear timeout in PBL, before any
READY poll. Normal PBL startup loads its signed image through BHI before READY.
That requires DMA, outside the old diagnostic's contract. The exact ROM reason
for holding RESET remains unproven; this is not a reason to lengthen READY waits.

A separate `retained_bootstrap` option requires both existing diagnostic and
immutable cold-probe-hold options. It exposes `retained_bootstrap_once`, hiding
the old no-DMA attribute. Its separate result never claims `no_dma_rearm=1`.
The shared admission also requires a successful cold hold and retained ownership;
an offline formerly active transport is insufficient. The fixed normal SBL image
must match the read-only `retained_bhi_size` and `retained_bhi_digest` parameters.
Image verification precedes the controller effect; missing or mismatched images
do not consume the hardware attempt. The feature is not enabled by a Nix module.

After the retained controller cycle, the helper validates the full context-base
register extent through 0x70, BHI_STATUS and every advertised BHIE_RXVECSTATUS,
including aligned, bounded, non-overlapping register banks. It requires PBL with
clear RESET, no invalid/SYSERR/premature READY state, and pristine transfer state.
Every advertised BHIE TX/RX address, size, doorbell and status must be zero; unexplained prior DMA
state is refused rather than cleared. It clears/readbacks old context addresses
and reads back every BHI image/interrupt metadata write before MASTER. It never
issues an unconditional MHI reset. The built-in QCOM controller then owns a
non-devres coherent copy of the image, an extra default-domain user, and group/
endpoint references. Its allocation remains mapped until reboot after any
possible publication, including success and all ambiguous failures. The original
PCI devices, DMA domain and pre-existing mailbox mappings are preserved.

Ordinary MHI MMIO callbacks remain blocked and public PCI configuration accesses
are fenced during the controller-owned, one-shot MASTER grant. Only that private
operation can enable/revoke MASTER. The helper submits one BHI transfer, accepts
only explicit success, then waits boundedly for SBL and READY. It does not create
MHI contexts/clients, request M0, enable IRQs, run Mission firmware or restore
modem services. Both success and failure revoke MASTER and assert PERST; failed
readbacks remain unknown, while the buffer/domain keeper is retained. A revoked
MASTER readback and a PERST/configuration fence are separately reported.

Stages are 1 image, 2 controller, 3 endpoint restore, 4 geometry/cold registers,
5 buffer, 6 MASTER grant, 7 transfer, 8 SBL/READY, and 9 completed quarantine.
Unreached BHI status/EE values use U32_MAX. The helper polls each transfer/READY
stage at most 200 times, sleeping 10–12 ms between unsuccessful samples. Refusal
does not consume an attempt until the existing controller effect is attempted.
No error triggers a retry or an implicit whole-phone reboot.

The extra default-domain APIs are not exported, so the keeper is implemented in
built-in QCOM; module-controller builds refuse the operation. The optional build
helper requires PCIE_QCOM and the SHA-256 library built in. Group/device/module
references do not make physical deletion safe: administrative unbind/removal,
host-driver teardown and domain reassignment remain outside the diagnostic
contract. Normal consumed MHI callbacks remain quarantined; normal reboot is the
return path. Source/native success does not qualify actual BHI DMA or recovery.

Actual-C fixtures cover keeper votes and publication lifetime, grant/revoke
ambiguity, full register bounds, stale addresses, exact transfer completion,
timeouts/errors, image identity and the separate cold-only admission/interface.
One composed fixture runs the actual transfer and controller keeper/grant/revoke
against a single device/domain/register model, including partial address writes
and ambiguous enable/revoke. Mutations that grant MASTER before metadata
readbacks or bypass initial BHIE/MHI status refusal must fail.
These extend the prior diagnostic fixtures and still require independent exact
source review plus a separately approved image before any phone execution.

## Geometry-refusal observations

The cold BHI diagnostic logs one `[retained-bhi-layout]` record at an existing
range refusal. It identifies the guard and software BAR bytes, with cached
MHIREGLEN/BHIOFF/BHIEOFF values. `sampled` bits0/1/2 mark which register values
were actually read; an unmarked zero is not a hardware observation. The logger
adds no MMIO access, context/address write, allocation or MASTER grant, and
changes no predicate or return value. The redundant BHIE BAR guard stays intact.
The terminal record reports actual `buffer_retained` rather than assuming an
allocation occurred. Actual-C transfer tests check all reachable refusal labels,
validity masks and exact read counts, including all-ones and oversized lengths;
transaction tests check both buffer states. Hardware layout and SBL/READY remain
unqualified until a separately approved physical test records their values.

## BHI-only PBL without an advertised BHIE bank

A captured cold IN2017 layout reports a 4096-byte BAR, MHIREGLEN 0x100,
BHIOFF 0x100 and BHIEOFF zero. Normal core startup uses BHIE only for full-boot,
RDDM or segmented firmware modes; the embedded BHI/Sahara profile enables none.
The retained transfer accepts a zero BHIE offset only when all three mode fields
are clear. It keeps a null local BHIE pointer and never aliases offset zero to
the MHI register block. A mode requiring BHIE still refuses zero. Nonzero banks
retain all alignment, bounds, overlap and ten stale-DMA register checks.

This does not generalize zero offset into a claim of hardware quiescence. The
existing exact-device/cold-first-owner/controller/domain gates and PBL, control,
status and doorbell checks still apply before allocation. The context clearing,
metadata readbacks, controller-owned retained buffer, one-shot MASTER grant and
bounded transfer/quarantine path are unchanged. The public sysfs schema is also
unchanged. A separately reviewed native build and hardware packet are required.

The actual-C regression exercises the captured geometry in transfer and composed
controller models. An unadvertised-bank access is an assertion failure. Tests
cover each BHIE-dependent mode and preserve the advertised stale-state cases,
then exercise wrong EE, RESET/SYSERR, stale BHI/context state, allocation and
metadata failures, transfer/READY errors and ambiguous enable/revoke while
requiring the original buffer and domain ownership to remain retained.


## Optional retained cold transport witness

The additional readonly `retained_transport` parameter defaults to false and
requires `retained_diagnostic`, `retained_probe_hold` and `retained_bootstrap`.
It exposes only the root-only `retained_transport_once` action/readback; both
legacy action aliases are hidden and refused in this mode. Their old readback
producer bodies remain unchanged when the new mode is disabled.

After the exact signed BHI transfer succeeds, a stack-owned capability admits
only the original task outside interrupt/softirq context, with the same endpoint,
BAR and retained IOMMU domain. The core constructs the existing128-channel,
six-event-ring profile, pins complete allocations, acknowledges each address,
window and configuration field, primes only software event rings0..3, and
observes a fresh M0 event through a private ring0 cursor. It does not dispatch
normal handlers, update public consumers, recycle credits or activate clients.
Packed producer accesses use aligned32-bit subwords; high halves must stay zero,
low samples must be valid, stable and monotonic. Observation is bounded to200
samples and the63 initial credits.

Every successful or partially published operation retains its mappings until
reboot. One uninterrupted MASTER grant is followed by the inherited revoke and
PERST abort, including success. The version1 scalar result separates possible
publication, acknowledged configuration, M0 request, historical event evidence,
validity masks and current sampled state from the final quarantine. A historical
M0 result does not mean transport clients are available: they remain unavailable.
No production configuration selects or invokes this diagnostic. This is source
and native-build qualification; physical device testing requires its own packet.

`test.py` includes the context, core and PCI integration suites. Synthetic peers
replace allocation/MMIO/firmware/controller leaves; real extracted context,
transport, BHI transfer, PCI capability and transaction functions are executed.
The inherited controller suite separately composes real keeper/grant/revoke
functions with the BHI transfer. These tests prove host control flow, not device
DMA ordering or a physical M0 transition.


The M0 witness requires a stable post-request producer equal to its pre-request
cursor before accepting later publication. An event arriving in the request gap,
an unstable confirmation, or even a legitimate immediate event is conservatively
refused with `-EAGAIN`; there is no retry/regrant. `post_request_quiet` records the
accepted confirmation. It shares the200-sample budget and surrounding epoch
checks. Later publication is observed after the host request; this does not
timestamp when firmware internally generated its payload. Device payload-before-
producer ordering and coherent DMA remain physical protocol assumptions.

`--chain-only` additionally executes the real QCOM keeper/owner/grant/revoke/abort
bodies in the same process as the real PCI/BHI/core transaction, with shared
synthetic MMIO/allocation leaves. It checks both retained ownership sets and all
device/group/default-domain references on ambiguous grant, post-publication
failure, ignored revoke, invalid revoke readback, and abort failure. The separate
boundary fixtures remain useful fault matrices; the combined fixture is the
additional acceptance gate for their composition.
