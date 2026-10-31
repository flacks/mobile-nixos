#!/usr/bin/env python3
"""Run actual current-context/failure metadata validators and pure policy."""
import argparse
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    root = args.source / 'drivers/bus/mhi/host'
    pci = (root / 'pci_generic.c').read_text()
    prefix = (directory / 'owner-frame.c').read_text().split('/* ACTUAL_FRAME */')[0]
    prefix = prefix.replace('bool recovery_attempted;', 'bool recovery_attempted; u64 recovery_start_generation; int recovery_start_result;')
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', root / 'recovery-internal.h')]:
        prefix = prefix.replace('/* ACTUAL_' + marker + ' */', re.sub(r'^#include [^\n]+\n', '', path.read_text(), flags=re.M))
    prefix += '\n#define U64_MAX UINT64_MAX\n#define EXPORT_SYMBOL_GPL(name)\n' + re.sub(r'^#include [^\n]+\n', '', (root / 'recovery.c').read_text(), flags=re.M)
    fixture = (directory / 'current-start.c').read_text().replace('/* ACTUAL_FUNCTIONS */',
        '\n\n'.join(extract(pci, n) for n in ['mhi_pci_recovery_current_start', 'mhi_pci_recovery_record_start_failure']))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'current-start.c'; generated.write_text(prefix + fixture)
    binary = args.workdir / 'current-start'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-variable',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    cases = ['initial-claimed', 'initial-unclaimed', 'restart-claimed', 'restart-unclaimed', 'restart-prior-claim',
             'disabled', 'detached', 'initializing', 'missing-core', 'missing-irqs', 'not-opened',
             'stale-completion', 'stale-start-decision', 'foreign-endpoint', 'missing-domain', 'future-claim',
             'initial-prior-receipt', 'initial-prior-retirement', 'missing-source', 'missing-effect',
             'missing-dma-fence', 'missing-verification', 'missing-retirement', 'missing-destructor', 'missing-join',
             'missing-handoff', 'witness-endpoint', 'witness-domain', 'witness-current', 'witness-source',
             'witness-reset', 'witness-hold', 'witness-link', 'witness-master', 'witness-pbl', 'witness-contexts',
             'witness-callbacks', 'not-blocked', 'not-requested', 'wrong-phase', 'irq-still-enabled', 'bhi-current', 'bhi-stale',
             'initial-pre-effect', 'restart-pre-effect', 'retry-consumed', 'retry-in-progress', 'retry-success',
             'retry-unknown-abort', 'retry-controller-attempted', 'retry-wrong-origin', 'retry-wrong-source']
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1', UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, text=True, capture_output=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C current-start qualification cases')


if __name__ == '__main__':
    main()
