#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build Chimera: the MPC Plugin SDK's tools/build.py, then the GPL text into the plugin folder.

    python3 tools/build.py [SDK build.py options...]

The SDK is looked for in $SDK, then ../mpc-plugin-builder-sdk.
"""
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SDK = os.path.abspath(os.environ.get("SDK", os.path.join(ROOT, "..", "mpc-plugin-builder-sdk")))


def main():
    r = subprocess.run([sys.executable, os.path.join(SDK, "tools", "build.py"), ROOT] + sys.argv[1:])
    if r.returncode != 0:
        sys.exit(r.returncode)
    # the GPL text travels with the binary (in the installed folder and in packaged zips)
    folder = os.path.join(ROOT, "build", "Stephane Schmitz - VST - Chimera")
    if os.path.isdir(folder):
        shutil.copy2(os.path.join(ROOT, "LICENSE"), os.path.join(folder, "LICENSE"))


if __name__ == "__main__":
    main()
