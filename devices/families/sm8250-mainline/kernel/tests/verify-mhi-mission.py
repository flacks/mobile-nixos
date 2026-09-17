#!/usr/bin/env python3
"""Run actual MHI Mission initialization against a small device-bus fixture.

This checks repeated state-worker calls, not hardware timing or modem readiness.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
FILES = ('drivers/bus/mhi/host/pm.c', 'drivers/bus/mhi/host/main.c',
         'include/linux/mhi.h')


def reconstruct(base, root):
    for name in FILES:
        p = root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes((base / name).read_bytes())
    names = re.findall(r'\./(patches/[^\s]+\.patch)',
                       (HERE.parent / 'default.nix').read_text())
    assert names and len(set(names)) == len(names)
    manifest = []
    for name in names:
        data = (HERE.parent / name).read_bytes()
        blocks = re.split(r'(?m)(?=^diff --git )', data.decode())
        delta = ''.join(b for b in blocks if any(
            b.startswith(f'diff --git a/{f} b/{f}\n') for f in FILES))
        if delta:
            subprocess.run(['patch', '--batch', '--forward', '--fuzz=0', '-p1'],
                           input=delta, text=True, cwd=root, check=True,
                           capture_output=True)
            manifest.append({'path': name, 'sha256': hashlib.sha256(data).hexdigest()})
    return {f: (root / f).read_text() for f in FILES}, manifest


def function(source, name):
    found = re.findall(r'(?ms)^(?:static )?(?:int|void) ' + name +
                       r'\([^;]*?\n\{.*?^\}', source)
    assert len(found) == 1, name
    return found[0]


def run(root, code, name):
    src, exe = root / (name + '.c'), root / name
    src.write_text(code)
    subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Wextra',
                    '-Wno-unused-parameter', '-Wno-unused-variable',
                    '-Wno-unused-but-set-variable',
                    '-Wno-sign-compare', '-Werror', '-O1', '-g',
                    '-fsanitize=undefined', str(src), '-o', str(exe)], check=True)
    return subprocess.run([str(exe)], capture_output=True, text=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('kernel', type=Path, help='Unpatched kernel source')
    p.add_argument('--output', type=Path)
    args = p.parse_args()
    with tempfile.TemporaryDirectory(prefix='oneplus8-mhi-mission-', dir='/dev/shm') as d:
        root = Path(d)
        texts, manifest = reconstruct(args.kernel, root)
        pm, main, header = (texts[f] for f in FILES)
        mission = function(pm, 'mhi_pm_mission_mode_transition')
        destroy = function(main, 'mhi_destroy_device')
        create = function(main, 'mhi_create_devices')
        template = (HERE / 'mhi-mission-cases.c').read_text()
        code = template.replace('/* ACTUAL_FUNCTIONS */', destroy + '\n' + create + '\n' + mission)
        result = run(root, code, 'mission')
        receipt = {'patches': manifest,
                   'source_sha256': {f: hashlib.sha256(s.encode()).hexdigest()
                                     for f, s in texts.items()},
                   'exit_code': result.returncode, 'stdout': result.stdout,
                   'stderr': result.stderr}
        print(result.stdout, end='')
        print(result.stderr, end='')
        if result.returncode:
            if args.output:
                args.output.write_text(json.dumps(receipt, indent=2) + '\n')
            raise SystemExit(1)
        # New controller lifetimes and recovery must not inherit completion.
        assert re.search(r'bool\s+mission_mode_done\s*;', header)
        for name in ('mhi_async_power_up', 'mhi_pm_sys_error_transition',
                     '__mhi_power_down'):
            assert 'mhi_cntrl->mission_mode_done = false;' in function(pm, name), name
        assert mission.index('mission_mode_done = true;') > mission.index('mhi_create_devices(')
        # Ensure this test rejects removing or widening the duplicate guard.
        mutants = {
            'missing_guard': mission.replace('mhi_cntrl->embedded_sbl &&\n\t    mhi_cntrl->mission_mode_done',
                                             'false &&\n\t    mhi_cntrl->mission_mode_done', 1),
            'generic_guard': mission.replace('mhi_cntrl->embedded_sbl &&\n\t    mhi_cntrl->mission_mode_done',
                                             'mhi_cntrl->mission_mode_done', 1).replace(
                                                 'mhi_cntrl->embedded_sbl && mhi_cntrl->ee == ee &&',
                                                 'mhi_cntrl->ee == ee &&', 1),
            'missing_completion': mission.replace('mhi_cntrl->mission_mode_done = true;',
                                                 'mhi_cntrl->mission_mode_done = false;', 1),
            'missing_client_retry': mission.replace('\t\tmhi_create_devices(mhi_cntrl);',
                                                     '\t\t/* Missing allocation retry. */', 1),
        }
        receipt['mutants'] = {}
        for name, mutated in mutants.items():
            assert mutated != mission, name
            tested = run(root, template.replace('/* ACTUAL_FUNCTIONS */',
                                                destroy + '\n' + create + '\n' + mutated), name)
            assert tested.returncode != 0, name
            receipt['mutants'][name] = 'rejected'
        receipt['lifecycle_reset_source_checks'] = 'passed; source placement only'
        if args.output:
            args.output.write_text(json.dumps(receipt, indent=2) + '\n')
        print('Lifecycle reset placement and four regression mutations passed')


if __name__ == '__main__':
    main()
