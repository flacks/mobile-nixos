#!/usr/bin/env python3
"""Execute original-owner reservation/publication, notifications and init unwind."""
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
    source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
    names = ['mhi_pci_recovery_registration_ready', 'mhi_pci_recovery_registration_set',
             'mhi_pci_recovery_owner_reserve', 'mhi_pci_recovery_owner_pin',
             'mhi_pci_recovery_owner_keep', 'mhi_pci_recovery_owner_abort_pin',
             'mhi_pci_recovery_owner_publish', 'mhi_pci_recovery_owner_release',
             'mhi_pci_recovery_owner_check',
             'mhi_pci_recovery_invalidate', 'mhi_pci_init', 'mhi_pci_exit']
    # A missing source capability is the initial RED, never a mutation success.
    functions = [extract(source, name) for name in names]
    args.workdir.mkdir(parents=True, exist_ok=True)
    subprocess.run([sys.executable, '-B', str(directory / 'test-producers.py'),
                    str(args.source), '--workdir', str(args.workdir / 'control'),
                    '--case', 'close'], capture_output=True, text=True, check=True)
    template = (args.workdir / 'control/producers.c').read_text()
    template = template.replace(extract(template, 'main'), '')
    template = template.replace('struct device { int identity; void *bus; struct device *child; };',
        'struct device { int identity; void *bus; struct device *child; '
        'bool registered; unsigned refs; struct device_driver *driver; struct device *parent; };')
    template = template.replace('struct iommu_domain { int identity; };',
                                'struct iommu_domain { int identity; int type; };')
    template = template.replace('struct pci_dev { struct device dev; bool is_virtfn; void *data; int current_state; };',
        'struct pci_dev { struct device dev; bool is_virtfn; void *data; int current_state; '
        'struct pci_bus *bus; unsigned vendor, device, subsystem_vendor, subsystem_device, devfn; };')
    public = (args.source / 'include/linux/mhi.h').read_text()
    declarations = []
    for kind, name in [('enum', 'mhi_db_brst_mode'), ('enum', 'mhi_er_data_type'),
                       ('struct', 'mhi_event_config'), ('struct', 'mhi_controller_config')]:
        match = re.search(r'^' + kind + ' ' + name + r' \{.*?^\};', public, re.M | re.S)
        if not match:
            raise ValueError(f'missing production resource type: {name}')
        declarations.append(match.group())
    for name in ['mhi_pci_resources', 'mhi_pci_recovery_owner']:
        match = re.search(r'^struct ' + name + r' \{.*?^\};', source, re.M | re.S)
        if not match:
            raise ValueError(f'missing production owner type: {name}')
        if name == 'mhi_pci_resources':
            declarations.append(match.group())
        else:
            owner_struct = match.group()
    phase = re.search(r'^enum mhi_pci_recovery_owner_phase \{.*?^\};', source, re.M | re.S)
    if not phase:
        raise ValueError('missing production owner phases')
    template = template.replace('struct mhi_pci_device {',
        '\n'.join(declarations) + '\nstruct mhi_pci_device {')
    template = template.replace('    void *pci_state;',
        '    struct mhi_pci_resources recovery_resources;\n    void *pci_state;')
    reference = json.loads((directory / 'owner-invalidation-api-reference.json').read_text())
    apis = []
    for file, item in reference['headers'].items():
        path = args.source / file
        actual = path.read_text() if path.is_file() else None
        for part in item:
            if actual is not None and part['text'] not in actual:
                raise ValueError(f'changed primary lifetime adapter: {part["name"]}')
            if part.get('emit', True):
                apis.append(part['text'])
    qcom = (args.source / 'include/linux/pci-qcom-retained.h').read_text()
    qcom = re.sub(r'^#include [^\n]+\n', '', qcom, flags=re.M)
    fixture = (directory / 'owner-invalidation.c').read_text()
    fixture = fixture.replace('/* OWNER_TYPES */', phase.group() + '\n' + owner_struct)
    fixture = fixture.replace('/* PRIMARY_APIS */', '\n'.join(apis) + '\n' + qcom)
    runtime = (args.source / 'drivers/bus/mhi/host/recovery-runtime.c').read_text()
    fixture = fixture.replace('/* OWNER_FUNCTIONS */',
        extract(runtime, 'mhi_recovery_publish_initial') + '\n' + '\n\n'.join(functions))
    for name in ['mhi_pci_recovery_pci_notifier', 'mhi_pci_recovery_platform_notifier']:
        match = re.search(r'^static struct notifier_block ' + name + r' = \{.*?^\};', source, re.M | re.S)
        if not match:
            raise ValueError(f'missing real lifetime notifier: {name}')
        fixture = fixture.replace('/* ' + name + ' */', match.group())
    prefix = '#define __iomem\n#define __init\n#define __exit\n#define __must_check\n#define __rcu\n'
    generated = args.workdir / 'owner-invalidation.c'
    generated.write_text(prefix + template + fixture)
    binary = args.workdir / 'owner-invalidation'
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
    cases = ['publish', 'duplicate', 'not-ready', 'private-required', 'module-refused',
             'wrong-profile', 'wrong-board', 'wrong-device', 'wrong-host', 'wrong-root',
             'reserve-without-runtime', 'delete-before-runtime', 'publish-domain-mismatch',
             'missing-domain', 'pin-refused', 'pin-invalidated', 'pin-check-fails',
             'pin-publish-fails', 'resource-incomplete', 'cpu-open-fails',
             'invalid-before-publish', 'invalid-during-publish', 'abort-clean', 'abort-kept',
             'release-published', 'release-resources-live', 'release-core-live',
             'init', 'init-pci-bus-fails', 'init-platform-bus-fails', 'init-driver-fails',
             'init-deferred', 'init-deferred-driver-fails', 'init-retry-refuses',
             'init-publishes', 'init-publishes-retry-error', 'exit']
    cases += ['check-published', 'check-invalidated', 'check-domain-mismatch',
              'check-before-publication', 'check-provider-refuses']
    cases += [event + '-' + device for event in ['unbind', 'delete', 'construct-delete', 'held-unbind']
              for device in ['endpoint', 'root', 'host']]
    cases += ['unrelated', 'late-event', 'duplicate-unbind']
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C original-owner/invalidation cases')


if __name__ == '__main__':
    main()
