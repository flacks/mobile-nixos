#!/usr/bin/env python3
"""Compile the reconstructed helper against bounded read/cursor fault cases.

This is host verification, not native kernel compilation or hardware evidence.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import runpy
import tempfile

HERE = Path(__file__).resolve().parent


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('kernel', type=Path)
    p.add_argument('--output', type=Path)
    args = p.parse_args()
    harness = runpy.run_path(str(HERE / 'verify-mhi-mission.py'))
    files = ('drivers/bus/mhi/host/pm.c', 'drivers/bus/mhi/host/internal.h',
             'drivers/bus/mhi/host/trace.h', 'include/linux/mhi.h')
    harness['reconstruct'].__globals__['FILES'] = files
    with tempfile.TemporaryDirectory(prefix='oneplus8-resume-test-', dir='/dev/shm') as d:
        root = Path(d)
        texts, manifest = harness['reconstruct'](args.kernel, root)
        pm, internal, trace, _ = (texts[f] for f in files)
        structure = re.search(r'(?ms)^struct mhi_resume_snapshot \{.*?^\};', internal).group()
        helper = re.search(r'(?ms)^static bool mhi_resume_snapshot_locked\(.*?^\}', pm).group()
        template = (HERE / 'mhi-resume-snapshot-cases.c').read_text()
        def test(source, name):
            return harness['run'](root, template.replace('/* ACTUAL_SNAPSHOT */', structure)
                                  .replace('/* ACTUAL_HELPER */', source), name)
        result = test(helper, 'resume')
        assert result.returncode == 0, result.stdout + result.stderr
        mutants = {
            'generic_controller_reads': helper.replace('!mhi_cntrl->embedded_sbl || ', ''),
            'disabled_event_reads': helper.replace(' || !trace_mhi_resume_snapshot_enabled()', ''),
            'error_state_reads': helper.replace(' &&\n\t\t\t  !MHI_PM_IN_ERROR_STATE(s->pm_state)', ''),
            'wrong_cursor_domain': helper.replace('s->ring_base + offset', '(unsigned long)ring->base + offset'),
            'missing_host_range': helper.replace('offset < ring->len &&\n', 'true &&\n', 1),
            'host_cursor_wrap': helper.replace('rp >= base && ', ''),
            'device_cursor_wrap': helper.replace('s->device_rp >= s->ring_base &&\n\t\t\t\t  ', ''),
        }
        for name, changed in mutants.items():
            assert changed != helper, name
            assert test(changed, name).returncode != 0, name
        resume = harness['function'](pm, '__mhi_pm_resume')
        assert resume.index('cur_state = mhi_tryset_pm_state') < resume.index('mhi_resume_snapshot_locked')
        assert resume.index('mhi_resume_snapshot_locked') < resume.index('mhi_set_mhi_state')
        assert resume.index('write_unlock_irq', resume.index('mhi_set_mhi_state')) < resume.index('trace_mhi_resume_snapshot(')
        wait = resume.index('ret = wait_event_timeout')
        after = resume.index('read_lock_irqsave', wait)
        assert after < resume.index('&snapshot, 1, ret') < resume.index('read_unlock_irqrestore', after)
        assert resume.index('read_unlock_irqrestore', after) < resume.index('trace_mhi_resume_snapshot(', after)
        assert resume.index('trace_mhi_resume_snapshot(', after) < resume.index('if (!ret ||', wait)
        assert '__entry->snapshot = *snapshot;' in trace
        receipt = {'passed': True, 'host_only': True, 'stdout': result.stdout,
                   'rejected_mutations': list(mutants), 'placement_checks': 'passed; source only',
                   'native_kernel_compile': 'pending', 'hardware': 'not exercised',
                   'patches': manifest,
                   'source_sha256': {f: hashlib.sha256(s.encode()).hexdigest() for f, s in texts.items()}}
        if args.output:
            args.output.write_text(json.dumps(receipt, indent=2) + '\n')
        print(result.stdout, end='')
        print('Seven mutations rejected; checkpoint source placement passed')


if __name__ == '__main__':
    main()
