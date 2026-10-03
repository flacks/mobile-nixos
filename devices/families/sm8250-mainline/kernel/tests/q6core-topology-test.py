#!/usr/bin/env python3
"""Exercise actual q6core registration against malformed and delayed APR replies.

Pass the pinned kernel source directory. This test applies the q6core patches
and compiles their C code, including callback and service lifetime handling.
"""

from pathlib import Path
import re
import subprocess
import sys
import tempfile

kernel = Path(__file__).resolve().parents[1]
base = Path(sys.argv[1])
with tempfile.TemporaryDirectory(prefix="q6core-source-", dir="/dev/shm") as temporary:
    root = Path(temporary)
    source = root / "sound/soc/qcom/qdsp6"
    source.mkdir(parents=True)
    for name in ("q6core.c", "q6core.h"):
        (source / name).write_bytes((base / "sound/soc/qcom/qdsp6" / name).read_bytes())
    for patch in sorted(kernel.joinpath("patches").glob("00*.patch")):
        if "diff --git a/sound/soc/qcom/qdsp6/q6core" not in patch.read_text():
            continue
        subprocess.run(
            ["git", "apply", "--unsafe-paths", "--include=*q6core*", str(patch)],
            cwd=root,
            check=True,
            capture_output=True,
        )
    body = (source / "q6core.c").read_text()
body = re.sub(r"^#include.*\n", "", body, flags=re.M)
prefix = body[: body.index("static int q6core_get_fwk_versions")]
start = body.index("static int q6core_callback(")
prefix += body[start : body.index("static int q6core_get_svc_versions", start)]
start = body.index("/* Version 0 definitions")
body = prefix + body[start : body.index("#ifdef CONFIG_OF", start)]

shim = r"""
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
struct device { void *data; };
struct apr_device { struct device dev; };
struct apr_hdr {
    uint16_t hdr_field, pkt_size;
    uint8_t src_svc, src_domain;
    uint16_t src_port;
    uint8_t dest_svc, dest_domain;
    uint16_t dest_port;
    u32 token, opcode;
};
struct apr_pkt { struct apr_hdr hdr; };
struct apr_resp_pkt { struct apr_hdr hdr; void *payload; size_t payload_size; };
struct aprv2_ibasic_rsp_result_t { u32 opcode, status; };
struct completion { bool done; };
typedef int wait_queue_head_t;
#define __packed __attribute__((packed))
#define DEFINE_MUTEX(name) pthread_mutex_t name = PTHREAD_MUTEX_INITIALIZER
#define DEFINE_SPINLOCK(name) pthread_mutex_t name = PTHREAD_MUTEX_INITIALIZER
#define mutex_lock(m) assert(!pthread_mutex_lock(m))
#define mutex_unlock(m) assert(!pthread_mutex_unlock(m))
#define spin_lock_irqsave(m, f) do { (f) = 0; mutex_lock(m); } while (0)
#define spin_unlock_irqrestore(m, f) do { (void)(f); mutex_unlock(m); } while (0)
#define EXPORT_SYMBOL_GPL(x)
#define GFP_KERNEL 0
#define GFP_ATOMIC 0
#define U16_MAX UINT16_MAX
#define U32_MAX UINT32_MAX
#define APR_HDR_SIZE sizeof(struct apr_hdr)
#define APR_BASIC_RSP_RESULT 0x110e8
#define APR_MSG_TYPE_SEQ_CMD 0
#define APR_PKT_VER 0
#define APR_HDR_LEN(size) ((size) / 4)
#define APR_HDR_FIELD(t, l, v) (((t) << 8) | ((l) << 4) | (v))
#define ADSP_EUNSUPPORTED 3
#define struct_size(p, member, count) (sizeof(*(p)) + (count) * sizeof((p)->member[0]))
#define dev_err(...) ((void)0)
#define wake_up(w) ((void)(w))
#define init_waitqueue_head(w) (*(w) = 0)
#define msecs_to_jiffies(ms) (ms)
static _Atomic int allocations;
static bool fail_allocation;
static void *allocate(size_t size) {
    if (fail_allocation) return NULL;
    void *p = calloc(1, size);
    if (p) ++allocations;
    return p;
}
#define kzalloc(size, flags) allocate(size)
#define kzalloc_obj(obj) allocate(sizeof(obj))
static void *kmemdup(const void *p, size_t size, int flags) {
    (void)flags;
    void *out = allocate(size);
    if (out) memcpy(out, p, size);
    return out;
}
static void kfree(void *p) { if (p) { --allocations; free(p); } }
static void dev_set_drvdata(struct device *d, void *p) { d->data = p; }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static u32 get_unaligned_le32(const void *p) {
    const u8 *b = p;
    return b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
}
static void init_completion(struct completion *c) { c->done = false; }
static void reinit_completion(struct completion *c) { c->done = false; }
static void complete(struct completion *c) { assert(!c->done); c->done = true; }
static unsigned long wait_for_completion_timeout(struct completion *c, unsigned long ms);
static int apr_send_pkt(struct apr_device *adev, struct apr_pkt *pkt);
"""

