#!/usr/bin/env python3
"""Run the EuropaPlay exporters in Blender's background mode."""

import os
from pathlib import Path
import shutil
import sys


def executable():
    requested = os.environ.get("BLENDER")
    found = shutil.which(requested or "blender")
    if found:
        return found
    if requested:
        sys.exit(f"Cannot run BLENDER={requested}")
    if sys.platform == "darwin":
        local = Path(__file__).resolve().parents[1] / "install/blender"
        folders = (local, Path("/Applications"), Path.home() / "Applications")
        for pattern in ("Blender.app", "Blender*.app"):
            for folder in folders:
                for app in sorted(folder.glob(pattern), reverse=True):
                    for name in ("Blender", "blender"):
                        found = shutil.which(str(app / "Contents" / "MacOS" / name))
                        if found:
                            return found
    sys.exit("Blender was not found. Set BLENDER to its executable path.")


if __name__ == "__main__":
    program = executable()
    os.execv(program, [program, "-b", "--factory-startup",
                       "--disable-autoexec", *sys.argv[1:]])
