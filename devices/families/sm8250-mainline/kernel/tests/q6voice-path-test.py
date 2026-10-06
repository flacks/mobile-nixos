#!/usr/bin/env python3
"""Compile the patched driver's actual path logic against fault-injected DSP calls."""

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
struct module { int refs; bool unloading; };
static bool try_module_get(struct module *m) {
  if (m->unloading) return false;
  ++m->refs; return true;
}
static void module_put(struct module *m) { assert(m->refs > 0); --m->refs; }
#define DEFINE_MUTEX(name) struct mutex name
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
static int mute_error, mute_calls;
static bool last_mute, mute_lost_ack;
static struct mutex *mute_lock;
static int q6cvs_set_tx_mute(struct q6voice_session *s, bool mute) {
  if (mute_lock) assert(mute_lock->held);
  ++mute_calls;
  int ret = command(s);
  if (ret) return ret;
  if (mute_error) {
    if (mute_lost_ack) last_mute = mute;
    return mute_error;
  }
  last_mute = mute;
  return 0;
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
static struct module provider;
static int prepares, releases, prepare_error, release_error;
static bool ambiguous;
static int prepare_calibration(struct q6voice_session *mvm,
                               struct q6voice_session *cvs,
                               struct q6voice_session *cvp, void **cookie) {
  assert(alive == 3 && mvm->magic == 1234 && cvs->magic == 1234);
  assert(cvp->magic == 1234 && cvp != mvm && cvp != cvs);
  assert(mvm != cvs && provider.refs == 1 && !calibration_lock.held);
  assert(operation >= 8); /* Channel/media configuration and topology committed. */
  ++prepares;
  if (!prepare_error || ambiguous) *cookie = &provider;
  return prepare_error;
}
static int release_calibration(void *cookie) {
  assert(cookie == &provider && provider.refs == 1 && !calibration_lock.held);
  assert(alive == 3); /* Cleanup precedes session destruction. */
  ++releases;
  return release_error;
}
static const struct q6voice_calibration_ops ops = {
  .owner = &provider, .prepare = prepare_calibration, .release = release_calibration
};
static void calibration_tests(struct device *dev, int path) {
  assert(q6voice_calibration_register(-1, &ops) == -EINVAL);
  assert(q6voice_calibration_register(Q6VOICE_PATH_COUNT, &ops) == -EINVAL);
  assert(q6voice_calibration_register(path, NULL) == -EINVAL);
  assert(q6voice_calibration_unregister(path, &ops) == -ENOENT);
  /* Full cleanup, local rejection, ambiguous prepare, release timeout,
     each failed stop stage, and provider unload racing with prepare. */
  for (int mode = 0; mode < 8; ++mode) {
    struct q6voice *v = q6voice_create(dev, true);
    struct q6voice_path *p = &v->paths[path];
    fail_at = operation = stop_calls = prepares = releases = 0;
    prepare_error = (mode == 1 || mode == 2) ? -EIO : 0;
    ambiguous = mode == 2;
    release_error = mode == 3 ? -ETIMEDOUT : 0;
    provider.unloading = mode == 7;
    assert(q6voice_calibration_register(path, &ops) == 0);
    assert(q6voice_calibration_register(path, &ops) == -EBUSY);
    q6voice_set_port(v, path, true, 120);
    q6voice_set_port(v, path, false, 20);
    assert(q6voice_start(v, path, true) == 0);
    int started = q6voice_start(v, path, false);
    assert(started == (mode == 7 ? -ENODEV : prepare_error));
    if (mode >= 4 && mode <= 6) fail_at = operation + mode - 3;
    if (mode != 1 && mode != 7)
      assert(q6voice_calibration_unregister(path, &ops) == -EBUSY);
    q6voice_stop(v, path, true);
    int stopped = q6voice_stop(v, path, false);
    if (mode >= 2 && mode <= 6) {
      assert(p->runtime && p->runtime->quarantined && provider.refs == 1);
      assert(alive >= 2 && (mode == 2 || stopped < 0));
      int before = operation;
      assert(q6voice_start(v, path, true) == -EIO);
      assert(q6voice_start(v, path, false) == -EIO);
      assert(q6voice_stop(v, path, false) == 0);
      assert(before == operation && releases == (mode == 3));
      q6voice_free(v); /* Removal also retains the unsafe DMA owner. */
      assert(p->runtime && provider.refs == 1 && releases == (mode == 3));
      assert(q6voice_calibration_unregister(path, &ops) == -EBUSY);
      /* Simulated reboot: reclaim retained state only in the fixture. */
      for (int i = 0; i < Q6VOICE_SERVICE_COUNT; ++i)
        if (p->runtime->sessions[i]) q6voice_session_release(p->runtime->sessions[i]);
      free(p->runtime); p->runtime = NULL;
      provider.refs = 0; calibrations[path].users = 0;
    } else {
      assert(!p->runtime && !provider.refs && !alive);
      assert(releases == (mode == 0));
      q6voice_free(v);
    }
    assert(q6voice_calibration_unregister(path, &ops) == 0);
    assert(!alive && !provider.refs);
    free(v);
  }
  provider.unloading = false;
  prepare_error = release_error = fail_at = 0;
  /* Failed CVP setup never publishes calibration. An enable failure keeps
     the prepared provider for retry and releases it exactly once. */
  for (int i = 0; i < 40; ++i) {
    struct q6voice *v = q6voice_create(dev, true);
    prepares = releases = operation = 0;
    assert(q6voice_calibration_register(path, &ops) == 0);
    q6voice_set_port(v, path, true, 120);
    q6voice_set_port(v, path, false, 20);
    fail_at = i % 2 ? 10 : 3; /* CVP enable or creation. */
    assert(!q6voice_start(v, path, true));
    assert(q6voice_start(v, path, false) == -EIO);
    assert(prepares == i % 2 && alive == (i % 2 ? 3 : 2));
    fail_at = 0;
    assert(!q6voice_start(v, path, false));
    assert(prepares == 1 && provider.refs == 1);
    assert(!q6voice_stop(v, path, false));
    assert(!q6voice_stop(v, path, true));
    assert(releases == 1 && !alive && !provider.refs);
    assert(!q6voice_calibration_unregister(path, &ops));
    q6voice_free(v); free(v);
  }
}

static struct q6voice_path *volume_path;
static int volume_calls, volume_error;
static unsigned int last_volume;
static int set_rx_volume(void *cookie, unsigned int volume) {
  assert(cookie == &provider && provider.refs == 1 && alive == 3);
  assert(volume_path->lock.held && !calibration_lock.held);
  assert(prepares > releases && volume <= 100);
  ++volume_calls;
  if (!volume_error) last_volume = volume;
  return volume_error;
}
static const struct q6voice_calibration_ops volume_ops = {
  .owner = &provider, .prepare = prepare_calibration,
  .release = release_calibration, .set_rx_volume = set_rx_volume
};
static void volume_tests(struct device *dev, int path) {
  struct q6voice *v = q6voice_create(dev, true);
  volume_path = &v->paths[path];
  fail_at = operation = prepares = releases = volume_calls = 0;
  assert(!q6voice_calibration_register(path, &volume_ops));
  assert(q6voice_get_rx_volume(v, path) == 100);
  assert(q6voice_set_rx_volume(v, -1, 50) == -EINVAL);
  assert(q6voice_set_rx_volume(v, path, 101) == -EINVAL);
  assert(q6voice_get_rx_volume(v, Q6VOICE_PATH_COUNT) == -EINVAL);
  assert(q6voice_set_rx_volume(v, path, 25) == 1);
  assert(q6voice_set_rx_volume(v, path, 25) == 0 && !volume_calls);
  q6voice_set_port(v, path, true, 120);
  q6voice_set_port(v, path, false, 20);
  assert(!q6voice_start(v, path, true));
  volume_error = -ETIMEDOUT;
  assert(q6voice_start(v, path, false) == -ETIMEDOUT);
  assert(operation == 8); /* Volume must precede processor enable. */
  assert(!volume_path->runtime->active && volume_calls == 1);
  assert(prepares == 1 && q6voice_get_rx_volume(v, path) == 25);
  volume_error = 0;
  assert(!q6voice_start(v, path, false));
  assert(volume_calls == 2 && last_volume == 25 && prepares == 1);
  assert(q6voice_set_rx_volume(v, path, 50) == 1);
  assert(last_volume == 50 && q6voice_get_rx_volume(v, path) == 50);
  volume_error = -EINVAL;
  assert(q6voice_set_rx_volume(v, path, 75) == -EINVAL);
  assert(last_volume == 50 && q6voice_get_rx_volume(v, path) == 50);
  volume_error = 0;
  int before = volume_calls;
  volume_path->runtime->quarantined = true;
  assert(q6voice_set_rx_volume(v, path, 75) == -EIO);
  assert(before == volume_calls);
  volume_path->runtime->quarantined = false;
  assert(!q6voice_stop(v, path, true));
  assert(q6voice_set_rx_volume(v, path, 75) == 1 && volume_calls == before);
  /* Reopening one direction replays the new value on the retained session. */
  assert(!q6voice_start(v, path, true));
  assert(last_volume == 75 && volume_calls == before + 1 && prepares == 1);
  assert(!q6voice_stop(v, path, false));
  assert(!q6voice_stop(v, path, true));
  assert(!alive && !provider.refs && releases == 1);
  assert(!q6voice_start(v, path, true));
  assert(!q6voice_start(v, path, false));
  assert(prepares == 2 && last_volume == 75);
  assert(!q6voice_stop(v, path, true));
  assert(!q6voice_stop(v, path, false));
  assert(releases == 2 && !alive && !provider.refs);
  assert(!q6voice_calibration_unregister(path, &volume_ops));
  assert(!q6voice_calibration_register(path, &ops));
  assert(!q6voice_start(v, path, true));
  assert(!q6voice_start(v, path, false));
  assert(q6voice_set_rx_volume(v, path, 50) == -EOPNOTSUPP);
  assert(q6voice_get_rx_volume(v, path) == 75);
  assert(!q6voice_stop(v, path, true));
  assert(!q6voice_stop(v, path, false));
  assert(!q6voice_calibration_unregister(path, &ops));
  q6voice_free(v); free(v);
}
static void mute_tests(struct device *dev, int path) {
  struct q6voice *v = q6voice_create(dev, true);
  struct q6voice_path *p = &v->paths[path];
  mute_lock = &p->lock;
  fail_at = operation = mute_calls = mute_error = 0;
  assert(q6voice_get_tx_mute(v, path) == 0);
  assert(q6voice_get_tx_mute(v, -1) == -EINVAL);
  assert(q6voice_set_tx_mute(v, Q6VOICE_PATH_COUNT, true) == -EINVAL);
  assert(q6voice_set_tx_mute(v, path, true) == 1);
  assert(q6voice_set_tx_mute(v, path, true) == 0 && !mute_calls);
  q6voice_set_port(v, path, true, 120);
  q6voice_set_port(v, path, false, 20);
  assert(!q6voice_start(v, path, true));
  mute_error = -ETIMEDOUT;
  assert(q6voice_start(v, path, false) == -ETIMEDOUT);
  assert(!p->runtime->active && operation == 9 && mute_calls == 1);
  assert(q6voice_get_tx_mute(v, path) == 1);
  mute_error = 0;
  assert(!q6voice_start(v, path, false));
  assert(p->runtime->active && last_mute && mute_calls == 2);
  assert(q6voice_set_tx_mute(v, path, false) == 1);
  assert(!last_mute && q6voice_get_tx_mute(v, path) == 0);
  mute_error = -EIO;
  assert(q6voice_set_tx_mute(v, path, true) == -EIO);
  assert(!last_mute && q6voice_get_tx_mute(v, path) == 0);
  mute_error = 0;
  p->runtime->quarantined = true;
  int before = mute_calls;
  assert(q6voice_set_tx_mute(v, path, true) == -EIO);
  assert(mute_calls == before);
  p->runtime->quarantined = false;
  assert(!q6voice_stop(v, path, true));
  assert(q6voice_set_tx_mute(v, path, true) == 1);
  assert(mute_calls == before);
  assert(!q6voice_start(v, path, true));
  assert(last_mute && mute_calls == before + 1);
  assert(!q6voice_stop(v, path, true));
  assert(!q6voice_stop(v, path, false));
  assert(!p->runtime && !alive);
  assert(!q6voice_start(v, path, true));
  assert(!q6voice_start(v, path, false));
  assert(last_mute && mute_calls == before + 2);
  assert(!q6voice_stop(v, path, true));
  assert(!q6voice_stop(v, path, false));
  q6voice_free(v); free(v);
  mute_lock = NULL;
}

static void inhibit_tests(struct device *dev, int path) {
  struct q6voice *v = q6voice_create(dev, true);
  struct q6voice_path *p = &v->paths[path];
  mute_lock = &p->lock;
  fail_at = operation = mute_calls = mute_error = 0;
  assert(q6voice_get_tx_inhibit(v, path) == 0);
  assert(q6voice_get_tx_inhibit(v, -1) == -EINVAL);
  assert(q6voice_set_tx_inhibit(v, Q6VOICE_PATH_COUNT, true) == -EINVAL);
  assert(q6voice_set_tx_inhibit(v, path, true) == 1);
  assert(q6voice_set_tx_inhibit(v, path, true) == 0 && !mute_calls);
  assert(!q6voice_get_tx_mute(v, path)); /* Hold is not user intent. */
  q6voice_set_port(v, path, true, 120);
  q6voice_set_port(v, path, false, 20);
  assert(!q6voice_start(v, path, true));
  mute_error = -ETIMEDOUT;
  assert(q6voice_start(v, path, false) == -ETIMEDOUT);
  assert(!p->runtime->active && mute_calls == 1);
  mute_error = 0;
  assert(!q6voice_start(v, path, false));
  assert(p->runtime->active && last_mute);
  /* UCM may repeatedly restore either user switch while replacing profiles. */
  for (int i = 0; i < 20; ++i) {
    int user_mute = !(i % 2);
    assert(q6voice_set_tx_mute(v, path, user_mute) == 1);
    assert(q6voice_get_tx_mute(v, path) == user_mute);
    assert(q6voice_get_tx_inhibit(v, path) == 1 && last_mute);
  }
  /* Releasing a hold must preserve a separately muted user microphone. */
  assert(q6voice_set_tx_mute(v, path, true) == 1);
  assert(q6voice_set_tx_inhibit(v, path, false) == 1 && last_mute);
  assert(q6voice_get_tx_mute(v, path) == 1);
  assert(q6voice_set_tx_mute(v, path, false) == 1 && !last_mute);
  /* Failed assertion never reports success or changes the acknowledged state. */
  mute_error = -EIO;
  assert(q6voice_set_tx_inhibit(v, path, true) == -EIO);
  assert(!q6voice_get_tx_inhibit(v, path) && !last_mute);
  mute_error = 0;
  assert(q6voice_set_tx_inhibit(v, path, true) == 1 && last_mute);
  /* A failed release retains the hold; the next UCM write still sends mute. */
  mute_error = -ETIMEDOUT;
  assert(q6voice_set_tx_inhibit(v, path, false) == -ETIMEDOUT);
  assert(q6voice_get_tx_inhibit(v, path) == 1);
  mute_error = 0;
  assert(q6voice_set_tx_mute(v, path, false) == 0 && last_mute);
  int before = mute_calls;
  assert(q6voice_set_tx_inhibit(v, path, true) == 0);
  assert(mute_calls == before + 1 && last_mute); /* Reassert even if unchanged. */
  p->runtime->quarantined = true;
  before = mute_calls;
  assert(q6voice_set_tx_inhibit(v, path, false) == -EIO);
  assert(mute_calls == before && q6voice_get_tx_inhibit(v, path));
  p->runtime->quarantined = false;
  /* Native profile teardown/recreation does not clear the independent hold. */
  assert(!q6voice_stop(v, path, true));
  assert(!q6voice_stop(v, path, false));
  assert(!alive && !p->runtime);
  assert(q6voice_set_tx_mute(v, path, true) == 1);
  assert(q6voice_set_tx_mute(v, path, false) == 1);
  assert(mute_calls == before);
  assert(!q6voice_start(v, path, true));
  assert(!q6voice_start(v, path, false));
  assert(last_mute && mute_calls == before + 1);
  assert(q6voice_set_tx_inhibit(v, path, false) == 1 && !last_mute);
  /* A timeout can follow an applied command. Getters describe the last
     acknowledged request, not proof of the DSP's current state. */
  mute_lost_ack = true;
  mute_error = -ETIMEDOUT;
  assert(q6voice_set_tx_inhibit(v, path, true) == -ETIMEDOUT);
  assert(last_mute && !q6voice_get_tx_inhibit(v, path));
  mute_error = 0;
  assert(q6voice_set_tx_inhibit(v, path, false) == 0 && !last_mute);
  assert(q6voice_set_tx_inhibit(v, path, true) == 1 && last_mute);
  mute_error = -ETIMEDOUT;
  assert(q6voice_set_tx_inhibit(v, path, false) == -ETIMEDOUT);
  assert(!last_mute && q6voice_get_tx_inhibit(v, path));
  mute_error = 0;
  assert(q6voice_set_tx_inhibit(v, path, true) == 0 && last_mute);
  assert(q6voice_set_tx_inhibit(v, path, false) == 1 && !last_mute);
  mute_lost_ack = false;
  assert(!q6voice_stop(v, path, true));
  assert(!q6voice_stop(v, path, false));
  q6voice_free(v); free(v);
  mute_lock = NULL;
}

int main(void) {
  struct device dev = {0};
  const int path = Q6VOICE_PATH_VOICEMMODE1;
  /* Fail each of the twelve commands in the V3 initialization sequence. */
  for (int failure = 1; failure <= 12; ++failure) {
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
  calibration_tests(&dev, path);
  volume_tests(&dev, path);
  mute_tests(&dev, path);
  inhibit_tests(&dev, path);
  puts("PASS: calibration ordering, ownership, timeout quarantine; twelve initialization failures, 100 call cycles, route ownership "
       "and missing-route rejection; volume ordering, replay, errors and ALSA change semantics; microphone mute and independent inhibit ordering, errors and replay");
}
"""
with tempfile.TemporaryDirectory(prefix="q6voice-path-", dir=args.work_dir) as work:
    root = Path(work)
    source_root = args.source or root
    if args.source is None:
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
    source = (source_root / "sound/soc/qcom/qdsp6/q6voice.c").read_text()
    header = (source_root / "sound/soc/qcom/qdsp6/q6voice.h").read_text()
    source = re.sub(r"^#include.*\n", "", source, flags=re.MULTILINE)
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
