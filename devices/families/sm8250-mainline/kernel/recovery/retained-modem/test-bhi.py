#!/usr/bin/env python3
"""Execute generation-owned firmware transfer/retirement with MMIO/DMA peers.

The peers inject register outcomes and count ownership; they do not prove a
physical modem fence. Both the transfer and worker bodies come from the kernel.
"""
import argparse
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess


def body(path):
    return re.sub(r'^#include [^\n]+\n', '', path.read_text(), flags=re.M)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--case')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    function = runpy.run_path(str(directory / 'test-channels.py'))['function']
    functions = []
    for file, names in [
        ('recovery-runtime.c', ['mhi_recovery_operation_get', 'mhi_recovery_operation_put', 'mhi_recovery_blocked',
                                'mhi_recovery_context_generation',
                                'mhi_recovery_request_generation',
                                'mhi_recovery_mark_retired',
                                'mhi_recovery_open_next']),
        ('boot.c', ['mhi_recovery_bhi_check', 'mhi_recovery_bhi_publish',
                    'mhi_fw_load_bhi', 'mhi_free_bhi_buffer',
                    'mhi_recovery_release_bhi', 'mhi_alloc_bhi_buffer',
                    'mhi_recovery_load_bhi', 'mhi_load_image_bhi',
                    'mhi_fw_load_type_get', 'mhi_fw_load_handler']),
        ('init.c', ['mhi_recovery_orphaned_contexts', '__mhi_unprepare_after_power_down',
                    'mhi_recovery_retire_contexts']),
    ]:
        text = (args.source / 'drivers/bus/mhi/host' / file).read_text()
        functions.extend(function(text, name) for name in names)
    fixture = (directory / 'firmware-lifetime.c').read_text()
    for marker, name in [
        ('POLICY_HEADER', 'include/linux/mhi-recovery.h'),
        ('RUNTIME_HEADER', 'drivers/bus/mhi/host/recovery-internal.h'),
        ('POLICY', 'drivers/bus/mhi/host/recovery.c'),
    ]:
        fixture = fixture.replace(f'/* ACTUAL_{marker} */', body(args.source / name))
    fixture = fixture.replace('/* ACTUAL_OPERATION */', '')
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'bhi.c'
    generated.write_text(fixture)
    binary = args.workdir / 'bhi'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = [args.case] if args.case else [
        'legacy-success', 'legacy-timeout', 'legacy-read-error',
        'success-retained', 'timeout-retained', 'read-error-retained',
        'partial-address', 'ignored-status-clear', 'ignored-size', 'status-error',
        'status-reserved', 'pm-error', 'blocked-before-load',
        'blocked-during-allocation', 'detached-during-allocation', 'allocator-detached', 'retire-detached', 'context-detached', 'zero-size', 'size-limit', 'bad-profile',
        'duplicate-success', 'duplicate-failed', 'stale-owner',
        'unowned-transfer', 'retire-before-fence', 'retire-dma-only',
        'retire-inflight', 'retire-stale', 'retire-complete',
        'retire-duplicate', 'repeated-generations', 'worker-error',
        'worker-duplicate', 'worker-edl', 'allocator-failure',
        'context-complete', 'context-release-refused', 'context-wrong-domain',
        'retirement-receipt-with-pinned-bhi',
    ]
    for case in cases:
        result = subprocess.run([str(binary), case], env=env, timeout=10,
                                text=True, capture_output=True)
        if result.returncode:
            raise SystemExit(f'{case}: exit {result.returncode}\n'
                             f'{result.stdout}{result.stderr}')
    print(f'PASS: {len(cases)} actual-C BHI transfer/worker/retirement cases')


if __name__ == '__main__':
    main()
