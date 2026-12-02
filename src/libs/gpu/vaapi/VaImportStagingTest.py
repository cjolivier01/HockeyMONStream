"""The relocated module must import the staged VA library by its ABI name."""
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def load_module(module, library):
    consumer = ctypes.CDLL(str(module))
    consumer.change_to_per_use.restype = ctypes.c_bool
    if not consumer.change_to_per_use():
        raise RuntimeError("the staged consumer could not configure VA import")

    mapped = set()
    for line in Path("/proc/self/maps").read_text().splitlines():
        fields = line.split(maxsplit=5)
        if len(fields) == 6 and Path(fields[5]).name.startswith("libhstream_va_import.so"):
            mapped.add((fields[3], int(fields[4])))
    st = library.stat()
    if mapped != {(f"{os.major(st.st_dev):02x}:{os.minor(st.st_dev):02x}", st.st_ino)}:
        raise RuntimeError(f"expected only the staged VA import library, got {mapped}")


if sys.argv[1] == "--load":
    load_module(Path(sys.argv[2]), Path(sys.argv[3]))
else:
    with tempfile.TemporaryDirectory() as directory:
        stage = Path(directory)
        module, library = [Path(shutil.copy2(path, stage)) for path in sys.argv[1:]]
        dependencies = subprocess.check_output(["readelf", "-d", module], text=True)
        if f"Shared library: [{library.name}]" not in dependencies:
            raise RuntimeError(f"missing DT_NEEDED for {library.name}")
        env = dict(os.environ)
        env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, [str(stage), env.get("LD_LIBRARY_PATH")]))
        subprocess.run([sys.executable, __file__, "--load", module, library], env=env, check=True)
