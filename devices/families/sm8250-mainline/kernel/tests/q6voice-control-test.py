#!/usr/bin/env python3
"""Compile the real voice command implementation with a synthetic APR peer."""

import re
import subprocess
import tempfile
from pathlib import Path

kernel = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="q6voice-source-", dir="/dev/shm") as temporary:
    root = Path(temporary)
    for patch in sorted(kernel.joinpath("patches").glob("00*.patch")):
        if int(patch.name[:4]) < 69:
            continue
        subprocess.run(
            [
                "git",
                "apply",
                "--unsafe-paths",
                "--include=sound/soc/qcom/qdsp6/q6voice*",
                str(patch),
            ],
            cwd=root,
            check=True,
            capture_output=True,
        )
    source = root / "sound/soc/qcom/qdsp6"
    body = "\n".join(
        re.sub(r"^#include.*\n", "", (source / name).read_text(), flags=re.MULTILINE)
        for name in ["q6voice.h", "q6voice-common.h", "q6voice-common.c"]
    )
shim = r"""

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint16_t u16;
typedef uint32_t u32;
struct device {
    void *data;
    int references;
};
struct apr_device {
    struct device dev;
};
struct apr_hdr {
    u16 hdr_field, pkt_size;
    uint8_t src_svc, src_domain;
    u16 src_port;
    uint8_t dest_svc, dest_domain;
    u16 dest_port;
    u32 token, opcode;
};
struct apr_pkt {
    struct apr_hdr hdr;
};
struct apr_resp_pkt {
    struct apr_hdr hdr;
    void *payload;
    size_t payload_size;
};
struct aprv2_ibasic_rsp_result_t {
    u32 opcode, status;
};
struct kref {
    unsigned references;
};
struct mutex {
    int locked;
};
typedef struct {
    int unused;
} spinlock_t;
typedef int wait_queue_head_t;
#define container_of(ptr, type, member)                                                \
    ((type *)((char *)(ptr) - offsetof(type, member)))
#define DEFINE_SPINLOCK(name) spinlock_t name
#define EXPORT_SYMBOL_GPL(x)
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_LICENSE(x)
#define GFP_KERNEL 0
#define dev_dbg(...) ((void)0)
#define dev_warn(...) ((void)0)
#define dev_err(...) ((void)0)
#define ERR_PTR(error) ((void *)(intptr_t)(error))
#define PTR_ERR(ptr) ((intptr_t)(ptr))
#define IS_ERR(ptr) ((uintptr_t)(ptr) >= (uintptr_t)-4095)
#define APR_HDR_SIZE 20
#define APR_BASIC_RSP_RESULT 0x110e8
#define APR_MSG_TYPE_SEQ_CMD 0
#define APR_PKT_VER 0
#define U32_MAX UINT32_MAX
#define APR_HDR_LEN(size) ((size) / 4)
#define APR_HDR_FIELD(type, len, version) (((type) << 8) | ((len) << 4) | (version))
static int allocations;
static bool fail_allocation;
static void *allocate(size_t size) {
    if (fail_allocation)
        return NULL;
    void *p = calloc(1, size);
    if (p)
        ++allocations;
    return p;
}
#define kzalloc_obj(obj, flags) allocate(sizeof(obj))
static void kfree(void *p) {
    --allocations;
    free(p);
}
static void put_device(struct device *d) {
    assert(d->references);
    --d->references;
}
static void get_device(struct device *d) {
    ++d->references;
}
static void dev_set_drvdata(struct device *d, void *p) {
    d->data = p;
}
static void *dev_get_drvdata(struct device *d) {
    return d->data;
}
static void kref_init(struct kref *r) {
    r->references = 1;
}
static void kref_get(struct kref *r) {
    assert(r->references);
    ++r->references;
}
static void kref_put(struct kref *r, void (*release)(struct kref *)) {
    assert(r->references);
    if (!--r->references)
        release(r);
}
static void mutex_init(struct mutex *m) {
    m->locked = 0;
}
static void mutex_lock(struct mutex *m) {
    assert(!m->locked);
    m->locked = 1;
}
static void mutex_unlock(struct mutex *m) {
    assert(m->locked);
    m->locked = 0;
}
static void spin_lock_init(spinlock_t *l) {
    (void)l;
}
#define spin_lock_irqsave(lock, flags) ((void)(lock), (flags) = 0)
#define spin_unlock_irqrestore(lock, flags) ((void)(lock), (void)(flags))
#define init_waitqueue_head(wait) (*(wait) = 0)
#define wake_up(wait) ((void)(wait))
#define READ_ONCE(value) (value)
#define msecs_to_jiffies(value) (value)
#define wait_event_timeout(wait, condition, timeout)                                   \
    ((void)(wait), (void)(timeout), (condition) ? 1 : 0)
static int apr_send_pkt(struct apr_device *adev, struct apr_pkt *packet);
"""
tests = r"""

enum peer_mode {
    OK,
    NACK,
    SEND_ERROR,
    NO_REPLY,
    BAD_TOKEN,
    BAD_OPCODE,
    BAD_PORT,
    SHORT_REPLY,
    NESTED
};
static enum peer_mode mode;
static unsigned sent, destroys;
static u32 previous_token;
static struct apr_resp_pkt last_reply;
static struct aprv2_ibasic_rsp_result_t last_result;
static int map_mode;
static u32 map_handle = 0x12345678;

static int apr_send_pkt(struct apr_device *adev, struct apr_pkt *packet) {
    struct apr_hdr *hdr = &packet->hdr;
    sent++;
    assert(hdr->token > previous_token);
    previous_token = hdr->token;
    if (hdr->opcode == APRV2_IBASIC_CMD_DESTROY_SESSION) {
        assert(hdr->src_port != Q6VOICE_CONTROL_PORT && hdr->dest_port == 42);
        destroys++;
    }
    if (hdr->src_port == Q6VOICE_CONTROL_PORT)
        assert(hdr->dest_port == 0);
    last_result = (struct aprv2_ibasic_rsp_result_t){.opcode = hdr->opcode,
                                                     .status = mode == NACK ? 7 : 0};
    last_reply = (struct apr_resp_pkt){
        .hdr = {.opcode = APR_BASIC_RSP_RESULT,
                .src_port = hdr->src_port == Q6VOICE_CONTROL_PORT ? 0 : 42,
                .dest_port = hdr->src_port,
                .token = hdr->token},
        .payload = &last_result,
        .payload_size = sizeof(last_result),
    };
    if (!map_mode && hdr->src_port == Q6VOICE_CONTROL_PORT) {
        struct apr_resp_pkt unsolicited = last_reply;
        struct q6voice_service *v = dev_get_drvdata(&adev->dev);
        unsolicited.hdr.opcode = 0;
        q6voice_common_callback(adev, &unsolicited);
        assert(v->control && v->control->expected_opcode == hdr->opcode);
    }
    if (mode == SEND_ERROR)
        return -ENETDOWN;
    if (mode == NO_REPLY)
        return 0;
    if (mode == BAD_TOKEN)
        last_reply.hdr.token--;
    if (mode == BAD_OPCODE)
        last_result.opcode++;
    if (mode == BAD_PORT)
        last_reply.hdr.src_port++;
    if (mode == SHORT_REPLY)
        last_reply.payload_size--;
    if (mode == NESTED) {
        struct apr_hdr nested = {.pkt_size = APR_HDR_SIZE, .opcode = 0x1333b};
        assert(q6voice_service_command(Q6VOICE_SERVICE_MVM, &nested) == -EBUSY);
    }
    if (map_mode != 7)
        q6voice_common_callback(adev, &last_reply);
    if (map_mode) {
        struct q6voice_session *s = dev_get_drvdata(&adev->dev)
            ? ((struct q6voice_service *)dev_get_drvdata(&adev->dev))
                  ->sessions[hdr->src_port] : NULL;
        assert(s && s->expected_opcode); /* Basic success is not a map handle. */
        if (map_mode == 6) return 0; /* Basic ACK alone is insufficient. */
        struct apr_resp_pkt reply = last_reply;
        reply.hdr.src_port = 0; /* CVD map replies use the global MVM endpoint. */
        reply.hdr.opcode = 0x11336;
        reply.payload = &map_handle;
        reply.payload_size = sizeof(map_handle);
        if (map_mode == 2) reply.hdr.token--;
        if (map_mode == 3) reply.hdr.opcode++;
        if (map_mode == 4) reply.hdr.src_port++;
        if (map_mode == 5) reply.payload_size--;
        q6voice_common_callback(adev, &reply);
    }
    return 0;
}

int main(void) {
    struct apr_device adev = {.dev.references = 1};
    struct apr_hdr command = {.pkt_size = APR_HDR_SIZE, .opcode = 0x1333b};
    const int errors[] = {0,          -EIO,       -ENETDOWN,  -ETIMEDOUT, -ETIMEDOUT,
                          -ETIMEDOUT, -ETIMEDOUT, -ETIMEDOUT, 0};
    assert(q6voice_service_command(Q6VOICE_SERVICE_MVM, &command) == -ENODEV);
    assert(q6voice_service_command(Q6VOICE_SERVICE_COUNT, &command) == -EINVAL);
    assert(q6voice_common_probe(&adev, Q6VOICE_SERVICE_MVM) == 0);
    struct q6voice_service *svc = dev_get_drvdata(&adev.dev);
    fail_allocation = true;
    assert(q6voice_service_command(Q6VOICE_SERVICE_MVM, &command) == -ENOMEM);
    fail_allocation = false;
    assert(allocations == 1 && adev.dev.references == 2);
    for (unsigned cycle = 0; cycle < 100; cycle++) {
        mode = OK;
        struct apr_hdr create = {.pkt_size = APR_HDR_SIZE, .opcode = 0x110ff};
        struct q6voice_session *session = q6voice_session_create(
            Q6VOICE_SERVICE_MVM, Q6VOICE_PATH_VOICEMMODE1, &create);
        assert(!IS_ERR(session) && session->handle == 42);
        for (unsigned m = 0; m < sizeof(errors) / sizeof(errors[0]); m++) {
            mode = m;
            unsigned before = sent, before_destroy = destroys;
            assert(q6voice_service_command(Q6VOICE_SERVICE_MVM, &command) == errors[m]);
            assert(sent == before + 1 && destroys == before_destroy);
            assert(svc->control == NULL &&
                   svc->sessions[Q6VOICE_PATH_VOICEMMODE1] == session);
            assert(allocations == 2);
            q6voice_common_callback(
                &adev, &last_reply); /* A released control slot ignores late replies. */
            assert(allocations == 2);
        }
        mode = OK;
        q6voice_session_release(session);
        assert(allocations == 1 && svc->sessions[Q6VOICE_PATH_VOICEMMODE1] == NULL);
    }
    mode = OK;
    struct apr_hdr create = {.pkt_size = APR_HDR_SIZE, .opcode = 0x110ff};
    struct q6voice_session *s = q6voice_session_create(
        Q6VOICE_SERVICE_MVM, Q6VOICE_PATH_VOICEMMODE1, &create);
    assert(!IS_ERR(s));
    struct apr_hdr map = {.pkt_size = APR_HDR_SIZE, .opcode = 0x11334};
    u32 handle;
    for (map_mode = 1; map_mode <= 7; ++map_mode) {
        handle = 0xbad;
        int rc = q6voice_common_send_response(s, &map, 0x11336, 0, &handle);
        assert(rc == ((map_mode == 1 || map_mode == 7) ? 0 : -ETIMEDOUT));
        assert(handle == ((map_mode == 1 || map_mode == 7) ? map_handle : 0));
    }
    map_mode = 0;
    mode = NACK;
    assert(q6voice_common_send_response(s, &map, 0x11336, 0, &handle) == -EIO);
    assert(handle == 0);
    mode = OK;
    assert(q6voice_common_send_response(s, &map, APR_BASIC_RSP_RESULT, 0, &handle) == -EINVAL);
    assert(q6voice_common_send_response(s, &map, 0x11336, 0, NULL) == -EINVAL);
    q6voice_session_release(s);
    unsigned before = sent;
    svc->next_token = U32_MAX;
    assert(q6voice_service_command(Q6VOICE_SERVICE_MVM, &command) == -EOVERFLOW);
    assert(sent == before);
    q6voice_common_remove(&adev);
    assert(allocations == 0 && adev.dev.references == 1);
    assert(q6voice_service_command(Q6VOICE_SERVICE_MVM, &command) == -ENODEV);
    q6voice_common_callback(&adev, &last_reply);
    puts("PASS: 900 global commands; port-zero success, NACK, stale replies, timeout, "
         "allocation failure, concurrent slot and normal-session isolation; "
         "dedicated response matching and token exhaustion");
}
"""
with tempfile.TemporaryDirectory(prefix="oneplus8-voice-control-", dir="/dev/shm") as d:
    root = Path(d)
    cfile = root / "test.c"
    cfile.write_text(shim + body + tests)
    subprocess.run(
        [
            "cc",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-g",
            "-fsanitize=address,undefined",
            str(cfile),
            "-o",
            str(root / "test"),
        ],
        check=True,
    )
    subprocess.run([str(root / "test")], check=True)
