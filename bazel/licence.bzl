"""No file with NVIDIA's proprietary tag in an AMD build.

LICENSING.md says what `LicenseRef-NvidiaProprietary` means. This repository
compiles a file that carries it into NVIDIA's build and into nothing else.
`build:rocm` applies `licence_check` to everything it builds:
for each target, each source file of this repository that it names, in
`srcs`, `hdrs`, `data` or any other attribute, is read, and the build fails if
one carries the tag.

It reads the files a target names in the configuration being built, not the
dependency graph and not the tags of bazel/backend.bzl: a target can compile a
tagged file over portable dependencies, and what a `select` picks for NVIDIA is
not named in a ROCm build.

It is as complete as what a build's actions may read. A C++ compilation runs
in a sandbox that holds the files its target and what it depends on declare,
so a header of this repository that nothing declares is not there to include;
only an include path written as an absolute path into the checkout could reach
one, and none is. A HIP kernel is compiled in the sandbox too, and its
compilation fails anywhere else: bazel/gpu_library.bzl has each one check.
Two genrules of jetson-utils run outside it; they compile that repository's
own kernels. Bazel does
not carry this aspect into the toolchains a target resolves, so a toolchain's
own files are read when it is built, as part of `//...`, and not through what
uses it. A `cc_toolchain_suite` names no toolchains any more: Bazel 9 makes
one a `filegroup` with nothing in it, so nothing is hidden behind one, and the
refusal of that rule kind below has nothing left to match. There is none here.
A target tagged `manual` is read when it is built.
"""

# The tagged files a ROCm build may still name, and the targets that may name
# each. Both are structural configuration that the AMD application and the
# desktop read today. Nothing compiles them. docs/gpu-backend-parity-design.md
# says when each exception ends. A target listed here that stops naming its
# file fails the check, as does a file listed here that loses its tag.
TAGGED_ALLOWED = {
    "configs/ds_hockey_app_config.yaml": [
        "//src/apps/hstream-cli:hstream-cli",
        "//src/apps/hstream-job:hstream-job",
        "//src/apps/hstream-ui:defaults_preset_test",
        "//src/apps/hstream-ui:hstream_ui_test",
        "//src/apps/hstream-ui:player_analytics_window_test",
        "//src/apps/hstream-ui:scoreboard_controls_test",
        "//src/libs/program:amd_program_admission_test",
        "//src/libs/program:archive_config_test",
        "//src/libs/program:audio_config_test",
        "//src/libs/program:launch_config_test",
        "//src/libs/program:scoreboard_config_test",
    ],
    "configs/ds_hockey_configure_stitching.yaml": [
        "//src/apps/hstream-ui:defaults_preset_test",
        "//src/apps/hstream-ui:hstream_ui_test",
        "//src/apps/hstream-ui:player_analytics_window_test",
        "//src/apps/hstream-ui:scoreboard_controls_test",
    ],
}

# An attribute that looks like a file and need not be one: a Python rule's `main` picks
# one of its sources by base name, and nothing may exist where the label points.
_NOT_A_FILE = {"py_binary": "main", "py_test": "main"}

# This repository by its own name and by the one MODULE.bazel also gives it. A
# file named through that second name is owned by a repository whose name is
# its directory's, which Bazel derives ("+local_repository+gst_plugin_dev"): a
# label resolves it.
_OURS = ("", Label("@gst_plugin_dev//:MODULE.bazel").workspace_name)

LicenceCheckInfo = provider(
    doc = "What the licence check made for a target and for everything it depends on.",
    fields = {"markers": "depset of File: one for each target whose files were read"},
)

def _dependencies(attributes):
    """The markers of every dependency, through whatever attribute names it."""
    found = []
    for name in dir(attributes):
        value = getattr(attributes, name)
        if type(value) == "dict":
            value = value.keys()
        elif type(value) != "list":
            value = [value]
        for item in value:
            if type(item) == "Target" and LicenceCheckInfo in item:
                found.append(item[LicenceCheckInfo].markers)
    return found

def _name(file):
    """A source file's path from the root of this repository, or None for a generated file or another repository's."""
    if not file.is_source or file.owner.workspace_name not in _OURS:
        return None
    return file.owner.package + "/" + file.owner.name if file.owner.package else file.owner.name

def _licence_check_impl(target, ctx):
    # As a BUILD file writes it: Bazel puts "@@" before a label of this repository.
    label = str(target.label)
    label = label.lstrip("@") if label.lstrip("@").startswith("//") else label
    if ctx.rule.kind == "cc_toolchain_suite" and target.label.workspace_name in _OURS:
        # Where this is a rule kind, its toolchains are named in a dictionary of labels that an aspect is given
        # no targets or files for, so one is refused. Bazel 9 makes a `filegroup` that names nothing instead,
        # and this never matches there. There is none here.
        fail("%s is a cc_toolchain_suite, which the licence check cannot read through: see bazel/licence.bzl" % label)
    files = {}
    # Whatever attribute names them: sources, headers, data, and anything a rule adds of its own.
    for attribute in dir(ctx.rule.files):
        named = getattr(ctx.rule.files, attribute)
        if _NOT_A_FILE.get(ctx.rule.kind) == attribute or type(named) != "list":
            continue
        for file in named:
            # Generated files are another target's to answer for, and other repositories carry their own terms.
            name = _name(file)
            if name:
                files[name] = file
    allowed = []
    for name, labels in TAGGED_ALLOWED.items():
        if label in labels:
            if name not in files:
                fail("%s is allowed to name %s in bazel/licence.bzl and does not: take the exception out" % (label, name))
            allowed.append(files[name])
    markers = []
    if files:
        marker = ctx.actions.declare_file(target.label.name + ".licence-checked")
        arguments = ctx.actions.args()
        arguments.add_all(allowed, before_each = "--allow")
        arguments.add(marker)
        arguments.add_all(files.values())
        ctx.actions.run(
            executable = ctx.executable._check,
            arguments = [arguments],
            inputs = files.values(),
            outputs = [marker],
            mnemonic = "LicenceCheck",
            progress_message = "Checking the files of %s for NVIDIA's proprietary tag" % label,
        )
        markers.append(marker)
    checked = depset(markers, transitive = _dependencies(ctx.rule.attr))
    return [
        LicenceCheckInfo(markers = checked),
        # Requested with every build, so that a build that names a tagged file fails.
        OutputGroupInfo(_validation = checked),
    ]

licence_check = aspect(
    implementation = _licence_check_impl,
    attr_aspects = ["*"],
    # A dependency on a generated file is a dependency on what made it: its sources are read too.
    apply_to_generating_rules = True,
    attrs = {
        "_check": attr.label(
            default = Label("//scripts:check_licence_tags"),
            executable = True,
            cfg = "exec",
        ),
    },
)
