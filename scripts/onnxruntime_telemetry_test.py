"""The Python files here that load onnxruntime switch its telemetry off first.

The interpreter's own onnxruntime package (1.30 and later) makes its event client when it is imported, and
ORT_DISABLE_TELEMETRY=1 in the environment before that import leaves the client unmade
(docs/user-storage.md). A script loads the package by importing it, or by importing a package that imports
it: LOADS_RUNTIME names the packages that can. A script that imports one of them therefore sets the variable
itself, as a statement of its own module with nothing but standard-library imports before it, so that no
import of the script's, direct or through another package, comes first. This reads the sources; it imports
none of them, and it knows a package that loads the runtime by that list alone.
"""

import ast
import re
import sys
import unittest
from pathlib import Path

# The packages an import of which can load onnxruntime where it is installed. kornia, lightglue, mmcv, mmdet,
# mmpose and mmaction were seen to, in a model-preparation environment (Python 3.14, kornia 0.8.3, mmcv 2.2.0,
# the PyPI onnxruntime 1.30.0) with the client left on and no network: the import left the client's store
# under the home.
#   kornia        0.8.3 imports onnxruntime for its LightGlue ONNX module
#   lightglue     imports kornia
#   mmcv          that environment's build imports kornia; mmdet, mmpose and mmaction import mmcv
#   torchmetrics  read, not run: 1.9.0 imports onnxruntime where librosa and requests are installed too;
#                 pytorch_lightning 2.6.1 imports torchmetrics, and the strhub modules the scripts import
#                 import pytorch_lightning
# A package that is found to load it joins this list, and the files that import it the lists below.
LOADS_RUNTIME = (
    "onnxruntime",
    "kornia",
    "lightglue",
    "mmaction",
    "mmcv",
    "mmdet",
    "mmpose",
    "pytorch_lightning",
    "strhub",
    "torchmetrics",
)

# One line a script that imports one of them.
SWITCHED = (
    "compare_hockey_appearance.py",
    "compare_superpoint_matcher_onnx.py",
    "export_dedode_lightglue_onnx.py",
    "export_dinov2_appearance.py",
    "export_hm_yolov8_onnx.py",
    "export_rink_landmarks_onnx.py",
    "export_scoreboard_model.py",
    "export_shift_number_reader.py",
    "prepare_player_jersey_fixture.py",
    "prepare_player_models.py",
    "prepare_player_pose_fixture.py",
    "prepare_recording_int8.py",
    "quantize_detector_onnx.py",
    "quantize_detector_onnx_test.py",
    "shift_reader_fixtures.py",
)

# One line a Python file of another directory that imports one of them, from the repository's root. This test
# does not look for such files: it holds the ones named here.
SWITCHED_ELSEWHERE = ("src/libs/stitching/CalibrationParityReference.py",)

# One line for each line of a shell script that command_loads_runtime takes: a line that names python and
# holds, after that, an import statement of one of them. So the rule sees a command whose interpreter and
# Python text stand on one line, the interpreter first and under a name that holds "python". It does not look
# for Python text on another line, a module run with -m, or an import made without an import statement.
SWITCHED_COMMANDS = (
    "create_player_model_export_env.sh",
    "create_player_model_export_env.sh",
)

SCRIPTS = Path(__file__).parent
SWITCH = 'os.environ["ORT_DISABLE_TELEMETRY"] = "1"\n'


def imported_roots(node):
    """The top-level packages an import statement names."""
    if isinstance(node, ast.Import):
        return {alias.name.split(".")[0] for alias in node.names}
    if isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
        return {node.module.split(".")[0]}
    return set()


def loads_runtime(tree):
    """Whether an import statement anywhere in the tree names onnxruntime or a package that can load it."""
    return any(imported_roots(node) & set(LOADS_RUNTIME) for node in ast.walk(tree))


def command_loads_runtime(line):
    """Whether a line of a shell script, a comment apart, names python and holds after that an import statement
    of one of them, in either form: the word import with the package's name before the next semicolon, or the
    word from, the package or a module of it right after, and then the word import."""
    if line.lstrip().startswith("#"):
        return False
    names = "|".join(re.escape(name) for name in LOADS_RUNTIME)
    plain = r"\bimport\b[^;\n]*\b(?:%s)\b" % names
    named_from = r"\bfrom\s+(?:%s)(?:\s*\.\s*\w+)*\s+import\b" % names
    return bool(re.search(r"python.*(?:%s|%s)" % (plain, named_from), line))


