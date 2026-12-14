#!/usr/bin/env python3
"""Reject synchronous owned-device allocation in one or more source checkouts."""
import re
import subprocess
import sys
from pathlib import Path

# Imported DMA-BUF storage requires this SDK unmap; it was never allocated by us.
EXCEPTIONS = {("src/libs/gpu/vaapi/VaHipFrame.cpp", "hipFree")}
CALL = re.compile(r"\b(cudaMalloc|cudaMallocPitch|cudaMalloc3D|cudaMallocManaged|cudaFree|hipMalloc|hipMallocPitch|hipMalloc3D|hipMallocManaged|hipFree|cuMemAlloc(?:_v2|Pitch(?:_v2)?|Managed)?|cuMemFree(?:_v2)?)\s*\(")
NON_CODE = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', re.S)
SUFFIXES = {".h", ".hpp", ".cuh", ".c", ".cc", ".cpp", ".cu", ".inl"}

def check(root):
    failed = False
    files = subprocess.check_output(["git", "ls-files", "-z"], cwd=root).decode().split("\0")
    for name in files:
        path = root / name
        if path.suffix not in SUFFIXES or not path.is_file():
            continue
        source = path.read_text()
        code = NON_CODE.sub(lambda m: "\n" * m.group().count("\n"), source)
        for match in CALL.finditer(code):
            if (name, match[1]) in EXCEPTIONS:
                continue
            line = code.count("\n", 0, match.start()) + 1
            print(f"{root.name}/{name}:{line}: use stream-ordered device allocation, found {match[1]}")
            failed = True
    return failed

if __name__ == "__main__":
    roots = [Path(p).resolve() for p in sys.argv[1:]] or [Path(__file__).resolve().parents[1]]
    sys.exit(any([check(root) for root in roots]))
