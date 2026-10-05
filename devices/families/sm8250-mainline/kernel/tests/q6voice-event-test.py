#!/usr/bin/env python3
"""Exercise real session event dispatch without completing pending commands."""

import argparse
import ast
import os
import re
import subprocess
import tempfile
from pathlib import Path

kernel = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument("--source", type=Path)
parser.add_argument("--work-dir", type=Path, default=Path("/dev/shm"))
args = parser.parse_args()
fixture = ast.parse(Path(__file__).with_name("q6voice-control-test.py").read_text())
shim = next(
    ast.literal_eval(node.value)
    for node in fixture.body
    if isinstance(node, ast.Assign)
    and any(isinstance(t, ast.Name) and t.id == "shim" for t in node.targets)
)

cases = r"""
static unsigned sends, events;
static int transport_error;
static void *expected_cookie;
static u32 last_token;
static int apr_send_pkt(struct apr_device *adev, struct apr_pkt *packet)
{
    (void)adev;
    assert(packet->hdr.src_port == Q6VOICE_PATH_VOICEMMODE1);
    assert(packet->hdr.dest_port == 42);
    assert(packet->hdr.token > last_token);
    last_token = packet->hdr.token;
    ++sends;
    return transport_error;
}
static void receive(void *cookie, const struct apr_resp_pkt *packet)
{
    assert(cookie == expected_cookie);
    assert(packet->hdr.opcode == 0x1133b);
    assert(packet->hdr.src_port == 42);
    assert(packet->payload_size == 32);
    ++events;
}
static void other_receive(void *cookie, const struct apr_resp_pkt *packet)
{
    (void)cookie;
    (void)packet;
    abort();
}
static void pending_unchanged(struct q6voice_session *s)
{
    assert(s->expected_opcode == 0x12345678);
    assert(s->expected_token == 99);
    assert(s->result == 7 && s->response == 11);
}
int main(void)
{
    struct apr_device adev = { .dev.references = 1 };
    unsigned char payload[33] = {0};
    int cookie, foreign_cookie;
    expected_cookie = &cookie;
    assert(q6voice_common_probe(&adev, Q6VOICE_SERVICE_CVP) == 0);
    struct q6voice_session *s = q6voice_session_alloc(Q6VOICE_SERVICE_CVP,
                                                    Q6VOICE_PATH_VOICEMMODE1);
    assert(!IS_ERR(s));
    assert(q6voice_session_set_event(s, 0x1133b, 32, receive, &cookie) == -EINVAL);
    s->handle = 42;
    assert(q6voice_session_set_event(s, 0, 32, receive, &cookie) == -EINVAL);
    assert(q6voice_session_set_event(s, APR_BASIC_RSP_RESULT, 32, receive, &cookie) == -EINVAL);
    assert(q6voice_session_set_event(s, 0x1133b, 0, receive, &cookie) == -EINVAL);
    assert(q6voice_session_set_event(s, 0x1133b, 32, NULL, &cookie) == -EINVAL);
    assert(q6voice_session_set_event(s, 0x1133b, 32, receive, &cookie) == 0);
    assert(q6voice_session_set_event(s, 0x1133b, 32, other_receive, &foreign_cookie) == -EBUSY);
    s->expected_opcode = 0x12345678;
    s->expected_token = 99;
    s->result = 7;
    s->response = 11;
    struct apr_resp_pkt event = {
        .hdr = { .opcode = 0x1133b, .src_port = 42,
                 .dest_port = Q6VOICE_PATH_VOICEMMODE1, .token = 99 },
        .payload = payload, .payload_size = 32,
    };
    q6voice_common_callback(&adev, &event);
    assert(events == 1);
    pending_unchanged(s);
    for (unsigned mode = 0; mode < 7; ++mode) {
        struct apr_resp_pkt bad = event;
        switch (mode) {
        case 0: bad.hdr.src_port = 41; break;
        case 1: bad.hdr.dest_port = Q6VOICE_PATH_VOICEMMODE2; break;
        case 2: bad.hdr.opcode = 0x1133c; break;
        case 3: bad.payload_size = 31; break;
        case 4: bad.payload_size = 33; break;
        case 5: bad.payload = NULL; break;
        case 6: bad.hdr.dest_port = Q6VOICE_CONTROL_PORT; break;
        }
        q6voice_common_callback(&adev, &bad);
        assert(events == 1);
        pending_unchanged(s);
    }
    assert(q6voice_session_clear_event(s, receive, &foreign_cookie) == -ENOENT);
    assert(q6voice_session_clear_event(s, other_receive, &cookie) == -ENOENT);
    q6voice_common_callback(&adev, &event);
    assert(events == 2);
    assert(q6voice_session_clear_event(s, receive, &cookie) == 0);
    q6voice_common_callback(&adev, &event);
    assert(events == 2);
    assert(q6voice_session_set_event(s, 0x1133b, 32, receive, &cookie) == 0);

    /* A mapped-buffer event is sent without waiting for a basic ACK. */
    struct apr_pkt push = { .hdr = { .pkt_size = 20, .opcode = 0x1133a } };
    assert(q6voice_common_send_event(s, &push.hdr) == 0);
    assert(sends == 1);
    pending_unchanged(s);
    transport_error = -ENETDOWN;
    assert(q6voice_common_send_event(s, &push.hdr) == -ENETDOWN);
    assert(sends == 2);
    pending_unchanged(s);
    transport_error = 0;
    struct apr_pkt invalid = push;
    invalid.hdr.pkt_size = 19;
    assert(q6voice_common_send_event(s, &invalid.hdr) == -EINVAL);
    invalid = push;
    invalid.hdr.opcode = 0;
    assert(q6voice_common_send_event(s, &invalid.hdr) == -EINVAL);
    assert(sends == 2);
    s->svc->next_token = U32_MAX;
    assert(q6voice_common_send_event(s, &push.hdr) == -EOVERFLOW);
    assert(sends == 2);
    pending_unchanged(s);

    /* A response opcode cannot also be owned by an event consumer. */
    u32 response = 55;
    assert(q6voice_common_send_response(s, &push.hdr, 0x1133b, 42, &response) == -EINVAL);
    assert(response == 0 && sends == 2);

    s->svc->dead = true;
    q6voice_common_callback(&adev, &event);
    assert(events == 2);
    assert(q6voice_common_send_event(s, &push.hdr) == -ENODEV);
    assert(q6voice_session_clear_event(s, receive, &cookie) == 0);
    assert(q6voice_session_set_event(s, 0x1133b, 32, receive, &cookie) == -ENODEV);
    s->handle = 0;
    q6voice_session_release(s);
    q6voice_common_remove(&adev);
    assert(allocations == 0 && adev.dev.references == 1);
    puts("PASS: event identity, payload bounds, ownership, no command completion, transport errors and teardown");
}
"""

