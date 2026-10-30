#!/usr/bin/env python3
"""Compose actual PM callbacks with real SRCU admission and permanent closure."""
import argparse
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    args.workdir.mkdir(parents=True, exist_ok=True)
    subprocess.run([sys.executable, '-B', str(directory / 'test-producers.py'),
                    str(args.source), '--workdir', str(args.workdir / 'control'),
                    '--case', 'close'], text=True, capture_output=True, check=True)
    base = (args.workdir / 'control/producers.c').read_text()
    base = base.replace(extract(base, 'main'), '')
    base = base.replace('struct device { int identity; void *bus; struct device *child; };',
                        'struct device { int identity; void *bus; struct device *child, *parent; };')
    base = base.replace('int current_state; };', 'int current_state; struct pci_bus *bus; };')
    header = (args.source / 'include/linux/mhi.h').read_text()
    state = re.search(r'^struct mhi_fast_suspend_state \{.*?^\};', header, re.M | re.S)
    if not state:
        raise ValueError('missing actual fast suspend state')
    base = base.replace('struct mhi_pci_device {', state.group() + '\nstruct mhi_pci_device {')
    base = base.replace('    void *pci_state;',
                        '    struct mhi_fast_suspend_state fast_state;\n'
                        '    bool fast_poll_was_enabled, fast_health_was_pending;\n    void *pci_state;')
    # These timer/work primitives are also used inside an admitted PM callback.
    # Real permanent closure still exercises the original strict teardown peer.
    for name, replacement in [
        ('cancel_work_sync', 'if (pm_callback) { lease(); return true; }'),
        ('timer_delete_sync', 'if (pm_callback) { lease(); return 1; }')]:
        old = extract(base, name)
        base = base.replace(old, old.replace('{', '{ ' + replacement, 1))
    base = base.replace('static _Thread_local int pm_depth;',
                        'static _Thread_local int pm_depth;\nstatic _Thread_local bool pm_callback;')
    reference = json.loads((directory / 'pm-callback-api-reference.json').read_text())
    declarations = []
    for path, parts in reference['headers'].items():
        actual = (args.source / path).read_text() if (args.source / path).is_file() else None
        for part in parts:
            if actual is not None and part['text'] not in actual:
                raise ValueError('changed primary PM API: ' + part['name'])
            declarations.append(part['declaration'])
    for name in ['mhi_pm_suspend', 'mhi_pm_resume', 'mhi_pm_fast_suspend', 'mhi_pm_fast_resume',
                 'mhi_power_down', 'mhi_unprepare_after_power_down']:
        match = re.search(r'^(?:int|void) ' + name + r'\([^;]+;', header, re.M)
        if not match:
            raise ValueError('missing actual MHI PM API: ' + name)
        declarations.append(match.group())
    source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    names = ['mhi_pci_runtime_get', 'mhi_pci_runtime_put',
             'mhi_pci_runtime_suspend', 'mhi_pci_runtime_resume', 'mhi_pci_fast_link_on',
             'mhi_pci_fast_restore_workers', 'mhi_pci_fast_suspend', 'mhi_pci_fast_resume',
             'mhi_pci_suspend', 'mhi_pci_resume', 'mhi_pci_freeze', 'mhi_pci_restore']
    if re.search(r'^static int mhi_pci_pm_operation_get\(', source, re.M):
        names.insert(0, 'mhi_pci_pm_operation_get')
    if re.search(r'^static void mhi_pci_system_pm_put\(', source, re.M):
        names.insert(0, 'mhi_pci_system_pm_put')
    if re.search(r'^static bool mhi_pci_recovery_pm_ready\(', source, re.M):
        names.insert(0, 'mhi_pci_recovery_pm_ready')
    if re.search(r'^static bool mhi_pci_recovery_suspend_ready\(', source, re.M):
        names.insert(0, 'mhi_pci_recovery_suspend_ready')
    fixture = (directory / 'pm-callbacks.c').read_text()
    fixture = fixture.replace('/* PRIMARY_PM_APIS */', '\n'.join(declarations))
    fixture = fixture.replace('/* ACTUAL_PM_FUNCTIONS */', '\n\n'.join(extract(source, n) for n in names))
    generated = args.workdir / 'pm-callbacks.c'
    generated.write_text('#define __must_check\n' + base + fixture)
    binary = args.workdir / 'pm-callbacks'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-pthread', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-sign-compare',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    actions = ['runtime-suspend', 'runtime-resume', 'system-suspend', 'system-resume',
               'fast-suspend', 'fast-resume', 'freeze', 'restore']
    states = ['normal', 'legacy', 'blocked', 'initializing', 'detached', 'owned', 'no-data',
              'pre-start', 'prepared-not-started', 'stale-start']
    cases = [(action, state) for action in actions for state in states]
    cases += [(action, 'held') for action in actions if action not in ['freeze', 'restore']]
    cases += [('pair', state) for state in ['normal', 'legacy', 'blocked', 'initializing',
                                          'detached', 'owned', 'fast', 'get-error', 'close-before-put',
                                          'pre-start', 'prepared-not-started', 'stale-start']]
    cases += [('put', state) for state in ['normal', 'legacy', 'blocked', 'initializing', 'detached', 'owned', 'held']]
    cases += [('pair', 'held')]
    cases += [(action, 'error') for action in ['runtime-suspend', 'runtime-resume', 'fast-suspend', 'fast-resume']]
    cases += [('runtime-resume', 'absent'), ('fast-resume', 'absent'),
              ('runtime-resume', 'enable-error'), ('fast-suspend', 'save-error'),
              ('runtime-suspend', 'already'), ('runtime-resume', 'already')]
    cases += [('cycle', state) for state in ['normal', 'blocked', 'detached',
                                            'duplicate-suspend', 'duplicate-resume']]
    cases += [('fast-cycle', state) for state in ['normal', 'blocked', 'detached',
                                                 'duplicate-suspend', 'duplicate-resume']]
    cases += [(action, state) for action in ['runtime-suspend', 'system-suspend', 'fast-suspend']
              for state in ['loading-boot', 'loading-restart', 'phase-unavailable', 'stale-epoch']]
    cases += [('pair', state) for state in ['loading-boot', 'loading-restart']]
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    for action, state in cases:
        run = subprocess.run([str(binary), action, state], env=env,
                             capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{action}/{state}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C PM/admission/accounting cases')


if __name__ == '__main__':
    main()
