#!/usr/bin/env python3
"""Run the uc8253_power recording-bus assertions through Rust."""
import os
from pathlib import Path
import subprocess
import tempfile
from rust_host import HERE, prepare, compile_test, check_trace
with tempfile.TemporaryDirectory(prefix="freeink-uc8253_power-") as directory:
    root=Path(directory)
    prepare(root)
    exe = compile_test(root, HERE / 'test_uc8253_power.cpp',
                       ['FREEINK_DEVICE_X3=1', 'FREEINK_TEST_C3_TIMING=1'])
    trace = root / 'uc8253.trace'
    subprocess.run([str(exe)], env={**os.environ, 'FREEINK_RECORD_TRACE': str(trace)}, check=True)
    # UC8253 native trace at ebbd3f59a with differential Half after cleanup.
    check_trace(trace, 7494069, 'e22bedaead81aa87e93c76647ef9f89c8ede8c4f45a17ffd6a3a1fad1a4f3d14')
