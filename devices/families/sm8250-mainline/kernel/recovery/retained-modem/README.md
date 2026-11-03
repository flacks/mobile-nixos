# Operational retained-controller recovery

Author: Jean Lucas <jean@4ray.co>.

## Current control and probe boundary

This source-only profile now provides an immutable, default-off
`mhi_pci_generic.operational_recovery` parameter. When explicitly enabled it
selects the inert private constructor for the exact embedded OnePlus 8 modem.
Mixed diagnostic modes, other boards/device identities, virtual functions and
consumed diagnostic ownership are refused before allocation; a private probe
error never falls back to legacy startup. With the flag off, generic and
existing diagnostic behavior remains unchanged. No production configuration
imports this development profile.

The device has root-only `operational_recovery_status` (0400, read) and
`operational_recovery_control` (0200, write) attributes. Control additionally
requires `CAP_SYS_ADMIN`. The only commands are canonical ASCII
`v1 start <epoch>` and `v1 recover <current-context>`, with at most one final
newline and at most 32 bytes. Generations are nonzero decimal u64 values without
leading zeros. Malformed, extra, embedded-NUL and overflowing input is refused
before action dispatch. Shutdown-time writes are refused. There is no force,
manual-ready or raw-reset command.

`start 1` uses the first-generation startup owner. Later starts require the
existing qualified retirement/handback receipt. `recover` names the current
context, rather than guessing the next epoch. Actual helpers enforce owner,
generation and cached-result checks; replay cannot regrant DMA or repeat an
uncertain reset. A successful write reports the accepted action, not firmware,
network or voice service readiness. Userspace must recheck current Cellular
intent before each admitted action; this kernel interface does not infer On.

Status is version-1 JSON. `runtime:false` is an explicit unavailable
pre-runtime quarantine with generation zero and an error result. `runtime:true`
reports a runtime-lock-protected snapshot of epoch/context/source generations,
phase, cached start/reset results, admission/retirement flags and retained
ownership. `transport_ready` requires the real current-generation Mission
receipt, consumed power-up and live CPU/IRQ admission. It never asserts DATA,
SMS, IMS, voice or location readiness. Status reads perform no hardware action,
lookup, allocation or readiness mutation, and contain no addresses or subscriber
identifiers.

Before the first control action, a process-context lookup acquires one referenced
status kernfs node for the original owner. Publication rechecks lifetime under
the runtime lock, and duplicate lookup drops only its extra reference. Failure
to establish observation refuses the action. This one reference survives all
recovery generations and terminal retained ownership; clean constructor rollback
occurs before attribute installation and cannot own it. Request callbacks run
inside the real operation lease and use IRQ-safe `sysfs_notify_dirent`, outside
the runtime lock. No additional driver notification/reset workqueue is added.

A coordinator must read and reconcile status before waiting, including any
request raised before the observation node existed. Poll the status descriptor
for `POLLPRI|POLLERR`, then seek to zero and read again. Ordinary `POLLIN` is
always ready and would busy-loop. The pinned kernfs code snapshots its event
before show and registers the poll waitqueue before comparing events, preserving
racing notifications. Notifications are advisory: not every asynchronous startup
or Mission transition emits one. Use bounded status observation during admitted
startup; avoid a permanent rapid poll for a healthy serving modem. Reconcile
kernel generations and intent again after coordinator restart or a lost reply.

The control tests execute actual parser, status, visibility, dispatch, request
and notification functions. Probe tests preserve legacy behavior and forbid
allocation/startup on refused or delegated selection. The composed chain runs
actual constructor, owner publication, control, first start, failure, retirement,
handback and later startup through repeated generations. Hardware/core/sysfs
leaves remain explicit typed peers. Compiled mutation checks must fail behavior,
not merely fail extraction or compilation. `control-api-reference.json` pins
eight primary lookup, lifetime and notification functions for full native-source
comparison. Native ARM Kbuild remains required for real API/export/link proof.

