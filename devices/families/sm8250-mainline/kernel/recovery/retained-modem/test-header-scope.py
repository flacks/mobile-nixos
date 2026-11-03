#!/usr/bin/env python3
"""Compile the actual MHI API section, including its inline-function scopes."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--workdir", type=Path, required=True)
    args = parser.parse_args()
    header = (args.source / "drivers/bus/mhi/host/internal.h").read_text()
    start = header.index("/* Power management APIs */")
    end = header.index("/* Register access methods */", start)
    # Keep the entire real section. Extracting just the prototype would hide a
    # misplaced declaration inside mhi_trigger_resume when trace hooks are off.
    section = header[start:end]
    public_header = (args.source / "include/linux/mhi.h").read_text()
    enum_start = public_header.index("enum mhi_state {")
    enum_end = public_header.index("\n};", enum_start) + len("\n};")
    state_enum = public_header[enum_start:enum_end]
    fixture = """#include <stdbool.h>
typedef unsigned int u32;
#define __must_check
enum mhi_pm_state { TEST_PM_STATE };
enum dev_st_transition { TEST_TRANSITION };
enum mhi_cmd_type { TEST_COMMAND };
/* ACTUAL_STATE_ENUM */
struct work_struct;
struct mhi_chan;
struct mhi_device { int dev; };
struct mhi_controller {
    enum mhi_state dev_state;
    struct mhi_device *mhi_dev;
    void (*runtime_get)(struct mhi_controller *);
    void (*runtime_put)(struct mhi_controller *);
};
static inline void pm_wakeup_event(int *dev, unsigned int timeout) {}
"""
    fixture = fixture.replace("/* ACTUAL_STATE_ENUM */", state_enum)
    fixture += section
    fixture += """
/* A block-scope declaration cannot satisfy this file-scope API use. */
int (*checked_cleanup_api)(struct mhi_device *) =
    mhi_unprepare_from_transfer_checked;
"""
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / "header-scope.c"
    generated.write_text(fixture)
    command = shlex.split(os.environ.get("HOST_CC", "cc")) + [
        "-std=gnu11", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-parameter", "-fsyntax-only", str(generated)]
    subprocess.run(command, check=True)
    print("PASS: actual MHI header exports checked cleanup at file scope")


if __name__ == "__main__":
    main()
