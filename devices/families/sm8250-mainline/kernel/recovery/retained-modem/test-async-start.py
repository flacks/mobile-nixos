#!/usr/bin/env python3
"""Run actual async power-up with a typed once-per-generation claim."""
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
    parser=argparse.ArgumentParser()
    parser.add_argument('source',type=Path)
    parser.add_argument('--workdir',type=Path,required=True)
    parser.add_argument('--sanitize',action='store_true')
    args=parser.parse_args()
    directory=Path(__file__).resolve().parent
    extract=runpy.run_path(str(directory/'test-channels.py'))['function']
    constants=runpy.run_path(str(directory/'test-mhi-constants.py'))['constants']
    fixture=(directory/'async-start.c').read_text()
    fixture=fixture.replace('/* ACTUAL_CONSTANTS */',constants(args.source))
    public=(args.source/'include/linux/mhi.h').read_text()
    state=re.search(r'enum mhi_state \{.*?\n\};',public,re.S)
    if not state:raise ValueError('missing production state enum')
    fixture=fixture.replace('/* ACTUAL_STATE */',state.group())
    internal=(args.source/'drivers/bus/mhi/host/internal.h').read_text()
    transitions=re.search(r'enum dev_st_transition \{.*?\n\};',internal,re.S)
    queue_api=re.search(r'^int mhi_queue_state_transition\([^;]+;',internal,re.M)
    if not transitions or not queue_api:raise ValueError('missing production transition declarations')
    fixture=fixture.replace('/* ACTUAL_QUEUE_API */',transitions.group()+'\n'+queue_api.group())
    for marker,path in [('POLICY_HEADER','include/linux/mhi-recovery.h'),
                        ('RUNTIME_HEADER','drivers/bus/mhi/host/recovery-internal.h')]:
        fixture=fixture.replace(f'/* ACTUAL_{marker} */',body(args.source/path))
    runtime=(args.source/'drivers/bus/mhi/host/recovery-runtime.c').read_text()
    fixture=fixture.replace('/* ACTUAL_RUNTIME */','\n'.join(extract(runtime,name) for name in
        ['mhi_recovery_context_generation','mhi_recovery_request_generation','mhi_recovery_power_up_begin']))
    fixture=fixture.replace('/* ACTUAL_ASYNC */',extract((args.source/'drivers/bus/mhi/host/pm.c').read_text(),'mhi_async_power_up'))
    fixture=fixture.replace('/* ACTUAL_OPERATION */','\n'.join(extract(runtime,n) for n in ['mhi_recovery_operation_get','mhi_recovery_operation_put']))
    args.workdir.mkdir(parents=True,exist_ok=True)
    generated=args.workdir/'async-start.c';generated.write_text(fixture)
    binary=args.workdir/'async-start'
    command=shlex.split(os.environ.get('HOST_CC','cc'))+[
        '-std=gnu11','-g','-Wall','-Wextra','-Werror','-o',str(binary),str(generated)]
    if args.sanitize:command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer','-fno-pie','-no-pie']
    subprocess.run(command,check=True)
    env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    cases=['boot','next-generation','duplicate','stale-claim','blocked','wrong-phase',
           'no-context','old-bhi','irqs-on','missing-retirement','bad-ee','bad-state',
           'sys-error','irq-fails','queue-fails','repeat-failed','late-notification',
           'sbl','diagnostic','legacy','legacy-sys-error','legacy-queue-fails']
    for case in cases:
        run=subprocess.run([str(binary),case],env=env,capture_output=True,text=True,timeout=10)
        if run.returncode:raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    print(f'PASS: {len(cases)} actual-C async startup ownership cases')


if __name__=='__main__':main()
