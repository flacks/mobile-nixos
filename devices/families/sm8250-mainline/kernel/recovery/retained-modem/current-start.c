/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Actual metadata validators and failure transition, no hardware leaves. */
/* ACTUAL_FUNCTIONS */
int main(int argc, char **argv)
{
    struct mhi_device md = { .dev.registered = true };
    struct mhi_pci_device p = { .mhi_cntrl = { .cntrl_dev=&endpoint.dev,
        .mhi_dev=&md, .recovery=&runtime }, .recovery_start_result=-EINPROGRESS };
    REQUIRE(argc == 2); mode=argv[1];
    bool initial=!strncmp(mode,"initial-",8);
    u64 generation=initial?1:2;
    REQUIRE(!mhi_recovery_init(&runtime.epoch,&endpoint.dev,&domain));
    runtime.context_generation=runtime.epoch.generation=generation;
    p.recovery_start_generation=generation;
    runtime.core_registered=runtime.irqs_registered=true;
    runtime.blocked=runtime.requested=true;
    runtime.power_up_generation=generation;
    if(!initial){
        runtime.epoch.phase=MHI_RECOVERY_STARTING;
        runtime.epoch.source_generation=runtime.retired_generation=runtime.joined_generation=1;
        runtime.epoch.effect_consumed=runtime.epoch.dma_fenced=runtime.epoch.retirement_verified=runtime.epoch.old_retired=true;
        p.recovery_handoff_generation=2;
        runtime.witness=(struct mhi_recovery_witness){.endpoint=&endpoint.dev,.domain=&domain,
            .generation=2,.source_generation=1,.reset_asserted=true,.reset_hold_complete=true,
            .link_restored=true,.master_clear=true,.pbl_fresh=true,.contexts_cleared=true,.callbacks_drained=true};
    }
    if(strstr(mode,"unclaimed"))runtime.power_up_generation=0;
    if(is("restart-prior-claim"))runtime.power_up_generation=1;
    if(is("disabled"))p.mhi_cntrl.recovery=NULL;
    if(is("detached"))runtime.detached=true;
    if(is("initializing"))runtime.initializing=true;
    if(is("missing-core"))runtime.core_registered=false;
    if(is("missing-irqs"))runtime.irqs_registered=false;
    if(is("not-opened"))runtime.context_generation=1;
    if(is("stale-completion"))generation=1;
    if(is("stale-start-decision"))p.recovery_start_generation=1;
    if(is("foreign-endpoint"))runtime.epoch.endpoint=&root.dev;
    if(is("missing-domain"))runtime.epoch.domain=NULL;
    if(is("future-claim"))runtime.power_up_generation=3;
    if(is("initial-prior-receipt"))runtime.witness.generation=2;
    if(is("initial-prior-retirement"))runtime.retired_generation=1;
    if(is("missing-source"))runtime.epoch.source_generation=0;
    if(is("missing-effect"))runtime.epoch.effect_consumed=false;
    if(is("missing-dma-fence"))runtime.epoch.dma_fenced=false;
    if(is("missing-verification"))runtime.epoch.retirement_verified=false;
    if(is("missing-retirement"))runtime.epoch.old_retired=false;
    if(is("missing-destructor"))runtime.retired_generation=0;
    if(is("missing-join"))runtime.joined_generation=0;
    if(is("missing-handoff"))p.recovery_handoff_generation=0;
    if(is("witness-endpoint"))runtime.witness.endpoint=&root.dev;
    if(is("witness-domain"))runtime.witness.domain=&foreign;
    if(is("witness-current"))runtime.witness.generation=3;
    if(is("witness-source"))runtime.witness.source_generation=0;
    if(is("witness-reset"))runtime.witness.reset_asserted=false;
    if(is("witness-hold"))runtime.witness.reset_hold_complete=false;
    if(is("witness-link"))runtime.witness.link_restored=false;
    if(is("witness-master"))runtime.witness.master_clear=false;
    if(is("witness-pbl"))runtime.witness.pbl_fresh=false;
    if(is("witness-contexts"))runtime.witness.contexts_cleared=false;
    if(is("witness-callbacks"))runtime.witness.callbacks_drained=false;
    if(is("not-blocked"))runtime.blocked=false;
    if(is("not-requested"))runtime.requested=false;
    if(is("wrong-phase"))runtime.epoch.phase=MHI_RECOVERY_RESETTING;
    if(is("irq-still-enabled"))runtime.irqs_enabled=true;
    if(is("bhi-current")||is("bhi-stale")){
        runtime.bhi.image=(void*)&p;runtime.bhi.inflight=true;
        runtime.bhi.generation=is("bhi-current")?2:1;
    }
    bool retry_case=strstr(mode,"pre-effect")||!strncmp(mode,"retry-",6);
    if(retry_case){
        REQUIRE(!mhi_recovery_start_failed(&runtime.epoch,generation));
        REQUIRE(!mhi_recovery_admit(&runtime.epoch,generation));
        mhi_recovery_abort(&runtime.epoch);
        p.recovery_handoff_generation=0;p.recovery_result=-EINVAL;
        p.recovery_abort_result=-ENODATA;p.recovery_attempted=false;
        if(is("retry-consumed"))runtime.epoch.effect_consumed=true;
        if(is("retry-in-progress"))p.recovery_result=-EINPROGRESS;
        if(is("retry-success"))p.recovery_result=0;
        if(is("retry-unknown-abort"))p.recovery_abort_result=0;
        if(is("retry-controller-attempted"))p.recovery_attempted=true;
        if(is("retry-wrong-origin"))runtime.epoch.origin_phase=MHI_RECOVERY_TRANSPORT_READY;
        if(is("retry-wrong-source"))runtime.epoch.source_generation=1;
    }
    bool accepted=is("initial-claimed")||is("initial-unclaimed")||is("restart-claimed")||
        is("restart-unclaimed")||is("restart-prior-claim")||is("irq-still-enabled")||is("bhi-current")||
        is("initial-pre-effect")||is("restart-pre-effect");
    bool shape_only=is("not-blocked")||is("not-requested")||is("wrong-phase");
    retained_diagnostic_lock.held=true;
    unsigned long flags;
    spin_lock_irqsave(&runtime.lock,flags);
    REQUIRE(mhi_pci_recovery_current_start(&p,generation)==(accepted||shape_only));
    spin_unlock_irqrestore(&runtime.lock,flags);
    struct mhi_recovery_witness witness=runtime.witness;
    struct mhi_recovery_epoch before=runtime.epoch;
    bool stale=is("stale-completion")||is("stale-start-decision")||is("disabled");
    mhi_pci_recovery_record_start_failure(&p,generation,-EIO);
    if(stale){
        REQUIRE(p.recovery_start_result==-EINPROGRESS);
        REQUIRE(!memcmp(&before,&runtime.epoch,sizeof(before)));
    }else{
        REQUIRE(p.recovery_start_result==-EIO);
        REQUIRE(runtime.epoch.phase==(accepted?MHI_RECOVERY_START_FAILED:MHI_RECOVERY_UNAVAILABLE));
    }
    REQUIRE(runtime.epoch.generation==before.generation&&runtime.epoch.source_generation==before.source_generation);
    REQUIRE(runtime.epoch.effect_consumed==before.effect_consumed&&runtime.epoch.dma_fenced==before.dma_fenced);
    REQUIRE(runtime.epoch.old_retired==before.old_retired&&runtime.epoch.retirement_verified==before.retirement_verified);
    REQUIRE(!memcmp(&witness,&runtime.witness,sizeof(witness)));
    REQUIRE(!pm_gets&&!pm_puts&&!disables&&!enables&&!dev_gets&&!dev_puts&&!spin_owner);
    printf("PASS: actual current-start qualification %s\n",mode);return 0;
}
