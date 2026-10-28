# Retained SDX55 controller diagnostic (experimental, default off)

Author: Jean Lucas <jean@4ray.co>.

This optional patch is not imported by a production configuration. It targets the
OnePlus 8 embedded SDX55 on RC2/domain 2 only. It is a source/build candidate,
not hardware-qualified recovery. It never prepares MHI contexts, publishes DMA
addresses, loads firmware, or restores data/IMS/voice. The modem remains unavailable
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
