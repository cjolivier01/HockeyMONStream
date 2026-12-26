#!/usr/bin/env python3
"""The built hstream-cli holds NVIDIA's side of the sample features' seam.

    SampleFeaturesInProgramTest.py PROGRAM

deepstream_app.cpp names nothing of DeepStreamSampleFeatures.cpp, so the application links without that
source, and every function of SampleFeatureHooks.h then does nothing without a word: no record of a
stream that was added, no converter of messages, no consumer, and a source bin whose count of sources no
teardown sets back. sample_feature_hooks_test and deepstream_sample_features_test compile the sources
themselves, so neither sees what the application's own target links.

This reads PROGRAM's symbol table and fails unless the program defines the table of hooks, the static
initialiser that registers it before main(), and a function of the moved code that stands at file scope and
one that stands among the hooks. Nothing is launched.
"""
import subprocess
import sys

# By their names in the program, as GCC writes them.
WANTED = {
    "_ZN12_GLOBAL__N_1L6kHooksE": "the table of hooks, (anonymous namespace)::kHooks",
    "_GLOBAL__sub_I_DeepStreamSampleFeatures.cpp": "the static initialiser of DeepStreamSampleFeatures.cpp, which registers the table",
    "_ZL24add_and_link_broker_sinkP7_AppCtx": "add_and_link_broker_sink(AppCtx*)",
    "_ZN12_GLOBAL__N_119from_deepstream_app12bus_callbackEP7_AppCtxP11_GstMessage": "(anonymous namespace)::from_deepstream_app::bus_callback(AppCtx*, GstMessage*)",
}


def main():
    if len(sys.argv) != 2:
        print("usage: SampleFeaturesInProgramTest.py PROGRAM", file=sys.stderr)
        return 2
    program = sys.argv[1]
    listing = subprocess.run(["nm", "--defined-only", program], capture_output=True, text=True)
    if listing.returncode != 0:
        print("FAILED: nm cannot read %s: %s" % (program, listing.stderr.strip()), file=sys.stderr)
        return 1
    defined = {line.split()[-1] for line in listing.stdout.splitlines() if line.split()}
    if "main" not in defined:
        print("FAILED: %s has no symbol table to read (%d symbols, no main): the test cannot say what it links" % (program, len(defined)), file=sys.stderr)
        return 1
    missing = [name for name in WANTED if name not in defined]
    for name in missing:
        print("FAILED: %s does not define %s (%s)" % (program, WANTED[name], name), file=sys.stderr)
    if missing:
        print("The application was linked without NVIDIA's side of SampleFeatureHooks.h, or the side no longer registers itself.", file=sys.stderr)
        return 1
    print("%s defines the %d symbols of NVIDIA's side among its %d" % (program, len(WANTED), len(defined)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
