#!/usr/bin/env python3
"""Require compiled behavioral failures for construction and rollback defects."""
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
    parser.add_argument('--legacy-tests', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.workdir.mkdir(parents=True, exist_ok=False)
    directory = Path(__file__).resolve().parent
    extract = runpy.run_path(str(directory / 'test-channels.py'))['function']
    mutations = [
        ('unmasked-master', 'pci_generic.c', 'mhi_pci_resources_claim',
         'pci_clear_master(pdev);', '(void)pdev;', 'pci-resources'),
        ('early-master-grant', 'pci_generic.c', 'mhi_pci_resources_claim',
         'pci_clear_master(pdev);', 'pci_set_master(pdev);', 'pci-resources'),
        ('borrowed-static-config', 'pci_generic.c', 'mhi_pci_resources_claim',
         'resources->config.event_cfg = events;', 'resources->config.event_cfg = config->event_cfg;', 'pci-resources'),
        ('vectors-before-allocation', 'pci_generic.c', 'mhi_pci_resources_claim',
         'nr_vectors = pci_alloc_irq_vectors(pdev, 1, c->nr_irqs, PCI_IRQ_MSIX | PCI_IRQ_MSI);',
         'resources->vectors = true;\n\tnr_vectors = pci_alloc_irq_vectors(pdev, 1, c->nr_irqs, PCI_IRQ_MSIX | PCI_IRQ_MSI);', 'pci-resources'),
        ('published-resources-freed', 'pci_generic.c', 'mhi_pci_resources_release',
         'if (resources->published)', 'if (false && resources->published)', 'pci-resources'),
        ('live-core-resources-freed', 'pci_generic.c', 'mhi_pci_resources_release',
         'if (r && r->core_registered)', 'if (r && false && r->core_registered)', 'pci-resources'),
        ('foreign-endpoint-release', 'pci_generic.c', 'mhi_pci_resources_release',
         'if (resources->endpoint && &resources->endpoint->dev != c->cntrl_dev)',
         'if (false && resources->endpoint && &resources->endpoint->dev != c->cntrl_dev)', 'pci-resources'),
        ('context-resource-free', 'pci_generic.c', 'mhi_pci_resources_release',
         'if (c->mhi_ctxt || c->sfr', 'if ((false && c->mhi_ctxt) || c->sfr', 'pci-resources'),
        ('late-sfr-resource-free', 'pci_generic.c', 'mhi_pci_resources_release',
         'c->sfr ||', 'false ||', 'pci-resources'),
        ('resource-release-without-join', 'pci_generic.c', 'mhi_pci_resources_release',
         'ret = mhi_recovery_detach(c);',
         'WRITE_ONCE(r->detached, true);\n\t\tWRITE_ONCE(r->blocked, true);\n\t\tret = 0;', 'pci-resources'),
        ('initial-core-bypass', 'recovery-runtime.c', 'mhi_recovery_publish_initial',
         '!r->core_registered ||', 'false ||', 'runtime'),
        ('initial-irq-bypass', 'recovery-runtime.c', 'mhi_recovery_publish_initial',
         '!r->irqs_registered ||', 'false ||', 'runtime'),
        ('initial-owner-hidden', 'recovery-runtime.c', 'mhi_recovery_publish_initial',
         'c->sfr ||', 'false ||', 'runtime'),
        ('cleanup-during-construction', 'recovery-runtime.c', 'mhi_recovery_user_get',
         'if (r->detached || r->initializing)', 'if (r->detached)', 'runtime'),
        ('notification-during-construction', 'recovery-runtime.c', 'mhi_recovery_request_generation',
         'if (r->detached || r->initializing)', 'if (r->detached)', 'runtime'),
        ('startup-during-construction', 'recovery-runtime.c', 'mhi_recovery_power_up_begin',
         'if (r->detached || r->initializing)', 'if (r->detached)', 'runtime'),
        ('published-core-unregistered', 'init.c', 'mhi_unregister_controller',
         'if (!r->initializing || r->power_up_generation ||', 'if (false || r->power_up_generation ||', 'cold-core'),
        ('core-release-ledger-not-cleared', 'init.c', 'mhi_unregister_controller',
         'WRITE_ONCE(r->core_registered, false);', 'WRITE_ONCE(r->core_registered, true);', 'cold-core'),
        ('failed-added-root-not-deleted', 'init.c', 'mhi_register_controller',
         'device_del(&mhi_dev->dev);', '(void)mhi_dev;', 'cold-core'),
        ('failed-root-wakeup-leaked', 'init.c', 'mhi_register_controller',
         'device_init_wakeup(&mhi_dev->dev, false);', '(void)mhi_dev;', 'cold-core'),
        ('requested-constructor-reentered', 'init.c', 'mhi_init_irq_setup',
         '!r->requested && !r->draining', 'true && !r->draining', 'irq-registration'),
    ]

    def run(mutation):
        name, relative, scope, old, new, suite = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host' / relative
        text = path.read_text()
        target = extract(text, scope)
        if target.count(old) != 1:
            raise ValueError(f'absent or ambiguous mutation: {name}')
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        work = output / 'test'
        if suite == 'cold-core':
            command = [sys.executable, '-B', str(args.legacy_tests / 'test.py'),
                       str(source), '--cold-core-only']
        else:
            command = [sys.executable, '-B', str(directory / f'test-{suite}.py'),
                       str(source), '--workdir', str(work)]
        if args.sanitize:
            command.append('--sanitize')
        run = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = run.stdout + run.stderr
        (output / 'output.log').write_text(log)
        compiled = ((work / suite).is_file() if suite != 'cold-core' else
                    'died with <Signals.SIGABRT: 6>' in log)
        behavioral = run.returncode != 0 and compiled and ('failed:' in log.lower() or 'Assertion' in log)
        return dict(mutation=name, command=command, compiled=compiled,
                    exit=run.returncode, behavioral_rejection=behavioral, log=str(output / 'output.log'))

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(run, mutations))
    (args.workdir / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(result['mutation'], result['compiled'], result['behavioral_rejection'])
    assert all(result['behavioral_rejection'] for result in results)
    print(f'PASS: {len(results)} compiled unsafe construction mutations fail behaviorally')


if __name__ == '__main__':
    main()
