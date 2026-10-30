/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr,"failed:%d:%s\n",__LINE__,#v); exit(86); } } while (0)
typedef uint64_t u64;
typedef uint32_t u32;
typedef unsigned char u8;
typedef uintptr_t dma_addr_t;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct device { int unused; };
struct iommu_domain { int unused; };
struct mutex { bool held; };
struct srcu_struct { int readers; };
struct completion { int unused; };
struct mhi_controller;
struct mhi_device { struct device dev; };
#define EXPORT_SYMBOL_GPL(name)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v)=(x))
#define U32_MAX UINT32_MAX
#define __iomem
#define GFP_KERNEL 0
#define PCI_D3hot 3
#define BHIOFF 1
#define BHIEOFF 2
#define BHIE_RXVECADDR_LOW_OFFS 0
#define BHIE_RXVECSTATUS_OFFS 4
#define MHI_EV_CC_SUCCESS 0
#define MHI_CMD_SFR_CFG 7
#define min_t(t,a,b) ((t)(a)<(t)(b)?(t)(a):(t)(b))
#define dev_info(dev,...) ((void)(dev))
#define dev_warn(dev,...) ((void)(dev))
#define dev_err(dev,...) ((void)(dev))
#define container_of(ptr,type,member) ((type *)((char *)(ptr)-offsetof(type,member)))
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
/* ACTUAL_SFR_TYPE */
struct image_info { int unused; };
struct mhi_controller {
    struct mhi_recovery_runtime *recovery;
    struct device *cntrl_dev;
    struct mhi_device *mhi_dev;
    struct mutex pm_mutex;
    struct mhi_sfr *sfr;
    bool sfr_support,diagnostic_probe_hold,fbc_download;
    size_t rddm_size,seg_len,reg_len;
    void *mhi_ctxt,*regs,*bhi,*bhie;
    struct image_info *fbc_image,*rddm_image;
    unsigned timeout_ms;
};
struct mhi_pci_device {
    struct mhi_controller mhi_cntrl;
    bool retained_owned;
    int retained_mmio_lock;
};
static struct mhi_pci_device owner;
static struct mhi_controller *active=&owner.mhi_cntrl;
static const char *mode;
static bool retained_diagnostic;
static unsigned context_allocs,context_frees,dma_allocs,dma_frees,reads,writes;
static int spin_depth,raw_depth;
static bool is(const char *s) { return !strcmp(mode,s); }
static int srcu_read_lock(struct srcu_struct *s) { REQUIRE(s->readers>=0);s->readers++;return 0; }
static void srcu_read_unlock(struct srcu_struct *s,int token) { REQUIRE(!token && s->readers>0);s->readers--; }
#define spin_lock_irqsave(p,f) do { (void)(p);(f)=0;REQUIRE(!spin_depth);spin_depth++; } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(p);(void)(f);REQUIRE(spin_depth==1);spin_depth--; } while(0)
static void operation_live(void) { REQUIRE(!active->recovery || active->recovery->operations.readers>0); }
static void raw_enter(void)
{
    REQUIRE(!raw_depth && !spin_depth);raw_depth++;
    if(is("close-in-mmio"))active->recovery->detached=true;
}
#define raw_spin_lock_irqsave(p,f) do { (void)(p);(f)=0;raw_enter(); } while(0)
#define raw_spin_unlock_irqrestore(p,f) do { (void)(p);(void)(f);REQUIRE(raw_depth==1);raw_depth--; } while(0)
static void mutex_lock(struct mutex *m) { REQUIRE(!m->held);m->held=true; }
static void mutex_unlock(struct mutex *m) { REQUIRE(m->held);m->held=false; }
static u32 readl(void *addr) { operation_live();REQUIRE(addr);reads++;return 42; }
static void writel(u32 value,void *addr) { operation_live();REQUIRE(addr && value==17);writes++; }
static void *kzalloc(size_t size,int flags) { REQUIRE(flags==GFP_KERNEL);return calloc(1,size); }
#define kfree(p) free(p)
static void *dma_alloc_coherent(struct device *dev,size_t size,dma_addr_t *dma,int flags)
{
    operation_live();REQUIRE(dev==active->cntrl_dev && flags==GFP_KERNEL && size==MHI_SFR_LEN);
    if(is("sfr-allocation-fails"))return NULL;
    void *p=calloc(1,size);REQUIRE(p);*dma=(dma_addr_t)p;dma_allocs++;return p;
}
static void dma_free_coherent(struct device *dev,size_t size,void *ptr,dma_addr_t dma)
{
    operation_live();REQUIRE(dev==active->cntrl_dev && size==MHI_SFR_LEN && ptr && dma==(dma_addr_t)ptr);
    dma_frees++;free(ptr);
}
static void init_completion(struct completion *c) { c->unused=0; }
static int mhi_send_cmd(struct mhi_controller *c,void *channel,int command)
{ REQUIRE(c==active && !channel && command==MHI_CMD_SFR_CFG);return 0; }
static int wait_for_completion_timeout(struct completion *c,unsigned timeout) { REQUIRE(c && timeout);return 1; }
static unsigned msecs_to_jiffies(unsigned ms) { return ms; }
static void *memchr_inv(const void *ptr,int ch,size_t size)
{ const u8 *p=ptr;for(size_t i=0;i<size;i++)if(p[i]!=(u8)ch)return (void *)(p+i);return NULL; }
/* ACTUAL_SFR */
/* ACTUAL_OPERATIONS */
/* The unchanged context allocator is a typed peer. Primary SFR DMA bodies
 * above execute inside the real preparation/destruction transaction below.
 */
