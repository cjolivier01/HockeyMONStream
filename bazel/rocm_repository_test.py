#!/usr/bin/env python3
"""Check the generated @hstream_rocm BUILD file against complete and partial SDKs.

The rule is Python-compatible Starlark and runs here directly against an isolated
repository context; the hipcc stub executes for real. Bazel's own evaluation of
the generated file is covered by an actual --config=rocm build.
"""

import os
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest


def fail(message):
    raise RuntimeError(message)


class Text(str):
    """A Starlark string. Only elems() is missing from Python's."""

    def elems(self):
        return list(self)

    def split(self, separator):
        return [Text(value) for value in str.split(self, separator)]

    def __getitem__(self, index):
        return Text(str.__getitem__(self, index))


def load_rule(filename):
    rule = {"fail": fail, "repository_rule": lambda **kwargs: kwargs, "struct": SimpleNamespace}
    exec(Path(__file__).with_name(filename).read_text(), rule)
    return rule


ROCM = load_rule("rocm_repository.bzl")


class RepoPath:
    def __init__(self, path):
        self.path = Path(path)

    def __str__(self):
        return str(self.path)

    @property
    def exists(self):
        return self.path.exists()


class Context:
    def __init__(self, repository, sdk):
        self.repository = repository
        self.os = SimpleNamespace(
            name="linux",
            environ={"ROCM_PATH": str(sdk), "HSTREAM_AMDGPU_TARGETS": Text("gfx1200")},
        )

    def path(self, path):
        value = str(path)
        return RepoPath(Path(value) if Path(value).is_absolute() else self.repository / value)

    def execute(self, command, environment=None):
        result = subprocess.run(
            list(map(str, command)), capture_output=True, text=True,
            env={**os.environ, **(environment or {})},
        )
        return SimpleNamespace(return_code=result.returncode, stdout=result.stdout, stderr=result.stderr)

    def symlink(self, source, destination):
        path = self.path(destination).path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.symlink_to(str(source))

    def file(self, path, content, executable=False):
        target = self.path(path).path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content)
        if executable:
            target.chmod(0o755)


def sdk(root, *, hipcc=True, library=True, header=True):
    for directory in ("bin", "lib", "include/hip", "include/migraphx"):
        (root / directory).mkdir(parents=True, exist_ok=True)
    if hipcc:
        (root / "bin/hipcc").write_text("#!/bin/sh\necho 'HIP version: 6.4.43483'\n")
        (root / "bin/hipcc").chmod(0o755)
    (root / "lib/libamdhip64.so").touch()
    if library:
        (root / "lib/libmigraphx_c.so").touch()
    if header:
        (root / "include/migraphx/migraphx.hpp").touch()
    return root


class RocmRepositoryTest(unittest.TestCase):
    def generate(self, **contents):
        directory = tempfile.TemporaryDirectory(prefix="hstream-rocm-")
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        repository = root / "repository"
        repository.mkdir()
        ROCM["_impl"](Context(repository, sdk(root / "rocm", **contents)))
        return repository

    def missing_message(self, repository):
        module = {"fail": fail, "rule": lambda implementation: implementation}
        exec((repository / "migraphx_missing.bzl").read_text(), module)
        with self.assertRaises(RuntimeError) as raised:
            module["migraphx_missing"](None)
        return str(raised.exception)

    def test_complete_sdk_imports_migraphx(self):
        repository = self.generate()
        build = (repository / "BUILD.bazel").read_text()
        self.assertIn('cc_import(name = "migraphx_c", shared_library = "lib/libmigraphx_c.so")', build)
        self.assertIn('name = "migraphx"', build)
        self.assertNotIn("migraphx_missing", build)
        self.assertFalse((repository / "migraphx_missing.bzl").exists())

    def test_missing_migraphx_keeps_the_hip_targets(self):
        repository = self.generate(library=False, header=False)
        build = (repository / "BUILD.bazel").read_text()
        self.assertIn('cc_import(name = "amdhip64", shared_library = "lib/libamdhip64.so")', build)
        self.assertIn('name = "runtime"', build)
        self.assertIn('migraphx_missing(name = "migraphx")', build)
        self.assertIn('migraphx_missing(name = "migraphx_c")', build)
        self.assertNotIn("cc_import(name = \"migraphx_c\"", build)

    def test_missing_migraphx_loads_before_the_package_statement(self):
        build = (self.generate(library=False, header=False) / "BUILD.bazel").read_text()
        self.assertTrue(build.startswith('load(":migraphx_missing.bzl", "migraphx_missing")\n'))
        self.assertLess(build.index("load("), build.index("package("))

    def test_message_names_the_sdk_and_every_missing_file(self):
        message = self.missing_message(self.generate(library=False, header=False))
        self.assertIn("/rocm/lib/libmigraphx_c.so", message)
        self.assertIn("/rocm/include/migraphx/migraphx.hpp", message)
        self.assertIn("ROCM_PATH", message)

    def test_message_names_only_what_is_absent(self):
        message = self.missing_message(self.generate(header=False))
        self.assertIn("/rocm/include/migraphx/migraphx.hpp", message)
        self.assertNotIn("libmigraphx_c.so", message)
        message = self.missing_message(self.generate(library=False))
        self.assertIn("/rocm/lib/libmigraphx_c.so", message)
        self.assertNotIn("migraphx.hpp", message)

    def test_sdk_without_hipcc_fails_the_fetch(self):
        with self.assertRaises(RuntimeError) as raised:
            self.generate(hipcc=False)
        self.assertIn("hipcc", str(raised.exception))


if __name__ == "__main__":
    unittest.main()
