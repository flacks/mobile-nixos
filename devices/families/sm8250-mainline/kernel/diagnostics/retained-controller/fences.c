/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
#include <stddef.h>
typedef uint32_t u32;
typedef uint64_t u64;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct device;
struct iommu_domain;
struct mhi_device;
struct mhi_controller;
struct mutex { int unused; };
struct srcu_struct { int readers; };
/* PRODUCTION POLICY HEADER */
/* PRODUCTION RUNTIME HEADER */
#define __iomem
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define U32_MAX UINT32_MAX
#define PF_NOFREEZE 0x100
#define PCIBIOS_DEVICE_NOT_FOUND 0x86
#define EXPORT_SYMBOL_GPL(x)
#define container_of(p,t,m) ((t*)((char*)(p)-offsetof(t,m)))
#define raw_spin_lock_irqsave(l,f) ((void)(l),(f)=0)
#define raw_spin_unlock_irqrestore(l,f) ((void)(l),(void)(f))
struct pci_bus { int unused; };
struct mhi_controller { struct mhi_recovery_runtime *recovery; };
struct mhi_pci_device {struct mhi_controller mhi_cntrl;bool retained_owned;int retained_mmio_lock;};
static bool retained_diagnostic;
#define READ_ONCE(v) (v)
#define spin_lock_irqsave(p,f) ((void)(p),(f)=0)
#define spin_unlock_irqrestore(p,f) ((void)(p),(void)(f))
static int srcu_read_lock(struct srcu_struct *s) {assert(s->readers>=0);s->readers++;return 0;}
static void srcu_read_unlock(struct srcu_struct *s,int token) {assert(!token&&s->readers>0);s->readers--;}
/* PRODUCTION OPERATION BODIES */
static struct {unsigned flags;} task,*current=&task;
static bool busy;
static int system_transition_mutex;
static unsigned reads,writes;
static u32 last;
static int mutex_trylock(int *p) {return !busy;}
static u32 readl(void *p) {reads++;return 123;}
static void writel(u32 v,void *p) {writes++;last=v;}
static int pci_generic_config_write(struct pci_bus *b,unsigned d,int w,int s,u32 v) {writes++;last=v;return 0;}
/* FENCES CODE */
int main(void) {
 unsigned flags;u32 out;struct mhi_pci_device p={0};struct pci_bus bus={0};
#ifdef FENCES_HAS_OPERATIONAL
 struct mhi_recovery_runtime runtime={0};
#endif
 for(unsigned initial=0;initial<2;initial++)for(unsigned fail=0;fail<2;fail++) {
  current->flags=initial?PF_NOFREEZE:0;busy=fail;
  assert(trylock_system_sleep(&flags)==!fail);assert(flags==(initial?PF_NOFREEZE:0));
  assert(!!(current->flags&PF_NOFREEZE)==(initial||!fail));
 }
 for(unsigned size=1;size<=4;size*=2) {
  qcom_pcie_retained_safe_write(&bus,0,PCI_COMMAND,size,7);assert(last==3);
 }
 qcom_pcie_retained_safe_write(&bus,0,PCI_COMMAND+1,1,7);assert(last==7);
 qcom_pcie_retained_safe_write(&bus,0,16,4,7);assert(last==7);
 assert(qcom_pcie_retained_cfg_read(&bus,0,0,4,&out)==PCIBIOS_DEVICE_NOT_FOUND&&out==U32_MAX);
 assert(qcom_pcie_retained_cfg_write(&bus,0,4,2,7)==PCIBIOS_DEVICE_NOT_FOUND);
 reads=writes=0;
 for(unsigned enabled=0;enabled<2;enabled++) {
  retained_diagnostic=enabled;
  p.retained_owned=false;
  assert(!mhi_pci_read_reg(&p.mhi_cntrl,NULL,&out)&&out==123);
  mhi_pci_write_reg(&p.mhi_cntrl,NULL,9);assert(last==9);
 }
 assert(reads==2&&writes==2);
 retained_diagnostic=true;p.retained_owned=true;
 assert(mhi_pci_read_reg(&p.mhi_cntrl,NULL,&out)==-ESHUTDOWN&&out==U32_MAX);
 mhi_pci_write_reg(&p.mhi_cntrl,NULL,99);assert(reads==2&&writes==2&&last==9);
#ifdef FENCES_HAS_OPERATIONAL
 /* Runtime fencing must not depend on the separate diagnostic parameter. */
 retained_diagnostic=false;p.mhi_cntrl.recovery=&runtime;
 assert(mhi_pci_read_reg(&p.mhi_cntrl,NULL,&out)==-ESHUTDOWN&&out==U32_MAX);
 mhi_pci_write_reg(&p.mhi_cntrl,NULL,99);assert(reads==2&&writes==2);
 p.retained_owned=false;runtime.blocked=true;
 assert(mhi_pci_read_reg(&p.mhi_cntrl,NULL,&out)==-ESHUTDOWN&&out==U32_MAX);
 mhi_pci_write_reg(&p.mhi_cntrl,NULL,99);assert(reads==2&&writes==2);
 assert(!runtime.operations.readers);
#endif
 puts("PASS: sleep trylock, config quarantine and MHI MMIO fences");return 0;
}
