#!/usr/bin/env python3
"""Require unsafe actual keeper mutations to compile, then fail assertions."""
import argparse
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.workdir.mkdir(parents=True, exist_ok=False)
    runner = Path(__file__).resolve().with_name('test-lifetime-pin.py')
    command = [sys.executable, '-B', str(runner), str(args.source),
               '--workdir', str(args.workdir / 'baseline')]
    if args.sanitize:
        command.append('--sanitize')
    baseline = subprocess.run(command, capture_output=True, text=True)
    (args.workdir / 'baseline.log').write_text(baseline.stdout + baseline.stderr)
    if baseline.returncode:
        raise SystemExit('baseline did not pass')
    composed = (args.workdir / 'baseline/lifetime-pin.c').read_text()
    start = composed.index('/* Recovery domain lifetime owner: CPU metadata only. */')
    end = composed.index('/* End recovery domain lifetime owner. */', start) if '/* End recovery domain lifetime owner. */' in composed else composed.index('static void baseline(void)', start)
    actual = composed[start:end]
    mutations = [
        ('release-published', 'publish',
         'else if (pin->published || pin->invalidated)',
         'else if (pin->invalidated)'),
        ('stale-validation', 'stale-cookie',
         'if (!pin->device || pin->device != &endpoint->dev || !cookie || pin->cookie != cookie)\n\t\treturn -ESTALE;',
         'if (!pin->device || pin->device != &endpoint->dev || !cookie)\n\t\treturn -ESTALE;'),
        ('omit-domain-user', 'abort',
         'ret = iommu_device_use_default_domain(dev);', 'ret = 0;'),
        ('omit-module-reference', 'abort',
         'try_module_get(driver->driver.owner)', 'try_module_get(NULL)'),
        ('release-ambiguous-constructor', 'ctor-domain-change',
         'ret = qcom_pcie_recovery_pin_validate(endpoint, domain, pin->cookie);\n\tgoto out;',
         'ret = qcom_pcie_recovery_pin_validate(endpoint, domain, pin->cookie);\n\tif (ret)\n\t\tqcom_pcie_recovery_pin_release();\n\tgoto out;'),
        ('poison-wrong-domain-request', 'wrong-domain-request',
         'if (domain != pin->domain)\n\t\treturn -EXDEV;',
         'if (domain != pin->domain) {\n\t\tpin->invalidated = true;\n\t\treturn -EXDEV;\n\t}'),
        ('reuse-cookie', 'reuse',
         'memset(pin, 0, sizeof(*pin));',
         'memset(pin, 0, sizeof(*pin));\n\tqcom_pcie_modem_sequence = 0;'),
        ('wrap-cookie', 'cookie-wrap',
         'if (qcom_pcie_modem_sequence == U64_MAX)', 'if (false)'),
        ('repeat-acquisition', 'repeat-get',
         'if (pin->device || pin->group)', 'if (false)'),
        ('abort-changed-domain', 'abort-domain-change',
         'ret = qcom_pcie_recovery_pin_validate(endpoint, pin->domain, cookie);\n\t\tif (!ret)',
         'ret = 0;\n\t\tif (!ret)'),
        ('abort-changed-group', 'abort-group-change',
         'ret = qcom_pcie_recovery_pin_validate(endpoint, pin->domain, cookie);\n\t\tif (!ret)',
         'ret = 0;\n\t\tif (!ret)'),
        ('abort-changed-binding', 'abort-driver-change',
         'ret = qcom_pcie_recovery_pin_validate(endpoint, pin->domain, cookie);\n\t\tif (!ret)',
         'ret = 0;\n\t\tif (!ret)'),
        ('skip-group-revalidation', 'group-change',
         'if (!same_group || !pin->domain_user',
         'if (false || !pin->domain_user'),
        ('skip-binding-revalidation', 'driver-change',
         'pin->device->driver != &pin->driver->driver || pin->driver->driver_managed_dma',
         'false || pin->driver->driver_managed_dma'),
        ('skip-live-domain-revalidation', 'domain-change',
         'iommu_get_domain_for_dev(pin->device) != pin->domain', 'false'),
    ]
    results = []
    for name, case, old, new in mutations:
        if actual.count(old) != 1:
            raise ValueError(f'{name}: expected one production mutation site')
        unit = composed[:start] + actual.replace(old, new, 1) + composed[end:]
        directory = args.workdir / name
        directory.mkdir()
        source = directory / 'lifetime-pin.c'
        source.write_text(unit)
        binary = directory / 'lifetime-pin'
        cc = shlex.split(os.environ.get('HOST_CC', 'cc'))
        cc += ['-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror',
               '-DLIVE_BUILTIN=1', '-o', str(binary), str(source)]
        # A removed condition may leave its independently tested peer unused.
        cc += ['-Wno-unused-function', '-Wno-unused-but-set-variable']
        if args.sanitize:
            cc += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                   '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
        compile_run = subprocess.run(cc, capture_output=True, text=True)
        (directory / 'compile.log').write_text(compile_run.stdout + compile_run.stderr)
        result = dict(mutation=name, case=case, compile_exit=compile_run.returncode)
        if not compile_run.returncode:
            env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
                       UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
            run = subprocess.run([str(binary), case], capture_output=True, text=True,
                                 env=env, timeout=10)
            (directory / 'run.log').write_text(run.stdout + run.stderr)
            result.update(exit=run.returncode, detected=run.returncode == 86)
        results.append(result)
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    failed = [r for r in results if not r.get('detected')]
    if failed:
        raise SystemExit(json.dumps(failed))
    print(f'PASS: {len(results)} compiled unsafe lifetime-pin mutations rejected behaviorally')


if __name__ == '__main__':
    main()
