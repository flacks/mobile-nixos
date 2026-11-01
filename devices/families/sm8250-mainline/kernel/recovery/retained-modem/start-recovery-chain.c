/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Real startup/failure/PM/action/retirement policy chain. MMIO, core allocation,
 * physical reset and old-user/destructor peers are explicit boundary assumptions.
 */
int main(int argc, char **argv)
{
    REQUIRE(argc==2);const char *scenario=argv[1];
    bool pending=!strcmp(scenario,"pending")||!strcmp(scenario,"bhi");
    bool pre_effect=!strcmp(scenario,"pre-effect");
    bool ambiguous=!strcmp(scenario,"ambiguous");
    mode=!strcmp(scenario,"prepare")?"prepare-fails":
         !strcmp(scenario,"readback")?"master-readback-fails":pending?"success":"async-fails";
    struct mhi_device md={.dev.registered=true};
    struct mhi_pci_device p={.mhi_cntrl={.cntrl_dev=&endpoint.dev,.mhi_dev=&md,
        .embedded_sbl=true,.recovery=&runtime,.regs=endpoint_registers},.info=&mhi_embedded_sdx55_info,
        .pci_state=&endpoint,.retained_owned=true,.recovery_handoff_generation=2};
    active_owner=&p;endpoint.dev.driver=&mhi_pci_driver.driver;endpoint.dev.data=&p;
    REQUIRE(!mhi_recovery_init(&runtime.epoch,&endpoint.dev,&domain));
    runtime.context_generation=runtime.epoch.source_generation=runtime.retired_generation=runtime.joined_generation=1;
    runtime.epoch.generation=2;runtime.epoch.phase=MHI_RECOVERY_OLD_RETIRED;
    runtime.epoch.effect_consumed=runtime.epoch.dma_fenced=runtime.epoch.retirement_verified=runtime.epoch.old_retired=true;
    runtime.core_registered=runtime.irqs_registered=true;
    runtime.blocked=runtime.draining=runtime.users_drained=true;runtime.request=notify;
    runtime.power_up_generation=1;
    runtime.witness=(struct mhi_recovery_witness){.endpoint=&endpoint.dev,.domain=&domain,
        .generation=2,.source_generation=1,.reset_asserted=true,.reset_hold_complete=true,
        .link_restored=true,.master_clear=true,.pbl_fresh=true,.contexts_cleared=true,.callbacks_drained=true};
    int start_result=mhi_pci_recovery_start(&p,2);
    unsigned first_grants=grants,first_prepares=prepares,first_startups=startups;
    if(pending){
        REQUIRE(!start_result&&runtime.epoch.phase==MHI_RECOVERY_STARTING);
        REQUIRE(!mhi_recovery_request_generation(&p.mhi_cntrl,2));
        if(!strcmp(scenario,"bhi")){
            runtime.bhi.image=(void*)&p;runtime.bhi.generation=2;runtime.bhi.inflight=true;
        }
    }else{
        REQUIRE(start_result<0&&runtime.epoch.phase==MHI_RECOVERY_START_FAILED&&p.recovery_pm_held==3);
        REQUIRE(mhi_pci_recovery_start(&p,2)==start_result);
        REQUIRE(grants==first_grants&&prepares==first_prepares&&startups==first_startups&&pm_gets==3);
    }
    REQUIRE(runtime.context_generation==2&&runtime.epoch.generation==2&&runtime.epoch.source_generation==1);
    REQUIRE(!mhi_recovery_can_return_buffer(&runtime.epoch,2));
    transaction_old_generation=2;
    mode=pre_effect?"current-repeat-pre-effect":ambiguous?"cycle-fails":"success";injecting=true;
    int ret=mhi_pci_recovery_run(&p,2);
    if(pre_effect){
        REQUIRE(ret<0&&!resets&&begins==1&&p.recovery_pm_held==3);
        REQUIRE(runtime.epoch.phase==MHI_RECOVERY_START_FAILED&&!runtime.epoch.effect_consumed);
        mode="success";ret=mhi_pci_recovery_run(&p,2);
    }
    if(ambiguous){
        REQUIRE(ret<0&&runtime.epoch.phase==MHI_RECOVERY_UNAVAILABLE&&old_owners==1);
        REQUIRE(resets==1&&!retirements&&runtime.context_generation==2&&runtime.epoch.generation==3);
        REQUIRE(mhi_pci_recovery_run(&p,2)==-ESHUTDOWN&&resets==1&&begins==1);
        REQUIRE(p.recovery_pm_held==3&&p.mhi_cntrl.mhi_ctxt&&pm_gets-pm_puts==3);
        return 0;
    }
    REQUIRE(!ret&&resets==1&&retirements==1&&handbacks==1&&!old_owners);
    REQUIRE(runtime.context_generation==2&&runtime.epoch.source_generation==2&&runtime.epoch.generation==3);
    REQUIRE(runtime.epoch.phase==MHI_RECOVERY_OLD_RETIRED&&p.recovery_handoff_generation==3);
    REQUIRE(!p.mhi_cntrl.mhi_ctxt&&!runtime.bhi.image&&!runtime.bhi.inflight&&!p.recovery_pm_held);
    REQUIRE(!mhi_pci_recovery_run(&p,2)&&resets==1&&retirements==1);
    REQUIRE(mhi_pci_recovery_start(&p,2)==-ESTALE);
    REQUIRE(grants==first_grants&&prepares==first_prepares&&startups==first_startups);
    baseline();
    /* Reset per-start peer counters only; all real generation, PM/ref and
     * reset/retirement counters remain cumulative across the complete chain.
     */
    prepares=grants=startups=polls=0;active_start_generation=3;mode="success";
    REQUIRE(!mhi_pci_recovery_start(&p,3));
    REQUIRE(prepares==1&&grants==1&&startups==1&&polls==1);
    REQUIRE(runtime.context_generation==3&&runtime.epoch.generation==3&&runtime.epoch.source_generation==2);
    REQUIRE(runtime.power_up_generation==3&&!runtime.blocked&&!p.retained_owned);
    REQUIRE(mhi_recovery_request_generation(&p.mhi_cntrl,2)==-ESTALE);
    REQUIRE(!runtime.blocked);
    p.mhi_cntrl.ee=MHI_EE_AMSS;p.mhi_cntrl.pm_state=MHI_PM_M0;p.mhi_cntrl.mission_mode_done=true;
    REQUIRE(!mhi_recovery_mission_ready(&p.mhi_cntrl,3));
    REQUIRE(runtime.epoch.phase==MHI_RECOVERY_TRANSPORT_READY);
    REQUIRE(resets==1&&retirements==1&&handbacks==1&&pm_gets==pm_puts&&dev_gets==dev_puts);
    REQUIRE(!mhi_pci_recovery_start(&p,3)&&grants==1&&startups==1);
    baseline();REQUIRE(!runtime.operations.unused);
    printf("PASS: actual startup/recovery chain %s\n",scenario);return 0;
}
