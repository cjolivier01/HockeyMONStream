"""A test that a package's sources are split among targets, each in one.

A list in a BUILD file says what a target is meant to compile. This reads
what the targets compile: an aspect takes each target's `srcs` as Bazel
resolved them for the configuration being built, and the test fails when a
named source is in the `srcs` of two of the targets or of none, and when a
target compiles a file that is not named.

    source_partition_test(
        name = "library_sources_test",
        parts = [":model", ":parsers"] + select({...}),
        sources = glob(["*.cpp"]),
        elsewhere = select({...}),
    )

`parts` are the targets. `sources` are the files they hold together, as the
package names them. `elsewhere` are the ones among `sources` that a target
outside this configuration holds: none of `parts` may compile one, and none
is missed.

`sources` and `elsewhere` are names, not labels. The test then does not
depend on the files, so a configuration that may not read one of them
(bazel/licence.bzl reads every file a target names) can still say that it
exists and that its targets leave it alone.

The findings are made when the target is analysed and written into the script
the test runs: running it costs nothing, and it fails as a test does, with
its findings on standard output.
"""

PartSourcesInfo = provider(
    doc = "The files a target names in `srcs`, in the configuration it was analysed for.",
    fields = {"srcs": "list of File"},
)

def _part_sources_impl(_target, ctx):
    return [PartSourcesInfo(srcs = getattr(ctx.rule.files, "srcs", []))]

_part_sources = aspect(
    implementation = _part_sources_impl,
    doc = "Reads a target's `srcs`. It does not follow dependencies.",
)

def _source_partition_test_impl(ctx):
    package = ctx.label.package
    repository = ctx.label.workspace_name

    # A file of this package by the name a BUILD file gives it, any other by its label.
    holders = {}
    for part in ctx.attr.parts:
        for file in part[PartSourcesInfo].srcs:
            owner = file.owner
            ours = file.is_source and owner.workspace_name == repository and owner.package == package
            holders.setdefault(owner.name if ours else str(owner), []).append(part.label.name)

    named = {name: True for name in ctx.attr.sources}
    elsewhere = {name: True for name in ctx.attr.elsewhere}
    findings = []
    for name in ctx.attr.elsewhere:
        if name not in named:
            findings.append("%s is said to be another configuration's and is not among the sources" % name)
    for name in ctx.attr.sources:
        held = holders.get(name, [])
        if name in elsewhere:
            if held:
                findings.append("%s is in the srcs of %s, and is another configuration's" % (name, ", ".join(held)))
        elif not held:
            findings.append("%s is in the srcs of none of the targets" % name)
        elif len(held) > 1:
            findings.append("%s is in the srcs of %d targets: %s" % (name, len(held), ", ".join(held)))
    for name, held in holders.items():
        if name not in named:
            findings.append("%s is in the srcs of %s and is not among the sources" % (name, ", ".join(held)))

    held_count = len([name for name in ctx.attr.sources if name in holders])
    lines = [
        "#!/bin/sh",
        "# Written by source_partition_test for %s. Nothing is read here: the" % ctx.label,
        "# findings were made when the target was analysed.",
        "cat <<'FINDINGS'",
    ]
    if findings:
        lines.append("%s: the sources are not split among the targets" % ctx.label)
        lines.extend(sorted(findings))
    else:
        lines.append("%s: %d sources, %d each in the srcs of one of %d targets, %d left to another configuration" % (
            ctx.label,
            len(ctx.attr.sources),
            held_count,
            len(ctx.attr.parts),
            len(ctx.attr.elsewhere),
        ))
    lines.extend(["FINDINGS", "exit %d" % (1 if findings else 0)])

    script = ctx.actions.declare_file(ctx.label.name + ".sh")
    ctx.actions.write(script, "\n".join(lines) + "\n", is_executable = True)
    return [DefaultInfo(executable = script)]

source_partition_test = rule(
    implementation = _source_partition_test_impl,
    test = True,
    doc = "Fails unless each of `sources` is in the `srcs` of exactly one of `parts`, and `parts` compile nothing else.",
    attrs = {
        "parts": attr.label_list(
            aspects = [_part_sources],
            doc = "The targets the sources are split among.",
        ),
        "sources": attr.string_list(
            doc = "The sources, as the package names them.",
        ),
        "elsewhere": attr.string_list(
            doc = "Of `sources`, those a target that this configuration does not build holds.",
        ),
    },
)
