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
#define CONFIG_PCIE_QCOM 1
#define IS_BUILTIN(v) (v)
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((intptr_t)(p) < 0)
#define PTR_ERR(p) ((intptr_t)(p))
#define PCI_VENDOR_ID 0
#define PCI_COMMAND 4
#define PCI_BASE_ADDRESS_0 16
#define PCI_COMMAND_MASTER 4
#define PCI_COMMAND_MEMORY 2
#define spin_lock_irqsave(p, flags) do { (void)(p); (flags) = 0; } while (0)
#define spin_unlock_irqrestore(p, flags) do { (void)(p); (void)(flags); } while (0)
typedef uint32_t u32;
typedef uint16_t u16;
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
struct mhi_pci_device { struct mhi_controller mhi_cntrl; bool retained_owned; void *pci_state; };
struct pci_dev { struct device dev; unsigned int vendor, device; u32 saved_config_space[16]; bool is_busmaster; };
struct dw_pcie { int unused; };
struct qcom_pcie {
	struct iommu_domain *retained_domain;
	struct pci_dev *retained_root;
	void *retained_root_ops, *retained_endpoint_ops;
	struct dw_pcie *pci;
};
#define to_pci_dev(v) ((struct pci_dev *)(v))
static struct pci_dev endpoint;
static struct pci_dev root = { .vendor = 0x17cb, .device = 0x1000 };
static struct iommu_domain domain;
static struct dw_pcie controller;
static struct qcom_pcie pcie = { .retained_domain = &domain,
	.retained_root = &root, .retained_root_ops = &root,
	.retained_endpoint_ops = &endpoint, .pci = &controller };
static u32 registers[4096];
static u32 config_space[16];
static u16 endpoint_command = PCI_COMMAND_MEMORY;
static const char *testcase;
static int checks, writes, publications, restores, bar_reads, failures;
static const char *failure_phase, *failure_stage;
static bool is(const char *s) { return !strcmp(testcase, s); }
static void record_check_failure(struct device *dev, const char *format,
				 const char *phase, const char *stage, int result)
{
	(void)format;
	REQUIRE(dev == &endpoint.dev && result < 0);
	failures++; failure_phase = phase; failure_stage = stage;
}
#define dev_err(...) record_check_failure(__VA_ARGS__)
static bool mhi_recovery_blocked(struct mhi_controller *c) { return c->recovery->blocked; }
static struct qcom_pcie *qcom_pcie_recovery_owner(struct pci_dev *p, u64 generation)
{
	REQUIRE(p == &endpoint && generation == 2);
	checks++;
	if (is("controller-unqualified") || (is("late-controller-loss") && checks == 2))
		return ERR_PTR(-ESHUTDOWN);
	return &pcie;
}
static struct qcom_pcie *qcom_pcie_retained_bhi_owner(struct pci_dev *p)
{ REQUIRE(p == &endpoint); return &pcie; }
static int qcom_pcie_retained_sid_check(struct qcom_pcie *p)
{ REQUIRE(p == &pcie); return 0; }
static bool dw_pcie_link_up(struct dw_pcie *p)
{ REQUIRE(p == &controller); return true; }
static int qcom_pcie_retained_read_config(struct qcom_pcie *p, int offset, int size, u32 *value)
{
	REQUIRE(p == &pcie);
	if (offset == PCI_VENDOR_ID) {
		REQUIRE(size == 4); *value = 0x030617cb;
	} else {
		REQUIRE(offset == PCI_COMMAND && size == 2);
		*value = is("late-decode-loss") && checks == 2 ? 0 : endpoint_command;
	}
	return 0;
}
static int pci_read_config_dword(struct pci_dev *p, int offset, u32 *value)
{
	if (p == &root) {
		REQUIRE(offset == PCI_VENDOR_ID); *value = (root.device << 16) | root.vendor;
	} else {
		REQUIRE(p == &endpoint && offset >= PCI_BASE_ADDRESS_0 && offset < PCI_BASE_ADDRESS_0 + 24);
		bar_reads++;
		*value = config_space[offset / 4];
	}
	return 0;
}
static int pci_read_config_word(struct pci_dev *p, int offset, u16 *value)
{
	REQUIRE(p == &endpoint && offset == PCI_COMMAND); *value = endpoint_command;
	return 0;
}
static int pci_load_saved_state(struct pci_dev *p, void *state)
{
	REQUIRE(p == &endpoint && state == &pcie && checks == 1);
	endpoint.saved_config_space[PCI_COMMAND / 4] = PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER;
	for (int i = 0; i < 6; i++)
		endpoint.saved_config_space[PCI_BASE_ADDRESS_0 / 4 + i] = 0x10000 + i * 0x1000;
	return is("config-restore-failed") ? -EIO : 0;
}
static void pci_restore_state(struct pci_dev *p)
{
	REQUIRE(p == &endpoint && !(p->saved_config_space[PCI_COMMAND / 4] & PCI_COMMAND_MASTER));
	restores++;
	memcpy(config_space, p->saved_config_space, sizeof(config_space));
	endpoint_command = config_space[PCI_COMMAND / 4];
	if (is("restore-master-on")) endpoint_command |= PCI_COMMAND_MASTER;
	if (is("restore-decode-missing")) endpoint_command &= ~PCI_COMMAND_MEMORY;
	if (is("restore-bar-corrupt")) config_space[PCI_BASE_ADDRESS_0 / 4] ^= 0x1000;
}

