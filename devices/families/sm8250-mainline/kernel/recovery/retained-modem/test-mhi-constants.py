#!/usr/bin/env python3
"""Use the pinned production EE/PM declarations in host readiness fixtures."""
from pathlib import Path
import re


def endpoint_reset_constants(source: Path) -> str:
    root = source / 'drivers/bus/mhi/host'
    result = ['#ifndef BIT\n#define BIT(n) (1UL << (n))\n#endif']
    for file, names in [('internal.h', ['MHI_SOC_RESET_REQ_OFFSET', 'MHI_SOC_RESET_REQ']),
                        ('pci_generic.c', ['MHI_POST_RESET_DELAY_MS'])]:
        text = (root / file).read_text()
        for name in names:
            match = re.search(r'^#define ' + name + r'\s+[^\n]+', text, re.M)
            if not match:
                raise ValueError('missing production endpoint-reset constant: ' + name)
            result.append(match.group())
    return '\n'.join(result)


def constants(source: Path) -> str:
    public = (source / 'include/linux/mhi.h').read_text()
    internal = (source / 'drivers/bus/mhi/host/internal.h').read_text()
    enum = re.search(r'enum mhi_ee_type \{.*?\n\};', public, re.S)
    if not enum:
        raise ValueError('missing production EE enum')
    result = ['#define BIT(n) (1UL << (n))', enum.group()]
    names = set(re.findall(r'^#define (MHI_PM_[A-Z0-9_]+)\s+BIT\(', internal, re.M))
    names.update(['MHI_IN_MISSION_MODE', 'MHI_REG_ACCESS_VALID',
                  'MHI_PM_IN_ERROR_STATE', 'MHI_DB_ACCESS_VALID',
                  'MHI_POWER_UP_CAPABLE', 'MHI_IN_PBL'])
    lines = internal.splitlines(keepends=True)
    for i, line in enumerate(lines):
        define = re.match(r'^#define ([A-Za-z0-9_]+)', line)
        if not define or define[1] not in names:
            continue
        value = line
        while value.rstrip().endswith('\\'):
            i += 1
            value += lines[i]
        result.append(value)
        names.remove(define[1])
    if names:
        raise ValueError(f'missing production MHI constants: {sorted(names)}')
    return '\n'.join(result)
