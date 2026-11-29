#!/usr/bin/env python3
"""List the DeepStream identifiers first-party code uses, by porting tier.

Plugins that build for both GPU backends keep using DeepStream's names. On AMD
those names come from NVIDIA's published sources and from a first-party
implementation of what NVIDIA does not publish. This script says how many
names that is, where each is used, and which functions the published sources
define, so the design starts from a measured list instead of an estimate. It
also measures how much of the application is tied to NVIDIA-tagged files.

It needs the DeepStream headers to know which names belong to the SDK and what
each one is: this repository also declares many `NvDs*` names of its own. With
`--sdk-sources` it also reports where each function is defined. That is the
`sources` directory of an installed SDK or a checkout of NVIDIA's repository.

    scripts/batch_contract_inventory.py \
        --sdk-includes /opt/nvidia/deepstream/deepstream/includes \
        --sdk-sources /opt/nvidia/deepstream/deepstream/sources \
        --output docs/gpu-backend-batch-contract.md
"""

import argparse
import ast
import collections
import pathlib
import re
import sys

# C, C++ and CUDA sources, headers and the fragments they include.
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cu", ".cuh", ".h", ".hpp", ".inc"}
HEADER_SUFFIXES = {".cuh", ".h", ".hpp", ".inc"}
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.M)
ANY_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)
# A function or an undeclared mention counts only when the SDK owns the name by
# its spelling: inline code in the headers also calls GLib and libc. Macros,
# enumerators and types are taken from their declarations, whatever the name.
SDK_NAME = re.compile(r"^(Nv[A-Z]|NV[A-Z_]|nvds|nvbuf|nvll|gst_nv|GST_NV|GstNv|gst_buffer_(get|add)_nvds)")
# Declared in the SDK headers but not the SDK's to own: include guards, and
# generic names its headers define that mean something else in our code.
# cudaStream_t is CUDA's; nvbufsurftransform.h only forward-declares it.
NOT_SDK = re.compile(
    r"^(_+[A-Z0-9_]+_H_*|__[A-Za-z0-9_]+|[A-Za-z]|TRUE|FALSE|MIN|MAX|NULL|EXTERN_C|DEPRECATED|PACKAGE|cudaStream_t)$"
)
# The declaration patterns below are regular expressions, not a parser, and
# inline code in a header can make a keyword look like a declared name.
KEYWORDS = frozenset(
    """auto bool break case char class const continue default delete do double else enum explicit extern false
    float for friend goto if inline int long namespace new nullptr operator private protected public return short
    signed sizeof static struct switch template this true typedef typename union unsigned using virtual void
    volatile while""".split()
)
# The notice is wrapped across lines in some files, so match the identifier
# alone, anywhere in the file's leading comment.
LICENCE = "LicenseRef-NvidiaProprietary"

