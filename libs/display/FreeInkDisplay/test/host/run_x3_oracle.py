#!/usr/bin/env python3
"""Compare both X3 owners against the pinned upstream drivers on the same recording bus."""
from pathlib import Path
import os
import subprocess
import tempfile

from rust_host import HERE, LIB, compile_test, prepare

UPSTREAM = 'ebbd3f59a2d3488bc64797193b599ef754ec8fe1'
MACROS = ['FREEINK_DEVICE_X3=1', 'FREEINK_TEST_C3_TIMING=1', 'FREEINK_TEST_X3_ORACLE=1']
SOURCE = HERE / 'test_x3_oracle.cpp'


def native(root):
    prepare(root)
    drivers = ['Uc8253X3Driver', 'Uc8279Driver']
    paths = ['include/GrayscaleCapabilities.h', 'src/driver/PanelDriver.h']
    paths += [f'src/driver/{name}.{ext}' for name in drivers for ext in ('cpp', 'h')]
    paths += [f'src/lut/{name}.h' for name in ('Uc8253X3Luts', 'Uc8279X3Luts', 'UltraChipDirectGrayLuts')]
    for path in paths:
        (root / path).write_bytes(subprocess.check_output(
            ['git', '-C', LIB, 'show', f'{UPSTREAM}:libs/display/FreeInkDisplay/{path}']))
    exe = root / 'native'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-DNATIVE_X3', '-DARDUINO=1',
                    *['-D' + m for m in MACROS], '-I', root, '-I', root / 'include', SOURCE,
                    *[root / f'src/driver/{name}.cpp' for name in drivers], '-o', exe], check=True)
    return exe


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    expected = subprocess.check_output([native(root / 'upstream')])
    prepare(root / 'rust')
    (root / 'rust/esp_intr_alloc.h').write_text('#define IRAM_ATTR\nusing intr_handle_t = void*;\n')
    with (root / 'rust/BoardConfig.h').open('a') as f:
        f.write('namespace BoardConfig { inline bool usesUc8279dBandPath() { return true; } }\n')
    actual = subprocess.check_output([compile_test(root / 'rust', SOURCE, MACROS + ['CONFIG_IDF_TARGET_ESP32C3=1'])])
    if actual != expected:
        for i, (a, b) in enumerate(zip(actual.splitlines(), expected.splitlines())):
            if a != b:
                raise AssertionError(f'line {i + 1}: Rust {a[:100]} vs native {b[:100]}')
        raise AssertionError(f'trace lengths {len(actual)} vs {len(expected)}')
    print(f'X3 native traces matched ({len(actual)} bytes)')