race_cases = r"""
static int apr_send_pkt(struct apr_device *adev, struct apr_pkt *packet)
{
    (void)adev;
    (void)packet;
    abort();
}
static struct q6voice_session *session;
static int cookie;
static atomic_bool entered, release_callback, callback_returned, cleared;
static unsigned event_count;
static void receive(void *data, const struct apr_resp_pkt *packet)
{
    assert(data == &cookie && packet->payload_size == 32);
    ++event_count;
    atomic_store(&entered, true);
    /* Test-only parking makes the lock/removal interleaving deterministic. */
    while (!atomic_load(&release_callback))
        sched_yield();
    atomic_store(&callback_returned, true);
}
static void *dispatch(void *data)
{
    struct apr_device *adev = data;
    unsigned char payload[32] = {0};
    struct apr_resp_pkt packet = {
        .hdr = { .opcode = 0x1133b, .src_port = 42,
                 .dest_port = Q6VOICE_PATH_VOICEMMODE1 },
        .payload = payload, .payload_size = sizeof(payload),
    };
    q6voice_common_callback(adev, &packet);
    return NULL;
}
static void *remove_listener(void *data)
{
    (void)data;
    removal_thread = true;
    assert(q6voice_session_clear_event(session, receive, &cookie) == 0);
    assert(atomic_load(&callback_returned));
    atomic_store(&cleared, true);
    return NULL;
}
int main(void)
{
    struct apr_device adev = { .dev.references = 1 };
    pthread_t dispatcher, remover;
    assert(q6voice_common_probe(&adev, Q6VOICE_SERVICE_CVP) == 0);
    session = q6voice_session_alloc(Q6VOICE_SERVICE_CVP, Q6VOICE_PATH_VOICEMMODE1);
    assert(!IS_ERR(session));
    session->handle = 42;
    watched_lock = &session->lock;
    for (unsigned cycle = 0; cycle < 100; ++cycle) {
        atomic_store(&entered, false);
        atomic_store(&release_callback, false);
        atomic_store(&callback_returned, false);
        atomic_store(&cleared, false);
        atomic_store(&removal_attempted, false);
        assert(q6voice_session_set_event(session, 0x1133b, 32, receive, &cookie) == 0);
        assert(pthread_create(&dispatcher, NULL, dispatch, &adev) == 0);
        while (!atomic_load(&entered))
            sched_yield();
        assert(pthread_create(&remover, NULL, remove_listener, NULL) == 0);
        while (!atomic_load(&removal_attempted))
            sched_yield();
        assert(pthread_mutex_trylock(watched_lock) == EBUSY);
        assert(!atomic_load(&cleared));
        atomic_store(&release_callback, true);
        assert(pthread_join(dispatcher, NULL) == 0);
        assert(pthread_join(remover, NULL) == 0);
        assert(atomic_load(&cleared));
        dispatch(&adev);
        assert(event_count == cycle + 1);
    }
    session->handle = 0;
    q6voice_session_release(session);
    q6voice_common_remove(&adev);
    assert(allocations == 0 && adev.dev.references == 1);
    puts("PASS: 100 real-lock callback/removal interleavings; no callback after removal");
}
"""

