#!/usr/bin/env python3
"""Check real CVP channel/media packets against the documented stereo wire map."""

import os
import re
import subprocess
import tempfile
from pathlib import Path

kernel = Path(__file__).resolve().parents[1]
shim = r"""
#include <assert.h>
#include <endian.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef u16 __le16;
typedef u32 __le32;
typedef u64 __le64;
#define cpu_to_le16(value) htole16(value)
#define cpu_to_le32(value) htole32(value)
#define cpu_to_le64(value) htole64(value)
#undef static_assert
#define static_assert(condition) _Static_assert(condition, #condition)
#define ALIGN(value, alignment) (((value) + (alignment) - 1) & ~((alignment) - 1))
#define IS_ALIGNED(value, alignment) (!((value) & ((alignment) - 1)))
#define __packed __attribute__((packed))
#define EXPORT_SYMBOL_GPL(x)
#define PCM_CHANNEL_FL 1
#define PCM_CHANNEL_FR 2
#define APR_HDR_SIZE 20
#define Q6VOICE_SERVICE_CVP 1
enum q6voice_path_type { VOICE_TEST_PATH };
struct apr_hdr { u16 field, pkt_size; u8 route[8]; u32 token, opcode; } __packed;
struct apr_pkt { struct apr_hdr hdr; };
struct q6voice_session { int unused; };
static struct q6voice_session session;
static unsigned char packet[256];
static size_t packet_size;
static int send_error;
static struct q6voice_session *q6voice_session_create(int service, int path,
                                                    struct apr_hdr *hdr) {
  return &session;
}
static int q6voice_common_send(struct q6voice_session *s, struct apr_hdr *hdr) {
  assert(s == &session && hdr->pkt_size <= sizeof(packet));
  packet_size = hdr->pkt_size;
  memcpy(packet, hdr, packet_size);
  return send_error;
}
static int q6voice_common_send_event(struct q6voice_session *s, struct apr_hdr *hdr) {
  return q6voice_common_send(s, hdr);
}
"""
test = r"""
static unsigned int word(unsigned int offset, unsigned int size) {
  unsigned int value = 0;
  for (unsigned int i = 0; i < size; ++i)
    value |= packet[offset + i] << (8 * i);
  return value;
}
int main(void) {
  assert(sizeof(struct apr_hdr) == 20);
  for (int tx = 0; tx <= 1; ++tx) {
    for (int media = 0; media <= 1; ++media) {
      for (int error = 0; error <= 1; ++error) {
        send_error = error ? -ETIMEDOUT : 0;
        int result = media ? q6cvp_send_media_format(&session, 0x1234, tx)
                           : q6cvp_send_channel_info(&session, tx);
        assert(result == send_error);
        assert(packet_size == (media ? 68 : 64));
        assert(word(2, 2) == packet_size && word(16, 4) == 0x1133d);
        for (int i = 20; i < 32; ++i) assert(packet[i] == 0);
        assert(word(32, 4) == packet_size - 36);
        assert(word(36, 4) == 0x1316e);
        assert(word(40, 4) == (media ? (tx ? 0x13253 : 0x13254)
                                                 : (tx ? 0x1328e : 0x1328f)));
        assert(word(44, 2) == (media ? 20 : 16) && word(46, 2) == 0);
        if (media) {
          assert(word(48, 4) == 0x1234);
          assert(word(52, 2) == (tx ? 1 : 2) && word(54, 2) == 16);
          assert(word(56, 4) == 48000);
        } else {
          assert(word(48, 4) == (tx ? 1 : 2) && word(52, 4) == 16);
        }
        unsigned int map = media ? 60 : 56;
        assert(packet[map] == 1);
        /* A stereo output describes front left, then front right. */
        assert(packet[map + 1] == (tx ? 0 : 2));
        for (int i = 2; i < 8; ++i) assert(packet[map + i] == 0);
      }
    }
  }
  puts("PASS: CVP stereo channel/endpoint maps, mono preservation, packet lengths and transport errors");
}
"""

with tempfile.TemporaryDirectory(prefix="q6cvp-media-", dir="/dev/shm") as directory:
    root = Path(directory)
    for patch in sorted((kernel / "patches").glob("00*.patch")):
        if int(patch.name[:4]) < 69:
            continue
        subprocess.run(
            ["git", "apply", "--include=sound/soc/qcom/qdsp6/q6cvp*", str(patch)],
            cwd=root,
            check=True,
        )
    source = "\n".join(
        (root / "sound/soc/qcom/qdsp6" / name).read_text()
        for name in ("q6cvp.h", "q6cvp.c")
    )
    source = re.sub(r"^#include.*\n", "", source, flags=re.MULTILINE)
    source = source.split("static int q6cvp_probe(")[0]
    cfile = root / "test.c"
    cfile.write_text(shim + source + test)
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
    subprocess.run([str(binary)], check=True)
