#!/usr/bin/env bash
# Deploy or remove HStream Debian packages on SSH nodes.
set -uo pipefail

TOPDIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/deepstream_artifact.sh
source "${TOPDIR}/scripts/deepstream_artifact.sh"
# shellcheck source=scripts/package_assets.sh
source "${TOPDIR}/scripts/package_assets.sh"
SSH_CONNECT_TIMEOUT="${HSTREAM_DEPLOY_SSH_CONNECT_TIMEOUT:-10}"
DEPLOY_OUTPUT_DIR="${DEPLOY_OUTPUT_DIR:-${TOPDIR}/dist}"
NODES_CSV="${NODES:-}"
REQUESTED_PACKAGE_VERSION="${PACKAGE_VERSION:-}"
REQUESTED_DEEPSTREAM_DEB="${DEEPSTREAM_DEB:-}"
JETSON_QT="${JETSON_QT:-0}"
DEPLOY_DEEPSTREAM="${DEPLOY_DEEPSTREAM:-1}"
OPERATION="deploy"

declare -a NODES_LIST=()
declare -a TARGET_KEYS=()
declare -A SEEN_NODES=()
declare -A SEEN_TARGETS=()
declare -A NODE_OS=()
declare -A NODE_PLATFORM=()
declare -A NODE_TARGET=()
declare -A NODE_PREVIOUS=()
declare -A NODE_PREVIOUS_PACKAGE=()
declare -A NODE_INSTALLED=()
declare -A NODE_RESULT=()
declare -A NODE_DEEPSTREAM=()
declare -A NODE_DETAIL=()
declare -A TARGET_BUILD_HOST=()
declare -A TARGET_DEB=()
declare -A TARGET_INSTALLER=()
declare -A TARGET_BUILD_ERROR=()
# Per target, because a DeepStream package may be built for one Ubuntu
# release: a 24.04 and a 26.04 node in the same deployment do not necessarily
# get the same artifact.
declare -A TARGET_DEEPSTREAM_DEB=()
declare -A TARGET_DEEPSTREAM_PACKAGE=()
# The jobs that are running at the same time (start_job): for each one the
# process group it leads, what it is called, and its exit status once it has
# ended.  Their output and results are files in JOB_DIR.
declare -a JOB_PIDS=()
declare -a JOB_LABELS=()
declare -a JOB_STATUS=()
JOB_DIR=""
# What list_running_jobs read.
RUNNING_JOBS=""
# What load_fields read.
declare -a FIELDS=()

PACKAGE_VERSION_NORMALIZED=""

usage() {
  cat <<'USAGE'
Usage:
  make deploy [NODES=node1,node2[,node3]]
  make deploy-light [NODES=node1,node2[,node3]]
  make undeploy NODES=node1,node2[,node3]

The deployment runner detects each node over SSH, builds one package for each
distinct supported target, and force-installs the matching package. Supported
targets are Ubuntu 24.04/26.04 amd64 desktops and Ubuntu 24.04 arm64 Jetsons.
Desktop packages are built in Docker on this machine, one after the other, and
the Jetson package on the first Jetson node at the same time. Once every build
has ended, all nodes are installed at the same time. Output is printed one
build machine or one node at a time, in the order they first appear in NODES.
Ubuntu derivatives (KDE neon, Pop!_OS, ...) are matched on their Ubuntu base
release, taken from UBUNTU_CODENAME in /etc/os-release.
make deploy defaults to the current hostname when NODES is undefined.
Nodes must allow non-interactive SSH access and passwordless sudo.
The invoking HStream repository must have no tracked or source-file changes.

make deploy-light (DEPLOY_DEEPSTREAM=0) installs HStream alone and leaves each
node's DeepStream untouched: nothing is uploaded or replaced there, and a node
whose installed DeepStream cannot satisfy the package is reported and skipped
instead of being changed.  A desktop package is still compiled against
DeepStream in the build container, so that amd64 artifact is still needed here
whenever a desktop node is deployed to.  Jetson packages build on the node's
own SDK and need no artifact either way.

Undeploy removes and purges the hstream package and its legacy hmstream name.
It leaves DeepStream and shared dependency packages installed.

Optional make variables:
  PACKAGE_VERSION=VERSION   Override the source-derived package version.
  DEEPSTREAM_DEB=FILE      Use this DeepStream amd64 artifact for desktops.
  DEPLOY_DEEPSTREAM=0      Never install DeepStream on a node (make deploy-light).
  DEPLOY_OUTPUT_DIR=DIR    Override the package output root (default: dist).
  JETSON_QT=1              Include Qt applications in Jetson packages (default: 0).

When DEEPSTREAM_DEB is unset, deepstream-*_amd64.deb is looked up in
../DeepStream/artifacts, the output root, ~/Downloads and ~, and the newest
usable release wins: the desktop package is compiled against it and depends on
it. A package that names a release but ships no /opt/nvidia/deepstream is not
usable and is passed over with a note. HSTREAM_DEEPSTREAM_CACHE=DIR prepends a
directory. NVIDIA gates that .deb behind a Developer Program login, so it
cannot be fetched automatically.
USAGE
}

trim() {
  local value="$1"
  value="${value#"${value%%[![:space:]]*}"}"
  value="${value%"${value##*[![:space:]]}"}"
  printf '%s' "${value}"
}

parse_nodes() {
  local nodes_csv="$1"
  local -a raw_nodes=()
  local raw_node node

  NODES_LIST=()
  SEEN_NODES=()
  if [[ -z "$(trim "${nodes_csv}")" ]]; then
    printf 'ERROR: NODES is required. Usage: make %s NODES=monster,stubby,mini\n' "${OPERATION}" >&2
    return 2
  fi
  if [[ "${nodes_csv}" == ,* || "${nodes_csv}" == *, || "${nodes_csv}" == *,,* ]]; then
    printf 'ERROR: NODES contains an empty node name: %s\n' "${nodes_csv}" >&2
    return 2
  fi

  IFS=',' read -r -a raw_nodes <<< "${nodes_csv}"
  for raw_node in "${raw_nodes[@]}"; do
    node="$(trim "${raw_node}")"
    if [[ -z "${node}" ]]; then
      printf 'ERROR: NODES contains an empty node name: %s\n' "${nodes_csv}" >&2
      return 2
    fi
    if [[ ! "${node}" =~ ^[A-Za-z0-9_.-]+(@[A-Za-z0-9_.-]+)?$ || "${node}" == -* ]]; then
      printf 'ERROR: invalid SSH node in NODES: %s\n' "${node}" >&2
      return 2
    fi
    if [[ -n "${SEEN_NODES[${node}]+set}" ]]; then
      printf 'ERROR: duplicate node in NODES: %s\n' "${node}" >&2
      return 2
    fi
    SEEN_NODES["${node}"]=1
    NODES_LIST+=("${node}")
  done
}

# Resolve the Ubuntu release a host is built on.  Ubuntu derivatives such as
# KDE neon and Pop!_OS keep their own ID and VERSION_ID in /etc/os-release, and
# some (Linux Mint, Zorin) use a VERSION_ID unrelated to any Ubuntu release, so
# UBUNTU_CODENAME is the only trustworthy signal.  Only codenames HStream
# actually publishes packages for are mapped; anything else stays unsupported.
ubuntu_release() {
  local os_id="$1"
  local os_version="$2"
  local id_like="$3"
  local ubuntu_codename="$4"

  if [[ "${os_id}" == ubuntu ]]; then
    printf '%s' "${os_version}"
    return 0
  fi
  if [[ " ${id_like} " != *" ubuntu "* ]]; then
    return 1
  fi
  case "${ubuntu_codename}" in
    jammy) printf '22.04' ;;
    noble) printf '24.04' ;;
    resolute) printf '26.04' ;;
    *) return 1 ;;
  esac
}

classify_target() {
  local os_id="$1"
  local os_version="$2"
  local architecture="$3"
  local platform="$4"

  case "${platform}:${os_id}:${os_version}:${architecture}" in
    desktop:ubuntu:24.04:x86_64) printf 'desktop-ubuntu24.04-amd64' ;;
    desktop:ubuntu:26.04:x86_64) printf 'desktop-ubuntu26.04-amd64' ;;
    jetson:ubuntu:24.04:aarch64) printf 'jetson-ubuntu24.04-arm64' ;;
    *) return 1 ;;
  esac
}

