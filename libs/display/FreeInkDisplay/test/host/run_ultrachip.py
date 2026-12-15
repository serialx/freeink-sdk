#!/usr/bin/env python3
"""Compare D05–D10 with the native f588436f2 drivers, using identical bus and NVS stubs."""
from hashlib import sha256
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
from rust_host import HERE, prepare, compile_test

# Set FREEINK_NATIVE_DISPLAY to an exported f588436f2 FreeInkDisplay directory
# to repeat the live comparison. The default lane uses its frozen trace hashes.
native = os.getenv('FREEINK_NATIVE_DISPLAY')
failures = []
expected = {
    '8179-pro': '32136fe2447edc968c6c2f33e919deb918a6530f520b21dee43f440607652869',
    '02-pro': 'a9fb00ac115d7cd5a82b593692cfeced8a3f0f209dc27794e84a1df9ed3ef922',
    '03-pro': 'a9fb00ac115d7cd5a82b593692cfeced8a3f0f209dc27794e84a1df9ed3ef922',
    '67-pro': 'a9fb00ac115d7cd5a82b593692cfeced8a3f0f209dc27794e84a1df9ed3ef922',
    '68-pro': 'c5c4befffa0e05c11c1dfa79751578dade696f795772ee840bdf37070e91023f',
    '69-pro': 'a9fb00ac115d7cd5a82b593692cfeced8a3f0f209dc27794e84a1df9ed3ef922',
    '41-pro': 'e341ab0bf2206c5636a4c1cff892a737784622d3ee16bb7354c2d4208f6c99a9',
    '8179-failed': 'adc66e63c0c00d80d500fac23a75c5dc67ba033afea76f5ef80f37e56e4f1f2b',
    '68-failed': '127234451b56b144e1f155e09e36a7c82d1ae7994d503f7e25e7af2977efb1cd',
    '8179-classic': 'b29d2c87ca248c87017477e5a2baa74b4221a99776ada3ac9f7076613fe821a3',
    '68-classic': '1e2fcd138d8a276d4330a544b079703b6bd32e76507fbd32b5c89aedfac75fdb',
    '8179-c3': 'af457f6aac77fa6743b1892da09cdae36d48ab654cd9cdb9593f7d7ddd93f220',
    '68-c3': 'cd093c4de41d5e2f36ae89d1877feee3e59ce3c39746edcd4beea575d0fd2e25',
    'a4-a4': '2f245c71fdbff43a5eb241787faafca6ef273fec650a9baaf3c059ea97e9dd0e',
}
groups = [
    (['FREEINK_DEVICE_X4PRO=1', 'BOARD_HAS_PSRAM=1'],
     [(panel, 'pro') for panel in ('8179', '02', '03', '67', '68', '69', '41')]
     + [('8179', 'failed'), ('68', 'failed')]),
    (['FREEINK_DEVICE_X4CLASSIC=1', 'BOARD_HAS_PSRAM=1'], [('8179', 'classic'), ('68', 'classic')]),
    (['FREEINK_DEVICE_X4=1'], [('8179', 'c3'), ('68', 'c3')]),
    (['FREEINK_DEVICE_EEGO_A4=1', 'BOARD_HAS_PSRAM=1', 'TEST_A4'], [('a4', 'a4')]),
]

with tempfile.TemporaryDirectory(prefix='ultrachip-') as directory:
    root = Path(directory)
    prepare(root)
    source = HERE / 'test_ultrachip.cpp'
    if native:
        ref = root / 'native'
        prepare(ref)
        for folder in ('driver', 'lut'):
            shutil.copytree(Path(native) / 'src' / folder, ref / 'src' / folder, dirs_exist_ok=True)
    for flags, cases in groups:
        # C3 retains the ebbd3f59a sequence until the band driver port.
        compare_native = native and 'FREEINK_DEVICE_X4=1' not in flags
        flags = flags + ['FREEINK_TEST_X4_TRACE=1']
        if compare_native:
            drivers = ['Uc8279cA4'] if 'TEST_A4' in flags else ['Uc8179', 'Uc8279X4']
            oracle = ref / 'oracle'
            subprocess.run([os.getenv('CXX', 'c++'), '-std=c++20', '-DARDUINO=1',
                            *['-D' + f for f in flags], '-I' + str(ref), '-I' + str(ref / 'include'),
                            str(source), str(ref / 'src/driver/UcVcom.cpp'),
                            *[str(ref / f'src/driver/{d}Driver.cpp') for d in drivers],
                            '-o', str(oracle)], check=True)
        references = {}
        if compare_native:
            for case in cases:
                reference = subprocess.check_output([oracle, *case])
                references[case] = reference
                print('-'.join(case), len(reference), sha256(reference).hexdigest(), flush=True)
        exe = compile_test(root, source, flags, bands='FREEINK_DEVICE_X4=1' in flags)
        for case in cases:
            key = '-'.join(case)
            try:
                actual = subprocess.check_output([exe, *case])
            except subprocess.CalledProcessError:
                failures.append(key)
                continue
            if compare_native:
                reference = references[case]
            if compare_native and actual != reference:
                i = next((i for i, (a, b) in enumerate(zip(actual, reference)) if a != b),
                         min(len(actual), len(reference)))
                failures.append(f'{key} byte {i}: {actual[i:i+55]!r} vs native {reference[i:i+55]!r}')
                continue
            digest = sha256(actual).hexdigest()
            if not compare_native and digest != expected[key]:
                raise AssertionError(f'{key}: {digest} differs from native {expected[key]}')
            print(f'{key} matched {len(actual)} bytes', flush=True)

if failures:
    raise AssertionError("\n".join(failures))
