/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr,"failed:%d:%s\n",__LINE__,#v); exit(86); } } while(0)
typedef uint64_t u64;
typedef int spinlock_t;
typedef int wait_queue_head_t;
typedef int pci_ers_result_t;
typedef int pci_channel_state_t;
struct mutex { int unused; };
struct srcu_struct { int unused; };
struct device { int unused; };
struct iommu_domain { int unused; };
struct mhi_controller;
struct mhi_device;
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
struct mhi_controller { struct device *cntrl_dev; struct mhi_recovery_runtime *recovery; bool embedded_sbl; };
struct mhi_pci_device { struct mhi_controller mhi_cntrl; bool retained_owned; unsigned long status; int health_check_timer; void *pci_state; };
struct pci_dev { struct device dev; void *data; bool is_virtfn; };
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define pci_get_drvdata(p) ((p)->data)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v)=(x))
#define PCI_ERS_RESULT_DISCONNECT 1
#define PCI_ERS_RESULT_RECOVERED 2
#define PCI_ERS_RESULT_NEED_RESET 3
#define pci_channel_io_perm_failure 5
#define MHI_PCI_DEV_STARTED 0
#define MHI_POST_RESET_DELAY_MS 1
#define HEALTH_CHECK_PERIOD 1
#define jiffies 1
#define dev_warn(...) do {} while(0)
#define dev_err(...) do {} while(0)
#define dev_info(...) do {} while(0)
static void *spin_owner;
#define spin_lock_irqsave(p,f) do { (f)=0; REQUIRE(!spin_owner); spin_owner=(p); } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(f); REQUIRE(spin_owner==(p)); spin_owner=NULL; } while(0)
static unsigned notifications,power_downs,unprepares,soc_resets,disables,enables,prepares,starts,polls,timers;
static bool prepared=true,powered=true;
static void notify(struct mhi_controller *c,u64 generation)
{ REQUIRE(c->recovery->context_generation==generation && !spin_owner); notifications++; }
/* Single-thread SRCU peer; runtime-lifetime.c covers concurrent closure. */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }
/* ACTUAL_OPERATION */
/* ACTUAL_REQUEST */
static void mhi_pci_poll_stop(struct mhi_pci_device *p) { REQUIRE(p); }
static bool test_and_clear_bit(int bit,unsigned long *p)
{ bool old=*p&(1UL<<bit); *p&=~(1UL<<bit); return old; }
static void set_bit(int bit,unsigned long *p) { *p|=1UL<<bit; }
static void mhi_power_down(struct mhi_controller *c,bool graceful)
{ REQUIRE(c && !graceful && prepared); powered=false; power_downs++; }
static void mhi_unprepare_after_power_down(struct mhi_controller *c)
{ REQUIRE(c && prepared && !powered); prepared=false; unprepares++; }
static void pci_disable_device(struct pci_dev *p) { REQUIRE(p); disables++; }
static int pci_enable_device(struct pci_dev *p) { REQUIRE(p); enables++; return 0; }
static void timer_delete(int *timer) { REQUIRE(timer); }
static void mhi_soc_reset(struct mhi_controller *c) { REQUIRE(c); soc_resets++; }
static void msleep(unsigned ms) { REQUIRE(ms==MHI_POST_RESET_DELAY_MS); }
static void pci_load_saved_state(struct pci_dev *p,void *state) { REQUIRE(p && !state); }
static void pci_restore_state(struct pci_dev *p) { REQUIRE(p); }
static bool mhi_pci_is_alive(struct mhi_controller *c) { REQUIRE(c); return true; }
static int mhi_prepare_for_power_up(struct mhi_controller *c)
{ REQUIRE(c); prepares++; prepared=true; return 0; }
static int mhi_async_power_up(struct mhi_controller *c)
{ REQUIRE(c && prepared); starts++; powered=true; return 0; }
static int mhi_sync_power_up(struct mhi_controller *c) { return mhi_async_power_up(c); }
static void mod_timer(int *timer,unsigned expiry) { REQUIRE(timer && expiry==jiffies+HEALTH_CHECK_PERIOD); timers++; }
static void mhi_pci_poll_start(struct mhi_pci_device *p) { REQUIRE(p); polls++; }
/* ACTUAL_CALLBACKS */
int main(int argc,char **argv)
{
    REQUIRE(argc==2);const char *mode=argv[1];
    struct mhi_recovery_runtime runtime={.context_generation=2,.request=notify};
    struct mhi_pci_device p={.mhi_cntrl={.recovery=&runtime,.embedded_sbl=true},.status=1};
    struct pci_dev pci={.data=&p};p.mhi_cntrl.cntrl_dev=&pci.dev;
    bool legacy=!strncmp(mode,"legacy-",7);
    if(legacy)p.mhi_cntrl.recovery=NULL;
    if(!strcmp(mode,"aer-owned"))p.retained_owned=true;
    if(!strcmp(mode,"retired-request"))runtime.retired_generation=2;
    int ret=0;
    if(strstr(mode,"aer") || !strcmp(mode,"retired-request")) {
        ret=mhi_pci_error_detected(&pci,!strcmp(mode,"aer-permanent")?pci_channel_io_perm_failure:0);
        if(!strcmp(mode,"repeat-aer"))REQUIRE(mhi_pci_error_detected(&pci,0)==ret);
    } else if(strstr(mode,"slot")) ret=mhi_pci_slot_reset(&pci);
    else if(strstr(mode,"prepare"))mhi_pci_reset_prepare(&pci);
    else mhi_pci_reset_done(&pci);
    if(legacy) {
        REQUIRE(!notifications);
        if(strstr(mode,"aer"))REQUIRE(ret==PCI_ERS_RESULT_NEED_RESET && power_downs==1 && unprepares==1 && disables==1);
        if(strstr(mode,"slot"))REQUIRE(ret==PCI_ERS_RESULT_RECOVERED && enables==1);
        if(strstr(mode,"prepare"))REQUIRE(soc_resets==1 && power_downs==1 && unprepares==1);
        if(strstr(mode,"done"))REQUIRE(prepares==1 && starts==1 && polls==1 && timers==1);
    } else {
        REQUIRE(!power_downs && !unprepares && !soc_resets && !disables && !enables && !prepares && !starts && !polls && !timers);
        if(!strcmp(mode,"retired-request"))REQUIRE(!notifications && !runtime.blocked);
        else REQUIRE(notifications==1 && runtime.blocked && runtime.requested);
        if(strstr(mode,"aer") || strstr(mode,"slot") || !strcmp(mode,"retired-request"))REQUIRE(ret==PCI_ERS_RESULT_DISCONNECT);
        REQUIRE(prepared && powered && p.status==1);
    }
    REQUIRE(!spin_owner);printf("PASS: PCI owner %s\n",mode);return 0;
}
