#!/usr/bin/env python3
"""Execute the actual private PCI/PBL fence producer with faulted MMIO peers."""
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
    function = runpy.run_path(str(Path(__file__).with_name('test-channels.py')))['function']
    source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    functions = '\n\n'.join(function(source, name) for name in [
        'mhi_pci_retained_restore', 'mhi_pci_recovery_fresh_pbl',
        'mhi_pci_recovery_dma_fence'])
    controller = (args.source / 'drivers/pci/controller/dwc/pcie-qcom.c').read_text()
    names = ['__qcom_pcie_recovery_check',
             'qcom_pcie_recovery_check_reset', 'qcom_pcie_recovery_check']
    controller_check = '\n\n'.join(function(controller, name) for name in names)
    fixture = Path(__file__).with_name('physical-fence.c').read_text()
    registers = (args.source / 'drivers/bus/mhi/common.h').read_text()
    registers = registers[:registers.index('/* Command Ring Element macros */')]
    registers = '\n'.join(line for line in registers.splitlines() if line.startswith('#define '))
    fixture = fixture.replace('/* ACTUAL_REGISTERS */', registers)
    fixture = fixture.replace('/* ACTUAL_POLICY_HEADER */', body(args.source / 'include/linux/mhi-recovery.h'))
    fixture = fixture.replace('/* ACTUAL_POLICY */', body(args.source / 'drivers/bus/mhi/host/recovery.c'))
    fixture = fixture.replace('/* ACTUAL_CONTROLLER_CHECK */', controller_check)
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', functions)
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'fence.c'
    generated.write_text(fixture)
    binary = args.workdir / 'fence'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['success', 'present-bhie', 'dirty-bhie', 'absent-required-bhie',
        'all-ones-length', 'bad-length', 'bad-bhi-offset', 'bhi-alias',
        'bhie-alias', 'bhie-overflow', 'old-sbl', 'reset-busy', 'old-ready',
        'pbl-syserr', 'pbl-error-state', 'pbl-error-flag',
        'bhi-busy', 'old-doorbell', 'not-owned', 'irqs-active',
        'controller-unqualified', 'config-restore-failed', 'clear-unacked',
        'late-ee-change', 'late-controller-loss', 'reset-decode-cleared',
        'reset-master-on', 'reset-command-invalid', 'restore-master-on',
        'restore-decode-missing', 'restore-bar-corrupt', 'late-decode-loss']
    for case in cases:
        subprocess.run([str(binary), case], env=env, check=True, timeout=10)
    print(f'PASS: {len(cases)} actual-C physical-fence producer cases')


if __name__ == '__main__':
    main()
