/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Teardown side effects are forbidden for an unfenced operational owner. */
#define PCI_D3hot 3
static int legacy_releases,power_changes;
static const struct mhi_pci_dev_info mhi_embedded_sdx55_info={.poll_events=true};
static void ordinary(struct mhi_controller *c)
{ REQUIRE(c==&p.mhi_cntrl&&!c->recovery);legacy_releases++; }
void mhi_power_down(struct mhi_controller *c,bool graceful)
{ REQUIRE(graceful);ordinary(c); }
void mhi_unprepare_after_power_down(struct mhi_controller *c)
{ ordinary(c);c->mhi_ctxt=NULL;c->sfr=NULL; }
void mhi_unregister_controller(struct mhi_controller *c) { ordinary(c); }
void mhi_soc_reset(struct mhi_controller *c) { ordinary(c); }
static void kfree(const void *ptr) { REQUIRE(!p.mhi_cntrl.recovery&&ptr==p.pci_state);legacy_releases++; }
static void mhi_pci_probe_hold_put(struct mhi_pci_device *owner)
{ REQUIRE(owner==&p&&!p.mhi_cntrl.recovery); }
void pci_disable_sriov(struct pci_dev *dev)
{ REQUIRE(dev==&endpoint&&!p.mhi_cntrl.recovery);legacy_releases++; }
bool pci_pme_capable(struct pci_dev *dev,pci_power_t state)
{ REQUIRE(dev==&endpoint&&state==PCI_D3hot&&!p.mhi_cntrl.recovery);return true; }
static void pm_runtime_get_noresume(struct device *dev)
{ REQUIRE(dev==&endpoint.dev&&!p.mhi_cntrl.recovery); }
int pci_set_power_state(struct pci_dev *dev,pci_power_t state)
{ REQUIRE(dev==&endpoint&&state==PCI_D3hot&&!p.mhi_cntrl.recovery);power_changes++;dev->current_state=state;return 0; }
static const char *pci_power_name(pci_power_t state)
{ REQUIRE(state==PCI_D3hot);return "D3hot"; }

/* The dedicated shutdown suite executes its real action; this boundary peer
 * checks that the real PCI callback dispatches there, then uses actual close.
 */
static int qualified_shutdown_calls;
static int mhi_pci_recovery_close(struct mhi_pci_device *owner);
static int mhi_pci_recovery_shutdown(struct mhi_pci_device *owner)
{ qualified_shutdown_calls++; return mhi_pci_recovery_close(owner); }
