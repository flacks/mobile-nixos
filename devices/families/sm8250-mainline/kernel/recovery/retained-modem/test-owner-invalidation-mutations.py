#!/usr/bin/env python3
"""Require executed failures for broken construction/publication/invalidation."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.workdir.mkdir(parents=True, exist_ok=False)
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    mutations = [
        ('reserve-before-module-ready', 'mhi_pci_recovery_owner_reserve',
         'if (!mhi_pci_recovery_registration_ready())', 'if (false)'),
        ('reserve-devm-object', 'mhi_pci_recovery_owner_reserve',
         '!p->recovery_private ||', 'false ||'),
        ('reserve-without-module-ref', 'mhi_pci_recovery_owner_reserve',
         '!try_module_get(mhi_pci_driver.driver.owner)', 'false'),
        ('reserve-without-device-ref', 'mhi_pci_recovery_owner_reserve',
         'get_device(&ep->dev);', '(void)ep;'),
        ('pin-after-construction-delete', 'mhi_pci_recovery_owner_pin',
         'o->invalidated || o->pin_cookie', 'o->pin_cookie'),
        ('forget-failed-pin-identity', 'mhi_pci_recovery_owner_pin',
         'o->pin_cookie = cookie;', 'o->pin_cookie = 0;'),
        ('discard-ambiguous-abort', 'mhi_pci_recovery_owner_abort_pin',
         'ret = qcom_pcie_recovery_pin_abort(ep, cookie);',
         'ret = qcom_pcie_recovery_pin_abort(ep, cookie);\n\tret = 0;'),
        ('skip-controller-domain-match', 'mhi_pci_recovery_owner_publish',
         'r->epoch.domain != o->domain', 'false'),
        ('skip-keeper-check', 'mhi_pci_recovery_owner_publish',
         'ret = qcom_pcie_recovery_pin_check(ep, domain, cookie);', '(void)domain;\n\tret = 0;'),
        ('skip-keeper-publication', 'mhi_pci_recovery_owner_publish',
         'ret = qcom_pcie_recovery_pin_publish(ep, cookie);', 'ret = 0;'),
        ('publish-after-concurrent-delete', 'mhi_pci_recovery_owner_publish',
         'ret = o->invalidated ? -ESHUTDOWN : mhi_recovery_publish_initial(c);',
         'ret = mhi_recovery_publish_initial(c);'),
        ('keep-mmio-blocked-after-publication', 'mhi_pci_recovery_owner_publish',
         'WRITE_ONCE(p->retained_owned, false);', 'WRITE_ONCE(p->retained_owned, true);'),
        ('forget-construction-delete', 'mhi_pci_recovery_invalidate',
         'o->invalidated = true;', 'o->invalidated = false;'),
        ('invalidate-without-cpu-close', 'mhi_pci_recovery_invalidate',
         'p && p->mhi_cntrl.recovery && mhi_pci_recovery_close(p)', 'p && false'),
        ('init-ready-before-registration', 'mhi_pci_init',
         'ret = pci_register_driver(&mhi_pci_driver);',
         'mhi_pci_recovery_registration_set(true);\n\tret = pci_register_driver(&mhi_pci_driver);'),
        ('init-fails-after-owner-publication', 'mhi_pci_init',
         'pr_warn("mhi-pci-generic: deferred owner probe failed: %d\\n", ret);',
         'return ret;'),
        ('init-leaks-platform-listener', 'mhi_pci_init',
         'bus_unregister_notifier(&platform_bus_type, &mhi_pci_recovery_platform_notifier);', '(void)ret;'),
        ('exit-removes-watcher-first', 'mhi_pci_exit',
         'pci_unregister_driver(&mhi_pci_driver);',
         'bus_unregister_notifier(&platform_bus_type, &mhi_pci_recovery_platform_notifier);\n\tpci_unregister_driver(&mhi_pci_driver);'),
    ]

    def run(mutation):
        name, scope, old, new = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host/pci_generic.c'
        text = path.read_text()
        target = extract(text, scope)
        if target.count(old) != 1:
            raise ValueError(f'absent or ambiguous mutation: {name}')
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        command = [sys.executable, '-B', str(directory / 'test-owner-invalidation.py'),
                   str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = result.stdout + result.stderr
        (output / 'output.log').write_text(log)
        compiled = (work / 'owner-invalidation').is_file()
        rejected = compiled and result.returncode != 0 and 'failed:' in log.lower()
        return dict(mutation=name, command=command, compiled=compiled,
                    exit=result.returncode, behavioral_rejection=rejected,
                    log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled unsafe owner/invalidation mutations fail behaviorally')


if __name__ == '__main__':
    main()
