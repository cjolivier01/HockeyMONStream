"""What the NVIDIA and the ROCm build of hstreamlosslessmux and hstreambatchdemux share.

Both elements are NVIDIA's mux and demux sources with this repository's
patches. NVIDIA's build takes the sources from the installed SDK
(buildfiles/third_party/deepstream.BUILD), the ROCm build from the pin
(third_party/deepstream). What may not differ between the two is written once:

- which patches are applied, to what and in which order: the pin's MANIFEST;
- how they are applied: `patched_mux_sources` below, one step for both;
- the definitions that give the SDK's types this repository's names: the two
  lists below.

scripts/sync_deepstream_sources.py --check reads this file with the pin's
BUILD.bazel and holds both to the manifest.
"""

# NVIDIA's mux types under hstreamlosslessmux's names.
MUX_RENAMES = [
    "GstNvStreamMux=GstHStreamLosslessMux",
    "GstNvStreamMuxClass=GstHStreamLosslessMuxClass",
    "_GstNvStreamMux=_GstHStreamLosslessMux",
    "_GstNvStreamMuxClass=_GstHStreamLosslessMuxClass",
    "gst_nvstreammux_2_get_type=gst_hstream_lossless_mux_get_type",
    "GstNvStreamPad=GstHStreamLosslessPad",
    "GstNvStreamPadClass=GstHStreamLosslessPadClass",
    "_GstNvStreamPad=_GstHStreamLosslessPad",
    "_GstNvStreamPadClass=_GstHStreamLosslessPadClass",
    "gst_nvstream_pad_get_type=gst_hstream_lossless_pad_get_type",
]

# NVIDIA's demux types under hstreambatchdemux's names.
DEMUX_RENAMES = [
    "GstNvStreamDemux=GstHStreamBatchDemux",
    "GstNvStreamDemuxClass=GstHStreamBatchDemuxClass",
    "_GstNvStreamDemux=_GstHStreamBatchDemux",
    "_GstNvStreamDemuxClass=_GstHStreamBatchDemuxClass",
    "gst_nvstreamdemux_2_get_type=gst_hstream_batch_demux_get_type",
]

# The patches both builds apply. The manifest says to what and in which order.
SHARED_PATCHES = [
    "//src/apps/apps-common:nvstreammux_lossless.patch",
    "//src/apps/apps-common:nvstreammux_p010_caps.patch",
    "//src/apps/apps-common:nvstreammux_lossless_state.patch",
    "//src/apps/apps-common:nvstreamdemux_p010_caps.patch",
]

def patched_mux_sources(name, srcs, outs, what, repository = "", patches = [], subdirectory = "", **kwargs):
    """Copies of mux and demux sources with the manifest's patches applied.

    The patches are read from the manifest, checked against the hashes it
    records and applied with no fuzz, and each copy a patch changed gets the
    manifest's notice in its first line.

    Args:
      name: the rule's name.
      srcs: the sources to copy.
      outs: the copies.
      what: which pinned file or directory goes where, and where its files
        are read from, in the words of scripts/sync_deepstream_sources.py
        --apply.
      repository: how this repository is named where the rule is used: empty
        in it, "@gst_plugin_dev" from the SDK's build file.
      patches: patches the manifest lists besides the shared ones.
      subdirectory: where under the rule's directory the copies go.
      **kwargs: passed to the rule.
    """
    manifest = repository + "//third_party/deepstream:MANIFEST"
    tool = repository + "//scripts:sync_deepstream_sources"
    native.genrule(
        name = name,
        srcs = srcs + [manifest] + [repository + patch for patch in SHARED_PATCHES] + patches,
        outs = outs,
        cmd = "$(location " + tool + ") --directory $$(dirname $(location " + manifest + ")) --apply $(RULEDIR)" +
              subdirectory + " " + what + " > /dev/null",
        tools = [tool],
        **kwargs
    )

# The installed SDK's repository as a test of this repository finds it: beside
# this repository in its runfiles, under the name Bazel gives the repository.
SDK_RUNFILES = "../" + Label("@deepstream//:BUILD.bazel").repo_name

# The NVIDIA build patches the installed SDK's own files, which it keeps under
# other directories than the repository the pin is taken from.
SDK_DIRECTORIES = {
    "src/utils/nvstreammux": "sources/libs/nvstreammux",
    "src/gst-plugins/gst-nvmultistream2": "sources/gst-plugins/gst-nvmultistream2",
}

# The files the NVIDIA build patches, by their pinned names, and where each
# copy goes. The SDK's other mux and demux files are compiled where they are.
SDK_COPIES = {
    "src/utils/nvstreammux/MuxConfigParser.cpp": "hstream_lossless_nvstreammux_backend/MuxConfigParser.cpp",
    "src/utils/nvstreammux/nvstreammux.cpp": "hstream_lossless_nvstreammux_backend/nvstreammux.cpp",
    "src/utils/nvstreammux/nvstreammux_batch.cpp": "hstream_lossless_nvstreammux_backend/nvstreammux_batch.cpp",
    "src/utils/nvstreammux/nvstreammux_pads.cpp": "hstream_lossless_nvstreammux_backend/nvstreammux_pads.cpp",
    "src/gst-plugins/gst-nvmultistream2/gstnvstreammux.cpp": "gstnvstreammux_hstream.cpp",
    "src/gst-plugins/gst-nvmultistream2/gstnvstreamdemux.cpp": "gstnvstreamdemux_hstream.cpp",
}

def _installed(pinned):
    """Where the installed SDK keeps a pinned file, from the SDK's root."""
    for directory, installed in SDK_DIRECTORIES.items():
        if pinned.startswith(directory + "/"):
            return installed + pinned[len(directory):]
    fail(pinned + " is under none of SDK_DIRECTORIES")

def sdk_mux_arguments(sdk):
    """What scripts/sync_deepstream_sources.py is told for the NVIDIA build's copies.

    Args:
      sdk: the installed SDK's root, as the caller reaches it.

    Returns:
      The arguments after --apply OUT or --verify BUILT.
    """
    arguments = ["--shared-only"]
    for directory, installed in SDK_DIRECTORIES.items():
        arguments += ["--from", directory + "=" + sdk + "/" + installed]
    for pinned, copy in SDK_COPIES.items():
        arguments += ["--file", pinned + "=" + copy]
    return arguments

def sdk_mux_sources(name, repository):
    """The NVIDIA build's patched copies: SDK_COPIES, read from the SDK this is called in.

    Also declares `name + "_upstream"`, the SDK's files the copies are made
    of, for the test that compares the copies with the manifest.

    Args:
      name: the rule's name.
      repository: how this repository is named in the SDK's build file.
    """
    upstream = [_installed(pinned) for pinned in SDK_COPIES]
    native.filegroup(
        name = name + "_upstream",
        srcs = upstream,
        visibility = ["//visibility:public"],
    )
    patched_mux_sources(
        name = name,
        srcs = upstream,
        outs = SDK_COPIES.values(),
        repository = repository,
        visibility = ["//visibility:public"],
        what = " ".join(sdk_mux_arguments("external/" + native.repository_name()[1:])),
    )
