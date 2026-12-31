#!/bin/bash
# Build HStream against an explicit Ubuntu ABI baseline in Docker.
#
# Usage:
#   scripts/make_deb_docker.sh --target-ubuntu=24.04 [--deepstream-deb=FILE]
#   scripts/make_deb_docker.sh --target-ubuntu=26.04 [--deepstream-deb=FILE]
#
# Without --deepstream-deb, deepstream-*_amd64.deb is looked up the same way
# deploy.sh looks it up: ../DeepStream/artifacts, the output root, ~/Downloads
# and ~, newest usable release wins.  HSTREAM_DEEPSTREAM_CACHE prepends a
# directory.  The package is built against, and depends on, whichever release
# that turns out to be.
set -euo pipefail

TOPDIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/deepstream_artifact.sh
source "${TOPDIR}/scripts/deepstream_artifact.sh"
# shellcheck source=scripts/package_assets.sh
source "${TOPDIR}/scripts/package_assets.sh"
TARGET_UBUNTU=""
DEEPSTREAM_DEB="${DEEPSTREAM_DEB:-}"
OUTPUT_DIR=""
PACKAGE_VERSION=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --target-ubuntu) TARGET_UBUNTU="$2"; shift ;;
    --target-ubuntu=*) TARGET_UBUNTU="${1#*=}" ;;
    --deepstream-deb) DEEPSTREAM_DEB="$2"; shift ;;
    --deepstream-deb=*) DEEPSTREAM_DEB="${1#*=}" ;;
    --output-dir) OUTPUT_DIR="$2"; shift ;;
    --output-dir=*) OUTPUT_DIR="${1#*=}" ;;
    --version) PACKAGE_VERSION="$2"; shift ;;
    --version=*) PACKAGE_VERSION="${1#*=}" ;;
    *) echo "Unknown option: $1" >&2; exit 1 ;;
  esac
  shift
done

case "${TARGET_UBUNTU}" in
  24.04|26.04) ;;
  *) echo "ERROR: --target-ubuntu must be 24.04 or 26.04." >&2; exit 1 ;;
esac

# One resolver call validates either way: given a path it judges that file,
# given nothing it searches.  Both answer with the release and version the
# package will be built against and depend on.
deepstream_artifact_resolve make_deb_docker "${DEEPSTREAM_DEB}" \
  "make deb TARGET_UBUNTU=${TARGET_UBUNTU} DEEPSTREAM_DEB=/path/to/deepstream-9.1_9.1.1-1_amd64.deb" \
  "ubuntu${TARGET_UBUNTU}" \
  "${OUTPUT_DIR:-${TOPDIR}/dist}" || exit 1
USER_DEEPSTREAM_DEB="${DEEPSTREAM_ARTIFACT}"
DEEPSTREAM_DEB="${DEEPSTREAM_ARTIFACT}"
DEEPSTREAM_DISTRIBUTION="${DEEPSTREAM_ARTIFACT_DISTRIBUTION}"

if ! git -C "${TOPDIR}" diff --quiet HEAD --; then
  echo "ERROR: refusing to label a package with Git HEAD while tracked source changes are present." >&2
  echo "Commit or stash the tracked changes, then rebuild." >&2
  exit 1
fi
unexpected_untracked="$(
  git -C "${TOPDIR}" ls-files --others --exclude-standard \
    | grep -Ev '^(bazelisk|run|stitching-calibration-note[.]txt|dist/|dist-staging/|output_workdirs/|bazel-[^/]+(/|$))' \
    || true
)"
if [[ -n "${unexpected_untracked}" ]]; then
  echo "ERROR: refusing to package untracked source files:" >&2
  while IFS= read -r source_path; do
    printf '  %s\n' "${source_path}" >&2
  done <<< "${unexpected_untracked}"
  exit 1
fi

# Resolve the immutable source identity once. Every version field, archive,
# and provenance record below refers to this object even if another process
# moves the worktree or branch while Docker is building.
SOURCE_REVISION="$(git -C "${TOPDIR}" rev-parse HEAD)"

if [[ -z "${PACKAGE_VERSION}" ]]; then
  commit_epoch="$(git -C "${TOPDIR}" show -s --format=%ct "${SOURCE_REVISION}")"
  short_hash="$(git -C "${TOPDIR}" rev-parse --short=7 "${SOURCE_REVISION}")"
  PACKAGE_VERSION="0.0.${commit_epoch}+git.${short_hash}"
fi
if [[ -z "${OUTPUT_DIR}" ]]; then
  OUTPUT_DIR="${TOPDIR}/dist/ubuntu${TARGET_UBUNTU}"
fi
mkdir -p "${OUTPUT_DIR}"
OUTPUT_DIR="$(readlink -f "${OUTPUT_DIR}")"