def is_switch(node):
    """os.environ["ORT_DISABLE_TELEMETRY"] = "1", and no other spelling: one that keeps a value already in the
    environment would respect a wish to keep the client on."""
    if not isinstance(node, ast.Assign) or len(node.targets) != 1:
        return False
    target = node.targets[0]
    return (
        isinstance(target, ast.Subscript)
        and isinstance(target.value, ast.Attribute)
        and isinstance(target.value.value, ast.Name)
        and target.value.value.id == "os"
        and target.value.attr == "environ"
        and isinstance(target.slice, ast.Constant)
        and target.slice.value == "ORT_DISABLE_TELEMETRY"
        and isinstance(node.value, ast.Constant)
        and node.value.value == "1"
    )


def switched_first(source):
    """Why the source does not set the switch before anything but standard-library imports; None when it does."""
    standard = sys.stdlib_module_names | {"__future__"}
    for index, node in enumerate(ast.parse(source).body):
        if is_switch(node):
            return None
        if index == 0 and isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant):
            continue  # the module's docstring
        roots = imported_roots(node)
        if isinstance(node, (ast.Import, ast.ImportFrom)) and roots and roots <= standard:
            continue
        return "line %d comes before the switch and is not a standard-library import" % node.lineno
    return "no statement of the module sets the switch"


