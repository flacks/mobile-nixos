#!/usr/bin/env python3
"""Reject unsafe compiled changes to the actual borrowed-lock shutdown path."""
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
 ('unlock-borrowed-root', 'owner-frame', 'shutdown-restart', 'mhi_pci_recovery_frame_get_mode',
  'device_lock_assert(&f->root->dev);', 'device_lock_assert(&f->root->dev); f->root_locked = true;'),
 ('borrow-wrong-parent', 'owner-frame', 'shutdown-parent', 'mhi_pci_recovery_frame_get_mode',
  'if (c->cntrl_dev->parent != &f->root->dev)', 'if (false)'),
 ('borrow-in-running-system', 'owner-frame', 'shutdown-running', 'mhi_pci_recovery_frame_get_mode',
  'if (shutdown && system_state != SYSTEM_RESTART &&', 'if (false && shutdown && system_state != SYSTEM_RESTART &&'),
 ('retire-during-terminal-stop', 'shutdown-action', 'success', 'mhi_pci_recovery_run_mode',
  'if (!ret && !shutdown)', 'if (!ret)'),
 ('close-before-fence', 'shutdown-action', 'success', 'mhi_pci_recovery_shutdown',
  'ret = mhi_pci_recovery_run_mode(p, generation, true);',
  'mhi_pci_recovery_close(p); ret = mhi_pci_recovery_run_mode(p, generation, true);'),
 ('terminal-stop-in-running-system', 'shutdown-action', 'running', 'mhi_pci_recovery_shutdown',
  'if (system_state != SYSTEM_RESTART && system_state != SYSTEM_POWER_OFF &&',
  'if (false && system_state != SYSTEM_RESTART && system_state != SYSTEM_POWER_OFF &&'),
 ('ignore-handoff-master', 'shutdown-action', 'handoff-master', 'mhi_pci_recovery_shutdown',
  'if (ret || command == (u16)~0 || (command & PCI_COMMAND_MASTER))',
  'if (ret || command == (u16)~0)'),
 ('handoff-without-drained-callbacks', 'shutdown-action', 'handoff-missing-witness', 'mhi_pci_recovery_shutdown_retired',
  'w->pbl_fresh && w->contexts_cleared && w->callbacks_drained &&',
  'w->pbl_fresh && w->contexts_cleared &&'),
 ('skip-permanent-cpu-close', 'shutdown-action', 'success', 'mhi_pci_recovery_shutdown',
  'close_ret = mhi_pci_recovery_close(p);', 'close_ret = 0;'),
 ('hide-physical-stop-error', 'shutdown-action', 'cycle-fails', 'mhi_pci_recovery_shutdown',
  'return ret ? ret : close_ret;', 'return close_ret;'),
 ('drop-terminal-handoff-pm-owner', 'shutdown-action', 'handoff', 'mhi_pci_recovery_shutdown',
  'mhi_pci_recovery_frame_put(&frame, true);', 'mhi_pci_recovery_frame_put(&frame, false);'),
]
args.workdir.mkdir(parents=True, exist_ok=False)
results = []
for name, suite, case, function, old, new in variants:
    root = args.workdir / name
    source = root / 'source'
    shutil.copytree(args.source, source)
    path = source / 'drivers/bus/mhi/host/pci_generic.c'
    text = path.read_text()
    target = extract(text, function)
    if target.count(old) != 1:
        raise ValueError(f'{name}: mutation anchor changed')
    path.write_text(text.replace(target, target.replace(old, new), 1))
    command = [sys.executable, '-B', str(directory / ('test-' + suite + '.py')),
               str(source), '--workdir', str(root / 'test'), '--case', case]
    if args.sanitize:
        command.append('--sanitize')
    run = subprocess.run(command, text=True, capture_output=True)
    (root / 'output.log').write_text(run.stdout + run.stderr)
    compiled = (root / 'test' / suite).is_file()
    rejected = compiled and run.returncode != 0 and 'failed:' in run.stdout + run.stderr
    result = dict(mutation=name, command=command, compiled=compiled, exit=run.returncode,
                  behavioral_rejection=rejected, log=str(root / 'output.log'))
    results.append(result)
    print(name, 'compiled=', compiled, 'rejected=', rejected, flush=True)
(args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
assert all(result['behavioral_rejection'] for result in results)
print('PASS:', len(results), 'compiled shutdown mutation rejections')
