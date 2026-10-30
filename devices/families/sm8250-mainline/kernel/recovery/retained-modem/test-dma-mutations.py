#!/usr/bin/env python3
"""Execute compiled unsafe variants of the DMA/MMIO transaction boundaries."""
import argparse
import json
import os
from pathlib import Path
import resource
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
    args.workdir.mkdir(parents=True, exist_ok=False)
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    units = {}
    for suite, filename in [('bhi', 'bhi.c'), ('contexts', 'contexts.c'), ('dma-transactions', 'dma-transactions.c'), ('dma-admission', 'dma-admission.c')]:
        command = [sys.executable, '-B', str(directory / f'test-{suite}.py'),
                   str(args.source), '--workdir', str(args.workdir / suite)]
        if args.sanitize:
            command.append('--sanitize')
        run = subprocess.run(command, capture_output=True, text=True)
        (args.workdir / f'{suite}-baseline.log').write_text(run.stdout + run.stderr)
        if run.returncode:
            raise SystemExit(f'{suite} baseline failed')
        units[suite] = (args.workdir / suite / filename).read_text()
    # Each edit targets one extracted production function, never the peer.
    mutations = [('allocation-without-lease',
  'bhi',
  'success-retained',
  'mhi_alloc_bhi_buffer',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('release-without-lease',
  'bhi',
  'retire-complete',
  'mhi_recovery_release_bhi',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('lost-private-bhi-owner',
  'bhi',
  'detached-during-allocation',
  'mhi_recovery_load_bhi',
  'r->bhi.image = image;',
  'r->bhi.image = NULL;'),
 ('eager-free-after-close',
  'bhi',
  'detached-during-allocation',
  'mhi_recovery_load_bhi',
  'ret = -ESHUTDOWN;\n\t\tgoto out;',
  'mhi_free_bhi_buffer(mhi_cntrl, image);\n\t\tret = -ESHUTDOWN;\n\t\tgoto out;'),
 ('wait-with-allocation-lease',
  'bhi',
  'success-retained',
  'mhi_alloc_bhi_buffer',
  'mhi_recovery_operation_put(mhi_cntrl, token);\n\treturn 0;',
  '(void)token;\n\treturn 0;'),
 ('destruct-without-lease',
  'dma-transactions',
  'detached-destroy',
  '__mhi_unprepare_after_power_down',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('prepare-without-lease',
  'dma-transactions',
  'prepare',
  'mhi_prepare_for_power_up',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('rollback-after-token-release',
  'dma-transactions',
  'read-error',
  'mhi_prepare_for_power_up',
  'error_reg_offset:\n\tmhi_deinit_dev_ctxt(mhi_cntrl);',
  'error_reg_offset:\n'
  '\tmhi_recovery_operation_put(mhi_cntrl, token);\n'
  '\tmhi_deinit_dev_ctxt(mhi_cntrl);'),
 ('leak-preparation-lease',
  'dma-transactions',
  'prepare',
  'mhi_prepare_for_power_up',
  'mhi_recovery_operation_put(mhi_cntrl, token);\n'
  '\tmutex_unlock(&mhi_cntrl->pm_mutex);\n'
  '\n'
  '\treturn 0;',
  'mutex_unlock(&mhi_cntrl->pm_mutex);\n\n\treturn 0;'),
 ('mmio-read-without-lease',
  'dma-transactions',
  'detached-read',
  'mhi_pci_read_reg',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('mmio-write-without-lease',
  'dma-transactions',
  'detached-write',
  'mhi_pci_write_reg',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('domain-lookup-after-close',
  'contexts',
  'detached',
  'mhi_recovery_retire_contexts',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('submit-after-close',
  'dma-admission',
  ['mhi_gen_tre', 'detached'],
  'mhi_gen_tre',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('complete-after-close',
  'dma-admission',
  ['parse_xfer_event', 'detached'],
  'parse_xfer_event',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('reset-buffers-after-close',
  'dma-admission',
  ['mhi_reset_chan', 'detached'],
  'mhi_reset_chan',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('free-channel-after-close',
  'dma-admission',
  ['mhi_deinit_chan_ctxt', 'detached'],
  'mhi_deinit_chan_ctxt',
  'token = mhi_recovery_operation_get(mhi_cntrl);',
  'token = 0;'),
 ('consume-refused-completion',
  'dma-admission',
  ['ring-xfer', 'detached'],
  'mhi_process_data_event_ring',
  'ret = parse_xfer_event(mhi_cntrl, local_rp, mhi_chan);\n\t\t\t\tif (ret)\n\t\t\t\t\treturn ret;',
  'ret = parse_xfer_event(mhi_cntrl, local_rp, mhi_chan);\n\t\t\t\t(void)ret;')]
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    results = []
    for name, suite, case, function, old, new in mutations:
        unit = units[suite]
        actual = extract(unit, function)
        if actual.count(old) != 1 or unit.count(actual) != 1:
            raise ValueError(f'{name}: ambiguous production edit')
        mutated = unit.replace(actual, actual.replace(old, new), 1)
        out = args.workdir / name
        out.mkdir()
        source = out / 'case.c'
        source.write_text(mutated)
        binary = out / 'case'
        command = shlex.split(os.environ.get('HOST_CC', 'cc'))
        command += ['-std=gnu11', '-g', '-pthread', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', '-Wno-unused-function', '-o', str(binary), str(source)]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                        '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
        compile_run = subprocess.run(command, capture_output=True, text=True)
        (out / 'compile.log').write_text(compile_run.stdout + compile_run.stderr)
        result = dict(mutation=name, case=case, compile_exit=compile_run.returncode)
        if not compile_run.returncode:
            env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
                       UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
            case_args = case if isinstance(case, list) else [case]
            run = subprocess.run([str(binary), *case_args], capture_output=True, text=True,
                                 env=env, timeout=10)
            (out / 'run.log').write_text(run.stdout + run.stderr)
            expected = 86
            result.update(exit=run.returncode,
                          detected=run.returncode == expected and 'failed:' in run.stderr)
        results.append(result)
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    failed = [r for r in results if not r.get('detected')]
    if failed:
        raise SystemExit(json.dumps(failed))
    print(f'PASS: {len(results)} compiled unsafe DMA/MMIO transaction mutations rejected behaviorally')


if __name__ == '__main__':
    main()
