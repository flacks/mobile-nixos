/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if(!(v)){fprintf(stderr,"failed:%d:%s\n",__LINE__,#v);exit(86);} }while(0)
typedef uint64_t u64;typedef uintptr_t dma_addr_t;
#define U64_MAX UINT64_MAX
#define EPROBE_DEFER 517
#define IS_REACHABLE(option) 1
#define IS_BUILTIN(option) LIVE_BUILTIN
#define EXPORT_SYMBOL_GPL(name)
#define IOMMU_DOMAIN_DMA 3
struct module { int refs; };
struct device_driver { struct module *owner; };
struct mutex { bool held; };
struct xarray { bool nonempty; };
struct iommu_domain { int type; };
struct iommu_group { struct mutex mutex;struct iommu_domain *domain,*default_domain;void *owner;struct xarray pasid_array;unsigned owner_cnt;int refs; };
struct device { struct device_driver *driver;struct iommu_group *iommu_group;int refs;bool registered,locked; };
struct pci_bus { unsigned number,domain; };
struct pci_driver { struct device_driver driver;bool driver_managed_dma; };
struct pci_dev { struct device dev;struct pci_bus *bus;unsigned vendor,device,subsystem_vendor,subsystem_device,devfn;bool is_virtfn; };
/* ACTUAL_HEADER */
static const char *mode;
static unsigned uses,unuses,gets,puts_count,module_gets,module_puts,domain_reads,group_gets,group_puts;
static bool injecting=true;
static bool is(const char *name) { return injecting && !strcmp(mode,name); }
#define DEFINE_MUTEX(name) struct mutex name
static bool mutex_trylock(struct mutex *m)
{ if(is("lock-busy"))return false;REQUIRE(!m->held);m->held=true;return true; }
static void mutex_lock(struct mutex *m) { REQUIRE(!m->held);m->held=true; }
static void mutex_unlock(struct mutex *m) { REQUIRE(m->held);m->held=false; }
#define lockdep_assert_held(m) REQUIRE((m)->held)
#define WARN_ON(v) (v)
static bool xa_empty(struct xarray *x) { return !x->nonempty; }
static bool in_interrupt(void) { return is("atomic"); }
static bool irqs_disabled(void) { return is("irqs-disabled"); }
static void device_lock_assert(struct device *d) { REQUIRE(d && d->locked); }
static bool device_is_registered(struct device *d) { return d->registered; }
static bool of_machine_is_compatible(const char *name) { REQUIRE(!strcmp(name,"oneplus,instantnoodle"));return !is("wrong-board"); }
static unsigned pci_domain_nr(struct pci_bus *bus) { return bus->domain; }
static struct iommu_domain domain={IOMMU_DOMAIN_DMA},foreign={IOMMU_DOMAIN_DMA};
static struct iommu_group group={.domain=&domain,.default_domain=&domain,.owner_cnt=1,.refs=1};
static struct iommu_group other_group={.domain=&foreign,.default_domain=&foreign,.owner_cnt=1,.refs=1};
static struct module module;
static struct pci_driver driver={.driver.owner=&module},other_driver;
static struct pci_bus bus={.number=1,.domain=2};
static struct pci_dev endpoint={.dev={.driver=&driver.driver,.iommu_group=&group,.refs=1,.registered=true,.locked=true},
    .bus=&bus,.vendor=0x17cb,.device=0x0306,.subsystem_vendor=0x17cb,.subsystem_device=0x010c};
static struct device *get_device(struct device *d) { d->refs++;gets++;return d; }
static void put_device(struct device *d) { REQUIRE(d->refs>1);d->refs--;puts_count++; }
static bool try_module_get(struct module *m)
{ module_gets++;if(is("module-gone"))return false;if(m)m->refs++;return true; }
static void module_put(struct module *m) { module_puts++;if(m){REQUIRE(m->refs>0);m->refs--;} }
static struct iommu_group *iommu_group_get(struct device *d)
{ if(!d->iommu_group)return NULL;d->iommu_group->refs++;group_gets++;return d->iommu_group; }
static void iommu_group_put(struct iommu_group *g) { REQUIRE(g && g->refs>1);g->refs--;group_puts++; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d)
{
    domain_reads++;
    if(is("no-domain"))return NULL;
    if(is("ctor-domain-change") && domain_reads>1)return &foreign;
    return d->iommu_group?d->iommu_group->domain:NULL;
}
/* ACTUAL_IOMMU */
/* ACTUAL_PIN */
static void baseline(void)
{ REQUIRE(endpoint.dev.refs==1 && group.refs==1 && group.owner_cnt==1 && !module.refs && other_group.refs==1); }
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];u64 cookie=99;int ret=0;(void)other_driver;
#if !LIVE_BUILTIN
    REQUIRE(qcom_pcie_recovery_pin(&endpoint,&driver,&domain,&cookie)==-EOPNOTSUPP && !cookie);
    REQUIRE(qcom_pcie_recovery_pin_check(&endpoint,&domain,1)==-EOPNOTSUPP);
    REQUIRE(qcom_pcie_recovery_pin_publish(&endpoint,1)==-EOPNOTSUPP);
    REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,1)==-EOPNOTSUPP);baseline();
