"""Load a relocated plugin in a fresh host with its own GStreamer registry."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as directory:
    stage = Path(directory)
    host, plugin, *batch = map(Path, sys.argv[1:])
    # Keep the host's ordinary Bazel runfiles layout. Relocate the plugin and
    # batch library so their original relative runpaths cannot supply dsbase.
    files = [shutil.copy2(path, stage / path.name) for path in (plugin, *batch)]
    env = dict(os.environ)
    env.update(GST_REGISTRY_1_0=str(stage / "registry.bin"),
               GST_PLUGIN_SYSTEM_PATH_1_0="", GST_PLUGIN_PATH_1_0="")
    paths = [str(stage)] + [path for path in env.get("LD_LIBRARY_PATH", "").split(":") if path]
    env["LD_LIBRARY_PATH"] = ":".join(paths)
    subprocess.run([host.resolve(), *files], env=env, check=True)
