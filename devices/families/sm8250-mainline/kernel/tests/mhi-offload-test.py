#!/usr/bin/env python3
"""Exercise the real MHI configuration/device code with synthetic channels.

Pass the pinned kernel source directory. --baseline demonstrates the regression
against that source without the offload fix. No target hardware is accessed.
"""

import argparse
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("--baseline", action="store_true")
args = parser.parse_args()
kernel = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="mhi-source-", dir="/dev/shm") as directory:
    root = Path(directory)
    target = root / "drivers/bus/mhi/host"
    target.mkdir(parents=True)
    for name in ("init.c", "main.c"):
        (target / name).write_bytes(
            (args.source / "drivers/bus/mhi/host" / name).read_bytes()
        )
    if not args.baseline:
        subprocess.run(
            [
                "git",
                "apply",
                "--unsafe-paths",
                str(
                    kernel
                    / "patches"
                    / "0076-bus-mhi-allow-bidirectional-offload.patch"
                ),
            ],
            cwd=root,
            check=True,
            capture_output=True,
        )
    init = (target / "init.c").read_text()
    main = (target / "main.c").read_text()
    functions = init[
        init.index("static int parse_ch_cfg(") : init.index("static int parse_config(")
    ]
    functions += main[
        main.index("void mhi_create_devices(") : main.index(
            "irqreturn_t mhi_irq_handler("
        )
    ]

shim = r"""

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32;
enum dma_data_direction { DMA_BIDIRECTIONAL, DMA_TO_DEVICE, DMA_FROM_DEVICE, DMA_NONE };
enum mhi_ch_type { MHI_CH_TYPE_INVALID };
enum { MHI_DB_BRST_DISABLE = 2, MHI_DB_BRST_ENABLE = 3, MHI_DEVICE_XFER = 1 };
struct device {
    unsigned references;
    bool added, wake;
};
struct mhi_device;
struct list_head {
    int unused;
};
struct mhi_chan {
    const char *name;
    unsigned chan, er_index, ee_mask, type;
    enum dma_data_direction dir;
    bool lpm_notify, offload_ch, wake_capable, configured;
    struct {
        unsigned elements;
    } tre_ring, buf_ring;
    struct {
        unsigned pollcfg, brstmode;
        bool reset_req;
        void (*process_db)(void);
    } db_cfg;
    struct list_head node;
    struct mhi_device *mhi_dev;
};
struct mhi_device {
    struct device dev;
    struct mhi_chan *ul_chan, *dl_chan;
    unsigned ul_chan_id, dl_chan_id, dev_type;
    const char *name;
};
struct mhi_controller {
    struct device *cntrl_dev;
    struct mhi_device *mhi_dev;
    struct mhi_chan *mhi_chan;
    unsigned max_chan, ee;
    struct list_head lpm_chans;
};
struct mhi_channel_config {
    const char *name;
    unsigned num, num_elements, local_elements, event_ring, type, ee_mask, pollcfg,
        doorbell;
    enum dma_data_direction dir;
    bool lpm_notify, offload_channel, doorbell_mode_switch, wake_capable;
};
struct mhi_controller_config {
    unsigned max_channels;
    int num_channels;
    struct mhi_channel_config *ch_cfg;
};
#define BIT(bit) (1U << (bit))
#define IS_ERR(ptr) ((uintptr_t)(ptr) >= (uintptr_t)-4095)
#define vcalloc(count, size) calloc(count, size)
#define vfree(ptr) free(ptr)
#define INIT_LIST_HEAD(head) ((void)(head))
#define list_add_tail(node, head) ((void)(node), (void)(head))
#define MHI_INVALID_BRSTMODE(mode) ((mode) != 2 && (mode) != 3)
#define dev_err(dev, ...) ((void)(dev))
static void mhi_db_brstmode(void) {}
static void mhi_db_brstmode_disable(void) {}
static struct mhi_device *created[16];
static unsigned allocations;
static struct mhi_device *mhi_alloc_device(struct mhi_controller *controller) {
    (void)controller;
    assert(allocations < 16);
    struct mhi_device *device = calloc(1, sizeof(*device));
    assert(device);
    device->dev.references = 1;
    created[allocations++] = device;
    return device;
}
static void get_device(struct device *device) {
    device->references++;
}
static void put_device(struct device *device) {
    assert(device->references);
    device->references--;
}
static const char *dev_name(struct device *device) {
    (void)device;
    return "mhi1";
}
static void dev_set_name(struct device *device, const char *format, const char *parent,
                         const char *name) {
    (void)device;
    (void)format;
    assert(!strcmp(parent, "mhi1"));
    assert(name);
}
static void device_init_wakeup(struct device *device, bool wake) {
    device->wake = wake;
}
static int device_add(struct device *device) {
    assert(!device->added);
    device->added = true;
    return 0;
}
"""

