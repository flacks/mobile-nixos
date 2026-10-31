#!/usr/bin/env python3
"""Execute ordinary startup and Mission receipts with actual owner/policy code."""
import argparse
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess
import sys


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
    subprocess.run([sys.executable, str(directory / 'test-owner-frame.py'),
                    str(args.source), '--workdir', str(args.workdir / 'frame-control'),
                    '--case', 'success'], check=True, capture_output=True)
    template = (args.workdir / 'frame-control/owner-frame.c').read_text()
    template = template.replace(extract(template, 'main'), '')
    # The startup fixture supplies its instrumented actual launch below.
    template = template.replace(extract(template, 'mhi_pci_recovery_frame_launch'), '')
    template = template.replace('struct work_struct st_worker;',
                                'struct work_struct st_worker; void *mhi_ctxt, *fbc_image, *rddm_image; '
                                'int ee; uint32_t pm_state; bool mission_mode_done;')
    template = template.replace('bool recovery_attempted;',
                                'bool recovery_attempted; u64 recovery_start_generation; '
                                'int recovery_start_result; bool recovery_start_attempted; '
                                'unsigned long status; int retained_mmio_lock;')
    template = 'static void ownerrefs_live(void);\n' + template
    for name in ['put_device', 'pm_runtime_enable', 'pm_runtime_put_noidle']:
        actual = extract(template, name)
        # The shared peers permit reference release after launch. Retain this
        # fixture's stronger check that device locks are either all held or gone.
        checked = actual.replace('all_locked();', '')
        checked = checked.replace('{', '{ ownerrefs_live();', 1)
        template = template.replace(actual, checked)
    template = template.replace('struct work_struct { int unused; };',
                                'struct work_struct { int unused; }; struct timer_list { int unused; };')
    template = template.replace('int retained_mmio_lock;',
                                'int retained_mmio_lock; struct timer_list health_check_timer;')
    template += '\n#define U64_MAX UINT64_MAX\n#define EXPORT_SYMBOL_GPL(name)\n' + body(args.source / 'drivers/bus/mhi/host/recovery.c')
    fixture = (directory / 'normal-start.c').read_text()
    constants = runpy.run_path(str(directory / 'test-mhi-constants.py'))['constants']
    fixture = fixture.replace('/* ACTUAL_MHI_CONSTANTS */', constants(args.source))
    files = {name: (args.source / 'drivers/bus/mhi/host' / name).read_text()
             for name in ['pci_generic.c', 'recovery-runtime.c']}
    for marker, file, name in [
        ('OPEN_NEXT', 'recovery-runtime.c', 'mhi_recovery_open_next'),
        ('REQUEST', 'recovery-runtime.c', 'mhi_recovery_request_generation'),
        ('CLAIM', 'recovery-runtime.c', 'mhi_recovery_power_up_begin'),
        ('MISSION', 'recovery-runtime.c', 'mhi_recovery_mission_ready'),
        ('LAUNCH', 'pci_generic.c', 'mhi_pci_recovery_frame_launch'),
        ('START', 'pci_generic.c', 'mhi_pci_recovery_start'),
    ]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', extract(files[file], name))
    fixture=fixture.replace('/* ACTUAL_OPERATION */','\n'.join(extract(files['recovery-runtime.c'],n) for n in ['mhi_recovery_operation_get','mhi_recovery_operation_put']))
    startup_helpers = '\n'.join(extract(files['pci_generic.c'], n) for n in ['mhi_pci_recovery_current_start', 'mhi_pci_recovery_record_start_failure'])
    fixture = fixture.replace('/* ACTUAL_START_FAILURE */', startup_helpers)
    generated = args.workdir / 'normal-start.c'
    generated.write_text(template + fixture)
    binary = args.workdir / 'normal-start'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['success', 'disabled', 'stale-generation', 'self-worker', 'owner-refuses',
             'atomic-context', 'lock-endpoint', 'unavailable', 'wrong-phase',
             'missing-handback', 'missing-join', 'missing-retirement', 'old-context',
             'old-bhi', 'irqs-on', 'not-owned', 'not-blocked', 'old-allocations',
             'prior-pm-disable', 'master-already-on', 'config-read-fails',
             'config-all-ones', 'pbl-refuses', 'prepare-fails',
             'master-grant-ignored', 'master-readback-fails', 'master-readback-ones',
             'async-fails', 'early-failure', 'early-ready', 'repeat-completed',
             'repeat-failed', 'ready-boot', 'ready-stale', 'ready-blocked',
             'ready-no-mission', 'ready-bad-ee', 'ready-bad-pm', 'ready-por', 'ready-m2', 'ready-no-startup', 'ready-repeat']
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, text=True,
                             capture_output=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C ordinary startup/Mission cases')


if __name__ == '__main__':
    main()
