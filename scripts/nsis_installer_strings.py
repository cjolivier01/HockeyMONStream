#!/usr/bin/env python3
r"""Print the texts compiled into an NSIS installer, one per line.

    scripts/nsis_installer_strings.py INSTALLER.exe [MINIMUM_LENGTH]
    scripts/nsis_installer_strings.py --files INSTALLER.exe

The Windows/WSL bootstrapper is built with "SetCompressor /SOLID lzma", so its
dialog texts sit in one LZMA stream with its payload and `strings` shows none
of them.  This finds NSIS's first header, decompresses the header block that
follows it and prints the UTF-16 text runs in that block: what the installer
will show and the commands it will start, as the compiler stored them.  A text
that holds a runtime variable is printed as the pieces around it.

With --files it prints these instructions instead, in the order the compiler
stored them and with their variables named: SetOutPath, CreateDirectory, File,
WriteUninstaller, Delete and RMDir, which make and remove files and
directories.  CreateShortcut, Rename, CopyFiles and what a plug-in writes are
not among them.

    SetOutPath $INSTDIR\third_party
    File DeepStream-Yolo-LICENSE.txt
    WriteUninstaller $INSTDIR\Uninstall.exe
    uninstaller:
    Delete $INSTDIR\LICENSE.md
    RMDir $INSTDIR

A File is named as the installer will write it: a bare name goes to the
directory of the SetOutPath that ran before it.  The lines after
"uninstaller:" are the instructions of the uninstaller, which a solid
installer carries in its data with a header of its own.  The list is what was
compiled, not what will run: an instruction that a jump skips is in it, and
one the preprocessor left out is not.  It reads the layout and the instruction
numbers NSIS 3 gives a Unicode installer for 32-bit x86.

The installer is only read.  Nothing in it is executed or written to disk.
The decompression is bounded: by the length the installer states for its
header, and with --files by MAXIMUM_STREAM_BYTES of its data.
"""

import lzma
import struct
import sys
import zlib

FIRST_HEADER_SIGNATURE = b"\xef\xbe\xad\xdeNullsoftInst"
FIRST_HEADER_SIZE = 28
MAXIMUM_HEADER_BYTES = 16 * 1024 * 1024
MAXIMUM_STREAM_BYTES = 64 * 1024 * 1024

# A header block starts with an integer of flags and eight (offset, count)
# pairs.  The third pair is the instructions; the strings lie between the
# offsets of the fourth and the fifth.
INSTRUCTIONS_PAIR, STRINGS_PAIR, AFTER_STRINGS_PAIR = 2, 3, 4
PAIRS_END = 4 + 8 * 8
# An instruction is seven integers: what it does, then six parameters.  These
# are NSIS 3's numbers for the instructions that write or remove a file.
INSTRUCTION_BYTES = 28
CREATE_DIRECTORY = 11
EXTRACT_FILE = 20
DELETE_FILE = 21
REMOVE_DIRECTORY = 23
WRITE_UNINSTALLER = 62
# Delete's and RMDir's second parameter.
REMOVE_RECURSIVELY, REMOVE_AT_REBOOT = 2, 4
# In a string, each of these codes is followed by one more character.
LANGUAGE_STRING, SHELL_FOLDER, VARIABLE, LITERAL = 1, 2, 3, 4
VARIABLES = (
    [f"${digit}" for digit in range(10)]
    + [f"$R{digit}" for digit in range(10)]
    + ["$CMDLINE", "$INSTDIR", "$OUTDIR", "$EXEDIR", "$LANGUAGE", "$TEMP", "$PLUGINSDIR"]
    + ["$EXEPATH", "$EXEFILE", "$HWNDPARENT", "$_CLICK", "$_OUTDIR"]
)


