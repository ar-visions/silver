"""Compile the visibility shaders with the game's Trinity library."""

import ctypes
import os
from pathlib import Path
import struct
import sys
import tempfile


def compile_shaders(library):
    compile_glsl = ctypes.CDLL(library).trinity_glsl_to_spv
    compile_glsl.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
    here = Path(__file__).resolve().parent
    game = here.parents[1] / "europaplay" / "rgnv"
    files = [here / name for name in ("face.vert", "id.frag", "mark.comp",
                                      "select.comp", "expand.comp", "compare.comp")]
    files += [game / name for name in ("reduce.comp", "test.comp", "scan.comp")]
    with tempfile.NamedTemporaryFile(dir=".", suffix=".spv") as binary, \
            open("visibility-shaders.hpp", "w") as header:
        print("namespace spirv {", file=header)
        for src in files:
            if compile_glsl(os.fsencode(src), os.fsencode(binary.name)):
                sys.exit(f"Trinity could not compile {src}")
            code = Path(binary.name).read_bytes()
            if not code or len(code) % 4:
                sys.exit(f"Invalid shader output for {src}")
            words = struct.iter_unpack("<I", code)
            print(f"constexpr uint32_t {src.stem}[] = {{", file=header)
            print(",".join(str(n) for n, in words), file=header)
            print("};", file=header)
        print("}", file=header)


if __name__ == "__main__":
    compile_shaders(sys.argv[1])
