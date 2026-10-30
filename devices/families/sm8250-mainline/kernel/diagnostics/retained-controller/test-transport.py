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
    p.add_argument('--core-only', action='store_true')
    p.add_argument('--integration-only', action='store_true')
    p.add_argument('--chain-only', action='store_true')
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
    layouts += '\n' + '\n'.join(macro(internal, n) for n in ['MHI_PM_DISABLE', 'MHI_PM_POR', 'NR_OF_CMD_RINGS', 'CMD_EL_PER_RING', 'PRIMARY_CMD_RING'])
    operation_api = ''
    runtime_header = root / 'drivers/bus/mhi/host/recovery-internal.h'
    if runtime_header.exists():
        for name in ['mhi_recovery_operation_get', 'mhi_recovery_operation_put']:
            match = re.search(r'^(?:int|void) ' + name + r'\([^;]+;', runtime_header.read_text(), re.M)
            if match:
                operation_api += match.group() + '\n'
    fixture = Path(__file__).with_name('transport-context.c').read_text()
    fixture = fixture.replace('/* PRODUCTION OPERATION API */', operation_api)
    fixture = fixture.replace('/* EXACT LAYOUTS AND CONSTANTS */', layouts).replace('/* ACTUAL CONTEXT FUNCTIONS */', code)
    if args.core_only or args.integration_only or args.chain_only:
        core_path = root / 'drivers/bus/mhi/host/retained.c'
        if not core_path.is_file():
            raise SystemExit('FAIL: missing retained transport capability: mhi_retained_transport')
        transport = core_path.read_text()
        function(transport, 'mhi_retained_transport')
        public = (root / 'include/linux/mhi.h').read_text()
        core_constants = '\n'.join(declaration(public, n) for n in ['enum mhi_state', 'enum mhi_ee_type', 'enum mhi_er_data_type'])
        core_constants += '\n' + declaration(common, 'enum mhi_pkt_type')
        lines = common.splitlines()
        index = 0
        while index < len(lines):
            if lines[index].startswith('#define '):
                selected = [lines[index]]
                while selected[-1].endswith('\\'):
                    index += 1
                    selected.append(lines[index])
                core_constants += '\n' + '\n'.join(selected)
            index += 1
        api = (root / 'include/linux/mhi-retained.h').read_text()
        api = re.sub(r'(?m)^#include[^\n]*\n', '', api)
        transport = re.sub(r'(?m)^#include[^\n]*\n', '', transport)
        prefix = fixture[:fixture.index('int main(int argc,char **argv)')]
        core_fixture = Path(__file__).with_name('transport-core.c').read_text()
        core_fixture = core_fixture.replace('/* CORE CONSTANTS AND API */', core_constants + '\n' + api).replace('/* ACTUAL TRANSPORT CORE */', transport)
        if args.integration_only or args.chain_only:
            pci = (root / 'drivers/bus/mhi/host/pci_generic.c').read_text()
            cap_start = pci.index('struct mhi_pci_retained_io {')
            cap = pci[cap_start:pci.index('\n};', cap_start)+3]
            names = ['mhi_pci_retained_io_check', 'mhi_pci_retained_io_read', 'mhi_pci_retained_io_write', 'mhi_pci_retained_transport_run', 'mhi_pci_retained_bhi_range', 'mhi_pci_retained_bhi_transfer', 'mhi_pci_retained_bootstrap_run', 'retained_transport_once_show', 'mhi_pci_read_reg', 'mhi_pci_write_reg']
            adapter = Path(__file__).with_name('transport-integration.c').read_text()
            adapter = adapter.replace('/* EXACT PCI CAPABILITY */', cap).replace('/* EXACT PCI OPERATIONS */', '\n\n'.join(function(pci, n) for n in names))
            core_fixture = core_fixture.replace("static void enable_irq(int irq){(void)irq;hardware.forbidden++;}", "static void enable_irq(int irq);")
            core_fixture = core_fixture[:core_fixture.index('int main(int argc,char **argv)')]
            if args.chain_only:
                from transport_chain import compose
                prefix = compose(root, prefix, core_fixture, adapter, function)
                core_fixture = ''
            else:
                core_fixture += adapter
        fixture = '#define TRANSPORT_CORE_FIXTURE\n' + prefix + core_fixture
    compiler = shlex.split(os.environ.get('HOST_CC', 'cc'))
    # Existing core loops/packed context ABI use these normal kernel allowances.
    flags = ['-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-unused-function', '-Wno-address-of-packed-member', '-Wno-sign-compare']
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
    with tempfile.TemporaryDirectory(prefix='retained-transport-', dir=os.environ.get('NIX_BUILD_TOP')) as d:
        c, exe = Path(d) / 'context.c', Path(d) / 'context'
        c.write_text(fixture)
        subprocess.run(compiler + flags + [str(c), '-o', str(exe)], check=True)
        core_cases = ['success', 'no-hold', 'not-embedded', 'active-core', 'old-context', 'already-retained', 'attempt-consumed',
                      'bad-channels', 'bad-events', 'bad-hw-count', 'dma64', 'empty-window', 'missing-voice-offload',
                      'fbc-mode', 'rddm-mode', 'segmented-mode', 'no-channel-metadata', 'no-event-metadata', 'no-command-metadata',
                      *[kind + str(i) for kind in ['ring-elements-', 'ring-offload-', 'ring-hw-', 'ring-index-', 'ring-type-'] for i in range(6)],
                      *['allocation-' + str(i) for i in range(1, 12)], *['overflow-' + str(i) for i in range(2, 12)],
                      'short-BAR', 'short-MHIREGLEN', 'unaligned-MHIREGLEN', 'oversize-MHIREGLEN', 'invalid-MHIREGLEN',
                      'BHI-inside-registers', 'BHI-unaligned', 'BHI-outside', 'BHI-last', 'BHIE-valid', 'BHIE-last',
                      'BHIE-inside-registers', 'BHIE-unaligned', 'BHIE-outside', 'BHIE-overlap',
                      'channel-db-inside-registers', 'channel-db-overlap-BHI', 'channel-db-unaligned', 'channel-db-outside', 'channel-db-last',
                      'event-db-inside-registers', 'event-db-overlap-BHI', 'event-db-overlap-channel', 'event-db-unaligned', 'event-db-outside', 'event-db-last',
                      'wrong-EE', 'pre-reset', 'pre-syserr', 'pre-M0', 'pre-no-ready', 'pre-invalid-control', 'pre-invalid-status',
                      'producer-unaligned-first', 'producer-backward-pair', 'producer-backward-sample',
                      *['early-read-error-' + str(i) for i in range(1, 10)],
                      *[kind + str(i) for kind in ['config-write-error-', 'config-bad-ack-', 'config-read-error-'] for i in range(1, 16)],
                      *['config-ignore-' + str(i) for i in [2, 4, 6, 12, 14, 15]],
                      *['doorbell-error-' + str(i) for i in range(1, 9)], 'request-error',
                      'pre-request-gap', 'immediate-M0', 'post-request-unstable', 'current-M1', 'delayed-event', 'producer-backward-post', 'M0-then-M1', 'last-credit', 'last-poll', 'fresh-after-prefix', 'producer-advancing',
                      'wrong-event', 'wrong-state', 'wrong-event-EE', 'M0-then-syserr-event', 'current-READY',
                      'status-only', 'stale-event', 'ignored-request', 'no-M0-event', 'baseline-budget',
                      'producer-high-first', 'producer-high-middle', 'producer-high-last', 'producer-below', 'producer-outside', 'producer-unaligned-second',
                      'post-reset', 'post-syserr', 'post-EE', 'late-reset', 'late-syserr', 'late-EE',
                      *[f'epoch-read-{epoch}-{word}' for epoch in range(2,5) for word in range(3)]]
        integration_cases = ['success', 'current-M1', 'BHI-fails', 'controller-refuses', 'controller-fails', 'restore-fails', 'core-fails', 'revoke-fails', 'abort-fails', 'replay', 'readback-busy', 'legacy-fences',
                             *['cap-' + n for n in ['inactive', 'task', 'irq', 'softirq', 'disabled', 'no-bootstrap', 'no-mode', 'no-probe-mode', 'no-consumption', 'no-owner', 'no-provenance', 'no-pin', 'no-core-hold', 'active-core', 'generic', 'endpoint', 'drvdata', 'regs', 'length', 'null-regs', 'domain-null', 'domain-type', 'domain-mismatch', 'captured-domain', 'no-prepared', 'no-grant', 'no-submit', 'no-complete', 'no-ready', 'already-revoked', 'unaligned', 'outside', 'last-overflow', 'valid']]]
        chain_cases = ['success','core-fails','grant-ignored','grant-readback-invalid','revoke-ignored','revoke-readback-invalid','abort-fails','revoke-abort-fails','revoke-abort-ignored']
        cases = args.case or (chain_cases if args.chain_only else integration_cases if args.integration_only else core_cases if args.core_only else ['success', 'no-hold', 'not-embedded', 'active-core', 'old-context', 'already-retained', 'normal-destroy', 'repeat', *['allocation-' + str(i) for i in range(1, 12)]])
        for n in cases:
            subprocess.run([str(exe), n], check=True, timeout=10)
        print(f'PASS: {len(cases)} retained {"whole-chain" if args.chain_only else "integration" if args.integration_only else "core" if args.core_only else "context"} cases')


if __name__ == '__main__':
    main()
