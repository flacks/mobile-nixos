#!/usr/bin/env python3
"""Run reset/dump frontend guards without invoking unowned hardware effects."""
import argparse
import os
from pathlib import Path
import re
import runpy
import shlex
import subprocess


def body(path):
    return re.sub(r'^#include [^\n]+\n','',path.read_text(),flags=re.M)


def main():
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path)
    parser.add_argument('--workdir',type=Path,required=True);parser.add_argument('--sanitize',action='store_true')
    args=parser.parse_args();directory=Path(__file__).resolve().parent
    extract=runpy.run_path(str(directory/'test-channels.py'))['function']
    fixture=(directory/'admin-guards.c').read_text()
    for marker,path in [('POLICY_HEADER','include/linux/mhi-recovery.h'),('RUNTIME_HEADER','drivers/bus/mhi/host/recovery-internal.h')]:
        fixture=fixture.replace(f'/* ACTUAL_{marker} */',body(args.source/path))
    root=args.source/'drivers/bus/mhi/host';runtime=(root/'recovery-runtime.c').read_text()
    fixture=fixture.replace('/* ACTUAL_REQUEST */','\n'.join(extract(runtime,n) for n in
        ['mhi_recovery_context_generation','mhi_recovery_request_generation','mhi_recovery_request']))
    functions=[]
    for file,names in [('main.c',['mhi_soc_reset']),('pci_generic.c',['mhi_pci_generic_edl_trigger']),
                       ('init.c',['soc_reset_store','trigger_edl_store']),('pm.c',['mhi_force_rddm_mode'])]:
        functions.extend(extract((root/file).read_text(),n) for n in names)
    fixture=fixture.replace('/* ACTUAL_GUARDS */','\n'.join(functions))
    fixture=fixture.replace('/* ACTUAL_OPERATION */','\n'.join(extract(runtime,n) for n in ['mhi_recovery_operation_get','mhi_recovery_operation_put']))
    args.workdir.mkdir(parents=True,exist_ok=True);generated=args.workdir/'admin-guards.c';generated.write_text(fixture)
    binary=args.workdir/'admin-guards';command=shlex.split(os.environ.get('HOST_CC','cc'))+[
        '-std=gnu11','-g','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-o',str(binary),str(generated)]
    if args.sanitize:command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer','-fno-pie','-no-pie']
    subprocess.run(command,check=True)
    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases=['soc','edl','edl-frontend','edl-frontend-custom','rddm','rddm-no-device','soc-owner-request',
           'legacy-soc','legacy-edl','legacy-edl-frontend','legacy-rddm','held-edl','legacy-zero-edl']
    for case in cases:
        run=subprocess.run([str(binary),case],env=env,capture_output=True,text=True,timeout=10)
        if run.returncode:raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C admin/reset ownership cases')


if __name__=='__main__':main()