static int mhi_init_dev_ctxt(struct mhi_controller *c)
{
    operation_live();REQUIRE(c==active && c->pm_mutex.held && !c->mhi_ctxt);
    if(is("ctx-allocation-fails"))return -ENOMEM;
    c->mhi_ctxt=calloc(1,8);REQUIRE(c->mhi_ctxt);context_allocs++;return 0;
}
static void mhi_deinit_dev_ctxt(struct mhi_controller *c)
{
    operation_live();mhi_sfr_free(c);REQUIRE(c->mhi_ctxt);free(c->mhi_ctxt);
    c->mhi_ctxt=NULL;context_frees++;
}
static int mhi_read_reg(struct mhi_controller *c,void *base,u32 offset,u32 *out)
{
    operation_live();REQUIRE(c==active && base==c->regs && c->pm_mutex.held && offset==BHIOFF);
    if(is("detach-on-read")){c->recovery->detached=true;return -ESHUTDOWN;}
    if(is("read-error"))return -EIO;
    *out=is("bad-offset")?0x100:0x40;return 0;
}
static void memset_io(void *dst,int value,size_t size) { (void)dst;(void)value;(void)size;REQUIRE(false); }
static int mhi_alloc_bhie_table(struct mhi_controller *c,struct image_info **image,size_t size)
{ (void)c;(void)image;(void)size;REQUIRE(false);return -EIO; }
static int mhi_rddm_prepare(struct mhi_controller *c,struct image_info *image)
{ (void)c;(void)image;REQUIRE(false);return -EIO; }
static void mhi_free_bhie_table(struct mhi_controller *c,struct image_info *image)
{ (void)c;(void)image;REQUIRE(false); }
/* ACTUAL_PREPARE */
/* ACTUAL_DESTROY */
/* ACTUAL_MMIO */
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];
    struct mhi_recovery_runtime runtime={0};struct device endpoint;struct mhi_device root;
    char registers[0x100];
    active->recovery=&runtime;active->cntrl_dev=&endpoint;active->mhi_dev=&root;
    active->regs=registers;active->reg_len=sizeof(registers);active->sfr_support=true;
    bool legacy=!strncmp(mode,"legacy-",7);if(legacy)active->recovery=NULL;
    bool mmio=strstr(mode,"read")||strstr(mode,"write")||is("close-in-mmio");
    if(is("read-error")||is("detach-on-read"))mmio=false;
    if(mmio){
        bool write=strstr(mode,"write");u32 value=0;
        if(strstr(mode,"detached"))runtime.detached=true;
        if(strstr(mode,"blocked"))runtime.blocked=true;
        if(strstr(mode,"owned"))owner.retained_owned=true;
        int ret=0;
        if(write)mhi_pci_write_reg(active,registers,17);
        else ret=mhi_pci_read_reg(active,registers,&value);
        bool refused=runtime.detached||runtime.blocked||owner.retained_owned;
        if(is("close-in-mmio"))refused=false; /* Already-admitted access still owns its lease. */
        REQUIRE(reads==(unsigned)(!write&&!refused) && writes==(unsigned)(write&&!refused));
        if(!write)REQUIRE(ret==(refused?-ESHUTDOWN:0) && value==(refused?U32_MAX:42));
    }else if(is("empty-destroy") || !strncmp(mode,"orphan-",7)){
        active->bhi=active->bhie=registers+0x40;
        struct mhi_sfr *orphan_sfr=NULL;
        if(is("orphan-sfr-destroy")){
            orphan_sfr=calloc(1,sizeof(*orphan_sfr));REQUIRE(orphan_sfr);
            orphan_sfr->buf=calloc(1,MHI_SFR_LEN);REQUIRE(orphan_sfr->buf);
            orphan_sfr->dma=(dma_addr_t)orphan_sfr->buf;active->sfr=orphan_sfr;
        }
        if(is("orphan-fbc-destroy"))active->fbc_image=(struct image_info *)&endpoint;
        if(is("orphan-rddm-destroy"))active->rddm_image=(struct image_info *)&endpoint;
        if(is("orphan-bhi-destroy"))runtime.bhi.image=(struct image_info *)&endpoint;
        if(is("orphan-inflight-destroy"))runtime.bhi.inflight=true;
        int ret=__mhi_unprepare_after_power_down(active);
        REQUIRE(!context_frees && !dma_frees);
        if(is("empty-destroy"))REQUIRE(!ret && !active->bhi && !active->bhie);
        else{
            REQUIRE(ret==-EUCLEAN && active->bhi==registers+0x40 && active->bhie==registers+0x40);
            if(orphan_sfr){REQUIRE(active->sfr==orphan_sfr);free(orphan_sfr->buf);free(orphan_sfr);}
            if(is("orphan-fbc-destroy"))REQUIRE(active->fbc_image==(struct image_info *)&endpoint);
            if(is("orphan-rddm-destroy"))REQUIRE(active->rddm_image==(struct image_info *)&endpoint);
            if(is("orphan-bhi-destroy"))REQUIRE(runtime.bhi.image==(struct image_info *)&endpoint);
            if(is("orphan-inflight-destroy"))REQUIRE(runtime.bhi.inflight);
        }
    }else{
        if(is("detached-prepare"))runtime.detached=true;
        if(is("blocked-prepare"))runtime.blocked=true;
        if(is("diagnostic"))active->diagnostic_probe_hold=true;
        if(is("unsupported-fbc"))active->fbc_download=true;
        if(is("unsupported-rddm"))active->rddm_size=32;
        if(is("unsupported-seg"))active->seg_len=32;
        if(is("existing-context"))active->mhi_ctxt=&endpoint;
        int ret=mhi_prepare_for_power_up(active);
        bool early=is("detached-prepare")||is("blocked-prepare")||is("diagnostic")||is("existing-context")||!strncmp(mode,"unsupported-",12);
        bool failure=is("ctx-allocation-fails")||is("read-error")||is("bad-offset")||is("detach-on-read");
        REQUIRE(!active->pm_mutex.held && !runtime.operations.readers);
        if(early){REQUIRE(ret<0 && !context_allocs && !dma_allocs && !context_frees && !dma_frees);}
        else if(failure){REQUIRE(ret<0 && !active->mhi_ctxt && !active->sfr && context_allocs==context_frees && dma_allocs==dma_frees);}
        else{
            REQUIRE(!ret && active->mhi_ctxt && context_allocs==1 && !context_frees && active->bhi==registers+0x40);
            REQUIRE(dma_allocs==(unsigned)!is("sfr-allocation-fails"));
            if(is("detached-destroy")){
                runtime.detached=true;void *ctx=active->mhi_ctxt;struct mhi_sfr *sfr=active->sfr;void *bhi=active->bhi;
                REQUIRE(__mhi_unprepare_after_power_down(active)==-ESHUTDOWN && active->mhi_ctxt==ctx && active->sfr==sfr && active->bhi==bhi);
                REQUIRE(!dma_frees && !context_frees);
                /* Host-fixture disposal, never a production reopen or retirement. */
                free(sfr->buf);free(sfr);free(ctx);
            }else{
                REQUIRE(!__mhi_unprepare_after_power_down(active));
                REQUIRE(context_frees==1 && dma_frees==dma_allocs && !active->mhi_ctxt && !active->sfr && !active->bhi);
            }
        }
    }
    REQUIRE(!runtime.operations.readers && !spin_depth && !raw_depth && !active->pm_mutex.held);
    return 0;
}
