#!/usr/bin/env python3
"""Execute terminal shutdown with actual frame/action/policy and typed peers."""
import argparse
import json
import os
from pathlib import Path
import runpy
import shlex
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('--workdir', type=Path, required=True)
parser.add_argument('--sanitize', action='store_true')
parser.add_argument('--case')
args = parser.parse_args()
directory = Path(__file__).resolve().parent
extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
references = json.loads((directory / 'shutdown-api-reference.json').read_text())
checked = 0
for reference in references['references']:
    path = args.source / reference['file']
    if not path.is_file():
        continue
    text = path.read_text()
    if 'definition' in reference:
        if extract(text, reference['name']) != reference['definition']:
            raise ValueError(f"changed primary shutdown body: {reference['name']}")
    elif reference['declaration'] not in text:
        raise ValueError(f"changed primary shutdown declaration/export: {reference['name']}")
    checked += 1
print(f'Verified primary shutdown contract: {checked} reference entries', flush=True)

command = [sys.executable, '-B', str(directory / 'test-recovery-action.py'),
           str(args.source), '--workdir', str(args.workdir / 'normal-control')]
if args.sanitize:
    command.append('--sanitize')
subprocess.run(command, check=True, capture_output=True)
template = (args.workdir / 'normal-control/recovery-action.c').read_text()
template = template.replace(extract(template, 'main'), '')
template = template.replace('struct mhi_controller { struct device *cntrl_dev;',
    'struct mhi_controller { struct device *cntrl_dev; void *mhi_ctxt, *sfr, *fbc_image, *rddm_image;')
source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
fixture = (directory / 'shutdown-action.c').read_text().replace('/* ACTUAL_SHUTDOWN */',
    extract(source, 'mhi_pci_recovery_shutdown_retired') + '\n' + extract(source, 'mhi_pci_recovery_shutdown'))
generated = args.workdir / 'shutdown-action.c'
generated.write_text(template + fixture)
binary = args.workdir / 'shutdown-action'
command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
    '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
    '-o', str(binary), str(generated)]
if args.sanitize:
    command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
subprocess.run(command, check=True)
cases = ['success', 'duplicate', 'initial-failed', 'new-starting', 'new-failed',
         'close-fails', 'quiesce-fails', 'controller-refuses', 'cycle-fails',
         'dma-fence-fails', 'missing-callback', 'missing-attempt', 'abort-fails',
         'owner-refuses', 'parent', 'inactive-endpoint', 'domain-change',
         'running', 'suspend', 'atomic-context', 'irqs-disabled', 'self-worker',
         'no-runtime', 'consumed', 'handoff', 'handoff-master', 'handoff-all-ones',
         'handoff-config-error', 'handoff-fresh-fails', 'handoff-missing-witness',
         'handoff-live-context', 'handoff-stale-source']
if args.case:
    cases = [args.case]
env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
           UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
for case in cases:
    run = subprocess.run([str(binary), 'shutdown-' + case], env=env,
                         text=True, capture_output=True, timeout=10)
    if run.returncode:
        raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
print(f'PASS: {len(cases)} actual-C terminal shutdown ownership cases')