This is not operational or physical recovery acceptance. Generation-bound
ordinary firmware, retained mailbox/voice, intent/APN-aware service coordination
and separately approved same-boot phone qualification remain. The independent
source-review tool previously rejected its request; the current work uses an
inline source audit and independent build/provenance checks only.

## Historical implementation checkpoints

The sections below record the order in which the source boundaries were built.
Statements that a helper was not yet selected or exposed describe that earlier
checkpoint; the current interface and remaining scope are specified above.

Work in progress toward same-boot embedded SDX55 recovery. The recovery.patch
applies after the accepted retained-controller diagnostic patch. The original
diagnostic remains separate and is never promoted to normal transport.

The source currently provides the generation/retirement policy, checked QCOM
ownership admission/return, MMIO/IRQ quiescence, fresh-PBL/address-clear checks,
generation-guarded client entries and a qualified shared-context destructor.
The ordinary BHI helper owns one bounded image per recovery generation, retaining
it through both successful and ambiguous transfers until complete retirement.
Duplicate PBL workers return before clearing addresses or republishing firmware.
The context destructor refuses retirement if the BHI owner cannot be released.
The private post-fence PCI stage rechecks controller ownership before and after
joining old users, completes the retirement witness, runs the destructors, then
returns QCOM ownership with DMA still disabled. A generation-tagged handback
receipt makes a repeated completed request harmless. This stage is not exposed.
It does not initialize/enable runtime recovery or assemble the complete
normal firmware/service restart.
TRANSPORT_READY does not assert DATA, IMS, SMS, voice or location readiness.
Those consumers must qualify the same generation separately.

The hardware owner must produce every quiescence and retirement fact from its
actual operations. A phase assignment, caller-supplied flag, model result or
GPIO value alone cannot authorize DMA-buffer release. Submitted coherent,
streaming and zero-copy buffers and their owners survive ambiguous operations.
The complete controller integration and physical qualification are still required.

Device-facing MMIO/IRQ quiescence precedes reset. After the physical DMA fence,
an old serialized buffer owner may finish its synchronous cleanup. Global
process draining is still required before shared context destruction. Waiting
for a cleanup worker before establishing the fence it needs would deadlock.
The QCOM path retains the original group/domain/device/task users, invokes
effect consumption at the reset boundary, and returns configuration ownership
only with MASTER still clear. Legacy diagnostic ownership cannot use that return.

Run python3 -B test.py SOURCE --workdir OUTPUT on reconstructed source.
Use --sanitize for fatal ASan/UBSan. This compiles the actual kernel policy
with host type/export compatibility headers. Synthetic proof inputs test policy
rejection; they do not qualify physical reset, DMA retirement or modem recovery.
Select --suite buffer for the distinct buffer/context gates. The separate
test-controller.py compiles actual QCOM admission/return bodies with a synthetic
controller-cycle peer; that peer is not physical qualification.

The pre-restore controller check requires the original owner, domain, SID,
link and endpoint identity, with MASTER clear. It permits reset-default memory
decode until the saved PCI configuration is restored without bus mastering.
The final check still requires memory decode before DMA proof and handoff.
test-fence.py composes both real controller checks, PCI restoration and the
PBL fence producer, including reset-cleared decode, failed restore readbacks,
late decode loss and MASTER-on rejection. Failure logs identify the check phase
and failed boundary without dumping firmware or device data.

The channel, client, runtime, IRQ, shutdown, context, quiescence and fence runners
execute their respective actual source bodies. Shutdown delegates to the same
retirement owner instead of maintaining a second set of IRQ disable depths.
Runtime tests use concurrent SRCU/wait peers: an ordinary DMA fence cannot wake a
controller teardown waiter before shared contexts have actually been retired.
The old-user join also requires a physical DMA fence before flushing the state
worker, removing its children and waiting for SRCU. It records a separate joined
generation only after balanced old wake/packet refs and the original domain are
checked. Retirement and startup reject a mere SRCU join without that receipt.
Ambiguous synchronous buffer cleanup deliberately cannot return on a timeout or
signal, because the caller could then free memory still accessible to the modem.

