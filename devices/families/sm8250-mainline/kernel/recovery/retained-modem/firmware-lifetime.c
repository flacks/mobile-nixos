/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Fault-injecting MMIO/DMA peers; no physical retirement evidence is asserted. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); _Exit(86); } } while (0)
typedef uint64_t u64;
typedef uint32_t u32;
typedef unsigned char u8;
typedef uintptr_t dma_addr_t;
typedef int spinlock_t;
typedef int rwlock_t;
typedef int wait_queue_head_t;
struct device { int identity; };
struct iommu_domain { int identity; };
struct srcu_struct { int unused; };
struct mutex { int held; };
static int spin_depth, pm_depth;
static void mutex_lock(struct mutex *m) { REQUIRE(!m->held && !spin_depth && !pm_depth); m->held = 1; }
static void mutex_unlock(struct mutex *m) { REQUIRE(m->held); m->held = 0; }
#define lockdep_assert_held(m) REQUIRE((m)->held)
#define spin_lock_irqsave(p, f) do { (void)(p); (f) = 0; spin_depth++; } while (0)
#define spin_unlock_irqrestore(p, f) do { (void)(p); (void)(f); spin_depth--; } while (0)
#define read_lock_bh(p) do { (void)(p); pm_depth++; } while (0)
#define read_unlock_bh(p) do { (void)(p); pm_depth--; } while (0)
#define write_lock_irq(p) read_lock_bh(p)
#define write_unlock_irq(p) read_unlock_bh(p)
#define EXPORT_SYMBOL_GPL(v)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define U64_MAX UINT64_MAX
#define __iomem
#define GFP_KERNEL 0
#define upper_32_bits(v) ((u32)((u64)(v) >> 32))
#define lower_32_bits(v) ((u32)(v))
#define MHI_RANDOM_U32_NONZERO(mask) ((void)(mask), 7U)
#define BHI_TXDB_SEQNUM_BMSK UINT32_MAX
#define dev_dbg(dev, ...) ((void)(dev))
#define dev_err(dev, ...) ((void)(dev))
#define dev_warn(dev, ...) ((void)(dev))
#define dev_info(dev, ...) ((void)(dev))
#define MHI_PM_IN_ERROR_STATE(v) ((v) < 0)
#define MHI_REG_ACCESS_VALID(v) ((v) >= 0)
#define MHI_FW_LOAD_CAPABLE(v) ((v) == MHI_EE_PBL || (v) == MHI_EE_EDL)
#define MHI_PM_FW_DL_ERR (-1)
#define MHI_STATE_RESET 0
#define ELFMAG "\177ELF"
#define SELFMAG 4
#define BHI_STATUS_MASK (3U << 30)
enum { BHI_STATUS_RESET = 0, BHI_STATUS_SUCCESS = 2, BHI_STATUS_ERROR = 3 };
enum { BHI_STATUS, BHI_IMGADDR_HIGH, BHI_IMGADDR_LOW, BHI_IMGSIZE,
       BHI_IMGTXDB, BHI_SERIALNU, CCABAP_LOWER, CCABAP_HIGHER,
       ECABAP_LOWER, ECABAP_HIGHER, CRCBAP_LOWER, CRCBAP_HIGHER };