# Freeze the complete build input before the slow image build. The container
# never sees the mutable checkout, ignored artifacts, or untracked files.
SOURCE_SNAPSHOT="$(mktemp -d "${TMPDIR:-/tmp}/hstream-deb-source.XXXXXX")"
DEEPSTREAM_CONTEXT="$(mktemp -d "${TMPDIR:-/tmp}/hstream-deepstream-context.XXXXXX")"
IMAGE_ID_FILE="$(mktemp "${TMPDIR:-/tmp}/hstream-deb-image.XXXXXX")"
# docker run writes the container's ID to a file and refuses one that exists,
# so the name is one inside a directory of this build's own.
CONTAINER_ID_DIR="$(mktemp -d "${TMPDIR:-/tmp}/hstream-deb-container.XXXXXX")"
CONTAINER_ID_FILE="${CONTAINER_ID_DIR}/id"
cleanup_snapshot() {
  # A hangup, an interrupt, a termination or a broken pipe does not end this
  # shell while it cleans up: a second one, or the termination of this script
  # arriving after its command has died of the same one, would end it where it
  # stands.  The removal below is another program: the Docker client takes an
  # interrupt and a termination whatever it inherits, and one that reaches it
  # before its request has left it leaves the container running.
  trap "" HUP INT TERM PIPE
  # A build that is ended by a termination leaves no container building behind
  # it.  docker run passes the termination on to the container's first
  # process, which is the entrypoint script: it has no handler for one, so the
  # kernel does not deliver it, and the container would go on building after
  # this script has ended.  A forced removal ends a container that runs and one
  # that is created and not started yet.
  if [[ -s "${CONTAINER_ID_FILE}" ]]; then
    docker rm -f "$(cat "${CONTAINER_ID_FILE}")" >/dev/null 2>&1 || true
  fi
  rm -rf -- "${SOURCE_SNAPSHOT}"
  rm -rf -- "${DEEPSTREAM_CONTEXT}" "${CONTAINER_ID_DIR}"
  rm -f -- "${IMAGE_ID_FILE}"
}
trap cleanup_snapshot EXIT
git -C "${TOPDIR}" archive --format=tar "${SOURCE_REVISION}" | tar -xf - -C "${SOURCE_SNAPSHOT}"
source_epoch="$(git -C "${TOPDIR}" show -s --format=%ct "${SOURCE_REVISION}")"
printf '%s %s\n' "${SOURCE_REVISION}" "${source_epoch}" > "${SOURCE_SNAPSHOT}/.hstream-package-source"

# A named local context observes its directory's .dockerignore. Stage the
# explicitly resolved artifact under a fixed name in a private one-file
# context, so an ignore rule beside the user's package cannot hide it from
# BuildKit. Copy instead of hard-linking: a concurrent producer can replace a
# package by rewriting its inode after resolution, while this build must retain
# the exact bytes it selected.
cp --reflink=auto -- "${DEEPSTREAM_DEB}" "${DEEPSTREAM_CONTEXT}/deepstream.deb"

# DeepStream is installed when the builder image is built, not in each
# container; see env/debian-package/Dockerfile.  What is decided here, for
# every build, is which of the artifact's own dependency pins have to be
# rewritten before it installs on the target.  A package built for this release
# has no 24.04 tag to drop, so its own version pins are left exactly as
# DeepStream declared them.  The CUDA minor pins are not an Ubuntu matter --
# NVIDIA rotates which minor toolkits a repository publishes -- so those are
# rewritten either way.
deepstream_relax=none
if [[ "${TARGET_UBUNTU}" == "26.04" ]]; then
  if [[ "${DEEPSTREAM_DISTRIBUTION}" == "ubuntu${TARGET_UBUNTU}" ]]; then
    deepstream_relax=cuda-minor
    echo "[make_deb_docker] DeepStream is built for Ubuntu ${TARGET_UBUNTU}; the builder image relaxes its CUDA minor-toolkit pins only."
  else
    deepstream_relax=ubuntu24-and-cuda-minor
    echo "[make_deb_docker] The builder image relaxes DeepStream's Ubuntu 24.04 and CUDA minor-toolkit dependency pins for Ubuntu 26.04."
  fi
fi

# The model cache is mounted read-only below, so the container cannot fetch a
# model it is missing: prefetch on the host (scripts/package_assets.sh).
MODEL_CACHE_SOURCE="$(package_model_cache_dir)"
prefetch_package_assets make_deb_docker

image_tag="hstream-deb-builder:ubuntu${TARGET_UBUNTU}"
volume_suffix="${TARGET_UBUNTU//./}"
cache_volume="hstream-deb-bazel-ubuntu${volume_suffix}"
cuda_repository="ubuntu${TARGET_UBUNTU//./}"