TEST_MARKERS = ("Test.", "TestLibrary", "/tests/", "/test/", "/benchmarks/", "Fixture", "/testutils/")
# Names the SDK also declares that are defined in this repository. Using them
# is not using the SDK.
FIRST_PARTY = frozenset(
    (
        "gst_nvmessage_force_pipeline_eos",  # src/libs/common/pipeline_utils.cpp
        "MAX_LABEL_SIZE",  # src/gst-plugins/gst-fieldmask/dsfieldmask_lib.h
    )
)
# Directories whose purpose is NVIDIA's SDK itself. They are not ported.
NVIDIA_ONLY_DIRECTORIES = (
    "src/libs/nvdsinfer_custom_impl_Yolo/",
    "src/libs/tracker_reid/",
    "src/apps/int8-calib-builder/",
    "src/apps/player-model-builder/",
    "src/apps/hstream-model-infer/",
    "src/apps/hstream-model-prepare/",
)
# Files that are NVIDIA's side of an existing backend seam. The AMD side is a
# separate file.
NVIDIA_SIDE_FILES = (
    "src/gst-plugins/gst-dsxvideoconvert/dsxvideoconvert_backend.cpp",
    "src/gst-plugins/gst-dsxvideoconvert/dsxvideoconvert_backend.h",
    # The tile regions and the merge probe exist because nvinfer is closed.
    "src/apps/apps-common/TiledInference.cpp",
    "src/apps/apps-common/TiledInference.h",
    # Probes the preprocessing kernel inside NVIDIA's libnvds_infer.so.
    "src/apps/apps-common/DetectorPreprocessingCheck.cpp",
    "src/apps/apps-common/DetectorPreprocessingCheck.h",
)
TIERS = (
    ("portable", "must compile for both backends. On AMD its SDK names come from NVIDIA's published sources or from a first-party implementation."),
    ("includes-tagged", "not tagged itself, but includes a tagged header, directly or through another first-party header. It cannot be compiled for AMD as it is."),
    ("nvidia-tagged", "the file carries `LicenseRef-NvidiaProprietary` and stays NVIDIA-only."),
    ("nvidia-side", "the directory exists to drive NVIDIA's SDK, or the file is NVIDIA's side of an existing backend seam."),
    ("unbuilt", "no `BUILD.bazel` names the file. Nothing compiles it."),
    ("test", "tests, fixtures and benchmarks: a file whose path says so, or one that only test rules name in the BUILD files. A test rule is one whose kind ends in `_test`, or one with `testonly = True`."),
)
KINDS = ("type", "function", "macro", "enumerator")


NOISE = re.compile(
    r"""
    /\*.*?\*/                                  # block comment
  | //(?:\\\n|[^\n])*                          # line comment, continued lines included
  | (?<![A-Za-z0-9_])(?:u8|[uUL])?R"([^()\\\s]{0,16})\(.*?\)\1"  # raw string literal, not the tail of a name
  | "(?:\\.|[^"\\\n])*"                        # string literal
  | '(?:\\.|[^'\\\n])'                         # character literal
    """,
    re.S | re.X,
)
# Comments alone, for text whose literals have to stay: #include lines, and
# #define lines that the headers' own comments must not supply.
COMMENTS = re.compile(r"/\*.*?\*/|//(?:\\\n|[^\n])*", re.S)


# How far into a file a comment may begin and still speak for the file's licence.
HEAD = 4000


def head_comments(text):
    """The comments that begin in a file's head, each whole, however long.

    A licence is read from these and from nothing else, so that a string or a
    line of code that mentions one is not taken for the file's own.
    """
    return "\n".join(
        match.group(0) for match in NOISE.finditer(text) if match.start() < HEAD and match.group(0)[0] == "/"
    )


def strip_noise(text):
    """Remove what is not code: comments, string and character literals, and
    #include lines, whose header names would otherwise read as identifiers.
    Comments and literals are matched in one pass, left to right, so a "//"
    inside a string does not start a comment and a quote inside a comment does
    not start a string."""

    def blank(match):
        token = match.group(0)
        return " " if token[0] == "/" else "''" if token[0] == "'" else '""'

    text = re.sub(r"^[ \t]*#[ \t]*include[^\n]*", " ", text, flags=re.M)
    return NOISE.sub(blank, text)


def sdk_headers(includes, source_texts):
    """The SDK headers first-party code includes, and the SDK headers those
    include. The SDK directory also ships gRPC, protobuf and inference-server
    headers our code never sees; their names are not part of any contract."""
    available = {path.relative_to(includes).as_posix(): path for path in includes.rglob("*") if path.suffix in HEADER_SUFFIXES}
    pending = set()
    for raw in source_texts:
        pending.update(name for name in ANY_INCLUDE.findall(raw) if name in available)
    seen = {}
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen[name] = available[name].read_text(errors="replace")
        for included in ANY_INCLUDE.findall(seen[name]):
            sibling = (pathlib.PurePosixPath(name).parent / included).as_posix()
            for candidate in (included, sibling):
                if candidate in available and candidate not in seen:
                    pending.add(candidate)
    return seen


