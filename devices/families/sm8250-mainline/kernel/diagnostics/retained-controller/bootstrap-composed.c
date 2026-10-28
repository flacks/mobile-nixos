/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual transfer + controller ownership/grant/revoke, with one hardware model. */
int main(int argc,char **argv)
{
 static const unsigned char image[64]={1,2,3};
 static struct pci_ops ops={map_bus};
 struct firmware fw={image,sizeof(image)};
 struct mhi_pci_device p={.mhi_cntrl={.regs=registers,.reg_len=sizeof(registers),.cntrl_dev=&endpoint.dev}};
 assert(argc==2);testcase=argv[1];host.data=&pcie;
 pcie=(struct qcom_pcie){.retained_owned=true,.retained_config_valid=true,
  .retained_core_on=true,.retained_phy_on=true,.retained_endpoint=&endpoint,
  .retained_root=&root,.retained_domain=&domain,.retained_endpoint_ops=&ops};
 registers[MHIREGLEN/4]=0x100;registers[BHIOFF/4]=0x400;registers[BHIEOFF/4]=0x800;
 for(unsigned offset=CCABAP_LOWER;offset<=CRCBAP_HIGHER;offset+=4)registers[offset/4]=0x4444;
 if(is("stale-BHIE"))registers[(0x800+BHIE_RXVECADDR_LOW_OFFS)/4]=0x33000000;
 int ret=mhi_pci_retained_bhi_transfer(&p,&fw);
 bool transfer_ok=is("success")||is("revoke-ignored");
 assert((ret==0)==transfer_ok);
 if(is("stale-BHIE")){
  assert(!allocations&&!private_writes&&!pcie.retained_bhi&&domain_users==1);
  goto done;
 }
 if(is("dma-oom")){
  assert(!allocations&&!private_writes&&!pcie.retained_bhi&&domain_users==1&&!group_refs&&!device_refs);
  goto done;
 }
 assert(p.retained_bhi_prepared&&pcie.retained_bhi&&pcie.retained_bhi->published);
 assert(allocations==1&&!frees&&domain_users==2&&group_refs==1&&device_refs==1);
 assert(!memcmp(pcie.retained_bhi->image,image,sizeof(image)));
 if(is("partial-address")||is("metadata-ignored"))assert(!grants&&!doorbells&&!p.retained_bhi_grant_attempted);
 if(is("enable-ignored")||is("readback-invalid"))assert(grants==1&&!doorbells&&p.retained_bhi_grant_attempted);
 if(transfer_ok)assert(grants==1&&doorbells==1&&p.retained_bhi_complete&&p.retained_ready_seen);
 int revoke=qcom_pcie_retained_bhi_dma(&endpoint,false);
 assert((revoke==0)==!(is("revoke-ignored")||is("readback-invalid")));
 if(!revoke)assert(!(command&PCI_COMMAND_MASTER));
 /* A failed/ambiguous revoke still retains the original published DMA object. */
 assert(fenced&&allocations==1&&!frees&&domain_users==2&&group_refs==1&&device_refs==1);
 assert(pcie.retained_bhi->published&&!memcmp(pcie.retained_bhi->image,image,sizeof(image)));
done:
 printf("PASS: composed-bootstrap-%s\n",testcase);return 0;
}