normalize_package_version() {
  local version="$1"
  version="${version#v}"
  version="$(printf '%s' "${version}" | sed -E 's/[^A-Za-z0-9.+:~-]+/./g; s/[.]+/./g; s/^[.]+//; s/[.]+$//')"
  if [[ ! "${version}" =~ ^[0-9] ]]; then
    version="0.0+git.${version}"
  fi
  printf '%s' "${version}"
}

target_description() {
  case "$1" in
    desktop-ubuntu24.04-amd64) printf 'desktop/amd64' ;;
    desktop-ubuntu26.04-amd64) printf 'desktop/amd64' ;;
    jetson-ubuntu24.04-arm64) printf 'jetson/arm64' ;;
    *) printf 'unsupported' ;;
  esac
}

# Explain why a node's installed DeepStream cannot satisfy the HStream package,
# or print nothing when it can.
#   $1  the detected inventory: space-separated "package/version" entries for
#       every installed deepstream-RELEASE on the node
#   $2  the package name the HStream package will depend on, or "" for a node
#       whose package is built against its own DeepStream, where any supported
#       release will do
# Only used when this run installs no DeepStream, so the node's own copy is the
# only one the package will ever see.
deepstream_requirement_problem() {
  local installed="$1"
  local required_package="$2"
  local entry package version others="" required_min="" required_max=""

  if [[ -n "${required_package}" ]]; then
    read -r _ required_min required_max < <(deepstream_dependency_bounds "${required_package}")
  fi

  for entry in ${installed}; do
    package="${entry%%/*}"
    version="${entry#*/}"
    if [[ -n "${required_package}" ]]; then
      if [[ "${package}" == "${required_package}" ]] &&
         dpkg --compare-versions "${version}" ge "${required_min}" &&
         dpkg --compare-versions "${version}" lt "${required_max}"; then
        return 0
      fi
    elif deepstream_package_release "${package}" >/dev/null &&
         deepstream_version_supported "${version}"; then
      return 0
    fi
    others+="${others:+, }${package} ${version}"
  done

  if [[ -n "${required_package}" ]]; then
    printf '%s (>= %s, << %s) is not installed' \
      "${required_package}" "${required_min}" "${required_max}"
  else
    printf 'no DeepStream >= %s is installed' "${DEEPSTREAM_MIN_VERSION}"
  fi
  if [[ -n "${others}" ]]; then
    printf ' (found %s)' "${others}"
  fi
  printf '\n'
}

deployment_action() {
  local previous="$1"
  local installed="$2"
  local previous_package="${3:-hstream}"
  if [[ -z "${previous}" ]]; then
    printf 'installed'
  elif [[ "${previous_package}" != hstream ]]; then
    printf 'replaced legacy %s' "${previous_package}"
  elif [[ "${previous}" == "${installed}" ]]; then
    printf 'reinstalled'
  elif dpkg --compare-versions "${previous}" lt "${installed}"; then
    printf 'updated'
  elif dpkg --compare-versions "${previous}" gt "${installed}"; then
    printf 'downgraded'
  else
    printf 'replaced'
  fi
}

require_local_commands() {
  if [[ "${JETSON_QT}" != 0 && "${JETSON_QT}" != 1 ]]; then
    printf 'ERROR: JETSON_QT must be 0 or 1.\n' >&2
    return 1
  fi
  if [[ "${DEPLOY_DEEPSTREAM}" != 0 && "${DEPLOY_DEEPSTREAM}" != 1 ]]; then
    printf 'ERROR: DEPLOY_DEEPSTREAM must be 0 or 1.\n' >&2
    return 1
  fi
  local command_name
  local -a required_commands=(git ssh sed)
  if [[ "${OPERATION}" == deploy ]]; then
    required_commands+=(scp dpkg dpkg-deb)
  fi
  for command_name in "${required_commands[@]}"; do
    if ! command -v "${command_name}" >/dev/null 2>&1; then
      printf 'ERROR: required command not found: %s\n' "${command_name}" >&2
      return 1
    fi
  done
  if [[ ! "${SSH_CONNECT_TIMEOUT}" =~ ^[1-9][0-9]*$ ]]; then
    printf 'ERROR: HSTREAM_DEPLOY_SSH_CONNECT_TIMEOUT must be a positive integer.\n' >&2
    return 1
  fi
}

require_clean_repository() {
  local unexpected_untracked
  if ! git -C "${TOPDIR}" diff --quiet HEAD -- || ! git -C "${TOPDIR}" diff --cached --quiet; then
    printf 'ERROR: refusing to %s with tracked or staged changes.\n' "${OPERATION}" >&2
    return 1
  fi
  unexpected_untracked="$({
    git -C "${TOPDIR}" ls-files --others --exclude-standard \
      | grep -Ev '^(bazelisk|run|stitching-calibration-note[.]txt|dist/|dist-staging/|output_workdirs/|bazel-[^/]+(/|$))'
  } || true)"
  if [[ -n "${unexpected_untracked}" ]]; then
    printf 'ERROR: refusing to %s with untracked source files:\n' "${OPERATION}" >&2
    while IFS= read -r source_path; do
      printf '  %s\n' "${source_path}" >&2
    done <<< "${unexpected_untracked}"
    return 1
  fi
}

detect_node() {
  local node="$1"
  local output identity marker os_id os_version id_like ubuntu_codename architecture platform
  local previous_package previous deepstream_installed extra target_key base_os_id base_os_version

  printf '\n[%s] Detecting %s...\n' "${OPERATION}" "${node}"
  if ! output="$(ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" bash -s <<'REMOTE_DETECT'
set -eu
if [ ! -r /etc/os-release ]; then
  echo "ERROR: /etc/os-release is unavailable" >&2
  exit 1
fi
. /etc/os-release
platform=desktop
if [ -f /etc/nv_tegra_release ]; then
  platform=jetson
elif [ -r /proc/device-tree/compatible ] && tr '\000' '\n' < /proc/device-tree/compatible | grep -qi tegra; then
  platform=jetson
fi
installed_package=""
installed_version=""
for candidate in hstream hmstream; do
  candidate_status="$(dpkg-query -W -f='${db:Status-Status}' "${candidate}" 2>/dev/null || true)"
  if [ "${candidate_status}" = installed ]; then
    installed_package="${candidate}"
    installed_version="$(dpkg-query -W -f='${Version}' "${candidate}")"
    break
  fi
done
# Every installed versioned DeepStream, so a deployment that installs none can
# say what this node actually has instead of only what it is missing.  Records
# for another architecture are left out: they cannot satisfy the package, and a
# foreign leftover must not make a node look ready.
deepstream_installed="$(dpkg-query -W \
  -f='${Package} ${Version} ${db:Status-Status} ${Architecture}\n' 'deepstream-*' 2>/dev/null \
  | awk -v arch="$(dpkg --print-architecture)" \
    '$3 == "installed" && ($4 == arch || $4 == "all") && $1 ~ /^deepstream-[0-9]/ {
       printf "%s%s/%s", separator, $1, $2; separator = " " }' \
  || true)"
printf '__HSTREAM_DEPLOY__|%s|%s|%s|%s|%s|%s|%s|%s|%s\n' \
  "${ID:-}" "${VERSION_ID:-}" "${ID_LIKE:-}" "${UBUNTU_CODENAME:-${VERSION_CODENAME:-}}" \
  "$(uname -m)" "${platform}" "${installed_package}" "${installed_version}" "${deepstream_installed}"
