#!/usr/bin/env bash
# Build a private ROCm 6.4.1 MIGraphX core with isolated plugin symbols. The
# vendor GPU module and SDK remain unchanged. See docs/amd-gpu.md.
set -euo pipefail
# --ensure is what `make perf-rocm` uses: reuse a valid prefix, build a missing
# one, and do nothing for an SDK this recipe does not cover.
ensure=0
if [[ ${1:-} == --ensure ]]; then
  ensure=1
  shift
fi
if [[ $# != 3 || ! $3 =~ ^[1-9][0-9]*$ ]]; then
  echo "Usage: $0 [--ensure] ROCM_ROOT NEW_PRIVATE_PREFIX BUILD_JOBS" >&2
  exit 2
fi
sdk=$(realpath -e -- "$1")
prefix=$(realpath -m -- "$2")
jobs=$3
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
patch_file=$repo/buildfiles/patches/migraphx-2.12-local-loader.patch
if [[ $prefix == "$sdk"/* || $sdk == "$prefix"/* ]]; then
  echo "Use a private prefix outside the installed ROCm SDK." >&2
  exit 2
fi
if (( !ensure )) && [[ -e $prefix ]]; then
  echo "Use a new private prefix outside the installed ROCm SDK." >&2
  exit 2
fi
# The core/plugin C++ ABI is version-specific. Never pair this source with a
# different installed release merely because the C API SONAME is compatible.
supported=1
python3 - "$sdk/include/migraphx/version.h" <<'PY' || supported=0
import re, sys
try:
    text = open(sys.argv[1]).read()
except OSError:
    raise SystemExit(1)
for name, value in [('MAJOR', '2'), ('MINOR', '12'), ('PATCH', '0'), ('TWEAK', '"7a810363"')]:
    if not re.search(r'^#define MIGRAPHX_VERSION_' + name + r'\s+' + re.escape(value) + r'\s*$', text, re.M):
        raise SystemExit(1)
PY
if (( !supported )); then
  if (( ensure )); then
    # Other releases have no qualified recipe, and not all of them need one: a
    # MIGraphX built without its MLIR compiler carries no LLVM to collide.
    printf 'No private MIGraphX core recipe for the MIGraphX under %s; using the installed core.\n' "$sdk"
    exit 0
  fi
  echo 'This recipe requires the ROCm 6.4.1 MIGraphX 2.12.0 (7a810363) SDK' >&2
  exit 1
fi
if (( ensure )) && [[ -e $prefix ]]; then
  read -r patch_hash _ < <(sha256sum "$patch_file")
  if [[ -x $prefix/run && -f $prefix/build-info.txt ]] && compgen -G "$prefix/lib/libmigraphx.so*" >/dev/null &&
      grep -Fxq "SDK: $sdk" "$prefix/build-info.txt" && grep -Fq "$patch_hash " "$prefix/build-info.txt"; then
    printf 'Using existing private MIGraphX core: %s\n' "$prefix"
    exit 0
  fi
  echo "Existing private MIGraphX core is incomplete, stale or built against another SDK: $prefix" >&2
  echo "Remove it or use a new AMD_MIGRAPHX_PREFIX." >&2
  exit 2
fi
for command in curl tar sha256sum patch cmake ninja g++ gcc; do
  command -v "$command" >/dev/null
done
mkdir -p -- "$(dirname -- "$prefix")"
work=$(mktemp -d "$(dirname -- "$prefix")/.hstream-migraphx-build-XXXXXX")
trap 'rm -rf -- "$work"' EXIT
curl --fail --location --retry 3 \
  https://codeload.github.com/ROCm/AMDMIGraphX/tar.gz/refs/tags/rocm-6.4.1 \
  --output "$work/source.tar.gz"
(cd -- "$work" && echo '25716eb8a7f73cba722cc60ba6a71fbf6459f5491a350c285cf1ec904c339095  source.tar.gz' | sha256sum --check)
mkdir -- "$work/source"
tar -xzf "$work/source.tar.gz" -C "$work/source" --strip-components=1
patch --directory="$work/source" --strip=1 --forward < "$patch_file"
# Ubuntu 24.04's msgpack package renamed its CMake target. This build-only
# compatibility alias leaves MIGraphX source and runtime contracts unchanged.
python3 - "$work/source/src/CMakeLists.txt" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
s = p.read_text()
s = s.replace('find_package(msgpackc-cxx QUIET)', '''find_package(msgpack-cxx QUIET)
if(TARGET msgpack-cxx)
    add_library(msgpackc-cxx ALIAS msgpack-cxx)
endif()
find_package(msgpackc-cxx QUIET)''').replace('if(NOT msgpackc-cxx_FOUND)', 'if(NOT TARGET msgpackc-cxx)')
p.write_text(s)
PY
cmake -S "$work/source" -B "$work/build" -G Ninja \
  -DCMAKE_C_COMPILER="$(command -v gcc)" -DCMAKE_CXX_COMPILER="$(command -v g++)" \
  -DCMAKE_PREFIX_PATH="$sdk" -DCMAKE_INSTALL_PREFIX="$work/install" \
  -DCMAKE_BUILD_TYPE=Release -DMIGRAPHX_ENABLE_GPU=OFF -DMIGRAPHX_ENABLE_PYTHON=OFF -DBUILD_TESTING=OFF
cmake --build "$work/build" --target migraphx --parallel "$jobs"
# Only the core loader changes. Keep the tested SDK GPU module, API libraries,
# code generators and headers together. The launcher supplies both library roots
# before process startup, including before any GStreamer plugin loads.
mkdir -p "$work/result/lib"
cp -a "$work/build/lib/"libmigraphx.so* "$work/result/lib/"
cp -- "$work/source/LICENSE" "$work/result/LICENSE.MIGraphX"
{
  echo '#!/usr/bin/env bash'
  echo 'set -euo pipefail'
  printf 'sdk=%q\n' "$sdk"
  echo 'runtime=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)'
  echo 'export LD_LIBRARY_PATH="$runtime/lib:$sdk/lib/migraphx/lib:$sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"'
  echo 'exec "$@"'
} > "$work/result/run"
chmod +x "$work/result/run"
{
  echo 'MIGraphX source: ROCm 6.4.1, 2.12.0, 7a810363'
  echo 'Source SHA256: 25716eb8a7f73cba722cc60ba6a71fbf6459f5491a350c285cf1ec904c339095'
  printf 'SDK: %s\n' "$sdk"
  sha256sum "$patch_file"
} > "$work/result/build-info.txt"
mv -T -- "$work/result" "$prefix"
printf 'Private MIGraphX core ready: %q\nhstream-cli selects it at startup. Other programs: %q/run COMMAND [ARGUMENTS...]\n' "$prefix" "$prefix"
