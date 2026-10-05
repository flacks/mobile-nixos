#!/usr/bin/env python3
"""Check host-PCM packets against the pinned OnePlus GPL wire protocol."""

import argparse
import ast
import os
import re
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--source", type=Path)
parser.add_argument("--work-dir", type=Path, default=Path("/dev/shm"))
args = parser.parse_args()
kernel = Path(__file__).resolve().parents[1]
fixture = ast.parse(Path(__file__).with_name("q6cvp-media-test.py").read_text())
shim = next(
    ast.literal_eval(node.value)
    for node in fixture.body
    if isinstance(node, ast.Assign)
    and any(isinstance(t, ast.Name) and t.id == "shim" for t in node.targets)
)
# Count waited-for submissions separately from asynchronous pushes.
shim = shim.replace(
    "static int q6voice_common_send(struct q6voice_session *s, struct apr_hdr *hdr) {",
    "static unsigned commands, pushes;\nstatic int q6voice_common_send(struct q6voice_session *s, struct apr_hdr *hdr) {\n  ++commands;",
).replace(
    "  return q6voice_common_send(s, hdr);",
    "  ++pushes;\n  assert(s == &session && hdr->pkt_size <= sizeof(packet));\n  packet_size = hdr->pkt_size;\n  memcpy(packet, hdr, packet_size);\n  return send_error;",
)
cases = r"""
static void expect_payload(const unsigned char *bytes, size_t length)
{
    assert(packet_size == APR_HDR_SIZE + length);
    assert(memcmp(packet + APR_HDR_SIZE, bytes, length) == 0);
}
int main(void)
{
    const unsigned char start[] = {
        0x78, 0x56, 0x34, 0x12, 2, 0, 0, 0,
        0x8a, 0x12, 1, 0, 0, 0, 0x40, 0x1f, 0, 0,
        0x89, 0x12, 1, 0, 1, 0, 0x80, 0x3e, 0, 0,
    };
    struct q6cvp_host_pcm_tap taps[] = {
        { .point = Q6CVP_HOST_PCM_RX, .direction = Q6CVP_HOST_PCM_OUT, .rate = 8000 },
        { .point = Q6CVP_HOST_PCM_TX, .direction = Q6CVP_HOST_PCM_IN, .rate = 16000 },
    };
    assert(q6cvp_host_pcm_start(&session, 0x12345678, taps, 2) == 0);
    assert(((struct apr_hdr *)packet)->opcode == 0x11339);
    expect_payload(start, sizeof(start));
    assert(q6cvp_host_pcm_start(&session, 0x12345678, taps, 1) == 0);
    assert(packet_size == 38);
    assert(packet[24] == 1);
    for (unsigned mode = 0; mode < 8; ++mode) {
        struct q6cvp_host_pcm_tap bad[2];
        memcpy(bad, taps, sizeof(bad));
        unsigned count = 2;
        u32 handle = 0x12345678;
        switch (mode) {
        case 0: handle = 0; break;
        case 1: count = 0; break;
        case 2: count = 3; break;
        case 3: bad[0].point = 0; break;
        case 4: bad[0].direction = 3; break;
        case 5: bad[0].rate = 48000; break;
        case 6: bad[1].point = bad[0].point; break;
        case 7: bad[0].rate = 0; break;
        }
        unsigned before = commands;
        assert(q6cvp_host_pcm_start(&session, handle, bad, count) == -EINVAL);
        assert(commands == before);
    }
    assert(q6cvp_host_pcm_start(NULL, 1, taps, 2) == -EINVAL);
    assert(q6cvp_host_pcm_start(&session, 1, NULL, 2) == -EINVAL);
    for (unsigned direction = 0; direction <= 2; ++direction) {
        taps[0].direction = direction;
        assert(q6cvp_host_pcm_start(&session, 1, taps, 1) == 0);
    }
    send_error = -ETIMEDOUT;
    assert(q6cvp_host_pcm_start(&session, 1, taps, 1) == -ETIMEDOUT);
    assert(q6cvp_host_pcm_stop(&session) == -ETIMEDOUT);
    assert(((struct apr_hdr *)packet)->opcode == 0x1100b);
    assert(packet_size == APR_HDR_SIZE);
    send_error = 0;
    assert(q6cvp_host_pcm_stop(&session) == 0);
    assert(q6cvp_host_pcm_stop(NULL) == -EINVAL);

    const unsigned char push[] = {
        0x89, 0x12, 1, 0, 3, 0, 0, 0,
        0, 0, 0x40, 0, 1, 0, 0, 0, 0, 3,
        0, 0x10, 0x40, 0, 1, 0, 0, 0, 0x80, 2, 0x80, 0x3e, 1, 0,
    };
    struct q6cvp_host_pcm_buffer buffer = {
        .point = Q6CVP_HOST_PCM_TX, .mask = 3,
        .out_address = 0x100400000, .out_size = 768,
        .in_address = 0x100401000, .in_size = 640, .rate = 16000,
    };
    unsigned before = commands;
    assert(q6cvp_host_pcm_push(&session, &buffer) == 0);
    assert(pushes == 1 && commands == before);
    assert(((struct apr_hdr *)packet)->opcode == 0x1133a);
    expect_payload(push, sizeof(push));
    for (unsigned mode = 0; mode < 12; ++mode) {
        struct q6cvp_host_pcm_buffer bad = buffer;
        switch (mode) {
        case 0: bad.point = 0; break;
        case 1: bad.mask = 0; break;
        case 2: bad.mask = 4; break;
        case 3: bad.rate = 48000; break;
        case 4: bad.in_address++; break;
        case 5: bad.out_address++; break;
        case 6: bad.in_size--; break;
        case 7: bad.out_size--; break;
        case 8: bad.out_size = 512; break;
        case 9: bad.out_size = 4224; break;
        case 10: bad.in_address = 0; break;
        case 11: bad.out_address = 0; break;
        }
        unsigned pushes_before = pushes;
        assert(q6cvp_host_pcm_push(&session, &bad) == -EINVAL);
        assert(pushes == pushes_before);
    }
    buffer.mask = Q6CVP_HOST_PCM_OUTPUT;
    buffer.in_address = buffer.in_size = 0;
    assert(q6cvp_host_pcm_push(&session, &buffer) == 0);
    buffer.mask = Q6CVP_HOST_PCM_INPUT;
    buffer.out_address = buffer.out_size = 0;
    buffer.in_address = 0x100401000;
    buffer.in_size = 320;
    buffer.rate = 8000;
    assert(q6cvp_host_pcm_push(&session, &buffer) == 0);
    buffer.out_address = 0x100400000;
    assert(q6cvp_host_pcm_push(&session, &buffer) == -EINVAL);
    buffer.out_address = 0;
    send_error = -ENETDOWN;
    assert(q6cvp_host_pcm_push(&session, &buffer) == -ENETDOWN);
    assert(q6cvp_host_pcm_push(NULL, &buffer) == -EINVAL);
    assert(q6cvp_host_pcm_push(&session, NULL) == -EINVAL);
    assert(sizeof(struct q6cvp_host_pcm_notify) == 32);
    assert(offsetof(struct q6cvp_host_pcm_notify, in_address) == 16);
    assert(offsetof(struct q6cvp_host_pcm_notify, rate) == 28);
    assert(Q6CVP_HOST_PCM_NOTIFY == 0x1133b);
    puts("PASS: exact start/stop/push wire bytes, tap/rate/mask/buffer bounds and transport errors");
}
"""

with tempfile.TemporaryDirectory(
    prefix="q6cvp-host-pcm-", dir=args.work_dir
) as directory:
    root = Path(directory)
    if args.source:
        source = args.source / "sound/soc/qcom/qdsp6"
    else:
        for patch in sorted((kernel / "patches").glob("00*.patch")):
            if int(patch.name[:4]) < 69:
                continue
            subprocess.run(
                ["git", "apply", "--include=sound/soc/qcom/qdsp6/q6cvp*", str(patch)],
                cwd=root,
                check=True,
                capture_output=True,
            )
        source = root / "sound/soc/qcom/qdsp6"
    body = "\n".join(
        re.sub(r"^#include.*\n", "", (source / name).read_text(), flags=re.MULTILINE)
        for name in ("q6cvp.h", "q6cvp.c")
    ).split("static int q6cvp_probe(")[0]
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
            "-fsanitize=address,undefined",
            "-g",
            str(cfile),
            "-o",
            str(binary),
        ],
        check=True,
    )
    subprocess.run([str(binary)], check=True, timeout=30)
