#!/usr/bin/env python3
"""Compose real normal probe/private constructor/UAPI/start/reset/restart owners.

Hardware protocol, core registration/allocation/destructor and sysfs remain
explicit peers. This verifies kernel source wiring, not physical service health.
"""
import argparse
import json
import os
from pathlib import Path
import re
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
def peer_function(text, name):
    # Only compact host-peer definitions use this adapter; production bodies
    # retain the shared exact extractor above.
    try:
        return extract(text, name)
    except ValueError:
        match = re.search(r'(?m)^static [^;{}]*?\b' + name + r'\([^;{}]*\)\s*\{', text)
        if not match:
            raise
        depth = 0
        for i in range(text.index('{', match.start()), len(text)):
            depth += (text[i] == '{') - (text[i] == '}')
            if depth == 0:
                return text[match.start():i + 1]
        raise ValueError('unterminated peer: ' + name)

command = [sys.executable, '-B', str(directory / 'test-private-probe.py'), str(args.source),
           '--workdir', str(args.workdir / 'constructor-control'), '--case', 'success']
if args.sanitize:
    command.append('--sanitize')
subprocess.run(command, check=True, capture_output=True)
base = (args.workdir / 'constructor-control/private-probe.c').read_text()
base = base.replace(extract(base, 'main'), '')
base = base.replace('struct device *parent;', 'struct device *parent; struct kobject kobj;')
base = 'struct kernfs_node { int refs; }; struct kobject { struct kernfs_node *sd; };\n' + base
base = base.replace('bool recovery_attempted;', 'bool recovery_attempted; u64 recovery_start_generation; int recovery_start_result; bool recovery_start_attempted; unsigned long status; struct kernfs_node *recovery_status_node;')
base = base.replace('struct mhi_controller { struct device *cntrl_dev;',
                    'struct mhi_controller { struct device *cntrl_dev; void (*reset)(struct mhi_controller *); int ee; uint32_t pm_state; bool mission_mode_done;')
# Construction-only boundary leaves must allow the published original keeper
# in later actions; their exact identity/ref/MMIO checks remain asserted.
for name in ['qcom_pcie_recovery_pin_check', 'pci_read_config_word']:
    old = peer_function(base, name)
    new = old.replace('all_owned();', 'all_locked(); REQUIRE(mhi_pci_recovery_owner.pci == private_owner() && module.refs == 1);')
    base = base.replace(old, new)
for name in ['pci_set_master', 'mhi_prepare_for_power_up']:
    base = base.replace(peer_function(base, name), '')
root = args.source / 'drivers/bus/mhi/host'
pci = (root / 'pci_generic.c').read_text()
runtime = (root / 'recovery-runtime.c').read_text()
policy = (root / 'recovery.c').read_text()
policy = re.sub(r'^#include [^\n]+\n', '', policy, flags=re.M)
policy = policy.replace(extract(policy, 'mhi_recovery_init'), '')
base += '\n#define U64_MAX UINT64_MAX\n#define EXPORT_SYMBOL_GPL(name)\n' + policy + '\n'
base += '\n'.join(extract(runtime, n) for n in ['mhi_recovery_operation_get',
    'mhi_recovery_operation_put', 'mhi_recovery_request_generation',
    'mhi_recovery_open_next', 'mhi_recovery_power_up_begin', 'mhi_recovery_mission_ready']) + '\n'
base += '\n'.join(extract(pci, n) for n in ['mhi_pci_recovery_frame_get_mode',
    'mhi_pci_recovery_frame_get', 'mhi_pci_recovery_frame_launch',
    'mhi_pci_recovery_owner_check']) + '\n'
types = []
for kind,name in [('enum','mhi_pci_recovery_action'),('struct','mhi_pci_recovery_command'),
                  ('struct','mhi_pci_recovery_effect')]:
    types.append(re.search(r'^'+kind+' '+name+r' \{.*?^\};',pci,re.M|re.S).group())