def sdk_names(headers):
    """Every SDK-owned name declared in the headers, with what it is.

    Declarations are collected from every header before anything is guessed
    from use, so a header that merely mentions a name cannot decide its kind
    ahead of the header that declares it.
    """
    code = [strip_noise(raw) for raw in headers]
    kinds = {}

    def record(names, kind, declared):
        for name in names:
            if name in KEYWORDS or name in FIRST_PARTY or NOT_SDK.match(name):
                continue
            if declared or SDK_NAME.match(name):
                kinds.setdefault(name, kind)

    # A macro wins: it is what the preprocessor sees first. Comments go first,
    # so that a #define quoted in one does not count.
    for raw in headers:
        record(re.findall(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)", COMMENTS.sub(" ", raw), flags=re.M), "macro", True)
    for text in code:
        for body in re.findall(r"\benum\b[^{;]*\{([^}]*)\}", text, flags=re.S):
            record(re.findall(r"(?:^|,)\s*([A-Za-z_]\w*)", body), "enumerator", True)
    for text in code:
        record(re.findall(r"\b(?:struct|union|enum|class)\s+([A-Za-z_]\w*)\s*[{;]", text), "type", True)
        record(re.findall(r"\}\s*([A-Za-z_]\w*)\s*;", text), "type", True)
        record(re.findall(r"\btypedef\b[^;{}]*?\b([A-Za-z_]\w*)\s*;", text), "type", True)
        record(re.findall(r"\btypedef\b[^;{}]*?\(\s*\*\s*([A-Za-z_]\w*)\s*\)", text), "type", True)
    for text in code:
        record(re.findall(r"\b([A-Za-z_]\w*)\s*\(", text), "function", False)
    # Anything else the headers mention is a member, a parameter or a word in
    # a header stem. None of those is an entity a rename can address.
    return kinds


def resolve_include(name, including, by_path, by_basename):
    """The repository files an #include "name" may refer to. One when it can be
    resolved, several when only the file name is known and more than one file
    has it. The caller treats every candidate as included, so an ambiguous
    include cannot hide a tagged header."""
    import posixpath

    if name.startswith("hstream/"):
        candidate = posixpath.normpath(name[len("hstream/") :])
        if candidate in by_path:
            return [candidate]
    candidate = posixpath.normpath((pathlib.PurePosixPath(including).parent / name).as_posix())
    if candidate in by_path:
        return [candidate]
    return list(by_basename.get(pathlib.PurePosixPath(name).name, ()))


def built_files(root, repository):
    """The source files some BUILD.bazel under `root` names, outside its
    comments: literally, by label, or through a glob. Paths are from the
    repository's root, so that one package's main.cpp does not stand for
    another's. A glob's exclusions and package boundaries are not applied,
    which can only count a file as built that is not."""
    built = set()
    for build in root.rglob("BUILD.bazel"):
        text = re.sub(r"#[^\n]*", "", build.read_text(errors="replace"))
        for literal in re.findall(r'"([^"\s]+)"', text):
            if "*" in literal:
                # A pattern need not end in a suffix: glob(["**"]) names sources too.
                candidates = [path for path in build.parent.glob(literal) if path.suffix in SOURCE_SUFFIXES]
            elif pathlib.PurePosixPath(literal).suffix not in SOURCE_SUFFIXES:
                continue
            elif literal.startswith("//"):
                package, _, name = literal[2:].partition(":")
                candidates = [repository / package / name]
            else:
                candidates = [build.parent / literal.lstrip(":")]
            built.update(path.relative_to(repository).as_posix() for path in candidates if path.is_file())
    return built


def in_package(path, package):
    """Whether `path` belongs to the package in `package`: a glob stops at a directory that has a BUILD file of its own."""
    return not any(
        (directory / name).is_file()
        for directory in path.parents
        if directory != package and package in directory.parents
        for name in ("BUILD.bazel", "BUILD")
    )


def is_test_rule(node):
    """A rule whose kind ends in `_test`, or one with `testonly = True`."""
    if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Name)):
        return False
    keywords = {keyword.arg: keyword.value for keyword in node.keywords if keyword.arg}
    marked = keywords.get("testonly")
    return "name" in keywords and (node.func.id.endswith("_test") or (isinstance(marked, ast.Constant) and marked.value is True))


