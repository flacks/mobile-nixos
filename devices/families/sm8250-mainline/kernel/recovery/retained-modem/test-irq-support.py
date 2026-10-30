"""Share real runtime declarations across the composed IRQ owner fixtures."""
from pathlib import Path
import re


def irq_fixture(fixture, source):
    text = Path(__file__).with_name('irq-primitives.c').read_text()
    for marker, name in [('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h')]:
        header = re.sub(r'^#include [^\n]+\n', '', (source / name).read_text(), flags=re.M)
        text = text.replace(f'/* ACTUAL_{marker} */', header)
    return fixture.replace('/* ACTUAL_IRQ_RUNTIME */', text)