test-bhi.py composes the actual ordinary transfer, firmware worker, BHI release
and shared-context destructor with fault-injecting register/allocation peers.
It checks partial writes, timeouts, duplicate workers and repeated bounded
generations. Generic successful startup keeps its original allocation lifetime;
failed BHI status reads now return an error instead of using undefined status.
The controller must still join the old state worker after the physical fence
and before certifying callbacks drained, retiring contexts or handing back.
test-drain.py executes the worker/child/SRCU order and duplicate/stale receipt
checks with deterministic join peers; it does not qualify physical sleep/reset.
test-controller-retirement.py composes the real post-fence stage, BHI release
and context destructor with explicit QCOM/worker peers. Failed physical checks
or joins retain old owners; failed handback cannot publish a successful receipt.
The controller fixture compiles its peers and consumer against the actual QCOM
header declarations, so a peer cannot hide a mismatched production signature.

The private owner frame acquires the original system-sleep/topology/device locks
and active noresume PM/device references. It excludes an old idle callback or
pending PM request, balances partial acquisition, and preserves prior disable
depth. An unretired quarantine retains one bounded lease; a permitted retry
adopts those exact objects and votes. test-owner-frame.py executes these owners
and refusal/duplicate paths with typed PM/lock peers. The private action below
uses the same frame.

The private typed recovery action now couples the owner frame, admission,
live quiescence revalidation at the before-effect callback, existing QCOM reset,
physical DMA-fence producer and qualified retirement stage. Completed replies
are idempotent; an unconsumed refusal can reuse the same PM lease, while attempted
or ambiguous failures remain unavailable without another reset. The action
records primary and isolation results separately. test-recovery-action.py uses
the real frame/policy/action/post-fence bodies and actual QCOM declarations with
explicit physical/old-memory peers. Runtime initialization/lifecycle guards and
the public control/status interface are still unfinished/unexposed.

The private ordinary-start action requires the checked new-generation handback,
old join/retirement, fresh PBL and MASTER off. It prepares fresh ordinary contexts
before granting DMA and reuses the normal asynchronous BHI/Sahara startup.
It restores its own PM disable votes and unlocks device/topology owners before
client startup, keeping noresume/device/sleep/serialization ownership until the
action returns. Ambiguous grant/start failure keeps new allocations quarantined;
an old retirement receipt cannot free them. Duplicate replies cannot replay a
start. test-normal-start.py composes this action and real generation/PM owners.

Mission readiness is published at the actual successful end of the existing
Mission transition, after register validation, doorbell setup and client
creation. The early EE callback is not ready. test-mission-ready.py runs the
entire real transition with register/client fault peers, including late failures,
stale generations, duplicate transitions and unchanged generic behavior.
TRANSPORT_READY is still not DATA/SMS/IMS/voice/location acceptance.

serialize.py proves byte-exact GNU-fuzz0 reconstruction from the accepted base.
test-mutations.py executes unsafe source changes and requires behavioral failure,
not a compiler error. None of these host peers establish a physical DMA fence.


PCI AER/error and slot-reset callbacks now hand runtime recovery to the same
owner, preserving the old contexts and ordinary generic behavior. Returning
DISCONNECT refuses this driver's alternate recovery; it is not a physical
DMA fence or a veto of every PCI-core/firmware reset. test-pci-errors.py executes
the actual AER, slot and reset callbacks with current/stale request ownership.

Ordinary async startup now claims each context generation before touching PM
state or registers. Duplicate calls cannot disable an already-running startup.
Unreadable hardware state and SYS_ERR go back to the retained owner, and a
failed transition enqueue is reported instead of silently leaving no worker.
Error notifications name the original generation; late errors cannot block the
next one. Mission readiness also requires this startup claim. test-async-start.py
executes the complete ordinary startup and compiles its queue peer against the
actual production enum/prototype. Lifetime/detach publication remains unfinished.

