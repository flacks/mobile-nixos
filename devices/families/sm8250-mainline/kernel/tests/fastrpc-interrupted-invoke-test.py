#!/usr/bin/env python3
"""Exercise production FastRPC functions; mock only their kernel dependencies.

Run against a complete kernel source directory. No phone or DSP is accessed.
"""

import argparse
import os
from pathlib import Path
import resource
import subprocess
import tempfile


def declaration(source, marker):
    start = source.index(marker)
    brace = source.index("{", start)
    depth = 0
    for end in range(brace, len(source)):
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
            if not depth:
                return source[start:end + 1]
    raise ValueError(marker)


PREFIX = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define ERESTARTSYS 512
#define HZ 100
#define FASTRPC_INIT_HANDLE 1
#define FASTRPC_CTX_MAX 256
#define GFP_KERNEL 0
#define GFP_ATOMIC 0
#define ERR_PTR(n) ((void *)(intptr_t)(n))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((intptr_t)(p))
#define dev_warn_ratelimited(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define spin_lock(p) ((void)(p))
#define spin_unlock(p) ((void)(p))
#define spin_lock_irqsave(p,f) ((void)(p), (f) = 0)
#define spin_unlock_irqrestore(p,f) ((void)(p), (void)(f))
#define dma_wmb() ((void)0)
#define dma_rmb() ((void)0)
#define container_of(p,t,m) ((t *)((char *)(p) - offsetof(t,m)))
#define kzalloc_obj(v) calloc(1, sizeof(v))
#define kzalloc_objs(v,n) calloc((n), sizeof(v))
#define kfree(p) free(p)
#define REMOTE_SCALARS_INBUFS(sc) (((sc) >> 16) & 0xff)
#define REMOTE_SCALARS_OUTBUFS(sc) (((sc) >> 8) & 0xff)
#define REMOTE_SCALARS_LENGTH(sc) (REMOTE_SCALARS_INBUFS(sc) + \
    REMOTE_SCALARS_OUTBUFS(sc) + (((sc) >> 4) & 0xf) + ((sc) & 0xf))
struct list_head { struct list_head *next, *prev; };
static void INIT_LIST_HEAD(struct list_head *h) { h->next = h->prev = h; }
static int list_empty(const struct list_head *h) { return h->next == h; }
static void list_del(struct list_head *p)
{ p->next->prev = p->prev; p->prev->next = p->next; }
static void list_del_init(struct list_head *p) { list_del(p); INIT_LIST_HEAD(p); }
static void list_add_tail(struct list_head *p, struct list_head *h)
{ p->prev = h->prev; p->next = h; h->prev->next = p; h->prev = p; }
static void list_move_tail(struct list_head *p, struct list_head *h)
{ list_del(p); list_add_tail(p, h); }
#define LIST_HEAD(name) struct list_head name = {&(name), &(name)}
#define list_entry(p,t,m) container_of(p,t,m)
#define list_for_each_entry(p,h,m) \
    for ((p) = list_entry((h)->next, __typeof__(*(p)), m); \
         &(p)->m != (h); \
         (p) = list_entry((p)->m.next, __typeof__(*(p)), m))
#define list_for_each_entry_safe(p,n,h,m) \
    for ((p) = list_entry((h)->next, __typeof__(*(p)), m), \
         (n) = list_entry((p)->m.next, __typeof__(*(p)), m); \
         &(p)->m != (h); \
         (p) = (n), (n) = list_entry((n)->m.next, __typeof__(*(n)), m))
