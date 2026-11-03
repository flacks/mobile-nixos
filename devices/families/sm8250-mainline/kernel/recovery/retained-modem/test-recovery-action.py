#!/usr/bin/env python3
"""Execute the typed reset action with real frame/policy/retirement stages."""
import argparse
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
    subprocess.run([sys.executable, str(directory / 'test-owner-frame.py'),
                    str(args.source), '--workdir', str(args.workdir / 'frame-control'),
                    '--case', 'success'], check=True, capture_output=True)
    template = (args.workdir / 'frame-control/owner-frame.c').read_text()
    template = template.replace(extract(template, 'main'), '')
    template = template.replace('bool recovery_attempted;', 'bool recovery_attempted; u64 recovery_start_generation; int recovery_start_result;')
    template = template.replace('struct mhi_controller { struct device *cntrl_dev;',
        'struct mhi_controller { struct device *cntrl_dev; void *regs; void (*reset)(struct mhi_controller *);')
    # This action stops before ordinary startup; it does not consume launch.
    template = template.replace(extract(template, 'mhi_pci_recovery_frame_launch'), '')
    source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    start = source.index('struct mhi_pci_recovery_effect {')
    effect = source[start:source.index('\n};', start) + 3]
    policy = (args.source / 'drivers/bus/mhi/host/recovery.c').read_text()
    policy = re.sub(r'^#include [^\n]+\n', '', policy, flags=re.M)
    qcom = (args.source / 'include/linux/pci-qcom-retained.h').read_text()
    qcom = re.sub(r'^#include [^\n]+\n', '', qcom, flags=re.M)
    template += ('\n#define U64_MAX UINT64_MAX\n#define EXPORT_SYMBOL_GPL(name)\n'
                 '#define IS_REACHABLE(option) 1\ntypedef uintptr_t dma_addr_t;\n'
                 + qcom + '\n' + policy + '\n' + effect + '\n')
    fixture = (directory / 'recovery-action.c').read_text()
    constants = runpy.run_path(str(directory / 'test-mhi-constants.py'))['endpoint_reset_constants'](args.source)
    fixture = fixture.replace('/* ACTUAL_ENDPOINT_RESET_CONSTANTS */', constants)
    template += extract(source, 'mhi_pci_recovery_current_start') + '\n'

    for marker, name in [('BEFORE_EFFECT', 'mhi_pci_recovery_before_effect'),
                         ('APPLY_EFFECT', 'mhi_pci_recovery_apply_effect'),
                         ('OFFLINE_EFFECT', 'mhi_pci_recovery_offline_effect'),
                         ('RETIRE', 'mhi_pci_recovery_retire'),
                         ('ACTION', 'mhi_pci_recovery_run')]:
        code = extract(source, name)
        if marker == 'ACTION':
            code = extract(source, 'mhi_pci_recovery_run_mode') + '\n' + code
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', code)
    generated = args.workdir / 'recovery-action.c'
    generated.write_text(template + fixture)
    binary = args.workdir / 'recovery-action'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['success', 'reset-readback-zero', 'reset-readback-offline',
             'disabled', 'stale-generation', 'self-worker',
             'atomic-context', 'irqs-disabled',
             'unavailable', 'busy-phase', 'lock-endpoint', 'quiesce-fails',
             'controller-refuses', 'cycle-fails', 'dma-fence-fails',
             'drain-fails', 'context-release-refuses', 'handoff-fails',
             'abort-fails', 'callback-refuses', 'callback-irqs', 'callback-owner', 'missing-callback',
             'missing-attempt', 'repeat-pre-effect', 'repeat-quiesce', 'repeat-consumed',
             'duplicate-before-effect',
             'duplicate-completed', 'late-old-request', 'max-generation']
    cases += ['offline-endpoint', 'config-unavailable', 'foreign-endpoint', 'no-registers', 'custom-reset']
    cases += ['current-starting', 'current-failed', 'current-unclaimed', 'current-prior-claim',
              'current-bhi', 'current-repeat-pre-effect', 'current-repeat-consumed', 'current-not-opened',
              'current-forged-failed', 'current-missing-decision', 'current-missing-handback',
              'current-missing-join', 'current-missing-retirement', 'current-incomplete-witness',
              'current-foreign-witness', 'current-stale-bhi', 'current-unavailable', 'owner-refuses']
    cases += ['pmic-success', 'pmic-duplicate', 'pmic-get-fails', 'pmic-empty-get', 'pmic-quiesce-fails',
              'pmic-controller-refuses', 'pmic-effect-fails', 'pmic-fence-fails']
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, text=True,
                             capture_output=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C typed recovery action cases')


if __name__ == '__main__':
    main()
