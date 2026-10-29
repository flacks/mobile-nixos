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
typedef uint64_t dma_addr_t;
#define __iomem
#define U32_MAX UINT32_MAX
#define MHIREGLEN 0
#define BHIOFF 0x28
#define BHIEOFF 0x2c
#define MHICTRL 0x38
#define MHISTATUS 0x48
#define MHICTRL_RESET_MASK 2
#define MHISTATUS_SYSERR_MASK 4
#define MHISTATUS_READY_MASK 1
#define MHISTATUS_MHISTATE_MASK 0xff00
#define MHI_STATE_READY 1
#define MHI_STATE_RESET 0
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
#define BHIE_TXVECADDR_LOW_OFFS 0x2c
#define BHIE_TXVECADDR_HIGH_OFFS 0x30
#define BHIE_TXVECSIZE_OFFS 0x34
#define BHIE_TXVECDB_OFFS 0x3c
#define BHIE_TXVECSTATUS_OFFS 0x44
#define BHIE_RXVECADDR_LOW_OFFS 0x60
#define BHIE_RXVECADDR_HIGH_OFFS 0x64
#define BHIE_RXVECSIZE_OFFS 0x68
#define BHIE_RXVECDB_OFFS 0x70
#define BHIE_RXVECSTATUS_OFFS 0x78
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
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
#ifndef BOOTSTRAP_COMPOSED
struct device { int unused; };
struct pci_dev { struct device dev; };
#endif
struct mhi_controller {
 void *regs; size_t reg_len; struct device *cntrl_dev;
 bool fbc_download; size_t rddm_size,seg_len;
};
struct firmware { const unsigned char *data; size_t size; };
struct mhi_pci_device {
 struct mhi_controller mhi_cntrl;
 bool retained_bhi_prepared,retained_bhi_grant_attempted,retained_bhi_submitted;
 bool retained_bhi_complete,retained_ready_seen;
 unsigned retained_bhi_stage,retained_bhi_polls,retained_ready_polls;
 u32 retained_bhi_status,retained_bhi_ee;
};
static u32 registers[2048];
static size_t bhi_base=0x400,active_bar_len=sizeof(registers);
#ifndef BOOTSTRAP_COMPOSED
static struct pci_dev endpoint;
static const char *testcase;
#endif
static unsigned grants,doorbells,context_zeroes,other_writes;
#ifndef BOOTSTRAP_COMPOSED
static unsigned preparations;
#endif
static unsigned metadata_writes,metadata_reads,bhie_reads;
static unsigned mmio_reads,layout_logs,layout_log_reads;
static char layout_log[512];
static void dev_info(struct device *dev,const char *format,...)
{
 va_list args;assert(dev==&endpoint.dev);assert(!layout_logs++);
 assert(strstr(format,"[retained-bhi-layout]"));
 layout_log_reads=mmio_reads;va_start(args,format);
 assert(vsnprintf(layout_log,sizeof(layout_log),format,args)>0);va_end(args);
}

