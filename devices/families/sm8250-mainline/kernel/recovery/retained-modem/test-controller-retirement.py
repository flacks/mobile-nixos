#!/usr/bin/env python3
"""Compose PCI retirement with actual BHI/context owners and QCOM/join peers."""
import argparse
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
    # Reuse the composed actual BHI/core owner fixture, replacing only its main.
    subprocess.run([sys.executable, str(directory / 'test-bhi.py'), str(args.source),
                    '--workdir', str(args.workdir / 'bhi-control'),
                    '--case', 'success-retained'], check=True, capture_output=True)
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    template = (args.workdir / 'bhi-control/bhi.c').read_text()
    actual = extract((args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text(),
                     'mhi_pci_recovery_retire')
    template = template.replace(extract(template, 'main'), '')
    fixture = (directory / 'controller-retirement.c').read_text()
    # Compile peers and the consumer against the production declarations.
    # A convenient but inaccurate peer signature must never hide an API error.
    header = (args.source / 'include/linux/pci-qcom-retained.h').read_text()
    header = re.sub(r'^#include [^\n]+\n', '', header, flags=re.M)
    template += '\n#define IS_REACHABLE(option) 1\n' + header + '\n'
    template += fixture.replace('/* ACTUAL_CONTROLLER_RETIRE */', actual)
    generated = args.workdir / 'controller-retirement.c'
    generated.write_text(template)
    binary = args.workdir / 'controller-retirement'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['owner-disabled', 'owner-wrong-phase', 'owner-stale-generation',
             'owner-not-owned', 'owner-precheck-fails', 'owner-drain-fails',
             'owner-missing-join-receipt', 'owner-postcheck-fails',
             'owner-bhi-inflight', 'owner-context-release-refused',
             'owner-handoff-fails', 'owner-success',
             'owner-duplicate', 'owner-late-old-request', 'owner-ambiguous-bhi']
    for case in cases:
        result = subprocess.run([str(binary), case], env=env, timeout=10,
                                text=True, capture_output=True)
        if result.returncode:
            raise SystemExit(f'{case}: exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(f'PASS: {len(cases)} actual-C controller/BHI/context retirement cases')


if __name__ == '__main__':
    main()
