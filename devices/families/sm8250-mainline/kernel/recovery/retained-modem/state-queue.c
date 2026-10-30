/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Jean Lucas <jean@4ray.co> */
/* Uses the same concurrent SRCU primitives as runtime-lifetime.c. */
#include <stddef.h>
/* ACTUAL_POLICY_HEADER */
/* ACTUAL_RUNTIME_HEADER */
/* ACTUAL_QUEUE_TYPES */
#define GFP_ATOMIC 1
static struct mhi_controller c;
static struct mhi_recovery_runtime r;
static const char *mode;
static atomic_int alloc_attempts,allocations,frees,queue_entered,release_queue;
static atomic_int enqueue_finished,detach_finished,cancelled;
static int enqueue_result;
static int readers(void)
{
    REQUIRE(!pthread_mutex_lock(&r.operations.lock));int n=r.operations.readers;
    REQUIRE(!pthread_mutex_unlock(&r.operations.lock));return n;
}
static void lease_live(void) { REQUIRE(!c.recovery || readers()>0); }
static void *queue_allocate(size_t size,int flags)
{
    lease_live();REQUIRE(size==sizeof(struct state_transition) && flags==GFP_ATOMIC);
    alloc_attempts++;
    if(!strcmp(mode,"allocation-fails"))return NULL;
    void *p=calloc(1,size);REQUIRE(p);allocations++;
    if(!strcmp(mode,"close-during-allocation")) {
        WRITE_ONCE(r.detached,true);WRITE_ONCE(r.blocked,true);
    }
    return p;
}
#define kmalloc_obj(object,flags) queue_allocate(sizeof(object),flags)
static void queue_free(void *ptr) { lease_live();REQUIRE(ptr);frees++;free(ptr); }
#define kfree(ptr) queue_free(ptr)
static void list_add_tail(struct list_head *node,struct list_head *head)
{ REQUIRE(!head->next);head->next=node; }
static bool queue_work(void *workqueue,struct work_struct *work)
{
    lease_live();REQUIRE(workqueue==&c && work==&c.st_worker && !cancelled);
    queue_entered=1;
    while(!strcmp(mode,"held-enqueue") && !atomic_load(&release_queue))usleep(1000);
    REQUIRE(!cancelled);return true;
}
/* ACTUAL_OPERATIONS */
/* ACTUAL_ENQUEUE */
static void await(atomic_int *value)
{ for(int i=0;i<1000&&!atomic_load(value);i++)usleep(1000);REQUIRE(atomic_load(value)); }
static void *enqueue_thread(void *unused)
{ (void)unused;enqueue_result=mhi_queue_state_transition(&c,DEV_ST_TRANSITION_READY);enqueue_finished=1;return NULL; }
static void *detach_thread(void *unused)
{ (void)unused;REQUIRE(!mhi_recovery_detach(&c));detach_finished=1;return NULL; }
int main(int argc,char **argv)
{
    REQUIRE(argc==2);mode=argv[1];c.recovery=&r;c.hiprio_wq=&c;
    REQUIRE(!init_srcu_struct(&r.operations));spin_lock_init(&r.lock);spin_lock_init(&c.transition_lock);
    if(!strcmp(mode,"legacy"))c.recovery=NULL;
    if(!strcmp(mode,"blocked"))WRITE_ONCE(r.blocked,true);
    if(!strcmp(mode,"detached"))REQUIRE(!mhi_recovery_detach(&c));
    if(!strcmp(mode,"held-enqueue")) {
        pthread_t enqueuer,detacher;
        REQUIRE(!pthread_create(&enqueuer,NULL,enqueue_thread,NULL));await(&queue_entered);
        REQUIRE(!pthread_create(&detacher,NULL,detach_thread,NULL));
        for(int i=0;i<1000&&!READ_ONCE(r.detached);i++)usleep(1000);
        REQUIRE(READ_ONCE(r.detached));usleep(20000);
        REQUIRE(!detach_finished && !enqueue_finished && readers()==1);
        REQUIRE(mhi_queue_state_transition(&c,DEV_ST_TRANSITION_READY)==-ESHUTDOWN);
        REQUIRE(alloc_attempts==1);release_queue=1;
        REQUIRE(!pthread_join(enqueuer,NULL) && !pthread_join(detacher,NULL));
        REQUIRE(!enqueue_result && detach_finished && allocations==1 && !frees);
        cancelled=1;
        REQUIRE(mhi_queue_state_transition(&c,DEV_ST_TRANSITION_READY)==-ESHUTDOWN && alloc_attempts==1);
        REQUIRE(!r.epoch.dma_fenced && !r.retired_generation);
    } else {
        int ret=mhi_queue_state_transition(&c,DEV_ST_TRANSITION_READY);
        if(!strcmp(mode,"detached"))REQUIRE(ret==-ESHUTDOWN && !alloc_attempts && !queue_entered);
        else if(!strcmp(mode,"allocation-fails"))REQUIRE(ret==-ENOMEM && alloc_attempts==1 && !allocations && !queue_entered);
        else if(!strcmp(mode,"blocked")||!strcmp(mode,"close-during-allocation"))
            REQUIRE(ret==-ESHUTDOWN && allocations==1 && frees==1 && !queue_entered && !c.transition_list.next);
        else REQUIRE(!ret && allocations==1 && !frees && queue_entered);
    }
    REQUIRE(!readers() && !spin_depth);
    /* No kernel worker is modeled here. Dispose its host-only queued item. */
    if(c.transition_list.next)free((char *)c.transition_list.next - offsetof(struct state_transition,node));
    cleanup_srcu_struct(&r.operations);
    REQUIRE(!pthread_mutex_destroy(&r.lock) && !pthread_mutex_destroy(&c.transition_lock));
    return 0;
}
