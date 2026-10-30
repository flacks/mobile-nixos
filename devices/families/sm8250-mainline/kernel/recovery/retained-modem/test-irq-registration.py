#!/usr/bin/env python3
"""Execute actual IRQ registration/free roots with real runtime declarations."""
import argparse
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
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    prefix = (directory / 'runtime-lifetime.c').read_text().split('/* ACTUAL_MHI_CONSTANTS */')[0]
    prefix = prefix.replace('struct mhi_controller {',
                            'struct mhi_event { bool offload_ev; unsigned int irq; int task; };\nstruct mhi_controller {')
    prefix = prefix.replace('void *mhi_ctxt;', 'void *mhi_ctxt;\n\tstruct mhi_event *mhi_event;\n\tunsigned int total_ev_rings, nr_irqs;\n\tunsigned long irq_flags;\n\tint *irq;')
    root = args.source / 'drivers/bus/mhi/host'
    fixture = prefix + (directory / 'irq-registration.c').read_text()
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', root / 'recovery-internal.h')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(path))
    internal = (root / 'internal.h').read_text()
    declarations = re.findall(r'^irqreturn_t mhi_(?:intvec_handler|intvec_threaded_handler|irq_handler)\([^;]+;', internal, re.M)
    if len(declarations) != 3:
        raise ValueError('missing production IRQ handler declarations')
    fixture = fixture.replace('/* ACTUAL_IRQ_DECLARATIONS */', '\n'.join(declarations))
    functions = []
    for file, names in [('recovery-runtime.c', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put',
                                               'mhi_recovery_detach', 'mhi_recovery_blocked']),
                        ('recovery-irq.c', ['mhi_recovery_irq_enable', 'mhi_recovery_irq_quiesce_locked',
                                            'mhi_recovery_irq_quiesce', 'mhi_recovery_irq_detach']),
                        ('init.c', ['mhi_init_irq_setup', 'mhi_deinit_free_irq'])]:
        source = (root / file).read_text()
        functions.extend(extract(source, name) for name in names)
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'irq-registration.c'
    generated.write_text(fixture)
    binary = args.workdir / 'irq-registration'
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
    cases = ['distinct', 'shared', 'offload', 'legacy', 'duplicate-setup',
             'primary-fails', 'event-fails', 'event-out-of-range', 'detached-setup',
             'blocked-setup', 'detach-enabled', 'detach-disabled', 'held-enable',
             'held-token', 'not-registered-enable', 'initializing-setup', 'initializing-requested']
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C IRQ registration/free and concurrent detach cases')


if __name__ == '__main__':
    main()
