#!/usr/bin/env python3
"""The sources that ask the factory table spell none of NVIDIA's answers out themselves.

    FactoryTableNamesTest.py NVIDIA_SIDE NAMES_HEADER... -- SOURCE...

NVIDIA's side of the table (DeepStreamFactoryTable.cpp) answers each entry with a name: a macro of
deepstream_config.h, the converter's constant of program/VideoConverter.h, or a string. A source that
asks the table and also writes one of those names where an element is made has stopped asking there, and
on NVIDIA no launch can tell, because the name is the same. So this reads the sources: no token of a
SOURCE is one of the names NVIDIA's side returns, as it writes them or as the string they stand for.

A string that only holds a name, as a message does ("... expected nvvideoconvert or dsxvideoconvert"), is
another token and is not looked at: a message makes no element. Comments are left out.
"""
import re
import sys

TOKEN = re.compile(
    r"""
    (?P<comment>//[^\n]*|/\*.*?\*/)
  | (?P<string>"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')
  | (?P<word>[A-Za-z_]\w*)
  | (?P<other>.)
    """,
    re.S | re.X,
)


def tokens(text):
    """(token, line) for every string and word of `text` outside comments."""
    out, line, position = [], 1, 0
    for match in TOKEN.finditer(text):
        line += text.count("\n", position, match.start())
        position = match.start()
        if match.lastgroup in ("string", "word"):
            out.append((match.group(0), line))
    return out


def answers(side):
    """What each function of NVIDIA's side returns, as written: the last token before the `;`."""
    found = re.findall(r"\breturn\s+([^;]+);", re.sub(r"//[^\n]*", "", side))
    return [re.split(r"::", answer.strip())[-1] for answer in found]


def value(name, headers):
    """The string a macro or a character constant stands for, where a header defines it as one."""
    for header in headers:
        match = re.search(r'^\s*#\s*define\s+%s\s+("(?:\\.|[^"\\\n])*")\s*$' % re.escape(name), header, re.M)
        match = match or re.search(r'\b%s\s*\[\s*\]\s*=\s*("(?:\\.|[^"\\\n])*")' % re.escape(name), header)
        if match:
            return match.group(1)
    return None


def main():
    arguments = sys.argv[1:]
    if "--" not in arguments or arguments.index("--") < 1:
        print(__doc__, file=sys.stderr)
        return 2
    split = arguments.index("--")
    side_path, header_paths, source_paths = arguments[0], arguments[1:split], arguments[split + 1:]
    # A file that cannot be read is a failed expectation, not an exception: the test names it and ends.
    texts = {}
    for path in [side_path] + header_paths + source_paths:
        try:
            with open(path) as file:
                texts[path] = file.read()
        except OSError as error:
            print("FAILED: %s cannot be read: %s" % (path, error), file=sys.stderr)
            return 1
    side = texts[side_path]
    headers = [texts[path] for path in header_paths]
    names = {}
    for answer in answers(side):
        names[answer] = "NVIDIA's side returns it"
        if not answer.startswith('"'):
            literal = value(answer, headers)
            if literal is None:
                print("FAILED: %s, which NVIDIA's side returns, is defined as a string in none of %s"
                      % (answer, ", ".join(header_paths)), file=sys.stderr)
                return 1
            names[literal] = "it is what %s stands for" % answer
    failures = 0
    # Six entries, and each stands for one string.
    strings = sorted(name for name in names if name.startswith('"'))
    if len(answers(side)) != 6 or len(strings) != 6:
        print("FAILED: NVIDIA's side has %d answers and they stand for %d strings, not six and six: %s"
              % (len(answers(side)), len(strings), ", ".join(strings)), file=sys.stderr)
        failures += 1
    if not source_paths:
        print("FAILED: no source was named", file=sys.stderr)
        failures += 1
    checked = 0
    for path in source_paths:
        for token, line in tokens(texts[path]):
            checked += 1
            if token in names:
                print("FAILED: %s:%d names %s itself (%s): it is to ask the factory table"
                      % (path, line, token, names[token]), file=sys.stderr)
                failures += 1
    print("%s: %d sources, %d tokens, %d names of NVIDIA's side looked for"
          % ("FAILED" if failures else "PASSED", len(source_paths), checked, len(names)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
