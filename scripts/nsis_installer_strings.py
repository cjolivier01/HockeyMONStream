#!/usr/bin/env python3
"""Print the texts compiled into an NSIS installer, one per line.

    scripts/nsis_installer_strings.py INSTALLER.exe [MINIMUM_LENGTH]

The Windows/WSL bootstrapper is built with "SetCompressor /SOLID lzma", so its
dialog texts sit in one LZMA stream with its payload and `strings` shows none
of them.  This finds NSIS's first header, decompresses the header block that
follows it and prints the UTF-16 text runs in that block: what the installer
will show and the commands it will start, as the compiler stored them.  A text
that holds a runtime variable is printed as the pieces around it.

The installer is only read.  Nothing in it is executed or written to disk, and
the decompression is bounded by the length the installer states for its header.
"""

import lzma
import struct
import sys
import zlib

FIRST_HEADER_SIGNATURE = b"\xef\xbe\xad\xdeNullsoftInst"
FIRST_HEADER_SIZE = 28
MAXIMUM_HEADER_BYTES = 16 * 1024 * 1024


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


def main(arguments):
    if len(arguments) not in (2, 3):
        print(__doc__, file=sys.stderr)
        return 2
    minimum = int(arguments[2]) if len(arguments) == 3 else 6
    try:
        with open(arguments[1], "rb") as handle:
            installer = handle.read()
        _, block = header_block(installer)
    except (OSError, ValueError) as error:
        print(f"ERROR: {arguments[1]}: {error}", file=sys.stderr)
        return 1
    for text in text_runs(block, minimum):
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
