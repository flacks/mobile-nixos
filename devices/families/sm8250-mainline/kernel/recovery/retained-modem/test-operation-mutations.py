#!/usr/bin/env python3
"""Execute compiled unsafe variants of the short-operation detach boundary."""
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
    for suite, filename in [('runtime', 'runtime.c'), ('owner-frame', 'owner-frame.c')]:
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
    mutations = [
        ('omit-operation-join', 'runtime', 'detach-operation', 'mhi_recovery_detach',
         'synchronize_srcu(&r->operations);', '(void)0;'),
        ('join-long-users', 'runtime', 'detach-notification', 'mhi_recovery_detach',
         'synchronize_srcu(&r->operations);', 'synchronize_srcu(&r->users);'),
        ('leave-admission-open', 'runtime', 'detach-operation', 'mhi_recovery_detach',
         'WRITE_ONCE(r->detached, true);', 'WRITE_ONCE(r->detached, false);'),
        ('accept-detached-operation', 'runtime', 'detached-users', 'mhi_recovery_operation_get',
         'detached = r->detached;', 'detached = false;'),
        ('notify-after-token-release', 'runtime', 'detach-notification', 'mhi_recovery_request_generation',
         'if (notify)\n\t\tr->request(mhi_cntrl, generation);\n\tmhi_recovery_operation_put(mhi_cntrl, token);',
         'mhi_recovery_operation_put(mhi_cntrl, token);\n\tif (notify)\n\t\tr->request(mhi_cntrl, generation);'),
        ('leak-notification-token', 'runtime', 'stale-request', 'mhi_recovery_request_generation',
         'mhi_recovery_operation_put(mhi_cntrl, token);', '(void)token;'),
        ('accept-detached-cleanup', 'runtime', 'detached-users', 'mhi_recovery_user_get',
         'if (r->detached || r->initializing)', 'if (r->initializing)'),
        ('reopen-detached-generation', 'runtime', 'detached-next', 'mhi_recovery_open_next',
         'if (r->detached)', 'if (false)'),
        ('start-detached-generation', 'runtime', 'detached-start', 'mhi_recovery_power_up_begin',
         'if (r->detached || r->initializing)', 'if (r->initializing)'),
        ('publish-detached-readiness', 'runtime', 'detached-mission', 'mhi_recovery_mission_ready',
         'if (r->detached)', 'if (false)'),
        ('lose-partial-srcu-owner', 'runtime', 'second-srcu-fails', 'mhi_recovery_runtime_init',
         'cleanup_srcu_struct(&runtime->users);', '(void)0;'),
        ('admit-detached-frame', 'owner-frame', 'detached', 'mhi_pci_recovery_frame_get_mode',
         'if (r->detached)', 'if (false)'),
        ('ignore-late-detach', 'owner-frame', 'late-detach', 'mhi_pci_recovery_frame_get_mode',
         'if (READ_ONCE(r->detached))', 'if (false)'),
    ]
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
            run = subprocess.run([str(binary), case], capture_output=True, text=True,
                                 env=env, timeout=10)
            (out / 'run.log').write_text(run.stdout + run.stderr)
            expected = -6 if suite == 'runtime' else 86
            result.update(exit=run.returncode,
                          detected=run.returncode == expected and 'failed:' in run.stderr)
        results.append(result)
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    failed = [r for r in results if not r.get('detected')]
    if failed:
        raise SystemExit(json.dumps(failed))
    print(f'PASS: {len(results)} compiled unsafe operation-gate mutations rejected behaviorally')


if __name__ == '__main__':
    main()
