#!/usr/bin/env bash
set -euo pipefail
# What test_stitching_match_editor_e2e.sh builds and starts for each backend. Nothing here builds
# or starts a pipeline: bazelisk, make and the two built programs are stand-ins that write down
# what they were given.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
script=${SCRIPT_DIR}/test_stitching_match_editor_e2e.sh
# shellcheck source=scripts/test_stitching_match_editor_e2e.sh
source "${script}"

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

expect_equal() {
  [[ "$1" == "$2" ]] || fail "$3: expected '$2', got '$1'"
}

root=$(realpath "$(mktemp -d "${TEST_TMPDIR:-/tmp}/match-editor-e2e-script.XXXXXX")")
trap 'rm -rf "${root}"' EXIT

# The backend this host has: the cases of benchmark_stitching_test.py's test_gpu_selection.
pci=${root}/pci
tegra=${root}/tegra
device() {
  mkdir -p "${pci}/$1"
  echo "$2" > "${pci}/$1/vendor"
  echo "$3" > "${pci}/$1/class"
}
device 0 0x10de 0x040300
if match_editor_gpu_type "" "${pci}" "${tegra}" > "${root}/out" 2> "${root}/err"; then
  fail "an NVIDIA audio device alone selected a build: $(cat "${root}/out")"
fi
grep -q "No NVIDIA or AMD GPU detected" "${root}/err" || fail "a host without a GPU must say what to set"
device 1 0x1002 0x030000
expect_equal "$(match_editor_gpu_type "" "${pci}" "${tegra}")" amd "an AMD display device alone"
device 2 0x10de 0x030200
expect_equal "$(match_editor_gpu_type "" "${pci}" "${tegra}")" nvidia "an NVIDIA display device beside an AMD one"
expect_equal "$(match_editor_gpu_type amd "${pci}" "${tegra}")" amd "GPU_TYPE=amd on a host with both"
expect_equal "$(match_editor_gpu_type nvidia "${pci}" "${tegra}")" nvidia "GPU_TYPE=nvidia"
if match_editor_gpu_type cuda "${pci}" "${tegra}" > "${root}/out" 2> "${root}/err"; then
  fail "GPU_TYPE=cuda selected a build: $(cat "${root}/out")"
fi
grep -q "GPU_TYPE must be amd or nvidia" "${root}/err" || fail "an unknown GPU_TYPE must be named"
touch "${tegra}"
expect_equal "$(match_editor_gpu_type "" "${root}/no-devices" "${tegra}")" nvidia "a Jetson"

# The stand-ins. Each run of the script gets an empty record.
record=${root}/record
stubs=${root}/stubs
base=${root}/output-base
mkdir -p "${stubs}"
cat > "${stubs}/bazelisk" << 'STUB'
#!/usr/bin/env bash
echo "bazelisk $*" >> "${STUB_RECORD}"
STUB
cat > "${stubs}/make" << 'STUB'
#!/usr/bin/env bash
echo "make $*" >> "${STUB_RECORD}"
for word in "$@"; do
  if [[ ${word} == print-amd-gstreamer-prefix ]]; then
    echo /stand-in/gstva
  fi
done
STUB
chmod +x "${stubs}/bazelisk" "${stubs}/make"
for directory in k8-opt k8-opt-rocm; do
  bin=${base}/execroot/_main/bazel-out/${directory}/bin/src/apps
  mkdir -p "${bin}/hstream-ui" "${bin}/hstream-cli"
  cat > "${bin}/hstream-ui/stitching_match_editor_e2e" << STUB
#!/usr/bin/env bash
echo "test ${directory} platform=\${QT_QPA_PLATFORM:-} va=\${HSTREAM_AMD_VA_RUNTIME:-} \$*" >> "\${STUB_RECORD}"
STUB
  chmod +x "${bin}/hstream-ui/stitching_match_editor_e2e"
  touch "${bin}/hstream-cli/hstream-cli"