Raw sysfs SoC reset/EDL and the forced-dump/EDL helpers refuse an operational
owner. They cannot bypass the expected-generation action or mutate a healthy
modem as a side effect of an unsupported debug request. Internal SoC error
requests still notify the same owner without a direct reset. test-admin-guards.py
runs those complete entry points and checks legacy behavior, zero/held requests
and refusal before dereferencing a missing MHI child.

The built-in QCOM lifetime keeper retains one original device, driver module,
IOMMU group and default-domain user for the qualified embedded endpoint. A
monotonic cookie permits only an unpublished, still-valid owner to abort.
Publication or observed binding/domain loss preserves the original references
for this boot; wrong request identity cannot invalidate the real owner. The
module and unreachable-provider forms refuse without effects.
test-lifetime-pin.py compiles the actual public header/provider and primary
IOMMU default-user function bodies. A full kernel source must match those
bodies byte for byte. test-lifetime-pin-mutations.py requires unsafe variants
to compile and then fail behavioral assertions. This metadata-only owner is
not yet connected to probe or recovery; it does not fence DMA, retain MSI/BAR
resources or prove operational recovery. Those lifecycle guards remain pending.

A separate SRCU gate now closes short backing-resource operations permanently
on detach. It joins recovery-notification enqueueing before teardown cancels
work; it deliberately does not join long users waiting for a physical fence.
Runtime creation unwinds the first SRCU owner if the second cannot initialize.
Detached owners reject new users, recovery frames, startup, next-generation
opening and Mission readiness. Concurrent runtime tests cover both join races
and verify closure creates no DMA-fence/retirement receipt.
The following slices wire DMA/MMIO and IRQ owners through this gate.
Synchronous PCI/host invalidation and private/MSI/BAR ownership remain pending;
the feature remains unactivated.

The short gate now covers normal PCI read/write callbacks; BHI allocation and
release; whole preparation/rollback and context destruction (including existing
SFR coherent memory); streaming TRE generation, completion/unmap and reset; and
channel-context allocation/destruction. The unchanged owned bodies sit behind
typed admission wrappers. No fence wait or child removal runs inside a short
operation lease. Teardown must close/join before taking locks those operations
need. The normal embedded profile rejects unsupported BHIE/RDDM preparation.

An unpublished BHI allocation which races blocking/detach keeps one generation
owner, rather than trying DMA free after its device domain may disappear. A
refused destructor leaves context/image pointers intact and cannot publish a
retirement receipt. Completion dispatch propagates refusal before consuming the
event or returning its client buffer.

test-dma-transactions.py executes the actual preparation/destruction/MMIO owners
and primary SFR allocation/free bodies, with a typed context allocator peer. A
full source checks the SFR body provenance. test-dma-admission.py executes real
streaming/channel wrappers and complete event dispatch with typed owned-body
peers; it separately verifies the original owned bodies are byte-unchanged from
b1e307e8 using dma-body-references.json. These peers test admission and lease
ordering, not the unchanged packet decoder or physical DMA safety.
test-dma-mutations.py requires compiled unsafe variants to fail assertions.

State-transition submission now retains its short lease from allocation through
queue_work, so detach joins the final enqueue before cancellation. The worker
itself holds no such lease across firmware or client work. test-state-queue.py
checks a held enqueue against real concurrent detach and rejects late callers.

Qualified retirement tolerates an unprepared generation without invoking the
context destructor with NULL. It still requires the physical fence and old-user
join. Unexpected SFR/image/inflight ownership without a context returns EUCLEAN
before any release; duplicate retirement cannot hide that inconsistency.

IRQ registration records ownership only after all handlers are installed and
disabled. Incomplete registration and recovery blocking prevent the actual hard
and threaded handlers from touching unpublished controller state. Setup, enable
and quiesce hold short leases. Permanent IRQ detach closes and joins those
operations before taking irq_lock, then disables handlers, joins tasklets and
frees each registered handler once, including shared vectors. It creates no DMA
fence or retirement receipt and does not authorize freeing controller metadata.
test-irq-registration.py composes the real constructors, IRQ owners and detach,
including concurrent enable and an unrelated held short operation. The legacy
core suite executes all three actual handler entry points with unpublished and
blocked operational owners. Composed IRQ tests import the real runtime header.
test-state-irq-mutations.py requires unsafe variants to compile and fail behavior.

