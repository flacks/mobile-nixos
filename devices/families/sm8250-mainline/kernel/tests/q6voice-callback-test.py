#!/usr/bin/env python3
"""Check actual service/callback lifetime with deterministic removal interleaving."""

from pathlib import Path
import re
import subprocess
import tempfile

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
                "--include=sound/soc/qcom/qdsp6/q6voice-common.c",
                str(patch),
            ],
            cwd=root,
            check=True,
            capture_output=True,
        )
    source = (root / "sound/soc/qcom/qdsp6/q6voice-common.c").read_text()
prefix = source[: source.index("static void q6voice_session_free")]
prefix = re.sub(r"^#include.*\n", "", prefix, flags=re.M)
start = source.index("int q6voice_common_callback(")
callback = source[
    start : source.index("EXPORT_SYMBOL_GPL(q6voice_common_callback);", start)
]
shim = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
struct device { void *data; int references; };
struct apr_device { struct device dev; };
struct apr_resp_pkt { struct { unsigned opcode, dest_port; } hdr; };
struct kref { unsigned references; };
struct mutex { int unused; };
typedef struct { int unused; } spinlock_t;
enum q6voice_service_type { Q6VOICE_SERVICE_MVM, Q6VOICE_SERVICE_CVS, Q6VOICE_SERVICE_CVP, Q6VOICE_SERVICE_COUNT };
#define Q6VOICE_PATH_COUNT 8
struct q6voice_session { struct kref refcount; };
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define DEFINE_SPINLOCK(name) spinlock_t name
#define EXPORT_SYMBOL_GPL(x)
#define GFP_KERNEL 0
#define dev_dbg(...) ((void)0)
#define dev_warn(...) ((void)0)
static int allocations;
static void *allocate(size_t size) { void *p = calloc(1, size); if (p) ++allocations; return p; }
#define kzalloc_obj(obj, flags) allocate(sizeof(obj))
static void kfree(void *p) { --allocations; free(p); }
static void put_device(struct device *d) { --d->references; }
static void get_device(struct device *d) { ++d->references; }
static void dev_set_drvdata(struct device *d, void *p) { d->data = p; }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static void kref_init(struct kref *r) { r->references = 1; }
static void kref_get(struct kref *r) { assert(r->references); ++r->references; }
static void kref_put(struct kref *r, void (*release)(struct kref *)) { assert(r->references); if (!--r->references) release(r); }
static void mutex_init(struct mutex *m) { (void)m; }
static void mutex_lock(struct mutex *m) { (void)m; }
static void mutex_unlock(struct mutex *m) { (void)m; }
static void spin_lock_init(spinlock_t *l) { (void)l; }
static void unlock(spinlock_t *l);
#define spin_lock_irqsave(lock, flags) ((void)(lock), (flags) = 0)
#define spin_unlock_irqrestore(lock, flags) ((void)(flags), unlock(lock))
static void q6voice_session_callback(struct q6voice_session *s, const struct apr_resp_pkt *p) { (void)s; (void)p; abort(); }
static void q6voice_session_free(struct kref *r) { (void)r; abort(); }
"""
main = r"""
static struct apr_device *remove_on_unlock;
static void unlock(spinlock_t *l)
{
    if (l == &q6voice_services_lock && remove_on_unlock) {
        struct apr_device *adev = remove_on_unlock;
        struct q6voice_service *v = dev_get_drvdata(&adev->dev);
        remove_on_unlock = NULL;
        q6voice_common_remove(adev);
        assert(v->dead);
        assert(allocations == 1); /* Callback owns the final service reference. */
    }
}
int main(void)
{
    struct apr_resp_pkt reply = { .hdr.dest_port = 0 };
    struct apr_device adev = { .dev.references = 1 };
    struct apr_device duplicate = { .dev.references = 1 };
    assert(q6voice_common_callback(&adev, &reply) == 0);
    for (unsigned i = 0; i < 100; ++i) {
        assert(q6voice_common_probe(&adev, Q6VOICE_SERVICE_MVM) == 0);
        assert(allocations == 1 && adev.dev.references == 2);
        assert(q6voice_common_probe(&duplicate, Q6VOICE_SERVICE_MVM) == -EEXIST);
        assert(allocations == 1 && duplicate.dev.references == 1);
        assert(duplicate.dev.data == NULL);
        remove_on_unlock = &adev;
        assert(q6voice_common_callback(&adev, &reply) == 0);
        assert(remove_on_unlock == NULL);
        assert(allocations == 0 && adev.dev.references == 1);
        assert(adev.dev.data == NULL);
        assert(q6voice_common_callback(&adev, &reply) == 0);
    }
    puts("PASS: callback holds service across removal; late callbacks drop; 100 cycles release all references");
}
"""
with tempfile.TemporaryDirectory(
    prefix="q6voice-callback-", dir="/dev/shm"
) as temporary:
    root = Path(temporary)
    cfile = root / "test.c"
    cfile.write_text(shim + prefix + callback + main)
    subprocess.run(
        [
            "cc",
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-g",
            str(cfile),
            "-o",
            str(root / "test"),
        ],
        check=True,
    )
    subprocess.run([str(root / "test")], check=True)
