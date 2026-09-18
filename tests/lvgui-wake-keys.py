#!/usr/bin/env python3
"""Run the actual patched libinput queue reader and wake filter with fake I/O."""
from pathlib import Path
import argparse
import re
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('source', type=Path)
p.add_argument('--cc', default='cc')
a = p.parse_args()
s = (a.source / 'lv_drivers/indev/libinput.c').read_text()
h = (a.source / 'lv_drivers/indev/libinput_drv.h').read_text()

def function(signature):
    start = s.index(signature)
    opening = s.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (s[end] == '{') - (s[end] == '}')
        end += 1
    return s[start:end]

reader = function('bool libinput_read(')
helpers = s[s.index('static libinput_drv_instance *wake_instances;'):s.index('/**********************\n *      MACROS')]
structure = h[h.index('typedef struct libinput_drv_instance {'):h.index('} libinput_drv_instance;') + len('} libinput_drv_instance;')]
events = sorted(set(re.findall(r'LIBINPUT_EVENT_[A-Z_]+', reader)))
fixture = Path(__file__).with_suffix('.c').read_text()
source = fixture.replace('/* EVENT TYPES */', 'enum libinput_event_type { ' + ', '.join(events) + ' };')
source = source.replace('/* INSTANCE */', structure)
source = source.replace('/* ACTUAL DRIVER */', helpers + '\n' + reader)
with tempfile.TemporaryDirectory(prefix='lvgui-wake-test-') as temp:
    root = Path(temp)
    (root / 'test.c').write_text(source)
    subprocess.run([a.cc, '-std=c11', '-Wall', '-Wextra', '-Werror', str(root / 'test.c'), '-o', str(root / 'test')], check=True)
    subprocess.run([str(root / 'test')], check=True)