enum mhi_pm_state { UNUSED_PM_STATE = -2 };
enum mhi_ee_type { MHI_EE_PBL, MHI_EE_SBL, MHI_EE_EDL };
enum mhi_fw_load_type { MHI_FW_LOAD_BHI, MHI_FW_LOAD_BHIE, MHI_FW_LOAD_FBC };
#define DEV_ST_TRANSITION_SBL 1
struct mhi_buf { void *buf; const char *name; dma_addr_t dma_addr; size_t len; };
struct image_info { void *bhi_vec; u32 entries; struct mhi_buf mhi_buf[]; };
struct mhi_device { struct device dev; };
struct mhi_controller;
struct mhi_sfr;
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
/* ACTUAL_POLICY */
struct mhi_controller {
	struct mhi_recovery_runtime *recovery;
	struct mhi_device *mhi_dev;
	struct device *cntrl_dev;
	rwlock_t pm_lock;
	int pm_state, dev_state, state_event;
	void *bhi, *bhie, *regs, *mhi_ctxt;
	unsigned timeout_ms, serial_number;
	enum mhi_ee_type ee;
	bool embedded_sbl, fbc_download;
	size_t seg_len, sbl_size, fw_sz;
	const u8 *fw_data;
	const char *fw_image, *edl_image;
	struct image_info *fbc_image, *rddm_image;
	struct mhi_sfr *sfr;
};
struct firmware { const u8 *data; size_t size; };
static struct device endpoint;
static struct iommu_domain domain, foreign;
static struct mhi_device controller_device;
static struct mhi_controller *active;
static const u8 firmware_bytes[64] = { 1, 2, 3, 4 };
static const struct firmware firmware = { firmware_bytes, sizeof(firmware_bytes) };
static const char *mode;
static u32 registers[12];
static unsigned allocations, frees, live, maximum_live, writes, notifications;
static unsigned firmware_requests, firmware_releases, ready_transitions, dumps;
static unsigned context_frees;
static bool waiting;
static u32 completion_status = BHI_STATUS_SUCCESS;
static void request_hint(struct mhi_controller *c, u64 generation)
{
	REQUIRE(!spin_depth && !pm_depth && !c->recovery->retire_lock.held);
	REQUIRE(generation == c->recovery->context_generation);
	notifications++;
}
static void *dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *dma, int flag)
{
	void *p;
	(void)flag;
	REQUIRE(dev == &endpoint && !spin_depth && !pm_depth && size > 0);
	if (active->recovery) REQUIRE(active->recovery->operations.unused > 0);
	if (!strcmp(mode, "allocator-failure")) return NULL;
	p = calloc(1, size);
	REQUIRE(p);
	*dma = (dma_addr_t)p;
	allocations++; live++;
	if (live > maximum_live) maximum_live = live;
	if (!strcmp(mode, "blocked-during-allocation")) active->recovery->blocked = true;
	if (!strcmp(mode, "detached-during-allocation")) active->recovery->detached = true;
	return p;
}
static void dma_free_coherent(struct device *dev, size_t size, void *p, dma_addr_t dma)
{
	struct mhi_recovery_runtime *r = active->recovery;
	REQUIRE(dev == &endpoint && size && p && dma == (dma_addr_t)p);
	REQUIRE(!spin_depth && !pm_depth && live > 0);
	if (r) REQUIRE(r->operations.unused > 0);
	if (r && r->bhi.image && r->bhi.published)
		REQUIRE(mhi_recovery_can_retire(&r->epoch, r->bhi.generation));
	free(p); frees++; live--;
}
#define kzalloc_flex(obj, member, count) ((void)(count), calloc(1, sizeof(obj) + sizeof((obj).member[0])))
#define kfree(p) free(p)
static int mhi_read_reg(struct mhi_controller *c, void *base, unsigned reg, u32 *out)
{
	(void)base;
	REQUIRE(c == active && reg < 12);
	if (waiting && !strcmp(mode, "read-error-retained")) return -EIO;
	if (waiting && !strcmp(mode, "legacy-read-error")) return -EIO;
	if (reg == BHI_IMGADDR_LOW && !strcmp(mode, "partial-address")) return -EIO;
	*out = registers[reg];
	return 0;
}
static int mhi_read_reg_field(struct mhi_controller *c, void *base, unsigned reg, u32 mask, u32 *out)
{
	u32 value;
	int ret = mhi_read_reg(c, base, reg, &value);
	if (!ret) *out = (value & mask) >> 30;
	return ret;
}
static void mhi_write_reg(struct mhi_controller *c, void *base, unsigned reg, u32 value)
{
	(void)base;
	REQUIRE(c == active && reg < 12);
	if (c->recovery && reg <= BHI_IMGTXDB) {
		REQUIRE(c->recovery->bhi.image && c->recovery->bhi.published);
		REQUIRE(c->recovery->bhi.generation == c->recovery->context_generation);
	}
	writes++;
	if (reg == BHI_STATUS && !strcmp(mode, "ignored-status-clear")) return;
	if (reg == BHI_IMGSIZE && !strcmp(mode, "ignored-size")) return;
	registers[reg] = value;
}
static void mhi_fw_load_error_dump(struct mhi_controller *c) { REQUIRE(c == active); dumps++; }
static void wake_up_all(int *event) { (void)event; }
static unsigned msecs_to_jiffies(unsigned ms) { return ms; }
#define wait_event_timeout(event, condition, timeout) ({ \
	(void)(event); (void)(timeout); REQUIRE(!spin_depth && !pm_depth); \
	REQUIRE(!active->recovery || !active->recovery->operations.unused); \
	waiting = true; registers[BHI_STATUS] = completion_status << 30; \
	if (!strcmp(mode, "pm-error")) active->pm_state = MHI_PM_FW_DL_ERR; \
	long done = !!(condition); waiting = false; done; \
})
static int request_firmware(const struct firmware **out, const char *name, struct device *dev)
{
	REQUIRE(name && dev == &controller_device.dev);
	firmware_requests++; *out = &firmware; return 0;
}
static void release_firmware(const struct firmware *fw) { REQUIRE(fw == &firmware); firmware_releases++; }
static int mhi_load_image_bhie(struct mhi_controller *c, const u8 *data, size_t len)
{ (void)c; (void)data; (void)len; REQUIRE(false); return -EIO; }
static int mhi_alloc_bhie_table(struct mhi_controller *c, struct image_info **out, size_t len)
{ (void)c; (void)out; (void)len; REQUIRE(false); return -EIO; }
static void mhi_firmware_copy_bhie(struct mhi_controller *c, const u8 *data, size_t len, struct image_info *out)
{ (void)c; (void)data; (void)len; (void)out; REQUIRE(false); }
static void mhi_free_bhie_table(struct mhi_controller *c, struct image_info *image)
{ (void)c; (void)image; REQUIRE(false); }
static int mhi_ready_state_transition(struct mhi_controller *c)
{ REQUIRE(c == active); ready_transitions++; return 0; }
static enum mhi_ee_type mhi_get_exec_env(struct mhi_controller *c) { return c->ee; }
static void mhi_queue_state_transition(struct mhi_controller *c, int state)
{ REQUIRE(c == active && state == DEV_ST_TRANSITION_SBL); }
static enum mhi_pm_state mhi_tryset_pm_state(struct mhi_controller *c, int state)
{ c->pm_state = state; return state; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *dev)
{
	REQUIRE(dev == &endpoint);
	return !strcmp(mode, "context-wrong-domain") ? &foreign : &domain;
}
static void mhi_deinit_dev_ctxt(struct mhi_controller *c)
{
	REQUIRE(!c->recovery->bhi.image && !c->recovery->bhi.inflight);
	REQUIRE(mhi_recovery_can_retire(&c->recovery->epoch, c->recovery->context_generation));
	REQUIRE(!spin_depth && !pm_depth && c->mhi_ctxt);
	context_frees++;
	c->mhi_ctxt = NULL;
}

