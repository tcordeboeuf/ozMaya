"""
run_tests.py - The standalone tests of ozMaya (no Maya needed to run them): test_oz_draw_renderer of the 2026 build.

    python tools/run_tests.py [--build cpp/build/build.2026] [--long N]

Returns non-zero when a test fails or its executable is missing (python cpp/build.py --maya-version 2026 makes it).
"""
import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", default=os.path.join(ROOT, "cpp", "build", "build.2026"))
    parser.add_argument("--long", type=int, default=0, help="test_oz_draw_renderer --long N")
    options = parser.parse_args()
    exe = os.path.join(options.build, "tests", "Release", "test_oz_draw_renderer.exe")
    if not os.path.isfile(exe):
        print("missing %s (python cpp/build.py --maya-version 2026)" % exe)
        return 1
    rc = subprocess.call([exe] + (["--long", str(options.long)] if options.long else []))
    print("test_oz_draw_renderer", "PASS" if rc == 0 else "FAIL")
    return 1 if rc else 0


if __name__ == "__main__":
    sys.exit(main())
