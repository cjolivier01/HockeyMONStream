"""The scripts here that import onnxruntime switch its telemetry off first.

The interpreter's own onnxruntime package (1.30 and later) makes its event client when it is imported, and
ORT_DISABLE_TELEMETRY=1 in the environment before that import leaves the client unmade
(docs/user-storage.md). A script that imports the package therefore sets the variable itself, as a statement
of its own module with nothing but standard-library imports before it, so that no import of the script's,
direct or through another package, comes first. This reads the sources; it imports none of them.
"""

import ast
import re
import sys
import unittest
from pathlib import Path

# One line a script that imports onnxruntime.
SWITCHED = (
    "compare_hockey_appearance.py",
    "compare_superpoint_matcher_onnx.py",
    "export_dinov2_appearance.py",
    "export_rink_landmarks_onnx.py",
    "export_scoreboard_model.py",
    "prepare_player_models.py",
    "prepare_recording_int8.py",
    "quantize_detector_onnx.py",
    "quantize_detector_onnx_test.py",
)

# One line a shell script that runs a Python command which imports it.
SWITCHED_COMMANDS = ("create_player_model_export_env.sh",)

SCRIPTS = Path(__file__).parent
SWITCH = 'os.environ["ORT_DISABLE_TELEMETRY"] = "1"\n'


def imported_roots(node):
    """The top-level packages an import statement names."""
    if isinstance(node, ast.Import):
        return {alias.name.split(".")[0] for alias in node.names}
    if isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
        return {node.module.split(".")[0]}
    return set()


def imports_runtime(tree):
    return any("onnxruntime" in imported_roots(node) for node in ast.walk(tree))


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
    def test_the_listed_scripts_are_the_ones_that_import_the_runtime(self):
        importers = sorted(
            path.name for path in SCRIPTS.glob("*.py") if imports_runtime(ast.parse(path.read_text()))
        )
        self.assertEqual(importers, sorted(SWITCHED))

    def test_each_script_sets_the_switch_before_anything_but_the_standard_library(self):
        for name in SWITCHED:
            with self.subTest(script=name):
                self.assertIsNone(switched_first((SCRIPTS / name).read_text()))

    def test_a_shell_script_sets_the_switch_on_a_command_that_imports_the_runtime(self):
        imports = re.compile(r"python.*\bimport\b[^;\n]*\bonnxruntime\b")
        commands = [
            (path.name, line.strip())
            for path in sorted(SCRIPTS.glob("*.sh"))
            for line in path.read_text().splitlines()
            if imports.search(line) and not line.lstrip().startswith("#")
        ]
        self.assertEqual([name for name, _ in commands], list(SWITCHED_COMMANDS))
        for name, command in commands:
            with self.subTest(script=name):
                self.assertTrue(command.startswith("ORT_DISABLE_TELEMETRY=1 "), command)

    def test_what_the_check_takes(self):
        self.assertIsNone(switched_first('"""A script."""\nfrom __future__ import annotations\nimport os\n' + SWITCH))
        self.assertIsNone(switched_first("import os\nfrom pathlib import Path\n" + SWITCH + "import onnxruntime\n"))

    def test_what_the_check_refuses(self):
        refused = {
            "a package before the switch": "import os\nimport numpy\n" + SWITCH,
            "the runtime before the switch": "import os\nimport onnxruntime\n" + SWITCH,
            "a module of the scripts' own before the switch": "import os\nfrom scripts import quantizer\n" + SWITCH,
            "the switch inside a function": "import os\ndef main():\n    " + SWITCH,
            "a statement before the switch": "import os\nvalue = compute()\n" + SWITCH,
            "another value": 'import os\nos.environ["ORT_DISABLE_TELEMETRY"] = "0"\n',
            "a value that gives way to the environment": (
                'import os\nos.environ.setdefault("ORT_DISABLE_TELEMETRY", "1")\n'
            ),
            "another variable": 'import os\nos.environ["ORT_TELEMETRY"] = "1"\n',
            "no switch": "import os\nimport onnxruntime\n",
        }
        for what, source in refused.items():
            with self.subTest(what=what):
                self.assertIsNotNone(switched_first(source))

    def test_an_import_inside_a_function_or_of_a_submodule_counts(self):
        self.assertTrue(imports_runtime(ast.parse("def run():\n    import onnxruntime as ort\n")))
        self.assertTrue(imports_runtime(ast.parse("from onnxruntime.quantization import quantize_static\n")))
        guarded = "try:\n    import cv2, onnxruntime\nexcept ImportError:\n    pass\n"
        self.assertTrue(imports_runtime(ast.parse(guarded)))
        self.assertFalse(imports_runtime(ast.parse("import onnx\nfrom . import onnxruntime\nname = 'onnxruntime'\n")))


if __name__ == "__main__":
    unittest.main()
