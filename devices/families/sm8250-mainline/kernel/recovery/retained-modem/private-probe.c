/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real constructor, PM frame, resources, runtime and original owner. PCI,
 * provider and core metadata leaves assert ordering; no hardware is modeled.
 */
#define EPROBE_DEFER 517
#define GFP_KERNEL 1
#define PCI_STD_NUM_BARS 6
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCI_IRQ_MSIX 8
#define PCI_IRQ_MSI 16
#define DMA_BIT_MASK(n) ((1ULL << (n)) - 1)
#define WARN_ON_ONCE(v) ((v) ? (warnings++, true) : false)
#define spin_lock_init(p) (*(p) = 0)
#define raw_spin_lock_init(p) (*(p) = 0)
#define raw_spin_lock_irqsave spin_lock_irqsave
#define raw_spin_unlock_irqrestore spin_unlock_irqrestore
#define INIT_WORK(p, fn) ((void)(p), (void)(fn))
#define INIT_DELAYED_WORK INIT_WORK
#define timer_setup(p, fn, flags) ((void)(p), (void)(fn), (void)(flags))
#define might_sleep() REQUIRE(!spin_owner)
struct module { unsigned refs; };
static struct module module;
static struct mhi_pci_recovery_owner mhi_pci_recovery_owner;
static spinlock_t mhi_pci_recovery_owner_lock;
static char registers[4096];
static bool enabled, region, mapped, vectors, pin_owned, pin_published;
static unsigned core_calls, unregister_calls, close_calls, pin_calls, abort_calls, warnings;
static unsigned srcu_inits, srcu_cleanups, srcu_live;
static unsigned frees, allocations, notify_calls;
static struct { void *pointer; bool freed; } memory[16];
static struct mhi_device core_device = { .dev.registered = true };
static struct mhi_pci_device *private_owner(void) { return endpoint.dev.data; }
static void all_owned(void)
{
    all_locked();
    REQUIRE(mhi_pci_recovery_owner.pci == private_owner() && module.refs == 1);
    REQUIRE(mhi_pci_recovery_owner.phase == MHI_PCI_RECOVERY_CONSTRUCTING);
}
static void *new_memory(size_t n)
{
    REQUIRE(allocations < ARRAY_SIZE(memory));
    void *p = calloc(1, n); REQUIRE(p);
    memory[allocations++].pointer = p; return p;
}
static void resource_free(void *p)
{
    if (!p) return;
    for (unsigned i = 0; i < allocations; i++) if (memory[i].pointer == p) {
        REQUIRE(!memory[i].freed); memory[i].freed = true; frees++; free(p); return;
    }
    REQUIRE(false);
}
#define kfree resource_free
static void *kzalloc(size_t n, int flags)
{ REQUIRE(flags == GFP_KERNEL && n == sizeof(struct mhi_pci_device)); return is("wrapper-fails") ? NULL : new_memory(n); }
static void *kmemdup_array(const void *src, size_t count, size_t size, int flag)
{
    all_owned(); REQUIRE(src == events && count == 3 && size == sizeof(*events) && flag == GFP_KERNEL);
    if (is("clone-fails")) return NULL;
    void *p = new_memory(count * size); memcpy(p, src, count * size); return p;
}
static void *kcalloc(size_t count, size_t size, int flag)
{
    all_owned(); REQUIRE(count == 4 && size == sizeof(int) && flag == GFP_KERNEL);
    return is("array-fails") ? NULL : new_memory(count * size);
}
static void device_lock_assert(struct device *dev)
{ REQUIRE((dev == &endpoint.dev && locks[5]) || (dev == &root.dev && locks[4]) || (dev == &host && locks[2])); }
static bool mhi_pci_recovery_registration_ready(void) { return !is("registration-not-ready"); }
static bool try_module_get(struct module *m)
{
    REQUIRE(m == &module && !m->refs); all_locked();
    if (is("module-refuses")) return false;
    m->refs++; return true;
}
static void module_put(struct module *m) { REQUIRE(m == &module && m->refs == 1); all_locked(); m->refs--; }
static void mutex_init(struct mutex *m) { m->held = false; }
static void init_waitqueue_head(wait_queue_head_t *w) { *w = 0; }
static int init_srcu_struct(struct srcu_struct *s)
{
    all_owned(); REQUIRE(!s->initialized && enabled && mapped && vectors && !pin_owned);
    ++srcu_inits;
    if ((is("srcu-users-fails") && srcu_inits == 1) || (is("srcu-operations-fails") && srcu_inits == 2)) return -ENOMEM;
    s->initialized = true; srcu_live++; return 0;
}
static void cleanup_srcu_struct(struct srcu_struct *s)
{
    REQUIRE(s->initialized && !s->readers); s->initialized = false;
    REQUIRE(srcu_live); srcu_live--; srcu_cleanups++;
}
static void synchronize_srcu(struct srcu_struct *s) { REQUIRE(s->initialized && !s->readers); }
static void pci_set_drvdata(struct pci_dev *p, void *data) { REQUIRE(p == &endpoint && locks[5]); p->dev.data = data; }
static const char *pci_name(struct pci_dev *p) { REQUIRE(p == &endpoint); return "fixture"; }
static int pci_enable_device(struct pci_dev *p)
{
    all_owned(); REQUIRE(p == &endpoint && !enabled);
    if (is("enable-fails")) return -EIO;
    enabled = true; return 0;
}
static void pci_disable_device(struct pci_dev *p)
{ REQUIRE(p == &endpoint && enabled && !mapped && !region && !vectors); enabled = false; }
static u16 command = PCI_COMMAND_MASTER;
static void pci_set_master(struct pci_dev *p) { (void)p; REQUIRE(false); }
static int mhi_prepare_for_power_up(struct mhi_controller *c) { (void)c; REQUIRE(false); return -EPERM; }
static void pci_clear_master(struct pci_dev *p)
{ all_owned(); REQUIRE(p == &endpoint && enabled); if (!is("master-stuck")) command &= ~PCI_COMMAND_MASTER; }
static int pci_read_config_word(struct pci_dev *p, int offset, u16 *value)
{ all_owned(); REQUIRE(p == &endpoint && offset == PCI_COMMAND && enabled); *value = command; return is("command-read-fails") ? -EIO : 0; }
static int pci_request_region(struct pci_dev *p, unsigned bar, const char *name)
{ all_owned(); REQUIRE(p == &endpoint && !bar && enabled && !region && name); if (is("region-fails")) return -EBUSY; region = true; return 0; }
static void pci_release_region(struct pci_dev *p, unsigned bar)
{ REQUIRE(p == &endpoint && !bar && region && !mapped && !vectors); region = false; }
static void *pci_iomap(struct pci_dev *p, unsigned bar, unsigned long max)
{ all_owned(); REQUIRE(p == &endpoint && !bar && !max && region && !mapped); if (is("map-fails")) return NULL; mapped = true; return registers; }
static void pci_iounmap(struct pci_dev *p, void *ptr)
{ REQUIRE(p == &endpoint && ptr == registers && mapped && !vectors); mapped = false; }
static unsigned long pci_resource_len(struct pci_dev *p, unsigned bar)
{ REQUIRE(p == &endpoint && !bar && mapped); return sizeof(registers); }
static int dma_set_mask_and_coherent(struct device *d, u64 mask)
{
    all_owned(); REQUIRE(d == &endpoint.dev && mapped && mask == DMA_BIT_MASK(32));
    if (is("pre-runtime-orphan")) { private_owner()->mhi_cntrl.sfr = &domain; return -EIO; }
    return is("mask-fails") ? -EIO : 0;
}
static int pci_alloc_irq_vectors(struct pci_dev *p, unsigned min, unsigned max, unsigned flags)
{ all_owned(); REQUIRE(p == &endpoint && min == 1 && max == 4 && flags == (PCI_IRQ_MSIX | PCI_IRQ_MSI) && !vectors); if (is("vectors-fail")) return -ENOSPC; vectors = true; return 4; }
static void pci_free_irq_vectors(struct pci_dev *p) { REQUIRE(p == &endpoint && vectors); vectors = false; }
static int pci_irq_vector(struct pci_dev *p, unsigned vector)
{ all_owned(); REQUIRE(p == &endpoint && vectors && vector < 4); return is("vector-lookup-fails") && vector == 1 ? -EIO : (int)vector + 40; }
static int qcom_pcie_recovery_pin(struct pci_dev *ep, struct pci_driver *driver, struct iommu_domain *dom, u64 *cookie)
{
    all_owned(); REQUIRE(!spin_owner && ep == &endpoint && driver == &mhi_pci_driver && dom == &domain && cookie && !pin_owned);
    struct mhi_recovery_runtime *r = private_owner()->mhi_cntrl.recovery;
    REQUIRE(r && r->initializing && r->blocked && !r->core_registered && srcu_live == 2);
    pin_calls++; *cookie = 0; if (is("pin-fails")) return -EIO;
    pin_owned = true; *cookie = 19;
    if (is("pin-invalidated")) mhi_pci_recovery_owner.invalidated = true;
    return 0;
}
static int qcom_pcie_recovery_pin_check(struct pci_dev *ep, struct iommu_domain *dom, u64 cookie)
{ all_owned(); REQUIRE(!spin_owner && ep == &endpoint && dom == &domain && cookie == 19 && pin_owned); return is("pin-check-fails") ? -EXDEV : 0; }
static int qcom_pcie_recovery_pin_publish(struct pci_dev *ep, u64 cookie)
{
    all_owned(); REQUIRE(!spin_owner && ep == &endpoint && cookie == 19 && pin_owned && !pin_published);
    if (is("pin-publish-fails") || is("unregister-refuses") || is("rollback-orphan")) return -EIO;
    pin_published = true;
    if (is("cpu-open-fails")) private_owner()->mhi_cntrl.recovery->requested = true;
    if (is("publish-invalidated")) mhi_pci_recovery_owner.invalidated = true;
    return 0;
}
static int qcom_pcie_recovery_pin_abort(struct pci_dev *ep, u64 cookie)
{ all_owned(); REQUIRE(!spin_owner && ep == &endpoint && cookie == 19 && pin_owned && !pin_published); abort_calls++; if (is("abort-fails")) return -EPERM; pin_owned = false; return 0; }
static int pci_save_state(struct pci_dev *p)
{ all_owned(); REQUIRE(p == &endpoint && pin_owned && !core_calls); return is("save-fails") ? -EIO : 0; }
static struct pci_saved_state *pci_store_saved_state(struct pci_dev *p)
{ all_owned(); REQUIRE(p == &endpoint && pin_owned && !core_calls); return is("store-fails") ? NULL : new_memory(sizeof(struct pci_saved_state)); }
static int pci_load_saved_state(struct pci_dev *p, struct pci_saved_state *state)
{ all_owned(); REQUIRE(p == &endpoint && !state && private_owner()->pci_state && pin_owned && !core_calls); return is("load-fails") ? -EIO : 0; }
static int mhi_register_controller(struct mhi_controller *c, const struct mhi_controller_config *cfg)
{
    all_owned(); REQUIRE(c == &private_owner()->mhi_cntrl && pin_owned && !pin_published && private_owner()->pci_state);
    REQUIRE(cfg == &private_owner()->recovery_resources.config && cfg->event_cfg != events);
    struct mhi_recovery_runtime *r = c->recovery;
    REQUIRE(r && r->initializing && r->blocked && !r->detached && !r->core_registered && !r->irqs_enabled);
    REQUIRE(!c->mhi_ctxt && !c->sfr && !c->fbc_image && !c->rddm_image && !(command & PCI_COMMAND_MASTER));
    core_calls++;
    if (is("core-fails") || is("abort-fails")) return -EIO;
    r->core_registered = r->irqs_registered = true; c->mhi_dev = &core_device; return 0;
}
static void mhi_unregister_controller(struct mhi_controller *c)
{
    all_owned(); REQUIRE(c == &private_owner()->mhi_cntrl && !pin_owned && !pin_published);
    REQUIRE(c->recovery->core_registered && c->recovery->detached && c->recovery->initializing);
    unregister_calls++;
    if (is("unregister-refuses")) return;
    c->recovery->core_registered = c->recovery->irqs_registered = false; c->mhi_dev = NULL;
    if (is("rollback-orphan")) c->sfr = &domain;
}
static int mhi_pci_recovery_close(struct mhi_pci_device *p)
{
    /* The real close/IRQ join chain is independently exercised by producer and
     * owner suites. This leaf enforces the constructor's prepublication edge.
     */
    REQUIRE(p == private_owner() && p->mhi_cntrl.recovery);
    struct mhi_recovery_runtime *r = p->mhi_cntrl.recovery;
    REQUIRE(!r->power_up_generation && !p->mhi_cntrl.mhi_ctxt);
    int ret = mhi_recovery_detach(&p->mhi_cntrl); REQUIRE(!ret);
    r->epoch.phase = MHI_RECOVERY_UNAVAILABLE; p->retained_owned = true;
    r->irqs_registered = false; close_calls++; return 0;
}
static void mhi_pci_recovery_work(void) { REQUIRE(false); }
static void mhi_pci_poll_worker(void) { REQUIRE(false); }
static void health_check(void) { REQUIRE(false); }
static void mhi_pci_read_reg(void) { REQUIRE(false); }
static void mhi_pci_write_reg(void) { REQUIRE(false); }
static void mhi_pci_status_cb(void) { REQUIRE(false); }
static void mhi_pci_runtime_get(void) { REQUIRE(false); }
static void mhi_pci_runtime_put(void) { REQUIRE(false); }
static void mhi_pci_generic_edl_trigger(void) { REQUIRE(false); }
static void mhi_pci_wake_get_nop(void) { REQUIRE(false); }
static void mhi_pci_wake_put_nop(void) { REQUIRE(false); }
static void mhi_pci_wake_toggle_nop(void) { REQUIRE(false); }
static void requested(struct mhi_controller *c, u64 generation) { REQUIRE(c && generation); notify_calls++; }
#define dev_warn(...) ((void)0)
/* ACTUAL_FRAME */
/* ACTUAL_FUNCTIONS */
int main(int argc, char **argv)
{
    REQUIRE(argc == 2); mode = argv[1]; probe_mode = true; locks[5] = true;
    endpoint.dev.driver = &mhi_pci_driver.driver; mhi_pci_driver.driver.owner = &module;
    if (is("foreign-owner")) endpoint.dev.data = &domain;
    if (is("reserve-refuses")) mhi_pci_recovery_owner.phase = MHI_PCI_RECOVERY_CONSTRUCTING;
    int ret = mhi_pci_recovery_probe(&endpoint, &mhi_embedded_sdx55_info, is("invalid-request") ? NULL : requested);
    bool healthy = is("success") || is("duplicate");
    bool quarantine = is("cpu-open-fails") || is("publish-invalidated") || is("abort-fails") ||
                      is("unregister-refuses") || is("pre-runtime-orphan") || is("rollback-orphan");
    REQUIRE((ret == 0) == (healthy || quarantine));
    REQUIRE(!warnings && !notify_calls && !spin_owner);
    for (unsigned i = 0; i < 5; i++) REQUIRE(!locks[i]);
    REQUIRE(locks[5]);
    if (healthy || quarantine) {
        struct mhi_pci_device *p = private_owner(); REQUIRE(p && p->recovery_private);
        REQUIRE(mhi_pci_recovery_owner.pci == p && mhi_pci_recovery_owner.phase == MHI_PCI_RECOVERY_PUBLISHED);
        REQUIRE(p->recovery_resources.published && module.refs == 1 && p->recovery_pm_held == 3);
        REQUIRE(endpoint.dev.refs == 3 && root.dev.refs == 3 && host.refs == 3);
        REQUIRE(!pm_puts && !enables && !dev_puts && !frees);
        if (healthy) {
            REQUIRE(pin_owned && pin_published && p->pci_state && enabled && mapped && vectors);
            REQUIRE(p->recovery_pm_context == 1 && p->recovery_pm_domain == &domain);
            struct mhi_recovery_runtime *r = p->mhi_cntrl.recovery;
            REQUIRE(r == &p->recovery_runtime && !r->initializing && !r->blocked && !r->detached);
            REQUIRE(r->core_registered && r->irqs_registered && !r->irqs_enabled && !r->power_up_generation);
            REQUIRE(r->epoch.phase == MHI_RECOVERY_BOOTING && !r->epoch.effect_consumed && !r->epoch.dma_fenced);
            REQUIRE(!p->retained_owned && !p->mhi_cntrl.mhi_ctxt && srcu_live == 2 && core_calls == 1);
            if (is("duplicate")) { unsigned before = allocations; REQUIRE(mhi_pci_recovery_probe(&endpoint, &mhi_embedded_sdx55_info, requested) == -EALREADY); REQUIRE(allocations == before && private_owner() == p); }
        } else {
            REQUIRE(mhi_pci_recovery_owner.invalidated && p->retained_owned);
            REQUIRE(p->recovery_result < 0);
            if (is("pre-runtime-orphan")) REQUIRE(!p->mhi_cntrl.recovery && p->recovery_pm_context == 0 && !srcu_live);
            else REQUIRE(p->mhi_cntrl.recovery && p->mhi_cntrl.recovery->detached);
        }
    } else {
        REQUIRE(!enabled && !region && !mapped && !vectors && !pin_owned && !pin_published && !module.refs);
        REQUIRE(endpoint.dev.refs == 1 && root.dev.refs == 1 && host.refs == 1);
        REQUIRE(pm_gets == pm_puts && disables == enables && dev_gets == dev_puts);
        REQUIRE(allocations == frees && !srcu_live);
        if (is("invalid-request")) REQUIRE(!allocations && !pm_gets);
        if (!is("foreign-owner")) REQUIRE(!endpoint.dev.data);
        else REQUIRE(endpoint.dev.data == &domain && !allocations);
        if (!is("reserve-refuses")) REQUIRE(mhi_pci_recovery_owner.phase == MHI_PCI_RECOVERY_EMPTY);
    }
    /* Host-only raw disposal after ownership assertions. Nothing is DMA-backed;
     * the real quarantined/published owner remains pinned for the entire boot.
     */
    for (unsigned i = 0; i < allocations; i++) if (!memory[i].freed) free(memory[i].pointer);
    printf("PASS: actual private constructor %s\n", mode); return 0;
}
