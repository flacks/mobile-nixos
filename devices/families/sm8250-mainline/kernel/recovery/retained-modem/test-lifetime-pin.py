#!/usr/bin/env python3
"""Execute the original-domain keeper with primary IOMMU ownership bodies."""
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
    parser.add_argument('--iommu-source',type=Path)
    args=parser.parse_args();directory=Path(__file__).resolve().parent
    extract=runpy.run_path(str(directory/'test-channels.py'))['function']
    source=(args.source/'drivers/pci/controller/dwc/pcie-qcom.c').read_text()
    start=source.index('/* Recovery domain lifetime owner: CPU metadata only. */')
    end=source.index('/* End recovery domain lifetime owner. */',start)
    actual=source[start:end]
    reference=(directory/'iommu-default-domain.c').read_text()
    primary=args.iommu_source or args.source/'drivers/iommu/iommu.c'
    if args.iommu_source and not primary.is_file():raise ValueError('missing requested primary IOMMU source')
    if primary.is_file():
        text=primary.read_text()
        for name in ['iommu_device_use_default_domain','iommu_device_unuse_default_domain']:
            if extract(text,name)!=extract(reference,name):
                raise ValueError(f'production IOMMU ownership body changed: {name}')
        reference='\n'.join(extract(text,n) for n in ['iommu_device_use_default_domain','iommu_device_unuse_default_domain'])
    fixture=(directory/'lifetime-pin.c').read_text()
    fixture=fixture.replace('/* ACTUAL_HEADER */',body(args.source/'include/linux/pci-qcom-retained.h'))
    fixture=fixture.replace('/* ACTUAL_IOMMU */',reference).replace('/* ACTUAL_PIN */',actual)
    args.workdir.mkdir(parents=True,exist_ok=True);generated=args.workdir/'lifetime-pin.c';generated.write_text(fixture)
    cases=['abort','publish','repeat-get','stale-cookie','reuse','bad-request','wrong-domain-request',
           'domain-change','group-change','driver-change','published-driver-change','device-gone','publish-domain-change',
           'ctor-domain-change','abort-domain-change','abort-group-change','abort-driver-change','wrong-board','wrong-device','wrong-subsystem','wrong-bdf',
           'vf','unregistered','wrong-driver','managed-dma','no-group','no-domain','domain-type',
           'no-default-domain','non-default-domain','foreign-owner','pasid','module-gone','cookie-wrap','built-in-driver',
           'atomic','irqs-disabled','lock-busy','null-output','null-endpoint','null-owner','null-domain']
    for built_in in [True,False]:
        binary=args.workdir/('lifetime-pin' if built_in else 'lifetime-pin-module')
        command=shlex.split(os.environ.get('HOST_CC','cc'))+['-std=gnu11','-g','-Wall','-Wextra','-Werror',
                 '-DLIVE_BUILTIN='+str(int(built_in)),'-o',str(binary),str(generated)]
        if not built_in:command+=['-Wno-unused-function','-Wno-unused-parameter']
        if args.sanitize:command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer','-fno-pie','-no-pie']
        subprocess.run(command,check=True)
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
        for case in cases if built_in else ['module-unavailable']:
            run=subprocess.run([str(binary),case],capture_output=True,text=True,timeout=10,env=env)
            if run.returncode:raise SystemExit(f'{case}: exit {run.returncode}\n{run.stdout}{run.stderr}')
    # Compile the actual unreachable-header fallback without any provider body.
    fallback = '#include <stdbool.h>\n#include <stdint.h>\n#include <stddef.h>\n#include <errno.h>\n'
    fallback += 'typedef uint64_t u64;typedef uintptr_t dma_addr_t;\n#define IS_REACHABLE(option) 0\n'
    fallback += body(args.source/'include/linux/pci-qcom-retained.h')
    fallback += "\nint main(void){u64 c=7;return qcom_pcie_recovery_pin(NULL,NULL,NULL,&c)!=-EOPNOTSUPP || c || qcom_pcie_recovery_pin_check(NULL,NULL,1)!=-EOPNOTSUPP || qcom_pcie_recovery_pin_publish(NULL,1)!=-EOPNOTSUPP || qcom_pcie_recovery_pin_abort(NULL,1)!=-EOPNOTSUPP ? 86:0;}\n"
    fallback_source=args.workdir/'lifetime-pin-unreachable.c';fallback_source.write_text(fallback)
    fallback_binary=args.workdir/'lifetime-pin-unreachable'
    fallback_command=shlex.split(os.environ.get('HOST_CC','cc'))+['-std=gnu11','-g','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-o',str(fallback_binary),str(fallback_source)]
    if args.sanitize:fallback_command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer','-fno-pie','-no-pie']
    subprocess.run(fallback_command,check=True)
    subprocess.run([str(fallback_binary)],check=True,env=env,timeout=10)
    print(f'PASS: {len(cases)+2} actual-C domain/module lifetime pin cases')


if __name__=='__main__':main()