/* Single-thread SRCU peer; runtime-lifetime.c covers concurrent closure. */
static int srcu_read_lock(struct srcu_struct *s)
{ REQUIRE(s->unused >= 0); s->unused++; return 0; }
static void srcu_read_unlock(struct srcu_struct *s, int token)
{ REQUIRE(token == 0 && s->unused > 0); s->unused--; }
/* ACTUAL_OPERATION */
/* ACTUAL_FUNCTIONS */

static void fence(struct mhi_controller *c, bool complete)
{
	struct mhi_recovery_runtime *r = c->recovery;
	u64 old = r->context_generation;
	struct mhi_recovery_quiescence q = { .endpoint = &endpoint, .domain = &domain,
		.generation = old, .submissions_blocked = true, .mmio_drained = true,
		.irqs_drained = true };
	struct mhi_recovery_witness proof = { .endpoint = &endpoint, .domain = &domain,
		.source_generation = old, .generation = old + 1, .reset_asserted = true,
		.reset_hold_complete = true, .link_restored = true, .master_clear = true,
		.pbl_fresh = true, .contexts_cleared = true, .callbacks_drained = true };
	r->blocked = true;
	REQUIRE(!mhi_recovery_admit(&r->epoch, old));
	REQUIRE(!mhi_recovery_effect_begin(&r->epoch, &q));
	REQUIRE(!mhi_recovery_record_dma_fence(&r->epoch, &proof));
	if (complete) {
		r->draining = r->users_drained = true;
		/* Complete-witness peer; the actual worker join has its own suite. */
		r->joined_generation = old;
		REQUIRE(!mhi_recovery_fence_complete(&r->epoch, &proof));
	}
}
static int release_owner(struct mhi_controller *c, u64 generation)
{
	int ret;
	mutex_lock(&c->recovery->retire_lock);
	ret = mhi_recovery_release_bhi(c, generation);
	mutex_unlock(&c->recovery->retire_lock);
	return ret;
}
static void cleanup(struct mhi_controller *c)
{
	struct mhi_recovery_runtime *r = c->recovery;
	if (!r || !r->bhi.image) return;
	r->bhi.inflight = false;
	if (!r->epoch.dma_fenced || r->epoch.source_generation != r->context_generation) fence(c, true);
	else if (!r->epoch.retirement_verified) {
		r->draining = r->users_drained = true;
		r->joined_generation = r->context_generation;
		struct mhi_recovery_witness proof = { .endpoint = &endpoint, .domain = &domain,
			.source_generation = r->epoch.source_generation, .generation = r->epoch.generation,
			.reset_asserted = true, .reset_hold_complete = true, .link_restored = true,
			.master_clear = true, .pbl_fresh = true, .contexts_cleared = true, .callbacks_drained = true };
		REQUIRE(!mhi_recovery_fence_complete(&r->epoch, &proof));
	}
	r->bhi.generation = r->context_generation;
	REQUIRE(!release_owner(c, r->context_generation));
}