static bool initial_status_read;
static const u32 bhie_offsets[]={0x2c,0x30,0x34,0x3c,0x44,0x60,0x64,0x68,0x70,0x78};
#ifndef BOOTSTRAP_COMPOSED
static const char *bhie_cases[]={"stale-BHIE-tx-low","stale-BHIE-tx-high","stale-BHIE-tx-size","stale-BHIE-tx-doorbell","stale-BHIE-tx-status","stale-BHIE-rx-low","stale-BHIE-rx-high","stale-BHIE-rx-size","stale-BHIE-rx-doorbell","stale-BHIE-rx-status"};
#endif
static const u32 metadata_offsets[]={BHI_INTVEC,BHI_STATUS,BHI_IMGADDR_HIGH,BHI_IMGADDR_LOW,BHI_IMGSIZE};
static bool dma_enabled;
static bool dma_ordered;
#define dma_wmb() (dma_ordered=true)
#ifndef BOOTSTRAP_COMPOSED
static bool is(const char *s)
{
 const char *suffix=strchr(testcase,':');
 return !strcmp(testcase,s)||(suffix&&!strcmp(suffix+1,s));
}
#endif
static bool captured_geometry(void)
{ return !strncmp(testcase,"captured-BHI-only",sizeof("captured-BHI-only")-1); }
static bool bhie_checked(void)
{ return registers[BHIEOFF/4]?bhie_reads==0x3ff:bhie_reads==0; }
static struct pci_dev *to_pci_dev(struct device *d) { return &endpoint; }
static u32 readl(void *address)
{
 mmio_reads++;
 size_t offset=(char *)address-(char *)registers;
 assert(offset<active_bar_len&&!(offset&3));
 if(!registers[BHIEOFF/4]){
  bool allowed=offset==MHIREGLEN||offset==BHIOFF||offset==BHIEOFF||offset==MHICTRL||offset==MHISTATUS;
  allowed|=offset>=CCABAP_LOWER&&offset<=CRCBAP_HIGHER;
  allowed|=offset==bhi_base+BHI_EXECENV||offset==bhi_base+BHI_IMGTXDB;
  for(unsigned i=0;i<ARRAY_SIZE(metadata_offsets);i++)allowed|=offset==bhi_base+metadata_offsets[i];
  assert(allowed); /* No base+0 fallback access to an unadvertised BHIE bank. */
 }
 if(!doorbells&&offset==MHISTATUS)initial_status_read=true;
 for(unsigned i=0;i<ARRAY_SIZE(bhie_offsets);i++)
  if(offset==0x800+bhie_offsets[i])bhie_reads|=1U<<i;
 for(unsigned i=0;i<ARRAY_SIZE(metadata_offsets);i++)
  if(offset==bhi_base+metadata_offsets[i]&&(metadata_writes&(1U<<i)))metadata_reads|=1U<<i;
 if(doorbells){
  if(offset==bhi_base+BHI_STATUS){
   if(is("transfer-timeout"))return 0;
   if(is("transfer-invalid"))return U32_MAX;
   return (is("transfer-error")?3U:is("transfer-reserved")?1U:2U)<<30;
  }
  if(offset==bhi_base+BHI_EXECENV)return is("unexpected-EE")?2U:1U;
  if(offset==MHISTATUS)return is("ready-timeout")?0:is("syserr")?4:0x101;
 }
 return registers[offset/4];
}
static void writel(u32 value,void *address)
{
 size_t offset=(char *)address-(char *)registers;
 assert(offset<active_bar_len&&!(offset&3));
 assert(offset!=MHICTRL);
 assert(offset<0x800||offset>=0x800+BHIE_RXVECSTATUS_OFFS+4);
 if(offset>=CCABAP_LOWER&&offset<=CRCBAP_HIGHER){
  assert(!value&&!grants);context_zeroes++;
  if(is("stale-context"))return;
 }else if(offset==bhi_base+BHI_IMGTXDB){
  assert(dma_enabled&&dma_ordered&&value==7&&context_zeroes==6);doorbells++;
#ifdef BOOTSTRAP_COMPOSED
  assert(command&PCI_COMMAND_MASTER);
#endif
 }else other_writes++;
 for(unsigned i=0;i<ARRAY_SIZE(metadata_offsets);i++)
  if(offset==bhi_base+metadata_offsets[i]){metadata_writes|=1U<<i;metadata_reads&=~(1U<<i);}
 if((is("metadata-ignored")&&offset==bhi_base+BHI_IMGSIZE)||
    (is("partial-address")&&offset==bhi_base+BHI_IMGADDR_LOW))return;
 registers[offset/4]=value;
}
static void usleep_range(unsigned low,unsigned high) { assert(low==10000&&high==12000); }
static void composed_before_master(void)
{
 assert(initial_status_read&&bhie_checked()&&context_zeroes==6);
 /* MASTER cannot be granted until every BHI metadata write was read back. */
 assert(metadata_writes==0x1f&&metadata_reads==0x1f);
 assert(registers[(bhi_base+BHI_INTVEC)/4]==0&&registers[(bhi_base+BHI_STATUS)/4]==0);
 assert(registers[(bhi_base+BHI_IMGADDR_HIGH)/4]==0&&registers[(bhi_base+BHI_IMGADDR_LOW)/4]==0x22000000);
 assert(registers[(bhi_base+BHI_IMGSIZE)/4]==64);
 grants++;dma_enabled=true;
}
#ifndef BOOTSTRAP_COMPOSED
static int qcom_pcie_retained_bhi_prepare(struct pci_dev *p,const void *data,size_t size,dma_addr_t *dma)
{ assert(initial_status_read&&bhie_checked());preparations++;if(is("buffer-failure"))return -ENOMEM;*dma=is("dma-range")?UINT64_C(0x100000000):0x22000000;return 0; }
static int qcom_pcie_retained_bhi_dma(struct pci_dev *p,bool enable)
{ assert(enable&&preparations==1);composed_before_master();if(is("grant-failure"))return -EIO;return 0; }
#endif
/* BOOTSTRAP TRANSFER CODE */
#ifndef BOOTSTRAP_COMPOSED
static void check_layout(struct mhi_pci_device *p,int ret)
{
 const char *guard=NULL;unsigned expected_mask=0;
 if(is("short-BAR"))guard="bar-register-window";
 else if(is("short-registers")||is("short-BHIE-window")||is("oversize-registers")||is("invalid-registers")){guard="mhi-register-length";expected_mask=1;}
 else if(is("bad-BHI")||is("unaligned-BHI")||is("BHI-inside-registers")){guard="bhi-window";expected_mask=3;}
 else if(is("bad-BHIE")||is("invalid-BHIE")||is("unaligned-BHIE")||is("absent-BHIE-requires-fbc")||is("absent-BHIE-requires-rddm")||is("absent-BHIE-requires-segments")||is("overlap-BHIE")||is("BHIE-inside-registers")){guard="bhie-window";expected_mask=7;}
 if(!guard){assert(!layout_logs);return;}
 char actual[64];unsigned mask,length,bhi,bhie;unsigned long long bar;
 assert(layout_logs==1&&ret==-ERANGE&&p->retained_bhi_stage==4);
 assert(sscanf(layout_log,"[retained-bhi-layout] guard=%63s bar_bytes=%llu sampled=%x mhi_reglen=%x bhi_off=%x bhie_off=%x",actual,&bar,&mask,&length,&bhi,&bhie)==6);
 assert(!strcmp(actual,guard)&&bar==p->mhi_cntrl.reg_len&&mask==expected_mask);
 assert(length==((mask&1)?registers[MHIREGLEN/4]:0));
 assert(bhi==((mask&2)?registers[BHIOFF/4]:0));
 assert(bhie==((mask&4)?registers[BHIEOFF/4]:0));
 unsigned reads=(!!(mask&1))+(!!(mask&2))+(!!(mask&4));
 assert(mmio_reads==reads&&layout_log_reads==reads);
 assert(!preparations&&!grants&&!doorbells&&!context_zeroes&&!other_writes);
}
int main(int argc,char **argv)
{
 static const unsigned char image[64]={1};struct firmware fw={image,sizeof(image)};
 struct mhi_pci_device p={.mhi_cntrl={.regs=registers,.reg_len=sizeof(registers),.cntrl_dev=&endpoint.dev}};
 assert(argc==2);testcase=argv[1];registers[MHIREGLEN/4]=0x100;registers[BHIOFF/4]=0x400;registers[BHIEOFF/4]=0x800;
 if(captured_geometry()){p.mhi_cntrl.reg_len=4096;bhi_base=0x100;registers[BHIOFF/4]=bhi_base;registers[BHIEOFF/4]=0;}
 active_bar_len=p.mhi_cntrl.reg_len;
 for(unsigned offset=CCABAP_LOWER;offset<=CRCBAP_HIGHER;offset+=4)registers[offset/4]=0x4444;
 if(is("short-BAR"))p.mhi_cntrl.reg_len=CRCBAP_HIGHER;
 if(is("short-registers"))registers[MHIREGLEN/4]=CRCBAP_HIGHER;
 if(is("oversize-registers"))registers[MHIREGLEN/4]=sizeof(registers)+4;
 if(is("invalid-registers"))registers[MHIREGLEN/4]=U32_MAX;
 if(is("bad-BHI"))registers[BHIOFF/4]=sizeof(registers)-BHI_STATUS;
 if(is("unaligned-BHI"))registers[BHIOFF/4]=0x401;
 if(is("BHI-inside-registers"))registers[MHIREGLEN/4]=0x500;
 if(is("bad-BHIE"))registers[BHIEOFF/4]=sizeof(registers)-BHIE_RXVECSTATUS_OFFS;
 if(is("invalid-BHIE"))registers[BHIEOFF/4]=U32_MAX;
 if(is("unaligned-BHIE"))registers[BHIEOFF/4]=0x801;
 if(is("absent-BHIE"))registers[BHIEOFF/4]=0;
 if(is("absent-BHIE-requires-fbc")){registers[BHIEOFF/4]=0;p.mhi_cntrl.fbc_download=true;}
 if(is("absent-BHIE-requires-rddm")){registers[BHIEOFF/4]=0;p.mhi_cntrl.rddm_size=64;}
 if(is("absent-BHIE-requires-segments")){registers[BHIEOFF/4]=0;p.mhi_cntrl.seg_len=64;}
 if(is("overlap-BHIE"))registers[BHIEOFF/4]=0x400;
 if(is("BHIE-inside-registers")){registers[MHIREGLEN/4]=0x200;registers[BHIEOFF/4]=0x100;}
 if(is("short-BHIE-window"))p.mhi_cntrl.reg_len=0x74;
 if(is("wrong-EE"))registers[(bhi_base+BHI_EXECENV)/4]=2;
 if(is("pre-reset"))registers[MHICTRL/4]=MHICTRL_RESET_MASK;
 if(is("pre-invalid-status"))registers[MHISTATUS/4]=U32_MAX;
 if(is("pre-syserr"))registers[MHISTATUS/4]=MHISTATUS_SYSERR_MASK;
 if(is("pre-ready-bit"))registers[MHISTATUS/4]=MHISTATUS_READY_MASK;
 if(is("pre-ready-state"))registers[MHISTATUS/4]=MHI_STATE_READY<<8;
 if(is("pre-M0"))registers[MHISTATUS/4]=2U<<8;
 if(is("stale-status"))registers[(bhi_base+BHI_STATUS)/4]=3U<<30;
 if(is("stale-doorbell"))registers[(bhi_base+BHI_IMGTXDB)/4]=1;
 for(unsigned i=0;i<ARRAY_SIZE(bhie_offsets);i++)
  if(is(bhie_cases[i]))registers[(0x800+bhie_offsets[i])/4]=1;
 int ret=mhi_pci_retained_bhi_transfer(&p,&fw);
 assert((ret==0)==(is("success")||is("captured-BHI-only")||is("absent-BHIE")));
 check_layout(&p,ret);
 assert(doorbells<=1&&preparations<=1&&grants<=1);
 if(!ret)assert(p.retained_bhi_complete&&p.retained_ready_seen&&doorbells==1);
 if(is("transfer-timeout"))assert(p.retained_bhi_polls==200&&!p.retained_ready_seen);
 if(is("ready-timeout"))assert(p.retained_ready_polls==200&&p.retained_bhi_complete);
 if(is("stale-context")||is("pre-reset")||is("stale-status")||is("stale-doorbell"))assert(!preparations&&!grants&&!doorbells);
 if(layout_logs||!strncmp(testcase,"stale-BHIE",10)||is("wrong-EE")||is("pre-syserr")||!strncmp(testcase,"pre-",4)||is("BHI-inside-registers"))assert(!preparations&&!grants&&!doorbells&&!context_zeroes&&!other_writes);
 if(is("grant-failure"))assert(p.retained_bhi_prepared&&p.retained_bhi_grant_attempted&&!doorbells);
 printf("PASS: BHI-transfer-%s\n",testcase);return 0;
}
#endif
