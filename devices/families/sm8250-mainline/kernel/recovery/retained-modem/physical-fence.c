/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real readback producer, synthetic PCI/MMIO registers: no hardware proof. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define REQUIRE(v) do { if (!(v)) { fprintf(stderr, "failed:%d:%s\n", __LINE__, #v); exit(86); } } while (0)
#define __iomem
#define __maybe_unused
#define READ_ONCE(v) (v)
#define ARRAY_SIZE(v) (sizeof(v) / sizeof((v)[0]))
#define BIT(n) (1U << (n))
#define GENMASK(h, l) ((~0U >> (31 - (h))) & (~0U << (l)))
#define U32_MAX UINT32_MAX
#define U64_MAX UINT64_MAX
#define EXPORT_SYMBOL_GPL(v)
#define spin_lock_irqsave(p, flags) do { (void)(p); (flags) = 0; } while (0)
#define spin_unlock_irqrestore(p, flags) do { (void)(p); (void)(flags); } while (0)
typedef uint32_t u32;
typedef uint64_t u64;
struct device { int unused; };
struct iommu_domain { int unused; };
enum { MHI_EE_PBL, MHI_EE_SBL, MHI_EE_AMSS };
enum { MHI_STATE_RESET, MHI_STATE_READY };
/* ACTUAL_REGISTERS */
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_POLICY */
struct mhi_recovery_runtime { struct mhi_recovery_epoch epoch; u64 context_generation; bool blocked, irqs_enabled; int lock; };
struct mhi_controller {
	struct mhi_recovery_runtime *recovery;
	struct device *cntrl_dev;
	unsigned char *regs;
	size_t reg_len, rddm_size, seg_len;
	bool fbc_download;
};
struct mhi_pci_device { struct mhi_controller mhi_cntrl; bool retained_owned; };
struct pci_dev { struct device dev; };
#define to_pci_dev(v) ((struct pci_dev *)(v))
static struct pci_dev endpoint;
static struct iommu_domain domain;
static u32 registers[4096];
static const char *testcase;
static int checks, writes, publications;
static bool is(const char *s) { return !strcmp(testcase, s); }
static bool mhi_recovery_blocked(struct mhi_controller *c) { return c->recovery->blocked; }
static int qcom_pcie_recovery_check(struct pci_dev *p, struct iommu_domain *d, u64 generation)
{
	REQUIRE(p == &endpoint && d == &domain && generation == 2);
	checks++;
	if (is("controller-unqualified") || (is("late-controller-loss") && checks == 2))
		return -ESHUTDOWN;
	return 0;
}
static int mhi_pci_retained_restore(struct mhi_pci_device *p)
{
	REQUIRE(p->retained_owned && checks == 1);
	return is("config-restore-failed") ? -EIO : 0;
}
static u32 readl(void *addr)
{
	uintptr_t offset = (unsigned char *)addr - (unsigned char *)registers;
	REQUIRE(checks && offset < sizeof(registers) && !(offset & 3));
	if (is("late-ee-change") && writes && offset == 0x1000 + BHI_EXECENV)
		return MHI_EE_AMSS;
	return registers[offset / 4];
}
static void writel(u32 value, void *addr)
{
	uintptr_t offset = (unsigned char *)addr - (unsigned char *)registers;
	REQUIRE(checks && offset < sizeof(registers) && !(offset & 3));
	REQUIRE(value == 0);
	REQUIRE((offset >= CCABAP_LOWER && offset <= CRCBAP_HIGHER) ||
		(offset >= 0x1000 + BHI_IMGADDR_LOW && offset <= 0x1000 + BHI_IMGSIZE));
	writes++;
	if (!(is("clear-unacked") && offset == CCABAP_LOWER))
		registers[offset / 4] = value;
}
static int mhi_recovery_publish_dma(struct mhi_controller *c,
				    const struct mhi_recovery_witness *proof)
{
	REQUIRE(checks == 2 && writes == 9 && !proof->callbacks_drained);
	int ret = mhi_recovery_record_dma_fence(&c->recovery->epoch, proof);
	if (!ret) publications++;
	return ret;
}

/* ACTUAL_FUNCTIONS */

int main(int argc, char **argv)
{
	struct mhi_recovery_runtime r = { .blocked = true, .context_generation = 1 };
	struct mhi_pci_device p = { .mhi_cntrl = { .recovery = &r,
		.cntrl_dev = &endpoint.dev, .regs = (void *)registers,
		.reg_len = sizeof(registers) }, .retained_owned = true };
	struct mhi_recovery_quiescence q = { .endpoint = &endpoint.dev,
		.domain = &domain, .generation = 1, .submissions_blocked = true,
		.mmio_drained = true, .irqs_drained = true };
	int ret;
	REQUIRE(argc == 2);
	testcase = argv[1];
	REQUIRE(!mhi_recovery_init(&r.epoch, &endpoint.dev, &domain));
	REQUIRE(!mhi_recovery_admit(&r.epoch, 1));
	REQUIRE(!mhi_recovery_effect_begin(&r.epoch, &q));
	registers[MHIREGLEN / 4] = 0x100;
	registers[BHIOFF / 4] = 0x1000;
	for (u32 offset = CCABAP_LOWER; offset <= CRCBAP_HIGHER; offset += 4)
		registers[offset / 4] = 0xabcd;
	if (is("present-bhie") || is("dirty-bhie")) registers[BHIEOFF / 4] = 0x2000;
	if (is("dirty-bhie")) registers[(0x2000 + BHIE_TXVECADDR_LOW_OFFS) / 4] = 7;
	if (is("absent-required-bhie")) p.mhi_cntrl.fbc_download = true;
	if (is("all-ones-length")) registers[MHIREGLEN / 4] = U32_MAX;
	if (is("bad-length")) registers[MHIREGLEN / 4] = 8;
	if (is("bad-bhi-offset")) registers[BHIOFF / 4] = sizeof(registers) - 4;
	if (is("bhi-alias")) registers[BHIOFF / 4] = 0x80;
	if (is("bhie-alias")) registers[BHIEOFF / 4] = 0x1000;
	if (is("bhie-overflow")) registers[BHIEOFF / 4] = U32_MAX;
	if (is("old-sbl")) registers[(0x1000 + BHI_EXECENV) / 4] = MHI_EE_SBL;
	if (is("reset-busy")) registers[MHICTRL / 4] = MHICTRL_RESET_MASK;
	if (is("old-ready")) registers[MHISTATUS / 4] = MHISTATUS_READY_MASK;
	if (is("bhi-busy")) registers[(0x1000 + BHI_STATUS) / 4] = 1;
	if (is("old-doorbell")) registers[(0x1000 + BHI_IMGTXDB) / 4] = 1;
	if (is("not-owned")) p.retained_owned = false;
	if (is("irqs-active")) r.irqs_enabled = true;
	ret = mhi_pci_recovery_dma_fence(&p);
	if (is("success") || is("present-bhie")) {
		REQUIRE(ret == 0 && publications == 1 && r.epoch.dma_fenced);
		REQUIRE(mhi_recovery_can_return_buffer(&r.epoch, 1));
		REQUIRE(!mhi_recovery_can_retire(&r.epoch, 1));
		REQUIRE(!mhi_recovery_can_return_buffer(&r.epoch, 2));
	} else {
		REQUIRE(ret < 0 && publications == 0 && !r.epoch.dma_fenced);
		REQUIRE(!mhi_recovery_can_return_buffer(&r.epoch, 1));
	}
	printf("PASS: actual physical-fence producer %s\n", testcase);
	return 0;
}
