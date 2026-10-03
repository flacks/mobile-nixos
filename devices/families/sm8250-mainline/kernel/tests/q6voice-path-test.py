#!/usr/bin/env python3
"""Compile the patched driver's actual path logic against fault-injected DSP calls."""

import os
import re
import subprocess
import tempfile
from pathlib import Path

kernel = Path(__file__).resolve().parents[1]
patches = sorted(kernel.joinpath("patches").glob("00*.patch"))
patches = [p for p in patches if int(p.name[:4]) >= 69]
shim = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint16_t u16;
typedef uint32_t u32;
struct device {
  int unused;
};
struct mutex {
  int held;
};
#define GFP_KERNEL 0
#define BIT(x) (1U << (x))
#define ERR_PTR(x) ((void *)(intptr_t)(x))
#define PTR_ERR(x) ((int)(intptr_t)(x))
#define IS_ERR(x) ((uintptr_t)(x) >= (uintptr_t)-4095)
#define EXPORT_SYMBOL_GPL(x)
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_LICENSE(x)
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)
#define dev_warn(...) ((void)0)
#define kzalloc_obj(x, flags) calloc(1, sizeof(x))
#define devm_kzalloc(dev, size, flags) calloc(1, size)
#define kfree(x) free(x)
static void mutex_destroy(struct mutex *m) { assert(!m->held); }
static void mutex_init(struct mutex *m) { m->held = 0; }
static void mutex_lock(struct mutex *m) {
  assert(!m->held);
  m->held = 1;
}
static void mutex_unlock(struct mutex *m) {
  assert(m->held);
  m->held = 0;
}
static int devm_add_action(struct device *d, void (*fn)(void *), void *v) {
  return 0;
}
enum q6voice_service_type {
  Q6VOICE_SERVICE_MVM,
  Q6VOICE_SERVICE_CVP,
  Q6VOICE_SERVICE_CVS,
  Q6VOICE_SERVICE_COUNT
};
struct q6voice_session {
  int magic;
};
static int fail_at, operation, alive, stop_calls;
static int step(void) { return ++operation == fail_at ? -EIO : 0; }
static struct q6voice_session *new_session(int expected_alive) {
  assert(alive == expected_alive);
  if (step())
    return ERR_PTR(-EIO);
  struct q6voice_session *s = calloc(1, sizeof(*s));
  assert(s);
  s->magic = 1234;
  ++alive;
  return s;
}
static int command(struct q6voice_session *s) {
  assert(s && !IS_ERR(s) && s->magic == 1234);
  return step();
}
static void q6voice_session_release(struct q6voice_session *s) {
  assert(s && !IS_ERR(s) && s->magic == 1234);
  s->magic = 0;
  --alive;
  free(s);
}
static struct q6voice_session *q6mvm_session_create(int path) {
  return new_session(0);
}
static __attribute__((unused)) struct q6voice_session *
q6cvs_session_create(int path) {
  return new_session(1);
}
static struct q6voice_session *q6cvp_session_create(int path, int t, int r,
                                                    u32 tt, u32 rt) {
  return new_session(2);
}
static struct q6voice_session *q6cvp_session_create_v3(int path, int t, int r,
                                                       u32 tt, u32 rt) {
  return new_session(2);
}
static int q6cvp_send_channel_info(struct q6voice_session *s, bool tx) {
  return command(s);
}
static int q6cvp_send_media_format(struct q6voice_session *s, int port,
                                   bool tx) {
  return command(s);
}
static int q6cvp_topology_commit(struct q6voice_session *s) {
  return command(s);
}
static int q6cvp_enable(struct q6voice_session *s, bool enable) {
  return command(s);
}
static int q6mvm_attach(struct q6voice_session *s, struct q6voice_session *cvp,
                        bool attach) {
  assert(cvp && !IS_ERR(cvp) && cvp->magic == 1234);
  return command(s);
}
static int q6mvm_start(struct q6voice_session *s, bool start) {
  if (!start)
    ++stop_calls;
  return command(s);
}
static int q6afe_get_port_id(int id) { return id + 100; }
"""
main = r"""
int main(void) {
  struct device dev = {0};
  const int path = Q6VOICE_PATH_VOICEMMODE1;
  /* Fail each of the eleven commands in the V3 initialization sequence. */
  for (int failure = 1; failure <= 11; ++failure) {
    operation = alive = stop_calls = 0;
    fail_at = failure;
    struct q6voice *v = q6voice_create(&dev, true);
    assert(!IS_ERR(v));
    assert(q6voice_set_port(v, path, true, 120) == 0);
    assert(q6voice_set_port(v, path, false, 20) == 0);
    assert(q6voice_start(v, path, true) == 0);
    assert(q6voice_set_port(v, path, true, 121) == -EBUSY);
    assert(q6voice_set_topology(v, path, false, 0) == -EBUSY);
    assert(q6voice_start(v, path, false) == -EIO);
    assert(!v->paths[path].runtime->active);
    q6voice_stop(v, path, false);
    q6voice_stop(v, path, true);
    assert(alive == 0 && !v->paths[path].runtime);
    q6voice_free(v);
    free(v);
  }
  /* Retry after CVP creation fails must reuse the retained MVM/CVS pair. */
  struct q6voice *retry = q6voice_create(&dev, true);
  fail_at = 3;
  operation = alive = stop_calls = 0;
  q6voice_set_port(retry, path, true, 120);
  q6voice_set_port(retry, path, false, 20);
  assert(q6voice_start(retry, path, true) == 0);
  assert(q6voice_start(retry, path, false) == -EIO);
  assert(alive == 2);
  fail_at = operation = 0;
  assert(q6voice_start(retry, path, false) == 0);
  assert(alive == 3 && retry->paths[path].runtime->active);
  q6voice_stop(retry, path, true);
  q6voice_stop(retry, path, false);
  assert(alive == 0);
  q6voice_free(retry);
  free(retry);
  /* Repeated calls must neither retain a session nor send a duplicate stop. */
  struct q6voice *v = q6voice_create(&dev, true);
  fail_at = operation = alive = stop_calls = 0;
  q6voice_set_port(v, path, true, 120);
  q6voice_set_port(v, path, false, 20);
  for (int i = 0; i < 100; ++i) {
    assert(q6voice_start(v, path, true) == 0);
    assert(q6voice_start(v, path, true) == -EALREADY);
    assert(q6voice_start(v, path, false) == 0);
    assert(v->paths[path].runtime->active && alive == 3);
    q6voice_stop(v, path, true);
    q6voice_stop(v, path, false);
    assert(alive == 0 && stop_calls == i + 1);
  }
  q6voice_free(v);
  free(v);
  /* An unset route must fail before sending any firmware command. */
  v = q6voice_create(&dev, true);
  operation = 0;
  assert(q6voice_start(v, path, true) == 0);
  assert(q6voice_start(v, path, false) == -EINVAL);
  assert(operation == 0);
  q6voice_free(v);
  assert(alive == 0);
  free(v);
  puts("PASS: eleven initialization failures, 100 call cycles, route ownership "
       "and missing-route rejection");
}
"""
with tempfile.TemporaryDirectory(prefix="q6voice-path-", dir="/dev/shm") as work:
    root = Path(work)
    # Apply only the actual voice path source and header from the series.
    for patch in patches:
        subprocess.run(
            [
                "git",
                "apply",
                "--unsafe-paths",
                "--include=sound/soc/qcom/qdsp6/q6voice.c",
                "--include=sound/soc/qcom/qdsp6/q6voice.h",
                str(patch),
            ],
            cwd=root,
            check=True,
            capture_output=True,
        )
    source = (root / "sound/soc/qcom/qdsp6/q6voice.c").read_text()
    header = (root / "sound/soc/qcom/qdsp6/q6voice.h").read_text()
    source = re.sub(r"^#include.*\n", "", source, flags=re.M)
    test = root / "test.c"
    test.write_text(shim + header + source + main)
    exe = root / "test"
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-Wno-unused-variable",
            "-fsanitize=address,undefined",
            "-g",
            str(test),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
