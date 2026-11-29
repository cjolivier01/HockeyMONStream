#!/usr/bin/env bash
# Build a private ROCm 6.4.1 MIGraphX core with isolated plugin symbols. The
# vendor GPU module and SDK remain unchanged. See docs/amd-gpu.md.
# ROCM_ROOT is the HIP prefix; MIGraphX may live in its extras sibling.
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
rocm=$(realpath -e -- "$1")
prefix=$(realpath -m -- "$2")
jobs=$3
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
patch_file=$repo/buildfiles/patches/migraphx-2.12-local-loader.patch
# MIGraphX is either in the HIP prefix or, with AMD's split packages, in the
# extras-<major> sibling of core-<major>.<minor>. bazel/rocm_repository.bzl
# resolves it the same way.
sdk=$rocm
if [[ ! -e $sdk/lib/libmigraphx_c.so ]]; then
  core=$(dirname -- "$(realpath -e -- "$rocm/bin")")
  if [[ $(basename -- "$core") =~ ^core-([0-9]+)\. ]]; then
    extras=$(dirname -- "$core")/extras-${BASH_REMATCH[1]}
    [[ -e $extras/lib/libmigraphx_c.so ]] && sdk=$extras
  fi
fi
if [[ ! -e $sdk/lib/libmigraphx_c.so ]]; then
  if (( ensure )); then
    printf 'No MIGraphX under %s; no private core to prepare.\n' "$rocm"
    exit 0
  fi
  echo "No MIGraphX under $rocm." >&2
  exit 1
fi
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
# A version that cannot be read is an error, not a release to skip: the build
# needs this header too.
version_header=$sdk/include/migraphx/version.h
if [[ ! -r $version_header ]]; then
  echo "Cannot identify the MIGraphX under $sdk: $version_header is missing or unreadable." >&2
  exit 2
fi
version_field() {
  sed -nE "s/^#define MIGRAPHX_VERSION_$1[[:space:]]+\"?([^\"[:space:]]*)\"?[[:space:]]*\$/\\1/p" "$version_header" | head -n 1
}
major=$(version_field MAJOR) minor=$(version_field MINOR) patch=$(version_field PATCH)
# A build from a source archive has no revision; the tweak is then empty.
tweak=$(version_field TWEAK)
if [[ ! $major.$minor.$patch =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "Cannot identify the MIGraphX under $sdk: $version_header does not define its version." >&2
  exit 2
fi
version=$major.$minor.$patch${tweak:+ ($tweak)}
if [[ $version != "2.12.0 (7a810363)" ]]; then
  if (( ensure )); then
    # Other releases have no qualified recipe, and not all of them need one: a
    # MIGraphX built without its MLIR compiler carries no LLVM to collide.
    printf 'No private MIGraphX core recipe for MIGraphX %s under %s; nothing to build.\n' "$version" "$sdk"
    exit 0
  fi
  echo "This recipe requires the ROCm 6.4.1 MIGraphX 2.12.0 (7a810363) SDK; $sdk has $version." >&2
  exit 1
fi
require_tools() {
  local tool
  for tool in "$@"; do
    if ! command -v "$tool" >/dev/null; then
      echo "$0 needs $tool, which is not installed." >&2
      exit 2
    fi
  done
}
require_tools objdump sha256sum
# The library the private core replaces: the one the SDK's API library needs.
# Startup rejects the core unless this exact file is still what it was built
# from, so an SDK replaced in place cannot be paired with a stale core.
core_name=$(objdump -p "$sdk/lib/libmigraphx_c.so" | awk '$1 == "NEEDED" && $2 ~ /^libmigraphx\.so\./ {print $2; exit}')
# AMD's packages keep the core in lib/migraphx/lib; other layouts keep it
# beside the API library. bazel/rocm_repository.bzl accepts both.
sdk_core=
for directory in "$sdk/lib/migraphx/lib" "$sdk/lib"; do
  if [[ -n $core_name && -f $directory/$core_name ]]; then
    sdk_core=$(realpath -e -- "$directory/$core_name")
    break
  fi
done
if [[ -z $sdk_core ]]; then
  echo "Cannot find the MIGraphX core that $sdk/lib/libmigraphx_c.so loads." >&2
  exit 2
fi
read -r sdk_core_hash _ < <(sha256sum "$sdk_core")
if (( ensure )) && [[ -e $prefix ]]; then
  read -r patch_hash _ < <(sha256sum "$patch_file")
  # What startup checks, so a prefix reused here is one startup accepts:
  #  - the core library it needs is there; -f follows symlinks, so a dangling
  #    libmigraphx.so* does not pass;
  #  - the recorded SDK's API library is this SDK's, as the same file. The
  #    recorded root may be another spelling of it, such as /opt/rocm for
  #    /opt/rocm-6.4.1, or a directory whose lib/ links here;
  #  - the recorded hash is that of the core the SDK provides now.
  recorded_sdk=
  if [[ -f $prefix/build-info.txt ]]; then
    recorded_sdk=$(sed -n 's/^SDK: //p' "$prefix/build-info.txt" | head -n 1)
  fi
  if [[ -x $prefix/run && -f $prefix/lib/$core_name && -n $recorded_sdk ]] &&
      [[ $recorded_sdk/lib/libmigraphx_c.so -ef $sdk/lib/libmigraphx_c.so ]] &&
      grep -Fxq "SDK core SHA256: $sdk_core_hash" "$prefix/build-info.txt" &&
      grep -Fq "$patch_hash " "$prefix/build-info.txt"; then
    printf 'Using existing private MIGraphX core: %s\n' "$prefix"
    exit 0
  fi
  echo "Existing private MIGraphX core is incomplete, stale or built against another SDK: $prefix" >&2
  echo "Remove it or use a new AMD_MIGRAPHX_PREFIX." >&2
  exit 2
fi
require_tools curl tar patch cmake ninja g++ gcc python3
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
  printf 'SDK core: %s\n' "$sdk_core"
  printf 'SDK core SHA256: %s\n' "$sdk_core_hash"
  sha256sum "$patch_file"
} > "$work/result/build-info.txt"
if [[ ! -f $work/result/lib/$core_name ]]; then
  echo "The build did not produce $core_name." >&2
  exit 1
fi
mv -T -- "$work/result" "$prefix"
printf 'Private MIGraphX core ready: %q\n' "$prefix"
# Startup finds only migraphx-core-r<N> in the user cache by itself.
printf 'hstream-cli selects it when it is migraphx-core-r<N> in the user cache, as `make private-amd-migraphx` names it.\n'
printf 'Anywhere else: HSTREAM_AMD_MIGRAPHX_RUNTIME=%q, or %q/run COMMAND [ARGUMENTS...]\n' "$prefix" "$prefix"
