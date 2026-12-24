#!/usr/bin/env python3
"""Check the generated @hstream_rocm BUILD file against unified and split SDKs, and the generated compiler wrapper.

The rule is Python-compatible Starlark and runs here directly against an isolated
repository context; the hipcc stub and the generated wrapper execute for real.
Bazel's own evaluation of the generated file is covered by an actual
--config=rocm build.
"""

import os
from pathlib import Path
import re
import shutil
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

    def __eq__(self, other):
        return isinstance(other, RepoPath) and self.path == other.path

    @property
    def exists(self):
        return self.path.exists()

    @property
    def realpath(self):
        return RepoPath(self.path.resolve())

    @property
    def dirname(self):
        return RepoPath(self.path.parent)

    @property
    def basename(self):
        return self.path.name

    def get_child(self, name):
        return RepoPath(self.path / name)


class Context:
    def __init__(self, repository, sdk, migraphx_path=None):
        self.repository = repository
        environ = {"ROCM_PATH": str(sdk), "HSTREAM_AMDGPU_TARGETS": Text("gfx1200")}
        if migraphx_path:
            environ["MIGRAPHX_PATH"] = str(migraphx_path)
        self.os = SimpleNamespace(name="linux", environ=environ)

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


def migraphx_files(prefix, *, library=True, header=True, nested=False):
    (prefix / "lib").mkdir(parents=True, exist_ok=True)
    (prefix / "include/migraphx").mkdir(parents=True, exist_ok=True)
    if library:
        (prefix / "lib/libmigraphx_c.so").touch()
    if header:
        (prefix / "include/migraphx/migraphx.hpp").touch()
    if nested:
        (prefix / "lib/migraphx/lib").mkdir(parents=True, exist_ok=True)
    return prefix


def unified_sdk(root, *, hipcc=True, trees=("hip", "hiprand", "nlohmann"), **migraphx):
    """One prefix holding HIP and, unless asked otherwise, MIGraphX.

    Its include directory holds HIP's header trees and one of another library the SDK bundles.
    """
    for directory in ("bin", "lib", *("include/" + tree for tree in trees)):
        (root / directory).mkdir(parents=True, exist_ok=True)
    if hipcc:
        # Asked for anything but its version, the stub prints what it was given, one argument a line.
        (root / "bin/hipcc").write_text(
            "#!/bin/sh\n"
            "if [ \"$1\" = --version ]; then echo 'HIP version: 6.4.43483'; exit; fi\n"
            "printf '%s\\n' \"HIP_PLATFORM=$HIP_PLATFORM\" \"$@\"\n")
        (root / "bin/hipcc").chmod(0o755)
    (root / "lib/libamdhip64.so").touch()
    migraphx_files(root, **migraphx)
    return root


def split_sdk(root, *, extras=True, **migraphx):
    """AMD's layout: /opt/rocm symlinks into core-N.N, MIGraphX in extras-N."""
    core = unified_sdk(root / "core-10.2", library=False, header=False)
    if extras:
        migraphx_files(root / "extras-10", **migraphx)
    prefix = root / "rocm"
    prefix.mkdir(parents=True, exist_ok=True)
    for directory in ("bin", "lib", "include"):
        (prefix / directory).symlink_to(core / directory)
    return prefix


