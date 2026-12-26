"""A package's sources split among its rules, each in one: a check made when the package loads.

    source_partition(
        parts = ["library_model", "library_parsers", "library"],
        sources = glob(["*.cpp"]),
    )

`parts` are rules of the calling package, by name, instantiated before the
call. `sources` are the files they hold together, as the package names them.
The load stops when one of `sources` is in the `srcs` of two of the rules or
of none, and when one of the rules compiles a file that is not among them.

It reads what each rule was given as `srcs` (native.existing_rules()), not a
list in the BUILD file: a source put into one rule beside the list the others
are made from is seen. A rule whose `srcs` is not a plain list stops the load
too, because a `select` would hide what a configuration compiles; with plain
lists what is written is what every configuration compiles, a configuration
that leaves the rule out included. A `select` with a default alone is not
such a rule: Bazel hands a macro its list, which is read like any other.

It reads the rules it is told of and no others: a copy of a source in a rule
that `parts` does not name is not seen. And it holds each source to one rule,
not to the right one: which rule a source belongs in is the caller's
statement.

It is a check at load time and not a test because the two ways to read
configured targets in a test both cost more than they hold. A rule that takes
its dependencies' `srcs` needs an aspect, and an aspect in the build changes
what `bazel cquery 'rdeps(//..., TARGET)'` answers for the targets it touches
and for everything below them: with such a test in the build the query named
516 tests and programs for one library under ROCm where four reach it, and
652 under CUDA where 78 do. The ROCm number is of a query asked with the
configuration's options written out, without the aspect `--config=rocm` has
of its own, the licence check's. With that aspect the query names 658 for the
same library with no such test in the build, and so does a query without it
asked of a Bazel server that has answered one with it. `--noinclude_aspects`
gives the four. A genquery loads every branch of every `select` below its
scope, an SDK that the host does not have among them.
"""

def source_partition(parts, sources):
    """Stops the load unless each of `sources` is in the `srcs` of exactly one rule of `parts`, and they compile nothing else.

    Args:
      parts: names of rules of this package, already instantiated.
      sources: the files, as the package names them.
    """
    rules = native.existing_rules()
    holders = {}
    for part in parts:
        if part not in rules:
            fail("source_partition: this package has no rule %s yet; call it after the rules it names" % part)
        srcs = rules[part].get("srcs", [])
        if type(srcs) not in ("list", "tuple"):
            fail("source_partition: the srcs of %s are not a plain list, so what it compiles cannot be read here" % part)
        for label in srcs:
            # A file of this package is ":name" here, whatever the BUILD file wrote.
            name = label[1:] if label.startswith(":") else label
            holders.setdefault(name, []).append(part)

    named = {name: True for name in sources}
    findings = []
    for name in sources:
        held = holders.get(name, [])
        if not held:
            findings.append("%s is in the srcs of none of them" % name)
        elif len(held) > 1:
            findings.append("%s is in the srcs of %d of them: %s" % (name, len(held), ", ".join(held)))
    for name, held in holders.items():
        if name not in named:
            findings.append("%s is in the srcs of %s and is not one of the sources" % (name, ", ".join(held)))
    if findings:
        fail("the sources of //%s are not split among %s:\n  %s" % (
            native.package_name(),
            ", ".join(parts),
            "\n  ".join(sorted(findings)),
        ))