REMOTE_DETECT
  )"; then
    NODE_OS["${node}"]="unknown"
    NODE_PLATFORM["${node}"]="unknown"
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="SSH or OS detection failed"
    return 1
  fi

  identity="$(printf '%s\n' "${output}" | sed -n '/^__HSTREAM_DEPLOY__|/p' | tail -n 1)"
  if [[ -z "${identity}" ]]; then
    NODE_OS["${node}"]="unknown"
    NODE_PLATFORM["${node}"]="unknown"
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="invalid OS detection response"
    return 1
  fi
  IFS='|' read -r marker os_id os_version id_like ubuntu_codename architecture platform \
    previous_package previous deepstream_installed extra <<< "${identity}"
  if [[ "${marker}" != "__HSTREAM_DEPLOY__" || -n "${extra:-}" ]]; then
    NODE_OS["${node}"]="unknown"
    NODE_PLATFORM["${node}"]="unknown"
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="invalid OS detection fields"
    return 1
  fi

  NODE_OS["${node}"]="${os_id:-unknown} ${os_version:-unknown}"
  NODE_PLATFORM["${node}"]="${platform:-unknown}"
  NODE_PREVIOUS_PACKAGE["${node}"]="${previous_package:-}"
  NODE_PREVIOUS["${node}"]="${previous:-}"
  NODE_INSTALLED["${node}"]="${previous:-}"

  base_os_id="${os_id}"
  base_os_version="${os_version}"
  if base_os_version="$(ubuntu_release "${os_id}" "${os_version}" "${id_like}" "${ubuntu_codename}")"; then
    base_os_id=ubuntu
    if [[ "${os_id}" != ubuntu ]]; then
      NODE_OS["${node}"]+=" (ubuntu ${base_os_version})"
    fi
  else
    base_os_version="${os_version}"
  fi

  if ! target_key="$(classify_target "${base_os_id}" "${base_os_version}" "${architecture}" "${platform}")"; then
    NODE_TARGET["${node}"]="unsupported"
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="unsupported ${os_id:-OS} ${os_version:-version} ${platform:-platform}/${architecture:-architecture}"
    printf '[%s] ERROR: %s: %s\n' "${OPERATION}" "${node}" "${NODE_DETAIL[${node}]}" >&2
    return 1
  fi

  NODE_TARGET["${node}"]="${target_key}"
  NODE_PLATFORM["${node}"]="$(target_description "${target_key}")"
  NODE_DEEPSTREAM["${node}"]="${deepstream_installed:-}"

  if [[ -z "${SEEN_TARGETS[${target_key}]+set}" ]]; then
    SEEN_TARGETS["${target_key}"]=1
    TARGET_KEYS+=("${target_key}")
    TARGET_BUILD_HOST["${target_key}"]="${node}"
  fi
  printf '[%s] %s: %s (%s), installed HStream: %s\n' \
    "${OPERATION}" "${node}" "${NODE_OS[${node}]}" "${NODE_PLATFORM[${node}]}" \
    "${previous_package:+${previous_package} }${previous:-not installed}"
}

# The Ubuntu release a desktop target runs, in the form a DeepStream package
# tags itself with: desktop-ubuntu26.04-amd64 -> ubuntu26.04.
target_distribution() {
  local target_key="${1#desktop-}"
  printf '%s' "${target_key%-amd64}"
}

# Resolve the artifact for one desktop target.  A package built for that
# target's release is preferred and one built for another release is refused,
# so two desktop targets in the same deployment can take different artifacts.
resolve_target_deepstream_deb() {
  local target_key="$1"
  deepstream_artifact_resolve deploy "${REQUESTED_DEEPSTREAM_DEB}" \
    "make deploy NODES=... DEEPSTREAM_DEB=/path/to/deepstream-9.1_9.1.1-1_amd64.deb" \
    "$(target_distribution "${target_key}")" \
    "${DEPLOY_OUTPUT_DIR}" || return 1
  TARGET_DEEPSTREAM_DEB["${target_key}"]="${DEEPSTREAM_ARTIFACT}"
  # The release the desktop package will be compiled against, and therefore
  # the one its nodes have to be able to satisfy.
  TARGET_DEEPSTREAM_PACKAGE["${target_key}"]="${DEEPSTREAM_ARTIFACT_PACKAGE}"
}

# Mark a node that cannot satisfy the DeepStream its package will ask for.
judge_node_deepstream() {
  local node="$1"
  local required_package="$2"
  local problem
  problem="$(deepstream_requirement_problem "${NODE_DEEPSTREAM[${node}]:-}" "${required_package}")"
  [[ -z "${problem}" ]] && return 0
  NODE_RESULT["${node}"]="FAILED"
  NODE_DETAIL["${node}"]="${problem}"
  printf '[deploy] ERROR: %s: %s.\n' "${node}" "${problem}" >&2
  printf '[deploy] Run "make deploy NODES=%s" to install DeepStream there.\n' "${node}" >&2
  return 1
}

# Keep the target set to the nodes still in play, so a target whose only nodes
# were rejected is not built and a rejected node is not a build host.
rebuild_target_set() {
  local node target_key
  TARGET_KEYS=()
  SEEN_TARGETS=()
  TARGET_BUILD_HOST=()
  for node in "${NODES_LIST[@]}"; do
    [[ -n "${NODE_RESULT[${node}]:-}" ]] && continue
    target_key="${NODE_TARGET[${node}]:-}"
    [[ -n "${target_key}" && "${target_key}" != unsupported ]] || continue
    if [[ -z "${SEEN_TARGETS[${target_key}]+set}" ]]; then
      SEEN_TARGETS["${target_key}"]=1
      TARGET_KEYS+=("${target_key}")
      TARGET_BUILD_HOST["${target_key}"]="${node}"
    fi
  done
}

verify_built_package() {
  local deb="$1"
  local expected_os="$2"
  local expected_platform="$3"
  local expected_arch="$4"
  local actual_package actual_version actual_os actual_platform actual_arch

  if [[ ! -f "${deb}" ]]; then
    printf 'ERROR: expected package was not produced: %s\n' "${deb}" >&2
    return 1
  fi
  actual_package="$(dpkg-deb -f "${deb}" Package 2>/dev/null || true)"
  actual_version="$(dpkg-deb -f "${deb}" Version 2>/dev/null || true)"
  actual_os="$(dpkg-deb -f "${deb}" X-HStream-Target-Ubuntu 2>/dev/null || true)"
  actual_platform="$(dpkg-deb -f "${deb}" X-HStream-Target-Platform 2>/dev/null || true)"
  actual_arch="$(dpkg-deb -f "${deb}" Architecture 2>/dev/null || true)"
  if [[ "${actual_package}" != hstream || "${actual_version}" != "${PACKAGE_VERSION_NORMALIZED}" ||
        "${actual_os}" != "${expected_os}" || "${actual_platform}" != "${expected_platform}" ||
        "${actual_arch}" != "${expected_arch}" ]]; then
    printf 'ERROR: package metadata does not match deployment target: %s\n' "${deb}" >&2
    printf '  got package=%s version=%s ubuntu=%s platform=%s arch=%s\n' \
      "${actual_package:-unknown}" "${actual_version:-unknown}" "${actual_os:-unknown}" \
      "${actual_platform:-unknown}" "${actual_arch:-unknown}" >&2
    return 1
  fi
  if [[ "${expected_platform}" == jetson &&
        "$(dpkg-deb -f "${deb}" X-HStream-Qt 2>/dev/null)" != "${JETSON_QT}" ]]; then
    printf 'ERROR: Jetson package does not match JETSON_QT=%s: %s\n' "${JETSON_QT}" "${deb}" >&2
    return 1
  fi
}