main = r"""
static struct apr_device adev;
static u32 token, previous_token, reply_status;
static unsigned sends;
static int send_error;
static bool skip_reply, remove_during_wait;
static pthread_t remover;
static pthread_barrier_t remove_started;
static const u32 topology[] = { 1, 0, 0x10010f8b, 8, 2, 0x10f20, 0x10f24 };
static void reply(u32 reply_token, u32 opcode, size_t size) {
    struct aprv2_ibasic_rsp_result_t result = { opcode, reply_status };
    struct apr_resp_pkt response = {
        .hdr = { .opcode = APR_BASIC_RSP_RESULT, .token = reply_token },
        .payload = &result, .payload_size = size,
    };
    int ret = q6core_callback(&adev, &response);
    assert(ret == (size < sizeof(result) && adev.dev.data ? -EINVAL : 0));
}
static void *remove_thread(void *unused) {
    (void)unused;
    /* Prove removal attempts the held command mutex before replying. */
    assert(pthread_mutex_trylock(&q6core_lock) == EBUSY);
    pthread_barrier_wait(&remove_started);
    q6core_exit(&adev);
    return NULL;
}
static int apr_send_pkt(struct apr_device *dev, struct apr_pkt *pkt) {
    struct avcs_cmd_register_topologies *cmd = (void *)pkt;
    assert(dev == &adev);
    assert(pkt->hdr.opcode == AVCS_CMD_REGISTER_TOPOLOGIES);
    assert(pkt->hdr.pkt_size == sizeof(*cmd) + sizeof(topology));
    assert(!cmd->payload_addr_lsw && !cmd->payload_addr_msw && !cmd->mem_map_handle);
    assert(cmd->payload_size == sizeof(topology));
    assert(!memcmp(cmd->data, topology, sizeof(topology)));
    assert(pkt->hdr.token && pkt->hdr.token != previous_token);
    token = pkt->hdr.token;
    ++sends;
    if (send_error) return send_error;
    if (remove_during_wait) {
        assert(!pthread_barrier_init(&remove_started, NULL, 2));
        assert(!pthread_create(&remover, NULL, remove_thread, NULL));
        pthread_barrier_wait(&remove_started);
    }
    /* Stale, malformed, wrong-command and duplicate replies cannot win. */
    reply(previous_token, AVCS_CMD_REGISTER_TOPOLOGIES, 8);
    reply(token + 1, AVCS_CMD_REGISTER_TOPOLOGIES, 8);
    reply(token, AVCS_CMD_REGISTER_TOPOLOGIES, 7);
    reply(token, AVCS_GET_VERSIONS, 8);
    assert(!g_core->topology_done.done);
    if (!skip_reply) {
        reply(token, AVCS_CMD_REGISTER_TOPOLOGIES, 8);
        assert(g_core->topology_done.done);
        reply(token, AVCS_CMD_REGISTER_TOPOLOGIES, 8);
    }
    return pkt->hdr.pkt_size;
}
static unsigned long wait_for_completion_timeout(struct completion *c, unsigned long ms) {
    assert(ms == Q6_TOPOLOGY_TIMEOUT_MS && g_core == adev.dev.data);
    return c->done ? 1 : 0;
}
int main(void) {
    u8 unaligned[sizeof(topology) + 1];
    u32 bad[sizeof(topology) / 4];
    memcpy(unaligned + 1, topology, sizeof(topology));
    assert(!q6core_validate_topologies(unaligned + 1, sizeof(topology)));
    for (size_t n = 0; n < sizeof(topology); ++n)
        assert(q6core_validate_topologies(topology, n) < 0);
    assert(q6core_validate_topologies(NULL, sizeof(topology)) == -EINVAL);
    assert(q6core_validate_topologies(topology, 65536) == -E2BIG);
    for (unsigned i = 0; i < 7; ++i) {
        memcpy(bad, topology, sizeof(bad));
        if (i == 0) bad[0] = 0;
        if (i == 1) bad[0] = UINT32_MAX;
        if (i == 2) bad[1] = 1;
        if (i == 3) bad[4] = UINT32_MAX;
        if (i == 4) bad[4] = 1; /* Trailing data. */
        if (i == 5) bad[0] = 2;
        if (i == 6) bad[4] = 3;
        assert(q6core_register_topologies(bad, sizeof(bad)) < 0);
    }
    assert(sends == 0 && allocations == 0);
    assert(q6core_register_topologies(topology, sizeof(topology)) == -ENODEV);
    assert(!allocations);
    assert(!q6core_probe(&adev));
    struct apr_device duplicate = {0};
    assert(q6core_probe(&duplicate) == -EBUSY && !duplicate.dev.data);
    fail_allocation = true;
    assert(q6core_register_topologies(topology, sizeof(topology)) == -ENOMEM);
    fail_allocation = false;
    for (unsigned i = 0; i < 100; ++i) {
        send_error = -EPIPE;
        assert(q6core_register_topologies(topology, sizeof(topology)) == -EPIPE);
        send_error = 0;
        skip_reply = true;
        assert(q6core_register_topologies(topology, sizeof(topology)) == -ETIMEDOUT);
        previous_token = token;
        reply(previous_token, AVCS_CMD_REGISTER_TOPOLOGIES, 8);
        assert(!g_core->topology_done.done);
        skip_reply = false;
        reply_status = 1;
        assert(q6core_register_topologies(topology, sizeof(topology)) == -EIO);
        reply_status = ADSP_EUNSUPPORTED;
        assert(q6core_register_topologies(topology, sizeof(topology)) == -EOPNOTSUPP);
        reply_status = 0;
        assert(!q6core_register_topologies(topology, sizeof(topology)));
        assert(allocations == 1 && !g_core->topology_token);
    }
    remove_during_wait = true;
    assert(!q6core_register_topologies(topology, sizeof(topology)));
    assert(!pthread_join(remover, NULL));
    assert(!pthread_barrier_destroy(&remove_started));
    assert(!g_core && !adev.dev.data && !allocations);
    reply(token, AVCS_CMD_REGISTER_TOPOLOGIES, 8);
    remove_during_wait = false;
    previous_token = token;
    assert(!q6core_probe(&adev));
    assert(!q6core_register_topologies(topology, sizeof(topology)));
    q6core_topology_token = UINT32_MAX;
    assert(q6core_register_topologies(topology, sizeof(topology)) == -EOVERFLOW);
    q6core_exit(&adev);
    assert(!allocations);
    puts("PASS: payload bounds, APR layout, send/reply errors, stale/duplicate replies, timeout, removal, reprobe, token exhaustion and allocation lifetime");
}
"""
with tempfile.TemporaryDirectory(prefix="q6core-test-", dir="/dev/shm") as temporary:
    root = Path(temporary)
    cfile = root / "test.c"
    cfile.write_text(shim + body + main)
    subprocess.run(
        ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-pthread",
         "-fsanitize=address,undefined", "-g", str(cfile), "-o", str(root / "test")],
        check=True,
    )
    subprocess.run([str(root / "test")], check=True)
