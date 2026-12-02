"""Check the macro's backend fence and caller-attribute contract without an SDK."""
import pathlib
import sys
import types
import unittest


class PluginRuleTest(unittest.TestCase):
    def setUp(self):
        self.binaries = []
        self.wrappers = []

        def cuda_dependencies(name, deps):
            self.wrappers.append((name, deps))
            return [":" + name + "_cuda_dependencies"]

        scope = {
            "load": lambda *args: None,
            "native": types.SimpleNamespace(cc_binary=lambda **args: self.binaries.append(args)),
            "cuda_dependencies": cuda_dependencies,
            "NVIDIA_ONLY": ["cuda-constraint"],
            "NVIDIA_ONLY_TAG": "nvidia-only",
        }
        exec(compile(pathlib.Path(sys.argv[1]).read_text(), sys.argv[1], "exec"), scope)
        self.rule = scope["gst_cc_plugin"]

    def invoke(self, **kwargs):
        self.rule(name="probe", srcs=["source.cc"], hdrs=["header.h"], deps=[":own"],
                  copts=["-DPROBE"], linkopts=["-lm"], tags=["manual"],
                  target_compatible_with=["cpu-constraint"], defines=["CUSTOM"], **kwargs)
        binary, = self.binaries
        self.assertEqual(binary["name"], "libprobe.so")
        self.assertEqual(binary["srcs"], ["source.cc", "header.h"])
        self.assertEqual(binary["copts"], ["-fPIC", "-DPROBE"])
        self.assertEqual(binary["linkopts"], ["-lm", "-Wl,-no-undefined"])
        self.assertEqual(binary["defines"], ["CUSTOM"])
        self.assertTrue(binary["linkshared"])
        return binary

    def test_default_keeps_original_cuda_wrapper_and_order(self):
        binary = self.invoke()
        self.assertEqual(binary["deps"], [":probe_cuda_dependencies"])
        self.assertEqual(self.wrappers, [("probe", [":own", "@deepstream//:deepstream_lib",
            "@gstreamer", "@yaml-cpp", "//toolchains/jetson:cuda_runtime", "@local_cuda//:cuda"])])
        self.assertEqual(binary["tags"], ["manual", "nvidia-only"])
        self.assertEqual(binary["target_compatible_with"], ["cpu-constraint", "cuda-constraint"])

    def test_portable_uses_backend_aliases_without_cuda_transition(self):
        binary = self.invoke(portable=True)
        self.assertEqual(self.wrappers, [])
        self.assertEqual(binary["deps"], [":own", "//src/libs/dsbase:deepstream",
            "@gstreamer", "@yaml-cpp", "//src/libs/gpu:runtime"])
        self.assertEqual(binary["tags"], ["manual"])
        self.assertEqual(binary["target_compatible_with"], ["cpu-constraint"])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
