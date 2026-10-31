#!/usr/bin/env python3
"""Require behavioral rejection of compiled control/probe ownership faults."""
import argparse
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('--workdir', type=Path, required=True)
parser.add_argument('--sanitize', action='store_true')
args = parser.parse_args()
directory = Path(__file__).resolve().parent
extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
variants = [
    ('skip-capability', 'control', 'write-no-cap', 'pci_generic.c',
     'operational_recovery_control_store',
     'if (!capable(CAP_SYS_ADMIN))', 'if (false && !capable(CAP_SYS_ADMIN))'),
    ('allow-mixed-modes', 'control', 'write-transport', 'pci_generic.c',
     'mhi_pci_recovery_mode', '!retained_bootstrap && !retained_transport;',
     '!retained_bootstrap;'),
    ('ignore-private-owner', 'control', 'write-not-private', 'pci_generic.c',
     'mhi_pci_recovery_user_owner', '|| !p->recovery_private ||', '||'),
    ('skip-observer', 'control', 'write-start1', 'pci_generic.c',
     'operational_recovery_control_store',
     'ret = mhi_pci_recovery_observe(p);', 'ret = 0;'),
    ('skip-late-lifetime-check', 'control', 'write-late-detach', 'pci_generic.c',
     'mhi_pci_recovery_observe',
     'if (!kn)\n\t\treturn -ENOENT;\n\tspin_lock_irqsave(&r->lock, flags);\n\tif (r->detached',
     'if (!kn)\n\t\treturn -ENOENT;\n\tspin_lock_irqsave(&r->lock, flags);\n\tif (false'),
    ('leak-duplicate-node', 'control', 'observe-race', 'pci_generic.c',
     'mhi_pci_recovery_observe', 'sysfs_put(kn);', '(void)kn;'),
    ('notify-after-lease', 'control', 'notify-request', 'recovery-runtime.c',
     'mhi_recovery_request_generation',
     'if (notify)\n\t\tr->request(mhi_cntrl, generation);\n\tmhi_recovery_operation_put(mhi_cntrl, token);',
     'mhi_recovery_operation_put(mhi_cntrl, token);\n\tif (notify)\n\t\tr->request(mhi_cntrl, generation);'),
    ('accept-nondigit', 'control', 'parse-sign', 'pci_generic.c',
     'mhi_pci_recovery_parse', "if (buf[i] < '0' || buf[i] > '9')",
     "if (false && (buf[i] < '0' || buf[i] > '9'))"),
    ('accept-overflow', 'control', 'parse-overflow', 'pci_generic.c',
     'mhi_pci_recovery_parse',
     'if (generation > U64_MAX / 10 ||\n\t\t    (generation == U64_MAX / 10 && digit > U64_MAX % 10))',
     'if (false && (generation > U64_MAX / 10 ||\n\t\t    (generation == U64_MAX / 10 && digit > U64_MAX % 10)))'),
    ('ready-while-blocked', 'control', 'status-blocked', 'pci_generic.c',
     'operational_recovery_status_show', '!r->blocked && !r->requested &&',
     '!r->requested &&'),
    ('wrong-subsystem', 'probe-selection', 'subsystem', 'pci_generic.c',
     'mhi_pci_probe', '|| pdev->subsystem_device != 0x010c', ''),
    ('skip-private-constructor', 'probe-selection', 'success', 'pci_generic.c',
     'mhi_pci_probe',
     'return mhi_pci_recovery_probe(pdev, info, mhi_pci_recovery_requested);',
     'return 0;'),
    ('swap-start-dispatch', 'control', 'write-start1', 'pci_generic.c',
     'operational_recovery_control_store',
     'ret = mhi_pci_recovery_first_start(p, command.generation);',
     'ret = mhi_pci_recovery_run(p, command.generation);'),
    ('notify-missing-node', 'control', 'notify-no-node', 'pci_generic.c',
     'mhi_pci_recovery_requested', 'if (kn)\n\t\tsysfs_notify_dirent(kn);',
     'sysfs_notify_dirent(kn);'),
]
args.workdir.mkdir(parents=True, exist_ok=False)
results = []
for name, suite, case, filename, function, old, new in variants:
    root = args.workdir / name
    source = root / 'source'
    shutil.copytree(args.source, source)
    path = source / 'drivers/bus/mhi/host' / filename
    text = path.read_text()
    body = extract(text, function)
    if body.count(old) != 1:
        raise ValueError(f'{name}: mutation anchor changed')
    path.write_text(text.replace(body, body.replace(old, new), 1))
    command = [sys.executable, '-B', str(directory / ('test-' + suite + '.py')),
               str(source), '--workdir', str(root / 'test'), '--case', case]
    if args.sanitize:
        command.append('--sanitize')
    run = subprocess.run(command, text=True, capture_output=True)
    output = run.stdout + run.stderr
    (root / 'output.log').write_text(output)
    compiled = (root / 'test' / suite).is_file()
    # A changed body must compile and then fail an actual C or JSON assertion.
    # Missing anchors, extraction/compile errors and unrelated exceptions fail
    # this runner rather than masquerading as regression coverage.
    rejected = compiled and run.returncode != 0 and (
        'failed:' in output or 'AssertionError' in output or
        ('Assertion `' in output and 'failed.' in output))
    result = dict(mutation=name, command=command, compiled=compiled,
                  exit=run.returncode, behavioral_rejection=rejected,
                  log=str(root / 'output.log'))
    results.append(result)
    print(name, 'compiled=', compiled, 'rejected=', rejected, flush=True)
(args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
assert all(result['behavioral_rejection'] for result in results)
print('PASS:', len(results), 'compiled control/probe mutation rejections')