Synchronous PCI/host invalidation, private/BAR/MSI ownership and guarded
probe/shutdown/status/control publication remain unfinished. In particular, the
legacy unregister/free path is not a valid published operational-owner teardown.
The optional feature is still unactivated; these guards alone do not qualify
modem recovery.

Manual PCI resource construction now owns its BAR mapping/reservation, enable
vote, MSI allocation, IRQ-number array and cloned event configuration. MASTER
stays masked, shared-vector fallback changes only the clone, and partial failure
unwinds acquired resources once. Rollback refuses published resources and the
actual core-registration ledger. After closing/joining short operations, it
checks for late DMA/IRQ owners before any release. test-pci-resources.py executes
the constructor and rollback, including a held operation which installs a late
SFR owner. Its peers import twelve primary PCI declarations and check their
provenance against full native headers. This constructor remains unwired until
the original-owner bootstrap and synchronous invalidation compose.

Runtime initialization now closes user, cleanup, notification and startup
admission during metadata construction. The private initial-publication entry
requires complete real core/IRQ registration, matching original identity,
generation one, disabled IRQs and no DMA owners. It only opens CPU admission;
the caller must first publish the original lifetime pin. Core registration
records completion at its actual successful end. Unregister can free only an
unpublished, unprepared constructor; published or live-DMA owners keep metadata
after CPU IRQ removal. An unpublished unwind clears its ledger/pointers and is
idempotent. Failed device_add/sysfs creation also releases wakeup/root registration
before putting the device. The core fixture runs these actual producers/callers
with typed IRQ/synchronization leaves; separate IRQ/runtime suites run those
owners concurrently. test-construction-mutations.py requires compiled unsafe
variants to fail behavioral assertions.

The normal probe still uses the existing managed path. Integration must select
the manual path for the exact optional profile, keep all metadata construction
blocked, publish the original pin/owner before any coherent allocation, and keep
a published failed startup bound and quarantined for recovery. Original-owner bootstrap, qualified physical shutdown, raw/PM operation gates
and status/control integration remain required before proposing a physical
candidate.

Polling start, whole poll work including its final rearm, health work including
its final timer/work enqueue, PCI liveness reads and status callbacks now hold
short operation leases. Detached or unpublished/blocked owners refuse entry;
status callbacks also tolerate absent PCI driver data. Generic controllers keep
the existing token-zero path and PM policy.

Recoverable quiescence joins these short producers after blocking admission and
before cancelling work. It still does not join long cleanup users waiting for
the physical fence. Permanent CPU closure joins first, shuts the health timer
down irreversibly, cancels poll/recovery work, then removes CPU IRQ handlers.
It rejects interrupt and self-cancellation contexts, retains controller/DMA
metadata and creates no physical-fence or retirement receipt. The close helper
is connected to original-owner invalidation and guarded teardown; normal probe
still does not activate the optional feature.

test-producers.py imports actual MHI enums, constants and adapter declarations,
and executes the real producers, quiescence and permanent closure against
threaded SRCU/timer/work peers. Its 60 cases include held enqueues, worker rearm,
blocked/unpublished/detached states, duplicate closure and self-cancellation
refusal. test-producer-mutations.py requires unsafe variants to compile and
fail behaviorally. These tests prove CPU ordering, not physical DMA retirement
or operational modem readiness.

Post-launch quarantine retains the same three device/noresume references after
releasing its runtime-PM disable votes. Frame adoption now accepts that exact
matched record and reacquires only missing owned disable votes, including an
accurately recorded partial prefix after failure. It checks original identity,
generation/domain, active PM state, positive usage and each claimed disable vote.
Other actors' votes remain balanced. The owner-frame suite executes actual
launch/put/reacquisition and unlaunched/partial/fault cases; PM mutation tests
reject lost or duplicated votes. This accounting never grants a reset replay.