constants = runpy.run_path(str(directory / 'test-mhi-constants.py'))['constants'](args.source)
# Define enums/global peers before shared frame functions refer to system_state.
base = base.replace('static int mhi_pci_recovery_frame_get_mode(',
    'enum { SYSTEM_RUNNING, SYSTEM_RESTART, SYSTEM_HALT, SYSTEM_POWER_OFF };\n'
    'static int system_state = SYSTEM_RUNNING;\nstatic bool retained_bootstrap, retained_transport;\n'
    + 'static int mhi_pci_recovery_frame_get_mode(', 1)
fixture = (directory / 'control-chain.c').read_text()
reset_constants = runpy.run_path(str(directory / 'test-mhi-constants.py'))['endpoint_reset_constants'](args.source)
fixture = fixture.replace('/* ACTUAL_ENDPOINT_RESET_CONSTANTS */', reset_constants)
fixture = fixture.replace('/* ACTUAL_TYPES */', '\n'.join(types))
fixture = fixture.replace('/* ACTUAL_CONSTANTS */', constants)
fixture = fixture.replace('/* ACTUAL_FEATURE */', '\n'.join(
    re.search(r'^static bool '+name+r'[^;]*;',pci,re.M).group()
    for name in ['operational_recovery', 'operational_pmic_reset']))
functions = []
for n in ['mhi_pci_recovery_current_start','mhi_pci_recovery_record_start_failure',
          'mhi_pci_recovery_first_empty','mhi_pci_recovery_first_start',
          'mhi_pci_recovery_start','mhi_pci_recovery_before_effect','mhi_pci_recovery_apply_effect',
          'mhi_pci_recovery_offline_effect','mhi_pci_recovery_retire',
          'mhi_pci_recovery_run_mode','mhi_pci_recovery_run',
          'mhi_pci_recovery_mode','mhi_pci_recovery_user_owner','mhi_pci_recovery_parse',
          'mhi_pci_recovery_observe','mhi_pci_recovery_requested','mhi_pci_recovery_status_changed',
          'mhi_pci_recovery_phase_name','operational_recovery_status_show',
          'operational_recovery_control_store','mhi_pci_probe']:
    functions.append(extract(pci,n))
fixture = fixture.replace('/* ACTUAL_CHAIN */','\n'.join(functions))
# Shared frame code calls these named constants, while actual runtime Mission
# code is parsed earlier. Put constants/peers before all actual runtime bodies.
constant_marker = '#define U64_MAX UINT64_MAX'
base = base.replace(constant_marker,constants+'\n'+constant_marker,1)
fixture = fixture.replace(constants,'',1)
# SRCU primitives are typed initialized-owner leaves, shared by callback and
# startup. Their definitions precede the real operation bodies.
base = base.replace(constant_marker,
    'static int srcu_read_lock(struct srcu_struct *s) { REQUIRE(s->initialized); s->readers++; return 0; }\n'
    'static void srcu_read_unlock(struct srcu_struct *s,int i) { REQUIRE(!i && s->initialized && s->readers > 0); s->readers--; }\n'
    + constant_marker,1)
args.workdir.mkdir(parents=True, exist_ok=True)
generated = args.workdir / 'control-chain.c'; generated.write_text(base + fixture)
binary = args.workdir / 'control-chain'
command = shlex.split(os.environ.get('HOST_CC','cc')) + ['-std=gnu11','-g','-Wall','-Wextra','-Werror',
    '-Wno-unused-function','-Wno-unused-variable','-Wno-unused-parameter','-Wno-sign-compare',
    '-o',str(binary),str(generated)]
if args.sanitize:
    command += ['-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer','-fno-pie','-no-pie']
subprocess.run(command,check=True)
env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1', UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
cases = ['success','failed-first','two-cycles','ambiguous-reset','missing-observer']
if args.case:
    cases = [args.case]
for case in cases:
    run=subprocess.run([str(binary),case],env=env,text=True,capture_output=True,timeout=10)
    if run.returncode:
        raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
print(f'PASS: {len(cases)} actual-C probe/control/start/recovery generation chains')
