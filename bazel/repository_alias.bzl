"""A second name for targets of a repository of this workspace.

The pinned hm-cupano and jetson-utils build files name the ROCm SDK
`local_rocm` and `rocm_sdk_includes`; here it is `hstream_rocm`. WORKSPACE
mapped one name to the other with `repo_mapping`. A repository declared with
`use_repo_rule` takes no such mapping, so the other name is a repository of
aliases.
"""

def _repository_alias_impl(ctx):
    build = ['package(default_visibility = ["//visibility:public"])']
    for target in ctx.attr.targets:
        build.append('alias(name = "%s", actual = "@%s//:%s")' % (target, ctx.attr.repository, target))
    ctx.file("BUILD.bazel", "\n".join(build) + "\n")

repository_alias = repository_rule(
    implementation = _repository_alias_impl,
    attrs = {
        "repository": attr.string(mandatory = True, doc = "The repository's name in this workspace."),
        "targets": attr.string_list(mandatory = True, doc = "The targets of its root package to alias."),
    },
)
