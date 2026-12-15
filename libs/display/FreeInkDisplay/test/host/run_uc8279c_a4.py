#!/usr/bin/env python3
"""Compare full A4 transactions and wait positions with SDK f588436f2."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile

from rust_host import HERE, check_trace, prepare, compile_test

with tempfile.TemporaryDirectory(prefix="freeink-uc8279c-a4-") as directory:
    root = Path(directory)
    prepare(root)
    exe = compile_test(root, HERE / "test_uc8279c_a4.cpp", ["FREEINK_DEVICE_EEGO_A4=1", "BOARD_HAS_PSRAM=1"])
    for failed_buffer in (1, 2):
        trace = root / f"a4-{failed_buffer}.trace"
        subprocess.run([exe, str(failed_buffer)], check=True,
                       env=dict(os.environ, FREEINK_RECORD_TRACE=str(trace), FREEINK_TRACE_TIMING="1"))
        check_trace(trace, 19086720, 'b8a9bf2f3353acfae21602ed6fb96e32f186b96d95ff81dcea60132819568b05')

    shutil.copy2(HERE / "a4_nvs.h", root / "nvs.h")
    subprocess.run([os.getenv("CXX", "c++"), "-std=c++20", "-DARDUINO=1", "-DFREEINK_DEVICE_EEGO_A4=1",
                    "-I" + str(root), "-I" + str(root / "src"), "-I" + str(root / "include"),
                    str(HERE / "test_a4_vcom.cpp"), str(root / "src/driver/UcVcom.cpp"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
