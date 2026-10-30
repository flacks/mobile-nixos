/* SPDX-License-Identifier: GPL-2.0-only */
/* Sequential synchronization peers for composed legacy/IRQ tests. The separate
 * irq-registration suite uses real threads for operation/detach ordering.
 */
#include <stdint.h>
typedef uint64_t u64;
typedef int spinlock_t;
typedef int wait_queue_head_t;
struct srcu_struct { int readers; };
struct device;
struct iommu_domain;
struct mhi_controller;
struct mhi_device;
#ifndef READ_ONCE
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v)=(x))
#endif
#ifndef spin_lock_irqsave
#define spin_lock_irqsave(p,f) do { (void)(p);(f)=0; } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(p);(void)(f); } while(0)
#endif
#ifndef EXPORT_SYMBOL_GPL
#define EXPORT_SYMBOL_GPL(v)
#endif
#define lockdep_assert_held(m) ((void)(m))
static int srcu_read_lock(struct srcu_struct *s) { REQUIRE(s->readers>=0);s->readers++;return 0; }
static void srcu_read_unlock(struct srcu_struct *s,int token) { REQUIRE(!token && s->readers>0);s->readers--; }
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