build_target() {
  local target_key="$1"
  local output_dir deb installer build_host

  installer="${TOPDIR}/scripts/install_deb.sh"

  case "${target_key}" in
    desktop-ubuntu24.04-amd64)
      output_dir="${DEPLOY_OUTPUT_DIR}/ubuntu24.04"
      deb="${output_dir}/hstream_${PACKAGE_VERSION_NORMALIZED}_amd64.deb"
      printf '\n[deploy] Building HStream %s for Ubuntu 24.04 amd64...\n' "${PACKAGE_VERSION_NORMALIZED}"
      if ! "${TOPDIR}/scripts/make_deb_docker.sh" \
        --target-ubuntu=24.04 \
        --output-dir="${output_dir}" \
        --version="${PACKAGE_VERSION_NORMALIZED}" \
        --deepstream-deb="${TARGET_DEEPSTREAM_DEB[${target_key}]}"; then
        TARGET_BUILD_ERROR["${target_key}"]="package build failed"
        return 1
      fi
      if ! verify_built_package "${deb}" 24.04 desktop amd64 || [[ ! -x "${installer}" ]]; then
        TARGET_BUILD_ERROR["${target_key}"]="package artifact validation failed"
        return 1
      fi
      TARGET_DEB["${target_key}"]="${deb}"
      TARGET_INSTALLER["${target_key}"]="${installer}"
      ;;
    desktop-ubuntu26.04-amd64)
      output_dir="${DEPLOY_OUTPUT_DIR}/ubuntu26.04"
      deb="${output_dir}/hstream_${PACKAGE_VERSION_NORMALIZED}_amd64.deb"
      printf '\n[deploy] Building HStream %s for Ubuntu 26.04 amd64...\n' "${PACKAGE_VERSION_NORMALIZED}"
      if ! "${TOPDIR}/scripts/make_deb_docker.sh" \
        --target-ubuntu=26.04 \
        --output-dir="${output_dir}" \
        --version="${PACKAGE_VERSION_NORMALIZED}" \
        --deepstream-deb="${TARGET_DEEPSTREAM_DEB[${target_key}]}"; then
        TARGET_BUILD_ERROR["${target_key}"]="package build failed"
        return 1
      fi
      if ! verify_built_package "${deb}" 26.04 desktop amd64 || [[ ! -x "${installer}" ]]; then
        TARGET_BUILD_ERROR["${target_key}"]="package artifact validation failed"
        return 1
      fi
      TARGET_DEB["${target_key}"]="${deb}"
      TARGET_INSTALLER["${target_key}"]="${installer}"
      ;;
    jetson-ubuntu24.04-arm64)
      output_dir="${DEPLOY_OUTPUT_DIR}/jetson"
      deb="${output_dir}/hstream_${PACKAGE_VERSION_NORMALIZED}_arm64.deb"
      build_host="${TARGET_BUILD_HOST[${target_key}]}"
      printf '\n[deploy] Building HStream %s for Jetson on %s...\n' \
        "${PACKAGE_VERSION_NORMALIZED}" "${build_host}"
      if ! JETSON_QT="${JETSON_QT}" DEPLOY_DEEPSTREAM="${DEPLOY_DEEPSTREAM}" \
        "${TOPDIR}/scripts/make_deb_jetson.sh" \
        --host="${build_host}" \
        --output-dir="${output_dir}" \
        --version="${PACKAGE_VERSION_NORMALIZED}"; then
        TARGET_BUILD_ERROR["${target_key}"]="package build failed on ${build_host}"
        return 1
      fi
      if ! verify_built_package "${deb}" 24.04 jetson arm64; then
        TARGET_BUILD_ERROR["${target_key}"]="package artifact validation failed"
        return 1
      fi
      TARGET_DEB["${target_key}"]="${deb}"
      ;;
    *)
      TARGET_BUILD_ERROR["${target_key}"]="unsupported build target"
      return 1
      ;;
  esac
}

query_installed_version() {
  local node="$1"
  local output version
  if ! output="$(ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" \
    "status=\$(dpkg-query -W -f='\${db:Status-Status}' hstream 2>/dev/null || true); version=; if [ \"\${status}\" = installed ]; then version=\$(dpkg-query -W -f='\${Version}' hstream); fi; printf '__HSTREAM_VERSION__|%s\\n' \"\${version}\"")"; then
    return 1
  fi
  version="$(printf '%s\n' "${output}" | sed -n 's/^__HSTREAM_VERSION__|//p' | tail -n 1)"
  printf '%s' "${version}"
}

create_remote_directory() {
  local node="$1"
  local output remote_dir
  if ! output="$(ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" \
    'mktemp -d /tmp/hstream-deploy.XXXXXX')"; then
    return 1
  fi
  remote_dir="$(printf '%s\n' "${output}" | tail -n 1)"
  if [[ ! "${remote_dir}" =~ ^/tmp/hstream-deploy\.[A-Za-z0-9]+$ ]]; then
    printf 'ERROR: %s returned an unsafe deployment directory: %s\n' "${node}" "${remote_dir}" >&2
    return 1
  fi
  printf '%s' "${remote_dir}"
}

cleanup_remote_directory() {
  local node="$1"
  local remote_dir="$2"
  [[ "${remote_dir}" =~ ^/tmp/hstream-deploy\.[A-Za-z0-9]+$ ]] || return 0
  ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" \
    "rm -rf -- '${remote_dir}'" >/dev/null 2>&1 || true
}

deploy_desktop() {
  local node="$1"
  local deb="$2"
  local installer="$3"
  # The artifact resolved for this node's target, which on a mixed deployment
  # is not the one another node receives.  A light deployment installs no
  # DeepStream and passes none.
  local deepstream_deb="${4:-}"
  local remote_dir deb_name installer_name deepstream_option status=0
  local -a uploads=()

  printf '[deploy] %s: preparing upload directory...\n' "${node}"
  if ! remote_dir="$(create_remote_directory "${node}")"; then
    return 1
  fi
  deb_name="$(basename "${deb}")"
  installer_name="$(basename "${installer}")"
  uploads=("${deb}" "${installer}")

  # Send the installer the option itself rather than a name that would be empty
  # in a light deployment: ssh joins its arguments into one command string for
  # the remote shell, which drops an empty one and shifts every later argument.
  # A light deployment adds nothing to the upload below, which is what makes it
  # quick; the artifact is by far the slowest part of an ordinary one.
  if [[ "${DEPLOY_DEEPSTREAM}" -eq 1 ]]; then
    uploads+=("${deepstream_deb}")
    deepstream_option="--deepstream-deb=${remote_dir}/$(basename "${deepstream_deb}")"
    printf '[deploy] %s: uploading HStream, installer, and DeepStream (this can take several minutes)...\n' "${node}"
  else
    deepstream_option="--no-deepstream"
    printf '[deploy] %s: uploading HStream and installer (DeepStream unchanged)...\n' "${node}"
  fi

  if ! scp -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" \
    "${uploads[@]}" "${node}:${remote_dir}/"; then
    status=1
  elif ! ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" bash -s -- \
    "${remote_dir}" "${installer_name}" "${deepstream_option}" "${deb_name}" <<'REMOTE_INSTALL_DESKTOP'
set -euo pipefail
remote_dir="$1"
installer_name="$2"
deepstream_option="$3"
deb_name="$4"
printf '[deploy] Upload complete; starting desktop installation on %s...\n' "$(hostname)"
chmod 0755 "${remote_dir}/${installer_name}"
sudo -n "${remote_dir}/${installer_name}" \
  --force-hstream \
  "${deepstream_option}" \
  --hstream-deb="${remote_dir}/${deb_name}"
REMOTE_INSTALL_DESKTOP
  then
    status=1
  fi
  cleanup_remote_directory "${node}" "${remote_dir}"
  return "${status}"
}

deploy_jetson() {
  local node="$1"
  local deb="$2"
  local remote_dir deb_name status=0

  printf '[deploy] %s: preparing upload directory...\n' "${node}"
  if ! remote_dir="$(create_remote_directory "${node}")"; then
    return 1
  fi
  deb_name="$(basename "${deb}")"

  printf '[deploy] %s: uploading HStream (this can take several minutes)...\n' "${node}"
  if ! scp -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" \
    "${deb}" "${node}:${remote_dir}/"; then
    status=1
  elif ! ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" bash -s -- \
    "${remote_dir}" "${deb_name}" "${DEPLOY_DEEPSTREAM}" <<'REMOTE_INSTALL_JETSON'
set -euo pipefail
remote_dir="$1"
deb_name="$2"
deploy_deepstream="$3"
printf '[deploy] Upload complete; starting Jetson installation on %s...\n' "$(hostname)"
export DEBIAN_FRONTEND=noninteractive
package="${remote_dir}/${deb_name}"
# A Jetson is never sent a DeepStream artifact, but APT will happily install or
# upgrade one from this node's own repositories to satisfy the package, and a
# light deployment promised it would not.  The node passed its check before the
# build; this judges the transaction that is about to run.
if [ "${deploy_deepstream}" = 0 ]; then
  planned="$(sudo -n apt-get install --simulate --no-install-recommends --reinstall \
    --allow-downgrades "${package}" \
    | awk '($1 == "Inst" || $1 == "Conf" || $1 == "Remv" || $1 == "Purg") && $2 ~ /^deepstream/ { print $1 " " $2 }')"
  if [ -n "${planned}" ]; then
    echo "ERROR: installing HStream here would change DeepStream:" >&2
    printf '%s\n' "${planned}" | sed 's/^/  /' >&2
    exit 1
  fi
fi
sudo -n apt-get install -y --no-install-recommends --reinstall --allow-downgrades "${package}"
sudo -n apt-get check
REMOTE_INSTALL_JETSON
  then
    status=1
  fi
  cleanup_remote_directory "${node}" "${remote_dir}"
  return "${status}"
}