Actual PCI remove/shutdown now route operational owners through CPU closure and
retain their original core/private/DMA metadata. Missing driver data is tolerated;
the unchanged generic teardown still runs for ordinary controllers. The ten
teardown cases include generic, private pre-runtime and repeated/unpublished
operational teardown,
with actual public MHI declarations and four primary PCI references. The
operational whole-kernel power-state notification still needs a qualified live
owner before activation; this guard does not infer physical safety from D3hot.

Original-owner reservation now precedes resource/runtime construction and owns
its private module and endpoint/root/host references. Synchronous early bus
notifications record deletion during construction, preventing publication. After
publication they permanently close/join CPU operations before driver-core backing
teardown. Published or ambiguous owners retain their original record and refs
for this boot; clean unpublished rollback can release them only after pin abort,
core/IRQ closure and complete manual resource release. A failed pre-runtime
private owner is also protected from legacy remove/shutdown cleanup.

Publication checks the original domain, complete manual resource ledger and
actual core/IRQ constructor, commits the QCOM lifetime pin, then opens CPU
admission under the same lock used by invalidation. A concurrent deletion or
failed CPU opening retains a closed owner. This is neither hardware startup nor
a DMA-fence/readiness receipt. Primary PCI/platform bus notifiers run before
ordinary teardown listeners and never veto driver removal.

PCI and platform listeners register before the PCI driver. Owner reservation
refuses entry until driver registration itself succeeds, since registration can
fail after probing. A locked deferred-probe handshake retries only when needed;
init never returns failure after allowing a probe to publish ownership. Listener
unwind and module exit retain observation through driver removal.

test-owner-invalidation.py composes the actual owner/init/notifier functions with
actual permanent CPU closure and runtime publication. Its 57 cases cover early
construction deletion, domain mismatch, failed/ambiguous pin acquisition and
abort, synchronous held-operation invalidation, all three original identities,
clean rollback, published retention, and init unwind/publication ordering. The
leaf peers import primary kernel declarations; 18 compiled unsafe variants must
fail behavioral assertions in strict and fatal sanitizer modes. Kernel native
compilation remains required for the full API/driver boundary.

Original-owner bootstrap, raw/PM gates, qualified physical shutdown and public
status/control remain unfinished. The normal probe still does not instantiate
this optional runtime; there is no operational activation parameter.

System/runtime suspend and resume now retain short operation leases through
PCI/PM effects, recovery enqueue and worker restoration. Blocked, unpublished,
retained or permanently detached controllers refuse hardware entry. A held
callback is joined before permanent CPU/resource invalidation can complete.
Internal fast helpers execute beneath the system callback's lease; ordinary
non-recovery controllers retain their existing PM behavior.

Runtime get/put still balance a reference when the owner is closed: actual MHI
queue/cleanup callers ignore get's return and unconditionally put. For those
closed owners the pinned original device receives get_noresume/put_noidle only,
without waking hardware or scheduling PM. Healthy get/put retains the lease
through its normal PM effects, including fast-sleep wake hints and failed gets.

The recovery system-suspend callback records its one runtime-PM disable vote.
Resume returns that exact vote even if hardware admission has since closed;
duplicate callbacks cannot add or drop another actor's vote. The pinned primary
pm_runtime_enable body only changes protected metadata. Hibernation refuses
the optional recovery runtime rather than invoking the legacy unfenced context
destructor; ordinary controllers retain their old freeze/restore behavior.

test-pm-callbacks.py composes 126 actual-C callback/admission/accounting cases
with the actual SRCU and permanent CPU-close functions. It covers all public
callbacks, blocked/initializing/detached/retained/missing-data states, legacy
behavior, held effects, fast and ordinary paired system cycles, error paths and
get/put accounting across closure. Nineteen pinned primary PM/PCI declarations
and bodies check leaf types, usage accounting and metadata-only enable behavior.
The underlying MHI sleep engine is a typed leaf in this suite; this proves the
caller lifetime contract, not physical suspend or modem recovery. Eighteen
compiled unsafe PM variants must fail behavioral assertions. Actual private
probe construction and qualified physical shutdown/control still remain.

