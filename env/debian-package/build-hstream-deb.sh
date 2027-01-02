#!/bin/bash
set -euo pipefail

SOURCE_DIR=/source
BUILD_DIR=/home/colivier/src/hstream
OUTPUT_DIR=/output
CONTAINER_OUTPUT_DIR=/tmp/hstream-deb-output

: "${PACKAGE_VERSION:?PACKAGE_VERSION is required}"
: "${HOST_UID:?HOST_UID is required}"
: "${HOST_GID:?HOST_GID is required}"
: "${TARGET_UBUNTU:?TARGET_UBUNTU is required}"

case "${TARGET_UBUNTU}" in
  24.04)
    BAZEL_DEB_CONFIG=deb_ubuntu24
    TARGET_CUDA_ROOT=/usr/local/cuda-13.2
    TARGET_CUDA_SONAME=13
    TARGET_CUDA_ARCHES=(sm_86 sm_89 sm_120)
    ;;
  26.04)
    BAZEL_DEB_CONFIG=deb_ubuntu26
    TARGET_CUDA_ROOT=/usr/local/cuda-13.2
    TARGET_CUDA_SONAME=13
    TARGET_CUDA_ARCHES=(sm_86 sm_89 sm_120)
    ;;
  *) echo "ERROR: unsupported target Ubuntu release: ${TARGET_UBUNTU}" >&2; exit 1 ;;
esac

# The pinned Bazel repositories are public, so container builds should not
# depend on a developer's SSH agent having a GitHub identity loaded.
git config --global url.https://github.com/.insteadOf ssh://git@github.com/

# DeepStream is installed when this image is built, from the artifact the host
# resolved for the build; see the Dockerfile.  Nothing is installed here, so a
# package build that changes nothing does not pay for it again.  Which release
# it was is not this script's business -- it is whatever the host resolved as
# newest -- but the image has to carry one, and it has to have put DeepStream
# where the build looks for it.  A compatibility metapackage would register the
# name and leave the tree absent.
installed_deepstream="$(dpkg-query -W -f='${Package} ${db:Status-Status}\n' 'deepstream-*' 2>/dev/null \
  | awk '$2 == "installed" && $1 ~ /^deepstream-[0-9]+(\.[0-9]+)*$/ { print $1; exit }')"
if [[ -z "${installed_deepstream}" ]]; then
  echo "ERROR: this builder image carries no DeepStream release." >&2
  exit 1
fi
if [[ ! -d /opt/nvidia/deepstream/deepstream ]]; then
  echo "ERROR: ${installed_deepstream} installed no /opt/nvidia/deepstream/deepstream." >&2
  exit 1
fi
echo "[build-hstream-deb] Building against ${installed_deepstream} $(dpkg-query -W -f='${Version}' "${installed_deepstream}")."
if ! dpkg-query -W -f='${Version}\n' libnvinfer-dev | grep -Eq '^10[.]'; then
  echo "ERROR: the builder must use TensorRT ABI 10 for ${installed_deepstream}." >&2
  exit 1
fi

# Several legacy linkopts still use /usr/local/cuda directly. Select the same
# toolkit as the target-specific Bazel config so compilation and final linkage
# cannot silently mix CUDA major versions.
update-alternatives --set cuda "${TARGET_CUDA_ROOT}"
if [[ "$(readlink -f /usr/local/cuda)" != "${TARGET_CUDA_ROOT}" ]]; then
  echo "ERROR: failed to select target CUDA toolkit: ${TARGET_CUDA_ROOT}" >&2
  exit 1
fi

rm -rf "${BUILD_DIR}"
mkdir -p "${BUILD_DIR}"
rsync -a \
  --exclude=/.cache \
  --exclude=/.git \
  --exclude=/bazel-* \
  --exclude=/dist \
  --exclude=/dist-staging \
  --exclude=/output_workdirs \
  --exclude=/bazelisk \
  --exclude=/run \
  --exclude=/stitching-calibration-note.txt \
  "${SOURCE_DIR}/" "${BUILD_DIR}/"

cd "${BUILD_DIR}"
# Generate the web catalog from this build's immutable source snapshot.
read -r contract_revision contract_epoch < .hstream-package-source
python3 scripts/sync_stream_contract.py --hstream-root . \
  --native-revision "${contract_revision}" \
  --output dist/web-contract/hstream-web-contract.json \
  --config-checksums dist/web-contract/configs.sha256

