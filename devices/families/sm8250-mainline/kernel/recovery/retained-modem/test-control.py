#!/usr/bin/env python3
"""Execute actual UAPI parsing/status/dispatch and notification ownership."""
import argparse
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('--workdir', type=Path, required=True)
parser.add_argument('--sanitize', action='store_true')
parser.add_argument('--case')
args = parser.parse_args()
directory = Path(__file__).resolve().parent
extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
references = json.loads((directory / 'control-api-reference.json').read_text())
checked = 0
for reference in references['references']:
    path = args.source / reference['file']
    if not path.is_file():
        continue
    if extract(path.read_text(), reference['name']) != reference['definition']:
        raise ValueError(f"changed primary control body: {reference['name']}")
    checked += 1
print(f'Verified primary control contract: {checked} reference entries', flush=True)
pci = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
feature = re.search(r'^static bool operational_recovery(?:\s*=\s*[^;]+)?;', pci, re.M)
if not feature or 'module_param(operational_recovery, bool, 0444);' not in pci:
    raise ValueError('missing read-only feature parameter')
functions = [extract(pci, n) for n in [
    'mhi_pci_recovery_mode', 'mhi_pci_recovery_user_owner', 'mhi_pci_recovery_parse',
    'mhi_pci_recovery_observe', 'mhi_pci_recovery_requested',
    'mhi_pci_recovery_status_changed', 'mhi_pci_recovery_phase_name',
    'operational_recovery_status_show', 'operational_recovery_control_store']]
types = []
for kind, name in [('enum', 'mhi_pci_recovery_action'), ('struct', 'mhi_pci_recovery_command')]:
    match = re.search(r'^' + kind + ' ' + name + r' \{.*?^\};', pci, re.M | re.S)
    if not match:
        raise ValueError('missing actual control type: ' + name)
    types.append(match.group())
prefix = (directory / 'owner-frame.c').read_text().split('/* ACTUAL_FRAME */')[0]
prefix = 'struct kernfs_node { int refs; }; struct kobject { struct kernfs_node *sd; };\n' + prefix
prefix = prefix.replace('struct srcu_struct { int unused; };', 'struct srcu_struct { int readers; };')
prefix = prefix.replace('struct device *parent;', 'struct device *parent; struct kobject kobj;')
prefix = prefix.replace('bool recovery_attempted;', 'bool recovery_attempted; u64 recovery_start_generation; int recovery_start_result; bool recovery_start_attempted; struct { bool published; } recovery_resources; struct kernfs_node *recovery_status_node;')
for marker, rel in [('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
                    ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h')]:
    prefix = prefix.replace('/* ACTUAL_' + marker + ' */',
        re.sub(r'^#include [^\n]+\n', '', (args.source / rel).read_text(), flags=re.M))
runtime = (args.source / 'drivers/bus/mhi/host/recovery-runtime.c').read_text()
runtime_functions = '\n'.join(extract(runtime, n) for n in [
    'mhi_recovery_operation_get', 'mhi_recovery_operation_put', 'mhi_recovery_request_generation'])
fixture = (directory / 'control.c').read_text()
fixture = fixture.replace('/* ACTUAL_TYPES */', '\n'.join(types))
fixture = fixture.replace('/* ACTUAL_FEATURE_PARAMETER */', feature.group())
start = pci.index('static DEVICE_ATTR(operational_recovery_status,')
end = pci.index('\n};', pci.index('static const struct attribute_group mhi_pci_operational_group', start)) + 3
fixture = fixture.replace('/* ACTUAL_VISIBILITY */', pci[start:end])
fixture = fixture.replace('/* ACTUAL_RUNTIME */', runtime_functions)
fixture = fixture.replace('/* ACTUAL_CONTROL */', '\n'.join(functions))
args.workdir.mkdir(parents=True, exist_ok=True)
generated = args.workdir / 'control.c'; generated.write_text(prefix + fixture)
binary = args.workdir / 'control'
command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
    '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
    '-Wno-unused-variable', '-Wno-unused-parameter', '-o', str(binary), str(generated)]
if args.sanitize:
    command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
subprocess.run(command, check=True)
cases = ['feature-default', 'visible-status', 'visible-control', 'visible-disabled',
         'visible-generic', 'visible-private', 'visible-null', 'visible-mixed',
         'visible-unknown', 'parse-start', 'parse-recover', 'parse-max', 'parse-empty', 'parse-zero',
         'parse-leading-zero', 'parse-overflow', 'parse-sign', 'parse-version',
         'parse-action', 'parse-tab', 'parse-extra', 'parse-double-newline',
         'parse-nul', 'parse-oversize', 'parse-missing', 'parse-null',
         'write-start1', 'write-start2', 'write-recover', 'write-cached-error',
         'write-stale', 'write-no-cap', 'write-disabled', 'write-diagnostic',
         'write-hold', 'write-bootstrap', 'write-transport', 'write-generic',
         'write-not-private', 'write-wrong-device', 'write-no-runtime',
         'write-detached', 'write-initializing', 'write-unpublished',
         'write-shutdown', 'write-malformed', 'write-missing-node',
         'write-late-detach', 'observe-once', 'observe-duplicate', 'observe-race',
         'notify-request', 'notify-stale', 'notify-no-node', 'notify-detached',
         'status-booting', 'status-ready', 'status-blocked', 'status-unclaimed',
         'status-detached', 'status-initializing', 'status-no-runtime', 'status-unknown']
if args.case:
    cases = [args.case]
env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
           UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
for case in cases:
    run = subprocess.run([str(binary), case], env=env, text=True, capture_output=True, timeout=10)
    if run.returncode:
        raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    if case.startswith('status-'):
        value = json.loads(run.stdout)
        assert value['version'] == 1
        assert value['runtime'] == (case != 'status-no-runtime')
        if value['runtime']:
            assert value['transport_ready'] == (case == 'status-ready')
            assert value['generation'] == value['context_generation'] == 1
        assert not any(key in value for key in ['endpoint', 'domain', 'imsi', 'iccid'])
print(f'PASS: {len(cases)} actual-C control/status/notification cases')