struct pid { int nr, references; };
struct task_struct { int pid; struct pid *thread; };
static struct pid pid_a = {100, 1}, pid_b = {101, 1}, pid_reused = {100, 1};
static struct task_struct task = {100, &pid_a};
static struct task_struct *current = &task;
static struct pid *task_pid(struct task_struct *t) { return t->thread; }
static struct pid *get_pid(struct pid *p) { p->references++; return p; }
static void put_pid(struct pid *p) { if (p) { assert(p->references > 1); p->references--; } }
struct kref { int references; };
static void kref_init(struct kref *r) { r->references = 1; }
static void kref_get(struct kref *r) { assert(r->references > 0); r->references++; }
static void kref_put(struct kref *r, void (*release)(struct kref *))
{ assert(r->references > 0); if (!--r->references) release(r); }
struct completion { bool done; };
struct work_struct { void (*function)(struct work_struct *); };
#define INIT_WORK(w,f) ((w)->function = (f))
static void init_completion(struct completion *w) { w->done = false; }
struct fastrpc_msg { int unused; };
union fastrpc_remote_arg { int unused; };
struct fastrpc_buf_overlap { int unused; };
struct fastrpc_map { int unused; };
struct fastrpc_buf { struct list_head node; };
struct fastrpc_invoke_args { u64 ptr, length; int32_t fd; u32 attr; };
struct fastrpc_session_ctx { void *dev; };
struct fastrpc_channel_ctx {
    void *rpdev;
    int lock, references;
    struct list_head users, invoke_interrupted_mmaps;
    void *ctx_idr;
};
struct fastrpc_user {
    struct fastrpc_session_ctx *sctx;
    struct fastrpc_channel_ctx *cctx;
    int lock, client_id, references;
    struct list_head pending, mmaps, user;
};
struct inode { int unused; };
struct file { void *private_data; };
'''

DEPENDENCIES = r'''
static unsigned allocations, sends, copies, frees, user_frees;
static unsigned argument_copies;
static int interrupt_remaining, send_error, args_error;
static int fail_argument_copy;
static bool respond_after_interrupt, kernel_timeout;
static struct fastrpc_invoke_ctx *requests[32];
static void *kmemdup(const void *p, size_t n, int flags)
{
    (void)flags;
    if (fail_argument_copy) return NULL;
    void *q = malloc(n);
    assert(q);
    memcpy(q, p, n);
    argument_copies++;
    return q;
}
static void fastrpc_map_put(struct fastrpc_map *map) { (void)map; }
static void fastrpc_buf_free(struct fastrpc_buf *buf) { free(buf); }
static void fastrpc_user_get(struct fastrpc_user *fl) { fl->references++; }
static void fastrpc_user_put(struct fastrpc_user *fl)
{ assert(fl->references > 0); if (!--fl->references) user_frees++; }
static void fastrpc_channel_ctx_get(struct fastrpc_channel_ctx *c) { c->references++; }
static void fastrpc_channel_ctx_put(struct fastrpc_channel_ctx *c)
{ assert(c->references > 1); c->references--; }
static void fastrpc_get_buff_overlaps(struct fastrpc_invoke_ctx *ctx) { (void)ctx; }
static int idr_alloc_cyclic(void **idr, struct fastrpc_invoke_ctx *ctx,
                           int lo, int hi, int flags)
{
    (void)idr; (void)lo; (void)hi; (void)flags;
    assert(allocations < 32);
    requests[allocations++] = ctx;
    return allocations;
}
static void idr_remove(void **idr, unsigned long index)
{
    (void)idr;
    assert(index > 0 && index <= allocations);
    requests[index - 1] = NULL;
    frees++;
}
static void fastrpc_session_free(struct fastrpc_channel_ctx *c,
                               struct fastrpc_session_ctx *s) { (void)c; (void)s; }
