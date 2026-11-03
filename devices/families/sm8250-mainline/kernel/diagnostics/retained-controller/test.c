/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

typedef uint16_t u16;
typedef uint32_t u32;
#define PCI_VENDOR_ID 0
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCIBIOS_SUCCESSFUL 0
#define PCI_DEVFN(a,b) (((a)<<3)|(b))
#define WRITE_ONCE(a,b) ((a)=(b))
#define READ_ONCE(a) (a)
struct pci_ops { int id; };
struct pci_bus { struct pci_ops *ops; };
struct pci_dev { struct pci_bus *bus; unsigned devfn; };
struct dw_pcie { struct { int unused; } pp; void *dev; };
static void dev_err(void *dev,const char *fmt,...) {}
struct qcom_pcie;
struct qcom_pcie_ops {
 int (*init)(struct qcom_pcie *);
 void (*deinit)(struct qcom_pcie *);
 int (*post_init)(struct qcom_pcie *);
 int (*config_sid)(struct qcom_pcie *);
};
struct qcom_pcie_cfg { const struct qcom_pcie_ops *ops; };
struct qcom_pcie {
 struct dw_pcie *pci;
 const struct qcom_pcie_cfg *cfg;
 struct pci_dev *retained_root, *retained_endpoint;
 bool retained_owned, retained_core_on, retained_phy_on;
};
static bool perst, fenced = false, root_restored, sid, setup, link;
static int init_error, phy_error, sid_error, setup_error, link_error;
static int perst_error, readback_error, phy_off_error, sid_check_error, root_error;
static unsigned attempts, init_calls, deinit_calls, phy_on, phy_off;
static unsigned id = 0x030617cb, command;
static void qcom_pcie_retained_gate_config(struct qcom_pcie *p, bool block)
{ (void)p; fenced = block; }
static int qcom_pcie_retained_perst(struct qcom_pcie *p, bool asserted)
{
 assert(fenced || !asserted);
 if (asserted) attempts++;
 if (perst_error) return perst_error;
 if (!asserted) assert(sid && setup && root_restored);
 perst = asserted;
 return 0;
}
static void dw_pcie_stop_link(struct dw_pcie *p) { assert(perst && fenced); link=false; }
static void qcom_pcie_phy_power_off(struct qcom_pcie *p)
{ assert(perst && fenced && p->retained_phy_on); phy_off++; }
static int qcom_pcie_retained_phy_off(struct qcom_pcie *p)
{ qcom_pcie_phy_power_off(p); return phy_off_error; }
static int qcom_pcie_retained_sid_check(struct qcom_pcie *p)
{ assert(perst && fenced && sid); return sid_check_error; }
static void qcom_pcie_retained_root_caps(struct qcom_pcie *p) { assert(perst && fenced); }
static int qcom_pcie_phy_power_on(struct qcom_pcie *p)
{ assert(perst && fenced && p->retained_core_on); phy_on++; return phy_error; }
static int resource_init(struct qcom_pcie *p)
{ assert(perst && fenced && !p->retained_core_on);init_calls++;return init_error; }
static void resource_deinit(struct qcom_pcie *p)
{ assert(perst && fenced && p->retained_core_on);deinit_calls++; }
static int post_init(struct qcom_pcie *p) { assert(perst && fenced);return 0; }
static int config_sid(struct qcom_pcie *p)
{ assert(perst && fenced);if (!sid_error) sid=true;return sid_error; }
static int dw_pcie_setup_rc(void *pp)
{ assert(perst && fenced && sid);if (!setup_error)setup=true;return setup_error; }
static int qcom_pcie_retained_restore_root(struct qcom_pcie *p)
{ assert(perst && fenced && setup && sid); root_restored=true; return root_error; }
static int dw_pcie_start_link(struct dw_pcie *p)
{ assert(!perst && setup && sid && root_restored);return link_error; }
static int dw_pcie_wait_for_link(struct dw_pcie *p)
{ if (!link_error)link=true;return link_error; }
static int qcom_pcie_retained_read_config(struct qcom_pcie *p, int offset, int bytes, u32 *out)
{ assert(link && !perst); if(readback_error)return readback_error;*out=offset==PCI_VENDOR_ID?id:command;return 0; }
static void msleep(unsigned int milliseconds)
{ (void)milliseconds; assert(0 && "default controller path must not add a settling wait"); }
/* CONTROLLER CODE */
int main(int argc, char **argv)
{
 struct dw_pcie pci={0};
 const struct qcom_pcie_ops ops={resource_init,resource_deinit,post_init,config_sid};
 const struct qcom_pcie_cfg cfg={&ops};
 struct qcom_pcie p={.pci=&pci,.cfg=&cfg};
 int ret;
 assert(argc==2);
 if (!strcmp(argv[1],"wrong-id")) id=~0U;
 if (!strcmp(argv[1],"unexpected-master")) command=PCI_COMMAND_MASTER;
 if (!strcmp(argv[1],"perst")) perst_error=-EIO;
 if (!strcmp(argv[1],"init")) init_error=-EIO;
 if (!strcmp(argv[1],"phy-off")) phy_off_error=-EIO;
 if (!strcmp(argv[1],"sid-readback")) sid_check_error=-EIO;
 if (!strcmp(argv[1],"root")) root_error=-EIO;
 if (!strcmp(argv[1],"phy")) phy_error=-EIO;
 if (!strcmp(argv[1],"sid")) sid_error=-EIO;
 if (!strcmp(argv[1],"setup")) setup_error=-EIO;
 if (!strcmp(argv[1],"link")) link_error=-ETIMEDOUT;
 if (!strcmp(argv[1],"config")) readback_error=-EIO;
 ret=qcom_pcie_retained_cycle(&p);
 if (!strcmp(argv[1],"success") || !strcmp(argv[1],"repeat")) {
  assert(ret==0);
  assert(p.retained_owned && p.retained_core_on && p.retained_phy_on);
  assert(attempts==1 && init_calls==1 && deinit_calls==1 && phy_on==1 && phy_off==1);
  assert(!perst && sid && setup && root_restored && link && !command && !fenced);
  if (!strcmp(argv[1],"repeat")) {
   assert(qcom_pcie_retained_cycle(&p)==-EALREADY);
   assert(attempts==1);
  }
 } else {
  assert(ret<0);
  assert(p.retained_owned && fenced);
  if (!perst_error) assert(perst);
  if (init_error) assert(!p.retained_core_on && !p.retained_phy_on);
  if (phy_error) assert(p.retained_core_on && !p.retained_phy_on);
 }
 printf("PASS: %s\n",argv[1]);
 return 0;
}
