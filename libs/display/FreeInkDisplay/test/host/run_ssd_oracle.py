#!/usr/bin/env python3
"""Compare D11–D15 with FreeInk f588436f2. Set FREEINK_SSD_NATIVE to its
FreeInkDisplay directory to also rebuild and compare the native traces."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from run_picco import prepare_panel
from rust_host import HERE, compile_test

PROFILES = {
    "XteinkX4": ("X4", ["1677"]),
    "XteinkX4Pro": ("X4PRO", ["1677"]),
    "XteinkX4Classic": ("X4CLASSIC", ["1677"]),
    "WsEpaper397": ("WS397", ["1677"]),
    "OnePage": ("ONEPAGE", ["1677"]),
    "MetalioEInk4": ("METALIO_EINK4", ["1677"]),
    "Sticky": ("STICKY", ["1677", "2677"]),
    "Picco": ("PICCO", ["yrd", "depg", "opm", "unknown", "2677"]),
}
SOURCE = HERE / "test_ssd_oracle.cpp"


def build(root, board, device, native=None):
    prepare_panel(root)
    flags = ["FREEINK_SSD_ORACLE=1", "FREEINK_DEVICE_" + device + "=1", "FREEINK_TEST_BOARD=" + board]
    if device != "X4":
        flags.append("BOARD_HAS_PSRAM=1")
    if not native:
        return compile_test(root, SOURCE, flags)
    for name in ("driver", "lut"):
        shutil.copytree(Path(native) / "src" / name, root / "src" / name, dirs_exist_ok=True)
    shutil.copytree(Path(native) / "include", root / "include", dirs_exist_ok=True)
    # The fork permits only PSRAM for turn history. Simulate failure of
    # upstream's second allocation too, so both drivers see no baseline.
    driver = root / "src/driver/Ssd1677Driver.cpp"
    fallback = "if (!_turnPrev) _turnPrev = static_cast<uint8_t*>(malloc(_bufferSize));"
    source = driver.read_text()
    assert source.count(fallback) == 1
    driver.write_text(source.replace(fallback, ""))
    exe = root / "native"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-DARDUINO=1",
                    *["-D" + flag for flag in flags], "-I" + str(root), "-I" + str(root / "include"),
                    str(SOURCE), str(root / "src/driver/Ssd1677Driver.cpp"),
                    str(root / "src/driver/Ssd2677Driver.cpp"), "-o", str(exe)], check=True)
    return exe


def compare():
    native = os.environ.get("FREEINK_SSD_NATIVE")
    expected = json.loads((HERE / "ssd_native.json").read_text())
    with tempfile.TemporaryDirectory(prefix="ssd-oracle-") as directory:
        root = Path(directory)
        for board, (device, panels) in PROFILES.items():
            ref = build(root / "ref", board, device, native) if native else None
            rust = build(root / "rust", board, device)
            for panel in panels:
                for history in ("normal", "oom"):
                    key = f"{board}/{panel}/{history}"
                    actual = subprocess.check_output([rust, panel, history])
                    if ref:
                        oracle = subprocess.check_output([ref, panel, history])
                        if oracle != actual:
                            first = next((i for i, pair in enumerate(zip(oracle, actual))
                                          if pair[0] != pair[1]), min(len(actual), len(oracle)))
                            raise AssertionError(f"{key} byte {first}: expected {oracle[first:first+16].hex()}, "
                                                 f"got {actual[first:first+16].hex()}")
                    if [len(actual), hashlib.sha256(actual).hexdigest()] != expected[key]:
                        raise AssertionError(f"{key} differs from f588436f2")
                    print(f"PASS {key} {len(actual)} bytes")


if __name__ == "__main__":
    compare()
