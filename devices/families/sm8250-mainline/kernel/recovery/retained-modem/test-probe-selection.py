#!/usr/bin/env python3
"""Actual normal probe dispatch: exact inert private owner or existing legacy."""
import argparse
import os
from pathlib import Path
import runpy
import shlex
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('--workdir', type=Path, required=True)
parser.add_argument('--sanitize', action='store_true')
parser.add_argument('--compatibility-tests', type=Path)
parser.add_argument('--case')
args = parser.parse_args()
directory = Path(__file__).resolve().parent
extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
source = (args.source / 'drivers/bus/mhi/host/pci_generic.c').read_text()
old_root = args.compatibility_tests or Path(os.environ.get('MHI_COMPAT_TESTS', directory.parents[1] / 'diagnostics/retained-controller'))
old = old_root / 'cold-probe.c'
fixture = old.read_text()
fixture = fixture[:fixture.index('\nint main(')]
fixture = fixture.replace('static void *devm_kzalloc(struct device *d,size_t n,int g){',
    'static unsigned normal_allocations;\nstatic void *devm_kzalloc(struct device *d,size_t n,int g){normal_allocations++;')
fixture = fixture.replace(extract(fixture, 'mhi_pci_recovery_probe'), 'static unsigned selected;\nstatic int mhi_pci_recovery_probe(struct pci_dev *dev,const struct mhi_pci_dev_info *info,\n void (*request)(struct mhi_controller *,u64))\n{ assert(dev==&ep&&info==&mhi_embedded_sdx55_info&&request==mhi_pci_recovery_requested);\n  selected++;return is("defer")?-517:is("constructor-error")?-EIO:0; }')
functions = '\n'.join(extract(source, n) for n in ['mhi_pci_recovery_mode',
    'mhi_pci_claim', 'mhi_pci_get_irqs', 'mhi_pci_controller_init',
    'mhi_pci_probe_hold_put', 'mhi_pci_probe_hold', 'mhi_pci_probe', 'mhi_pci_remove'])
fixture = fixture.replace('/* PROBE CODE */', functions)
fixture += '\nint main(int argc,char **argv)\n{\n struct pci_device_id id={.driver_data=(uintptr_t)&mhi_embedded_sdx55_info};\n assert(argc==2);tc=argv[1];retained_diagnostic=retained_probe_hold=false;\n operational_recovery=!is("disabled");\n if(is("mixed-diagnostic"))retained_diagnostic=true;\n if(is("mixed-hold"))retained_probe_hold=true;\n if(is("mixed-bootstrap"))retained_bootstrap=true;\n if(is("mixed-transport"))retained_transport=true;\n if(is("generic"))id.driver_data=(uintptr_t)&mhi_qcom_qdu100_info;\n if(is("vendor"))ep.vendor=0;\n if(is("device"))ep.device=0;\n if(is("subsystem"))ep.subsystem_device=0;\n if(is("subsystem-vendor"))ep.subsystem_vendor=0;\n if(is("vf"))ep.is_virtfn=true;\n if(is("consumed"))retained_diagnostic_consumed=true;\n int ret=mhi_pci_probe(&ep,&id);\n if(is("disabled"))assert(!ret&&!selected&&normal_allocations==1&&prepares==1&&starts==1&&master_writes==1);\n else{\n  bool delegated=is("success")||is("defer")||is("constructor-error");\n  assert(selected==(unsigned)delegated&&!normal_allocations&&!prepares&&!starts&&!master_writes&&!timers&&!polls);\n  assert((ret==0)==is("success"));\n  if(is("defer"))assert(ret==-517);\n  if(is("constructor-error"))assert(ret==-EIO);\n }\n return 0;\n}\n'
args.workdir.mkdir(parents=True, exist_ok=True)
generated = args.workdir / 'probe-selection.c'; generated.write_text(fixture)
binary = args.workdir / 'probe-selection'
command = shlex.split(os.environ.get('HOST_CC', 'cc')) + [
    '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
    '-Wno-unused-parameter', '-o', str(binary), str(generated)]
if args.sanitize:
    command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
subprocess.run(command, check=True)
cases = ['success', 'disabled', 'mixed-diagnostic', 'mixed-hold', 'mixed-bootstrap',
         'mixed-transport', 'generic', 'board', 'vendor', 'device', 'subsystem',
         'subsystem-vendor', 'vf', 'consumed', 'defer', 'constructor-error']
if args.case:
    cases = [args.case]
env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
           UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
for case in cases:
    run = subprocess.run([str(binary), case], env=env, text=True, capture_output=True, timeout=10)
    if run.returncode:
        raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
print(f'PASS: {len(cases)} actual-C operational probe selection cases')
