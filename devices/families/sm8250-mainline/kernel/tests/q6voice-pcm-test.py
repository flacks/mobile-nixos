#!/usr/bin/env python3
"""Fault-inject the actual host PCM DMA owner; never access phone hardware."""

import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", type=Path)
parser.add_argument("--work-dir", type=Path, default=Path("/dev/shm"))
args = parser.parse_args()
kernel = Path(__file__).resolve().parents[1]

shim = r"""
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef uint8_t u8;
typedef uint16_t u16, __le16;
typedef uint32_t u32, __le32;
typedef uint64_t u64, __le64, dma_addr_t;
#define __packed __attribute__((packed))
#define static_assert _Static_assert
#define BIT_ULL(n) (1ULL << (n))
#define U64_MAX UINT64_MAX
#define GENMASK_ULL(h,l) ((~0ULL >> (63-(h))) & (~0ULL << (l)))
#define PAGE_SIZE 4096
#define ALIGN(x,a) (((x)+(a)-1) & ~((a)-1))
#define IS_ALIGNED(x,a) (((x) % (a)) == 0)
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define GFP_KERNEL 0
#define GFP_DMA32 0
#define __GFP_ZERO 0
#define DMA_BIDIRECTIONAL 0
#define IOMMU_DOMAIN_DMA 3
#define ERR_PTR(n) ((void *)(intptr_t)(n))
#define PTR_ERR(p) ((intptr_t)(p))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define cpu_to_le64(x) (x)
#define cpu_to_le32(x) (x)
#define cpu_to_le16(x) (x)
#define le64_to_cpu(x) (x)
#define le32_to_cpu(x) (x)
#define le16_to_cpu(x) (x)
#define READ_ONCE(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)
#define WRITE_ONCE(x,v) __atomic_store_n(&(x),(v),__ATOMIC_RELAXED)
#define EXPORT_SYMBOL_GPL(...)
#define MODULE_DESCRIPTION(...)
#define MODULE_LICENSE(...)
#define NOTIFY_OK 0
#define QCOM_SSR_BEFORE_SHUTDOWN 1
#define APR_HDR_SIZE 20
struct apr_hdr { u16 hdr_field, pkt_size; u8 unused[12]; u32 opcode; } __packed;
struct apr_resp_pkt { struct apr_hdr hdr; const void *payload; unsigned payload_size; };
struct q6voice_session { u16 handle, port; };
enum q6voice_path_type { Q6VOICE_PATH_VOICEMMODE1=6 };
struct module { unsigned refs; };
static struct module endpoint_module, pcm_module;
#define THIS_MODULE (&pcm_module)
static int pin_fail;
static bool try_module_get(struct module *m) {
    if (pin_fail == (m == &pcm_module ? 2 : 1)) return false;
    ++m->refs; return true;
}
static void module_put(struct module *m) { assert(m->refs); --m->refs; }
typedef pthread_mutex_t spinlock_t;
#define spin_lock_init(l) assert(!pthread_mutex_init((l), NULL))
#define spin_lock_irqsave(l,f) do { (f)=0; assert(!pthread_mutex_lock(l)); } while(0)
#define spin_unlock_irqrestore(l,f) do { (void)(f); assert(!pthread_mutex_unlock(l)); } while(0)
struct device { void *driver; unsigned refs; pthread_mutex_t lock; };
struct iommu_domain { int type; };
static struct device device;
static struct iommu_domain domain = { .type=IOMMU_DOMAIN_DMA }, foreign_domain;
static bool wrong_domain;
static void device_lock(struct device *d);
static void device_unlock(struct device *d) { assert(!pthread_mutex_unlock(&d->lock)); }
static struct device *get_device(struct device *d) { ++d->refs; return d; }
static void put_device(struct device *d) { assert(d->refs); --d->refs; }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d) {
    return wrong_domain ? &foreign_domain : &domain;
}
static unsigned cache_alignment=64;
static unsigned dma_get_cache_alignment(void) { return cache_alignment; }
struct page { unsigned char bytes[PAGE_SIZE]; u64 phys, iova; bool mapped, cpu[32]; };
static struct page *pages[2];
static unsigned allocated, freed, maps, unmaps, alloc_fail, map_fail, bad_iova;
static bool bad_translation;
static void *kzalloc(size_t n, int f) { return calloc(1,n); }
static void kfree(void *p) { free(p); }
static struct page *alloc_page(int flags) {
    if (allocated+1 == alloc_fail) return NULL;
    struct page *p=calloc(1,sizeof(*p)); assert(p && allocated<2);
    p->phys=0x8000 + allocated*PAGE_SIZE; pages[allocated++]=p; return p;
}
static void __free_page(struct page *p) {
    assert(!p->mapped); ++freed; free(p);
}
static void *page_address(struct page *p) { return p->bytes; }
static u64 page_to_phys(struct page *p) { return p->phys; }
static dma_addr_t dma_map_page(struct device *d, struct page *p, size_t off,
                               size_t size, int direction) {
    assert(off==0 && size==PAGE_SIZE && direction==DMA_BIDIRECTIONAL);
    ++maps; if (maps==map_fail) return UINT64_MAX;
    p->iova=0x20000 + (maps-1)*PAGE_SIZE;
    if (bad_iova==1) p->iova|=BIT_ULL(32);
    if (bad_iova==2) p->iova++;
    p->mapped=true; return p->iova;
}
static bool dma_mapping_error(struct device *d, dma_addr_t a) { return a==UINT64_MAX; }
static struct page *mapped_page(dma_addr_t a) {
    for (unsigned i=0;i<allocated;++i) if (pages[i]->iova==a) return pages[i];
    abort();
}
static u64 iommu_iova_to_phys(struct iommu_domain *d, dma_addr_t a) {
    assert(d==&domain);
    for (unsigned i=0;i<allocated;++i) {
        struct page *p=pages[i];
        if (p->mapped && a>=p->iova && a-p->iova<PAGE_SIZE)
            return p->phys + a-p->iova + (bad_translation && a%PAGE_SIZE==PAGE_SIZE-1);
    }
    return 0;
}
static void dma_unmap_page(struct device *d, dma_addr_t a, size_t n, int direction) {
    struct page *p=mapped_page(a); assert(p->mapped && n==PAGE_SIZE);
    p->mapped=false; ++unmaps;
}
static void dma_sync_single_range_for_cpu(struct device *d, dma_addr_t a,
                                          unsigned off, size_t n, int dir) {
    struct page *p=mapped_page(a);
    assert(p->mapped && off%128==0 && n%128==0 && off+n<=PAGE_SIZE);
    for (unsigned i=off/128;i<(off+n)/128;++i) { assert(!p->cpu[i]); p->cpu[i]=true; }
}
static void dma_sync_single_range_for_device(struct device *d, dma_addr_t a,
                                             unsigned off, size_t n, int dir) {
    struct page *p=mapped_page(a);
    assert(p->mapped && off%128==0 && n%128==0 && off+n<=PAGE_SIZE);
    for (unsigned i=off/128;i<(off+n)/128;++i) { assert(p->cpu[i]); p->cpu[i]=false; }
}
static void memzero_explicit(void *p, size_t n) { memset(p,0,n); }
struct notifier_block { int (*notifier_call)(struct notifier_block *,unsigned long,void *); };
static struct notifier_block *notifier;
static bool notifier_fail;
static unsigned device_locks, reset_lock;
static void device_lock(struct device *d) {
    assert(!pthread_mutex_lock(&d->lock));
    if (++device_locks==reset_lock) notifier->notifier_call(notifier,1,NULL);
}
static void *qcom_register_ssr_notifier(const char *n, struct notifier_block *nb) {
    assert(!strcmp(n,"adsp")); if (notifier_fail) return ERR_PTR(-ENOMEM);
    notifier=nb; return nb;
}
static void qcom_unregister_ssr_notifier(void *cookie, struct notifier_block *nb) {
    assert(cookie==notifier && nb==notifier); notifier=NULL;
}
struct work_struct {
    void (*fn)(struct work_struct *); bool pending, threaded; pthread_t thread;
};
#define INIT_WORK(w,f) ((w)->fn=(f))
#define system_unbound_wq NULL
static bool queue_work(void *q, struct work_struct *w) { bool old=w->pending; w->pending=true; return !old; }
static unsigned cancels;
static void cancel_gate(bool threaded);
static bool cancel_work_sync(struct work_struct *w) {
    ++cancels; w->pending=false;
    cancel_gate(w->threaded);
    if (w->threaded) { assert(!pthread_join(w->thread,NULL)); w->threaded=false; }
    return true;
}
static void drain(struct work_struct *w) { if (w->pending) { w->pending=false; w->fn(w); } }
static struct q6voice_session mvm={.handle=41,.port=6}, cvp={.handle=42,.port=6};
typedef void (*q6voice_event_fn)(void *,const struct apr_resp_pkt *);
static q6voice_event_fn listener;
static void *listener_cookie;
static unsigned registers, clears, commands, pushes, captures, playbacks;
static int register_error, clear_error, map_error, start_error, stop_error, unmap_error, push_error;
static unsigned reset_command;
static int q6voice_session_set_event(struct q6voice_session *s,u32 opcode,u16 size,
                                    q6voice_event_fn fn,void *cookie) {
    assert(s==&cvp && opcode==0x1133b && size==32 && !listener); ++registers;
    if (register_error) return register_error;
    listener=fn; listener_cookie=cookie; return 0;
}
static int q6voice_session_clear_event(struct q6voice_session *s,q6voice_event_fn fn,void *cookie) {
    assert(s==&cvp && fn==listener && cookie==listener_cookie); ++clears;
    if (clear_error) return clear_error;
    listener=NULL; listener_cookie=NULL; return 0;
}
static void command_begin(void) {
    assert(endpoint_module.refs && pcm_module.refs && freed==0); ++commands;
    if (commands==reset_command) notifier->notifier_call(notifier,1,NULL);
}
static int q6voice_common_send_response(struct q6voice_session *s,struct apr_hdr *hdr,
                                       u32 op,u16 port,u32 *handle) {
    command_begin(); assert(s==&mvm && hdr->opcode==0x11334 && hdr->pkt_size==45);
    assert(op==0x11336 && port==0);
    const unsigned char expected[]={
        0,0x10,2,0,1,0,0,0,24,0,0,0,1,0x80,0,3,0,0,0,0,0x10,0,0,8,64
    };
    assert(!memcmp((char *)hdr+20,expected,sizeof(expected)));
    assert(!memcmp(pages[0]->bytes,
        (const unsigned char[]){0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,1,0,0,0,0,0x10,0,0},24));
    if (map_error) return map_error;
    *handle=7; return 0;
}
static int q6voice_common_send(struct q6voice_session *s,struct apr_hdr *hdr) {
    command_begin(); assert(s==&mvm && hdr->opcode==0x11337 && hdr->pkt_size==24);
    assert(*(u32 *)((char *)hdr+20)==7); return unmap_error;
}
"""

