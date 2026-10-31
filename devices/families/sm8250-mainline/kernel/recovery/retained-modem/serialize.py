#!/usr/bin/env python3
"""Serialize actual kernel edits and prove GNU-fuzz0/byte-exact reconstruction."""
import argparse
import difflib
import hashlib
import json
from pathlib import Path
import shutil
import subprocess


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('base', type=Path)
    parser.add_argument('source', type=Path)
    parser.add_argument('--patch', type=Path, required=True)
    parser.add_argument('--proofdir', type=Path, required=True)
    args = parser.parse_args()
    if args.proofdir.exists():
        raise SystemExit('Use a fresh proof directory; prior evidence is immutable.')
    header = ('From: Jean Lucas <jean@4ray.co>\n'
              'Subject: [PATCH] mhi: retain generation owners through modem recovery\n\n'
              'Separate MMIO/IRQ quiescence, physical DMA fencing and final shared-context\n'
              'retirement. Bind old client and controller ownership to their generation.\n'
              'Operational recovery stays default-off and requires explicit opt-in.\n\n'
              'Signed-off-by: Jean Lucas <jean@4ray.co>\n---\n')
    chunks = [header]
    changed = {}
    for target in sorted(args.source.rglob('*')):
        if not target.is_file():
            continue
        relative = target.relative_to(args.source).as_posix()
        original = args.base / relative
        if original.exists() and target.read_bytes() == original.read_bytes():
            continue
        chunks.append(f'diff --git a/{relative} b/{relative}\n')
        if not original.exists():
            chunks.append('new file mode 100644\n')
        chunks.extend(difflib.unified_diff(
            original.read_text().splitlines(keepends=True) if original.exists() else [],
            target.read_text().splitlines(keepends=True),
            fromfile=f'a/{relative}' if original.exists() else '/dev/null',
            tofile=f'b/{relative}'))
        changed[relative] = digest(target)
    args.patch.write_text(''.join(chunks))
    subprocess.run(['git', 'apply', '--check', '--whitespace=error-all',
                    str(args.patch.resolve())], cwd=args.base, check=True)
    reconstructed = args.proofdir / 'source'
    shutil.copytree(args.base, reconstructed)
    process = subprocess.run(['patch', '--batch', '--fuzz=0', '-p1',
                              '-i', str(args.patch.resolve())], cwd=reconstructed,
                             text=True, capture_output=True, check=True)
    if 'offset' in process.stdout or 'fuzz' in process.stdout:
        raise SystemExit('Unexpected displaced patch hunk')
    for name, expected in changed.items():
        if digest(reconstructed / name) != expected:
            raise SystemExit(f'reconstructed bytes differ: {name}')
    proof = dict(patch_sha256=digest(args.patch), files=changed,
                 GNU_fuzz0_reconstruction=True, source=str(reconstructed))
    (args.proofdir / 'proof.json').write_text(json.dumps(proof, indent=2) + '\n')
    (args.proofdir / 'application.txt').write_text(process.stdout + process.stderr)
    print(f'PASS: {len(changed)} files reconstructed without offsets/fuzz; {proof["patch_sha256"]}')


if __name__ == '__main__':
    main()