deploy_node() {
  local node="$1"
  local target_key="${NODE_TARGET[${node}]}"
  local deb="${TARGET_DEB[${target_key}]:-}"
  local installed action

  if [[ -z "${deb}" ]]; then
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="${TARGET_BUILD_ERROR[${target_key}]:-package unavailable}"
    return 1
  fi

  printf '\n[deploy] Deploying %s to %s...\n' "$(basename "${deb}")" "${node}"
  case "${target_key}" in
    desktop-*)
      if ! deploy_desktop "${node}" "${deb}" "${TARGET_INSTALLER[${target_key}]}" \
        "${TARGET_DEEPSTREAM_DEB[${target_key}]:-}"; then
        NODE_RESULT["${node}"]="FAILED"
        NODE_DETAIL["${node}"]="upload or installation failed"
        return 1
      fi
      ;;
    jetson-*)
      if ! deploy_jetson "${node}" "${deb}"; then
        NODE_RESULT["${node}"]="FAILED"
        NODE_DETAIL["${node}"]="upload or installation failed"
        return 1
      fi
      ;;
  esac

  if ! installed="$(query_installed_version "${node}")" || [[ "${installed}" != "${PACKAGE_VERSION_NORMALIZED}" ]]; then
    NODE_INSTALLED["${node}"]="${installed:-unknown}"
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="post-install version verification failed"
    return 1
  fi

  NODE_INSTALLED["${node}"]="${installed}"
  if ! ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" \
    sudo -n /usr/bin/python3 -I /opt/hstream/scripts/restart_workflow_controllers.py; then
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="package installed; workflow controller restart or heartbeat check failed"
    return 1
  fi
  action="$(deployment_action \
    "${NODE_PREVIOUS[${node}]:-}" "${installed}" "${NODE_PREVIOUS_PACKAGE[${node}]:-hstream}")"
  NODE_RESULT["${node}"]="OK"
  NODE_DETAIL["${node}"]="${action}"
  printf '[deploy] %s: HStream %s (%s).\n' "${node}" "${installed}" "${action}"
}

undeploy_node() {
  local node="$1"
  local installed

  if [[ -z "${NODE_PREVIOUS[${node}]:-}" ]]; then
    NODE_INSTALLED["${node}"]=""
    NODE_RESULT["${node}"]="OK"
    NODE_DETAIL["${node}"]="already absent"
    printf '[undeploy] %s: HStream is already absent.\n' "${node}"
    return 0
  fi

  printf '\n[undeploy] Removing %s %s from %s...\n' \
    "${NODE_PREVIOUS_PACKAGE[${node}]:-hstream}" "${NODE_PREVIOUS[${node}]}" "${node}"
  if ! ssh -o BatchMode=yes -o "ConnectTimeout=${SSH_CONNECT_TIMEOUT}" "${node}" bash -s <<'REMOTE_UNDEPLOY'
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
packages=()
for package in hstream hmstream; do
  status="$(dpkg-query -W -f='${db:Status-Status}' "${package}" 2>/dev/null || true)"
  if [ "${status}" = installed ]; then packages+=("${package}"); fi
done
if [ "${#packages[@]}" -gt 0 ]; then
  sudo -n apt-get remove --purge -y "${packages[@]}"
fi
for package in hstream hmstream; do
  status="$(dpkg-query -W -f='${db:Status-Status}' "${package}" 2>/dev/null || true)"
  if [ "${status}" = installed ]; then
    echo "ERROR: ${package} remains installed after package removal." >&2
    exit 1
  fi
done
REMOTE_UNDEPLOY
  then
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="package removal failed"
    return 1
  fi

  if ! installed="$(query_installed_version "${node}")"; then
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="post-removal verification failed"
    return 1
  fi
  if [[ -n "${installed}" ]]; then
    NODE_INSTALLED["${node}"]="${installed}"
    NODE_RESULT["${node}"]="FAILED"
    NODE_DETAIL["${node}"]="HStream ${installed} remains installed"
    return 1
  fi

  NODE_INSTALLED["${node}"]=""
  NODE_RESULT["${node}"]="OK"
  NODE_DETAIL["${node}"]="removed"
  printf '[undeploy] %s: HStream removed.\n' "${node}"
}