make HOST_CUDA_FLAGS="--config=${BAZEL_DEB_CONFIG}" \
  hstream-job hstream-process-guard hstream-runtime-worker hstream-cli hstream-calibration-export hstream-model-prepare hstream-model-infer hstream-assets hstream-ui hstream-web-job hstream-experiment-task yolo-custom-lib hstream-gst-plugins
# The shift-video tool, which is two programs: hstream-shifts and, in the same
# directory of bazel-bin, hstream-shifts-scan, which it starts for a scan.
make HOST_CUDA_FLAGS="--config=${BAZEL_DEB_CONFIG}" hstream-shifts

VIDEOPREP_PLUGIN="${BUILD_DIR}/bazel-bin/src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so"
CUDA_NEEDED="$(patchelf --print-needed "${VIDEOPREP_PLUGIN}" | grep -E '^lib(cudart|npp[^.]*)[.]so[.]' || true)"
if [[ -z "${CUDA_NEEDED}" ]] || grep -Ev "[.]so[.]${TARGET_CUDA_SONAME}$" <<< "${CUDA_NEEDED}" >/dev/null; then
  echo "ERROR: Ubuntu ${TARGET_UBUNTU} videoprep linked against an unexpected CUDA major:" >&2
  printf '  %s\n' "${CUDA_NEEDED:-(no CUDA libraries found)}" >&2
  exit 1
fi

validate_cuda_code() {
  local label="$1"
  local elf="$2"
  local cuda_cubins cuda_ptx cuda_arch
  if ! cuda_cubins="$("${TARGET_CUDA_ROOT}/bin/cuobjdump" --list-elf "${elf}")"; then
    echo "ERROR: Ubuntu ${TARGET_UBUNTU} could not inspect native CUDA code in ${label}: ${elf}" >&2
    exit 1
  fi
  for cuda_arch in "${TARGET_CUDA_ARCHES[@]}"; do
    if ! grep -q "[.]${cuda_arch}[.]cubin$" <<< "${cuda_cubins}"; then
      echo "ERROR: Ubuntu ${TARGET_UBUNTU} ${label} is missing native ${cuda_arch} CUDA code." >&2
      exit 1
    fi
  done
  if grep -Ev '[.]sm_(86|89|120)[.]cubin$' <<< "${cuda_cubins}" >/dev/null; then
    echo "ERROR: Ubuntu ${TARGET_UBUNTU} ${label} contains unexpected native CUDA code." >&2
    exit 1
  fi
  cuda_ptx="$("${TARGET_CUDA_ROOT}/bin/cuobjdump" --list-ptx "${elf}")"
  if ! grep -q '[.]sm_75[.]ptx$' <<< "${cuda_ptx}" ||
      grep -Ev '[.]sm_75[.]ptx$' <<< "${cuda_ptx}" >/dev/null; then
    echo "ERROR: Ubuntu ${TARGET_UBUNTU} ${label} must contain only compute_75 PTX for JIT fallback." >&2
    exit 1
  fi
}

validate_cuda_code videoprep "${VIDEOPREP_PLUGIN}"
validate_cuda_code hstream-cli "${BUILD_DIR}/bazel-bin/src/apps/hstream-cli/hstream-cli"
# hstream-calibration-export exports saved calibration artifacts and has no
# embedded device code; only require CUDA payloads in the GPU executables above.

rm -rf "${CONTAINER_OUTPUT_DIR}"
mkdir -p "${CONTAINER_OUTPUT_DIR}"
HSTREAM_IMMUTABLE_SOURCE=1 HSTREAM_TARGET_UBUNTU="${TARGET_UBUNTU}" HSTREAM_CONTAINER_PACKAGE_STAGING=1 \
  scripts/make_deb.sh \
  --version "${PACKAGE_VERSION}" --output-dir "${CONTAINER_OUTPUT_DIR}"

# Bind-mounted output directories can be root-squashed. Copy the completed
# artifact as the invoking host user instead of relying on container-root
# ownership or chmod changes on the host directory.
setpriv --reuid="${HOST_UID}" --regid="${HOST_GID}" --clear-groups \
  cp -a "${CONTAINER_OUTPUT_DIR}/." "${OUTPUT_DIR}/"