def literals(node, skip=frozenset()):
    """The string literals under `node`, passing over every node whose identity is in `skip`."""
    pending = [node]
    while pending:
        item = pending.pop()
        if id(item) in skip:
            continue
        if isinstance(item, ast.Constant) and isinstance(item.value, str):
            yield item.value
        else:
            pending.extend(ast.iter_child_nodes(item))


def files_of(literal, build, repository):
    """The source files of this repository a literal names in `build`: by path, by label, or as a glob's pattern."""
    if "*" in literal:
        return {path for path in build.parent.glob(literal) if path.suffix in SOURCE_SUFFIXES and in_package(path, build.parent)}
    if pathlib.PurePosixPath(literal).suffix not in SOURCE_SUFFIXES or literal.startswith("@"):
        return set()
    if literal.startswith("//"):
        package, _, name = literal[2:].partition(":")
        return {repository / package / name}
    return {build.parent / literal.lstrip(":")}


def listed_by(value, build, repository):
    """The files a test rule's attribute lists, where they are written out.

    A glob's exclusions are taken off, and so is everything written under
    them: a nested or conditional exclusion takes off more than Bazel would,
    which can only keep a file from being called a test.
    """
    files, pending = set(), [value]
    while pending:
        node = pending.pop()
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "glob":
            keywords = {keyword.arg: keyword.value for keyword in node.keywords}
            include = node.args[0] if node.args else keywords.get("include")
            found = set().union(*(files_of(item, build, repository) for item in literals(include))) if include is not None else set()
            if "exclude" in keywords:
                found -= set().union(*(files_of(item, build, repository) for item in literals(keywords["exclude"])))
            files |= found
        elif isinstance(node, ast.Constant) and isinstance(node.value, str):
            files |= files_of(node.value, build, repository)
        else:
            pending.extend(ast.iter_child_nodes(node))
    return {path.relative_to(repository).as_posix() for path in files if path.is_file()}


# A word of a string that may be a file's name: it may hold dots and dashes.
NAME_WORD = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.+-]*")


def name_words(text):
    """The words of `text` a file could be named by, each also without its suffixes."""
    words = set()
    for word in NAME_WORD.findall(text):
        while word:
            words.add(word)
            word = word.rpartition(".")[0]
    return words


def has_computed_glob(tree, skip):
    """Whether a glob under `tree`, outside the nodes in `skip`, takes patterns that are not written out as strings."""
    pending = [tree]
    while pending:
        node = pending.pop()
        if id(node) in skip:
            continue
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "glob":
            keywords = {keyword.arg: keyword.value for keyword in node.keywords}
            include = node.args[0] if node.args else keywords.get("include")
            written_out = isinstance(include, (ast.List, ast.Tuple)) and all(
                isinstance(item, ast.Constant) and isinstance(item.value, str) for item in include.elts
            )
            if not written_out:
                return True
        pending.extend(ast.iter_child_nodes(node))
    return False


def test_only_files(root, repository):
    """Source files that only test rules name.

    Each BUILD.bazel under `root` is read as syntax. A file counts when the
    `srcs`, `hdrs` or `textual_hdrs` of a test rule list it and nothing
    outside the test rules of any BUILD.bazel could be naming it. Outside
    them every string is taken for a possible name: a file is named when a
    string there holds its name, with or without the suffix, as a word, or
    matches it as a glob's pattern, whatever the glob excludes. A glob whose
    patterns are not written out as strings is taken to name every file of
    its package. So a list a variable holds, a label under any repository
    name, a name put together from a stem and a suffix and a pattern put
    together from parts all count. That leaves some tests to their names. A
    file's name computed in a way that splits the stem is not seen.
    """
    in_tests, matched, words = set(), set(), set()
    for build in root.rglob("BUILD.bazel"):
        text = build.read_text(errors="replace")
        try:
            tree = ast.parse(text)
        except SyntaxError:
            # Nothing in a file that cannot be read is known to be a test rule.
            words |= name_words(text)
            continue
        rules = [node for node in ast.walk(tree) if is_test_rule(node)]
        for rule in rules:
            for keyword in rule.keywords:
                if keyword.arg in ("srcs", "hdrs", "textual_hdrs"):
                    in_tests |= listed_by(keyword.value, build, repository)
        outside = frozenset(id(rule) for rule in rules)
        patterns = [literal for literal in literals(tree, skip=outside) if "*" in literal]
        if has_computed_glob(tree, outside):
            patterns.append("**/*")
        for literal in literals(tree, skip=outside):
            words |= name_words(literal)
        for pattern in patterns:
            matched |= {path.relative_to(repository).as_posix() for path in files_of(pattern, build, repository) if path.is_file()}
    return {name for name in in_tests - matched if pathlib.PurePosixPath(name).stem not in words}


