#!/usr/bin/env python3
"""Exercise the patched codec's controls with deterministic regmap faults."""

import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


def function(source, name):
    start = source.rfind("\n", 0, source.index(name + "(")) + 1
    end = source.index("{", start) + 1
    level = 1
    while level:
        level += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


def structure(source, name):
    return re.search(r"struct " + name + r" \{.*?\};", source, re.S)[0] + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path, help="Patched kernel source directory")
    args = parser.parse_args()
    source = (args.kernel / "sound/soc/codecs/tfa9872.c").read_text()
    tests = Path(__file__).parent
    code = (tests / "tfa9874-routing-mocks.h").read_text()
    code += "\n".join(
        line for line in source.splitlines() if line.startswith("#define TFA")
    ) + "\n"
    code += structure(source, "tfa987x_priv")
    for name in (
        "tfa9874_apply_power",
        "tfa9874_wait_powerdown",
        "tfa9874_set_enabled",
        "tfa9874_enable_get",
        "tfa9874_enable_put",
    ):
        code += function(source, name)
    code += structure(source, "tfa9874_field")
    code += re.search(
        r"static const struct tfa9874_field tfa9874_fields\[\] = \{.*?\};",
        source,
        re.S,
    )[0] + "\n"
    for name in (
        "tfa9874_field_write",
        "tfa9874_field_get",
        "tfa9874_field_put",
        "tfa9874_power_event",
    ):
        code += function(source, name)
    code += (tests / "tfa9874-routing-cases.c").read_text()
    with tempfile.TemporaryDirectory(prefix="tfa9874-routing-") as directory:
        root = Path(directory)
        (root / "test.c").write_text(code)
        subprocess.run(
            shlex.split(os.environ.get("CC", "cc"))
            + [
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-fsanitize=undefined",
                str(root / "test.c"),
                "-o",
                str(root / "test"),
            ],
            check=True,
        )
        subprocess.run([str(root / "test")], check=True)


if __name__ == "__main__":
    main()
