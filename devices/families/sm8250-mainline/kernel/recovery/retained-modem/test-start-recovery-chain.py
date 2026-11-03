#!/usr/bin/env python3
"""Compose actual new startup/failure with distinct current-context retirement."""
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
    subprocess.run([sys.executable, '-B', str(directory / 'test-normal-start.py'), str(args.source),
                    '--workdir', str(args.workdir / 'control')], check=True, capture_output=True, text=True)
    template = (args.workdir / 'control/normal-start.c').read_text()
    template = template.replace(extract(template, 'main'), '')
    template = template.replace('struct mhi_controller { struct device *cntrl_dev;',
        'struct mhi_controller { struct device *cntrl_dev; void *regs; void (*reset)(struct mhi_controller *);')
    pci = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    effect = re.search(r'^struct mhi_pci_recovery_effect \{.*?^\};', pci, re.M | re.S).group()
    peers = (directory / 'recovery-action.c').read_text().split('int main(')[0]
    constants = runpy.run_path(str(directory / 'test-mhi-constants.py'))['endpoint_reset_constants'](args.source)
    peers = peers.replace('/* ACTUAL_ENDPOINT_RESET_CONSTANTS */', constants)
    peers = peers.replace('static struct mhi_pci_device *active_owner;', '')
    for name in ['current_work', 'mhi_pci_recovery_owner_check']:
        peers = peers.replace(extract(peers, name), '')
    reset_return = '\n\t*attempted = true; resets++;'
    if peers.count(reset_return) != 1:
        raise ValueError('missing exact successful reset peer boundary')
    peers = peers.replace(reset_return, '\n\t*attempted = true; resets++; master=false;', 1)
    peers = peers.replace('r->blocked = p->retained_owned = true;',
        'r->blocked = p->retained_owned = true; clear_bit(MHI_PCI_DEV_STARTED, &p->status);', 1)
    peers = peers.replace('old_owners--; retirements++;', 'c->mhi_ctxt=NULL; old_owners--; retirements++;', 1)
    for marker, name in [('BEFORE_EFFECT', 'mhi_pci_recovery_before_effect'),
                         ('APPLY_EFFECT', 'mhi_pci_recovery_apply_effect'),
                         ('OFFLINE_EFFECT', 'mhi_pci_recovery_offline_effect'),
                         ('RETIRE', 'mhi_pci_recovery_retire'), ('ACTION', 'mhi_pci_recovery_run')]:
        code = extract(pci, name)
        if marker == 'ACTION':
            code = extract(pci, 'mhi_pci_recovery_run_mode') + '\n' + code
        peers = peers.replace('/* ACTUAL_' + marker + ' */', code)
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'start-recovery-chain.c'
    generated.write_text(template + '\n' + effect + '\n' + peers + (directory / 'start-recovery-chain.c').read_text())
    binary = args.workdir / 'start-recovery-chain'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    cases = ['prepare', 'readback', 'async', 'pending', 'bhi', 'pre-effect', 'ambiguous']
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1', UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C startup/retirement/restart chain cases')


if __name__ == '__main__':
    main()
