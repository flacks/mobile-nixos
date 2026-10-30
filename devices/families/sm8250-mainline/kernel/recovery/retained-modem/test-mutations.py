#!/usr/bin/env python3
"""Run unsafe actual-source mutations and require behavioral (not compiler) failure."""
import argparse
import concurrent.futures
import json
import runpy
from pathlib import Path
import shutil
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('--workdir', type=Path, required=True)
    args = parser.parse_args()
    if args.workdir.exists():
        raise SystemExit('Use a fresh mutation evidence directory.')
    args.workdir.mkdir(parents=True)
    mutations = [
        ('unfenced-channel-return', 'main.c',
         'mhi_recovery_wait_for_dma(mhi_cntrl,\n\t\t\tmhi_recovery_context_generation(mhi_cntrl));',
         '(void)0;', 'channels', ['--case', 'reset-failed']),
        ('offload-skip', 'main.c',
         '(!mhi_chan->offload_ch && !mhi_chan->tre_ring.base)',
         '!mhi_chan->tre_ring.base', 'channels', ['--case', 'offload-reset']),
        ('stale-child-access', 'recovery-runtime.c',
         'mhi_dev->recovery_generation != r->context_generation',
         'false', 'runtime', ['--case', 'stale-child']),
        ('unfenced-wait-return', 'recovery-runtime.c',
         'wait_event(r->fence_event,\n\t\t   mhi_recovery_buffer_safe(mhi_cntrl, generation));',
         '(void)generation;', 'runtime', ['--case', 'fence-wait']),
        ('unbalanced-event-enable', 'recovery-irq.c',
         'enable_irq(mhi_cntrl->irq[event->irq]);',
         '(void)event;', 'irqs', []),
        ('unacked-context-clear', 'pci_generic.c',
         'if (readl(c->regs + offset) != 0)\n\t\t\treturn -EIO;',
         '(void)readl(c->regs + offset);', 'fence', []),
        ('lost-sid-accepted', '../../../pci/controller/dwc/pcie-qcom.c',
         'ret = qcom_pcie_retained_sid_check(pcie);\n\tif (ret)\n\t\treturn ret;',
         'ret = qcom_pcie_retained_sid_check(pcie);\n\t(void)ret;', 'controller', []),
        ('unfenced-context-free', 'init.c',
         '!mhi_recovery_can_retire(&r->epoch, generation)',
         'false', 'contexts', []),
        ('untyped-context-free', 'init.c',
         'if (mhi_cntrl->recovery)\n\t\treturn;\n\t__mhi_unprepare_after_power_down(mhi_cntrl);',
         'if (false)\n\t\treturn;\n\t__mhi_unprepare_after_power_down(mhi_cntrl);', 'contexts', []),
        ('early-retirement-ack', 'init.c',
         'ret = __mhi_unprepare_after_power_down(mhi_cntrl);\n\t\tif (ret)\n\t\t\tgoto out;\n\t\tret = mhi_recovery_mark_retired(mhi_cntrl);',
         'ret = mhi_recovery_mark_retired(mhi_cntrl);\n\t\t__mhi_unprepare_after_power_down(mhi_cntrl);',
         'contexts', []),
        ('bypass-retirement-owner', 'pm.c',
         'if (mhi_cntrl->recovery) {\n\t\tu64 generation = mhi_recovery_context_generation(mhi_cntrl);',
         'if (false) {\n\t\tu64 generation = mhi_recovery_context_generation(mhi_cntrl);',
         'shutdown', ['--case', 'startup-timeout', 'shared']),
        ('stale-stop-poisons-next-generation', 'pm.c',
         'mhi_recovery_request_generation(mhi_cntrl, generation);',
         'mhi_recovery_request(mhi_cntrl);', 'generation-race', [], '__mhi_power_down'),
    ]
    directory = Path(__file__).resolve().parent
    function = runpy.run_path(str(directory / 'test-channels.py'))['function']

    def run(mutation):
        name, relative, old, new, suite, extra, *scope = mutation
        output = args.workdir / name
        source = output / 'source'
        shutil.copytree(args.source, source)
        path = source / 'drivers/bus/mhi/host' / relative
        text = path.read_text()
        target = function(text, scope[0]) if scope else text
        if old not in target or (scope and target.count(old) != 1):
            raise RuntimeError(f'mutation target absent or ambiguous: {name}')
        path.write_text(text.replace(target, target.replace(old, new, 1), 1))
        command = [sys.executable, '-B', str(directory / f'test-{suite}.py'),
                   str(source), '--workdir', str(output / 'test'), *extra]
        process = subprocess.run(command, text=True, capture_output=True, timeout=60)
        (output / 'test.log').write_text(process.stdout + process.stderr)
        caught = process.returncode != 0 and (
            'failed:' in process.stderr.lower() or 'Assertion' in process.stderr)
        result = dict(name=name, command=command, exit=process.returncode,
                      behavioral_failure=caught, log=str(output / 'test.log'))
        (output / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
        return result

    with concurrent.futures.ThreadPoolExecutor(max_workers=3) as executor:
        results = list(executor.map(run, mutations))
    (args.workdir / 'result.json').write_text(json.dumps(results, indent=2) + '\n')
    for result in results:
        print(('PASS' if result['behavioral_failure'] else 'FAIL') + ': unsafe mutation ' + result['name'])
    if not all(result['behavioral_failure'] for result in results):
        raise SystemExit('An unsafe mutation survived or failed before behavior executed.')
    print(f'PASS: {len(results)} executed unsafe-source mutations rejected')


if __name__ == '__main__':
    main()