def test_files(root, repository, names):
    """Which of `names` are tests: by their path, or because only test rules list them."""
    only = test_only_files(root, repository)
    return {name for name in names if name in only or any(marker in name for marker in TEST_MARKERS)}


def opens_body(text, index):
    """Whether the parenthesis at `index` is a parameter list that a function
    body follows: its matching parenthesis, and then a brace. Counting the
    parentheses is what keeps a lambda among the arguments of a call, or in a
    default argument of a declaration, from reading as the body."""
    depth = 0
    for position in range(index, len(text)):
        if text[position] == "(":
            depth += 1
        elif text[position] == ")":
            depth -= 1
            if depth == 0:
                return re.match(r"\s*\{", text[position + 1 :]) is not None
    return False


def published_definitions(tree, names):
    """Which of `names` a C or C++ source under `tree` defines, and where. A
    definition starts in the first column, as the SDK's sources write them,
    takes parameters and opens a body; comments and literals are removed first,
    so a mention does not count. This is a search of text. It does not
    evaluate preprocessor conditions, and it would miss an indented definition
    or one in a header."""
    heads = {name: re.compile(r"(?m)^(?:[A-Za-z_][\w \t\*]*[ \t\*])?" + re.escape(name) + r"[ \t]*\(") for name in names}
    found = collections.defaultdict(list)
    for path in sorted(tree.rglob("*")):
        if path.suffix not in {".c", ".cc", ".cpp"} or not path.is_file():
            continue
        text = NOISE.sub(lambda match: " " if match.group(0)[0] == "/" else '""', path.read_text(errors="replace"))
        for name, head in heads.items():
            if name in text and any(opens_body(text, match.end() - 1) for match in head.finditer(text)):
                found[name].append(path.relative_to(tree).as_posix())
    return found


