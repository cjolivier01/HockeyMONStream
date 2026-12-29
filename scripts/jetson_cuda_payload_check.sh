#!/usr/bin/env bash
# jetson_cuda_payload_check.sh CUOBJDUMP ELF...
#
# What a Jetson release binary carries of CUDA: for each of its kernel modules
# native sm_87 code for Orin and compute_87 PTX beside it, and no other target.
# A binary without CUDA code is passed by, but one of those named has to carry
# some.
set -euo pipefail

inspector=$1
shift
listing="$(dirname "${BASH_SOURCE[0]}")/jetson_cuda_payload_listing.sh"

payloads=0
for elf in "$@"; do
  cubins="$("${listing}" "${inspector}" --list-elf "${elf}")"
  ptx="$("${listing}" "${inspector}" --list-ptx "${elf}")"
  [[ -n "${cubins}${ptx}" ]] || continue
  payloads=$((payloads + 1))
  if ! grep -q '[.]sm_87[.]cubin$' <<< "${cubins}" || grep -Ev '[.]sm_87[.]cubin$' <<< "${cubins}" >/dev/null; then
    echo "ERROR: Jetson release ELF lacks native sm_87-only CUDA code: ${elf}" >&2
    printf '%s\n' "${cubins}" >&2
    exit 1
  fi
  if ! grep -q '[.]sm_87[.]ptx$' <<< "${ptx}" || grep -Ev '[.]sm_87[.]ptx$' <<< "${ptx}" >/dev/null; then
    echo "ERROR: Jetson release ELF lacks a compute_87-only PTX payload: ${elf}" >&2
    printf '%s\n' "${ptx}" >&2
    exit 1
  fi
  # cuobjdump numbers each listing by itself, so the two cannot be paired by
  # name. One list for the whole build gives every module one of each: where
  # the listings differ in length, a module lacks its native code or its PTX.
  # The rule is for binaries the C++ toolchain links, as Bazel's are. A program
  # of one module that nvcc 13.2 compiled and linked in one command listed two
  # native images and one PTX, and is refused here as well.
  if [[ $(wc -l <<< "${cubins}") -ne $(wc -l <<< "${ptx}") ]]; then
    echo "ERROR: Jetson release ELF lacks native sm_87 code or compute_87 PTX for a kernel module: ${elf}" >&2
    printf '%s\n' "${cubins}" "${ptx}" >&2
    exit 1
  fi
done
if [[ "${payloads}" -eq 0 ]]; then
  echo "ERROR: no CUDA payloads were found in the Jetson release binaries." >&2
  exit 1
fi
echo "Jetson CUDA payloads: ${payloads} of $# binaries carry native sm_87 code and compute_87 PTX"