done
source_game=${root}/source
mkdir -p "${source_game}/_hockeymon"
echo "game: {}" > "${source_game}/_hockeymon/config.yaml"
touch "${source_game}/GX010001.MP4"
repo_root=$(cd "${SCRIPT_DIR}/.." && pwd)
targets="//src/apps/hstream-ui:stitching_match_editor_e2e //src/apps/hstream-cli:hstream-cli"

# run NAME [VARIABLE=VALUE...]: the script on a new artifact directory, with only the stand-ins'
# variables and the named ones beside PATH. Its HOME is a private, empty one: the script's default
# output base is under HOME, and a script that stopped taking the one named here must find no
# program of a real build to start.
run() {
  local name=$1
  shift
  : > "${record}"
  mkdir -p "${root}/home"
  env -u GPU_TYPE -u ROCM_PATH -u MIGRAPHX_PATH -u HSTREAM_AMD_VA_RUNTIME \
    HOME="${root}/home" PATH="${stubs}:${PATH}" STUB_RECORD="${record}" DISPLAY=:0 \
    HSTREAM_MATCH_EDITOR_BAZEL_OUTPUT_BASE="${base}" "$@" \
    "${script}" "${source_game}" "${root}/artifacts-${name}" 00:01:00 > "${root}/out" 2> "${root}/err"
}
started() {
  echo "$1 ${root}/artifacts-$2/games/fixture ${repo_root} ${root}/artifacts-$2" \
    "${base}/execroot/_main/bazel-out/$3/bin/src/apps/hstream-cli/hstream-cli 00:01:00"
}

run amd GPU_TYPE=amd || fail "the AMD run failed: $(cat "${root}/err")"
expect_equal "$(cat "${record}")" "make --no-print-directory -s print-amd-gstreamer-prefix
make --no-print-directory AMD_GSTREAMER_PREFIX=/stand-in/gstva private-amd-gstreamer
bazelisk --output_base=${base} build --symlink_prefix=/ --config=opt --config=rocm ${targets}
$(started "test k8-opt-rocm platform=xcb va=/stand-in/gstva" amd k8-opt-rocm)" "GPU_TYPE=amd"
fixture=${root}/artifacts-amd/games/fixture
[[ -e ${fixture}/.match-editor-e2e-sandbox && ${fixture}/GX010001.MP4 -ef ${source_game}/GX010001.MP4 ]] ||
  fail "the AMD run's game is not the marked copy that links the recording"
cmp -s "${fixture}/_hockeymon/config.yaml" "${source_game}/_hockeymon/config.yaml" ||
  fail "the AMD run's game lacks the saved configuration"

run amd-sdk GPU_TYPE=amd ROCM_PATH=/opt/sdk MIGRAPHX_PATH=/opt/extras HSTREAM_AMD_VA_RUNTIME=/prepared ||
  fail "the AMD run with named SDKs failed: $(cat "${root}/err")"
expect_equal "$(cat "${record}")" "bazelisk --output_base=${base} build --symlink_prefix=/ --config=opt --config=rocm\
 --repo_env=ROCM_PATH=/opt/sdk --repo_env=MIGRAPHX_PATH=/opt/extras ${targets}
$(started "test k8-opt-rocm platform=xcb va=/prepared" amd-sdk k8-opt-rocm)" "GPU_TYPE=amd with named SDKs and a prepared VA runtime"

run nvidia GPU_TYPE=nvidia ROCM_PATH=/opt/sdk || fail "the NVIDIA run failed: $(cat "${root}/err")"
expect_equal "$(cat "${record}")" "bazelisk --output_base=${base} build --symlink_prefix=/ --config=opt --cpu=k8\
 --config=blackwell ${targets}
$(started "test k8-opt platform=xcb va=" nvidia k8-opt)" "GPU_TYPE=nvidia"

if run unknown GPU_TYPE=cuda; then
  fail "GPU_TYPE=cuda built and started the test"
fi
[[ ! -s ${record} && ! -e ${root}/artifacts-unknown ]] || fail "a refused GPU_TYPE built something or left a directory"
grep -q "GPU_TYPE must be amd or nvidia" "${root}/err" || fail "a refused GPU_TYPE must be named"

echo "The match editor script selects, builds and starts each backend's programs"