#else
    if(is("wrong-device"))endpoint.device=0;
    if(is("wrong-subsystem"))endpoint.subsystem_device=0;
    if(is("wrong-bdf"))endpoint.devfn=1;
    if(is("vf"))endpoint.is_virtfn=true;
    if(is("unregistered"))endpoint.dev.registered=false;
    if(is("wrong-driver"))endpoint.dev.driver=&other_driver.driver;
    if(is("managed-dma"))driver.driver_managed_dma=true;
    if(is("no-group"))endpoint.dev.iommu_group=NULL;
    if(is("domain-type"))domain.type=4;
    if(is("no-default-domain"))group.default_domain=NULL;
    if(is("non-default-domain"))group.default_domain=&foreign;
    if(is("foreign-owner"))group.owner=&module;
    if(is("pasid"))group.pasid_array.nonempty=true;
    if(is("cookie-wrap"))qcom_pcie_modem_sequence=U64_MAX;
    if(is("built-in-driver"))driver.driver.owner=NULL;
    ret=qcom_pcie_recovery_pin(is("null-endpoint")?NULL:&endpoint,is("null-owner")?NULL:&driver,
        is("null-domain")?NULL:&domain,is("null-output")?NULL:&cookie);
    bool good=is("abort")||is("publish")||is("repeat-get")||is("stale-cookie")||is("reuse")||
        is("bad-request")||is("wrong-domain-request")||is("domain-change")||is("group-change")||is("driver-change")||
        is("published-driver-change")||is("device-gone")||is("publish-domain-change")||is("built-in-driver")||
        is("abort-domain-change")||is("abort-group-change")||is("abort-driver-change");
    if(is("ctor-domain-change")) {
        REQUIRE(ret==-EXDEV && cookie==1 && qcom_pcie_modem_lifetime.invalidated);
        REQUIRE(group.owner_cnt==2 && group.refs==2 && endpoint.dev.refs==2 && module.refs==1);
        REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,cookie)<0);
        u64 repeated=77;REQUIRE(qcom_pcie_recovery_pin(&endpoint,&driver,&domain,&repeated)==-EALREADY && !repeated);
        REQUIRE(group.owner_cnt==2 && group.refs==2 && endpoint.dev.refs==2 && module.refs==1);
    } else if(!good) {
        REQUIRE(ret<0 && (is("null-output")||!cookie));baseline();
        REQUIRE(!qcom_pcie_modem_lifetime.device);
        if(is("module-gone")) {
            injecting=false;u64 next;REQUIRE(!qcom_pcie_recovery_pin(&endpoint,&driver,&domain,&next) && next==1);
            REQUIRE(!qcom_pcie_recovery_pin_abort(&endpoint,next));baseline();
        }
    } else {
        REQUIRE(!ret && cookie==1 && group.owner_cnt==2 && group.refs==2 && endpoint.dev.refs==2);
        REQUIRE(module.refs==(driver.driver.owner?1:0));
        if(is("domain-change")||is("publish-domain-change"))group.domain=&foreign;
        if(is("group-change")){other_group.domain=&domain;endpoint.dev.iommu_group=&other_group;}
        if(is("published-driver-change"))REQUIRE(!qcom_pcie_recovery_pin_publish(&endpoint,cookie));
        if(is("driver-change")||is("published-driver-change"))endpoint.dev.driver=&other_driver.driver;
        if(is("device-gone"))endpoint.dev.registered=false;
        bool invalid=is("domain-change")||is("publish-domain-change")||is("group-change")||is("driver-change")||is("published-driver-change")||is("device-gone");
        if(is("abort-domain-change")||is("abort-group-change")||is("abort-driver-change")) {
            if(is("abort-domain-change"))group.domain=&foreign;
            if(is("abort-group-change")){other_group.domain=&domain;endpoint.dev.iommu_group=&other_group;}
            if(is("abort-driver-change"))endpoint.dev.driver=&other_driver.driver;
            REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,cookie)<0 && qcom_pcie_modem_lifetime.invalidated);
            REQUIRE(group.owner_cnt==2 && group.refs==2 && endpoint.dev.refs==2 && module.refs==1 && other_group.owner_cnt==1 && other_group.refs==1);
        } else if(invalid) {
            ret=is("publish-domain-change")?qcom_pcie_recovery_pin_publish(&endpoint,cookie):qcom_pcie_recovery_pin_check(&endpoint,&domain,cookie);
            REQUIRE(ret<0 && qcom_pcie_modem_lifetime.invalidated);
            REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,cookie)<0);
            REQUIRE(group.owner_cnt==2 && group.refs==2 && endpoint.dev.refs==2 && module.refs==1 && other_group.owner_cnt==1 && other_group.refs==1);
        } else {
            REQUIRE(!qcom_pcie_recovery_pin_check(&endpoint,&domain,cookie));
            if(is("repeat-get")||is("publish")) {
                u64 other=44;REQUIRE(qcom_pcie_recovery_pin(&endpoint,&driver,&domain,&other)==-EALREADY && !other);
                REQUIRE(group.owner_cnt==2 && group.refs==2 && endpoint.dev.refs==2);
            }
            if(is("stale-cookie")) {
                REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,cookie+1)==-ESTALE);
                REQUIRE(qcom_pcie_recovery_pin_publish(&endpoint,cookie+1)==-ESTALE);
                REQUIRE(qcom_pcie_recovery_pin_check(&endpoint,&domain,cookie+1)==-ESTALE);
                REQUIRE(!qcom_pcie_recovery_pin_check(&endpoint,&domain,cookie));
            }
            if(is("bad-request")) {
                struct pci_dev copy=endpoint;
                REQUIRE(qcom_pcie_recovery_pin_check(&endpoint,NULL,cookie)==-EINVAL);
                REQUIRE(qcom_pcie_recovery_pin_publish(NULL,cookie)==-EINVAL);
                REQUIRE(qcom_pcie_recovery_pin_abort(NULL,cookie)==-EINVAL);
                REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,0)==-ESTALE);
                REQUIRE(qcom_pcie_recovery_pin_check(&copy,&domain,cookie)==-ESTALE);
                REQUIRE(!qcom_pcie_recovery_pin_check(&endpoint,&domain,cookie));
            }
            if(is("wrong-domain-request")) {
                REQUIRE(qcom_pcie_recovery_pin_check(&endpoint,&foreign,cookie)==-EXDEV);
                REQUIRE(!qcom_pcie_modem_lifetime.invalidated && !qcom_pcie_recovery_pin_check(&endpoint,&domain,cookie));
            }
            if(is("publish")) {
                REQUIRE(!qcom_pcie_recovery_pin_publish(&endpoint,cookie));
                REQUIRE(!qcom_pcie_recovery_pin_publish(&endpoint,cookie));
                REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,cookie)==-EPERM);
                REQUIRE(group.owner_cnt==2 && group.refs==2 && endpoint.dev.refs==2 && module.refs==1);
            } else {
                REQUIRE(!qcom_pcie_recovery_pin_abort(&endpoint,cookie));baseline();
                REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,cookie)==-ESTALE);
                if(is("reuse")) {
                    u64 next;REQUIRE(!qcom_pcie_recovery_pin(&endpoint,&driver,&domain,&next) && next==2);
                    REQUIRE(qcom_pcie_recovery_pin_abort(&endpoint,cookie)==-ESTALE);
                    REQUIRE(!qcom_pcie_recovery_pin_check(&endpoint,&domain,next));
                    REQUIRE(!qcom_pcie_recovery_pin_abort(&endpoint,next));baseline();
                }
            }
        }
    }
    REQUIRE(!qcom_pcie_modem_pin_lock.held && !group.mutex.held);
#endif
    (void)ret;(void)uses;(void)unuses;
    printf("PASS: lifetime pin %s\n",mode);return 0;
}
