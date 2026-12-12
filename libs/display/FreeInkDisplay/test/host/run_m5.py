#!/usr/bin/env python3
"""ED2208 and IT8951 against the ebbd3f59a native recording."""
import os
from pathlib import Path
import subprocess
import tempfile

from rust_host import HERE, check_trace, prepare

with tempfile.TemporaryDirectory(prefix="freeink-m5-") as directory:
    root = Path(directory)
    prepare(root)
    exe = root / "test"
    driver = root / "src/driver"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-DFREEINK_TEST_M5=1",
        "-DFREEINK_DEVICE_M5PAPER=1",
        "-I" + str(HERE / "m5_stubs"), "-I" + str(root), "-I" + str(root / "src"),
        str(HERE / "test_m5.cpp"), str(driver / "Ed2208M5Driver.cpp"),
        str(driver / "It8951Driver.cpp"), "-o", str(exe),
    ], check=True)
    trace = root / "m5.trace"
    subprocess.run([exe], check=True, env=dict(os.environ, FREEINK_RECORD_TRACE=str(trace), FREEINK_TRACE_TIMING="1"))
    check_trace(trace, 1801117, '182a3c91dc17b48975cacbe7d81945827f06c47a0ec5e5515180257cd43492e0')
