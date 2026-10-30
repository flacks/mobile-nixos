/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/types.h>
#define REQUIRE(v) do { if(!(v)){fprintf(stderr,"failed:%d:%s\n",__LINE__,#v);exit(86);} }while(0)
typedef uint64_t u64;typedef uint32_t u32;typedef int spinlock_t;typedef int wait_queue_head_t;
struct mutex { int unused; };struct srcu_struct { int unused; };
struct device { int unused; };struct iommu_domain { int unused; };struct device_attribute { int unused; };
struct mhi_controller;struct mhi_device;
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
struct mhi_device { struct device dev;struct mhi_controller *mhi_cntrl; };
struct mhi_controller {
    struct mhi_recovery_runtime *recovery;struct device *cntrl_dev;struct mhi_device *mhi_dev;
    void *regs;int ee,state_event;unsigned timeout_ms;
    void (*reset)(struct mhi_controller *);void (*write_reg)(struct mhi_controller *,void *,u32);
    int (*runtime_get)(struct mhi_controller *);void (*runtime_put)(struct mhi_controller *);
    int (*edl_trigger)(struct mhi_controller *);
};
struct mhi_pci_device { struct mhi_controller mhi_cntrl;bool retained_owned; };
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define to_mhi_device(p) container_of(p,struct mhi_device,dev)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v)=(x))
#define __iomem
#define dev_err(dev,...) do { (void)(dev);if(false)fprintf(stderr,__VA_ARGS__); }while(0)
#define dev_dbg(dev,...) do { (void)(dev);if(false)fprintf(stderr,__VA_ARGS__); }while(0)
#define MHI_SOC_RESET_REQ_OFFSET 0xB0
#define MHI_SOC_RESET_REQ 1
#define MHI_EDL_DB 127
#define MHI_EDL_COOKIE 0x12345678UL
#define upper_32_bits(v) ((u32)((u64)(v)>>32))
#define lower_32_bits(v) ((u32)(v))
#define MHI_EE_RDDM 3
#define MHI_STATE_SYS_ERR 4
#define msecs_to_jiffies(v) (v)
#define wait_event_timeout(w,condition,timeout) ((void)(w),(void)(timeout),(condition)?1:0)
static void *spin_owner;static unsigned notices,mmio,resets,wakes,pm_gets,pm_puts,gets,puts_count;
#define spin_lock_irqsave(p,f) do { (f)=0;REQUIRE(!spin_owner);spin_owner=(p); }while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(f);REQUIRE(spin_owner==(p));spin_owner=NULL; }while(0)
static void notify(struct mhi_controller *c,u64 generation)
{ REQUIRE(c->recovery && c->recovery->context_generation==generation);notices++; }
/* Single-thread SRCU peer; runtime-lifetime.c covers concurrent closure. */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }
/* ACTUAL_OPERATION */
/* ACTUAL_REQUEST */
static void mhi_write_reg(struct mhi_controller *c,void *base,u32 offset,u32 value)
{ REQUIRE(c && base==c->regs && offset==MHI_SOC_RESET_REQ_OFFSET && value==MHI_SOC_RESET_REQ);resets++; }
static void edl_write(struct mhi_controller *c,void *addr,u32 value)
{ REQUIRE(c && addr);(void)value;mmio++; }
static int mhi_device_get_sync(struct mhi_device *d) { REQUIRE(d);gets++;return 0; }
static void mhi_device_put(struct mhi_device *d) { REQUIRE(d);puts_count++; }
static int runtime_get(struct mhi_controller *c) { REQUIRE(c);pm_gets++;return 0; }
static void runtime_put(struct mhi_controller *c) { REQUIRE(c);pm_puts++; }
static void pm_wakeup_event(struct device *d,unsigned duration) { REQUIRE(d && !duration);wakes++; }
static int mhi_get_channel_doorbell_offset(struct mhi_controller *c,u32 *value)
{ REQUIRE(c);*value=16;return 0; }
static int kstrtoul(const char *buf,unsigned base,unsigned long *value)
{ *value=strtoul(buf,NULL,(int)base);return 0; }
static void mhi_set_mhi_state(struct mhi_controller *c,int state)
{ REQUIRE(state==MHI_STATE_SYS_ERR);resets++;c->ee=MHI_EE_RDDM; }
static int custom_edl(struct mhi_controller *c) { REQUIRE(c);resets++;return 0; }
/* ACTUAL_GUARDS */
int main(int argc,char **argv)
{
    REQUIRE(argc==2);const char *mode=argv[1];
    char regs[2048];struct device parent;
    struct mhi_recovery_runtime runtime={.context_generation=1,.request=notify};
    struct mhi_pci_device p={.mhi_cntrl={.recovery=&runtime,.cntrl_dev=&parent,.regs=regs,
        .write_reg=edl_write,.runtime_get=runtime_get,.runtime_put=runtime_put,
        .edl_trigger=mhi_pci_generic_edl_trigger,.timeout_ms=10}};
    struct mhi_device md={.mhi_cntrl=&p.mhi_cntrl};p.mhi_cntrl.mhi_dev=&md;
    bool legacy=!strncmp(mode,"legacy-",7)||!strcmp(mode,"held-edl");if(legacy)p.mhi_cntrl.recovery=NULL;
    if(!strcmp(mode,"held-edl"))p.retained_owned=true;
    if(!strcmp(mode,"edl-frontend-custom"))p.mhi_cntrl.edl_trigger=custom_edl;
    if(!strcmp(mode,"rddm-no-device"))p.mhi_cntrl.mhi_dev=NULL;
    int ret;
    if(!strcmp(mode,"soc-owner-request")) { mhi_soc_reset(&p.mhi_cntrl);ret=0; }
    else if(strstr(mode,"rddm"))ret=mhi_force_rddm_mode(&p.mhi_cntrl);
    else if(strstr(mode,"edl-frontend")||!strcmp(mode,"legacy-zero-edl"))ret=(int)trigger_edl_store(&md.dev,NULL,!strcmp(mode,"legacy-zero-edl")?"0":"1",1);
    else if(strstr(mode,"edl"))ret=mhi_pci_generic_edl_trigger(&p.mhi_cntrl);
    else ret=(int)soc_reset_store(&md.dev,NULL,"1",1);
    if(!strcmp(mode,"soc-owner-request"))REQUIRE(!ret && notices==1 && runtime.blocked && !mmio && !resets);
    else if(!legacy)REQUIRE(ret==-EOPNOTSUPP && !notices && !runtime.blocked && !resets && !mmio && !pm_gets && !gets);
    else if(!strcmp(mode,"held-edl")||!strcmp(mode,"legacy-zero-edl"))REQUIRE(ret<0 && !resets && !mmio && !pm_gets && !gets);
    else {
        REQUIRE(ret>=0 && !notices && resets==1);
        if(strstr(mode,"edl"))REQUIRE(mmio==2 && pm_gets==1 && pm_puts==1 && gets==1 && puts_count==1 && wakes==1);
        else REQUIRE(!mmio && !pm_gets && !gets);
    }
    REQUIRE(!spin_owner);printf("PASS: reset frontend %s\n",mode);return 0;
}