print_summary() {
  local node os platform previous previous_package installed result
  local node_width=4 os_width=2 platform_width=8 previous_width=8 installed_width=9 result_width=6

  for node in "${NODES_LIST[@]}"; do
    previous="${NODE_PREVIOUS[${node}]:---}"
    previous_package="${NODE_PREVIOUS_PACKAGE[${node}]:-}"
    if [[ -n "${previous_package}" && "${previous_package}" != hstream && "${previous}" != -- ]]; then
      previous="${previous_package}@${previous}"
    fi
    installed="${NODE_INSTALLED[${node}]:---}"
    os="${NODE_OS[${node}]:-unknown}"
    platform="${NODE_PLATFORM[${node}]:-unknown}"
    result="${NODE_RESULT[${node}]:-FAILED}: ${NODE_DETAIL[${node}]:-not attempted}"
    (( ${#node} > node_width )) && node_width=${#node}
    (( ${#os} > os_width )) && os_width=${#os}
    (( ${#platform} > platform_width )) && platform_width=${#platform}
    (( ${#previous} > previous_width )) && previous_width=${#previous}
    (( ${#installed} > installed_width )) && installed_width=${#installed}
    (( ${#result} > result_width )) && result_width=${#result}
  done

  if [[ "${OPERATION}" == undeploy ]]; then
    printf '\nUndeployment summary\n'
  elif [[ "${DEPLOY_DEEPSTREAM}" -eq 0 ]]; then
    printf '\nDeployment summary (DeepStream unchanged)\n'
  else
    printf '\nDeployment summary\n'
  fi
  printf '%-*s  %-*s  %-*s  %-*s  %-*s  %-*s\n' \
    "${node_width}" NODE "${os_width}" OS "${platform_width}" TARGET \
    "${previous_width}" PREVIOUS "${installed_width}" INSTALLED "${result_width}" RESULT
  printf '%*s  %*s  %*s  %*s  %*s  %*s\n' \
    "${node_width}" '' "${os_width}" '' "${platform_width}" '' \
    "${previous_width}" '' "${installed_width}" '' "${result_width}" '' | tr ' ' '-'
  for node in "${NODES_LIST[@]}"; do
    previous="${NODE_PREVIOUS[${node}]:---}"
    previous_package="${NODE_PREVIOUS_PACKAGE[${node}]:-}"
    if [[ -n "${previous_package}" && "${previous_package}" != hstream && "${previous}" != -- ]]; then
      previous="${previous_package}@${previous}"
    fi
    installed="${NODE_INSTALLED[${node}]:---}"
    result="${NODE_RESULT[${node}]:-FAILED}: ${NODE_DETAIL[${node}]:-not attempted}"
    printf '%-*s  %-*s  %-*s  %-*s  %-*s  %-*s\n' \
      "${node_width}" "${node}" \
      "${os_width}" "${NODE_OS[${node}]:-unknown}" \
      "${platform_width}" "${NODE_PLATFORM[${node}]:-unknown}" \
      "${previous_width}" "${previous}" \
      "${installed_width}" "${installed}" \
      "${result_width}" "${result}"
  done
}

# Package builds on different machines, and installations on different nodes,
# run at the same time.  Each is a job: a function in a subshell that leads a
# process group of its own and writes its output to a file.  finish_jobs
# prints that output one job at a time, in the order the jobs were started and
# as it is written for the job whose turn it is, so a deployment reads as it
# did when its steps ran one after another.  A job's variables end with its
# subshell: what it found goes back through a file (save_fields).
#
# Four rules hold while a job runs, in start_job, finish_jobs, stop_jobs and
# what they call:
# - No command substitution and no process substitution.  In the child of one,
#   bash passes a hangup on to every job, so a job would get the terminal's
#   hangup and then this script's termination; and bash 5.2 does not run a
#   trap that is pending when it reads a substitution.  What a command prints
#   is read from a file instead.
# - No continue and no break.  bash drops a trapped signal that arrives while
#   it runs one of the two: it takes the trap for run and skips the trap's
#   commands, and the script goes on as if nobody had told it to end.
# - No command that the script waits for in the ordinary way.  bash handles an
#   interrupt that reaches it during such a wait by itself: one that arrives
#   just after the command has ended is forgotten, and one that arrives as
#   bash 5.2 sets the wait up makes that bash send itself the interrupt
#   without end.  A command runs beside the script instead and is waited for
#   with the wait builtin, which a trapped signal ends at once.
# - A job is signalled once.  A second termination can cut short the cleanup
#   a build makes after the first: bash ends the Jetson build's cleanup on the
#   spot, and the Docker client that removes a build's container takes a
#   termination whatever the shell that started it ignores.  Then a build
#   directory can stay on the Jetson, or a container can go on building.  So
#   stop_jobs runs deaf to the signals whose traps call it, in the exit trap
#   and in abandon_jobs, and does nothing once it has run.
# stop_jobs has one exception to the first rule, for a list it cannot write
# or read back.  start_job's substitution makes the jobs' directory, before
# the first job.  The script waits for those two in the ordinary way, and for
# the rm with which clear_jobs removes the jobs' directory.  That is three
# exceptions to the third rule: start_job's comes before the first job,
# stop_jobs runs only where the script ignores the interrupt, and the other
# callers of clear_jobs call it once every job has ended.
# The functions go by bash's list of this shell's own jobs, so they work in
# the shell that started the jobs and in no subshell of it.

# start_job LABEL FUNCTION [ARGUMENT...]
#
# LABEL names the job where it ends before its turn to be shown.
start_job() {
  local label="$1"
  shift
  local index="${#JOB_PIDS[@]}"
  local output
  if [[ -z "${JOB_DIR}" ]]; then
    JOB_DIR="$(mktemp -d "${TMPDIR:-/tmp}/hstream-deploy-jobs.XXXXXX")" || return 1
  fi
  # Opened here and handed to the job, so that the file is there to be read
  # from the moment the job exists.  It is a regular file: a program of a job
  # that opened its own output again by name, as a redirection to the name of
  # its standard error does, would cut off what the job had written.
  exec {output}>> "${JOB_DIR}/${index}.log" || return 1
  # Monitor mode for this one fork: bash then makes the job the leader of a
  # process group of its own, so that stop_jobs can signal everything the job
  # started and nothing else.  The job turns the mode off again, for itself and
  # for a script it runs with SHELLOPTS exported, and what it starts stays in
  # its group.  A job reads nothing from the terminal: in a group of its own,
  # reading it would stop the job.
  set -m
  { set +m; "$@"; } >&"${output}"- 2>&1 < /dev/null &
  JOB_PIDS[index]=$!
  set +m
  exec {output}>&-
  JOB_LABELS[index]="${label}"
  JOB_STATUS[index]=""
}

# Read what `jobs -pr` prints into RUNNING_JOBS, a line for each job that has
# not ended: the number of the process that leads it.  bash keeps that list
# itself: it has a job from the moment the job exists, it has no job that has
# ended, and it does not take another process, which got the number of a job
# that ended long ago, for the job.  A command the script runs beside itself
# is on the list while it runs.  Fails where the list cannot be written or
# read back: jobs does not say when its own writing failed, so a line follows
# the list that echo writes, which does say, and that line is looked for when
# the list is read.
list_running_jobs() {
  local pid
  RUNNING_JOBS=""
  { jobs -pr; echo "the end"; } 2> /dev/null > "${JOB_DIR}/running" || return 1
  while read -r pid; do
    if [[ "${pid}" == "the end" ]]; then return 0; fi
    RUNNING_JOBS+="${pid}"$'\n'
  done < "${JOB_DIR}/running"
  return 1
}

# job_ended INDEX RUNNING
#
# Whether a job has ended; its exit status is then in JOB_STATUS.  RUNNING is
# what list_running_jobs read.
job_ended() {
  local index="$1"
  local running="$2"
  local status=0
  [[ -z "${JOB_STATUS[index]}" ]] || return 0
  if [[ $'\n'"${running}" == *$'\n'"${JOB_PIDS[index]}"$'\n'* ]]; then
    return 1
  fi
  wait "${JOB_PIDS[index]}" 2>/dev/null || status=$?
  JOB_STATUS[index]="${status}"
}

# abandon_jobs STATUS [MESSAGE]
#
# End the jobs and, with them, the script: what the jobs write can no longer
# be shown.  The script is made deaf first, as each of its traps makes it, so
# that no trap ends the jobs a second time while they are ended here.
abandon_jobs() {
  trap "" HUP INT TERM PIPE
  stop_jobs
  if [[ -n "${2:-}" ]]; then printf '[%s] ERROR: %s\n' "${OPERATION}" "$2" >&2; fi
  exit "$1"
}

# Print the output of every job, in the order the jobs were started, and
# return once all of them have ended.  Where the output can no longer be
# printed, the jobs are ended and the script with them.
finish_jobs() {
  local index later log ended outcome last
  local printing="${JOB_DIR}/printing"
  # Whether what was printed last ended its line.
  local line_ended=1
  for index in "${!JOB_PIDS[@]}"; do
    exec {log}< "${JOB_DIR}/${index}.log" \
      || abandon_jobs 1 "what ${JOB_LABELS[index]} writes cannot be read in ${JOB_DIR}; the jobs were ended."
    ended=0
    until (( ended )); do
      # Ask before reading, so that what a job wrote before it ended is read
      # after it ended.
      if ! list_running_jobs; then
        abandon_jobs 1 "the list of running jobs cannot be written or read back in ${JOB_DIR}; the jobs were ended."
      fi
      ended=1
      job_ended "${index}" "${RUNNING_JOBS}" || ended=0
      # What is new goes through a file of its own, which shows whether it
      # ends a line.
      cat <&"${log}" > "${printing}" &
      wait "$!" || abandon_jobs 1 "what the jobs wrote cannot be copied in ${JOB_DIR}; the jobs were ended."
      if [[ -s "${printing}" ]]; then
        # A copy that fails: whoever read this script's output has gone.
        cat "${printing}" &
        wait "$!" || abandon_jobs "$?" "the jobs' output can no longer be printed; the jobs were ended."
        # read succeeds on the last byte alone only if that byte ends a line.
        line_ended=0
        tail -c 1 "${printing}" > "${printing}.end" &
        wait "$!"
        if read -r last < "${printing}.end"; then line_ended=1; fi
      fi
      if (( ! ended )); then
        for later in "${!JOB_PIDS[@]}"; do
          if (( later > index )) && [[ -z "${JOB_STATUS[later]}" ]] && job_ended "${later}" "${RUNNING_JOBS}"; then
            outcome="has finished"
            (( JOB_STATUS[later] == 0 )) || outcome="has FAILED"
            # The job whose turn it is may be in the middle of a line.
            (( line_ended )) || printf '\n'
            printf '[%s] %s %s; its output follows in turn.\n' \
              "${OPERATION}" "${JOB_LABELS[later]^}" "${outcome}"
            line_ended=1
          fi
        done
        sleep 0.2 &
        wait "$!"
      fi
    done
    exec {log}<&-
    # What is printed next starts a line, whether or not the job ended its last.
    (( line_ended )) || printf '\n'
    line_ended=1
  done
}

# Whether the kernel can be asked about a process here: there is a /proc, and
# it knows this shell by the number bash has for it.  The /proc of another
# process namespace does not.
proc_is_there() {
  local stat
  read -r stat 2> /dev/null < /proc/self/stat || return 1
  [[ "${stat%% *}" == "${BASHPID}" ]]
}

# End a job with everything it started: a termination to the process group the
# job leads.  A negative number names a process group.  -1 names every process
# this account may signal, and 0 this script's own group, so only the number
# of a process other than the first will do.
#
# The number comes from a list that bash wrote a moment ago, and bash has gone
# on reaping since: a number it has reaped is free for the kernel to give to
# another process.  So the kernel is asked what the number is, just before it
# is signalled, and it is signalled only where it is a child of this shell
# that leads a process group.  A job is one.  A command the script runs beside
# itself is on bash's list as well, is a child too and leads no group:
# stop_jobs ends it another way.  A number that is no process any more is not
# signalled either, and with it what a job whose own shell has just ended
# left in its group.  Of what the kernel says the first line is read, so a
# process whose name holds a line break is read wrongly; no job has such a
# name.  Where there is no /proc to ask, the number is signalled as bash
# listed it.
end_job() {
  local pid="$1"
  local stat parent group
  if [[ ! "${pid}" =~ ^[1-9][0-9]*$ ]] || (( pid <= 1 )); then return 0; fi
  if proc_is_there; then
    read -r stat 2> /dev/null < "/proc/${pid}/stat" || return 0
    # After the name, which is in parentheses and may hold any character,
    # come the state, the parent and the process group.
    stat="${stat##*) }"
    stat="${stat#* }"
    parent="${stat%% *}"
    stat="${stat#* }"
    group="${stat%% *}"
    if [[ "${parent}" != "${BASHPID}" || "${group}" != "${pid}" ]]; then return 0; fi
  fi
  kill -TERM -- "-${pid}" 2>/dev/null || true
  # A process that is stopped takes the termination once it goes on.
  kill -CONT -- "-${pid}" 2>/dev/null || true
}

# End the jobs that have not ended, and forget them all, with what they wrote
# and was not shown yet.  It does not wait for what it ended.
stop_jobs() {
  local pid
  # The jobs' directory is there from before the first job until the jobs are
  # forgotten.  Without it no job is left to end: none was started, or all
  # have ended, or this function has signalled them already, and a job is
  # signalled once.
  if [[ -z "${JOB_DIR}" ]]; then return 0; fi
  if list_running_jobs; then
    while read -r pid; do
      end_job "${pid}"
    done <<< "${RUNNING_JOBS}"
  else
    # The list could not be written or read back.  A command substitution is
    # the way left to read it, and better than jobs that run on.
    for pid in $(jobs -pr); do
      end_job "${pid}"
    done
  fi
  # A command the script runs beside itself: finish_jobs has four, one at a
  # time.  It is ended through bash's own record of it, which the word its
  # command begins with names, and not by its number: bash signals such a
  # command only while it has not reaped it, and the number of one it has
  # reaped may be another process's.  At a closed terminal the command has
  # mostly died of the hangup by now.  A job's command begins with a brace.
  kill -TERM %cat %tail %sleep 2> /dev/null || true
  kill -CONT %cat %tail %sleep 2> /dev/null || true
  clear_jobs
}

# Forget the jobs, with their output and results.
clear_jobs() {
  JOB_PIDS=()
  JOB_LABELS=()
  JOB_STATUS=()
  if [[ "${JOB_DIR}" == */hstream-deploy-jobs.* ]]; then
    rm -rf -- "${JOB_DIR}"
  fi
  JOB_DIR=""
}

# save_fields FILE FIELD...
#
# What a job found, for the script that started it.  The file appears whole
# or not at all: a job that is ended while it writes leaves no record.
save_fields() {
  local file="$1"
  shift
  printf '%s\0' "$@" > "${file}.partial" && mv -- "${file}.partial" "${file}"
}

# load_fields FILE COUNT
#
# Read the COUNT fields a job saved into FIELDS.  Fails when the job left no
# record of that many.
load_fields() {
  FIELDS=()
  [[ -f "$1" ]] || return 1
  mapfile -d '' -t FIELDS < "$1"
  (( ${#FIELDS[@]} == $2 ))
}

# The machine a target's package is built on: this one for a desktop package,
# in Docker, and the first Jetson node for the Jetson package.  No node can
# have the name this machine is given here.
target_build_machine() {
  case "$1" in
    jetson-*) printf '%s' "${TARGET_BUILD_HOST[$1]}" ;;
    *) printf 'this machine' ;;
  esac
}

# The job of one machine: its targets, one after another.
build_lane() {
  local target_key status=0
  for target_key in "$@"; do
    build_target "${target_key}" || status=1
    save_fields "${JOB_DIR}/target.${target_key}" \
      "${TARGET_DEB[${target_key}]:-}" "${TARGET_INSTALLER[${target_key}]:-}" \
      "${TARGET_BUILD_ERROR[${target_key}]:-}"
  done
  return "${status}"
}

# Build the package of every target that has not failed already.  Machines
# build at the same time.  The targets of one machine are built one after
# another: a build takes every core of its machine and much of its memory.
build_packages() {
  local target_key machine status=0
  local -a machines=()
  local -A lane=()
  for target_key in "${TARGET_KEYS[@]}"; do
    if [[ -n "${TARGET_BUILD_ERROR[${target_key}]:-}" ]]; then continue; fi
    machine="$(target_build_machine "${target_key}")"
    if [[ -z "${lane[${machine}]:-}" ]]; then machines+=("${machine}"); fi
    lane["${machine}"]+="${target_key} "
  done
  if [[ "${#machines[@]}" -eq 0 ]]; then return 0; fi

  # Every build reads the model cache, and the Jetson build copies it to its
  # node.  Fill it before any build starts, so that none of them reads it
  # while another one downloads into it.
  if ! prefetch_package_assets deploy; then
    for machine in "${machines[@]}"; do
      for target_key in ${lane[${machine}]}; do
        TARGET_BUILD_ERROR["${target_key}"]="pretrained assets unavailable"
      done
    done
    return 1
  fi

  if [[ "${#machines[@]}" -gt 1 ]]; then
    printf '\n[deploy] Building on %d machines at the same time, one package at a time on each:\n' \
      "${#machines[@]}"
    for machine in "${machines[@]}"; do
      printf '[deploy]   %s: %s\n' "${machine}" "${lane[${machine}]% }"
    done
    printf '[deploy] Their output follows one machine at a time.\n'
  fi
  for machine in "${machines[@]}"; do
    # shellcheck disable=SC2086 # deliberate splitting: a target key holds no space
    start_job "the package build on ${machine}" build_lane ${lane[${machine}]} || status=1
  done
  finish_jobs
  for machine in "${machines[@]}"; do
    for target_key in ${lane[${machine}]}; do
      if load_fields "${JOB_DIR}/target.${target_key}" 3; then
        if [[ -n "${FIELDS[0]}" ]]; then TARGET_DEB["${target_key}"]="${FIELDS[0]}"; fi
        if [[ -n "${FIELDS[1]}" ]]; then TARGET_INSTALLER["${target_key}"]="${FIELDS[1]}"; fi
        if [[ -n "${FIELDS[2]}" ]]; then TARGET_BUILD_ERROR["${target_key}"]="${FIELDS[2]}"; fi
      else
        TARGET_BUILD_ERROR["${target_key}"]="package build ended without a result"
      fi
      if [[ -z "${TARGET_DEB[${target_key}]:-}" ]]; then status=1; fi
    done
  done
  clear_jobs
  return "${status}"
}

# The job of one node.
deploy_node_job() {
  local node="$1"
  local status=0
  deploy_node "${node}" || status=1
  save_fields "${JOB_DIR}/node.${node}" \
    "${NODE_RESULT[${node}]:-}" "${NODE_DETAIL[${node}]:-}" "${NODE_INSTALLED[${node}]:-}"
  return "${status}"
}

# Install on every node that is still in play, all of them at the same time:
# each installation runs on a node of its own.
deploy_nodes() {
  local node status=0
  local -a nodes=()
  for node in "${NODES_LIST[@]}"; do
    if [[ -n "${NODE_RESULT[${node}]:-}" ]]; then continue; fi
    if [[ -z "${TARGET_DEB[${NODE_TARGET[${node}]}]:-}" ]]; then
      # No package was built for it: deploy_node records why and runs nothing.
      deploy_node "${node}" || status=1
      continue
    fi
    nodes+=("${node}")
  done
  if [[ "${#nodes[@]}" -eq 0 ]]; then return "${status}"; fi

  if [[ "${#nodes[@]}" -gt 1 ]]; then
    printf '\n[deploy] Installing on %d nodes at the same time; their output follows one node at a time.\n' \
      "${#nodes[@]}"
  fi
  for node in "${nodes[@]}"; do
    start_job "the installation on ${node}" deploy_node_job "${node}" || status=1
  done
  finish_jobs
  for node in "${nodes[@]}"; do
    if load_fields "${JOB_DIR}/node.${node}" 3 && [[ -n "${FIELDS[0]}" ]]; then
      NODE_RESULT["${node}"]="${FIELDS[0]}"
      NODE_DETAIL["${node}"]="${FIELDS[1]}"
      NODE_INSTALLED["${node}"]="${FIELDS[2]}"
    else
      NODE_RESULT["${node}"]="FAILED"
      NODE_DETAIL["${node}"]="installation ended without a result"
    fi
    if [[ "${NODE_RESULT[${node}]}" != OK ]]; then status=1; fi
  done
  clear_jobs
  return "${status}"
}

main() {
  local target_key node source_epoch source_hash deepstream_package
  local overall_status=0 needs_desktop=0

  while [[ $# -gt 0 ]]; do
    case "$1" in
      --nodes)
        if [[ $# -lt 2 ]]; then
          printf 'ERROR: --nodes requires a comma-separated value.\n' >&2
          return 2
        fi
        NODES_CSV="$2"
        shift
        ;;
      --nodes=*) NODES_CSV="${1#*=}" ;;
      --undeploy) OPERATION="undeploy" ;;
      --no-deepstream) DEPLOY_DEEPSTREAM=0 ;;
      -h|--help) usage; return 0 ;;
      *) printf 'ERROR: unknown option: %s\n' "$1" >&2; usage >&2; return 2 ;;
    esac
    shift
  done

  parse_nodes "${NODES_CSV}" || return $?
  require_local_commands || return 1
  require_clean_repository || return 1

  if [[ "${OPERATION}" == deploy && "${DEPLOY_DEEPSTREAM}" -eq 0 ]]; then
    printf '[deploy] Light deployment: every node keeps the DeepStream it has.\n'
  fi

  for node in "${NODES_LIST[@]}"; do
    if ! detect_node "${node}"; then
      overall_status=1
    fi
  done

  if [[ "${OPERATION}" == undeploy ]]; then
    for node in "${NODES_LIST[@]}"; do
      if [[ -n "${NODE_RESULT[${node}]:-}" ]]; then continue; fi
      if ! undeploy_node "${node}"; then overall_status=1; fi
    done
    print_summary
    return "${overall_status}"
  fi

  if [[ -z "${REQUESTED_PACKAGE_VERSION}" ]]; then
    if ! source_epoch="$(git -C "${TOPDIR}" show -s --format=%ct HEAD)" ||
       ! source_hash="$(git -C "${TOPDIR}" rev-parse --short=7 HEAD)"; then
      printf 'ERROR: could not derive a package version from Git HEAD.\n' >&2
      return 1
    fi
    REQUESTED_PACKAGE_VERSION="0.0.${source_epoch}+git.${source_hash}"
  fi
  PACKAGE_VERSION_NORMALIZED="$(normalize_package_version "${REQUESTED_PACKAGE_VERSION}")"
  if [[ -z "${PACKAGE_VERSION_NORMALIZED}" ]] || ! dpkg --validate-version "${PACKAGE_VERSION_NORMALIZED}" >/dev/null 2>&1; then
    printf 'ERROR: invalid package version: %s\n' "${REQUESTED_PACKAGE_VERSION}" >&2
    return 2
  fi

  for target_key in "${TARGET_KEYS[@]}"; do
    if [[ "${target_key}" == desktop-* ]]; then needs_desktop=1; fi
    if [[ "${target_key}" == jetson-* &&
          ! "${PACKAGE_VERSION_NORMALIZED}" =~ ^[0-9]+([.][0-9]+){2}([+~.-][A-Za-z0-9.+:~-]+)?$ ]]; then
      TARGET_BUILD_ERROR["${target_key}"]="Jetson package version must have MAJOR.MINOR.PATCH form"
      overall_status=1
    fi
  done

  if [[ "${needs_desktop}" -eq 1 && "${DEPLOY_DEEPSTREAM}" -eq 0 ]]; then
    printf '[deploy] HStream is compiled against DeepStream, so the builder still needs the artifact.\n'
    printf '[deploy] It is a build input only; no node will receive or install it.\n'
  fi
  # One resolution per desktop target: the releases differ, and so may the
  # artifact each one takes.  A target without an artifact fails on its own;
  # the other targets still build.
  for target_key in "${TARGET_KEYS[@]}"; do
    if [[ "${target_key}" != desktop-* ]]; then continue; fi
    if ! resolve_target_deepstream_deb "${target_key}"; then
      TARGET_BUILD_ERROR["${target_key}"]="DeepStream build artifact unavailable"
      overall_status=1
    fi
  done

  # Judge each node before anything is built, now that the release a desktop
  # package will ask for is known: it is the one the artifact above carries.  A
  # Jetson package is built on the node against its own SDK, so it will ask for
  # whatever that node already has and any supported release satisfies it.
  if [[ "${DEPLOY_DEEPSTREAM}" -eq 0 ]]; then
    for node in "${NODES_LIST[@]}"; do
      if [[ -n "${NODE_RESULT[${node}]:-}" ]]; then continue; fi
      if [[ "${NODE_TARGET[${node}]}" == desktop-* ]]; then
        deepstream_package="${TARGET_DEEPSTREAM_PACKAGE[${NODE_TARGET[${node}]}]:-}"
        if [[ -z "${deepstream_package}" ]]; then continue; fi
        judge_node_deepstream "${node}" "${deepstream_package}" || overall_status=1
      else
        judge_node_deepstream "${node}" "" || overall_status=1
      fi
    done
    rebuild_target_set
  fi

  build_packages || overall_status=1
  deploy_nodes || overall_status=1

  print_summary
  return "${overall_status}"
}

# The script ends its jobs when it ends itself: where it returns or exits, and
# at a hangup, an interrupt, a termination or a broken pipe, one or several.
# A job leads a process group of its own, and the terminal sends its
# interrupt and its hangup to this script's group, not to a job's.  A
# terminal that is closed sends its hangup twice, and a second signal that
# arrives while bash runs the exit trap for the first ends the shell where it
# stands, with the jobs still running.  So those four signals each have a
# trap, and every trap first makes the script deaf to all four.  Another
# signal that ends the script (USR1, USR2, ALRM) is not held off that way, and
# a kill ends the script with its jobs running.
#
# The exit trap is set last.  Setting it makes bash take every signal that
# would end the shell and has no trap yet through a handler of its own, which
# runs the exit trap; and a job, in the moment between its fork and its reset
# of the script's traps, has for each trapped signal what the script had
# before the trap.  With the exit trap set first that was bash's handler: a
# job terminated in that moment ran this script's exit trap, which ended the
# other jobs a second time and removed the jobs' directory, and the command a
# job had just started outlived the termination.  Set last, a job in that
# moment is ended by the signal, unless bash loses the signal there: of the
# terminations aimed at that moment, one in 600 to 2000 was lost.
end_jobs_with_script() {
  trap 'trap "" HUP INT TERM PIPE; exit 129' HUP
  trap 'trap "" HUP INT TERM PIPE; exit 130' INT
  trap 'trap "" HUP INT TERM PIPE; exit 143' TERM
  trap 'trap "" HUP INT TERM PIPE; exit 141' PIPE
  trap 'trap "" HUP INT TERM PIPE; stop_jobs' EXIT
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  end_jobs_with_script
  main "$@"
fi