First-generation startup now has its own private owner path. It checks the
original published keeper, real empty BOOTING metadata and the exact first
generation before consuming one startup. It closes and joins ordinary operations
before validating fresh PBL and stale-register clearing with MASTER masked. It
then holds an outer operation lease through preparation, the first MASTER grant
and readback, async startup and final producer scheduling. The existing restart
owner now checks the same keeper and retains the same lease through its new
generation's grant. Neither startup path produces a physical reset or retirement
receipt. Mission readiness still comes from the real Mission transition.

Initial startup rechecks the full empty state under the action frame and after
its CPU join; an earlier snapshot cannot authorize a later grant. Startup
consumption/results are cached so retries do not repeat grants. Failed or
ambiguous startup retains its current buffers/PM owners and stays unavailable.
Recovery from that failed current generation remains to integrate before
operational qualification; ambiguous old reset effects must never be replayed.

CPU publication alone no longer authorizes PM hardware effects. System/runtime
callbacks require the actual current generation's power-up consumption; inert,
prepared-but-not-started and stale-generation owners use noresume/noidle
accounting only. The real keeper check has direct published, invalidated,
wrong-domain, unpublished and provider-refusal cases. test-first-start.py runs39
initial PCI caller cases with the actual frame/policy/runtime functions and typed
MMIO, keeper and protocol leaves; concurrent SRCU/IRQ backing closure and the
actual fresh-PBL producer remain covered by their separate suites. This is not
physical startup qualification. No production probe selector or userspace control
is exposed yet; private construction/rollback and qualified shutdown remain.


Private construction checkpoint (still unselected by normal PCI probing):
`mhi_pci_controller_init` shares the original generic/VF/Sahara setup, while
`mhi_pci_recovery_probe` uses a zeroed non-devm wrapper with embedded runtime.
It borrows the PCI probe endpoint lock and try-acquires the serialized original
parent/domain/PM frame. Reservation precedes manual BAR/vector allocation;
runtime and keeper precede core registration from the private event clone.
Successful publication parks generation-one PM refs without preparing coherent
contexts, granting MASTER, resetting hardware or starting firmware under probe.
A later typed control must perform the first start after the borrowed lock ends.
The notification callback is a required typed constructor argument.

Empty rollback joins CPU access, aborts the exact unpublished keeper, removes
only completed core metadata, releases manual resources and the reservation,
then disposes the initialized SRCU domains and private object. Ambiguous cleanup
retains the original bound owner and refs. A pre-runtime quarantine parks
context-zero PM refs without dereferencing a missing runtime or inventing a
recoverable generation; it cannot be promoted into a generation-one owner.
Published/quarantined metadata remains pinned for the boot.

Verification adds 47 actual bootstrap-frame cases, 34 composed constructor cases
and four pre-runtime frame cases. The constructor suite executes real resource,
runtime-init, policy, reservation/pin/publication/rollback and PM-frame bodies;
PCI/provider/core registration and allocator operations are typed peers. The
actual core/IRQ close chain and concurrent invalidation run in separate suites.
The eight extra legacy constructor cases preserve VF configuration/DMA width,
Sahara fallback, sideband/EDL callbacks and normal work/timer setup. None of this
is physical startup/recovery acceptance. Qualified shutdown/control, generation
startup failure recovery, Mission-bound PM lifetime and actual selection remain.


Endpoint suspend now requires the current generation's actual Mission receipt
(`TRANSPORT_READY`) in addition to the consumed power-up identity. The system
callback checks before taking its owned PM-disable vote; runtime and fast paths
check before status, timer, PCI or save-state effects. A refused suspend releases
its operation lease. Loader runtime get/put keep their power-up admission and
balanced accounting during BOOTING/STARTING; requiring Mission there would
prevent firmware loading. The generic controller path remains unchanged.
140 PM cases cover initial/restart loading, unavailable/stale epochs, normal
system/runtime/fast pairs and closure races; six compiled missing-guard or lease
variants are rejected. These are endpoint callback/readiness proofs, not full
firmware/service PM-policy or physical recovery acceptance.


