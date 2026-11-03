#!/usr/bin/env python3
"""Run real poll/status/timer producers and permanent close with threaded peers."""
import argparse
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess


def body(path):
    return re.sub(r'^#include [^\n]+\n', '', path.read_text(), flags=re.M)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--teardown', action='store_true')
    parser.add_argument('--case')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    constants = runpy.run_path(str(directory / 'test-mhi-constants.py'))['constants']
    root = args.source / 'drivers/bus/mhi/host'
    prefix = (directory / 'runtime-lifetime.c').read_text().split('/* ACTUAL_MHI_CONSTANTS */')[0]
    prefix = prefix.replace('void *mhi_ctxt;', '''void *mhi_ctxt;
    void *regs, *bhi, *bhie;
    pthread_rwlock_t pm_lock;
    int (*read_reg)(struct mhi_controller *, void *, uint32_t *);
    struct mhi_event *mhi_event;
    unsigned int total_ev_rings;
    int *irq;
    struct mhi_chan *mhi_chan;
    unsigned int max_chan;
    int dev_state;
    wait_queue_head_t state_event;
    bool embedded_sbl, diagnostic_probe_hold, fbc_download;
    size_t rddm_size, seg_len;''')
    fixture = prefix + (directory / 'producers.c').read_text()
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', root / 'recovery-internal.h')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(path))
    source = (root / 'pci_generic.c').read_text()
    internal = (root / 'internal.h').read_text()
    common = (root.parent / 'common.h').read_text()
    public = (args.source / 'include/linux/mhi.h').read_text()
    declarations = [constants(args.source)]
    for text, name in [(internal, 'mhi_pm_state'), (public, 'mhi_callback'),
                       (public, 'mhi_state'), (common, 'mhi_ev_ccs')]:
        match = re.search(r'enum ' + name + r' \{.*?\n\};', text, re.S)
        if not match:
            raise ValueError(f'missing production enum: {name}')
        declarations.append(match.group())
    match = re.search(r'enum[^;{]*\{[^}]*MHI_PCI_DEV_STARTED[^}]*\};', source)
    if not match:
        raise ValueError('missing production PCI status bits')
    declarations.append(match.group())
    for name in ['MHI_PCI_POLL_INTERVAL_MS', 'HEALTH_CHECK_PERIOD']:
        match = re.search(r'^#define ' + name + r'[^\n]*', source, re.M)
        if not match:
            raise ValueError(f'missing producer constant: {name}')
        declarations.append(match.group())
    for name in ['MHISTATUS', 'BHI_EXECENV', 'BHI_STATUS', 'BHI_ERRCODE',
                 'BHI_ERRDBG1', 'BHI_ERRDBG2', 'BHI_ERRDBG3', 'BHIE_TXVECSTATUS_OFFS']:
        match = re.search(r'^#define ' + name + r'\s+[^\n]*', common, re.M)
        if not match:
            raise ValueError(f'missing register constant: {name}')
        declarations.append(match.group())
    for name in ['mhi_poll_event_rings', 'mhi_get_exec_env', 'mhi_queue_mission_mode']:
        match = re.search(r'^(?:void|int|enum mhi_ee_type) ' + name + r'\([^;]+;',
                          internal + '\n' + public, re.M)
        if not match:
            raise ValueError(f'missing producer adapter declaration: {name}')
        declarations.append(match.group())
    if args.teardown:
        for name in ['mhi_power_down', 'mhi_unprepare_after_power_down',
                     'mhi_unregister_controller', 'mhi_soc_reset']:
            match = re.search(r'^void ' + name + r'\([^;]+;', public, re.M)
            if not match:
                raise ValueError(f'missing actual teardown declaration: {name}')
            declarations.append(match.group())
        reference = json.loads((directory / 'driver-teardown-api-reference.json').read_text())
        header = args.source / reference['file']
        full_header = header.read_text() if header.is_file() else None
        for item in reference['references']:
            if 'declaration' in item:
                declarations.append(item['declaration'])
            if full_header:
                if 'declaration' in item and item['declaration'] not in full_header:
                    raise ValueError(f'changed primary teardown declaration: {item["name"]}')
                if 'definition' in item and extract(full_header, item['name']) != item['definition']:
                    raise ValueError(f'changed primary teardown body: {item["name"]}')
        if full_header:
            print('PASS: four primary PCI teardown references')
    fixture = fixture.replace('/* ACTUAL_PRODUCER_TYPES */', '\n'.join(declarations))
    fixture = fixture.replace('/* TEARDOWN_PEERS */',
                              (directory / 'driver-teardown.c').read_text() if args.teardown else '')
    functions = []
    for file, names in [('recovery-runtime.c', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put',
                                               'mhi_recovery_detach', 'mhi_recovery_block', 'mhi_recovery_blocked']),
                        ('recovery-irq.c', ['mhi_recovery_irq_quiesce_locked', 'mhi_recovery_irq_quiesce',
                                            'mhi_recovery_irq_detach']),
                        ('pci_generic.c', ['mhi_pci_is_alive', 'mhi_pci_poll_diag_sample',
                                           'mhi_pci_poll_start', 'mhi_pci_poll_stop',
                                           'mhi_pci_poll_worker', 'health_check', 'mhi_pci_status_cb',
                                           'mhi_pci_recovery_quiesce'])]:
        text = (root / file).read_text()
        functions.extend(extract(text, name) for name in names)
    has_close = re.search(r'^static int (?:__maybe_unused )?mhi_pci_recovery_close\(', source, re.M)
    if has_close:
        functions.append(extract(source, 'mhi_pci_recovery_close'))
    if args.teardown:
        functions.extend(extract(source, name) for name in ['mhi_pci_remove', 'mhi_pci_shutdown'])
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    fixture = fixture.replace('/* CLOSE_AVAILABLE */', '#define HAVE_CLOSE 1' if has_close else '')
    fixture = fixture.replace('/* TEARDOWN_AVAILABLE */', '#define HAVE_TEARDOWN 1' if args.teardown else '')
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'producers.c'
    generated.write_text(fixture)
    binary = args.workdir / 'producers'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-pthread', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-sign-compare',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['alive', 'alive-legacy', 'alive-blocked', 'alive-detached', 'alive-dead',
             'alive-all-ones', 'alive-read-error', 'alive-read-error-legacy',
             'alive-read-error-starting', 'alive-read-error-unset', 'alive-initializing',
             'start', 'start-legacy', 'start-blocked', 'start-detached', 'start-owned',
             'start-disabled', 'start-not-started', 'start-duplicate',
             'worker', 'worker-legacy', 'worker-blocked', 'worker-detached', 'worker-owned',
             'worker-disabled', 'worker-not-started', 'worker-error', 'worker-mission',
             'status', 'status-legacy', 'status-blocked', 'status-detached', 'status-owned', 'status-no-data',
             'status-fatal', 'status-error', 'status-ignored', 'status-initializing',
             'health', 'health-dead', 'health-all-ones', 'health-read-error',
             'health-read-error-legacy', 'health-blocked', 'health-detached', 'health-owned',
             'health-suspended', 'health-not-started', 'health-legacy', 'health-initializing',
             'start-initializing', 'worker-initializing',
             'held-start', 'held-worker', 'held-rearm', 'held-status', 'held-health', 'held-health-rearm',
             'quiesce-held-start', 'quiesce-held-worker', 'quiesce-held-rearm',
             'quiesce-held-status', 'quiesce-held-health', 'quiesce-held-health-rearm']
    if has_close:
        cases += ['close', 'close-duplicate', 'close-poll-context', 'close-recovery-context', 'close-interrupt']
    if args.teardown:
        cases = ['remove', 'remove-duplicate', 'remove-initializing', 'shutdown',
                 'remove-no-data', 'shutdown-no-data', 'remove-legacy', 'shutdown-legacy',
                 'remove-private', 'shutdown-private']
    if args.case:
        cases = [args.case]
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C {"driver teardown" if args.teardown else "producer/close lifetime"} cases')


if __name__ == '__main__':
    main()
