/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stddef.h>
typedef uint32_t u32;
typedef uint16_t u16;
#define __iomem
#define __maybe_unused
#define __must_check
#define GFP_KERNEL 1
#define PCI_STD_NUM_BARS 6
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCI_IRQ_MSIX 8
#define PCI_IRQ_MSI 16
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
struct mhi_channel_config;
/* ACTUAL_RESOURCE_TYPES */
struct pci_dev { struct device dev; u16 command; };
/* ACTUAL_PCI_APIS */
#define to_pci_dev(p) ((struct pci_dev *)((char *)(p)-offsetof(struct pci_dev,dev)))
static struct pci_dev endpoint;
static struct mhi_controller c;
static struct mhi_pci_resources resources;
static struct mhi_recovery_runtime runtime;
static struct mhi_event_config events[3];
static const char *mode;
static bool enabled,region,mapped,vectors;
static int allocations,releases,pci_calls;
static char registers[4096];
static atomic_int cleanup_done;
static int cleanup_result;
static bool is(const char *name) { return !strcmp(mode,name); }
static void device_lock_assert(struct device *d) { REQUIRE(d==&endpoint.dev); }
const char *pci_name(const struct pci_dev *p) { REQUIRE(p==&endpoint);return "host-fixture"; }
int pci_enable_device(struct pci_dev *p)
{ REQUIRE(p==&endpoint&&!enabled);pci_calls++;if(is("enable-fails"))return -EIO;enabled=true;return 0; }
void pci_disable_device(struct pci_dev *p)
{ REQUIRE(p==&endpoint&&enabled&&!mapped&&!region&&!vectors);enabled=false;pci_calls++; }
void pci_clear_master(struct pci_dev *p)
{ REQUIRE(p==&endpoint&&enabled);pci_calls++;if(!is("master-stuck"))p->command&=~PCI_COMMAND_MASTER; }
static void pci_set_master(struct pci_dev *p) { (void)p;REQUIRE(false); }
int pci_read_config_word(const struct pci_dev *p,int offset,u16 *value)
{ REQUIRE(p==&endpoint&&enabled&&offset==PCI_COMMAND);pci_calls++;*value=p->command;return is("command-read-fails")?-EIO:0; }
int pci_request_region(struct pci_dev *p,int bar,const char *name)
{ REQUIRE(p==&endpoint&&enabled&&!region&&bar==0&&name);pci_calls++;if(is("region-fails"))return -EBUSY;region=true;return 0; }
void pci_release_region(struct pci_dev *p,int bar)
{ REQUIRE(p==&endpoint&&region&&!mapped&&!vectors&&bar==0);region=false;pci_calls++; }
void *pci_iomap(struct pci_dev *p,int bar,unsigned long max)
{ REQUIRE(p==&endpoint&&region&&!mapped&&bar==0&&!max);pci_calls++;if(is("map-fails"))return NULL;mapped=true;return registers; }
void pci_iounmap(struct pci_dev *p,void *ptr)
{ REQUIRE(p==&endpoint&&mapped&&!vectors&&ptr==registers);mapped=false;pci_calls++; }
static unsigned long pci_resource_len(struct pci_dev *p,int bar)
{ REQUIRE(p==&endpoint&&bar==0&&mapped);return sizeof(registers); }
static int dma_set_mask_and_coherent(struct device *d,u64 mask)
{ REQUIRE(d==&endpoint.dev&&mapped&&mask==UINT64_MAX);pci_calls++;return is("mask-fails")?-EIO:0; }
int pci_alloc_irq_vectors(struct pci_dev *p,unsigned min,unsigned max,unsigned flags)
{ REQUIRE(p==&endpoint&&mapped&&!vectors&&min==1&&max==4&&flags==(PCI_IRQ_MSI|PCI_IRQ_MSIX));pci_calls++;if(is("vectors-fail"))return -ENOSPC;vectors=true;return is("shared")?2:4; }
void pci_free_irq_vectors(struct pci_dev *p)
{ REQUIRE(p==&endpoint&&vectors);vectors=false;pci_calls++; }
int pci_irq_vector(struct pci_dev *p,unsigned vector)
{ REQUIRE(p==&endpoint&&vectors&&vector<(is("shared")?2U:4U));pci_calls++;return is("vector-lookup-fails")&&vector==1?-EIO:(int)vector+40; }
static void *kmemdup_array(const void *src,size_t count,size_t size,int flag)
{ REQUIRE(src==events&&count==3&&size==sizeof(*events)&&flag==GFP_KERNEL);if(is("clone-fails"))return NULL;void *p=malloc(count*size);REQUIRE(p);memcpy(p,src,count*size);allocations++;return p; }
static void *kcalloc(size_t count,size_t size,int flag)
{ REQUIRE(count==(is("shared")?1U:4U)&&size==sizeof(int)&&flag==GFP_KERNEL);if(is("array-fails"))return NULL;void *p=calloc(count,size);REQUIRE(p);allocations++;return p; }
static void resource_free(void *p) { if(p){releases++;free(p);} }
#define kfree(p) resource_free(p)
/* ACTUAL_FUNCTIONS */
static void *cleanup_thread(void *unused)
{ (void)unused;cleanup_result=mhi_pci_resources_release(&c,&resources);cleanup_done=1;return NULL; }
static void raw_dispose(void)
{ /* Host-only disposal after proving production refusal; no real PCI/DMA. */
    free(resources.irqs);free(resources.config.event_cfg);
}
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];c.cntrl_dev=&endpoint.dev;endpoint.command=PCI_COMMAND_MASTER;
    for(int i=0;i<3;i++)events[i].irq=i+1;
    struct mhi_controller_config config={.num_events=3,.event_cfg=events,.timeout_ms=17};
    if(is("invalid-config"))config.event_cfg=NULL;
    if(is("invalid-bounce"))config.use_bounce_buf=true;
    if(is("event-overflow"))config.num_events=INT_MAX;
    int ret=mhi_pci_resources_claim(&c,&resources,&config,is("invalid-bar")?PCI_STD_NUM_BARS:0,UINT64_MAX);
    bool failed=strstr(mode,"fail")||!strncmp(mode,"invalid-",8)||is("master-stuck")||is("event-overflow");
    if(failed){
        REQUIRE(ret<0&&!enabled&&!region&&!mapped&&!vectors&&allocations==releases);
        REQUIRE(!c.regs&&!c.irq&&!c.nr_irqs&&!resources.config.event_cfg);
        REQUIRE(!mhi_pci_resources_release(&c,&resources));return 0;
    }
    REQUIRE(!ret&&enabled&&region&&mapped&&vectors&&!(endpoint.command&PCI_COMMAND_MASTER));
    REQUIRE(c.regs==registers&&c.reg_len==sizeof(registers)&&c.irq==resources.irqs);
    REQUIRE(resources.config.event_cfg!=events&&resources.config.timeout_ms==17);
    for(int i=0;i<3;i++)REQUIRE(events[i].irq==(unsigned)i+1&&resources.config.event_cfg[i].irq==(is("shared")?0U:(unsigned)i+1));
    if(is("duplicate")){
        int calls=pci_calls,allocs=allocations;
        REQUIRE(mhi_pci_resources_claim(&c,&resources,&config,0,UINT64_MAX)==-EALREADY);
        REQUIRE(calls==pci_calls&&allocs==allocations);
    }
    if(is("foreign-endpoint")){
        struct pci_dev other={0};struct mhi_controller wrong=c;wrong.cntrl_dev=&other.dev;
        int calls=pci_calls;REQUIRE(mhi_pci_resources_release(&wrong,&resources)==-EXDEV);
        REQUIRE(pci_calls==calls&&!releases&&resources.endpoint==&endpoint&&mapped&&vectors);
    }
    if(is("published-refusal")||is("registered-refusal")){
        int calls=pci_calls;
        resources.published=is("published-refusal");
        if(is("registered-refusal")){
            c.recovery=&runtime;runtime.core_registered=true;
            REQUIRE(!init_srcu_struct(&runtime.operations));spin_lock_init(&runtime.lock);
        }
        REQUIRE(mhi_pci_resources_release(&c,&resources)==(resources.published?-EPERM:-EBUSY));
        REQUIRE(pci_calls==calls&&mapped&&vectors&&!releases&&!runtime.detached&&!runtime.blocked);
        if(c.recovery){cleanup_srcu_struct(&runtime.operations);REQUIRE(!pthread_mutex_destroy(&runtime.lock));}
        raw_dispose();return 0;
    }
    bool uses_runtime=strstr(mode,"refusal")||is("held-operation")||is("late-owner");
    if(uses_runtime){
        c.recovery=&runtime;REQUIRE(!init_srcu_struct(&runtime.operations));spin_lock_init(&runtime.lock);
        if(is("context-refusal"))c.mhi_ctxt=&endpoint;
        if(is("sfr-refusal"))c.sfr=&endpoint;
        if(is("fbc-refusal"))c.fbc_image=&endpoint;
        if(is("rddm-refusal"))c.rddm_image=&endpoint;
        if(is("bhi-refusal"))runtime.bhi.image=(struct image_info *)&endpoint;
        if(is("inflight-refusal"))runtime.bhi.inflight=true;
        if(is("held-operation")||is("late-owner")){
            int token=mhi_recovery_operation_get(&c);REQUIRE(token>0);pthread_t thread;
            REQUIRE(!pthread_create(&thread,NULL,cleanup_thread,NULL));
            for(int i=0;i<1000&&!READ_ONCE(runtime.detached);i++)usleep(1000);
            REQUIRE(READ_ONCE(runtime.detached));usleep(20000);
            REQUIRE(!cleanup_done&&enabled&&mapped&&vectors&&!releases);
            if(is("late-owner"))c.sfr=&endpoint;
            mhi_recovery_operation_put(&c,token);REQUIRE(!pthread_join(thread,NULL));ret=cleanup_result;
        }else ret=mhi_pci_resources_release(&c,&resources);
        REQUIRE(runtime.detached&&runtime.blocked&&!runtime.epoch.dma_fenced&&!runtime.retired_generation);
        REQUIRE(!runtime.operations.readers);cleanup_srcu_struct(&runtime.operations);
        REQUIRE(!pthread_mutex_destroy(&runtime.lock));
        if(!is("held-operation")){
            REQUIRE(ret==-EBUSY&&enabled&&region&&mapped&&vectors&&!releases);raw_dispose();return 0;
        }
    }else ret=mhi_pci_resources_release(&c,&resources);
    REQUIRE(!ret&&!enabled&&!region&&!mapped&&!vectors&&allocations==releases);
    REQUIRE(!c.regs&&!c.irq&&!c.nr_irqs&&!resources.config.event_cfg&&!resources.endpoint);
    if(!uses_runtime){int calls=pci_calls;REQUIRE(!mhi_pci_resources_release(&c,&resources));REQUIRE(pci_calls==calls);}
    return 0;
}