def sdk_version(includes):
    """What the SDK says it is, from the version file beside its headers."""
    version = includes.parent / "version"
    if version.is_file():
        fields = dict(line.split(":", 1) for line in version.read_text(errors="replace").splitlines() if ":" in line)
        if "Version" in fields:
            return "DeepStream " + fields["Version"].strip()
    return "version file not found beside " + str(includes)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sdk-includes", required=True, type=pathlib.Path)
    parser.add_argument("--sdk-sources", type=pathlib.Path, help="the SDK's published sources, to report where each function is defined")
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=pathlib.Path)
    arguments = parser.parse_args()
    if not arguments.sdk_includes.is_dir():
        sys.exit(f"No DeepStream headers at {arguments.sdk_includes}")
    if arguments.sdk_sources and not arguments.sdk_sources.is_dir():
        sys.exit(f"No SDK sources at {arguments.sdk_sources}")
    root = arguments.root
    sources = {}
    for path in sorted((root / "src").rglob("*")):
        if path.suffix in SOURCE_SUFFIXES and path.is_file():
            sources[path.relative_to(root).as_posix()] = path.read_text(errors="replace")
    headers = sdk_headers(arguments.sdk_includes, sources.values())
    kinds = sdk_names(list(headers.values()))
    if not kinds:
        sys.exit(f"No SDK names found under {arguments.sdk_includes}")
    by_basename = collections.defaultdict(list)
    for relative in sources:
        by_basename[pathlib.PurePosixPath(relative).name].append(relative)

    tagged = {relative for relative, raw in sources.items() if LICENCE in head_comments(raw)}
    includes = {
        relative: {
            target
            for name in INCLUDE.findall(COMMENTS.sub(" ", raw))
            for target in resolve_include(name, relative, sources, by_basename)
        }
        for relative, raw in sources.items()
    }
    # A file is tied to a tagged header when it includes one, or includes a
    # first-party header that is tied to one. Iterate to the fixed point.
    tied = set()
    changed = True
    while changed:
        changed = False
        for relative, targets in includes.items():
            if relative in tied or relative in tagged:
                continue
            if any(target in tied or (target in tagged and pathlib.PurePosixPath(target).suffix in HEADER_SUFFIXES) for target in targets):
                tied.add(relative)
                changed = True
    built = built_files(root / "src", root)
    tests = test_files(root / "src", root, sources)

    def tier(relative):
        if relative in tests:
            return "test"
        if relative not in built:
            return "unbuilt"
        if relative in tagged:
            return "nvidia-tagged"
        if relative.startswith(NVIDIA_ONLY_DIRECTORIES) or relative in NVIDIA_SIDE_FILES:
            return "nvidia-side"
        if relative in tied:
            return "includes-tagged"
        return "portable"

    # name -> tier -> {file: uses}
    uses = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
    files = collections.defaultdict(set)
    lines_by_tier = collections.defaultdict(collections.Counter)
    for relative, raw in sources.items():
        where = tier(relative)
        parts = relative.split("/")
        group = "/".join(parts[:3]) if len(parts) > 3 else "/".join(parts[:2])
        lines_by_tier[group][where] += raw.count("\n")
        for name in IDENTIFIER.findall(strip_noise(raw)):
            if name in kinds:
                uses[name][where][relative] += 1
                files[where].add(relative)

    tier_names = [name for name, _ in TIERS]
    lines = [
        "# DeepStream names used by first-party code",
        "",
        "Generated by `scripts/batch_contract_inventory.py`. Do not edit by hand.",
        f"SDK headers: {sdk_version(arguments.sdk_includes)}.",
        "",
        "A name is counted when it is declared in a DeepStream header that first-party",
        f"code includes, or in an SDK header one of those includes ({len(headers)} headers), and",
        "it appears in `src/` as code: comments, string literals and `#include` lines",
        "are ignored. Its kind comes from the SDK declaration. Macros, enumerators and",
        "types are taken from their declarations whatever they are called; functions",
        "are recognised by the SDK's name prefixes, because the headers' inline code",
        "also calls GLib and libc. Struct members are not listed: a regular expression",
        "cannot tell which struct a member belongs to. Names the SDK also",
        "declares but this repository defines are not counted. The tiers come from",
        "the text of the sources and BUILD files, not from a build: `unbuilt` in",
        "particular is a file that no BUILD file names, by path, by label or through",
        "a glob. A glob's exclusions are not applied, so a file it excludes still",
        "counts as built. Includes are read from the source with comments removed;",
        "preprocessor conditions are not evaluated.",
        "",
        "Tiers, first match wins:",
        "",
    ]
    order = ("test", "unbuilt", "nvidia-tagged", "nvidia-side", "includes-tagged", "portable")
    descriptions = dict(TIERS)
    for name in order:
        lines.append(f"- **{name}**: {descriptions[name]}")
    lines += [
        "",
        f"{len(tagged)} source files in `src/` carry the NVIDIA tag, tests included, in",
        f"{sum(sources[relative].count(chr(10)) for relative in tagged):,} lines.",
        "",
        "| Tier | Files | Distinct names | Uses |",
        "| --- | ---: | ---: | ---: |",
    ]
    for where in tier_names:
        distinct = [name for name in uses if uses[name][where]]
        total = sum(sum(uses[name][where].values()) for name in distinct)
        lines.append(f"| {where} | {len(files[where])} | {len(distinct)} | {total} |")

    portable = sorted(
        (name for name in uses if uses[name]["portable"]),
        key=lambda name: (-sum(uses[name]["portable"].values()), name),
    )
    lines += ["", "Portable tier by kind:", ""]
    lines.append(", ".join(f"{sum(1 for name in portable if kinds[name] == label)} {label}s" for label in KINDS) + ".")

    lines += [
        "",
        "## Lines of source by tier",
        "",
        "`wc -l` over C, C++ and CUDA sources, headers and included fragments (" + ", ".join(f"`{suffix}`" for suffix in sorted(SOURCE_SUFFIXES)) + "). Directories with fewer than",
        "500 lines outside tests are folded into their parent row.",
        "",
        "| Directory | " + " | ".join(tier_names) + " |",
        "| --- | " + " | ".join("---:" for _ in tier_names) + " |",
    ]
    folded = collections.defaultdict(collections.Counter)
    for group, counter in lines_by_tier.items():
        outside_tests = sum(count for where, count in counter.items() if where != "test")
        target = group if outside_tests >= 500 else "/".join(group.split("/")[:2]) + "/(other)"
        folded[target].update(counter)
    totals = collections.Counter()
    for group in sorted(folded):
        counter = folded[group]
        totals.update(counter)
        lines.append(f"| `{group}` | " + " | ".join(f"{counter[where]:,}" if counter[where] else "" for where in tier_names) + " |")
    lines.append("| **Total** | " + " | ".join(f"**{totals[where]:,}**" for where in tier_names) + " |")

    for label in KINDS:
        group = [name for name in portable if kinds[name] == label]
        if not group:
            continue
        lines += [
            "",
            f"## Portable tier: {label}s ({len(group)})",
            "",
            "| Name | Uses | Files | Directories |",
            "| --- | ---: | ---: | --- |",
        ]
        for name in group:
            counter = uses[name]["portable"]
            directories = sorted({pathlib.PurePosixPath(file).parent.as_posix() for file in counter})
            shown = ", ".join(f"`{directory}`" for directory in directories[:4])
            if len(directories) > 4:
                shown += f", and {len(directories) - 4} more"
            lines.append(f"| `{name}` | {sum(counter.values())} | {len(counter)} | {shown} |")

    if arguments.sdk_sources:
        functions = [name for name in portable if kinds[name] == "function"]
        defined = published_definitions(arguments.sdk_sources, functions)
        missing = [name for name in functions if not defined[name]]
        lines += [
            "",
            "## Portable tier: where the functions are defined",
            "",
            f"Searched: the C and C++ sources under `{arguments.sdk_sources}`. A function is",
            "found when a source file there defines it: its name in the first column,",
            "parameters and a body. This is a search of text: it does not evaluate",
            "preprocessor conditions, and the list is confirmed by linking, not by this",
            "table. For a function that is not found, no source was found; the SDK ships",
            "it in a library.",
            "",
            f"{len(functions) - len(missing)} of the {len(functions)} functions are defined in those sources. "
            f"{len(missing)} are not: " + ", ".join(f"`{name}`" for name in sorted(missing)) + ".",
            "",
            "| Function | Uses | Defined in |",
            "| --- | ---: | --- |",
        ]
        for name in functions:
            where = ", ".join(f"`{file}`" for file in defined[name]) or "not published"
            lines.append(f"| `{name}` | {sum(uses[name]['portable'].values())} | {where} |")

    lines += ["", "## Portable tier: files by use count", "", "| File | Uses | Distinct names |", "| --- | ---: | ---: |"]
    per_file = collections.Counter()
    per_file_names = collections.defaultdict(set)
    for name in portable:
        for file, count in uses[name]["portable"].items():
            per_file[file] += count
            per_file_names[file].add(name)
    for file, count in per_file.most_common():
        lines.append(f"| `{file}` | {count} | {len(per_file_names[file])} |")

    lines += [
        "",
        "## Files tied to a tagged header",
        "",
        "Untagged files outside tests that include a tagged header, directly or",
        "through another first-party header.",
        "",
        "| File | Lines | SDK name uses |",
        "| --- | ---: | ---: |",
    ]
    for relative in sorted(sources):
        if tier(relative) != "includes-tagged":
            continue
        count = sum(uses[name]["includes-tagged"][relative] for name in uses)
        lines.append(f"| `{relative}` | {sources[relative].count(chr(10)):,} | {count} |")

    # Counts the design quotes, so they can be reproduced instead of disputed.
    production = {relative: raw for relative, raw in sources.items() if tier(relative) != "test"}
    literal = re.compile(r'"((?:\\.|[^"\\\n])*)"')
    nvmm_all = nvmm_production = nvmm_longer = 0
    for relative, raw in sources.items():
        for text_literal in literal.findall(raw):
            count = text_literal.count("memory:NVMM")
            nvmm_all += count
            nvmm_longer += count if text_literal != "memory:NVMM" else 0
            nvmm_production += count if relative in production else 0
    surface_casts = sum(
        len(re.findall(r"(?:static_cast|reinterpret_cast)<\s*NvBufSurface\s*\*\s*>|\(\s*NvBufSurface\s*\*\s*\)", raw))
        for raw in production.values()
    )
    config_header = sources.get("src/apps/apps-common/deepstream_config.h", "")
    # deepstream_config.h also names stock elements such as queue and tee.
    factories = set(re.findall(r'#define\s+NVDS_ELEM_\w+\s+"(nv[a-z0-9_]+)"', config_header))
    naming = sorted(
        relative
        for relative, raw in production.items()
        if relative != "src/apps/apps-common/deepstream_config.h"
        and any(name in factories for name in literal.findall(raw))
    )
    word = re.compile(r"\b(?:" + "|".join(sorted(factories)) + r")\b") if factories else None
    mentioning = sorted(
        relative
        for relative, raw in production.items()
        if relative != "src/apps/apps-common/deepstream_config.h"
        and word
        and any(word.search(text_literal) for text_literal in literal.findall(raw))
    )
    npp = sorted({name for raw in production.values() for name in re.findall(r"\b(nppi\w+)\s*\(", strip_noise(raw))})
    tensorrt = sorted(
        relative
        for relative, raw in production.items()
        if re.search(r'#\s*include\s*[<"]Nv(?:Infer|Onnx)|\bnvinfer1::', raw)
        and not relative.startswith("src/libs/nvdsinfer_custom_impl_Yolo/")
    )
    kernels = 0
    for build in sorted((root / "src").rglob("BUILD.bazel")):
        kernels += len(re.findall(r"^gpu_library\(", build.read_text(errors="replace"), flags=re.M))
    tagged_configs = sorted(
        path.relative_to(root).as_posix()
        for path in sorted((root / "configs").rglob("*"))
        if path.is_file() and LICENCE in path.read_text(errors="replace")[:4000]
    )
    lines += [
        "",
        "## Other counts",
        "",
        "| What | Count |",
        "| --- | ---: |",
        f"| `memory:NVMM` in string literals, tests included | {nvmm_all} |",
        f"| of those, inside a longer literal such as a caps string | {nvmm_longer} |",
        f"| of those, outside tests | {nvmm_production} |",
        f"| Casts to `NvBufSurface*` outside tests | {surface_casts} |",
        f"| Files outside tests, other than `deepstream_config.h`, with a literal equal to one of its {len(factories)} NVIDIA factory names | {len(naming)} |",
        f"| of all such files, those with one of those names anywhere inside a literal, such as a launch string | {len(mentioning)} |",
        f"| NPP functions called | {len(npp)}: {', '.join('`' + name + '`' for name in npp)} |",
        f"| Files outside the nvinfer parser that use TensorRT | {len(tensorrt)}: {', '.join('`' + name + '`' for name in tensorrt)} |",
        f"| `gpu_library` targets under `src/` | {kernels} |",
        f"| Config files that carry the NVIDIA tag | {len(tagged_configs)}: {', '.join('`' + name + '`' for name in tagged_configs)} |",
    ]

    text = "\n".join(lines) + "\n"
    if arguments.output:
        arguments.output.write_text(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