race_shim = (
    shim.replace(
        "#include <assert.h>",
        "#include <assert.h>\n#include <pthread.h>\n#include <sched.h>\n#include <stdatomic.h>",
    )
    .replace(
        "typedef struct {\n    int unused;\n} spinlock_t;",
        "typedef pthread_mutex_t spinlock_t;",
    )
    .replace(
        "#define DEFINE_SPINLOCK(name) spinlock_t name",
        "#define DEFINE_SPINLOCK(name) spinlock_t name = PTHREAD_MUTEX_INITIALIZER",
    )
    .replace(
        "static void spin_lock_init(spinlock_t *l) {\n    (void)l;\n}",
        "static void spin_lock_init(spinlock_t *l) { assert(pthread_mutex_init(l, NULL) == 0); }",
    )
    .replace(
        "#define spin_lock_irqsave(lock, flags) ((void)(lock), (flags) = 0)",
        """static _Thread_local bool removal_thread;
static spinlock_t *watched_lock;
static atomic_bool removal_attempted;
static void acquire(spinlock_t *lock) {
    if (removal_thread && lock == watched_lock)
        atomic_store(&removal_attempted, true);
    assert(pthread_mutex_lock(lock) == 0);
}
#define spin_lock_irqsave(lock, flags) ((flags) = 0, acquire(lock))""",
    )
    .replace(
        "#define spin_unlock_irqrestore(lock, flags) ((void)(lock), (void)(flags))",
        "#define spin_unlock_irqrestore(lock, flags) ((void)(flags), assert(pthread_mutex_unlock(lock) == 0))",
    )
)


pending_shim = (
    race_shim.replace(
        "struct mutex {\n    int locked;\n};",
        "struct mutex { pthread_mutex_t native; };",
    )
    .replace(
        "static void mutex_init(struct mutex *m) {\n    m->locked = 0;\n}",
        "static void mutex_init(struct mutex *m) { assert(pthread_mutex_init(&m->native, NULL) == 0); }",
    )
    .replace(
        "static void mutex_lock(struct mutex *m) {\n    assert(!m->locked);\n    m->locked = 1;\n}",
        "static void mutex_lock(struct mutex *m) { assert(pthread_mutex_lock(&m->native) == 0); }",
    )
    .replace(
        "static void mutex_unlock(struct mutex *m) {\n    assert(m->locked);\n    m->locked = 0;\n}",
        "static void mutex_unlock(struct mutex *m) { assert(pthread_mutex_unlock(&m->native) == 0); }",
    )
    .replace(
        "#define wait_event_timeout(wait, condition, timeout)                                   \\\n    ((void)(wait), (void)(timeout), (condition) ? 1 : 0)",
        """struct q6voice_session;
static int test_wait_for_reply(struct q6voice_session *s);
#define wait_event_timeout(wait, condition, timeout) test_wait_for_reply(s)""",
    )
)

