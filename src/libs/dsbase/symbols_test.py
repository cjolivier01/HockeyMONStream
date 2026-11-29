#!/usr/bin/env python3
"""The base library exports the SDK's names and nothing else, and no consumer
carries a copy of them.

    symbols_test.py LIBRARY EXPORTS_SCRIPT CONSUMER...

The library holds process-wide state, so a second copy of any of its functions
in a plugin or an executable would be a second registry. Static symbols count:
a stray static copy in an executable shadows the library for every plugin.
"""

import fnmatch
import re
import subprocess
import sys


def symbols(path, *flags):
    output = subprocess.run(["nm", *flags, path], capture_output=True, text=True, check=True).stdout
    return {line.split()[-1].split("@")[0] for line in output.splitlines() if len(line.split()) >= 3}


def main():
    library, script, *consumers = sys.argv[1:]
    text = open(script).read()
    exported_block = text[text.index("global:") : text.index("local:")]
    patterns = re.findall(r"([A-Za-z_][\w*]*);", exported_block)
    exported = symbols(library, "-D", "--defined-only")
    problems = [f"{library} exports {name}, which no pattern in {script} allows" for name in sorted(exported)
                if not any(fnmatch.fnmatchcase(name, pattern) for pattern in patterns)]
    if not any(name.startswith("nvds_") for name in exported) or not any(name.startswith("NvBufSurface") for name in exported):
        problems.append(f"{library} does not export the SDK's names")
    for consumer in consumers:
        defined = symbols(consumer, "--defined-only")
        # A stripped binary has nothing to compare, and would pass for the
        # wrong reason. A plugin has no entry point, so this asks only that
        # the table is there.
        if not defined:
            problems.append(f"{consumer} has no symbol table to check")
        copies = sorted(exported & defined)
        problems += [f"{consumer} defines {name}, which belongs to the base library" for name in copies]
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        sys.exit(1)
    print(f"{len(exported)} exported names, all the SDK's or this library's; {len(consumers)} consumers carry no copy")


if __name__ == "__main__":
    main()
