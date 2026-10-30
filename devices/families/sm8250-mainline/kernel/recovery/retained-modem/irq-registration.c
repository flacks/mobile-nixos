/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
typedef int irqreturn_t;
/* ACTUAL_IRQ_DECLARATIONS */
#define IRQF_SHARED 1
#define IRQF_NO_SUSPEND 2
#define dev_err(dev,...) ((void)(dev))
#define lockdep_assert_held(m) ((void)(m))
static void mutex_lock(struct mutex *m) { REQUIRE(!pthread_mutex_lock(&m->lock)); }
static void mutex_unlock(struct mutex *m) { REQUIRE(!pthread_mutex_unlock(&m->lock)); }
static struct mhi_controller c;
static struct mhi_recovery_runtime r;
static struct mhi_event events[3];
static const char *mode;
static int vectors[4]={0,1,2,3};
static bool owners[4];
static int depths[4];
static atomic_int requests,frees,enables,disables,kills;
static atomic_int enable_entered,release_enable,detach_done;
static bool is(const char *name) { return !strcmp(mode,name); }
static int readers(void)
{
    REQUIRE(!pthread_mutex_lock(&r.operations.lock));int n=r.operations.readers;
    REQUIRE(!pthread_mutex_unlock(&r.operations.lock));return n;
}
static void admitted(void)
{ REQUIRE(!c.recovery || readers()>0 || (READ_ONCE(r.detached) && !readers())); }
irqreturn_t mhi_intvec_handler(int number,void *data) { (void)number;(void)data;return 0; }
irqreturn_t mhi_intvec_threaded_handler(int number,void *data) { (void)number;(void)data;return 0; }
irqreturn_t mhi_irq_handler(int number,void *data) { (void)number;(void)data;return 0; }
static int index_of(void *data)
{
    if(data==&c)return 0;
    for(int i=0;i<3;i++)if(data==&events[i])return i+1;
    REQUIRE(false);return -1;
}
static int request_threaded_irq(int number,irqreturn_t (*handler)(int,void *),
                               irqreturn_t (*thread)(int,void *),unsigned long flags,
                               const char *name,void *data)
{
    REQUIRE(!c.recovery || readers()>0);int index=index_of(data);
    REQUIRE(number==c.irq[index?events[index-1].irq:0] && !owners[index]);
    REQUIRE(flags==(IRQF_SHARED|IRQF_NO_SUSPEND));requests++;
    if((is("primary-fails")&&!index)||(is("event-fails")&&index==2))return -EIO;
    REQUIRE(handler==(index?mhi_irq_handler:mhi_intvec_handler));
    REQUIRE(thread==(index?NULL:mhi_intvec_threaded_handler));
    REQUIRE(!strcmp(name,index?"mhi":"bhi"));owners[index]=true;return 0;
}
#define request_irq(n,h,f,name,data) request_threaded_irq(n,h,NULL,f,name,data)
static void free_irq(int number,void *data)
{
    admitted();int index=index_of(data);
    REQUIRE(owners[index] && number==c.irq[index?events[index-1].irq:0]);
    owners[index]=false;frees++;
}
static void disable_irq(int number) { admitted();depths[number]++;disables++; }
static void enable_irq(int number)
{
    REQUIRE(!c.recovery || readers()>0);REQUIRE(depths[number]>0);depths[number]--;enables++;
    if(is("held-enable")&&!atomic_load(&enable_entered)){
        enable_entered=1;while(!atomic_load(&release_enable))usleep(1000);
    }
}
static void tasklet_kill(int *task)
{
    admitted();for(int i=0;i<3;i++)if(task==&events[i].task){
        REQUIRE(depths[c.irq[events[i].irq]]>0);kills++;return;
    }
    REQUIRE(false);
}
/* ACTUAL_FUNCTIONS */
static void *enable_thread(void *unused) { (void)unused;REQUIRE(!mhi_recovery_irq_enable(&c));return NULL; }
static void *detach_thread(void *unused) { (void)unused;mhi_deinit_free_irq(&c);detach_done=1;return NULL; }
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];c.recovery=&r;c.mhi_event=events;c.total_ev_rings=3;c.nr_irqs=4;c.irq=vectors;
    for(int i=0;i<3;i++)events[i].irq=i+1;
    REQUIRE(!init_srcu_struct(&r.operations));spin_lock_init(&r.lock);mutex_init(&r.irq_lock);
    if(is("legacy"))c.recovery=NULL;
    if(is("shared"))for(int i=0;i<3;i++)events[i].irq=0;
    if(is("offload"))events[1].offload_ev=true;
    if(is("event-out-of-range"))events[1].irq=4;
    if(!strncmp(mode,"initializing-",13)){r.initializing=true;r.blocked=true;}
    if(is("initializing-requested"))r.requested=true;
    if(is("detached-setup"))REQUIRE(!mhi_recovery_detach(&c));
    if(is("blocked-setup"))r.blocked=true;
    if(is("not-registered-enable")){
        REQUIRE(mhi_recovery_irq_enable(&c)==-ENXIO && !enables && !requests);
        goto done;
    }
    int ret=mhi_init_irq_setup(&c);
    if(is("detached-setup")||is("blocked-setup")||is("initializing-requested"))REQUIRE(ret==-ESHUTDOWN && !requests && !frees);
    else if(is("primary-fails")||is("event-fails")||is("event-out-of-range")){
        REQUIRE(ret<0 && frees==(is("primary-fails")?0:2));
        REQUIRE(!r.irqs_registered && !r.irqs_enabled);
        for(int i=0;i<4;i++)REQUIRE(!owners[i]);
        mhi_deinit_free_irq(&c);REQUIRE(frees==(is("primary-fails")?0:2));
    }else{
        int count=is("offload")?3:4;REQUIRE(!ret && requests==count);
        REQUIRE(!c.recovery || (r.irqs_registered && !r.irqs_enabled));
        if(is("duplicate-setup"))REQUIRE(mhi_init_irq_setup(&c)==-EALREADY && requests==count);
        if(is("held-token")){
            int token=mhi_recovery_operation_get(&c);REQUIRE(token>0);pthread_t detacher;
            REQUIRE(!pthread_create(&detacher,NULL,detach_thread,NULL));
            for(int i=0;i<1000&&!READ_ONCE(r.detached);i++)usleep(1000);
            REQUIRE(READ_ONCE(r.detached));usleep(20000);
            REQUIRE(!detach_done && !frees && readers()==1);
            mhi_recovery_operation_put(&c,token);REQUIRE(!pthread_join(detacher,NULL));
        }else if(is("held-enable")){
            pthread_t enabler,detacher;
            REQUIRE(!pthread_create(&enabler,NULL,enable_thread,NULL));
            for(int i=0;i<1000&&!atomic_load(&enable_entered);i++)usleep(1000);
            REQUIRE(enable_entered);
            REQUIRE(!pthread_create(&detacher,NULL,detach_thread,NULL));
            for(int i=0;i<1000&&!READ_ONCE(r.detached);i++)usleep(1000);
            REQUIRE(READ_ONCE(r.detached));
            usleep(20000);REQUIRE(!detach_done && !frees && readers()==1);release_enable=1;
            REQUIRE(!pthread_join(enabler,NULL)&&!pthread_join(detacher,NULL));
        }else{
            if(is("detach-enabled"))REQUIRE(!mhi_recovery_irq_enable(&c));
            mhi_deinit_free_irq(&c);
        }
        REQUIRE(frees==count);
        if(c.recovery){
            REQUIRE(r.detached && r.blocked && !r.irqs_registered && !r.irqs_enabled && !r.epoch.dma_fenced && !r.retired_generation);
            REQUIRE(mhi_recovery_irq_enable(&c)==-ESHUTDOWN);
            REQUIRE(mhi_recovery_irq_quiesce(&c)==-ESHUTDOWN);
            mhi_deinit_free_irq(&c);REQUIRE(frees==count);
            REQUIRE(mhi_init_irq_setup(&c)==-ESHUTDOWN && requests==count);
        }
    }
done:
    REQUIRE(!readers() && !spin_depth);cleanup_srcu_struct(&r.operations);
    REQUIRE(!pthread_mutex_destroy(&r.lock) && !pthread_mutex_destroy(&r.irq_lock.lock));
    return 0;
}
