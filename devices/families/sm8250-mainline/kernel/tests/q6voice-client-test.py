#!/usr/bin/env python3
"""Check real voice-session client attachment, ordering and quarantine."""

import argparse
import ast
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
fixture = ast.parse(Path(__file__).with_name("q6voice-path-test.py").read_text())
shim = next(
    ast.literal_eval(node.value)
    for node in fixture.body
    if isinstance(node, ast.Assign)
    and any(isinstance(t, ast.Name) and t.id == "shim" for t in node.targets)
)
shim = shim.replace(
    "#include <assert.h>",
    "#include <assert.h>\n#include <pthread.h>\n#include <stdatomic.h>\n"
    "static atomic_bool callback_active;",
).replace(
    "if (!start)\n    ++stop_calls;",
    "if (!start) { assert(!callback_active); ++stop_calls; }",
)

cases = r"""
static struct module client_module, calibration_module;
static int connected, disconnected, calibration_released;
static int client_start_error, client_stop_error;
static bool uncertain;
static pthread_t callback;
static atomic_bool callback_finish;
static void *run_callback(void *unused)
{
    callback_active = true;
    while (!callback_finish) { }
    callback_active = false;
    return NULL;
}
static int client_start(struct device *dev, struct q6voice_session *mvm,
                        struct q6voice_session *cvp, void **cookie)
{
    assert(alive == 3 && mvm->magic == 1234 && cvp->magic == 1234);
    assert(client_module.refs == 1 && !client_lock.held && stop_calls == 0);
    ++connected;
    *cookie = (!client_start_error || uncertain) ? &connected : NULL;
    if (*cookie) {
        assert(pthread_create(&callback, NULL, run_callback, NULL) == 0);
        while (!callback_active) { }
    }
    return client_start_error;
}
static int client_stop(void *cookie)
{
    assert(cookie == &connected && alive == 3 && stop_calls == 0);
    assert(client_module.refs == 1 && calibration_released == 0);
    ++disconnected;
    callback_finish = true;
    assert(pthread_join(callback, NULL) == 0 && !callback_active);
    return client_stop_error;
}
static int calibration_prepare(struct q6voice_session *mvm,
                               struct q6voice_session *cvs,
                               struct q6voice_session *cvp, void **cookie)
{
    assert(alive == 3 && calibration_module.refs == 1 && connected == 0);
    *cookie = &calibration_released;
    return 0;
}
static int calibration_release(void *cookie)
{
    assert(cookie == &calibration_released && calibration_module.refs == 1);
    assert(disconnected == 1 && client_module.refs == 0 && stop_calls == 1);
    ++calibration_released;
    return 0;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    unsigned mode = strtoul(argv[1], NULL, 10);
    struct device dev = {};
    struct q6voice *v = q6voice_create(&dev, true);
    enum q6voice_path_type path = Q6VOICE_PATH_VOICEMMODE1;
    const struct q6voice_client_ops ops = {
        .owner = &client_module, .start = client_start, .stop = client_stop,
    }, other = ops;
    const struct q6voice_calibration_ops calibration = {
        .owner = &calibration_module, .prepare = calibration_prepare,
        .release = calibration_release,
    };
    assert(!IS_ERR(v));
    assert(q6voice_set_port(v, path, false, 3) == 0);
    assert(q6voice_set_port(v, path, true, 2) == 0);
    assert(q6voice_client_register(Q6VOICE_PATH_COUNT, &ops) == -EINVAL);
    assert(q6voice_client_register(path, NULL) == -EINVAL);
    if (mode == 7) {
        assert(q6voice_start(v, path, false) == 0);
        assert(q6voice_start(v, path, true) == 0);
        assert(connected == 0 && client_module.refs == 0);
        assert(q6voice_stop(v, path, false) == 0);
        assert(q6voice_stop(v, path, true) == 0 && alive == 0);
        free(v); return 0;
    }
    assert(q6voice_client_register(path, &ops) == 0);
    assert(q6voice_client_register(path, &ops) == -EBUSY);
    assert(q6voice_client_unregister(path, &other) == -ENOENT);
    if (mode == 1 || mode == 2 || mode == 8) client_start_error = -EIO;
    if (mode == 2 || mode == 8) uncertain = true;
    if (mode == 2) client_stop_error = -ETIMEDOUT;
    if (mode == 3) client_stop_error = -ETIMEDOUT;
    if (mode == 4) client_module.unloading = true;
    if (mode == 5) fail_at = 1;
    if (mode == 6) assert(q6voice_calibration_register(path, &calibration) == 0);
    assert(q6voice_start(v, path, false) == 0 && connected == 0);
    int ret = q6voice_start(v, path, true);
    if (mode == 1 || mode == 2 || mode == 4 || mode == 5 || mode == 8) {
        assert(ret < 0);
        if (mode == 2) {
            assert(disconnected == 1 && !callback_active && stop_calls == 1);
            assert(v->paths[path].runtime->quarantined && client_module.refs == 1);
            assert(q6voice_client_unregister(path, &ops) == -EBUSY);
            assert(q6voice_stop(v, path, false) == -EIO && alive == 3);
            return 0; /* Deliberately retained until reboot/process exit. */
        }
        assert(client_module.refs == 0 && disconnected == (mode == 8));
        assert(q6voice_stop(v, path, false) == 0 && alive == 0);
    } else {
        assert(ret == 0 && connected == 1 && client_module.refs == 1);
        assert(q6voice_client_unregister(path, &ops) == -EBUSY);
        assert(q6voice_stop(v, path, false) == 0 && disconnected == 1);
        if (mode == 3) {
            assert(q6voice_stop(v, path, true) == -EIO && alive == 3);
            assert(v->paths[path].runtime->quarantined && client_module.refs == 1);
            return 0;
        }
        assert(client_module.refs == 0);
        assert(q6voice_stop(v, path, true) == 0 && alive == 0);
        assert(disconnected == 1);
        if (mode == 6) {
            assert(calibration_released == 1 && calibration_module.refs == 0);
            assert(q6voice_calibration_unregister(path, &calibration) == 0);
        }
    }
    assert(q6voice_client_unregister(path, &ops) == 0);
    assert(q6voice_client_unregister(path, &ops) == -ENOENT);
    free(v);
}
"""

with tempfile.TemporaryDirectory(
    prefix="q6voice-client-", dir=args.work_dir
) as directory:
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
                    "--include=sound/soc/qcom/qdsp6/q6voice.c",
                    "--include=sound/soc/qcom/qdsp6/q6voice.h",
                    str(patch),
                ],
                cwd=root,
                check=True,
                capture_output=True,
            )
        source = root / "sound/soc/qcom/qdsp6"
    body = "\n".join(
        re.sub(r"^#include.*\n", "", (source / name).read_text(), flags=re.MULTILINE)
        for name in ("q6voice.h", "q6voice.c")
    )
    cfile = root / "test.c"
    cfile.write_text(shim + body + cases)
    binary = root / "test"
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
            "-pthread",
            str(cfile),
            "-o",
            str(binary),
        ],
        check=True,
    )
    for mode in range(9):
        subprocess.run(
            [str(binary), str(mode)],
            check=True,
            timeout=10,
            env=os.environ | {"ASAN_OPTIONS": "detect_leaks=0"},
        )
    print("PASS: active-session client ownership, ordering, failures and quarantine")