static int fastrpc_release_current_dsp_process(struct fastrpc_user *fl)
{ (void)fl; return 0; }
'''

BOUNDARIES = r'''
static void respond(struct fastrpc_invoke_ctx *ctx)
{
    assert(ctx && !ctx->work.done);
    ctx->retval = 0;
    ctx->work.done = true;
    ctx->put_work.function(&ctx->put_work);
}
static int fastrpc_get_args(u32 kernel, struct fastrpc_invoke_ctx *ctx)
{ (void)kernel; (void)ctx; return args_error; }
static int fastrpc_put_args(struct fastrpc_invoke_ctx *ctx, u32 kernel)
{ (void)ctx; (void)kernel; copies++; return 0; }
static int fastrpc_invoke_send(struct fastrpc_session_ctx *sctx,
    struct fastrpc_invoke_ctx *ctx, u32 kernel, uint32_t handle)
{
    (void)sctx; (void)kernel; (void)handle;
    sends++;
    if (send_error) { int error = send_error; send_error = 0; return error; }
    fastrpc_context_get(ctx);
    return 0;
}
static int wait_for_completion_interruptible(struct completion *work)
{
    struct fastrpc_invoke_ctx *ctx = container_of(work, struct fastrpc_invoke_ctx, work);
    if (interrupt_remaining) {
        interrupt_remaining--;
        if (respond_after_interrupt) respond(ctx);
        return -ERESTARTSYS;
    }
    if (!work->done) respond(ctx);
    return 0;
}
static int wait_for_completion_timeout(struct completion *work, unsigned long timeout)
{
    (void)timeout;
    if (kernel_timeout) return 0;
    return wait_for_completion_interruptible(work) == 0;
}
'''

FIXTURE = r'''
static void setup(struct fastrpc_user *u, struct fastrpc_channel_ctx *c,
                  struct fastrpc_session_ctx *s)
{
    *c = (struct fastrpc_channel_ctx){.rpdev = (void *)1, .references = 1};
    INIT_LIST_HEAD(&c->users);
    INIT_LIST_HEAD(&c->invoke_interrupted_mmaps);
    *u = (struct fastrpc_user){.sctx = s, .cctx = c, .references = 1};
    INIT_LIST_HEAD(&u->pending);
    INIT_LIST_HEAD(&u->mmaps);
    INIT_LIST_HEAD(&u->user);
    list_add_tail(&u->user, &c->users);
}
static int invoke(struct fastrpc_user *u, u32 handle, u32 sc,
                  struct fastrpc_invoke_args *args)
{ return fastrpc_internal_invoke(u, false, handle, sc, args); }
static void close_user(struct fastrpc_user *u)
{
    struct file f = {.private_data = u};
    assert(fastrpc_device_release(NULL, &f) == 0);
    assert(!f.private_data);
}
static void finish_pending(void)
{
    for (unsigned i = 0; i < allocations; i++)
        if (requests[i] && !requests[i]->work.done) respond(requests[i]);
}
int main(int argc, char **argv)
{
    struct fastrpc_session_ctx s = {0};
    struct fastrpc_channel_ctx c;
    struct fastrpc_user u;
    struct fastrpc_invoke_args a = {.ptr = 0x1000, .length = 4, .fd = -1};
    const u32 sc = 0x100;
    const char *name = argv[1];
    assert(argc == 2);
    setup(&u, &c, &s);
    if (!strcmp(name, "normal")) {
        assert(invoke(&u, 3, sc, &a) == 0);
        assert(sends == 1 && allocations == 1 && frees == 1 && copies == 1);
    } else if (!strcmp(name, "retry") || !strcmp(name, "repeat-retry") ||
               !strcmp(name, "response-before-retry")) {
        interrupt_remaining = !strcmp(name, "repeat-retry") ? 3 : 1;
        respond_after_interrupt = !strcmp(name, "response-before-retry");
        int ret;
        do { ret = invoke(&u, 3, sc, &a); } while (ret == -ERESTARTSYS);
        assert(ret == 0);
        fprintf(stderr, "allocations=%u sends=%u frees=%u copies=%u\n", allocations, sends, frees, copies);
        assert(sends == 1 && "Retry must resume the same DSP request");
        assert(allocations == 1 && frees == 1 && copies == 1);
    } else if (!strcmp(name, "send-interrupted")) {
        send_error = -ERESTARTSYS;
        assert(invoke(&u, 3, sc, &a) == -ERESTARTSYS);
        assert(frees == 1 && list_empty(&u.pending));
        assert(invoke(&u, 3, sc, &a) == 0);
        assert(sends == 2 && allocations == 2 && frees == 2);
    } else if (!strcmp(name, "arguments-copy")) {
        interrupt_remaining = 1;
        assert(invoke(&u, 3, sc, &a) == -ERESTARTSYS);
        assert(argument_copies == 1);
        assert(requests[0]->args != &a);
        a.ptr = 0x2000;
        assert(requests[0]->args[0].ptr == 0x1000);
        assert(invoke(&u, 3, sc, &a) == 0);
        assert(sends == 2);
        a.ptr = 0x1000;
        assert(invoke(&u, 3, sc, &a) == 0);
        assert(sends == 2 && frees == 2);
    } else if (!strcmp(name, "close-pending") || !strcmp(name, "close-completed")) {
        interrupt_remaining = 1;
        respond_after_interrupt = !strcmp(name, "close-completed");
        assert(invoke(&u, 3, sc, &a) == -ERESTARTSYS);
        close_user(&u);
        finish_pending();
        assert(frees == 1 && user_frees == 1 && list_empty(&u.pending));
        assert(pid_a.references == 1);
        return 0;
    } else if (!strcmp(name, "different-handle") || !strcmp(name, "different-sc") ||
               !strcmp(name, "different-thread") || !strcmp(name, "reused-tid")) {
        interrupt_remaining = 1;
        assert(invoke(&u, 3, sc, &a) == -ERESTARTSYS);
        u32 new_handle = !strcmp(name, "different-handle") ? 4 : 3;
        u32 new_sc = !strcmp(name, "different-sc") ? sc | 0x1000000 : sc;
        if (!strcmp(name, "different-thread")) { task.pid = 101; task.thread = &pid_b; }
        if (!strcmp(name, "reused-tid")) task.thread = &pid_reused;
        assert(invoke(&u, new_handle, new_sc, &a) == 0);
        assert(sends == 2 && frees == 1);
        task.pid = 100; task.thread = &pid_a;
        assert(invoke(&u, 3, sc, &a) == 0);
        assert(sends == 2 && frees == 2);
    } else if (!strcmp(name, "args-error")) {
        args_error = -EFAULT;
        assert(invoke(&u, 3, sc, &a) == -EFAULT);
        assert(!sends && frees == 1 && list_empty(&u.pending));
    } else if (!strcmp(name, "copy-allocation-failure")) {
        fail_argument_copy = 1;
        assert(invoke(&u, 3, sc, &a) == -ENOMEM);
        assert(!allocations && !sends && u.references == 1 && c.references == 1);
    } else if (!strcmp(name, "kernel-call")) {
        assert(fastrpc_internal_invoke(&u, true, 1, sc, &a) == 0);
        assert(sends == 1 && frees == 1);
    } else if (!strcmp(name, "zero-args")) {
        interrupt_remaining = 1;
        assert(invoke(&u, 3, 0, NULL) == -ERESTARTSYS);
        assert(invoke(&u, 3, 0, NULL) == 0);
        assert(sends == 1 && frees == 1);
    } else {
        fprintf(stderr, "Unknown case: %s\n", name);
        return 2;
    }
    assert(list_empty(&u.pending));
    assert(u.references == 1 && c.references == 1);
    assert(pid_a.references == 1 && pid_b.references == 1 && pid_reused.references == 1);
    close_user(&u);
    assert(user_frees == 1);
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("--case", action="append")
    args = parser.parse_args()
    source = (args.kernel / "drivers/misc/fastrpc.c").read_text()
    cases = args.case or ["normal", "retry", "repeat-retry", "response-before-retry",
                          "send-interrupted", "arguments-copy", "close-pending",
                          "close-completed", "different-handle", "different-sc",
                          "different-thread", "reused-tid", "args-error",
                          "copy-allocation-failure", "kernel-call", "zero-args"]
    chunks = [PREFIX, declaration(source, "struct fastrpc_invoke_ctx {" ) + ";",
              DEPENDENCIES]
    for marker in ["static void fastrpc_context_free(", "static void fastrpc_context_get(",
                   "static void fastrpc_context_put(struct fastrpc_invoke_ctx *ctx)\n{",
                   "static void fastrpc_context_put_wq("]:
        chunks.append(declaration(source, marker))
    if "static struct fastrpc_invoke_ctx *fastrpc_context_restore_interrupted(" in source:
        chunks.append(declaration(source, "static struct fastrpc_invoke_ctx *fastrpc_context_restore_interrupted("))
    chunks.append(declaration(source, "static struct fastrpc_invoke_ctx *fastrpc_context_alloc("))
    chunks.append(BOUNDARIES)
    chunks.append(declaration(source, "static int fastrpc_internal_invoke("))
    chunks.append(declaration(source, "static int fastrpc_device_release("))
    chunks.append(FIXTURE)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix="fastrpc-lifecycle-") as directory:
        test = Path(directory) / "test.c"
        binary = Path(directory) / "test"
        test.write_text("\n".join(chunks))
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                        "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
                        "-fsanitize=address,undefined", "-g", str(test), "-o", str(binary)], check=True)
        failures = []
        for case in cases:
            # LSan cannot enumerate tasks in the managed ptrace sandbox. Keep
            # ASan/UBSan enabled; fixture counters check ownership separately.
            environment = dict(os.environ)
            environment["ASAN_OPTIONS"] = "detect_leaks=0"
            result = subprocess.run([str(binary), case], capture_output=True, text=True,
                                    env=environment)
            print(f"{case}: {'PASS' if not result.returncode else 'FAIL'}", flush=True)
            if result.returncode:
                print(result.stderr, flush=True)
                failures.append(case)
        if failures:
            raise SystemExit(f"{len(failures)}/{len(cases)} cases failed")


if __name__ == "__main__":
    main()
