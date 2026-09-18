#!/usr/bin/env python3
"""Execute the patched DRM functions with injected KMS and LVGL effects.

The package build compiles the complete backend. This smaller test exercises
the real transition/flush bodies without requiring a DRM device on the builder.
"""
from pathlib import Path
import argparse
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path, help='Patched LVGUI source directory')
parser.add_argument('--cc', default='cc')
args = parser.parse_args()
drm = (args.source / 'lv_drivers/display/drm.c').read_text()
hal = (args.source / 'hal.c').read_text()


def function(source, signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


structure = drm[drm.index('struct modeset_dev {'):]
structure = structure[:structure.index('};') + 2]
power = function(drm, 'int drm_set_display_enabled(')
flush = function(drm, 'void drm_flush(')
dispatch = function(hal, 'int hal_set_display_enabled(')
fixture = Path(__file__).with_suffix('.c').read_text()
source = fixture.replace('/* ACTUAL BACKEND */', '\n'.join([
    structure,
    'static struct modeset_dev *modeset_list;',
    power, flush, dispatch,
]))
with tempfile.TemporaryDirectory(prefix='lvgui-display-test-') as temp:
    root = Path(temp)
    test = root / 'test.c'
    test.write_text(source)
    for drm_enabled in [1, 0]:
        binary = root / 'test'
        subprocess.run([args.cc, '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-DUSE_DRM=' + str(drm_enabled), str(test), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
