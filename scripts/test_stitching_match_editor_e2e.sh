#!/usr/bin/env bash
set -euo pipefail
# Requires a real X11 desktop, GPU, and an already oriented/synchronized game.

# The build is GPU_TYPE=amd|nvidia, or else the one for the GPU this host has, by the rule of
# gpu_type in scripts/benchmark_stitching.py: a Jetson and a host with an NVIDIA display device
# are NVIDIA's, and a host whose display devices are AMD's alone is AMD's.
match_editor_gpu_type() {
  local override=${1:-} pci=${2:-/sys/bus/pci/devices} tegra=${3:-/etc/nv_tegra_release}
  local device class vendor vendors=" "
  if [[ -n ${override} ]]; then
    if [[ ${override} != amd && ${override} != nvidia ]]; then
      echo "GPU_TYPE must be amd or nvidia" >&2
      return 2
    fi
    echo "${override}"
    return 0
  fi
  if [[ -e ${tegra} ]]; then
    echo nvidia
    return 0
  fi
  for device in "${pci}"/*; do
    if [[ -r ${device}/class && -r ${device}/vendor ]]; then
      read -r class < "${device}/class" || true
      read -r vendor < "${device}/vendor" || true
      if [[ ${class} == 0x03* ]]; then
        vendors+="${vendor} "
      fi
    fi
  done
  if [[ ${vendors} == *" 0x10de "* ]]; then
    echo nvidia
  elif [[ ${vendors} == *" 0x1002 "* ]]; then
    echo amd
  else
    echo "No NVIDIA or AMD GPU detected. Set GPU_TYPE=amd or GPU_TYPE=nvidia to select a build." >&2
    return 2
  fi
}

# Let the test source the backend selection without building or running anything.
if [[ "${BASH_SOURCE[0]}" != "$0" ]]; then
  return 0
fi

source_game=${1:?usage: test_stitching_match_editor_e2e.sh SOURCE_GAME_DIRECTORY [ARTIFACT_DIRECTORY] [CALIBRATION_TIME]}
repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
artifact_dir=${2:-${HOME}/Videos/hstream-match-editor-e2e-$(date +%Y%m%d-%H%M%S)}
if [[ -e ${artifact_dir} ]]; then
  echo "Artifact directory already exists: ${artifact_dir}" >&2
  exit 2
fi
: "${DISPLAY:?This test requires DISPLAY and a working X11 desktop}"
gpu_type=$(match_editor_gpu_type "${GPU_TYPE:-}")
mkdir -p "${artifact_dir}"
artifact_dir=$(realpath "${artifact_dir}")
sandbox_game=${artifact_dir}/games/fixture
mkdir -p "${sandbox_game}"
python3 - "${source_game}" "${sandbox_game}" <<'PY'
import os, pathlib, shutil, subprocess, sys
source, destination = map(lambda p: pathlib.Path(p).resolve(), sys.argv[1:])
if not (source / '_hockeymon/config.yaml').is_file():
    raise SystemExit('Source game requires config.yaml')
(destination / '_hockeymon').mkdir()
shutil.copyfile(source / '_hockeymon/config.yaml', destination / '_hockeymon/config.yaml')
# Video inputs are read-only. Hard links keep a valid in-game regular-file
# identity without duplicating recordings; the artifact directory must be on
# the same filesystem. All mutable config/sidecars and image bundles are copies.
for entry in source.iterdir():
    if entry.suffix.lower() in ('.mp4', '.mkv', '.mov', '.avi'):
        os.link(entry.resolve(), destination / entry.name)
    elif entry.suffix.lower() in ('.json', '.csv'):
        shutil.copyfile(entry.resolve(), destination / entry.name)
    elif entry.is_dir() and entry.name.startswith('cam') and entry.name[3:].isdigit():
        (destination / entry.name).mkdir()
        for child in entry.iterdir():
            if child.is_file():
                if child.suffix.lower() in ('.mp4', '.mkv', '.mov', '.avi'):
                    os.link(child.resolve(), destination / entry.name / child.name)
                else:
                    shutil.copyfile(child.resolve(), destination / entry.name / child.name)
inputs = source / '_hockeymon/player-frame-inputs'
if inputs.is_dir():
    subprocess.run(['cp', '-aL', '--reflink=auto', str(inputs), str(destination / "_hockeymon" / inputs.name)], check=True)
(destination / '.match-editor-e2e-sandbox').touch()
PY
cd "${repo_root}"
bazel_output=${HSTREAM_MATCH_EDITOR_BAZEL_OUTPUT_BASE:-${HOME}/.bazel-modify-matches}
if [[ ${gpu_type} == amd ]]; then
  if [[ -z ${HSTREAM_AMD_VA_RUNTIME:-} ]]; then
    # The AMD CLI's camera readers need the private VA runtime's linear DMA-BUF export.
    HSTREAM_AMD_VA_RUNTIME=$(make --no-print-directory -s print-amd-gstreamer-prefix)
    make --no-print-directory AMD_GSTREAMER_PREFIX="${HSTREAM_AMD_VA_RUNTIME}" private-amd-gstreamer
    export HSTREAM_AMD_VA_RUNTIME
  fi
  build_flags=(--config=opt --config=rocm)
  for variable in ROCM_PATH MIGRAPHX_PATH; do
    if [[ -n ${!variable:-} ]]; then
      build_flags+=("--repo_env=${variable}=${!variable}")
    fi
  done
  # --config=rocm builds into a directory of its own beside the CUDA build's.
  bazel_bin=${bazel_output}/execroot/_main/bazel-out/k8-opt-rocm/bin
else
  # The x86 desktop's build, as before. The selection names a Jetson NVIDIA's too, as the benchmark
  # scripts do, but this script has no Jetson build line: run it on an x86 host.
  build_flags=(--config=opt --cpu=k8 --config=blackwell)
  bazel_bin=${bazel_output}/execroot/_main/bazel-out/k8-opt/bin
fi
bazelisk --output_base="${bazel_output}" build --symlink_prefix=/ "${build_flags[@]}" \
  //src/apps/hstream-ui:stitching_match_editor_e2e //src/apps/hstream-cli:hstream-cli
calibration_args=()
if [[ -n ${3:-} ]]; then
  calibration_args+=("${3}")
fi
QT_QPA_PLATFORM=xcb "${bazel_bin}/src/apps/hstream-ui/stitching_match_editor_e2e" \
  "${sandbox_game}" "${repo_root}" "${artifact_dir}" \
  "${bazel_bin}/src/apps/hstream-cli/hstream-cli" "${calibration_args[@]}"
echo "Passed; logs and screenshots: ${artifact_dir}"