# The artifact reaches the image build through its own private one-file
# directory, so a .dockerignore beside the selected package cannot hide it.
# The source helper and Dockerfile come from the immutable source snapshot too.
# The image is then run by the ID this build wrote. The tag is shared by every
# checkout on this host, and the image now carries the DeepStream resolved
# above.
echo "[make_deb_docker] Building ${image_tag}..."
docker build \
  --build-arg "TARGET_UBUNTU=${TARGET_UBUNTU}" \
  --build-arg "CUDA_REPOSITORY=${cuda_repository}" \
  --build-context "deepstream-artifact=${DEEPSTREAM_CONTEXT}" \
  --build-arg "DEEPSTREAM_DEB_NAME=deepstream.deb" \
  --build-arg "DEEPSTREAM_RELAX=${deepstream_relax}" \
  --build-context "hstream-scripts=${SOURCE_SNAPSHOT}/scripts" \
  --iidfile "${IMAGE_ID_FILE}" \
  --tag "${image_tag}" \
  "${SOURCE_SNAPSHOT}/env/debian-package"
image_id="$(cat "${IMAGE_ID_FILE}")"
docker volume create "${cache_volume}" >/dev/null

docker_args=(
  --rm
  --cidfile "${CONTAINER_ID_FILE}"
  --volume "${SOURCE_SNAPSHOT}:/source:ro"
  --volume "${OUTPUT_DIR}:/output"
  --volume "${cache_volume}:/root/.cache/bazel"
  --env "PACKAGE_VERSION=${PACKAGE_VERSION}"
  --env "TARGET_UBUNTU=${TARGET_UBUNTU}"
  --env "HOST_UID=$(id -u)"
  --env "HOST_GID=$(id -g)"
)

# Preserve the host path behind the repo's pretrained symlink so declared
# non-engine assets can be staged without copying them into the Docker context.
PRETRAINED_SOURCE="$(readlink -f "${TOPDIR}/pretrained" 2>/dev/null || true)"
if [[ -n "${PRETRAINED_SOURCE}" && -d "${PRETRAINED_SOURCE}" ]]; then
  docker_args+=(--volume "${PRETRAINED_SOURCE}:${PRETRAINED_SOURCE}:ro")
fi

# Expose the cache the prefetch above populated read-only to the immutable
# package build; make_deb.sh verifies every declared digest before and after
# copying the models into the package-owned pretrained tree.
if [[ -d "${MODEL_CACHE_SOURCE}" ]]; then
  MODEL_CACHE_SOURCE="$(readlink -f "${MODEL_CACHE_SOURCE}")"
  docker_args+=(--volume "${MODEL_CACHE_SOURCE}:/root/.hstream/models:ro")
fi

if [[ -n "${SSH_AUTH_SOCK:-}" && -S "${SSH_AUTH_SOCK}" ]]; then
  docker_args+=(--volume "${SSH_AUTH_SOCK}:/run/host-ssh-agent" --env SSH_AUTH_SOCK=/run/host-ssh-agent)
fi
if [[ -f "${HOME}/.ssh/known_hosts" ]]; then
  docker_args+=(--volume "${HOME}/.ssh/known_hosts:/root/.ssh/known_hosts:ro")
fi

echo "[make_deb_docker] Building Ubuntu ${TARGET_UBUNTU} package..."
docker run "${docker_args[@]}" "${image_id}"
# The container has ended and removed itself: there is none left to end.
rm -f -- "${CONTAINER_ID_FILE}"

package_filename_version="${PACKAGE_VERSION#v}"
package_filename_version="$(printf '%s' "${package_filename_version}" | sed -E 's/[^A-Za-z0-9.+:~-]+/./g; s/[.]+/./g; s/^[.]+//; s/[.]+$//')"
if [[ ! "${package_filename_version}" =~ ^[0-9] ]]; then
  package_filename_version="0.0+git.${package_filename_version}"
fi
host_deb_path="${OUTPUT_DIR}/hstream_${package_filename_version}_amd64.deb"
host_installer_path="${OUTPUT_DIR}/install-hstream-deb"
if [[ ! -f "${host_deb_path}" || ! -x "${host_installer_path}" ]]; then
  echo "ERROR: Docker completed without exporting the expected host artifacts to ${OUTPUT_DIR}." >&2
  exit 1
fi

echo ""
echo "Done: ${host_deb_path}"
echo "Package output directory: ${OUTPUT_DIR}"
echo ""
echo "Install with:"
printf '  sudo %q \\\n' "${host_installer_path}"
printf '    --deepstream-deb=%q \\\n' "${USER_DEEPSTREAM_DEB}"
printf '    --hstream-deb=%q\n' "${host_deb_path}"