def lzma_decoder(properties):
    """A decoder for NSIS's LZMA framing: five property bytes, then the stream."""
    if len(properties) != 5 or properties[0] >= 9 * 5 * 5:
        raise ValueError("not LZMA properties")
    literal_context = properties[0] % 9
    literal_position = (properties[0] // 9) % 5
    position = properties[0] // 45
    dictionary = max(struct.unpack("<I", properties[1:5])[0], 4096)
    return lzma.LZMADecompressor(
        format=lzma.FORMAT_RAW,
        filters=[
            {
                "id": lzma.FILTER_LZMA1,
                "dict_size": dictionary,
                "lc": literal_context,
                "lp": literal_position,
                "pb": position,
            }
        ],
    )


def header_block(installer):
    """The installer's uncompressed header block and how it was stored."""
    signature = installer.find(FIRST_HEADER_SIGNATURE)
    if signature < 4:
        raise ValueError("no NSIS first header")
    start = signature - 4
    # The first header and the four bytes after it are read below as they are.
    if len(installer) < start + FIRST_HEADER_SIZE + 4:
        raise ValueError("ends inside or right after its first header")
    header_length = struct.unpack("<i", installer[start + 20 : start + 24])[0]
    if not 0 < header_length <= MAXIMUM_HEADER_BYTES:
        raise ValueError(f"implausible header length {header_length}")
    body = installer[start + FIRST_HEADER_SIZE :]
    problems = []

    # Solid compression: one stream holding an int32 length, the header, then
    # the payload.  Only the length and the header are decompressed.
    try:
        prefix = lzma_decoder(body[:5]).decompress(body[5:], header_length + 4)
        if len(prefix) == header_length + 4 and struct.unpack("<i", prefix[:4])[0] == header_length:
            return "solid lzma", prefix[4:]
        problems.append("solid lzma: the stream does not start with the header's length")
    except (lzma.LZMAError, ValueError) as error:
        problems.append(f"solid lzma: {error}")

    # Not solid: an int32 whose top bit says the header is compressed and whose
    # other bits are the stored size.
    stored = struct.unpack("<I", body[:4])[0]
    if stored & 0x80000000:
        compressed = body[4 : 4 + (stored & 0x7FFFFFFF)]
        try:
            block = lzma_decoder(compressed[:5]).decompress(compressed[5:], header_length)
            if len(block) == header_length:
                return "lzma", block
            problems.append("lzma: short header")
        except (lzma.LZMAError, ValueError) as error:
            problems.append(f"lzma: {error}")
        try:
            block = zlib.decompressobj(-zlib.MAX_WBITS).decompress(compressed, header_length)
            if len(block) == header_length:
                return "zlib", block
            problems.append("zlib: short header")
        except zlib.error as error:
            problems.append(f"zlib: {error}")
    elif stored == header_length:
        return "stored", body[4 : 4 + header_length]
    raise ValueError("unreadable header block (" + "; ".join(problems) + ")")


def text_runs(block, minimum):
    """Runs of printable UTF-16LE characters, at either byte alignment."""
    seen = set()
    for shift in (0, 1):
        run = []
        for index in range(shift, len(block) - 1, 2):
            code = block[index] | (block[index + 1] << 8)
            if 0x20 <= code < 0x7F:
                run.append(chr(code))
                continue
            text = "".join(run)
            run = []
            if len(text) >= minimum and text not in seen:
                seen.add(text)
                yield text
        text = "".join(run)
        if len(text) >= minimum and text not in seen:
            seen.add(text)
            yield text


def string_at(strings, index):
    """The string that starts at a character index, with its variables named.

    A negative index is not a place in the strings: it stands for a string of
    the installer's language tables, whose text depends on the language.
    """
    if index < 0:
        return f"$LANGUAGE_STRING[{-index - 1}]"
    text = []
    position = 2 * index
    while 0 <= position < len(strings) - 1:
        code = strings[position] | (strings[position + 1] << 8)
        position += 2
        if code == 0:
            return "".join(text)
        if code > LITERAL:
            text.append(chr(code))
            continue
        if position >= len(strings) - 1:
            break
        following = strings[position] | (strings[position + 1] << 8)
        position += 2
        # A variable's or a language string's number is stored seven bits to a byte.
        number = (following & 0x7F) | ((following & 0x7F00) >> 1)
        if code == LITERAL:
            text.append(chr(following))
        elif code == VARIABLE:
            text.append(VARIABLES[number] if number < len(VARIABLES) else f"$VARIABLE[{number}]")
        elif code == SHELL_FOLDER:
            text.append(f"$SHELL[{following:#06x}]")
        else:
            text.append(f"$LANGUAGE_STRING[{number}]")
    raise ValueError(f"a string at character {index} that does not end inside the strings")


def file_instructions(block):
    """(text, parameters) for each instruction of a header block that writes or removes a file."""
    if len(block) < PAIRS_END:
        raise ValueError("short header block")
    pairs = [struct.unpack("<ii", block[4 + 8 * pair : 12 + 8 * pair]) for pair in range(8)]
    instructions, count = pairs[INSTRUCTIONS_PAIR]
    strings_start, strings_end = pairs[STRINGS_PAIR][0], pairs[AFTER_STRINGS_PAIR][0]
    if not (
        count >= 0
        and PAIRS_END <= instructions <= instructions + INSTRUCTION_BYTES * count <= strings_start
        and strings_start <= strings_end <= len(block)
    ):
        raise ValueError("not the header layout of an NSIS 3 Unicode installer for 32-bit x86")
    strings = block[strings_start:strings_end]
    for number in range(count):
        start = instructions + INSTRUCTION_BYTES * number
        which, *parameters = struct.unpack("<7i", block[start : start + INSTRUCTION_BYTES])
        if which == CREATE_DIRECTORY:
            text = "SetOutPath " if parameters[1] else "CreateDirectory "
            text += string_at(strings, parameters[0])
        elif which == EXTRACT_FILE:
            text = "File " + string_at(strings, parameters[1])
        elif which in (DELETE_FILE, REMOVE_DIRECTORY):
            text = "Delete " if which == DELETE_FILE else "RMDir "
            text += "/r " if parameters[1] & REMOVE_RECURSIVELY else ""
            text += "/REBOOTOK " if parameters[1] & REMOVE_AT_REBOOT else ""
            text += string_at(strings, parameters[0])
        elif which == WRITE_UNINSTALLER:
            text = "WriteUninstaller " + string_at(strings, parameters[0])
        else:
            continue
        yield text, parameters


def uninstaller_header_block(installer, data_offset):
    """The header block of the uninstaller a solid installer carries at data_offset of its data.

    The data follow the installer's header in the same stream.  There the
    uninstaller is its icon and then an installer image of its own: a first
    header and a stream that starts with its header block.
    """
    start = installer.find(FIRST_HEADER_SIGNATURE) - 4
    header_length = struct.unpack("<i", installer[start + 20 : start + 24])[0]
    body = installer[start + FIRST_HEADER_SIZE :]
    stream = lzma_decoder(body[:5]).decompress(body[5:], MAXIMUM_STREAM_BYTES)
    data = stream[4 + header_length :]
    if not 0 <= data_offset < len(data):
        raise ValueError(f"no uninstaller at {data_offset} of {len(data)} bytes of data")
    return header_block(data[data_offset:])


def file_commands(installer):
    """The lines --files prints: the installer's instructions, then its uninstaller's."""
    kind, block = header_block(installer)
    uninstaller_offset = None
    for text, parameters in file_instructions(block):
        yield text
        if text.startswith("WriteUninstaller "):
            uninstaller_offset = parameters[1]
    if uninstaller_offset is None:
        return
    if kind != "solid lzma":
        raise ValueError(f"stored as {kind}: only a solid installer's uninstaller is read")
    yield "uninstaller:"
    try:
        _, block = uninstaller_header_block(installer, uninstaller_offset)
    except (lzma.LZMAError, ValueError) as error:
        raise ValueError(f"the uninstaller in the installer's data: {error}") from error
    for text, _ in file_instructions(block):
        yield text


def main(arguments):
    files = arguments[1:2] == ["--files"]
    if files:
        arguments = arguments[:1] + arguments[2:]
    if len(arguments) not in ((2,) if files else (2, 3)):
        print(__doc__, file=sys.stderr)
        return 2
    try:
        with open(arguments[1], "rb") as handle:
            installer = handle.read()
        if files:
            lines = list(file_commands(installer))
        else:
            _, block = header_block(installer)
            lines = text_runs(block, int(arguments[2]) if len(arguments) == 3 else 6)
    except (OSError, ValueError) as error:
        print(f"ERROR: {arguments[1]}: {error}", file=sys.stderr)
        return 1
    for line in lines:
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
