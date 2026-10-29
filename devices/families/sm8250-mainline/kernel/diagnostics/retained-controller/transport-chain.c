/* SPDX-License-Identifier: GPL-2.0-only */
/* Real QCOM keeper, grant, revoke, abort plus PCI/BHI/core in one execution.
 * Author: Jean Lucas <jean@4ray.co>.
 */
/* CHAIN SETUP */
 static struct pci_ops ops={map_bus};
 host.data=&pcie;
 pcie=(struct qcom_pcie){.retained_owned=true,.retained_config_valid=true,
  .retained_core_on=true,.retained_phy_on=true,.retained_endpoint=&endpoint,
  .retained_root=&root,.retained_domain=&domain,.retained_endpoint_ops=&ops};
 if(is("core-fails"))hardware.bad_ack=2;
 bool attempted=false;int ret=mhi_pci_retained_bootstrap_run(&p,&attempted);
 assert(attempted&&retained_diagnostic_consumed&&controller_calls==1&&irq_depth==1&&module_refs==1);
 assert(grant_calls==1&&revoke_calls==1&&abort_calls==1&&bhi_calls==1);
 assert(pcie.retained_bhi&&pcie.retained_bhi->published&&pcie.retained_bhi->grant_attempted);
 assert(bhi_allocations==1&&!bhi_frees&&group_refs==1&&device_refs==1&&domain_users==2);
 assert(pcie.retained_bhi->device==&endpoint.dev&&pcie.retained_domain==&domain&&active_domain==&domain);
 assert(!pcie.retained_config_valid&&fenced);
 bool grant_failed=is("grant-ignored")||is("grant-readback-invalid");
 if(grant_failed){
  assert(ret==-EIO&&!p.retained_bhi_submitted&&!p.retained_bhi_complete&&!alloc_calls&&!live_count());
  assert(!p.retained_transport_result.contexts_allocated&&!hardware.m0_requests);
 }else{
  assert(p.retained_bhi_complete&&p.retained_transport_result.contexts_retained&&p.retained_transport_result.contexts_published);
  assert(p.mhi_cntrl.diagnostic_context_retained&&live_count()==11&&!dma_frees&&!heap_frees);
  assert(p.retained_transport_result.m0_event==!is("core-fails"));
  assert((ret==0)==is("success"));
 }
 bool revoke_failed=is("revoke-ignored")||is("revoke-readback-invalid")||is("revoke-abort-fails")||is("revoke-abort-ignored")||is("grant-readback-invalid");
 bool abort_failed=is("abort-fails")||is("revoke-abort-fails")||is("revoke-abort-ignored");
 assert(p.retained_bhi_revoke_result==(revoke_failed?-EIO:0));
 assert(p.retained_abort_result==(abort_failed?-EIO:0));
 assert(master==is("revoke-abort-ignored"));
 char text[4096];unsigned reads=hardware_reads;
 assert(retained_transport_once_show(&endpoint.dev,NULL,text)>0&&hardware_reads==reads);
 assert(strstr(text,"clients_available=0 terminal_quarantine=1"));
 /* Process-only fixture disposal after every ownership assertion, not a driver
  * teardown: the actual diagnostic retains all of these until reboot. */
 for(unsigned i=0;i<32;i++)if(allocations[i].live)free(allocations[i].ptr);
 free(pcie.retained_bhi->image);free(pcie.retained_bhi);
 printf("PASS: retained-whole-chain-%s\n",testcase);return 0;
}