/* ACTUAL_CONTROLLER_CHECK */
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
		.reg_len = sizeof(registers) }, .retained_owned = true, .pci_state = &pcie };
	struct mhi_recovery_quiescence q = { .endpoint = &endpoint.dev,
		.domain = &domain, .generation = 1, .submissions_blocked = true,
		.mmio_drained = true, .irqs_drained = true };
	int ret;
	REQUIRE(argc == 2);
	(void)record_check_failure;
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
	/* Captured after successful link training. PBL and idle MHICTRL alone
	 * are insufficient, and either component of SYS_ERR must block DMA. */
	if (is("pbl-syserr")) registers[MHISTATUS / 4] = 0xff04;
	if (is("pbl-error-state")) registers[MHISTATUS / 4] = 0xff00;
	if (is("pbl-error-flag")) registers[MHISTATUS / 4] = MHISTATUS_SYSERR_MASK;
	if (is("old-ready")) registers[MHISTATUS / 4] = MHISTATUS_READY_MASK;
	if (is("bhi-busy")) registers[(0x1000 + BHI_STATUS) / 4] = 1;
	if (is("old-doorbell")) registers[(0x1000 + BHI_IMGTXDB) / 4] = 1;
	if (is("not-owned")) p.retained_owned = false;
	if (is("irqs-active")) r.irqs_enabled = true;
	if (is("reset-decode-cleared")) endpoint_command = 0;
	if (is("reset-master-on")) endpoint_command |= PCI_COMMAND_MASTER;
	if (is("reset-command-invalid")) endpoint_command = UINT16_MAX;
	ret = mhi_pci_recovery_dma_fence(&p);
	if (is("success") || is("present-bhie") || is("reset-decode-cleared")) {
		REQUIRE(ret == 0 && publications == 1 && r.epoch.dma_fenced);
		REQUIRE(restores == 1 && bar_reads == 6);
		REQUIRE(endpoint_command == PCI_COMMAND_MEMORY && !endpoint.is_busmaster);
		REQUIRE(mhi_recovery_can_return_buffer(&r.epoch, 1));
		REQUIRE(!mhi_recovery_can_retire(&r.epoch, 1));
		REQUIRE(!mhi_recovery_can_return_buffer(&r.epoch, 2));
	} else {
		REQUIRE(ret < 0 && publications == 0 && !r.epoch.dma_fenced);
		REQUIRE(!mhi_recovery_can_return_buffer(&r.epoch, 1));
	}
	if (is("pbl-syserr") || is("pbl-error-state") || is("pbl-error-flag")) {
		REQUIRE(ret == -EPROTO && checks == 1 && restores == 1 && writes == 0);
		REQUIRE(endpoint_command == PCI_COMMAND_MEMORY && !endpoint.is_busmaster);
		REQUIRE(!mhi_recovery_can_retire(&r.epoch, 1));
	}
	if (is("reset-master-on") || is("reset-command-invalid"))
		REQUIRE(restores == 0 && writes == 0 && checks == 1);
	if (is("restore-master-on") || is("restore-decode-missing") || is("restore-bar-corrupt"))
		REQUIRE(restores == 1 && writes == 0 && checks == 1);
	if (is("late-decode-loss")) REQUIRE(restores == 1 && checks == 2 && writes == 9);
	if (is("reset-master-on"))
		REQUIRE(failures == 1 && !strcmp(failure_phase, "reset") &&
			!strcmp(failure_stage, "endpoint-command"));
	if (is("late-decode-loss"))
		REQUIRE(failures == 1 && !strcmp(failure_phase, "restored") &&
			!strcmp(failure_stage, "memory-decode"));
	printf("PASS: actual physical-fence producer %s\n", testcase);
	return 0;
}
