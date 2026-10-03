#!/usr/bin/env python3
"""Check actual passive stream packets and shared MVM/CVS session names."""

import os
import re
import subprocess
import tempfile
from pathlib import Path

kernel = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="q6voice-stream-", dir="/dev/shm") as work:
    root = Path(work)
    for patch in sorted(kernel.joinpath("patches").glob("00*.patch")):
        if int(patch.name[:4]) < 69:
            continue
        subprocess.run(
            [
                "git",
                "apply",
                "--unsafe-paths",
                "--include=sound/soc/qcom/qdsp6/q6voice*",
                "--include=sound/soc/qcom/qdsp6/q6mvm.c",
                "--include=sound/soc/qcom/qdsp6/q6cvs.c",
                str(patch),
            ],
            cwd=root,
            check=True,
            capture_output=True,
        )
    source = root / "sound/soc/qcom/qdsp6"
    common = (source / "q6voice-common.h").read_text()
    names = common[
        common.index("static inline const char *q6voice_session_name(") : common.index(
            "#endif"
        )
    ]
    paths = (source / "q6voice.h").read_text()
    mvm = (source / "q6mvm.c").read_text().split("int q6mvm_attach(")[0]
    cvs = (source / "q6cvs.c").read_text().split("static int q6cvs_probe(")[0]
    body = re.sub(r"^#include.*\n", "", paths + names + mvm + cvs, flags=re.M)
    shim = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint16_t u16;
typedef uint32_t u32;
#define __packed __attribute__((packed))
#define EXPORT_SYMBOL_GPL(x)
#define ERR_PTR(x) ((void *)(intptr_t)(x))
#define PTR_ERR(x) ((intptr_t)(x))
#define IS_ERR(x) ((uintptr_t)(x) >= (uintptr_t)-4095)
#define dev_err(...) ((void)0)
struct apr_hdr {
  u16 hdr_field, pkt_size;
  uint8_t src_svc, src_domain;
  u16 src_port;
  uint8_t dest_svc, dest_domain;
  u16 dest_port;
  u32 token, opcode;
} __packed;
struct device;
struct q6voice_session {
  int unused;
};
enum q6voice_service_type {
  Q6VOICE_SERVICE_MVM,
  Q6VOICE_SERVICE_CVP,
  Q6VOICE_SERVICE_CVS,
  Q6VOICE_SERVICE_COUNT
};
static const char *expected_name;
static int expected_path, transport_error, requests, releases;
static struct q6voice_session session;
static int strscpy(char *dest, const char *src, size_t size) {
  assert(strlen(src) < size);
  memcpy(dest, src, strlen(src) + 1);
  return strlen(src);
}
static struct q6voice_session *q6voice_session_create(int service, int path,
                                                      struct apr_hdr *hdr) {
  ++requests;
  assert(path == expected_path);
  assert(hdr->pkt_size == 40);
  assert(service == Q6VOICE_SERVICE_MVM || service == Q6VOICE_SERVICE_CVS);
  assert(hdr->opcode == (service == Q6VOICE_SERVICE_MVM ? 0x110ffU : 0x11140U));
  const char *name = (const char *)(hdr + 1);
  assert(strcmp(name, expected_name) == 0);
  for (size_t i = strlen(name); i < 20; ++i)
    assert(name[i] == 0);
  return transport_error ? ERR_PTR(transport_error) : &session;
}
static int q6voice_common_send(struct q6voice_session *s, struct apr_hdr *hdr) {
  assert(s == &session && hdr->opcode == 0x11327);
  return 0;
}
static void q6voice_session_release(struct q6voice_session *s) {
  assert(s == &session);
  ++releases;
}
"""
    main = r"""
int main(void) {
  const char *names[] = {"default modem voice",
                         "10004000",
                         "10C02000",
                         "10DC1000",
                         "10803000",
                         "10002000",
                         "11C05000",
                         "11DC5000"};
  assert(sizeof(struct apr_hdr) == 20);
  for (int cycle = 0; cycle < 100; ++cycle) {
    for (int path = 0; path < Q6VOICE_PATH_COUNT; ++path) {
      if (path == Q6VOICE_PATH_VOIP)
        continue;
      expected_path = path;
      expected_name = names[path];
      transport_error = 0;
      assert(q6mvm_session_create(path) == &session);
      assert(q6cvs_session_create(path) == &session);
      transport_error = -ETIMEDOUT;
      assert(PTR_ERR(q6cvs_session_create(path)) == -ETIMEDOUT);
    }
  }
  int before = requests;
  assert(PTR_ERR(q6cvs_session_create(Q6VOICE_PATH_VOIP)) == -EOPNOTSUPP);
  assert(PTR_ERR(q6cvs_session_create(Q6VOICE_PATH_COUNT)) == -EINVAL);
  assert(PTR_ERR(q6cvs_session_create(-1)) == -EINVAL);
  assert(requests == before && releases == 0);
  puts("PASS: 2100 MVM/CVS packets, shared names, padding, errors and invalid "
       "paths");
}
"""
    test = root / "test.c"
    test.write_text(shim + body + main)
    executable = root / "test"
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
            str(test),
            "-o",
            str(executable),
        ],
        check=True,
    )
    subprocess.run([str(executable)], check=True)