int main(int argc, char **argv)
{
	struct mhi_recovery_runtime r = { .context_generation = 1, .request = request_hint };
	struct mhi_controller c = { .recovery = &r, .mhi_dev = &controller_device,
		.cntrl_dev = &endpoint, .embedded_sbl = true, .ee = MHI_EE_PBL,
		.timeout_ms = 5, .fw_image = "test-signed-sbl", .edl_image = "unsupported-edl" };
	u64 generation = 1;
	int ret;
	REQUIRE(argc == 2);
	mode = argv[1]; active = &c;
	REQUIRE(!mhi_recovery_init(&r.epoch, &endpoint, &domain));
	if (!strncmp(mode, "legacy-", 7)) c.recovery = NULL;
	if (strstr(mode, "timeout") || !strcmp(mode, "duplicate-failed") || !strcmp(mode, "worker-error")) completion_status = 0;
	if (!strcmp(mode, "status-error")) completion_status = BHI_STATUS_ERROR;
	if (!strcmp(mode, "status-reserved")) completion_status = 1;
	if (!strcmp(mode, "ignored-status-clear")) registers[BHI_STATUS] = (u32)BHI_STATUS_SUCCESS << 30;
	if (!strcmp(mode, "blocked-before-load")) r.blocked = true;
	if (!strcmp(mode, "allocator-detached")) r.detached = true;
	if (!strcmp(mode, "bad-profile")) c.fbc_download = true;
	if (!strcmp(mode, "unowned-transfer")) {
		struct mhi_buf unowned = { .buf = (void *)firmware_bytes, .len = sizeof(firmware_bytes) };
		REQUIRE(mhi_fw_load_bhi(&c, &unowned) < 0 && !writes && !allocations);
		return 0;
	}
	if (!strncmp(mode, "worker-", 7)) {
		if (!strcmp(mode, "worker-edl")) c.ee = MHI_EE_EDL;
		if (!strcmp(mode, "worker-duplicate")) {
			REQUIRE(!mhi_load_image_bhi(&c, firmware_bytes, sizeof(firmware_bytes)));
			unsigned before = writes;
			mhi_fw_load_handler(&c);
			REQUIRE(writes == before && !firmware_requests && !ready_transitions && !notifications);
		} else {
			mhi_fw_load_handler(&c);
			REQUIRE(notifications == 1 && r.blocked && !ready_transitions);
			if (!strcmp(mode, "worker-error")) REQUIRE(r.bhi.image && r.bhi.result == -ETIMEDOUT);
			else REQUIRE(!allocations && !writes);
		}
		REQUIRE(firmware_requests == firmware_releases);
		cleanup(&c);
		return 0;
	}
	ret = mhi_load_image_bhi(&c, firmware_bytes,
		!strcmp(mode, "zero-size") ? 0 : !strcmp(mode, "size-limit") ? MHI_RECOVERY_BHI_MAX_SIZE + 1 : sizeof(firmware_bytes));
	if (!strncmp(mode, "legacy-", 7)) {
		REQUIRE(allocations == 1 && frees == 1 && !live);
		REQUIRE(ret == (!strcmp(mode, "legacy-success") ? 0 : !strcmp(mode, "legacy-timeout") ? -ETIMEDOUT : -EIO));
		return 0;
	}
	if (!strcmp(mode, "zero-size") || !strcmp(mode, "size-limit") ||
	    !strcmp(mode, "blocked-before-load") || !strcmp(mode, "bad-profile") ||
	    !strcmp(mode, "allocator-failure") || !strcmp(mode, "allocator-detached")) {
		REQUIRE(ret < 0 && !live && !allocations && !writes);
		return 0;
	}
	if (!strcmp(mode, "blocked-during-allocation") || !strcmp(mode, "detached-during-allocation")) {
		REQUIRE(ret == -ESHUTDOWN && !writes && r.bhi.image && allocations == 1 && !frees);
		REQUIRE(r.bhi.generation == 1 && r.bhi.bytes == sizeof(firmware_bytes));
		REQUIRE(!r.bhi.inflight && !r.bhi.published && r.bhi.result == -ESHUTDOWN);
		REQUIRE(!r.operations.unused);
		if (r.detached) {
			/* Host fixture disposal only; no kernel reopen/fence is fabricated. */
			free(r.bhi.image->mhi_buf->buf); free(r.bhi.image);
		} else cleanup(&c);
		return 0;
	}
	REQUIRE(allocations == 1 && !frees && live == 1 && r.bhi.image);
	REQUIRE(r.bhi.bytes == sizeof(firmware_bytes) && r.bhi.generation == 1 && !r.bhi.inflight);
	REQUIRE(r.bhi.result == ret && r.bhi.acknowledged == (ret == 0));
	if (!strcmp(mode, "success-retained")) REQUIRE(ret == 0);
	if (!strcmp(mode, "timeout-retained") || !strcmp(mode, "duplicate-failed")) REQUIRE(ret == -ETIMEDOUT);
	if (!strcmp(mode, "read-error-retained") || !strcmp(mode, "partial-address") ||
	    !strcmp(mode, "ignored-status-clear") || !strcmp(mode, "ignored-size") || !strcmp(mode, "status-error") ||
	    !strcmp(mode, "status-reserved") || !strcmp(mode, "pm-error")) REQUIRE(ret == -EIO);
	if (ret) REQUIRE(r.blocked && notifications == 1);
	if (!strncmp(mode, "duplicate-", 10) || !strcmp(mode, "stale-owner")) {
		unsigned before = writes;
		if (!strcmp(mode, "stale-owner")) r.bhi.generation = 0;
		ret = mhi_load_image_bhi(&c, firmware_bytes, sizeof(firmware_bytes));
		REQUIRE(ret < 0 && writes == before && allocations == 1 && !frees);
	}
	if (!strcmp(mode, "retire-detached") || !strcmp(mode, "context-detached")) {
		struct image_info *original = r.bhi.image;
		c.mhi_ctxt = &domain;
		fence(&c, true); r.detached = true;
		ret = !strcmp(mode, "retire-detached") ? release_owner(&c, 1) : mhi_recovery_retire_contexts(&c, 1);
		REQUIRE(ret == -ESHUTDOWN && !frees && !context_frees && r.bhi.image == original && c.mhi_ctxt);
		REQUIRE(!r.retired_generation && !r.epoch.old_retired && !r.operations.unused);
		/* End this synthetic process without inventing production retirement. */
		free(original->mhi_buf->buf); free(original);
		return 0;
	}
	if (!strncmp(mode, "retire-", 7)) {
		if (strcmp(mode, "retire-before-fence")) fence(&c, strcmp(mode, "retire-dma-only") != 0);
		if (!strcmp(mode, "retire-inflight")) r.bhi.inflight = true;
		if (!strcmp(mode, "retire-stale")) generation = 0;
		ret = release_owner(&c, generation);
		if (!strcmp(mode, "retire-complete") || !strcmp(mode, "retire-duplicate")) {
			REQUIRE(!ret && frees == 1 && !live && !r.bhi.image && !r.bhi.bytes);
			if (!strcmp(mode, "retire-duplicate")) REQUIRE(!release_owner(&c, generation) && frees == 1);
		} else REQUIRE(ret < 0 && !frees && live == 1);
	}
	if (!strcmp(mode, "repeated-generations")) {
		for (unsigned i = 0; i < 3; i++) {
			fence(&c, true);
			REQUIRE(!release_owner(&c, r.context_generation));
			REQUIRE(!mhi_recovery_mark_retired(&c));
			REQUIRE(!mhi_recovery_starting(&r.epoch));
			REQUIRE(!mhi_recovery_open_next(&c));
			REQUIRE(!mhi_recovery_transport_ready(&r.epoch, r.context_generation));
			REQUIRE(!mhi_load_image_bhi(&c, firmware_bytes, sizeof(firmware_bytes)));
		}
		REQUIRE(allocations == 4 && frees == 3 && live == 1 && maximum_live == 1);
	}
	if (!strncmp(mode, "context-", 8)) {
		c.mhi_ctxt = &domain;
		fence(&c, true);
		if (!strcmp(mode, "context-release-refused")) r.bhi.inflight = true;
		ret = mhi_recovery_retire_contexts(&c, 1);
		if (!strcmp(mode, "context-complete")) {
			REQUIRE(!ret && context_frees == 1 && frees == 1 && !live);
			REQUIRE(r.retired_generation == 1 && r.epoch.old_retired);
			REQUIRE(!mhi_recovery_retire_contexts(&c, 1) && context_frees == 1 && frees == 1);
		} else {
			REQUIRE(ret < 0 && !frees && !context_frees && r.bhi.image && c.mhi_ctxt);
			REQUIRE(!r.retired_generation && !r.epoch.old_retired);
		}
	}
	if (!strcmp(mode, "retirement-receipt-with-pinned-bhi")) {
		fence(&c, true);
		REQUIRE(mhi_recovery_mark_retired(&c) == -EPERM && !r.retired_generation);
	}
	cleanup(&c);
	REQUIRE(live == 0 && !spin_depth && !pm_depth && !r.retire_lock.held && !r.operations.unused);
	printf("PASS: actual BHI ownership %s\n", mode);
	return 0;
}