class RocmRepositoryTest(unittest.TestCase):
    def generate(self, layout=unified_sdk, *, migraphx_path=None, name="rocm", repository="repository", **contents):
        directory = tempfile.TemporaryDirectory(prefix="hstream-rocm-")
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        repository = root / repository
        repository.mkdir()
        sdk = layout(root / name, **contents)
        prefix = migraphx_path and migraphx_files(root / migraphx_path)
        ROCM["_impl"](Context(repository, sdk, prefix))
        return repository

    def build(self, *args, **kwargs):
        return (self.generate(*args, **kwargs) / "BUILD.bazel").read_text()

    def compiler_arguments(self, wrapper, *arguments):
        """What a generated wrapper hands the SDK's hipcc, after the platform it exports."""
        result = subprocess.run([str(wrapper), *arguments], capture_output=True, text=True, check=True)
        return result.stdout.splitlines()

    def missing_message(self, repository):
        module = {"fail": fail, "rule": lambda implementation: implementation}
        exec((repository / "migraphx_missing.bzl").read_text(), module)
        with self.assertRaises(RuntimeError) as raised:
            module["migraphx_missing"](None)
        return str(raised.exception)

    def test_unified_sdk_imports_migraphx_from_its_own_tree(self):
        repository = self.generate()
        build = (repository / "BUILD.bazel").read_text()
        self.assertIn('cc_import(name = "migraphx_c", shared_library = "migraphx/lib/libmigraphx_c.so")', build)
        self.assertIn('includes = ["migraphx/include"]', build)
        self.assertNotIn("migraphx_missing", build)
        self.assertFalse((repository / "migraphx_missing.bzl").exists())
        self.assertTrue((repository / "migraphx/lib/libmigraphx_c.so").exists())

    def test_runtime_links_against_the_sdk_libraries(self):
        # Without the rpath-link the linker resolves libamdhip64's own
        # dependencies against /usr/lib, which can be an older HSA runtime.
        repository = self.generate()
        build = (repository / "BUILD.bazel").read_text()
        self.assertIn("-Wl,-rpath-link," + str(repository.parent / "rocm/lib"), build)
        self.assertIn("-Wl,-rpath," + str(repository.parent / "rocm/lib"), build)

    def test_wrapper_names_the_hip_headers_after_the_callers_arguments(self):
        # Clang by itself searches the SDK's include directory after /usr/include, where a
        # distribution's own HIP headers would be the ones a kernel includes.
        repository = self.generate()
        self.assertEqual(
            self.compiler_arguments(
                repository / "hipcc-wrapper", "-isystem", "dependency/include", "-DNAME=two words", "-c", "kernel.cu",
            ),
            [
                "HIP_PLATFORM=amd",
                "--offload-arch=gfx1200",
                "-isystem", "dependency/include", "-DNAME=two words", "-c", "kernel.cu",
                "-isystem", str(repository.resolve() / "hip_headers"),
            ],
        )

    def test_wrapper_headers_are_the_trees_the_runtime_declares_and_no_others(self):
        # The SDK's include directory holds other libraries' headers too. Ahead of the system's
        # directories they would replace the system's copies of the same libraries.
        repository = self.generate()
        include = repository.parent / "rocm/include"
        self.assertEqual(sorted(path.name for path in include.iterdir()), ["hip", "hiprand", "migraphx", "nlohmann"])
        headers = repository / "hip_headers"
        self.assertEqual(sorted(path.name for path in headers.iterdir()), ["hip", "hiprand"])
        for tree in headers.iterdir():
            self.assertEqual(tree.resolve(), (include / tree.name).resolve())
        # What :runtime declares, however the list's strings are quoted.
        declared = re.findall(r"""['"]include/(\w+)/\*\*['"]""", (repository / "BUILD.bazel").read_text())
        self.assertEqual(declared, ["hip", "hiprand"])

    def test_wrapper_finds_its_headers_through_links(self):
        # A sandbox holds a link to the wrapper, and the execution root a link to its repository.
        repository = self.generate()
        sandbox = repository.parent / "sandbox"
        sandbox.mkdir()
        (sandbox / "hipcc-wrapper").symlink_to(repository / "hipcc-wrapper")
        (sandbox / "repository").symlink_to(repository, target_is_directory=True)
        for wrapper in (sandbox / "hipcc-wrapper", sandbox / "repository/hipcc-wrapper"):
            self.assertEqual(
                self.compiler_arguments(wrapper, "-c")[-2:], ["-isystem", str(repository.resolve() / "hip_headers")],
            )

    def test_wrapper_does_not_compile_without_its_headers(self):
        # A copy has no headers beside it. Compiling all the same would leave a kernel to the
        # compiler's own search order, with nothing to say so.
        repository = self.generate()
        copy = repository.parent / "copy"
        copy.mkdir()
        shutil.copy2(repository / "hipcc-wrapper", copy / "hipcc-wrapper")
        result = subprocess.run([str(copy / "hipcc-wrapper"), "-c"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, "")  # The compiler was not run.
        self.assertIn(str(copy.resolve() / "hip_headers"), result.stderr)

    def test_wrapper_keeps_paths_that_need_quoting_whole(self):
        # The stub answers only when the wrapper found it under the SDK's path.
        repository = self.generate(name="it's a \"$rocm`", repository="it's a \"$repository`")
        self.assertEqual(
            self.compiler_arguments(repository / "hipcc-wrapper", "-c"),
            ["HIP_PLATFORM=amd", "--offload-arch=gfx1200", "-c", "-isystem", str(repository.resolve() / "hip_headers")],
        )

    def test_split_sdk_finds_migraphx_in_the_extras_prefix(self):
        repository = self.generate(split_sdk)
        build = (repository / "BUILD.bazel").read_text()
        self.assertIn('cc_import(name = "migraphx_c", shared_library = "migraphx/lib/libmigraphx_c.so")', build)
        extras = repository.parent / "rocm/extras-10/lib"
        self.assertIn("-Wl,-rpath," + str(extras), build)
        self.assertEqual((repository / "migraphx/lib").resolve(), extras.resolve())

    def test_split_sdk_adds_the_nested_cxx_libraries(self):
        build = self.build(split_sdk, nested=True)
        self.assertIn("-Wl,-rpath-link,/", build)
        self.assertIn("/extras-10/lib/migraphx/lib'", build)

    def test_explicit_migraphx_path_wins(self):
        repository = self.generate(split_sdk, migraphx_path="elsewhere")
        self.assertEqual(
            (repository / "migraphx/lib").resolve(),
            (repository.parent / "elsewhere/lib").resolve(),
        )
        self.assertIn("/elsewhere/lib'", (repository / "BUILD.bazel").read_text())

    def test_missing_migraphx_keeps_the_hip_targets(self):
        repository = self.generate(library=False, header=False)
        build = (repository / "BUILD.bazel").read_text()
        self.assertIn('cc_import(name = "amdhip64", shared_library = "lib/libamdhip64.so")', build)
        self.assertIn('name = "runtime"', build)
        self.assertIn('migraphx_missing(name = "migraphx")', build)
        self.assertIn('migraphx_missing(name = "migraphx_c")', build)
        self.assertNotIn("cc_import(name = \"migraphx_c\"", build)
        self.assertFalse((repository / "migraphx").exists())

    def test_missing_migraphx_loads_before_the_package_statement(self):
        build = self.build(library=False, header=False)
        self.assertIn('load(":migraphx_missing.bzl", "migraphx_missing")\n', build)
        self.assertLess(build.rindex("load("), build.index("package("))

    def test_the_build_file_loads_the_rules_it_uses(self):
        for present in (True, False):
            build = self.build(library=present, header=present)
            self.assertTrue(build.startswith('load("@rules_cc//cc:defs.bzl", "cc_import", "cc_library")\n'))

    def test_split_sdk_without_extras_reports_the_resolved_root(self):
        repository = self.generate(split_sdk, extras=False)
        message = self.missing_message(repository)
        self.assertIn("/rocm/lib/libmigraphx_c.so", message)
        self.assertIn("MIGRAPHX_PATH", message)

    def test_message_names_only_what_is_absent(self):
        message = self.missing_message(self.generate(header=False))
        self.assertIn("/rocm/include/migraphx/migraphx.hpp", message)
        self.assertNotIn("libmigraphx_c.so", message)
        message = self.missing_message(self.generate(library=False))
        self.assertIn("/rocm/lib/libmigraphx_c.so", message)
        self.assertNotIn("migraphx.hpp", message)

    def test_control_characters_in_a_path_stay_loadable(self):
        # repr() would spell these \x, which Bazel's lexer refuses to load.
        repository = self.generate(name="rocm\v\\quoted\"", library=False, header=False)
        generated = (repository / "migraphx_missing.bzl").read_text()
        self.assertNotIn("\\x", generated)
        self.assertIn("quoted", self.missing_message(repository))

    def test_sdk_without_hipcc_fails_the_fetch(self):
        with self.assertRaises(RuntimeError) as raised:
            self.generate(hipcc=False)
        self.assertIn("hipcc", str(raised.exception))


if __name__ == "__main__":
    unittest.main()
