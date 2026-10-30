#!/usr/bin/env python3
"""Compose private construction with actual PM, resource, runtime and owner code.

Controller-core registration and PCI/pin/allocator calls remain typed leaves;
this is constructor ordering/ownership evidence, not a physical startup proof.
"""
import argparse
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--case')
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    root = args.source / 'drivers/bus/mhi/host'
    source = (root / 'pci_generic.c').read_text()
    prefix = (directory / 'owner-frame.c').read_text().split('/* ACTUAL_FRAME */')[0]
    prefix = '#define __iomem\n#include <limits.h>\nstruct mhi_sahara_fw_table { int unused; };\n' + prefix
    prefix = prefix.replace('struct srcu_struct { int unused; };', 'struct srcu_struct { bool initialized; int readers; };')
    prefix = prefix.replace('struct device_driver { const char *name; };', 'struct module; struct device_driver { const char *name; struct module *owner; };')
    prefix = prefix.replace('static int mhi_embedded_sdx55_info;', '/* PRIVATE_BOARD_PROFILE */')
    prefix = prefix.replace('struct mhi_pci_device {', '/* PRIVATE_TYPES */\nstruct mhi_pci_device {')
    prefix = prefix.replace('void *info, *pci_state;',
        'const struct mhi_pci_dev_info *info; struct pci_saved_state *pci_state;')
    prefix = prefix.replace('bool retained_owned, recovery_private;',
        'bool retained_owned, recovery_private, reset_on_remove;\n'
        'struct mhi_pci_resources recovery_resources; struct mhi_recovery_runtime recovery_runtime;\n'
        'int retained_mmio_lock; struct work_struct recovery_work, poll_work; struct timer_list health_check_timer;')
    prefix = prefix.replace('unsigned rddm_size; size_t seg_len; struct work_struct st_worker;',
        'unsigned rddm_size; size_t seg_len; struct work_struct st_worker;\n'
        'void *regs, *bhi, *bhie, *mhi_ctxt, *sfr, *fbc_image, *rddm_image; int *irq; unsigned nr_irqs;\n'
        'unsigned long reg_len; dma_addr_t iova_start, iova_stop; const char *fw_image, *edl_image;\n'
        'const struct mhi_sahara_fw_table *sahara_fw; bool resume_wake_vote, sfr_support;\n'
        'void *read_reg, *write_reg, *status_cb, *runtime_get, *runtime_put, *edl_trigger, *wake_get, *wake_put, *wake_toggle;\n'
        'unsigned mru; const char *name;')
    prefix = prefix.replace('struct mhi_controller;','typedef uint64_t dma_addr_t; struct mhi_controller; struct mhi_sahara_fw_table;')
    prefix = prefix.replace('static void spin_enter(void *lock) { REQUIRE(!spin_owner); spin_owner = lock; }\n'
        'static void spin_leave(void *lock) { REQUIRE(spin_owner == lock); spin_owner = NULL; }',
        'static void *spin_stack[4]; static unsigned spin_depth;\n'
        'static void spin_enter(void *lock) { REQUIRE(spin_depth < 4); spin_stack[spin_depth++] = lock; spin_owner = lock; }\n'
        'static void spin_leave(void *lock) { REQUIRE(spin_depth && spin_owner == lock); spin_owner = --spin_depth ? spin_stack[spin_depth - 1] : NULL; }')
    public = (args.source / 'include/linux/mhi.h').read_text()
    declarations = []
    for kind, name in [('enum', 'mhi_db_brst_mode'), ('enum', 'mhi_er_data_type'),
                       ('struct', 'mhi_event_config'), ('struct', 'mhi_controller_config')]:
        match = re.search(r'^' + kind + ' ' + name + r' \{.*?^\};', public, re.M | re.S)
        if not match:
            raise ValueError('missing production type: ' + name)
        declarations.append(match.group())
    for kind, name in [('struct', 'mhi_pci_dev_info'), ('struct', 'mhi_pci_resources'),
                       ('enum', 'mhi_pci_recovery_owner_phase'), ('struct', 'mhi_pci_recovery_owner')]:
        match = re.search(r'^' + kind + ' ' + name + r' \{.*?^\};', source, re.M | re.S)
        if not match:
            raise ValueError('missing production constructor type: ' + name)
        declarations.append(match.group())
    prefix = prefix.replace('/* PRIVATE_TYPES */',
        'typedef uint16_t u16; typedef uint32_t u32; struct timer_list { int unused; };\n'
        'struct pci_saved_state { int unused; };\n' + '\n'.join(declarations))
    prefix = prefix.replace('/* PRIVATE_BOARD_PROFILE */',
        'static struct mhi_event_config events[3];\n'
        'static const struct mhi_controller_config config = { .num_events = 3, .event_cfg = events };\n'
        'static const struct mhi_pci_dev_info mhi_embedded_sdx55_info = { .name = "embedded", .config = &config, .dma_data_width = 32, .embedded_sbl = true, .poll_events = true };\n'
        'static const struct mhi_pci_dev_info mhi_qcom_qdu100_info; static struct mhi_sahara_fw_table qdu100_sahara_fw;')
    for marker, path in [('POLICY_HEADER', args.source / 'include/linux/mhi-recovery.h'),
                         ('RUNTIME_HEADER', root / 'recovery-internal.h')]:
        prefix = prefix.replace('/* ACTUAL_' + marker + ' */', re.sub(r'^#include [^\n]+\n', '', path.read_text(), flags=re.M))
    frame = re.search(r'^struct mhi_pci_recovery_frame \{.*?^\};', source, re.M | re.S)
    functions = []
    for file, names in [('recovery.c', ['mhi_recovery_init']),
                        ('recovery-runtime.c', ['mhi_recovery_runtime_init', 'mhi_recovery_detach', 'mhi_recovery_publish_initial']),
                        ('pci_generic.c', ['mhi_pci_recovery_frame_put', 'mhi_pci_recovery_probe_frame_get',
                          'mhi_pci_resources_release', 'mhi_pci_resources_claim',
                          'mhi_pci_recovery_owner_reserve', 'mhi_pci_recovery_owner_pin',
                          'mhi_pci_recovery_owner_keep', 'mhi_pci_recovery_owner_abort_pin',
                          'mhi_pci_recovery_owner_release', 'mhi_pci_recovery_owner_publish',
                          'mhi_pci_controller_init', 'mhi_pci_recovery_probe'])]:
        functions += [extract((root / file).read_text(), name) for name in names]
    fixture = prefix + (directory / 'private-probe.c').read_text()
    fixture = fixture.replace('/* ACTUAL_FRAME */', frame.group())
    fixture = fixture.replace('/* ACTUAL_FUNCTIONS */', '\n\n'.join(functions))
    args.workdir.mkdir(parents=True, exist_ok=True)
    generated = args.workdir / 'private-probe.c'; generated.write_text(fixture)
    binary = args.workdir / 'private-probe'
    command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
        '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-parameter', '-Wno-sign-compare',
        '-o', str(binary), str(generated)]
    if args.sanitize:
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
    subprocess.run(command, check=True)
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases = ['success', 'duplicate', 'invalid-request', 'foreign-owner', 'wrapper-fails',
             'registration-not-ready', 'reserve-refuses', 'module-refuses',
             'clone-fails', 'enable-fails', 'command-read-fails', 'master-stuck', 'region-fails',
             'map-fails', 'mask-fails', 'vectors-fail', 'array-fails', 'vector-lookup-fails',
             'srcu-users-fails', 'srcu-operations-fails', 'pin-fails', 'pin-invalidated',
             'save-fails', 'store-fails', 'load-fails', 'core-fails',
             'pin-check-fails', 'pin-publish-fails', 'cpu-open-fails', 'publish-invalidated',
             'abort-fails', 'unregister-refuses', 'pre-runtime-orphan', 'rollback-orphan']
    if args.case:
        cases = [args.case]
    for case in cases:
        run = subprocess.run([str(binary), case], env=env, capture_output=True, text=True, timeout=10)
        if run.returncode:
            raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C private constructor/rollback cases')


if __name__ == '__main__':
    main()
