#!/usr/bin/env python3
"""Run the shared actual-C fixture against complete PCI remove/shutdown."""
from pathlib import Path
import runpy
import sys

sys.argv.append('--teardown')
runpy.run_path(str(Path(__file__).with_name('test-producers.py')), run_name='__main__')
