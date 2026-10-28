/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>
typedef uint32_t u32;
typedef uint16_t u16;
#define __iomem
#define READ_ONCE(x) (x)
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCI_COMMAND_MEMORY 2
#define PCI_BASE_ADDRESS_0 16
#define MHI_PCI_DEV_STARTED 0
#define MHI_PCI_DEV_SUSPENDED 1
#define MHI_PM_DISABLE 0
#define U32_MAX UINT32_MAX
#define MHIREGLEN 0x00
#define BHIOFF 0x28
#define MHICTRL 0x38
#define MHISTATUS 0x48
#define BHI_EXECENV 0x28
#define MHICTRL_RESET_MASK 2
#define MHICTRL_MHISTATE_MASK 0xff00
#define MHISTATUS_READY_MASK 1
#define MHISTATUS_SYSERR_MASK 4
#define MHISTATUS_MHISTATE_MASK 0xff00
#define MHI_STATE_READY 1
#define MHI_EE_PBL 0
#define MHI_EE_SBL 1
struct device { int children; };
struct pci_dev { bool is_busmaster; u32 saved_config_space[16]; struct device dev; };
struct mhi_device { struct device dev; };
struct mhi_controller {
 void *mhi_ctxt, *bhi, *bhie, *fbc_image, *rddm_image;
 void *regs; size_t reg_len;
 unsigned pm_state;
 int dev_wake, pending_pkts;
 struct mhi_device *mhi_dev;
 struct device *cntrl_dev;
};
struct mhi_pci_device {
 struct mhi_controller mhi_cntrl;
 struct { bool active; } fast_state;
 unsigned long status;
 void *pci_state;
 bool retained_reset_seen, retained_ready_seen;
};
static struct pci_dev pci;
static u32 regs[1024];
static bool reset_written, reset_timeout, ready_timeout, ignored_reset, bad_control;
static bool master_written, restore_error, bad_command, bar_error;
static unsigned reads, writes, ctrl_reads, status_reads, sleeps;
static bool bad_reset_poll, bad_status, system_error, wrong_ready_state, no_ready_flag;
static unsigned reset_delay, ready_delay;
static char io_trace[16384];
static size_t io_length;
#ifndef EXPECT_EPOCH_TRACE
#define EXPECT_EPOCH_TRACE 1
#endif
static void trace(char operation, unsigned offset, u32 value)
{
 int used=snprintf(io_trace+io_length,sizeof(io_trace)-io_length,"%c%x:%08x;",operation,offset,value);
 assert(used>0&&(size_t)used<sizeof(io_trace)-io_length);io_length+=(size_t)used;
}
static unsigned epoch_logs;
static char epoch_message[512];
static void __attribute__((format(printf, 2, 3)))
dev_info(struct device *dev, const char *format, ...)
{
 va_list args;
 va_start(args, format);
 assert(vsnprintf(epoch_message, sizeof(epoch_message), format, args) < (int)sizeof(epoch_message));
 va_end(args);
 epoch_logs++;
}
static int test_bit(unsigned b,const unsigned long *s) {return !!(*s&(1UL<<b));}
static int atomic_read(int *p) {return *p;}
static struct pci_dev *to_pci_dev(struct device *dev) {return &pci;}
static int device_for_each_child(struct device *dev,void *data,int (*fn)(struct device*,void*))
{ struct device child={0};return dev->children?fn(&child,data):0; }
static int pci_load_saved_state(struct pci_dev *p,void *s)
{ if(restore_error)return -EINVAL;p->saved_config_space[1]=6;return 0; }
static void pci_restore_state(struct pci_dev *p)
{ master_written=!!(p->saved_config_space[1]&4);assert(!master_written); }
static int pci_read_config_word(struct pci_dev *p,int where,u16 *out)
{*out=bad_command?6:2;return 0;}
static int pci_read_config_dword(struct pci_dev *p,int where,u32 *out)
{*out=p->saved_config_space[where/4]+(bar_error?1:0);return 0;}
static u32 readl(void *addr)
{
 size_t off=(unsigned char*)addr-(unsigned char*)regs;
 u32 value;
 assert(off<sizeof(regs)&&!(off&3));reads++;
 if(off==MHICTRL&&reset_written) {
  ctrl_reads++;
  if(bad_control||(bad_reset_poll&&ctrl_reads>1))value=U32_MAX;
  else if(ignored_reset)value=0;
  else value=ctrl_reads<=1+reset_delay||reset_timeout?MHICTRL_RESET_MASK:0;
 } else if(off==MHISTATUS&&reset_written) {
  status_reads++;
  if(bad_status)value=U32_MAX;
  else if(system_error)value=MHISTATUS_SYSERR_MASK;
  else if(wrong_ready_state)value=MHISTATUS_READY_MASK|(2<<8);
  else if(no_ready_flag)value=MHI_STATE_READY<<8;
  else value=ready_timeout||status_reads<=ready_delay?0:(MHISTATUS_READY_MASK|(MHI_STATE_READY<<8));
 } else value=regs[off/4];
 trace('r',(unsigned)off,value);return value;
}
static void writel(u32 val,void *addr)
{
 size_t off=(unsigned char*)addr-(unsigned char*)regs;
 assert(off==MHICTRL);assert(val&MHICTRL_RESET_MASK);
 reset_written=true;writes++;trace('w',(unsigned)off,val);
}
static void usleep_range(unsigned a,unsigned b)
{
 assert(a==10000&&b==12000);sleeps++;trace('s',a,b);
}
/* MHI CODE */
int main(int argc,char **argv)
{
 struct mhi_device mdev={0};
 struct mhi_pci_device p={.mhi_cntrl={.mhi_dev=&mdev,.regs=regs,.reg_len=sizeof(regs)}};
 const char *c;int ret;
 assert(argc==2);c=argv[1];
 regs[MHIREGLEN/4]=0x100;regs[BHIOFF/4]=0x400;regs[(0x400+BHI_EXECENV)/4]=MHI_EE_SBL;
 if(!strncmp(c,"offline-",8)) {
  if(!strcmp(c,"offline-started"))p.status=1;
  if(!strcmp(c,"offline-suspended"))p.status=2;
  if(!strcmp(c,"offline-context"))p.mhi_cntrl.mhi_ctxt=&p;
  if(!strcmp(c,"offline-bhi"))p.mhi_cntrl.bhi=&p;
  if(!strcmp(c,"offline-bhie"))p.mhi_cntrl.bhie=&p;
  if(!strcmp(c,"offline-fbc"))p.mhi_cntrl.fbc_image=&p;
  if(!strcmp(c,"offline-rddm"))p.mhi_cntrl.rddm_image=&p;
  if(!strcmp(c,"offline-fast"))p.fast_state.active=true;
  if(!strcmp(c,"offline-pm"))p.mhi_cntrl.pm_state=1;
  if(!strcmp(c,"offline-wake"))p.mhi_cntrl.dev_wake=1;
  if(!strcmp(c,"offline-packets"))p.mhi_cntrl.pending_pkts=1;
  if(!strcmp(c,"offline-child"))mdev.dev.children=1;
  assert(mhi_pci_retained_offline(&p)==!strcmp(c,"offline-clean"));
  assert(!reads&&!writes);goto out;
 }
 if(!strncmp(c,"restore-",8)) {
  p.pci_state=&p;
  restore_error=!strcmp(c,"restore-load");bad_command=!strcmp(c,"restore-master");bar_error=!strcmp(c,"restore-bar");
  ret=mhi_pci_retained_restore(&p);
  assert((ret==0)==!strcmp(c,"restore-ok"));assert(!master_written);
  if(!restore_error)assert(!(pci.saved_config_space[1]&4));
  goto out;
 }
 if(!strcmp(c,"epoch-length"))p.mhi_cntrl.reg_len=MHISTATUS;
 if(!strcmp(c,"epoch-register-length"))regs[0]=U32_MAX;
 if(!strcmp(c,"epoch-offset"))regs[BHIOFF/4]=U32_MAX;
 if(!strcmp(c,"epoch-unaligned"))regs[BHIOFF/4]=0x401;
 if(!strcmp(c,"epoch-old-amss"))regs[(0x400+BHI_EXECENV)/4]=2;
 if(!strcmp(c,"epoch-reset-timeout"))reset_timeout=true;
 if(!strcmp(c,"epoch-ready-timeout"))ready_timeout=true;
 if(!strcmp(c,"epoch-ignored"))ignored_reset=true;
 if(!strcmp(c,"epoch-control"))bad_control=true;
 if(!strcmp(c,"epoch-pre-control"))regs[MHICTRL/4]=U32_MAX;
 if(!strcmp(c,"epoch-pre-reset"))regs[MHICTRL/4]=MHICTRL_RESET_MASK;
 if(!strcmp(c,"epoch-reset-read"))bad_reset_poll=true;
 if(!strcmp(c,"epoch-status-read"))bad_status=true;
 if(!strcmp(c,"epoch-syserr"))system_error=true;
 if(!strcmp(c,"epoch-wrong-state"))wrong_ready_state=true;
 if(!strcmp(c,"epoch-no-ready-flag"))no_ready_flag=true;
 if(!strcmp(c,"epoch-last-polls")){reset_delay=199;ready_delay=199;}
 if(!strcmp(c,"epoch-pbl"))regs[(0x400+BHI_EXECENV)/4]=MHI_EE_PBL;
 ret=mhi_pci_retained_epoch(&p);
 assert((ret==0)==(!strcmp(c,"epoch-ok")||!strcmp(c,"epoch-last-polls")||!strcmp(c,"epoch-pbl")));
 if(!ret)assert(p.retained_reset_seen&&p.retained_ready_seen&&writes==1);
 if(!strcmp(c,"epoch-ignored"))assert(!p.retained_reset_seen);
 if(strstr(c,"length")||strstr(c,"offset")||strstr(c,"unaligned")||strstr(c,"amss"))assert(!writes);
 if(!strcmp(c,"epoch-reset-timeout"))assert(ret==-ETIMEDOUT&&reads==205&&writes==1&&sleeps==200);
 if(!strcmp(c,"epoch-ready-timeout"))assert(ret==-ETIMEDOUT&&reads==206&&writes==1&&sleeps==200);
 if(!strcmp(c,"epoch-last-polls"))assert(reads==405&&writes==1&&sleeps==398);
 if(EXPECT_EPOCH_TRACE) {
  char stage[32]; const char *expected="complete"; int result;
  unsigned reset_polls,ready_polls,ctrl,status,ee;
  if(epoch_logs!=1) {
   fprintf(stderr,"FAIL: %s lacks one completed epoch record (logs=%u)\n",c,epoch_logs);
   return 1;
  }
  assert(sscanf(epoch_message,"[retained-epoch] stage=%31s result=%d reset_polls=%u ready_polls=%u ctrl=%x status=%x ee=%x",
         stage,&result,&reset_polls,&ready_polls,&ctrl,&status,&ee)==7);
  if(strstr(c,"length"))expected="reg-length";
  else if(strstr(c,"offset")||strstr(c,"unaligned"))expected="bhi-offset";
  else if(strstr(c,"amss"))expected="exec-env";
  else if(strstr(c,"pre-"))expected="reset-state";
  else if(!strcmp(c,"epoch-control")||!strcmp(c,"epoch-ignored"))expected="reset-ack";
  else if(!strcmp(c,"epoch-reset-timeout")||!strcmp(c,"epoch-reset-read"))expected="reset-clear";
  else if(ret)expected="ready";
  assert(!strcmp(stage,expected)&&result==ret);
  assert(reset_polls==ctrl_reads-(reset_written?1:0));
  assert(ready_polls==status_reads);
  if(!strcmp(c,"epoch-reset-timeout"))assert(ctrl==MHICTRL_RESET_MASK&&status==U32_MAX&&ee==MHI_EE_SBL);
  if(!strcmp(c,"epoch-ready-timeout"))assert(ctrl==0&&status==0&&ee==MHI_EE_SBL);
  if(!reset_written&&reads<4)assert(ctrl==U32_MAX);
  if(!status_reads)assert(status==U32_MAX);
  if(!strcmp(c,"epoch-reset-read"))assert(ctrl==U32_MAX&&ret==-EIO);
  if(!strcmp(c,"epoch-status-read"))assert(status==U32_MAX&&ret==-EIO);
  if(!strcmp(c,"epoch-syserr"))assert(status==MHISTATUS_SYSERR_MASK&&ret==-EIO);
  if(!strcmp(c,"epoch-ok"))assert(ctrl==0&&status==0x101&&ee==MHI_EE_SBL);
  if(!strcmp(c,"epoch-pbl"))assert(ee==MHI_EE_PBL);
 }
 printf("IO case=%s ret=%d reset=%u ready=%u reads=%u writes=%u sleeps=%u trace=%s\n",c,ret,p.retained_reset_seen,p.retained_ready_seen,reads,writes,sleeps,io_trace);
 out:printf("PASS: %s\n",c);return 0;
}
