#!/usr/bin/env python3
"""Run production streaming/channel guards with typed, unchanged-body peers."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess


OWNERS = [('main.c', 'mhi_gen_tre'), ('main.c', 'parse_xfer_event'),
          ('main.c', 'parse_rsc_event'), ('main.c', 'mhi_reset_chan'),
          ('init.c', 'mhi_init_chan_ctxt'), ('init.c', 'mhi_deinit_chan_ctxt')]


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
    refs = json.loads((directory / 'dma-body-references.json').read_text())
    fixture = (directory / 'dma-admission.c').read_text()
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', args.source / 'drivers/bus/mhi/host/recovery-internal.h')]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(path))
    sources = {name: (args.source / 'drivers/bus/mhi/host' / name).read_text()
               for name in ['main.c', 'init.c', 'recovery-runtime.c']}
    operations = '\n'.join(extract(sources['recovery-runtime.c'], n) for n in
                           ['mhi_recovery_operation_get', 'mhi_recovery_operation_put'])
    fixture = fixture.replace('/* ACTUAL_OPERATIONS */', operations)
    functions = []
    for file, name in OWNERS:
        owned = extract(sources[file], '__' + name)
        unchanged = owned[owned.index('{'):]
        if hashlib.sha256(unchanged.encode()).hexdigest() != refs['bodies'][name]:
            raise ValueError(f'guarded body changed; review its real behavior: {name}')
        # Import the real owned-function declaration rather than inventing an ABI.
        declaration = owned[:owned.index('{')]
        peer = declaration + '{ operation_effect(mhi_cntrl);'
        if name not in ['mhi_reset_chan', 'mhi_deinit_chan_ctxt']:
            peer += ' return body_error ? -EIO : 0;'
        peer += ' }'
        functions += [peer, extract(sources[file], name)]
    functions.append(extract(sources['main.c'], 'mhi_process_data_event_ring'))
    fixture = fixture.replace('/* ACTUAL_OWNERS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'dma-admission.c'
    generated.write_text(fixture)
    binary = args.workdir / 'dma-admission'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    cases = [(name, state) for _, name in OWNERS for state in
             ['live', 'blocked', 'detached', 'detach-inside', 'legacy']]
    cases += [(name, 'error') for _, name in OWNERS
              if name not in ['mhi_reset_chan', 'mhi_deinit_chan_ctxt']]
    cases += [('ring-' + kind, state) for kind in ['xfer', 'rsc']
              for state in ['live', 'detached', 'error']]
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    for case in cases:
        run = subprocess.run([str(binary), *case], env=env, capture_output=True,
                             text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C streaming/channel admission and completion cases')


if __name__ == '__main__':
    main()
