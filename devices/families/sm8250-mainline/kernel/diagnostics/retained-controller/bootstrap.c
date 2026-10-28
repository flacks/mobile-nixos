/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
typedef uint32_t u32;
typedef uint64_t dma_addr_t;
#define __iomem
#define U32_MAX UINT32_MAX
#define MHIREGLEN 0
#define BHIOFF 0x28
#define MHICTRL 0x38
#define MHISTATUS 0x48
#define MHICTRL_RESET_MASK 2
#define MHISTATUS_SYSERR_MASK 4
#define MHISTATUS_READY_MASK 1
#define MHISTATUS_MHISTATE_MASK 0xff00
#define MHI_STATE_READY 1
#define BHI_IMGADDR_LOW 0x08
#define BHI_IMGADDR_HIGH 0x0c
#define BHI_IMGSIZE 0x10
#define BHI_IMGTXDB 0x18
#define BHI_INTVEC 0x20
#define BHI_EXECENV 0x28
#define BHI_STATUS 0x2c
#define BHI_STATUS_MASK 0xc0000000
#define BHI_STATUS_SUCCESS 2
#define BHI_STATUS_ERROR 3
#define BHI_TXDB_SEQNUM_BMSK 0x3fffffff
#define CCABAP_LOWER 0x58
#define CCABAP_HIGHER 0x5c
#define ECABAP_LOWER 0x60
#define ECABAP_HIGHER 0x64
#define CRCBAP_LOWER 0x68
#define CRCBAP_HIGHER 0x6c
#define MHI_EE_PBL 0
#define MHI_EE_SBL 1
#define MHI_RANDOM_U32_NONZERO(m) 7U
#define upper_32_bits(n) ((u32)((n)>>32))
#define lower_32_bits(n) ((u32)(n))
struct device { int unused; };
struct pci_dev { struct device dev; };
struct mhi_controller { void *regs; size_t reg_len; struct device *cntrl_dev; };
struct firmware { const unsigned char *data; size_t size; };
struct mhi_pci_device {
 struct mhi_controller mhi_cntrl;
 bool retained_bhi_prepared,retained_bhi_grant_attempted,retained_bhi_submitted;
 bool retained_bhi_complete,retained_ready_seen;
 unsigned retained_bhi_stage,retained_bhi_polls,retained_ready_polls;
 u32 retained_bhi_status,retained_bhi_ee;
};
static u32 registers[2048];
static struct pci_dev endpoint;
static const char *testcase;
static unsigned preparations,grants,doorbells,context_zeroes,other_writes;
static bool dma_enabled;
static bool dma_ordered;
#define dma_wmb() (dma_ordered=true)
static bool is(const char *s) { return !strcmp(testcase,s); }
static struct pci_dev *to_pci_dev(struct device *d) { return &endpoint; }
static u32 readl(void *address)
{
 size_t offset=(char *)address-(char *)registers;
 assert(offset<sizeof(registers)&&!(offset&3));
 if(doorbells){
  if(offset==0x400+BHI_STATUS){
   if(is("transfer-timeout"))return 0;
   if(is("transfer-invalid"))return U32_MAX;
   return (is("transfer-error")?3U:is("transfer-reserved")?1U:2U)<<30;
  }
  if(offset==0x400+BHI_EXECENV)return is("unexpected-EE")?2U:1U;
  if(offset==MHISTATUS)return is("ready-timeout")?0:is("syserr")?4:0x101;
 }
 return registers[offset/4];
}
static void writel(u32 value,void *address)
{
 size_t offset=(char *)address-(char *)registers;
 assert(offset<sizeof(registers)&&!(offset&3));
 assert(offset!=MHICTRL);
 if(offset>=CCABAP_LOWER&&offset<=CRCBAP_HIGHER){
  assert(!value&&!grants);context_zeroes++;
  if(is("stale-context"))return;
 }else if(offset==0x400+BHI_IMGTXDB){
  assert(dma_enabled&&dma_ordered&&value==7&&context_zeroes==6);doorbells++;
 }else other_writes++;
 if(is("metadata-ignored")&&offset==0x400+BHI_IMGSIZE)return;
 registers[offset/4]=value;
}
static void usleep_range(unsigned low,unsigned high) { assert(low==10000&&high==12000); }
static int qcom_pcie_retained_bhi_prepare(struct pci_dev *p,const void *data,size_t size,dma_addr_t *dma)
{ preparations++;if(is("buffer-failure"))return -ENOMEM;*dma=is("dma-range")?UINT64_C(0x100000000):0x22000000;return 0; }
static int qcom_pcie_retained_bhi_dma(struct pci_dev *p,bool enable)
{ assert(enable);grants++;if(is("grant-failure"))return -EIO;dma_enabled=true;return 0; }
/* BOOTSTRAP TRANSFER CODE */
int main(int argc,char **argv)
{
 static const unsigned char image[64]={1};struct firmware fw={image,sizeof(image)};
 struct mhi_pci_device p={.mhi_cntrl={.regs=registers,.reg_len=sizeof(registers),.cntrl_dev=&endpoint.dev}};
 assert(argc==2);testcase=argv[1];registers[MHIREGLEN/4]=0x100;registers[BHIOFF/4]=0x400;
 for(unsigned offset=CCABAP_LOWER;offset<=CRCBAP_HIGHER;offset+=4)registers[offset/4]=0x4444;
 if(is("short-BAR"))p.mhi_cntrl.reg_len=CRCBAP_HIGHER;
 if(is("short-registers"))registers[MHIREGLEN/4]=CRCBAP_HIGHER;
 if(is("bad-BHI"))registers[BHIOFF/4]=sizeof(registers)-BHI_STATUS;
 if(is("unaligned-BHI"))registers[BHIOFF/4]=0x401;
 if(is("wrong-EE"))registers[(0x400+BHI_EXECENV)/4]=2;
 if(is("pre-reset"))registers[MHICTRL/4]=MHICTRL_RESET_MASK;
 if(is("stale-status"))registers[(0x400+BHI_STATUS)/4]=3U<<30;
 if(is("stale-doorbell"))registers[(0x400+BHI_IMGTXDB)/4]=1;
 int ret=mhi_pci_retained_bhi_transfer(&p,&fw);
 assert((ret==0)==is("success"));
 assert(doorbells<=1&&preparations<=1&&grants<=1);
 if(!ret)assert(p.retained_bhi_complete&&p.retained_ready_seen&&doorbells==1);
 if(is("transfer-timeout"))assert(p.retained_bhi_polls==200&&!p.retained_ready_seen);
 if(is("ready-timeout"))assert(p.retained_ready_polls==200&&p.retained_bhi_complete);
 if(is("stale-context")||is("pre-reset")||is("stale-status")||is("stale-doorbell"))assert(!preparations&&!grants&&!doorbells);
 if(is("grant-failure"))assert(p.retained_bhi_prepared&&p.retained_bhi_grant_attempted&&!doorbells);
 printf("PASS: BHI-transfer-%s\n",testcase);return 0;
}
