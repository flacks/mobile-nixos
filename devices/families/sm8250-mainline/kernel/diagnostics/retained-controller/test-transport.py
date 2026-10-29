"""Actual-C optional retained transport regressions; no device access."""
from pathlib import Path
import argparse
import os
import re
import resource
import shlex
import subprocess
import tempfile


def function(text, name):
    m = re.search(r'(?m)^[A-Za-z_][^;{}]*?\b' + re.escape(name) + r'\([^;{}]*\)\n\{', text)
    if not m:
        raise SystemExit('FAIL: missing retained transport capability: ' + name)
    return text[m.start():text.index('\n}', m.end()) + 2]


def declaration(text, prefix):
    start = text.index(prefix + ' {')
    return text[start:text.index('\n};', start) + 3]


def macro(text, name):
    m = re.search(r'(?m)^#define\s+' + re.escape(name) + r'\s+[^\n]+$', text)
    assert m, name
    return m.group()


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    p = argparse.ArgumentParser()
    p.add_argument('source', type=Path)
    p.add_argument('--sanitize', action='store_true')
    p.add_argument('--context-only', action='store_true')
    p.add_argument('--case', action='append')
    args = p.parse_args()
    root = args.source
    init = (root / 'drivers/bus/mhi/host/init.c').read_text()
    common = (root / 'drivers/bus/mhi/common.h').read_text()
    internal = (root / 'drivers/bus/mhi/host/internal.h').read_text()
    names = ['mhi_alloc_aligned_ring', 'mhi_deinit_dev_ctxt', 'mhi_init_dev_ctxt', 'mhi_retained_alloc_contexts']
    code = '\n\n'.join(function(init, n) for n in names)
    layouts = '\n'.join(declaration(common, n) for n in
                        ['struct mhi_event_ctxt', 'struct mhi_chan_ctxt', 'struct mhi_cmd_ctxt', 'struct mhi_ring_element', 'enum mhi_ch_state'])
    layouts += '\n' + '\n'.join(declaration(internal, n) for n in ['struct mhi_ctxt', 'struct mhi_ring', 'enum mhi_er_type'])
    layouts += '\n' + '\n'.join(macro(common, n) for n in
                                ['CHAN_CTX_CHSTATE_MASK', 'CHAN_CTX_BRSTMODE_MASK', 'CHAN_CTX_POLLCFG_MASK', 'EV_CTX_INTMODC_MASK', 'EV_CTX_INTMODT_MASK'])
    layouts += '\n' + '\n'.join(macro(internal, n) for n in ['MHI_PM_DISABLE', 'MHI_PM_POR', 'NR_OF_CMD_RINGS', 'CMD_EL_PER_RING'])
    fixture = Path(__file__).with_name('transport-context.c').read_text()
    fixture = fixture.replace('/* EXACT LAYOUTS AND CONSTANTS */', layouts).replace('/* ACTUAL CONTEXT FUNCTIONS */', code)
    compiler = shlex.split(os.environ.get('HOST_CC', 'cc'))
    # Existing core loops/packed context ABI use these normal kernel allowances.
    flags = ['-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-address-of-packed-member', '-Wno-sign-compare']
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    with tempfile.TemporaryDirectory(prefix='retained-transport-', dir=os.environ.get('NIX_BUILD_TOP')) as d:
        c, exe = Path(d) / 'context.c', Path(d) / 'context'
        c.write_text(fixture)
        subprocess.run(compiler + flags + [str(c), '-o', str(exe)], check=True)
        cases = args.case or ['success', 'no-hold', 'not-embedded', 'active-core', 'old-context', 'already-retained', 'normal-destroy', 'repeat', *['allocation-' + str(i) for i in range(1, 12)]]
        for n in cases:
            subprocess.run([str(exe), n], check=True, timeout=10)
        print(f'PASS: {len(cases)} retained context cases')


if __name__ == '__main__':
    main()
