/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr,"failed:%d:%s\n",__LINE__,#v); exit(86); } } while(0)
typedef uint64_t u64;
typedef uint32_t u32;
typedef uintptr_t dma_addr_t;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct device { int unused; };
struct iommu_domain { int unused; };
struct mutex { int unused; };
struct srcu_struct { int readers; };
struct mhi_controller;
struct mhi_device { struct device dev; };
#define EXPORT_SYMBOL_GPL(name)
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
enum mhi_flags { MHI_EOT=1 };
struct mhi_ring_element { unsigned type,channel; };
struct mhi_buf_info { int unused; };
struct mhi_chan { bool configured; };
struct mhi_ring { void *rp,*base; size_t len; };
struct mhi_event { struct mhi_ring ring; unsigned er_index; };
struct mhi_event_ctxt { dma_addr_t rp; };
struct mhi_ctxt { struct mhi_event_ctxt *er_ctxt; };
struct mhi_controller {
    struct mhi_recovery_runtime *recovery;
    struct mhi_device *mhi_dev;
    struct mhi_ctxt *mhi_ctxt;
    struct mhi_chan *mhi_chan;
    unsigned max_chan;
    int pm_state,pm_lock;
};
static bool body_error,detach_inside;
static unsigned effects,recycled;
static int spin_depth;
static int srcu_read_lock(struct srcu_struct *s) { REQUIRE(s->readers>=0);s->readers++;return 0; }
static void srcu_read_unlock(struct srcu_struct *s,int token) { REQUIRE(!token && s->readers>0);s->readers--; }
#define spin_lock_irqsave(p,f) do { (void)(p);(f)=0;REQUIRE(!spin_depth);spin_depth++; } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(p);(void)(f);REQUIRE(spin_depth==1);spin_depth--; } while(0)
/* Actual owned bodies are byte-checked against the pre-guard checkpoint.
 * These typed peers isolate new admission/lifetime behavior; they are not
 * substitutes for physical DMA or tests of the unchanged packet decoder.
 */
static void operation_effect(struct mhi_controller *c)
{
    REQUIRE(!c->recovery || c->recovery->operations.readers>0);
    effects++;if(detach_inside)c->recovery->detached=true;
}
/* ACTUAL_OPERATIONS */
enum mhi_pkt_type { MHI_PKT_TYPE_TX_EVENT=1,MHI_PKT_TYPE_RSC_TX_EVENT=2 };
#define MHI_EVENT_ACCESS_INVALID(state) ((void)(state),false)
#define MHI_DB_ACCESS_VALID(c) ((void)(c),false)
#define unlikely(v) (v)
#define likely(v) (v)
#define WARN_ON(v) REQUIRE(!(v))
#define le64_to_cpu(v) (v)
#define MHI_TRE_GET_EV_TYPE(event) ((event)->type)
#define MHI_TRE_GET_EV_CHID(event) ((event)->channel)
#define dev_err(dev,...) ((void)(dev))
#define trace_mhi_data_event(c,event) do { (void)(c);(void)(event); } while(0)
#define read_lock_bh(p) ((void)(p))
#define read_unlock_bh(p) ((void)(p))
static bool is_valid_ring_ptr(struct mhi_ring *ring,dma_addr_t ptr)
{ return ptr>=(uintptr_t)ring->base && ptr<(uintptr_t)ring->base+ring->len; }
static void *mhi_to_virtual(struct mhi_ring *ring,dma_addr_t ptr) { REQUIRE(is_valid_ring_ptr(ring,ptr));return (void *)ptr; }
static bool mhi_fast_resume_pending(struct mhi_controller *c) { (void)c;return false; }
static void mhi_recycle_ev_ring_element(struct mhi_controller *c,struct mhi_ring *ring)
{ (void)c;ring->rp=(struct mhi_ring_element *)ring->rp+1;recycled++; }
static void mhi_ring_er_db(struct mhi_event *event) { (void)event;REQUIRE(false); }
/* ACTUAL_OWNERS */
int main(int argc,char **argv)
{
    REQUIRE(argc==3);const char *name=argv[1],*state=argv[2];
    struct mhi_recovery_runtime runtime={0};struct mhi_device root;
    struct mhi_controller c={.recovery=&runtime,.mhi_dev=&root};
    struct mhi_chan channel={.configured=true};struct mhi_ring_element element={0};struct mhi_buf_info info;
    bool closed=!strcmp(state,"detached");
    if(!strcmp(state,"legacy"))c.recovery=NULL;
    runtime.detached=closed;runtime.blocked=!strcmp(state,"blocked");
    body_error=!strcmp(state,"error");detach_inside=!strcmp(state,"detach-inside");
    int ret=0;bool void_result=false;
    if(!strncmp(name,"ring-",5)){
        struct mhi_ring_element events[2]={{.type=!strcmp(name,"ring-xfer")?MHI_PKT_TYPE_TX_EVENT:MHI_PKT_TYPE_RSC_TX_EVENT},{0}};
        struct mhi_event event={.ring={.rp=events,.base=events,.len=sizeof(events)}};
        struct mhi_event_ctxt er={.rp=(uintptr_t)(events+1)};struct mhi_ctxt ctxt={.er_ctxt=&er};
        c.mhi_ctxt=&ctxt;c.mhi_chan=&channel;c.max_chan=1;
        ret=mhi_process_data_event_ring(&c,&event,5);
        REQUIRE(ret==(closed?-ESHUTDOWN:body_error?-EIO:1));
        REQUIRE(recycled==(unsigned)(!closed&&!body_error));
        REQUIRE(event.ring.rp==(void *)(events+recycled));
    }else if(!strcmp(name,"mhi_gen_tre"))ret=mhi_gen_tre(&c,&channel,&info,MHI_EOT);
    else if(!strcmp(name,"parse_xfer_event"))ret=parse_xfer_event(&c,&element,&channel);
    else if(!strcmp(name,"parse_rsc_event"))ret=parse_rsc_event(&c,&element,&channel);
    else if(!strcmp(name,"mhi_reset_chan")){mhi_reset_chan(&c,&channel);void_result=true;}
    else if(!strcmp(name,"mhi_init_chan_ctxt"))ret=mhi_init_chan_ctxt(&c,&channel);
    else if(!strcmp(name,"mhi_deinit_chan_ctxt")){mhi_deinit_chan_ctxt(&c,&channel);void_result=true;}
    else REQUIRE(false);
    if(strncmp(name,"ring-",5) && !void_result)REQUIRE(ret==(closed?-ESHUTDOWN:body_error?-EIO:0));
    REQUIRE(effects==(unsigned)!closed && !runtime.operations.readers && !spin_depth);
    return 0;
}
