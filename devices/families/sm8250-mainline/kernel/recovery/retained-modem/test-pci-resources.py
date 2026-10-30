#!/usr/bin/env python3
"""Execute manual PCI resource construction/rollback with production types."""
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
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    root = args.source / 'drivers/bus/mhi/host'
    source = (root / 'pci_generic.c').read_text()
    functions = []
    for file, names in [('recovery-runtime.c', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put',
                                               'mhi_recovery_detach']),
                        ('pci_generic.c', ['mhi_pci_resources_release', 'mhi_pci_resources_claim'])]:
        text = (root / file).read_text()
        functions.extend(extract(text, name) for name in names)
    prefix = (directory / 'runtime-lifetime.c').read_text().split('/* ACTUAL_MHI_CONSTANTS */')[0]
    prefix = prefix.replace('void *mhi_ctxt;', '''void *mhi_ctxt;
    void *regs, *bhi, *bhie;
    unsigned long reg_len;
    unsigned int nr_irqs;
    int *irq;''')
    fixture = prefix + (directory / 'pci-resources.c').read_text()
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', root / 'recovery-internal.h')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(path))
    header = (args.source / 'include/linux/mhi.h').read_text()
    declarations = []
    for kind, name in [('enum', 'mhi_db_brst_mode'), ('enum', 'mhi_er_data_type'),
                       ('struct', 'mhi_event_config'), ('struct', 'mhi_controller_config')]:
        match = re.search(r'^' + kind + ' ' + name + r' \{.*?^\};', header, re.M | re.S)
        if not match:
            raise ValueError(f'missing production configuration type: {name}')
        declarations.append(match.group())
    match = re.search(r'^struct mhi_pci_resources \{.*?^\};', source, re.M | re.S)
    if not match:
        raise ValueError('missing production resource ledger')
    fixture = fixture.replace('/* ACTUAL_RESOURCE_TYPES */', '\n'.join(declarations) + '\n' + match.group())
    reference = json.loads((directory / 'pci-resource-api-reference.json').read_text())
    declarations = []
    for name, item in reference['headers'].items():
        primary = args.source / name
        text = primary.read_text() if primary.is_file() else None
        for api in item['declarations']:
            if text is not None and api['declaration'] not in text:
                raise ValueError(f'primary PCI declaration changed: {api["name"]}')
            declarations.append(api['declaration'])
        if 'inline_reference' in item:
            api = item['inline_reference']
            if text is not None and extract(text, api['name']) != api['body']:
                raise ValueError(f'primary PCI inline changed: {api["name"]}')
            declarations.append(api['declaration'])
    fixture = fixture.replace('/* ACTUAL_PCI_APIS */', '\n'.join(declarations))
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'pci-resources.c'
    generated.write_text(fixture)
    binary = args.workdir / 'pci-resources'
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
    cases = ['success', 'shared', 'duplicate', 'clone-fails', 'enable-fails', 'command-read-fails',
             'master-stuck', 'region-fails', 'map-fails', 'mask-fails', 'vectors-fail',
             'array-fails', 'vector-lookup-fails', 'invalid-config', 'invalid-bar', 'invalid-bounce', 'event-overflow',
             'published-refusal', 'registered-refusal', 'context-refusal', 'sfr-refusal',
             'fbc-refusal', 'rddm-refusal', 'bhi-refusal', 'inflight-refusal',
             'held-operation', 'late-owner', 'foreign-endpoint']
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C manual PCI resource ownership cases')


if __name__ == '__main__':
    main()