tests = r"""

int main(void) {
    struct mhi_device parent = {};
    struct mhi_controller controller = {
        .cntrl_dev = &parent.dev, .mhi_dev = &parent, .ee = 2};
    struct mhi_channel_config channels[] = {
        {.num = 80,
         .name = "AUDIO_VOICE_0",
         .dir = DMA_BIDIRECTIONAL,
         .offload_channel = true,
         .ee_mask = BIT(2)},
        {.num = 90,
         .name = "DATA",
         .dir = DMA_TO_DEVICE,
         .num_elements = 32,
         .doorbell = MHI_DB_BRST_DISABLE,
         .ee_mask = BIT(2)},
        {.num = 91,
         .name = "DATA",
         .dir = DMA_FROM_DEVICE,
         .num_elements = 32,
         .doorbell = MHI_DB_BRST_DISABLE,
         .ee_mask = BIT(2),
         .wake_capable = true},
        {.num = 92,
         .name = "OTHER_OFFLOAD",
         .dir = DMA_NONE,
         .offload_channel = true,
         .ee_mask = BIT(2)},
        {.num = 93,
         .name = "WRONG_EE",
         .dir = DMA_FROM_DEVICE,
         .num_elements = 32,
         .doorbell = MHI_DB_BRST_DISABLE,
         .ee_mask = BIT(1)},
    };
    struct mhi_controller_config config = {.max_channels = 128,
                                           .num_channels =
                                               sizeof(channels) / sizeof(channels[0]),
                                           .ch_cfg = channels};
    assert(parse_ch_cfg(&controller, &config) == 0);
    mhi_create_devices(&controller);
    assert(allocations == 3);
    assert(controller.mhi_chan[80].mhi_dev == created[0]);
    assert(created[0]->dl_chan_id == 80 && created[0]->ul_chan == NULL);
    assert(created[0]->dev.added && created[0]->dev.references == 2);
    assert(created[1]->ul_chan_id == 90 && created[1]->dl_chan_id == 91);
    assert(controller.mhi_chan[90].mhi_dev == controller.mhi_chan[91].mhi_dev);
    assert(created[1]->dev.added && created[1]->dev.wake &&
           created[1]->dev.references == 3);
    assert(created[2]->dl_chan_id == 92 && created[2]->ul_chan == NULL &&
           created[2]->dev.added);
    assert(controller.mhi_chan[93].mhi_dev == NULL);
    mhi_create_devices(&controller);
    assert(allocations == 3); /* Already-created devices are not duplicated. */
    for (unsigned i = 0; i < allocations; i++)
        free(created[i]);
    vfree(controller.mhi_chan);

    /* Ordinary channels still require transfer rings. */
    channels[1].num_elements = 0;
    assert(parse_ch_cfg(&controller, &config) == -EINVAL);
    channels[1].num_elements = 32;
    /* Bidirectional and directionless channels still require offload. */
    channels[0].num_elements = 32;
    channels[0].offload_channel = false;
    assert(parse_ch_cfg(&controller, &config) == -EINVAL);
    channels[0].offload_channel = true;
    channels[3].num_elements = 32;
    channels[3].offload_channel = false;
    assert(parse_ch_cfg(&controller, &config) == -EINVAL);
    puts("PASS: ringless bidirectional and directionless offloads; following UL/DL "
         "pair; repeat creation; EE filtering; ordinary validation");
}
"""

with tempfile.TemporaryDirectory(prefix="mhi-offload-", dir="/dev/shm") as directory:
    root = Path(directory)
    source = root / "test.c"
    source.write_text(shim + functions + tests)
    subprocess.run(
        [
            "cc",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-sign-compare",
            "-g",
            "-fsanitize=address,undefined",
            str(source),
            "-o",
            str(root / "test"),
        ],
        check=True,
    )
    subprocess.run([str(root / "test")], check=True)
