/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>
typedef unsigned char u8;
#define U32_MAX UINT32_MAX
#define SHA256_DIGEST_SIZE 32
#define SZ_8M (8U*1024*1024)
#define THIS_MODULE NULL
#define WRITE_ONCE(a,b) ((a)=(b))
#define READ_ONCE(a) (a)
#define raw_spin_lock_irqsave(l,f) ((void)(l),(f)=0)
#define raw_spin_unlock_irqrestore(l,f) ((void)(l),(void)(f))
struct device { int unused; };
struct pci_dev { struct device dev; };
struct firmware { const unsigned char *data; size_t size; };
struct mhi_controller { struct device *cntrl_dev; int irq[1]; const char *fw_image; };
struct mhi_pci_device {
 struct mhi_controller mhi_cntrl;int retained_mmio_lock;
 bool retained_owned,retained_reset_seen,retained_ready_seen;
 bool retained_bhi_prepared,retained_bhi_grant_attempted,retained_bhi_submitted,retained_bhi_complete;
 unsigned retained_bhi_stage,retained_bhi_ee,retained_bhi_status;int retained_result,retained_abort_result,retained_bhi_revoke_result;
};
static struct pci_dev endpoint;
static bool retained_diagnostic_consumed,retained_transport;
static int mhi_pci_retained_transport_run(struct mhi_pci_device *p){abort();return -EIO;}
static unsigned retained_bhi_size=64,irqs,module_refs,controller_calls,revokes,aborts,requests,releases,hashes;
static char retained_bhi_digest[65];
static const char *testcase;
static bool is(const char *s) { return !strcmp(testcase,s); }
static struct pci_dev *to_pci_dev(struct device *d) { return &endpoint; }
static int hex2bin(u8 *out,const char *in,size_t n)
{ for(size_t i=0;i<n;i++){if(in[2*i]!='a'||in[2*i+1]!='5')return -EINVAL;out[i]=0xa5;}return 0; }
static void sha256(const u8 *data,size_t n,u8 out[32]) { hashes++;memset(out,is("wrong-hash")?0:0xa5,32); }
static int request_firmware_direct(const struct firmware **out,const char *name,struct device *dev)
{ static const u8 data[64]={1};static const struct firmware fw={data,sizeof(data)};requests++;if(is("missing-image"))return -ENOENT;*out=&fw;return 0; }
static void release_firmware(const struct firmware *f) { releases++; }
static void disable_irq(int irq) { irqs++; }
static void enable_irq(int irq) { assert(irqs);irqs--; }
static void __module_get(void *m) { module_refs++; }
static void module_put(void *m) { assert(module_refs);module_refs--; }
static unsigned terminal_logs;
static char terminal_log[512];
static void dev_info(struct device *d,const char *fmt,...)
{ va_list args;assert(d==&endpoint.dev&&!terminal_logs++);va_start(args,fmt);assert(vsnprintf(terminal_log,sizeof(terminal_log),fmt,args)>0);va_end(args); }
static int qcom_pcie_retained_diagnostic(struct pci_dev *dev,bool *attempted)
{ controller_calls++;*attempted=!is("controller-refusal");return is("controller-failure")||is("controller-refusal")?-EIO:0; }
static int mhi_pci_retained_restore(struct mhi_pci_device *p) { return is("restore-failure")?-EIO:0; }
static int mhi_pci_retained_bhi_transfer(struct mhi_pci_device *p,const struct firmware *fw)
{ p->retained_bhi_prepared=true;p->retained_bhi_grant_attempted=true;p->retained_bhi_stage=7;p->retained_bhi_submitted=true;
 if(is("transfer-failure"))return -ETIMEDOUT;
 p->retained_bhi_complete=true;p->retained_ready_seen=true;return 0; }
static int qcom_pcie_retained_bhi_dma(struct pci_dev *dev,bool enable)
{ assert(!enable&&!aborts);revokes++;return is("revoke-failure")?-EIO:0; }
static int qcom_pcie_retained_abort(struct pci_dev *dev) { aborts++;return is("abort-failure")?-EIO:0; }
/* BOOTSTRAP RUN CODE */
int main(int argc,char **argv)
{
 struct mhi_pci_device p={.retained_owned=true,.mhi_cntrl={.cntrl_dev=&endpoint.dev,.fw_image="synthetic-sbl"}};
 bool attempted=false;
 assert(argc==2);testcase=argv[1];
 for(unsigned i=0;i<32;i++){retained_bhi_digest[2*i]='a';retained_bhi_digest[2*i+1]='5';}
 if(is("unconfigured"))retained_bhi_size=0;
 if(is("wrong-size"))retained_bhi_size=63;
 if(is("wrong-digest"))retained_bhi_digest[0]='x';
 int ret=mhi_pci_retained_bootstrap_run(&p,&attempted);
 assert(p.retained_result==ret);
 bool before=is("unconfigured")||is("wrong-size")||is("wrong-digest")||is("wrong-hash")||is("missing-image");
 if(before)assert(!terminal_logs);
 else {unsigned actual;char *marker=strstr(terminal_log,"buffer_retained=");assert(terminal_logs==1&&marker);assert(sscanf(marker,"buffer_retained=%u",&actual)==1&&actual==(unsigned)p.retained_bhi_prepared);}
 if(before)assert(!attempted&&!controller_calls&&!irqs&&!module_refs&&!revokes&&!aborts&&!retained_diagnostic_consumed);
 else if(is("controller-refusal"))assert(!attempted&&controller_calls==1&&!irqs&&!module_refs&&!retained_diagnostic_consumed&&p.retained_owned);
 else{
  assert(attempted&&controller_calls==1&&irqs==1&&module_refs==1&&retained_diagnostic_consumed&&p.retained_owned);
  if(!is("controller-failure"))assert(aborts==1);
  if(!is("controller-failure")&&!is("restore-failure"))assert(revokes==1&&p.retained_bhi_prepared);
 }
 assert((ret==0)==is("success"));
 if(requests&&!is("missing-image"))assert(releases==1);
 printf("PASS: BHI-run-%s\n",testcase);return 0;
}