transport = r"""
int q6cvp_host_pcm_start(struct q6voice_session *s,u32 handle,
                               const struct q6cvp_host_pcm_tap *taps,unsigned count) {
    command_begin(); assert(s==&cvp && handle==7 && count==2);
    assert(taps[0].point==Q6CVP_HOST_PCM_RX && taps[0].direction==Q6CVP_HOST_PCM_OUT);
    assert(taps[1].point==Q6CVP_HOST_PCM_TX && taps[1].direction==Q6CVP_HOST_PCM_IN);
    assert(taps[0].rate==taps[1].rate); return start_error;
}
int q6cvp_host_pcm_stop(struct q6voice_session *s) {
    command_begin(); assert(s==&cvp && !listener && cancels && !listener_cookie);
    return stop_error;
}
int q6cvp_host_pcm_push(struct q6voice_session *s,const struct q6cvp_host_pcm_buffer *b) {
    assert(s==&cvp && endpoint_module.refs && pcm_module.refs && freed==0); ++pushes;
    unsigned len=b->rate*2/50, footprint=ALIGN(len+1,128);
    struct page *p=pages[1];
    if (b->point==Q6CVP_HOST_PCM_RX) {
        assert(b->mask==1 && b->out_address==0x100020000 && b->out_size==footprint);
        assert(!b->in_address && !b->in_size);
        memset(p->bytes,0x5a,len); /* Emulate the next DSP output, not an audio file. */
    } else {
        assert(b->point==Q6CVP_HOST_PCM_TX && b->mask==2);
        assert(b->in_address==0x100020800 && b->in_size==len);
        assert(!b->out_address && !b->out_size);
        for (unsigned i=0;i<len;++i) assert(p->bytes[2048+i]==0xa5);
        for (unsigned i=len;i<footprint;++i) assert(p->bytes[2048+i]==0);
    }
    unsigned off=b->mask==1 ? 0 : 2048;
    for (unsigned i=off/128;i<(off+footprint)/128;++i) assert(!p->cpu[i]);
    return push_error;
}
static bool hold_capture, capture_entered, release_capture, cancel_entered;
static pthread_mutex_t gate=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_changed=PTHREAD_COND_INITIALIZER;
static void cancel_gate(bool threaded) {
    if (!threaded) return;
    pthread_mutex_lock(&gate); cancel_entered=true;
    pthread_cond_broadcast(&gate_changed); pthread_mutex_unlock(&gate);
}
static void capture(void *cookie,const void *frame,size_t bytes) {
    assert(cookie==&device && frame==pages[1]->bytes); ++captures;
    for (unsigned i=0;i<bytes;++i) assert(((const u8 *)frame)[i]==0x5a);
    assert(pages[1]->cpu[0]);
    if (hold_capture) {
        pthread_mutex_lock(&gate); capture_entered=true; pthread_cond_broadcast(&gate_changed);
        while (!release_capture) pthread_cond_wait(&gate_changed,&gate);
        pthread_mutex_unlock(&gate);
    }
}
static void playback(void *cookie,void *frame,size_t bytes) {
    assert(cookie==&device && frame==pages[1]->bytes+2048); ++playbacks;
    for (unsigned i=0;i<bytes;++i) assert(((u8 *)frame)[i]==0);
    assert(pages[1]->cpu[16]); memset(frame,0xa5,bytes);
}
static const struct q6voice_pcm_ops ops={.owner=&endpoint_module,.capture=capture,.playback=playback};
static void emit(struct q6voice_pcm *pcm,u32 point,u32 mask) {
    struct q6cvp_host_pcm_notify ev={.point=point,.mask=mask,.rate=pcm->rate,
        .requested_size=pcm->frame_size,.out_size=pcm->frame_size,.out_channels=1,
        .out_address=pcm->dsp_address,.in_address=pcm->dsp_address+2048};
    struct apr_resp_pkt packet={.payload=&ev,.payload_size=sizeof(ev)};
    assert(listener); listener(listener_cookie,&packet);
    memset(&ev,0,sizeof(ev)); /* The owner must have copied this borrowed payload. */
}
static void balanced(void) {
    assert(freed==allocated && unmaps==maps && !listener && !notifier && !device.refs);
    assert(!endpoint_module.refs && !pcm_module.refs);
}
static void retained(struct q6voice_pcm *pcm) {
    assert(freed==0 && unmaps==0 && device.refs==1 && notifier);
    assert(endpoint_module.refs==1 && pcm_module.refs==1);
    assert(!pcm->accepting && !pcm->ops && !pcm->cookie);
}
static void *worker_thread(void *arg) { struct work_struct *w=arg; w->fn(w); return NULL; }
static void *destroy_thread(void *arg) { assert(q6voice_pcm_destroy(arg)==0); return NULL; }
int main(int argc,char **argv) {
    assert(argc==2); unsigned test=strtoul(argv[1],NULL,10);
    device.driver=&device; assert(!pthread_mutex_init(&device.lock,NULL));
    unsigned rate=test==1 ? 8000 : 16000;
    if (test==2 || test==3) alloc_fail=test-1;
    if (test==4 || test==5) map_fail=test-3;
    if (test==6 || test==7) bad_iova=test-5;
    if (test==8) bad_translation=true;
    if (test==9) notifier_fail=true;
    if (test==10 || test==11) pin_fail=test-9;
    if (test==12) cache_alignment=256;
    struct q6voice_pcm *pcm=q6voice_pcm_create(&device,&mvm,&cvp,BIT_ULL(32),rate,&ops,&device);
    if (test>=2 && test<=12) {
        assert(IS_ERR(pcm) && freed==allocated && !device.refs && !notifier);
        assert(!endpoint_module.refs && !pcm_module.refs); return 0;
    }
    assert(!IS_ERR(pcm) && commands==0 && allocated==2 && maps==2);
    if (test==13) register_error=-EBUSY;
    if (test==14) map_error=-ETIMEDOUT;
    if (test==15) start_error=-ETIMEDOUT;
    if (test==16) reset_command=1;
    if (test==17) reset_command=2;
    if (test==36) reset_lock=2;
    int result=q6voice_pcm_start(pcm);
    if (test==13) { assert(result==-EBUSY); assert(q6voice_pcm_destroy(pcm)==0); balanced(); return 0; }
    if (test==14 || test==16 || test==17) {
        assert(result<0); assert(q6voice_pcm_destroy(pcm)<0); retained(pcm); return 0;
    }
    if (test==15) { assert(result==-ETIMEDOUT); assert(q6voice_pcm_destroy(pcm)==0); balanced(); return 0; }
    if (test==36) {
        assert(result==-ESHUTDOWN && commands==0);
        assert(q6voice_pcm_destroy(pcm)==0); balanced(); return 0;
    }
    assert(result==0 && commands==2);
    assert(q6voice_pcm_start(pcm)==-EINVAL);
    if (test==18) stop_error=-ETIMEDOUT;
    if (test==19) unmap_error=-ETIMEDOUT;
    if (test==20) reset_command=3;
    if (test==21) reset_command=4;
    if (test>=18 && test<=21) {
        assert(q6voice_pcm_destroy(pcm)<0); retained(pcm);
        if (test<=19) { stop_error=unmap_error=0; assert(q6voice_pcm_destroy(pcm)==0); balanced(); }
        return 0;
    }
    if (test==22) {
        emit(pcm,Q6CVP_HOST_PCM_RX,4); assert(pcm->count==1);
        assert(q6voice_pcm_destroy(pcm)==0); assert(pushes==0); balanced(); return 0;
    }
    if (test==23) {
        for (unsigned i=0;i<9;++i) emit(pcm,Q6CVP_HOST_PCM_RX,4);
        assert(q6voice_pcm_error(pcm)==-ENOBUFS); drain(&pcm->work); assert(pushes==0);
    } else if (test==24) {
        wrong_domain=true; emit(pcm,Q6CVP_HOST_PCM_RX,4); drain(&pcm->work);
        assert(q6voice_pcm_error(pcm)==-ENODEV && pushes==0);
        assert(q6voice_pcm_destroy(pcm)<0); retained(pcm); return 0;
    } else if (test==37) {
        reset_lock=3; emit(pcm,Q6CVP_HOST_PCM_RX,4); drain(&pcm->work);
        assert(q6voice_pcm_error(pcm)==-ESHUTDOWN && captures==0 && playbacks==0 && pushes==0);
        assert(q6voice_pcm_destroy(pcm)<0); retained(pcm); return 0;
    } else if (test==38) {
        clear_error=-EIO; assert(q6voice_pcm_destroy(pcm)==-EIO);
        assert(cancels && !pcm->ops && !pcm->cookie && freed==0);
        clear_error=0; assert(q6voice_pcm_destroy(pcm)==0); balanced(); return 0;
    } else {
        emit(pcm,Q6CVP_HOST_PCM_RX,4); drain(&pcm->work); assert(pushes==1 && captures==0);
        if (test==34 || test==35) {
            u32 point=test==34 ? Q6CVP_HOST_PCM_RX : Q6CVP_HOST_PCM_TX;
            u32 mask=test==34 ? 5 : 6;
            if (test==35) { emit(pcm,point,4); drain(&pcm->work); assert(playbacks==1); }
            unsigned before=pushes;
            emit(pcm,point,mask); emit(pcm,point,mask);
            assert(q6voice_pcm_error(pcm)==-EPROTO); drain(&pcm->work);
            assert(pushes==before && captures==0 && playbacks==(test==35 ? 1U : 0U));
        } else if (test>=25 && test<=31) {
            struct q6cvp_host_pcm_notify bad={.point=Q6CVP_HOST_PCM_RX,.mask=5,
                .rate=rate,.requested_size=pcm->frame_size,.out_size=pcm->frame_size,
                .out_channels=1,.out_address=pcm->dsp_address};
            switch(test) {
            case 25: bad.out_address+=128; break;
            case 26: bad.out_size++; break;
            case 27: bad.out_channels=2; break;
            case 28: bad.requested_size++; break;
            case 29: bad.rate=48000; break;
            case 30: bad.mask|=8; break;
            case 31: bad.point=0; break;
            }
            struct apr_resp_pkt pkt={.payload=&bad,.payload_size=sizeof(bad)};
            listener(listener_cookie,&pkt); drain(&pcm->work);
            assert(q6voice_pcm_error(pcm)==-EPROTO && pushes==1 && captures==0);
        } else if (test==32) {
            push_error=-ENETDOWN; emit(pcm,Q6CVP_HOST_PCM_TX,4); drain(&pcm->work);
            assert(q6voice_pcm_error(pcm)==-ENETDOWN && pcm->tx_busy);
        } else if (test==33) {
            hold_capture=true; emit(pcm,Q6CVP_HOST_PCM_RX,5);
            pcm->work.threaded=true;
            assert(!pthread_create(&pcm->work.thread,NULL,worker_thread,&pcm->work));
            pthread_mutex_lock(&gate);
            while(!capture_entered) pthread_cond_wait(&gate_changed,&gate);
            pthread_mutex_unlock(&gate);
            pthread_t destroy; assert(!pthread_create(&destroy,NULL,destroy_thread,pcm));
            pthread_mutex_lock(&gate);
            while(!cancel_entered) pthread_cond_wait(&gate_changed,&gate);
            assert(freed==0 && endpoint_module.refs && pcm_module.refs);
            release_capture=true;
            pthread_cond_broadcast(&gate_changed); pthread_mutex_unlock(&gate);
            assert(!pthread_join(destroy,NULL)); balanced(); return 0;
        } else {
            emit(pcm,Q6CVP_HOST_PCM_RX,4); drain(&pcm->work); assert(pushes==1);
            emit(pcm,Q6CVP_HOST_PCM_RX,5); drain(&pcm->work); assert(captures==1 && pushes==2);
            emit(pcm,Q6CVP_HOST_PCM_TX,4); drain(&pcm->work); assert(playbacks==1 && pushes==3);
            memset(pages[1]->bytes+2048+pcm->frame_size,0xcc,pcm->footprint-pcm->frame_size);
            emit(pcm,Q6CVP_HOST_PCM_TX,6); drain(&pcm->work); assert(playbacks==2 && pushes==4);
        }
    }
    assert(q6voice_pcm_destroy(pcm)==0); balanced(); return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="q6voice-pcm-", dir=args.work_dir) as directory:
    root = Path(directory)
    if args.source:
        source = args.source / "sound/soc/qcom/qdsp6"
    else:
        for patch in sorted((kernel / "patches").glob("00*.patch")):
            if int(patch.name[:4]) < 69:
                continue
            subprocess.run(
                [
                    "git",
                    "apply",
                    "--include=sound/soc/qcom/qdsp6/q6*-pcm*",
                    "--include=sound/soc/qcom/qdsp6/q6cvp.h",
                    str(patch),
                ],
                cwd=root,
                check=True,
                capture_output=True,
            )
        source = root / "sound/soc/qcom/qdsp6"
    headers = "\n".join(
        re.sub(r"^#include.*\n", "", (source / name).read_text(), flags=re.MULTILINE)
        for name in ("q6cvp.h", "q6voice-pcm.h")
    )
    # q6cvp.h is independently reconstructed by the wire regression if needed.
    body = re.sub(
        r"^#include.*\n", "", (source / "q6voice-pcm.c").read_text(), flags=re.MULTILINE
    )
    cfile = root / "test.c"
    cfile.write_text(
        shim
        + headers
        + transport.split("static bool hold_capture")[0]
        + body
        + "static bool hold_capture"
        + transport.split("static bool hold_capture", 1)[1]
    )
    binary = root / "test"
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-fsanitize=address,undefined",
            "-g",
            "-pthread",
            str(cfile),
            "-o",
            str(binary),
        ],
        check=True,
    )
    env = os.environ | {"ASAN_OPTIONS": "detect_leaks=0"}
    # Uncertain DSP ownership is deliberately retained in these isolated processes.
    for test in range(39):
        subprocess.run([str(binary), str(test)], env=env, check=True, timeout=10)
    for _ in range(49):
        subprocess.run([str(binary), "33"], env=env, check=True, timeout=10)
    print(
        "PASS: 39 actual-C DMA/event/padding/timeout/reset/teardown scenarios; "
        "50 deterministic callback/drain interleavings"
    )
