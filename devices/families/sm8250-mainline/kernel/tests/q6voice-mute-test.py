#!/usr/bin/env python3
"""Check actual microphone switch callbacks and the stock CVS mute packet."""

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


def function(source, name):
    at = source.index(name + "(")
    start = source.rfind("\n", 0, at) + 1
    end = source.index("{", at) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


shim = r"""
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define __packed __attribute__((packed))
typedef uint16_t u16;
struct apr_hdr { uint16_t hdr_field, pkt_size; uint8_t unused[12]; uint32_t opcode; } __packed;
struct q6voice_session { int unused; };
static struct q6voice_session session;
static unsigned char packet[26];
static int command_error;
static int q6voice_common_send(struct q6voice_session *s, struct apr_hdr *hdr) {
    assert(s == &session && hdr->pkt_size == sizeof(packet));
    assert(hdr->opcode == 0x1138b);
    memcpy(packet, hdr, sizeof(packet));
    return command_error;
}
#define VOICEMMODE1 6
#define CS_VOICE 0
#define Q6VOICE_PATH_VOICE 0
#define Q6VOICE_PATH_VOICEMMODE1 6
#define Q6VOICE_PATH_COUNT 8
enum q6voice_path_type { unused_type };
struct q6voice { int unused; };
struct snd_soc_component { struct q6voice *voice; };
struct soc_mixer_control { unsigned int reg; };
struct snd_kcontrol { struct snd_soc_component *component; uintptr_t private_value; };
struct snd_ctl_elem_value { struct { struct { long value[2]; } integer; } value; };
static void *snd_kcontrol_chip(struct snd_kcontrol *k) { return k->component; }
static struct q6voice *snd_soc_component_get_drvdata(struct snd_soc_component *c) { return c->voice; }
static int state, get_error, set_error, set_calls;
static int q6voice_get_tx_mute(struct q6voice *v, int path) {
    assert(v);
    if (path >= Q6VOICE_PATH_COUNT) return -EINVAL;
    return get_error ? get_error : state;
}
static int q6voice_set_tx_mute(struct q6voice *v, int path, bool mute) {
    assert(v);
    if (path >= Q6VOICE_PATH_COUNT) return -EINVAL;
    ++set_calls;
    if (set_error) return set_error;
    int changed = state != mute;
    state = mute;
    return changed;
}
static int inhibit_state;
static int q6voice_get_tx_inhibit(struct q6voice *v, int path) {
    assert(v);
    if (path >= Q6VOICE_PATH_COUNT) return -EINVAL;
    return get_error ? get_error : inhibit_state;
}
static int q6voice_set_tx_inhibit(struct q6voice *v, int path, bool inhibit) {
    assert(v);
    if (path >= Q6VOICE_PATH_COUNT) return -EINVAL;
    ++set_calls;
    if (set_error) return set_error;
    int changed = inhibit_state != inhibit;
    inhibit_state = inhibit;
    return changed;
}

"""
main = r"""
int main(void) {
    for (int mute = 0; mute <= 1; ++mute) {
        assert(!q6cvs_set_tx_mute(&session, mute));
        const unsigned char expected[6] = {0, 0, mute, 0, 20, 0};
        assert(!memcmp(packet + 20, expected, sizeof(expected)));
    }
    command_error = -ETIMEDOUT;
    assert(q6cvs_set_tx_mute(&session, true) == -ETIMEDOUT);
    command_error = -EIO;
    assert(q6cvs_set_tx_mute(&session, false) == -EIO);
    struct q6voice voice;
    struct snd_soc_component component = { .voice = &voice };
    struct soc_mixer_control mc = { .reg = VOICEMMODE1 };
    struct snd_kcontrol control = { &component, (uintptr_t)&mc };
    struct snd_ctl_elem_value value = {0};
    assert(!q6voice_get_tx_switch_kctrl(&control, &value));
    assert(value.value.integer.value[0] == 1);
    value.value.integer.value[0] = 0;
    assert(q6voice_put_tx_switch_kctrl(&control, &value) == 1 && state == 1);
    assert(q6voice_put_tx_switch_kctrl(&control, &value) == 0);
    assert(!q6voice_get_tx_switch_kctrl(&control, &value));
    assert(value.value.integer.value[0] == 0);
    value.value.integer.value[0] = 1;
    assert(q6voice_put_tx_switch_kctrl(&control, &value) == 1 && state == 0);
    const long invalid[] = {-1, 2, LONG_MIN, LONG_MAX, 0x100000001L};
    int before = set_calls;
    for (unsigned i = 0; i < sizeof(invalid)/sizeof(invalid[0]); ++i) {
        value.value.integer.value[0] = invalid[i];
        assert(q6voice_put_tx_switch_kctrl(&control, &value) == -EINVAL);
    }
    assert(set_calls == before);
    value.value.integer.value[0] = 0;
    set_error = -ETIMEDOUT;
    assert(q6voice_put_tx_switch_kctrl(&control, &value) == -ETIMEDOUT && !state);
    value.value.integer.value[0] = 42;
    get_error = -EIO;
    assert(q6voice_get_tx_switch_kctrl(&control, &value) == -EIO);
    assert(value.value.integer.value[0] == 42);
    mc.reg = 99;
    get_error = 0;
    value.value.integer.value[0] = 1;
    assert(q6voice_get_tx_switch_kctrl(&control, &value) == -EINVAL);
    assert(q6voice_put_tx_switch_kctrl(&control, &value) == -EINVAL);
    mc.reg = VOICEMMODE1;
    get_error = set_error = 0;
    assert(!q6voice_get_tx_inhibit_kctrl(&control, &value));
    assert(value.value.integer.value[0] == 0);
    value.value.integer.value[0] = 1;
    assert(q6voice_put_tx_inhibit_kctrl(&control, &value) == 1 && inhibit_state);
    assert(q6voice_put_tx_inhibit_kctrl(&control, &value) == 0);
    assert(!q6voice_get_tx_inhibit_kctrl(&control, &value));
    assert(value.value.integer.value[0] == 1 && !state);
    before = set_calls;
    for (unsigned i = 0; i < sizeof(invalid)/sizeof(invalid[0]); ++i) {
        value.value.integer.value[0] = invalid[i];
        assert(q6voice_put_tx_inhibit_kctrl(&control, &value) == -EINVAL);
    }
    assert(before == set_calls);
    value.value.integer.value[0] = 0;
    set_error = -ETIMEDOUT;
    assert(q6voice_put_tx_inhibit_kctrl(&control, &value) == -ETIMEDOUT);
    assert(inhibit_state);
    get_error = -EIO;
    value.value.integer.value[0] = 42;
    assert(q6voice_get_tx_inhibit_kctrl(&control, &value) == -EIO);
    assert(value.value.integer.value[0] == 42);
    get_error = set_error = 0;
    value.value.integer.value[0] = 0;
    assert(q6voice_put_tx_inhibit_kctrl(&control, &value) == 1 && !inhibit_state);
    mc.reg = 99;
    assert(q6voice_get_tx_inhibit_kctrl(&control, &value) == -EINVAL);
    assert(q6voice_put_tx_inhibit_kctrl(&control, &value) == -EINVAL);
    puts("PASS: actual CVS mute wire layout, independent inhibit callbacks, error propagation, ALSA inversion and signed range checks");
}
"""
with tempfile.TemporaryDirectory(prefix="q6voice-mute-", dir=args.work_dir) as work:
    root = Path(work)
    source_root = args.source or root
    if args.source is None:
        for patch in sorted(kernel.joinpath("patches").glob("00*.patch")):
            if int(patch.name[:4]) < 69:
                continue
            subprocess.run(
                [
                    "git",
                    "apply",
                    "--unsafe-paths",
                    "--include=sound/soc/qcom/qdsp6/q6cvs.c",
                    "--include=sound/soc/qcom/qdsp6/q6voice-dai.c",
                    str(patch),
                ],
                cwd=root,
                check=True,
                capture_output=True,
            )
    cvs = (source_root / "sound/soc/qcom/qdsp6/q6cvs.c").read_text()
    dai = (source_root / "sound/soc/qcom/qdsp6/q6voice-dai.c").read_text()
    assert 'SOC_SINGLE_EXT("VoiceMMode1 Capture Switch", VOICEMMODE1, 0, 1, 0,' in dai
    assert 'SOC_SINGLE_EXT("VoiceMMode1 Capture Inhibit Switch", VOICEMMODE1,' in dai
    command = re.search(r"^#define VSS_IVOLUME_CMD_MUTE_V2.*$", cvs, re.M).group()
    structure = re.search(
        r"struct vss_ivolume_cmd_mute_v2 \{.*?\} __packed;", cvs, re.S
    ).group()
    test = root / "test.c"
    test.write_text(
        shim
        + command
        + "\n"
        + structure
        + "\n"
        + function(cvs, "q6cvs_set_tx_mute")
        + function(dai, "q6voice_get_path")
        + function(dai, "q6voice_get_tx_switch_kctrl")
        + function(dai, "q6voice_put_tx_switch_kctrl")
        + function(dai, "q6voice_get_tx_inhibit_kctrl")
        + function(dai, "q6voice_put_tx_inhibit_kctrl")
        + main
    )
    exe = root / "test"
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-g",
            str(test),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
