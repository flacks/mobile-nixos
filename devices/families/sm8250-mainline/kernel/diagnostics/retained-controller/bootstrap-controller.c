/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual controller keeper/grant functions; synthetic device and DMA peers. */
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
typedef uint64_t dma_addr_t;
#define __iomem
#define CONFIG_PCIE_QCOM 1
#define IS_BUILTIN(v) (v)
#define GFP_KERNEL 0
#define SZ_8M (8U*1024*1024)
#define PCI_COMMAND 4
#define PCI_COMMAND_MASTER 4
#define PCI_COMMAND_MEMORY 2
#define IOMMU_DOMAIN_DMA 3
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((intptr_t)(p)<0)
#define PTR_ERR(p) ((intptr_t)(p))
#define EXPORT_SYMBOL_GPL(n)
struct device_driver { const char *name; };
struct device { struct device *parent; struct device_driver *driver; void *data; bool registered; };
struct pci_bus { int unused; };
struct pci_ops { void *(*map_bus)(struct pci_bus *,unsigned,int); };
struct pci_dev { struct device dev; struct pci_bus *bus; unsigned devfn; bool is_busmaster; };
struct pci_host_bridge { struct device dev; };
struct iommu_domain { int type; };
struct iommu_group { int unused; };
/* KEEPER STRUCT */
struct qcom_pcie {
 bool retained_owned,retained_config_valid,retained_core_on,retained_phy_on;
 struct pci_dev *retained_endpoint,*retained_root;
 struct iommu_domain *retained_domain;
 struct pci_ops *retained_endpoint_ops;
 struct qcom_pcie_retained_bhi *retained_bhi;
};
static struct device_driver driver={"qcom-pcie"};
static struct device host={.driver=&driver,.registered=true};
static struct pci_dev endpoint={.dev={.registered=true}},root={.dev={.registered=true}};
static struct pci_host_bridge bridge={.dev={.parent=&host}};
static struct iommu_domain domain={IOMMU_DOMAIN_DMA},foreign={IOMMU_DOMAIN_DMA};
static struct iommu_group group;
static struct qcom_pcie pcie;
static unsigned domain_users=1,group_refs,device_refs,allocations,frees,private_writes;
static u16 command=PCI_COMMAND_MEMORY;
static bool fenced;
static const char *testcase;
static bool is(const char *s)
{
 const char *suffix=strchr(testcase,':');
 return !strcmp(testcase,s)||(suffix&&!strcmp(suffix+1,s));
}
static struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *b) { return &bridge; }
static struct pci_dev *pci_upstream_bridge(struct pci_dev *p) { return &root; }
static void device_lock_assert(struct device *d) { assert(d); }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static bool device_is_registered(struct device *d) { return d->registered; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d)
{ return is("foreign-domain")?&foreign:&domain; }
static struct iommu_group *iommu_group_get(struct device *d)
{ if(is("group-failure"))return NULL;group_refs++;return &group; }
static void iommu_group_put(struct iommu_group *g) { assert(g==&group&&group_refs);group_refs--; }
static int iommu_device_use_default_domain(struct device *d)
{ if(is("domain-use-failure"))return -EBUSY;domain_users++;return 0; }
static void iommu_device_unuse_default_domain(struct device *d) { assert(domain_users);domain_users--; }
static struct device *get_device(struct device *d) { device_refs++;return d; }
static void put_device(struct device *d) { assert(device_refs);device_refs--; }
static void *kzalloc(size_t n,int flags) { return is("keeper-oom")?NULL:calloc(1,n); }
#define kfree(p) free(p)
static void *dma_alloc_coherent(struct device *d,size_t n,dma_addr_t *address,int flags)
{ if(is("dma-oom"))return NULL;allocations++;*address=0x22000000;return calloc(1,n); }
static void dma_free_coherent(struct device *d,size_t n,void *image,dma_addr_t address)
{ frees++;free(image); }
static void qcom_pcie_retained_gate_config(struct qcom_pcie *p,bool block) { fenced=block; }
static void *map_bus(struct pci_bus *b,unsigned devfn,int offset)
{ assert(offset==PCI_COMMAND);return is("map-failure")?NULL:&command; }
#ifdef BOOTSTRAP_COMPOSED
static void composed_before_master(void);
#endif
static void writew(u16 value,void *address)
{
 assert(fenced&&address==&command);
#ifdef BOOTSTRAP_COMPOSED
 if(value&PCI_COMMAND_MASTER)composed_before_master();
#endif
 private_writes++;if(!(is("enable-ignored")&&(value&PCI_COMMAND_MASTER))&&!(is("revoke-ignored")&&!(value&PCI_COMMAND_MASTER)))command=value;
}
static int qcom_pcie_retained_read_config(struct qcom_pcie *p,int offset,int size,u32 *value)
{
 assert(fenced&&offset==PCI_COMMAND&&size==2);
 if(is("readback-invalid")&&private_writes){*value=0xffff;return 0;}
 *value=command;return 0;
}
/* CONTROLLER BOOTSTRAP CODE */
#ifndef BOOTSTRAP_COMPOSED
int main(int argc,char **argv)
{
 static const unsigned char image[64]={1,2,3};
 static struct pci_ops ops={map_bus};
 dma_addr_t dma=0;
 assert(argc==2);testcase=argv[1];host.data=&pcie;
 pcie=(struct qcom_pcie){.retained_owned=true,.retained_config_valid=true,
  .retained_core_on=true,.retained_phy_on=true,.retained_endpoint=&endpoint,
  .retained_root=&root,.retained_domain=&domain,.retained_endpoint_ops=&ops};
 if(is("unowned"))pcie.retained_owned=false;
 if(is("invalid-cycle"))pcie.retained_config_valid=false;
 if(is("removed"))endpoint.dev.registered=false;
 int ret=qcom_pcie_retained_bhi_prepare(&endpoint,image,is("empty-image")?0:sizeof(image),&dma);
 bool refused=is("unowned")||is("invalid-cycle")||is("removed")||is("foreign-domain")||is("empty-image")||
  is("keeper-oom")||is("group-failure")||is("domain-use-failure")||is("dma-oom");
 assert((ret==0)==!refused);
 if(refused){assert(!pcie.retained_bhi&&!allocations&&!frees&&domain_users==1&&!group_refs&&!device_refs&&!private_writes);goto done;}
 assert(dma==0x22000000&&domain_users==2&&group_refs==1&&device_refs==1&&allocations==1&&!frees);
 assert(!memcmp(pcie.retained_bhi->image,image,sizeof(image)));
 if(is("prepare-repeat")){assert(qcom_pcie_retained_bhi_prepare(&endpoint,image,sizeof(image),&dma)==-EALREADY);goto done;}
 ret=qcom_pcie_retained_bhi_dma(&endpoint,true);
 assert(pcie.retained_bhi->published&&pcie.retained_bhi->grant_attempted&&fenced&&!frees);
 bool failed=is("enable-ignored")||is("readback-invalid")||is("map-failure");
 assert((ret==0)==!failed);
 assert(qcom_pcie_retained_bhi_dma(&endpoint,true)==-EALREADY);
 if(!failed){
  assert(command==(PCI_COMMAND_MEMORY|PCI_COMMAND_MASTER));
  if(is("revoke-ignored")){} /* leave hardware's current MASTER value intact */
  ret=qcom_pcie_retained_bhi_dma(&endpoint,false);
  assert((ret==0)==!is("revoke-ignored"));
  if(!ret)assert(command==PCI_COMMAND_MEMORY);
 }
 /* Model PCI driver's independent unbind cleanup. The controller's extra vote
  * survives; this is not a claim that actual device deletion is supported. */
 iommu_device_unuse_default_domain(&endpoint.dev);
 assert(domain_users==1&&group_refs==1&&device_refs==1&&allocations==1&&!frees);
done:
 printf("PASS: controller-bootstrap-%s\n",testcase);return 0;
}
#endif