A failed opened current context now has `START_FAILED` metadata, distinct from
an ambiguous old reset (`UNAVAILABLE`). First/restart failure recording preserves
the cached original error and requires actual current context/start-decision,
core/IRQ construction and original predecessor destructor/join/handoff/witness
receipts. A late completion cannot poison a replacement. Asynchronous STARTING
failure can also enter recovery after current-context qualification. Ordinary
recovery rechecks the published keeper before admission/effects.

The new current context is retired through a distinct next-generation physical
transaction; its prior-generation witness cannot free its allocations. Cached
startup replies cannot regrant MASTER. A proved pre-effect abort retains the
same opened context and original PM refs for retry: exact source/origin,
attempt=false, terminal error and no abort effect are required, while original
predecessor destruction/join/witness identity remains independently checked.
An ambiguous consumed reset stays unavailable; status relabeling cannot replay it.

Verification composes actual startup/failure/admission/frame/policy/controller
retirement code over explicit MMIO, reset, core allocation and worker/destructor
peers. Seven startup→retirement→startup chains cover prepare/readback/async failure,
pending firmware/BHI, pre-effect retry and ambiguous new-reset refusal, preserving
PM/device refs and stale-generation fences. Actual physical DMA, memory-destructor
and concurrent-worker producers remain separately tested; no source-only chain
proves operational DATA/SMS/voice or hardware recovery. Typed control/selection,
qualified physical shutdown and generation-bound firmware/service integration
remain before activation or phone qualification.


### Qualified terminal shutdown

The ordinary and shutdown action frames share original topology/domain,
serialization and bounded runtime-PM acquisition/adoption. Shutdown verifies
that driver core's borrowed parent is the original upstream root, asserts the
borrowed root/endpoint locks,and never reacquires or releases them. Hardware
access still requires actual active/no-error/no-pending PM evidence; PCI bus
shutdown's ignored resume result is not that evidence.

The real PCI shutdown callback dispatches operational runtimes to a terminal
stop. It uses the same generation admission,quiescence,distinct physical reset
and fresh MASTER-off/PBL/context-clearing fence as recovery. It retains old
allocations,controller/domain and PM owners rather than invoking child
retirement under driver-core locks. Completed handbacks require complete actual
empty-context/destructor/join/witness receipts plus fresh MASTER/PBL checks.
Every admitted/refused stop then closes CPU admission permanently without
legacy teardown; unsupported interrupt/self-worker/live-system entry refuses
before joins. An uncertain consumed reset cannot be replayed.

The new shutdown-action suite exercises actual frame/policy/action/terminal-stop
logic with explicit physical/MMIO/CPU-close peers. Existing producer/close and
PCI callback fixtures cover real closure/dispatch separately. These checks do
not qualify phone shutdown or physical DMA safety. Production probe/control
selection remains unimplemented and default source behavior remains generic.

### Posted SoC reset writes

The original-owner reset callback reads the reset-request register after its
write, before starting the existing delay or handing over to the PCIe cycle.
This flushes the posted PCIe write, as in upstream MHI reset handling. The
readback value may become invalid as the modem resets; it does not certify
reset completion or authorize releasing any old DMA allocation. All physical
fence, PBL, context, join and retirement checks still apply.

The actual-C recovery-action and control-chain fixtures require the write to
be flushed before the delay. Zero and all-ones readbacks must not produce an
early error or a repeated reset. These ordering tests do not establish that a
missing flush caused any observed modem firmware failure.

### Header layout qualification

The checked cleanup API declaration is anchored to adjacent declarations rather
than a line number. Optional resume tracing changes this header's layout; an
unanchored insertion could otherwise place the prototype inside an inline
function. The header-scope suite compiles the actual power-management section
and requires the API to be visible at file scope. It runs during every native
kernel build, including configurations with tracing disabled. Patch placement
does not change the traced reference kernel's reconstructed source bytes.
