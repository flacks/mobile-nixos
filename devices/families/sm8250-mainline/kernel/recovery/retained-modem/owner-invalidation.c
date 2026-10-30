/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real owner code composed with real CPU closure; leaf driver-core peers. */
typedef u64 dma_addr_t;
#define IS_REACHABLE(config) 1
#define EPROBE_DEFER 517
#define IOMMU_DOMAIN_DMA 3
#define DEFINE_SPINLOCK(name) spinlock_t name = PTHREAD_MUTEX_INITIALIZER
#define THIS_MODULE (&module)
#define KBUILD_MODNAME "mhi_pci_generic"
struct bus_type { int identity; };
struct module { unsigned refs; };
struct device_driver { const char *name; struct module *owner; };
struct pci_driver { struct device_driver driver; bool driver_managed_dma; };
struct pci_bus { unsigned number; int domain; struct pci_dev *self; };
struct pci_host_bridge { struct device dev; };
struct notifier_block;
/* PRIMARY_APIS */
/* OWNER_TYPES */
static DEFINE_SPINLOCK(mhi_pci_recovery_owner_lock);
static DEFINE_SPINLOCK(mhi_pci_recovery_registration_lock);
static struct mhi_pci_recovery_owner mhi_pci_recovery_owner;
static bool mhi_pci_recovery_driver_ready, mhi_pci_recovery_deferred_probe;
static bool retained_diagnostic, retained_probe_hold;
static struct mutex retained_diagnostic_lock;
static struct module module;
const struct bus_type pci_bus_type = { 1 }, platform_bus_type = { 2 };
static struct device_driver host_driver = { .name="qcom-pcie" };
static struct pci_driver mhi_pci_driver;
static struct pci_dev root, foreign_root;
static struct device host, foreign_device;
static struct pci_bus bus, root_bus;
static struct pci_host_bridge bridge;
static struct mhi_device mhi_device;
static struct iommu_domain foreign_domain;
static _Thread_local bool identity_locks;
static bool board_compatible = true, module_refused;
static bool pci_registered, platform_registered, driver_registered;
static bool pin_owned, pin_published;
static int pin_calls, check_calls, publish_calls, abort_calls, attaches, warnings;
static int pci_notifier_error, platform_notifier_error, driver_error, attach_error;
static int pin_error, check_error, publish_error, abort_error;
static bool invalidate_pin, invalidate_publish, reject_cpu_open, defer_initial;
static bool attach_publishes;
static int mhi_pci_recovery_invalidate(struct notifier_block *, unsigned long, void *);
static bool mhi_pci_recovery_registration_ready(void);
static int mhi_pci_recovery_owner_publish(struct mhi_pci_device *);
static int mhi_pci_recovery_owner_reserve(struct mhi_pci_device *,struct pci_dev *,struct device *);
static int mhi_pci_recovery_owner_pin(struct mhi_pci_device *);
/* mhi_pci_recovery_pci_notifier */
/* mhi_pci_recovery_platform_notifier */
#undef lockdep_assert_held
#define lockdep_assert_held(lock) REQUIRE((void *)(lock) != &retained_diagnostic_lock || identity_locks)
#define mhi_embedded_sdx55_info info
#define pr_warn(...) do { warnings++; } while (0)
static void device_lock_assert(struct device *dev)
{ REQUIRE(identity_locks && (dev==&endpoint.dev || dev==&root.dev || dev==&host)); }
static bool device_is_registered(struct device *dev) { return dev->registered; }
static bool of_machine_is_compatible(const char *name)
{ REQUIRE(!strcmp(name,"oneplus,instantnoodle"));return board_compatible; }
static int pci_domain_nr(struct pci_bus *b) { REQUIRE(b);return b->domain; }
static struct pci_dev *pci_upstream_bridge(struct pci_dev *dev)
{ REQUIRE(dev==&endpoint);return dev->bus->self; }
struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *b)
{ REQUIRE(b==&bus);return &bridge; }
struct device *get_device(struct device *dev)
{ REQUIRE(dev && identity_locks);dev->refs++;return dev; }
void put_device(struct device *dev)
{ REQUIRE(dev && dev->refs>1 && identity_locks);dev->refs--; }
bool try_module_get(struct module *m)
{ REQUIRE(m==&module && identity_locks);if(module_refused)return false;m->refs++;return true; }
void module_put(struct module *m)
{ REQUIRE(m==&module && m->refs && identity_locks);m->refs--; }
int bus_register_notifier(const struct bus_type *b,struct notifier_block *nb)
{
    REQUIRE(nb->priority==INT_MAX && nb->notifier_call==mhi_pci_recovery_invalidate);
    if(b==&pci_bus_type){REQUIRE(!pci_registered);if(pci_notifier_error)return pci_notifier_error;pci_registered=true;}
    else{REQUIRE(b==&platform_bus_type&&pci_registered&&!platform_registered);if(platform_notifier_error)return platform_notifier_error;platform_registered=true;}
    return 0;
}
int bus_unregister_notifier(const struct bus_type *b,struct notifier_block *nb)
{
    REQUIRE(nb->priority==INT_MAX&&!driver_registered);
    if(b==&platform_bus_type){REQUIRE(platform_registered&&pci_registered);platform_registered=false;}
    else{REQUIRE(b==&pci_bus_type&&pci_registered&&!platform_registered);pci_registered=false;}
    return 0;
}
int __pci_register_driver(struct pci_driver *d,struct module *m,const char *name)
{
    REQUIRE(d==&mhi_pci_driver&&m==&module&&name&&pci_registered&&platform_registered);
    d->driver.owner=m;
    if(defer_initial)REQUIRE(!mhi_pci_recovery_registration_ready());
    if(driver_error)return driver_error;
    driver_registered=true;return 0;
}
void pci_unregister_driver(struct pci_driver *d)
{
    REQUIRE(d==&mhi_pci_driver&&driver_registered&&pci_registered&&platform_registered);
    REQUIRE(!mhi_pci_recovery_driver_ready);driver_registered=false;
}
int driver_attach(const struct device_driver *d)
{
    REQUIRE(d==&mhi_pci_driver.driver&&driver_registered&&mhi_pci_recovery_driver_ready);attaches++;
    if(attach_publishes){REQUIRE(!mhi_pci_recovery_owner_reserve(&p,&root,&host));REQUIRE(!mhi_pci_recovery_owner_pin(&p));REQUIRE(!mhi_pci_recovery_owner_publish(&p));}
    return attach_error;
}
int qcom_pcie_recovery_pin(struct pci_dev *ep,struct pci_driver *d,struct iommu_domain *dom,u64 *cookie)
{
    REQUIRE(!spin_depth&&identity_locks&&ep==&endpoint&&d==&mhi_pci_driver&&dom==&domain&&cookie&&!pin_owned);
    pin_calls++;*cookie=0;if(pin_error)return pin_error;
    pin_owned=true;*cookie=19;
    if(invalidate_pin)REQUIRE(mhi_pci_recovery_invalidate(NULL,BUS_NOTIFY_DEL_DEVICE,&host)==NOTIFY_OK);
    return 0;
}
int qcom_pcie_recovery_pin_check(struct pci_dev *ep,struct iommu_domain *dom,u64 cookie)
{ REQUIRE(!spin_depth&&identity_locks&&ep==&endpoint&&dom==&domain&&cookie==19&&pin_owned);check_calls++;return check_error; }
int qcom_pcie_recovery_pin_publish(struct pci_dev *ep,u64 cookie)
{
    REQUIRE(!spin_depth&&identity_locks&&ep==&endpoint&&cookie==19&&pin_owned&&!pin_published);publish_calls++;
    if(publish_error)return publish_error;
    pin_published=true;
    if(invalidate_publish)REQUIRE(mhi_pci_recovery_invalidate(NULL,BUS_NOTIFY_DEL_DEVICE,&root.dev)==NOTIFY_OK);
    if(reject_cpu_open)r.requested=true;
    return 0;
}
int qcom_pcie_recovery_pin_abort(struct pci_dev *ep,u64 cookie)
{ REQUIRE(!spin_depth&&identity_locks&&ep==&endpoint&&cookie==19&&pin_owned&&!pin_published);abort_calls++;if(abort_error)return abort_error;pin_owned=false;return 0; }
/* OWNER_FUNCTIONS */
static void retained(void)
{ REQUIRE(endpoint.dev.refs==2&&root.dev.refs==2&&host.refs==2&&module.refs==1); }
static void balanced(void)
{ REQUIRE(endpoint.dev.refs==1&&root.dev.refs==1&&host.refs==1&&!module.refs); }
static void setup_owner(void)
{
    struct mhi_controller *c=&p.mhi_cntrl;
    identity_locks=true;p.info=&info;p.recovery_private=true;p.retained_owned=true;
    mhi_pci_driver.driver.owner=&module;endpoint.data=&p;
    endpoint.vendor=endpoint.subsystem_vendor=0x17cb;endpoint.device=0x0306;endpoint.subsystem_device=0x010c;
    endpoint.dev.registered=root.dev.registered=host.registered=true;
    endpoint.dev.refs=root.dev.refs=host.refs=1;endpoint.dev.driver=&mhi_pci_driver.driver;host.driver=&host_driver;
    bus.number=1;bus.domain=2;bus.self=&root;endpoint.bus=&bus;root.bus=&root_bus;
    bridge.dev.parent=&host;c->cntrl_dev=&endpoint.dev;c->mhi_dev=&mhi_device;
    c->recovery=&r;c->regs=registers;c->irq=irqs;c->embedded_sbl=true;
    r.epoch.endpoint=&endpoint.dev;r.epoch.domain=&domain;r.epoch.phase=MHI_RECOVERY_BOOTING;
    r.epoch.generation=r.epoch.source_generation=r.context_generation=1;
    r.initializing=r.blocked=r.core_registered=r.irqs_registered=true;
    c->mhi_event=&event;c->total_ev_rings=1;
    p.recovery_resources=(struct mhi_pci_resources){.endpoint=&endpoint,.enabled=true,.region=true,.vectors=true,.bar=registers,.irqs=irqs};
    REQUIRE(!init_srcu_struct(&r.operations));spin_lock_init(&r.lock);mutex_init(&r.irq_lock);spin_lock_init(&p.retained_mmio_lock);
    REQUIRE(!pthread_rwlock_init(&c->pm_lock,NULL));init_waitqueue_head(&c->state_event);
    mhi_pci_recovery_driver_ready=true;
}
static void reserve_owner(void)
{ REQUIRE(!mhi_pci_recovery_owner_reserve(&p,&root,&host));retained(); }
static void pin_owner(void)
{ reserve_owner();REQUIRE(!mhi_pci_recovery_owner_pin(&p));REQUIRE(pin_owned&&mhi_pci_recovery_owner.pin_cookie==19); }
static void publish_owner(void)
{ pin_owner();REQUIRE(!mhi_pci_recovery_owner_publish(&p));REQUIRE(!r.blocked&&!r.initializing&&!p.retained_owned&&pin_published); }
static void clean_metadata(void)
{
    REQUIRE(!pin_owned);REQUIRE(!mhi_pci_recovery_close(&p));
    memset(&p.recovery_resources,0,sizeof(p.recovery_resources));r.core_registered=false;
    p.mhi_cntrl.regs=NULL;p.mhi_cntrl.irq=NULL;
}
static struct device *target(void)
{ return strstr(mode,"endpoint")?&endpoint.dev:strstr(mode,"root")?&root.dev:&host; }
static void *notify_thread(void *unused)
{ REQUIRE(!identity_locks);REQUIRE(mhi_pci_recovery_invalidate(NULL,BUS_NOTIFY_UNBIND_DRIVER,target())==NOTIFY_OK);closed=1;return unused; }
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];setup_owner();
    if(!strncmp(mode,"init",4)||!strcmp(mode,"exit")){
        mhi_pci_recovery_driver_ready=false;
        if(is("init-pci-bus-fails"))pci_notifier_error=-EIO;
        if(is("init-platform-bus-fails"))platform_notifier_error=-EIO;
        if(strstr(mode,"driver-fails"))driver_error=-EIO;
        defer_initial=strstr(mode,"deferred")!=NULL;
        if(is("init-retry-refuses")){defer_initial=true;attach_error=-EIO;}
        if(strstr(mode,"init-publishes")){defer_initial=attach_publishes=true;if(strstr(mode,"retry-error"))attach_error=-EIO;}
        int ret=mhi_pci_init();
        if(pci_notifier_error||platform_notifier_error||driver_error)REQUIRE(ret==-EIO&&!pci_registered&&!platform_registered&&!driver_registered&&!mhi_pci_recovery_driver_ready);
        else{
            REQUIRE(!ret&&pci_registered&&platform_registered&&driver_registered&&mhi_pci_recovery_driver_ready);
            REQUIRE(attaches==(int)defer_initial&&warnings==(int)(attach_error!=0));
            if(attach_publishes){REQUIRE(pin_published&&!r.blocked&&!r.initializing);retained();}
            else{mhi_pci_exit();REQUIRE(!pci_registered&&!platform_registered&&!driver_registered&&!mhi_pci_recovery_driver_ready);}
        }
        if(!attach_publishes)balanced();
    }else if(is("not-ready")||is("private-required")||is("module-refused")||!strncmp(mode,"wrong-",6)){
        if(is("not-ready"))mhi_pci_recovery_driver_ready=false;
        if(is("private-required"))p.recovery_private=false;
        if(is("module-refused"))module_refused=true;
        if(is("wrong-profile"))p.info=NULL;
        if(is("wrong-board"))board_compatible=false;
        if(is("wrong-device"))endpoint.device++;
        if(is("wrong-host"))host_driver.name="other";
        int ret=mhi_pci_recovery_owner_reserve(&p,is("wrong-root")?&foreign_root:&root,&host);
        REQUIRE(ret<0&&mhi_pci_recovery_owner.phase==MHI_PCI_RECOVERY_EMPTY&&!pin_calls);balanced();
    }else if(!strncmp(mode,"construct-delete-",17)){
        reserve_owner();identity_locks=false;
        REQUIRE(mhi_pci_recovery_invalidate(NULL,BUS_NOTIFY_DEL_DEVICE,target())==NOTIFY_OK);
        REQUIRE(mhi_pci_recovery_owner.invalidated&&!r.detached&&r.initializing&&r.blocked);
        identity_locks=true;REQUIRE(mhi_pci_recovery_owner_pin(&p)<0&&!pin_calls);retained();
        clean_metadata();REQUIRE(!mhi_pci_recovery_owner_release(&p));balanced();
    }else if(is("reserve-without-runtime")||is("delete-before-runtime")){
        p.mhi_cntrl.recovery=NULL;reserve_owner();
        if(is("delete-before-runtime")){
            identity_locks=false;REQUIRE(mhi_pci_recovery_invalidate(NULL,BUS_NOTIFY_DEL_DEVICE,&endpoint.dev)==NOTIFY_OK);
            identity_locks=true;REQUIRE(mhi_pci_recovery_owner.invalidated&&!r.detached&&!timer_shutdown);
        }
        REQUIRE(!mhi_pci_recovery_owner_abort_pin(&p));
        memset(&p.recovery_resources,0,sizeof(p.recovery_resources));p.mhi_cntrl.regs=NULL;p.mhi_cntrl.irq=NULL;
        REQUIRE(!mhi_pci_recovery_owner_release(&p));balanced();
    }else if(!strncmp(mode,"check-",6)){
        if(is("check-before-publication"))pin_owner();else publish_owner();
        if(is("check-invalidated"))REQUIRE(mhi_pci_recovery_invalidate(NULL,BUS_NOTIFY_DEL_DEVICE,&host)==NOTIFY_OK);
        if(is("check-domain-mismatch"))r.epoch.domain=&foreign_domain;
        if(is("check-provider-refuses"))check_error=-EXDEV;
        int before=check_calls,ret=mhi_pci_recovery_owner_check(&p);
        if(is("check-published"))REQUIRE(!ret&&check_calls==before+1);
        else if(is("check-provider-refuses"))REQUIRE(ret==-EXDEV&&check_calls==before+1);
        else REQUIRE(ret<0&&check_calls==before);
        retained();
    }else if(is("missing-domain")||is("pin-refused")||is("pin-invalidated")){
        reserve_owner();if(is("missing-domain"))r.epoch.domain=NULL;
        if(is("pin-refused"))pin_error=-EIO;
        if(is("pin-invalidated"))invalidate_pin=true;
        REQUIRE(mhi_pci_recovery_owner_pin(&p)<0&&r.blocked&&r.initializing);retained();
        if(invalidate_pin)REQUIRE(pin_owned&&mhi_pci_recovery_owner.pin_cookie==19);
    }else if(is("abort-clean")||is("abort-kept")||is("release-resources-live")||is("release-core-live")){
        pin_owner();if(is("abort-kept"))abort_error=-EPERM;
        int ret=mhi_pci_recovery_owner_abort_pin(&p);
        if(abort_error){REQUIRE(ret==-EPERM&&r.detached&&pin_owned&&p.recovery_resources.published);retained();}
        else{
            REQUIRE(!ret&&!pin_owned&&!mhi_pci_recovery_owner.pin_cookie&&abort_calls==1);
            REQUIRE(mhi_pci_recovery_owner_release(&p)<0);retained();
            if(!is("release-resources-live")){
                memset(&p.recovery_resources,0,sizeof(p.recovery_resources));
                p.mhi_cntrl.regs=NULL;p.mhi_cntrl.irq=NULL;
                if(!is("release-core-live")){r.core_registered=false;REQUIRE(!mhi_pci_recovery_owner_release(&p));balanced();}
                else{REQUIRE(mhi_pci_recovery_owner_release(&p)<0);retained();}
            }
        }
    }else if(is("publish-domain-mismatch")||is("pin-check-fails")||is("pin-publish-fails")||is("resource-incomplete")||is("cpu-open-fails")||is("invalid-before-publish")||is("invalid-during-publish")){
        pin_owner();if(is("pin-check-fails"))check_error=-EXDEV;
        if(is("publish-domain-mismatch"))r.epoch.domain=&foreign_domain;
        if(is("pin-publish-fails"))publish_error=-EIO;
        if(is("resource-incomplete"))p.recovery_resources.region=false;
        if(is("cpu-open-fails"))reject_cpu_open=true;
        if(is("invalid-during-publish"))invalidate_publish=true;
        if(is("invalid-before-publish"))REQUIRE(mhi_pci_recovery_invalidate(NULL,BUS_NOTIFY_DEL_DEVICE,&endpoint.dev)==NOTIFY_OK);
        REQUIRE(mhi_pci_recovery_owner_publish(&p)<0&&r.blocked);retained();
        if(pin_published)REQUIRE(r.detached&&p.recovery_resources.published&&mhi_pci_recovery_owner.phase==MHI_PCI_RECOVERY_PUBLISHED);
        else REQUIRE(!r.detached&&r.initializing&&!p.recovery_resources.published);
    }else{
        publish_owner();retained();
        if(is("publish"))REQUIRE(r.epoch.phase==MHI_RECOVERY_BOOTING&&!r.epoch.dma_fenced);
        else if(is("duplicate")){REQUIRE(mhi_pci_recovery_owner_reserve(&p,&root,&host)<0);REQUIRE(mhi_pci_recovery_owner_publish(&p)==-EALREADY&&pin_calls==1&&publish_calls==1);retained();}
        else if(is("release-published")){REQUIRE(mhi_pci_recovery_owner_release(&p)<0);retained();}
        else if(is("unrelated")||is("late-event")){
            REQUIRE(mhi_pci_recovery_invalidate(NULL,is("late-event")?BUS_NOTIFY_UNBOUND_DRIVER:BUS_NOTIFY_DEL_DEVICE,is("late-event")?&endpoint.dev:&foreign_device)==NOTIFY_DONE);
            REQUIRE(!r.detached&&!r.blocked);
        }else if(!strncmp(mode,"held-unbind-",12)){
            int token=mhi_recovery_operation_get(&p.mhi_cntrl);REQUIRE(token>0);pthread_t t;
            REQUIRE(!pthread_create(&t,NULL,notify_thread,NULL));
            for(int i=0;i<1000&&!READ_ONCE(r.detached);i++)usleep(1000);
            REQUIRE(READ_ONCE(r.detached));usleep(20000);REQUIRE(!closed&&readers()==1);
            mhi_recovery_operation_put(&p.mhi_cntrl,token);REQUIRE(!pthread_join(t,NULL)&&closed);retained();
        }else{
            identity_locks=false;unsigned action=!strncmp(mode,"delete-",7)?BUS_NOTIFY_DEL_DEVICE:BUS_NOTIFY_UNBIND_DRIVER;
            REQUIRE(mhi_pci_recovery_invalidate(NULL,action,target())==NOTIFY_OK);
            REQUIRE(r.detached&&r.blocked&&p.retained_owned&&timer_shutdown&&mhi_recovery_operation_get(&p.mhi_cntrl)<0);
            REQUIRE(!r.epoch.dma_fenced&&!r.retired_generation&&p.recovery_resources.published);retained();
            if(is("duplicate-unbind")){REQUIRE(mhi_pci_recovery_invalidate(NULL,action,target())==NOTIFY_OK);REQUIRE(irq_frees==2);}
        }
    }
    REQUIRE(!readers()&&!spin_depth&&!pm_depth);
    cleanup_srcu_struct(&r.operations);return 0;
}