class SwitchTest(unittest.TestCase):
    def test_the_listed_scripts_are_the_ones_that_load_the_runtime(self):
        loaders = sorted(path.name for path in SCRIPTS.glob("*.py") if loads_runtime(ast.parse(path.read_text())))
        self.assertEqual(loaders, sorted(SWITCHED))

    def test_each_script_sets_the_switch_before_anything_but_the_standard_library(self):
        for name in SWITCHED:
            with self.subTest(script=name):
                self.assertIsNone(switched_first((SCRIPTS / name).read_text()))

    def test_a_listed_file_of_another_directory_loads_the_runtime_and_sets_the_switch_the_same_way(self):
        for name in SWITCHED_ELSEWHERE:
            with self.subTest(file=name):
                source = (SCRIPTS.parent / name).read_text()
                self.assertTrue(loads_runtime(ast.parse(source)))
                self.assertIsNone(switched_first(source))

    def test_a_shell_script_sets_the_switch_on_a_command_that_loads_the_runtime(self):
        commands = [
            (path.name, line.strip())
            for path in sorted(SCRIPTS.glob("*.sh"))
            for line in path.read_text().splitlines()
            if command_loads_runtime(line)
        ]
        self.assertEqual([name for name, _ in commands], list(SWITCHED_COMMANDS))
        for name, command in commands:
            with self.subTest(script=name):
                self.assertTrue(command.startswith("ORT_DISABLE_TELEMETRY=1 "), command)

    def test_what_the_check_takes(self):
        self.assertIsNone(switched_first('"""A script."""\nfrom __future__ import annotations\nimport os\n' + SWITCH))
        self.assertIsNone(switched_first("import os\nfrom pathlib import Path\n" + SWITCH + "import onnxruntime\n"))
        self.assertIsNone(switched_first("import os\n" + SWITCH + "def main():\n    from mmdet.apis import x\n"))

    def test_what_the_check_refuses(self):
        refused = {
            "a package before the switch": "import os\nimport numpy\n" + SWITCH,
            "the runtime before the switch": "import os\nimport onnxruntime\n" + SWITCH,
            "a package that loads the runtime before the switch": "import os\nimport kornia\n" + SWITCH,
            "a module of the scripts' own before the switch": "import os\nfrom scripts import quantizer\n" + SWITCH,
            "the switch inside a function": "import os\ndef main():\n    " + SWITCH,
            "a statement before the switch": "import os\nvalue = compute()\n" + SWITCH,
            "another value": 'import os\nos.environ["ORT_DISABLE_TELEMETRY"] = "0"\n',
            "a value that gives way to the environment": (
                'import os\nos.environ.setdefault("ORT_DISABLE_TELEMETRY", "1")\n'
            ),
            "another variable": 'import os\nos.environ["ORT_TELEMETRY"] = "1"\n',
            "no switch": "import os\nimport onnxruntime\n",
            "no switch before a package that loads the runtime": "def main():\n    from mmdet.apis import x\n",
        }
        for what, source in refused.items():
            with self.subTest(what=what):
                self.assertIsNotNone(switched_first(source))

    def test_an_import_inside_a_function_or_of_a_submodule_counts(self):
        self.assertTrue(loads_runtime(ast.parse("def run():\n    import onnxruntime as ort\n")))
        self.assertTrue(loads_runtime(ast.parse("from onnxruntime.quantization import quantize_static\n")))
        guarded = "try:\n    import cv2, onnxruntime\nexcept ImportError:\n    pass\n"
        self.assertTrue(loads_runtime(ast.parse(guarded)))
        self.assertFalse(loads_runtime(ast.parse("import onnx\nfrom . import onnxruntime\nname = 'onnxruntime'\n")))

    def test_an_import_of_a_package_that_loads_the_runtime_counts(self):
        statements = (
            "import kornia.feature as KF",
            "from lightglue import LightGlue",
            "import mmaction",
            "import torch, torchvision, mmcv",
            "def main():\n    from mmdet.apis import init_detector",
            "from mmpose.codecs import SimCCLabel",
            "import pytorch_lightning as pl",
            "def main():\n    from strhub.data.module import SceneTextDataModule",
            "from torchmetrics import Metric",
        )
        for statement in statements:
            with self.subTest(statement=statement):
                self.assertTrue(loads_runtime(ast.parse(statement + "\n")))
        # One statement a package of the list, and onnxruntime itself in the case above.
        self.assertEqual(len(statements) + 1, len(LOADS_RUNTIME))
        quiet = "import numpy\nimport torch\nimport mmengine\nfrom transformers import AutoModel\nname = 'kornia'\n"
        self.assertFalse(loads_runtime(ast.parse(quiet)))
        self.assertFalse(loads_runtime(ast.parse("import kornia_rs\nimport mmcv_lite\nfrom . import mmdet\n")))

    def test_what_counts_as_a_command_that_loads_the_runtime(self):
        self.assertTrue(command_loads_runtime("python3 -c 'import onnxruntime'"))
        self.assertTrue(command_loads_runtime('"$base_python" -c \'import torch, torchvision, mmcv; print(mmcv)\''))
        self.assertTrue(command_loads_runtime('ORT_DISABLE_TELEMETRY=1 "$env/bin/python" -c "import kornia"'))
        self.assertFalse(command_loads_runtime("python3 -c 'import yaml'"))
        self.assertFalse(command_loads_runtime("python3 -c 'import torch; print(\"kornia\")'"))
        self.assertFalse(command_loads_runtime("# python3 -c 'import onnxruntime'"))
        self.assertFalse(command_loads_runtime("pip install onnxruntime"))

    def test_a_command_that_imports_from_the_package_counts(self):
        self.assertTrue(command_loads_runtime("python3 -c 'from onnxruntime import InferenceSession'"))
        self.assertTrue(command_loads_runtime('"$base_python" -c \'from mmdet.apis import init_detector; print(1)\''))
        self.assertTrue(command_loads_runtime("python3 -c 'import torch; from strhub.data.module import Module'"))
        self.assertTrue(command_loads_runtime('python3 -c "from kornia . feature import LightGlue"'))
        self.assertFalse(command_loads_runtime("python3 -c 'from yaml import safe_load'"))
        self.assertFalse(command_loads_runtime("python3 -c 'from mmdet_extra import tool'"))
        self.assertFalse(command_loads_runtime("python3 -c 'from .mmdet import tool'"))
        self.assertFalse(command_loads_runtime("python3 -c 'print(\"a word from kornia on import\")'"))
        self.assertFalse(command_loads_runtime("# python3 -c 'from onnxruntime import InferenceSession'"))

    def test_a_command_counts_for_each_package_in_each_form_of_the_statement(self):
        forms = (
            "import %s",
            "import os, %s",
            "import %s.part as part",
            "from %s import part",
            "from %s.part import piece",
        )
        for name in LOADS_RUNTIME:
            for form in forms:
                command = "python3 -c '%s; print(1)'" % (form % name)
                with self.subTest(command=command):
                    self.assertTrue(command_loads_runtime(command))


if __name__ == "__main__":
    unittest.main()
