#!/usr/bin/env python3
"""Run Pro facade, controller, capability and frame-ownership checks on Rust."""
import os
from pathlib import Path
import subprocess
import tempfile
from rust_host import HERE, prepare, compile_test, check_trace

with tempfile.TemporaryDirectory(prefix="freeink-pro-") as directory:
    root=Path(directory)
    prepare(root)
    for single in (False, True):
        flags=['FREEINK_DEVICE_X4PRO=1', 'FREEINK_DEVICE_METALIO_EINK4=1', 'BOARD_HAS_PSRAM=1',
               'FREEINK_TEST_C3_TIMING=1']
        if single: flags.append('EINK_DISPLAY_SINGLE_BUFFER_MODE=1')
        exe=compile_test(root, HERE/'test_pro.cpp', flags, facade=True)
        for args in ([], ['sticky'], ['metalio']):
            subprocess.run([str(exe), *args], check=True)
        trace = root / f'uc8279-window-{single}.trace'
        subprocess.run([str(exe), 'window'], env={**os.environ, 'FREEINK_RECORD_TRACE': str(trace)}, check=True)
        # Upstream f588436f25c226d4d9e9de53ab042d1871a885ac, Uc8279X4Driver.cpp and its
        # upstream LUT headers, executing testUc8279X4Window with the same recording bus.
        check_trace(trace, 2522934, '11ae09e851a2f90c9eeb4bce412cbeb3098f2e7e40eb5aaebadbd6c83278e345')
    exe = compile_test(root, HERE / 'test_controller_identity.cpp', flags, facade=True)
    subprocess.run([str(exe)], check=True)
    print('SSD1677/UC8179/UC8279 facade controller identity and unselected state passed')
