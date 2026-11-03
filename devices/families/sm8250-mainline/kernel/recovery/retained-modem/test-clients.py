#!/usr/bin/env python3
"""Execute public MHI client entries against the generation/reader boundary."""
import argparse
import os
from pathlib import Path
import subprocess
import shlex
import runpy


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--case', nargs=2)
    args = parser.parse_args()
    function = runpy.run_path(str(Path(__file__).with_name('test-channels.py')))['function']
    source = args.source / 'drivers/bus/mhi/host'
    functions = []
    for name, file in [('mhi_unprepare_from_transfer', 'main.c'),
                       ('mhi_prepare_for_transfer', 'main.c'),
                       ('mhi_queue', 'main.c'),
                       ('mhi_get_free_desc_count', 'main.c'),
                       ('mhi_queue_is_full', 'main.c'),
                       ('mhi_device_get_sync', 'pm.c'), ('mhi_device_put', 'pm.c')]:
        functions.append(function((source / file).read_text(), name))
    checked = function((source / 'main.c').read_text(), 'mhi_unprepare_from_transfer_checked')
    functions.insert(0, checked)
    fixture = Path(__file__).with_name('client-generation.c').read_text()
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'clients.c'
    generated.write_text(fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions)))
    binary = args.workdir / 'clients'
    command = shlex.split(os.environ.get('HOST_CC', os.environ.get('CC', 'cc'))) + ['-std=gnu11', '-g', '-Wall', '-Wextra',
               '-Werror', '-o', str(binary), str(generated)]
    if args.sanitize:
        command[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = [args.case] if args.case else [(action, state)
        for action in ['close', 'prepare', 'get', 'put', 'queue', 'descriptors', 'full']
        for state in ['legacy', 'stale', 'blocked', 'live']]
    for case in cases:
        subprocess.run([str(binary), *case], env=env, check=True, timeout=10)
    print(f'PASS: {len(cases)} actual-C public client generation cases')


if __name__ == '__main__':
    main()