pending_cases = r"""
static atomic_bool command_waiting, push_returned, command_returned;
static struct q6voice_session *session;
static struct apr_hdr pending_header;
static unsigned sends;
static int test_wait_for_reply(struct q6voice_session *s)
{
    unsigned long flags;
    atomic_store(&command_waiting, true);
    for (;;) {
        spin_lock_irqsave(&s->lock, flags);
        bool done = !s->expected_opcode;
        spin_unlock_irqrestore(&s->lock, flags);
        if (done)
            return 1;
        sched_yield();
    }
}
static int apr_send_pkt(struct apr_device *adev, struct apr_pkt *packet)
{
    (void)adev;
    assert(packet->hdr.src_port == Q6VOICE_PATH_VOICEMMODE1);
    assert(packet->hdr.dest_port == 42);
    ++sends;
    if (packet->hdr.opcode == 0x12345678) {
        pending_header = packet->hdr;
    } else {
        assert(packet->hdr.opcode == 0x1133a);
        assert(packet->hdr.token > pending_header.token);
    }
    return 0;
}
static void *send_command(void *data)
{
    (void)data;
    struct apr_pkt packet = { .hdr = { .pkt_size = APR_HDR_SIZE, .opcode = 0x12345678 } };
    assert(q6voice_common_send(session, &packet.hdr) == 0);
    atomic_store(&command_returned, true);
    return NULL;
}
static void *send_push(void *data)
{
    (void)data;
    struct apr_pkt packet = { .hdr = { .pkt_size = APR_HDR_SIZE, .opcode = 0x1133a } };
    assert(q6voice_common_send_event(session, &packet.hdr) == 0);
    atomic_store(&push_returned, true);
    return NULL;
}
int main(void)
{
    struct apr_device adev = { .dev.references = 1 };
    pthread_t command, push;
    assert(q6voice_common_probe(&adev, Q6VOICE_SERVICE_CVP) == 0);
    session = q6voice_session_alloc(Q6VOICE_SERVICE_CVP, Q6VOICE_PATH_VOICEMMODE1);
    assert(!IS_ERR(session));
    session->handle = 42;
    assert(pthread_create(&command, NULL, send_command, NULL) == 0);
    while (!atomic_load(&command_waiting))
        sched_yield();
    /* The real command function owns this mutex throughout its reply wait. */
    assert(pthread_mutex_trylock(&session->svc->command_lock.native) == EBUSY);
    assert(pthread_create(&push, NULL, send_push, NULL) == 0);
    struct timespec start, now;
    assert(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
    while (!atomic_load(&push_returned)) {
        assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
        assert(now.tv_sec - start.tv_sec < 3);
        sched_yield();
    }
    assert(pthread_join(push, NULL) == 0);
    assert(!atomic_load(&command_returned));
    assert(sends == 2);
    assert(session->expected_opcode == pending_header.opcode);
    assert(session->expected_token == pending_header.token);
    assert(pthread_mutex_trylock(&session->svc->command_lock.native) == EBUSY);
    /* Only the matching ACK, not the buffer push, can finish the transaction. */
    struct aprv2_ibasic_rsp_result_t result = { .opcode = pending_header.opcode };
    struct apr_resp_pkt reply = {
        .hdr = { .opcode = APR_BASIC_RSP_RESULT, .src_port = 42,
                 .dest_port = Q6VOICE_PATH_VOICEMMODE1, .token = pending_header.token },
        .payload = &result, .payload_size = sizeof(result),
    };
    q6voice_common_callback(&adev, &reply);
    assert(pthread_join(command, NULL) == 0);
    assert(atomic_load(&command_returned));
    session->handle = 0;
    q6voice_session_release(session);
    q6voice_common_remove(&adev);
    assert(allocations == 0 && adev.dev.references == 1);
    puts("PASS: buffer push submits during a real command wait without completing or overwriting it");
}
"""

with tempfile.TemporaryDirectory(
    prefix="q6voice-event-", dir=args.work_dir
) as directory:
    root = Path(directory)
    if args.source:
        source = args.source / "sound/soc/qcom/qdsp6"
    else:
        for patch in sorted((kernel / "patches").glob("00*.patch")):
            if int(patch.name[:4]) < 69:
                continue
            subprocess.run(
                ["git", "apply", "--include=sound/soc/qcom/qdsp6/q6voice*", str(patch)],
                cwd=root,
                check=True,
                capture_output=True,
            )
        source = root / "sound/soc/qcom/qdsp6"
    body = "\n".join(
        re.sub(r"^#include.*\n", "", (source / name).read_text(), flags=re.MULTILINE)
        for name in ("q6voice.h", "q6voice-common.h", "q6voice-common.c")
    )
    for name, mocks, checks in (
        ("protocol", shim, cases),
        ("race", race_shim, race_cases),
        ("pending", pending_shim, pending_cases),
    ):
        test = root / (name + ".c")
        test.write_text(mocks + body + checks)
        binary = root / name
        subprocess.run(
            [
                os.environ.get("CC", "cc"),
                "-std=gnu11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-pthread",
                "-g",
                str(test),
                "-o",
                str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True, timeout=30)
