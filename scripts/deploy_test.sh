#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/deploy.sh
source "${SCRIPT_DIR}/deploy.sh"

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

expect_equal() {
  local actual="$1"
  local expected="$2"
  local label="$3"
  [[ "${actual}" == "${expected}" ]] || fail "${label}: expected '${expected}', got '${actual}'"
}

# scratch_directory: makes a directory of this test's own with mktemp -d and
# names it in scratch_made, resolved as readlink -f gives it.  It fails and
# names nothing unless what mktemp printed is a directory named tmp.* in
# ${TMPDIR:-/tmp} that is no link and shows nothing in it, and readlink -f
# gives that same directory back by an absolute name.  A test removes what
# this names when it ends, and with uutils coreutils readlink -f of an empty
# name is the current directory.
scratch_directory() {
  local made resolved same=1
  made="$(mktemp -d)" || return 1
  [[ "${made}" == */* ]] || return 1
  [[ "${made##*/}" == tmp.?* ]] || return 1
  [[ -d "${made}" ]] || return 1
  [[ ! -L "${made}" ]] || return 1
  [[ "${made%/*}" -ef "${TMPDIR:-/tmp}" ]] || return 1
  [[ -z "$(shopt -s nullglob dotglob && printf '%s' "${made}"/*)" ]] || return 1
  resolved="$(readlink -f -- "${made}")" || same=0
  [[ "${resolved}" == /* ]] || same=0
  [[ "${resolved}" -ef "${made}" ]] || same=0
  if [[ "${same}" -eq 0 ]]; then
    # What mktemp made is new and empty: it goes, and nothing is named.
    rmdir -- "${made}"
    return 1
  fi
  scratch_made="${resolved}"
}

# remove_scratch_directory DIRECTORY: removes what bears the name that
# scratch_directory recorded in this run, when DIRECTORY is that directory by
# whatever name and it is a directory and no link.  It never removes the
# current directory or one that holds it, and nothing where it cannot tell.
remove_scratch_directory() {
  local made="${scratch_made:-}" above
  [[ "${1:-}" -ef "${made}" ]] || return 0
  [[ -d "${made}" ]] || return 0
  [[ ! -L "${made}" ]] || return 0
  above="$(pwd -P)" || return 0
  while [[ -n "${above}" ]]; do
    [[ ! "${above}" -ef "${made}" ]] || return 0
    above="${above%/*}"
  done
  rm -rf -- "${made}"
}

expect_equal "$(classify_target ubuntu 24.04 x86_64 desktop)" "desktop-ubuntu24.04-amd64" \
  "Ubuntu 24 desktop classification"
expect_equal "$(classify_target ubuntu 26.04 x86_64 desktop)" "desktop-ubuntu26.04-amd64" \
  "Ubuntu 26 desktop classification"
expect_equal "$(classify_target ubuntu 24.04 aarch64 jetson)" "jetson-ubuntu24.04-arm64" \
  "Jetson classification"
if classify_target ubuntu 22.04 aarch64 jetson >/dev/null; then
  fail "obsolete Jetson baseline was accepted"
fi
if classify_target ubuntu 22.04 x86_64 desktop >/dev/null; then
  fail "unsupported Ubuntu 22 desktop was accepted"
fi
if classify_target ubuntu 24.04 aarch64 desktop >/dev/null; then
  fail "unsupported SBSA desktop was accepted"
fi

expect_equal "$(ubuntu_release ubuntu 24.04 'debian' noble)" 24.04 "native Ubuntu release"
expect_equal "$(ubuntu_release neon 24.04 'ubuntu debian' noble)" 24.04 "KDE neon base release"
expect_equal "$(ubuntu_release pop 22.04 'ubuntu debian' jammy)" 22.04 "Pop!_OS base release"
expect_equal "$(ubuntu_release linuxmint 22 'ubuntu debian' noble)" 24.04 \
  "derivative VERSION_ID is ignored in favor of UBUNTU_CODENAME"
if ubuntu_release debian 12 'debian' bookworm >/dev/null; then
  fail "non-Ubuntu distribution was accepted"
fi
if ubuntu_release neon 24.04 'ubuntu debian' '' >/dev/null; then
  fail "derivative without UBUNTU_CODENAME was accepted"
fi
if ubuntu_release neon 24.04 'ubuntu debian' plucky >/dev/null; then
  fail "derivative on an unpackaged Ubuntu base was accepted"
fi
expect_equal "$(classify_target ubuntu "$(ubuntu_release neon 24.04 'ubuntu debian' noble)" \
  x86_64 desktop)" "desktop-ubuntu24.04-amd64" "KDE neon desktop classification"

# install_deb.sh is copied to each node on its own, so it cannot source this
# file and has to carry a second copy of the codename table.  Pin the two
# together: extract the installer's table and require ubuntu_release() to agree
# on every entry, then require the tables to be the same size so an entry added
# to one but not the other fails here instead of on a user's machine.
installer_codenames="$(sed -n 's/^ *\([a-z]*\)) UBUNTU_RELEASE=\([0-9.]*\) ;;$/\1 \2/p' \
  "${SCRIPT_DIR}/install_deb.sh")"
[[ -n "${installer_codenames}" ]] || fail "no codename table found in install_deb.sh"
while read -r codename release; do
  expect_equal "$(ubuntu_release derivative ignored 'ubuntu debian' "${codename}")" "${release}" \
    "install_deb.sh maps ${codename} the same way deploy.sh does"
done <<< "${installer_codenames}"
expect_equal "$(sed -n "s/^ *\([a-z]*\)) printf '\([0-9.]*\)' ;;$/\1/p" "${SCRIPT_DIR}/deploy.sh" | wc -l)" \
  "$(printf '%s\n' "${installer_codenames}" | wc -l)" \
  "deploy.sh and install_deb.sh cover the same number of Ubuntu bases"

# scripts/deepstream_artifact.sh is shared with make_deb_docker.sh, so both
# entry points find a hand-downloaded artifact in the same places.
deepstream_dirs="$(TOPDIR=/src/repo HOME=/home/tester \
  HSTREAM_DEEPSTREAM_CACHE='' deepstream_artifact_search_dirs /src/repo/dist)"
expect_equal "${deepstream_dirs}" \
  "/src/DeepStream/artifacts
/src/repo/dist
/home/tester/Downloads
/home/tester" "default DeepStream search path"
expect_equal "$(TOPDIR=/repo HOME=/home/tester \
  HSTREAM_DEEPSTREAM_CACHE=/srv/debs deepstream_artifact_search_dirs /repo/dist | head -n 1)" /srv/debs \
  "HSTREAM_DEEPSTREAM_CACHE is searched first"
expect_equal "$(TOPDIR=/src/repo HOME='' HSTREAM_DEEPSTREAM_CACHE='' \
  deepstream_artifact_search_dirs /src/repo/dist)" \
  "/src/DeepStream/artifacts
/src/repo/dist" "search path without HOME"

# The newest supported artifact wins, so an old download left in ~/Downloads
# does not shadow a fresh one in the sibling checkout.  A candidate is judged
# on its control file, not its filename.
if ! command -v dpkg-deb >/dev/null; then
  echo "deploy_test: SKIPPING DeepStream resolver checks (dpkg-deb unavailable)" >&2
else
  fixture_root="$(mktemp -d)"
  trap 'rm -rf "${fixture_root}"' EXIT
  # A fixture carries /opt/nvidia/deepstream unless asked not to: that tree is
  # what separates a DeepStream release from a metapackage wearing its name.
  make_deepstream_fixture() {
    local path="$1" package="$2" version="$3" architecture="$4" content="${5:-runtime}"
    # The release the package was built for, stamped the way DeepStream's
    # build/package.sh stamps it.  Empty leaves the package untagged, which is
    # everything NVIDIA publishes.
    local distribution="${6:-}"
    local root="${fixture_root}/build/$(basename "${path}")"
    mkdir -p "${root}/DEBIAN" "$(dirname "${path}")"
    if [[ "${content}" == runtime ]]; then
      mkdir -p "${root}/opt/nvidia/deepstream/deepstream/lib"
      printf 'fixture\n' >"${root}/opt/nvidia/deepstream/deepstream/lib/libnvds.so"
    else
      mkdir -p "${root}/usr/share/doc/${package}"
      printf 'fixture\n' >"${root}/usr/share/doc/${package}/README"
    fi
    cat >"${root}/DEBIAN/control" <<CONTROL
Package: ${package}
Version: ${version}
Architecture: ${architecture}
Maintainer: test <test@example.invalid>
Description: deploy_test fixture
CONTROL
    if [[ -n "${distribution}" ]]; then
      printf 'X-Built-For-Distribution: %s\n' "${distribution}" >>"${root}/DEBIAN/control"
    fi
    dpkg-deb --build --root-owner-group "${root}" "${path}" >/dev/null
  }

  fixture_home="${fixture_root}/home"
  fixture_topdir="${fixture_root}/tree/repo"
  fixture_sibling="${fixture_root}/tree/DeepStream/artifacts"
  mkdir -p "${fixture_topdir}"
  make_deepstream_fixture "${fixture_home}/Downloads/deepstream-9.1_9.1.0-1_amd64.deb" \
    deepstream-9.1 9.1.0-1 amd64
  make_deepstream_fixture "${fixture_sibling}/deepstream-9.1_9.1.1-1_amd64.deb" \
    deepstream-9.1 9.1.1-1 amd64
  make_deepstream_fixture "${fixture_home}/deepstream-9.1_9.1.9-1_amd64.deb" \
    deepstream-9.1 9.1.9-1 arm64
  make_deepstream_fixture "${fixture_home}/deepstream-9.1_9.2.0-1_amd64.deb" \
    deepstream-9.1 9.2.0-1 amd64

  # Not $(...): the resolver reports through a global, which a subshell loses.
  TOPDIR="${fixture_topdir}" HOME="${fixture_home}" HSTREAM_DEEPSTREAM_CACHE='' \
    deepstream_artifact_resolve test '' hint '' "${fixture_topdir}/dist" \
    >"${fixture_root}/resolve.log" || fail "resolver rejected a usable artifact"
  resolve_output="$(cat "${fixture_root}/resolve.log")"
  expect_equal "${DEEPSTREAM_ARTIFACT}" "${fixture_sibling}/deepstream-9.1_9.1.1-1_amd64.deb" \
    "newest supported amd64 artifact wins"
  expect_equal "${DEEPSTREAM_ARTIFACT_PACKAGE}" deepstream-9.1 "resolver reports the release it picked"
  expect_equal "${DEEPSTREAM_ARTIFACT_VERSION}" 9.1.1-1 "resolver reports the version it picked"
  expect_equal "${resolve_output}" "[test] Using deepstream-9.1 9.1.1-1 from ${DEEPSTREAM_ARTIFACT}" \
    "resolver reports what it picked"

  if TOPDIR="${fixture_root}/bare/repo" HOME="${fixture_root}/bare/home" \
    HSTREAM_DEEPSTREAM_CACHE='' deepstream_artifact_resolve test '' hint '' \
    "${fixture_root}/bare/repo/dist" >/dev/null 2>&1; then
    fail "resolver accepted a tree with no usable artifact"
  fi
  # deepstream-9.1 carrying 9.2.0-1 cannot satisfy the dependency a package
  # built against deepstream-9.1 declares, so it is not a usable artifact.
  if TOPDIR="${fixture_topdir}" deepstream_artifact_resolve test \
    "${fixture_home}/deepstream-9.1_9.2.0-1_amd64.deb" hint '' >/dev/null 2>&1; then
    fail "resolver accepted a version outside the release its name claims"
  fi

  # A newer release outranks a newer version of an older one, and the release
  # is read from the package name rather than the file name.
  make_deepstream_fixture "${fixture_home}/Downloads/deepstream-9.2_9.2.0-1_amd64.deb" \
    deepstream-9.2 9.2.0-1 amd64
  TOPDIR="${fixture_topdir}" HOME="${fixture_home}" HSTREAM_DEEPSTREAM_CACHE='' \
    deepstream_artifact_resolve test '' hint '' "${fixture_topdir}/dist" >/dev/null \
    || fail "resolver rejected a newer DeepStream release"
  expect_equal "${DEEPSTREAM_ARTIFACT_PACKAGE}" deepstream-9.2 "a newer release outranks an older one"

  # A compatibility metapackage declares the release and ships none of it.
  # The newest usable artifact wins, which is not the newest artifact.
  make_deepstream_fixture "${fixture_home}/Downloads/deepstream-9.3_9.3.0-1_amd64.deb" \
    deepstream-9.3 9.3.0-1 amd64 metapackage
  TOPDIR="${fixture_topdir}" HOME="${fixture_home}" HSTREAM_DEEPSTREAM_CACHE='' \
    deepstream_artifact_resolve test '' hint '' "${fixture_topdir}/dist" \
    >/dev/null 2>"${fixture_root}/resolve-passed-over.log" \
    || fail "resolver gave up instead of passing over a metapackage"
  expect_equal "${DEEPSTREAM_ARTIFACT_PACKAGE}" deepstream-9.2 \
    "a release that ships no DeepStream is passed over for one that does"
  grep -qF 'deepstream-9.3 9.3.0-1' "${fixture_root}/resolve-passed-over.log" \
    || fail "the passed-over metapackage was not named"
  if TOPDIR="${fixture_topdir}" deepstream_artifact_resolve test \
    "${fixture_home}/Downloads/deepstream-9.3_9.3.0-1_amd64.deb" hint '' >/dev/null 2>&1; then
    fail "resolver accepted a metapackage named explicitly"
  fi

  # A package naming the release it was built for is preferred for a target on
  # that release and refused for one on another.  The tag lives in the control
  # file and the filename, never in Version, so none of this changes how dpkg
  # compares the two builds.
  native_deb="${fixture_home}/Downloads/deepstream-9.2_9.2.0-1_ubuntu26.04_amd64.deb"
  make_deepstream_fixture "${native_deb}" deepstream-9.2 9.2.0-1 amd64 runtime ubuntu26.04
  TOPDIR="${fixture_topdir}" HOME="${fixture_home}" HSTREAM_DEEPSTREAM_CACHE='' \
    deepstream_artifact_resolve test '' hint ubuntu26.04 "${fixture_topdir}/dist" \
    >"${fixture_root}/resolve-native.log" || fail "resolver rejected a package built for the target"
  expect_equal "${DEEPSTREAM_ARTIFACT}" "${native_deb}" \
    "a package built for the target release wins over an untagged one"
  expect_equal "${DEEPSTREAM_ARTIFACT_DISTRIBUTION}" ubuntu26.04 \
    "resolver reports the release the artifact was built for"
  grep -qF '(built for ubuntu26.04)' "${fixture_root}/resolve-native.log" \
    || fail "the chosen release was not named"

  # The same tree resolved for the other release falls back to the untagged
  # package, which is the behaviour that predates the tag.
  TOPDIR="${fixture_topdir}" HOME="${fixture_home}" HSTREAM_DEEPSTREAM_CACHE='' \
    deepstream_artifact_resolve test '' hint ubuntu24.04 "${fixture_topdir}/dist" \
    >/dev/null 2>"${fixture_root}/resolve-foreign.log" \
    || fail "resolver gave up instead of falling back to an untagged package"
  expect_equal "${DEEPSTREAM_ARTIFACT}" \
    "${fixture_home}/Downloads/deepstream-9.2_9.2.0-1_amd64.deb" \
    "a package built for another release is passed over"
  expect_equal "${DEEPSTREAM_ARTIFACT_DISTRIBUTION}" "" \
    "an untagged artifact reports no release"
  grep -qF 'built for ubuntu26.04' "${fixture_root}/resolve-foreign.log" \
    || fail "the passed-over package was not named"

  # Naming it explicitly does not override the mismatch: that package cannot
  # install on the target, and saying so is more use than building against it.
  if TOPDIR="${fixture_topdir}" deepstream_artifact_resolve test "${native_deb}" hint \
    ubuntu24.04 >/dev/null 2>"${fixture_root}/resolve-explicit.log"; then
    fail "resolver accepted a package built for another release"
  fi
  grep -qF 'built for another release' "${fixture_root}/resolve-explicit.log" \
    || fail "the mismatch was not explained"
  # Still usable where it belongs, and where the caller names no release.
  TOPDIR="${fixture_topdir}" deepstream_artifact_resolve test "${native_deb}" hint ubuntu26.04 \
    >/dev/null || fail "resolver refused a package built for the target named explicitly"
  TOPDIR="${fixture_topdir}" deepstream_artifact_resolve test "${native_deb}" hint '' \
    >/dev/null || fail "resolver refused a tagged package when no release was named"

  # The control field is authoritative; the filename answers only for a
  # package that carries no field.
  expect_equal "$(deepstream_artifact_distribution "${native_deb}")" ubuntu26.04 \
    "the distribution is read from the control field"
  renamed_deb="${fixture_root}/renamed_amd64.deb"
  cp "${native_deb}" "${renamed_deb}"
  expect_equal "$(deepstream_artifact_distribution "${renamed_deb}")" ubuntu26.04 \
    "the control field survives a rename"
  untagged_field_deb="${fixture_home}/Downloads/deepstream-9.2_9.2.2-1_ubuntu26.04_amd64.deb"
  make_deepstream_fixture "${untagged_field_deb}" deepstream-9.2 9.2.2-1 amd64
  expect_equal "$(deepstream_artifact_distribution "${untagged_field_deb}")" ubuntu26.04 \
    "the filename answers for a package with no field"
  expect_equal "$(deepstream_artifact_distribution \
    "${fixture_home}/Downloads/deepstream-9.2_9.2.0-1_amd64.deb")" "" \
    "an untagged package names no release"

  # The resolver globs, but nullglob belongs to whoever sourced the library.
  for nullglob_state in u s; do
    shopt -"${nullglob_state}" nullglob
    TOPDIR="${fixture_topdir}" HOME="${fixture_home}" HSTREAM_DEEPSTREAM_CACHE='' \
      deepstream_artifact_resolve test '' hint '' "${fixture_topdir}/dist" >/dev/null
    if shopt -q nullglob && [[ "${nullglob_state}" == u ]]; then
      fail "resolver left nullglob set"
    fi
    if ! shopt -q nullglob && [[ "${nullglob_state}" == s ]]; then
      fail "resolver cleared the caller's nullglob"
    fi
  done
  shopt -u nullglob

  rm -rf "${fixture_root}"
  trap - EXIT
fi

parse_nodes " monster,stubby,user@mini "
expect_equal "${#NODES_LIST[@]}" 3 "node count"
expect_equal "${NODES_LIST[0]}" monster "first node"
expect_equal "${NODES_LIST[2]}" user@mini "last node"
if parse_nodes "monster,,mini" >/dev/null 2>&1; then
  fail "empty node was accepted"
fi
if parse_nodes "monster," >/dev/null 2>&1; then
  fail "trailing empty node was accepted"
fi
if parse_nodes "monster,monster" >/dev/null 2>&1; then
  fail "duplicate node was accepted"
fi
if parse_nodes "-bad" >/dev/null 2>&1; then
  fail "option-like node was accepted"
fi

OPERATION=undeploy
if parse_nodes "" >/dev/null 2>&1; then
  fail "undeploy accepted a missing NODES value"
fi
OPERATION=deploy

expect_equal "$(normalize_package_version v1.2.3)" 1.2.3 "version prefix removal"
expect_equal "$(normalize_package_version feature/test)" 0.0+git.feature.test "version normalization"
expect_equal "$(deployment_action '' 1.2.3)" installed "new install action"
expect_equal "$(deployment_action 1.2.3 1.2.3)" reinstalled "same version action"
expect_equal "$(deployment_action 1.2.2 1.2.3)" updated "upgrade action"
expect_equal "$(deployment_action 1.2.4 1.2.3)" downgraded "downgrade action"
expect_equal "$(deployment_action 1.2.4 1.2.3 hmstream)" "replaced legacy hmstream" \
  "legacy replacement action"

# Exercise the deployment boundary with real Debian metadata, without building
# on or installing anything to a remote node.
if command -v dpkg-deb >/dev/null; then
  fixture_root="$(mktemp -d)"
  trap 'rm -rf "${fixture_root}"' EXIT
  fixture_topdir="${fixture_root}/repo"
  mkdir -p "${fixture_topdir}/scripts"
  cat > "${fixture_topdir}/scripts/make_deb_jetson.sh" <<'BUILDER'
#!/usr/bin/env bash
set -euo pipefail
for argument in "$@"; do
  case "${argument}" in
    --host=*) [[ "${argument#*=}" == stubby ]] ;;
    --output-dir=*) output="${argument#*=}" ;;
    --version=*) version="${argument#*=}" ;;
    *) exit 1 ;;
  esac
done
mkdir -p "${output}/fixture/DEBIAN"
printf '%s\n' "${JETSON_QT}" > "${output}/requested-qt"
cat > "${output}/fixture/DEBIAN/control" <<CONTROL
Package: hstream
Version: ${version}
Architecture: arm64
Maintainer: test <test@example.invalid>
Description: Jetson deployment fixture
X-HStream-Target-Ubuntu: 24.04
X-HStream-Target-Platform: jetson
X-HStream-Qt: ${TEST_PACKAGE_QT:-${JETSON_QT}}
CONTROL
dpkg-deb --build --root-owner-group "${output}/fixture" "${output}/hstream_${version}_arm64.deb" >/dev/null
BUILDER
  chmod +x "${fixture_topdir}/scripts/make_deb_jetson.sh"
  PACKAGE_VERSION_NORMALIZED=1.2.3
  TARGET_BUILD_HOST[jetson-ubuntu24.04-arm64]=stubby
  for mode in 0 1; do
    TOPDIR="${fixture_topdir}" DEPLOY_OUTPUT_DIR="${fixture_root}/dist" JETSON_QT="${mode}" \
      build_target jetson-ubuntu24.04-arm64 >/dev/null || fail "Jetson Qt=${mode} package rejected"
    expect_equal "$(cat "${fixture_root}/dist/jetson/requested-qt")" "${mode}" \
      "deployment forwards Qt=${mode} to the Jetson builder"
    if TOPDIR="${fixture_topdir}" DEPLOY_OUTPUT_DIR="${fixture_root}/dist" JETSON_QT="${mode}" \
      TEST_PACKAGE_QT="$((1 - mode))" build_target jetson-ubuntu24.04-arm64 >/dev/null 2>&1; then
      fail "deployment accepted the wrong Qt package variant for Qt=${mode}"
    fi
  done
  if TOPDIR="${fixture_topdir}" DEPLOY_OUTPUT_DIR="${fixture_root}/dist" JETSON_QT=1 \
    TEST_PACKAGE_QT=unknown build_target jetson-ubuntu24.04-arm64 >/dev/null 2>&1; then
    fail "deployment accepted an unknown Qt package variant"
  fi
  rm -rf "${fixture_root}"
  trap - EXIT
fi

# A light deployment installs no DeepStream anywhere, so each node's own copy
# has to satisfy the dependency its package will declare.  A desktop node is
# judged against the release the resolved artifact carries; a Jetson builds
# against its own SDK, so any supported release satisfies it.
expect_equal "$(deepstream_requirement_problem 'deepstream-9.1/9.1.0-1' deepstream-9.1)" "" \
  "the oldest version of the required release satisfies a light deployment"
expect_equal "$(deepstream_requirement_problem 'deepstream-8.0/8.0.0-1 deepstream-9.1/9.1.1-1' deepstream-9.1)" "" \
  "the required release alongside an older one satisfies a light deployment"
expect_equal "$(deepstream_requirement_problem '' deepstream-9.1)" \
  "deepstream-9.1 (>= 9.1.0-1, << 9.2~) is not installed" \
  "a node without DeepStream is reported"
expect_equal "$(deepstream_requirement_problem 'deepstream-9.2/9.2.0-1' deepstream-9.1)" \
  "deepstream-9.1 (>= 9.1.0-1, << 9.2~) is not installed (found deepstream-9.2 9.2.0-1)" \
  "a node carrying a different release names what it has"
expect_equal "$(deepstream_requirement_problem 'deepstream-9.1/9.0.9-1' deepstream-9.1)" \
  "deepstream-9.1 (>= 9.1.0-1, << 9.2~) is not installed (found deepstream-9.1 9.0.9-1)" \
  "a version below the required release does not satisfy a light deployment"

# Building against a newer release moves the requirement with it: the same
# node that satisfied 9.1 does not satisfy a package built against 9.2.
expect_equal "$(deepstream_requirement_problem 'deepstream-9.2/9.2.0-1' deepstream-9.2)" "" \
  "a node running the newer release satisfies a package built against it"
expect_equal "$(deepstream_requirement_problem 'deepstream-9.1/9.1.1-1' deepstream-9.2)" \
  "deepstream-9.2 (>= 9.2.0-1, << 9.3~) is not installed (found deepstream-9.1 9.1.1-1)" \
  "a package built against the newer release is not satisfied by the older one"

# A Jetson package is built on the node against whatever it has, so the check
# asks only that it has something supported.
expect_equal "$(deepstream_requirement_problem 'deepstream-9.2/9.2.0-1' '')" "" \
  "any supported release satisfies a node that builds its own package"
expect_equal "$(deepstream_requirement_problem 'deepstream-8.0/8.0.0-1' '')" \
  "no DeepStream >= ${DEEPSTREAM_MIN_VERSION} is installed (found deepstream-8.0 8.0.0-1)" \
  "a release older than the floor satisfies nothing"
expect_equal "$(deepstream_requirement_problem 'deepstream-sample-data/9.1.0' '')" \
  "no DeepStream >= ${DEEPSTREAM_MIN_VERSION} is installed (found deepstream-sample-data 9.1.0)" \
  "a deepstream package that is not a release does not count as one"

# make_deb.sh writes the Depends from the release it built against, and
# install_deb.sh reads the requirement back out of it.  Neither carries a
# release of its own any more, so run the writer's output through the reader
# instead of pinning two copies of a constant.  The reader is loaded in a
# subshell: it is a production installer, and sourcing it here would put its
# variables in this one.
read_requirement_back() {
  HSTREAM_INSTALLER_SOURCE_ONLY=1 bash -c '
    # shellcheck disable=SC1090
    source "$1"
    read_deepstream_requirement "$2" || exit 1
    printf "%s %s %s" "${DEEPSTREAM_PACKAGE}" "${DEEPSTREAM_MIN_VERSION}" "${DEEPSTREAM_MAX_VERSION}"
  ' _ "${SCRIPT_DIR}/install_deb.sh" "$1"
}

for pinned_release in deepstream-9.1 deepstream-9.2 deepstream-10.3; do
  read -r pinned_name pinned_min pinned_max < <(deepstream_dependency_bounds "${pinned_release}")
  written="${pinned_name} (>= ${pinned_min}), ${pinned_name} (<< ${pinned_max})"
  expect_equal "$(read_requirement_back "libc6 (>= 2.38), ${written}, hugin-tools")" \
    "${pinned_name} ${pinned_min} ${pinned_max}" \
    "install_deb.sh reads back the dependency make_deb.sh writes for ${pinned_release}"
done

# The reader has to refuse what it cannot act on rather than guess.
for refusable in \
  "libc6 (>= 2.38)" \
  "deepstream-9.1 (>= 9.1.0-1)" \
  "deepstream-9.1 (>= 9.1.0-1), deepstream-9.2 (<< 9.3~)" \
  "deepstream-sample-data (>= 9.1.0), deepstream-sample-data (<< 9.2)"; do
  if read_requirement_back "${refusable}" >/dev/null 2>&1; then
    fail "install_deb.sh accepted a DeepStream dependency it cannot act on: ${refusable}"
  fi
done
# A package whose name merely contains one must not be read as the real
# relation, and the real one beside it must still be found.
expect_equal "$(read_requirement_back "libdeepstream-9.1 (>= 1), deepstream-9.2 (>= 9.2.0-1), deepstream-9.2 (<< 9.3~)")" \
  "deepstream-9.2 9.2.0-1 9.3~" "a lookalike package name is not read as the DeepStream dependency"

# The bounds this repository shipped when 9.1 was the only release it knew.
# Deriving them has to keep producing them, or every already-installed node
# stops matching a package rebuilt from this tree.
expect_equal "$(deepstream_dependency_bounds deepstream-9.1)" "deepstream-9.1 9.1.0-1 9.2~" \
  "the derived 9.1 dependency is the one this repository has always shipped"

# Detection against a stubbed node: the response carries the node's DeepStream
# inventory, which the light-deployment verdict reads afterwards.
detect_with() {
  # Not "platform": detect_node declares a local of that name, and the stub
  # runs inside it, so the response would read back detect_node's own empty
  # variable instead of what this call asked for.
  local node="$1"
  local stub_platform="$2"
  local stub_deepstream="$3"
  ssh() {
    printf '__HSTREAM_DEPLOY__|ubuntu|24.04|debian|noble|%s|%s|hstream|1.2.2|%s\n' \
      "$([[ "${stub_platform}" == jetson ]] && printf aarch64 || printf x86_64)" \
      "${stub_platform}" "${stub_deepstream}"
  }
  detect_node "${node}" >/dev/null 2>&1
  local status=$?
  unset -f ssh
  return "${status}"
}

reset_node_state() {
  NODES_LIST=()
  NODE_RESULT=()
  NODE_DETAIL=()
  NODE_TARGET=()
  NODE_DEEPSTREAM=()
  SEEN_TARGETS=()
  TARGET_KEYS=()
  TARGET_BUILD_HOST=()
}

# Detection records the inventory and classifies the node; it no longer
# decides anything about DeepStream, because the release a desktop package
# will ask for is only known once the artifact has been resolved.
reset_node_state
NODES_LIST=(ripper)
detect_with ripper desktop deepstream-9.2/9.2.0-1 || fail "detection rejected a reachable node"
expect_equal "${NODE_DEEPSTREAM[ripper]}" "deepstream-9.2/9.2.0-1" "detection records the node inventory"
expect_equal "${NODE_TARGET[ripper]}" desktop-ubuntu24.04-amd64 "detection classifies the node"
expect_equal "${#TARGET_KEYS[@]}" 1 "detection schedules the node's target"

# A desktop node is judged against the release the desktop artifact carries.
if judge_node_deepstream ripper deepstream-9.1 >/dev/null 2>&1; then
  fail "a light deployment accepted a desktop without the release its package needs"
fi
expect_equal "${NODE_DETAIL[ripper]}" \
  "deepstream-9.1 (>= 9.1.0-1, << 9.2~) is not installed (found deepstream-9.2 9.2.0-1)" \
  "the rejected node reports what its DeepStream is"
rebuild_target_set
expect_equal "${#TARGET_KEYS[@]}" 0 "a rejected node does not schedule a package build"

# The same node satisfies a package built against the release it does have.
reset_node_state
NODES_LIST=(ripper)
detect_with ripper desktop deepstream-9.2/9.2.0-1 || fail "detection rejected a reachable node"
judge_node_deepstream ripper deepstream-9.2 \
  || fail "a light deployment rejected a desktop running the release its package needs"
rebuild_target_set
expect_equal "${#TARGET_KEYS[@]}" 1 "an accepted node keeps its target"
expect_equal "${TARGET_BUILD_HOST[desktop-ubuntu24.04-amd64]}" ripper "an accepted node can build its target"

# A Jetson never receives an artifact and builds against its own SDK, so it is
# judged against the floor rather than a named release -- but it is judged,
# because its plain apt-get install would otherwise pull a missing DeepStream
# from the node's own repositories.
reset_node_state
NODES_LIST=(stubby)
detect_with stubby jetson '' || fail "detection rejected a reachable Jetson"
if judge_node_deepstream stubby "" >/dev/null 2>&1; then
  fail "a light deployment accepted a Jetson whose apt would install DeepStream"
fi
rebuild_target_set
expect_equal "${#TARGET_KEYS[@]}" 0 "a rejected Jetson does not become a build host"

reset_node_state
NODES_LIST=(stubby)
detect_with stubby jetson deepstream-9.2/9.2.0-1 || fail "detection rejected a reachable Jetson"
judge_node_deepstream stubby "" \
  || fail "a light deployment rejected a Jetson carrying a supported release"

# Only the first node of a target builds it, and a rejected first node hands
# that job to a surviving one rather than taking the target down with it.
reset_node_state
NODES_LIST=(ripper monster)
detect_with ripper desktop deepstream-9.1/9.1.1-1 || fail "detection rejected a reachable node"
detect_with monster desktop deepstream-9.2/9.2.0-1 || fail "detection rejected a reachable node"
expect_equal "${TARGET_BUILD_HOST[desktop-ubuntu24.04-amd64]}" ripper "the first node builds its target"
judge_node_deepstream ripper deepstream-9.2 >/dev/null 2>&1 \
  && fail "a light deployment accepted a desktop without the release its package needs"
judge_node_deepstream monster deepstream-9.2 || fail "the surviving node was rejected"
rebuild_target_set
expect_equal "${TARGET_BUILD_HOST[desktop-ubuntu24.04-amd64]}" monster \
  "a rejected build host is replaced by a node still in play"

reset_node_state
NODES_LIST=(stubby)
DEPLOY_DEEPSTREAM=1
detect_with stubby jetson '' \
  || fail "an ordinary deployment stopped deploying to a Jetson without DeepStream"
detect_with ripper desktop deepstream-9.2/9.2.0-1 \
  || fail "an ordinary deployment stopped installing DeepStream over another release"
reset_node_state

if JETSON_QT=invalid require_local_commands >/dev/null 2>&1; then
  fail "deployment accepted an invalid JETSON_QT option"
fi
if DEPLOY_DEEPSTREAM=invalid require_local_commands >/dev/null 2>&1; then
  fail "deployment accepted an invalid DEPLOY_DEEPSTREAM option"
fi
if output="$(DEPLOY_DEEPSTREAM=2 NODES=stubby bash "${SCRIPT_DIR}/deploy.sh" 2>&1)"; then
  fail "deploy.sh accepted an invalid DEPLOY_DEEPSTREAM option"
fi
expect_equal "${output}" 'ERROR: DEPLOY_DEEPSTREAM must be 0 or 1.' \
  "deploy.sh rejects an invalid DeepStream option before repository, SSH or package operations"

# What a desktop node actually receives.  Record the upload and the remote
# command instead of reading the branch that builds them: the DeepStream
# artifact not being uploaded is the whole point of a light deployment.
desktop_argv_dir="$(mktemp -d)"
trap 'rm -rf "${desktop_argv_dir}"' EXIT
mkdir -p "${desktop_argv_dir}/bin"
cat >"${desktop_argv_dir}/bin/sudo" <<SUDO_STUB
#!/usr/bin/env bash
args=("\$@")
if [[ "\${args[0]:-}" == -n ]]; then args=("\${args[@]:1}"); fi
if [[ "\${args[0]:-}" == apt-get ]]; then exec "\${args[@]}"; fi
printf '%s\n' "\$@" >"${desktop_argv_dir}/installer"
SUDO_STUB
# Answers a simulation with the plan the case under test wants APT to return,
# and records the installations it would really have performed.
cat >"${desktop_argv_dir}/bin/apt-get" <<APT_STUB
#!/usr/bin/env bash
for argument in "\$@"; do
  if [[ "\${argument}" == --simulate ]]; then
    printf '%s\n' "\${HSTREAM_TEST_APT_PLAN:-}"
    exit "\${HSTREAM_TEST_APT_SIMULATE_STATUS:-0}"
  fi
done
printf '%s\n' "\$*" >>"${desktop_argv_dir}/apt-ran"
APT_STUB
printf '#!/usr/bin/env bash\nexit 0\n' >"${desktop_argv_dir}/bin/chmod"
printf '#!/usr/bin/env bash\nprintf node\\n\n' >"${desktop_argv_dir}/bin/hostname"
chmod +x "${desktop_argv_dir}/bin/sudo" "${desktop_argv_dir}/bin/apt-get" \
  "${desktop_argv_dir}/bin/chmod" "${desktop_argv_dir}/bin/hostname"

record_desktop_deployment() {
  (
    create_remote_directory() { printf '/tmp/hstream-deploy.testdir'; }
    cleanup_remote_directory() { :; }
    scp() { printf '%s\n' "$@" >"${desktop_argv_dir}/scp"; }
    # ssh does not deliver an argument vector: it joins its arguments into one
    # string that the remote shell parses again.  Reproduce that instead of
    # recording the local list, so the test sees what the installer is really
    # handed -- an empty argument disappearing is invisible otherwise.
    ssh() {
      printf '%s\n' "$@" >"${desktop_argv_dir}/ssh"
      while [[ "$1" == -o ]]; do shift 2; done
      shift
      PATH="${desktop_argv_dir}/bin:${PATH}" bash -c "$*"
    }
    DEPLOY_DEEPSTREAM="$1" \
      deploy_desktop monster /dist/hstream_1.2.3_amd64.deb /repo/scripts/install_deb.sh \
      /artifacts/deepstream-9.1_9.1.1-1_amd64.deb >/dev/null
  ) || fail "deploy_desktop failed with DEPLOY_DEEPSTREAM=$1"
}

expect_installer_argv() {
  local label="$1"
  shift
  local expected
  expected="$(printf '%s\n' "$@")"
  expect_equal "$(cat "${desktop_argv_dir}/installer")" "${expected}" "${label}"
}

record_desktop_deployment 0
if grep -q deepstream "${desktop_argv_dir}/scp"; then
  fail "a light deployment uploaded a DeepStream artifact"
fi
expect_equal "$(grep -c '^/' "${desktop_argv_dir}/scp")" 2 \
  "a light deployment uploads only the package and the installer"
expect_installer_argv "a light deployment runs the installer with --no-deepstream" \
  -n /tmp/hstream-deploy.testdir/install_deb.sh \
  --force-hstream \
  --no-deepstream \
  --hstream-deb=/tmp/hstream-deploy.testdir/hstream_1.2.3_amd64.deb

record_desktop_deployment 1
if ! grep -qx /artifacts/deepstream-9.1_9.1.1-1_amd64.deb "${desktop_argv_dir}/scp"; then
  fail "an ordinary deployment stopped uploading the DeepStream artifact"
fi
expect_installer_argv "an ordinary deployment installs the uploaded DeepStream artifact" \
  -n /tmp/hstream-deploy.testdir/install_deb.sh \
  --force-hstream \
  --deepstream-deb=/tmp/hstream-deploy.testdir/deepstream-9.1_9.1.1-1_amd64.deb \
  --hstream-deb=/tmp/hstream-deploy.testdir/hstream_1.2.3_amd64.deb

# A Jetson receives no DeepStream artifact and runs apt-get directly, so the
# promise has to be enforced against the plan apt-get is about to carry out.
# The node passed its inventory check before the build; this is the window
# between that check and the installation.
run_jetson_deployment() {
  # Named, not positional: the stub runs inside deploy_jetson, where $1 and $2
  # are its arguments rather than this function's.
  local stub_mode="$1"
  local stub_apt_plan="$2"
  local stub_apt_status="${3:-0}"
  rm -f "${desktop_argv_dir}/apt-ran"
  (
    create_remote_directory() { printf '/tmp/hstream-deploy.testdir'; }
    cleanup_remote_directory() { :; }
    scp() { :; }
    ssh() {
      while [[ "$1" == -o ]]; do shift 2; done
      shift
      HSTREAM_TEST_APT_PLAN="${stub_apt_plan}" \
        HSTREAM_TEST_APT_SIMULATE_STATUS="${stub_apt_status}" \
        PATH="${desktop_argv_dir}/bin:${PATH}" \
        bash -c "$*"
    }
    DEPLOY_DEEPSTREAM="${stub_mode}" deploy_jetson stubby /dist/hstream_1.2.3_arm64.deb
  ) >"${desktop_argv_dir}/jetson" 2>&1
}

jetson_clean_plan='Inst hstream (1.2.3 local [arm64])
Conf hstream (1.2.3 local [arm64])'
jetson_deepstream_plan='Inst deepstream-9.1 [9.1.0-1] (9.1.1-1 NVIDIA:noble [arm64])
Inst hstream (1.2.3 local [arm64])'

if run_jetson_deployment 0 "${jetson_deepstream_plan}"; then
  fail "a light Jetson deployment installed over a plan that changes DeepStream"
fi
if [[ -f "${desktop_argv_dir}/apt-ran" ]]; then
  fail "a light Jetson deployment ran apt after refusing the plan"
fi
if ! grep -q 'Inst deepstream-9.1' "${desktop_argv_dir}/jetson"; then
  fail "the refused Jetson deployment did not report the DeepStream change it found"
fi

run_jetson_deployment 0 "${jetson_clean_plan}" \
  || fail "a light Jetson deployment refused a plan that leaves DeepStream alone"
if ! grep -q 'hstream_1.2.3_arm64.deb' "${desktop_argv_dir}/apt-ran"; then
  fail "a light Jetson deployment did not install the package"
fi

run_jetson_deployment 1 "${jetson_deepstream_plan}" \
  || fail "an ordinary Jetson deployment started refusing DeepStream changes"
if ! grep -q 'hstream_1.2.3_arm64.deb' "${desktop_argv_dir}/apt-ran"; then
  fail "an ordinary Jetson deployment did not install the package"
fi

# An unreadable plan is not an empty plan.  The remote script reads the
# simulation through a pipe, so without pipefail apt's failure would be hidden
# by the exit status of the filter and the installation would go ahead anyway.
if run_jetson_deployment 0 "${jetson_clean_plan}" 100; then
  fail "a light Jetson deployment installed after apt could not produce a plan"
fi
if [[ -f "${desktop_argv_dir}/apt-ran" ]]; then
  fail "a light Jetson deployment ran apt after its simulation failed"
fi
rm -rf "${desktop_argv_dir}"
trap - EXIT

# Four scripts read APT's plan for DeepStream changes, and two of them run on
# a remote node from a quoted here-document, so they cannot share one
# definition.  Require the filter to be the same text in all four instead.
# Requiring one occurrence per file is part of the pin, not tidiness: the
# extraction below takes the longest match on a line, so a second copy left in
# a comment could stand in for a filter that had actually been changed.
plan_filter_text() {
  local occurrences
  occurrences="$(grep -o 'print \$1 " " \$2 }' "$1" | wc -l)"
  if [[ "${occurrences}" -ne 1 ]]; then
    fail "$(basename "$1") has ${occurrences} DeepStream plan filters; one is pinned, so one is allowed"
  fi
  sed -n 's/.*awk .\(($1 == "Inst".*print \$1 " " \$2 }\).*/\1/p' "$1"
}
installer_plan_filter="$(plan_filter_text "${SCRIPT_DIR}/install_deb.sh")"
[[ -n "${installer_plan_filter}" ]] || fail "no DeepStream plan filter found in install_deb.sh"
for peer in deploy.sh make_deb_jetson.sh make_deb.sh; do
  expect_equal "$(plan_filter_text "${SCRIPT_DIR}/${peer}")" "${installer_plan_filter}" \
    "${peer} reads an APT plan for DeepStream changes the same way install_deb.sh does"
done

# A Jetson package builds on the node, and make_deb.sh installs the packaging
# tools that host is missing, so the choice has to reach it as well.
if ! grep -q 'DEPLOY_DEEPSTREAM="${deploy_deepstream}"' "${SCRIPT_DIR}/make_deb_jetson.sh"; then
  fail "make_deb_jetson.sh does not pass the DeepStream choice to make_deb.sh"
fi
if ! grep -q 'DEPLOY_DEEPSTREAM="${DEPLOY_DEEPSTREAM:-1}"' "${SCRIPT_DIR}/make_deb.sh"; then
  fail "make_deb.sh does not accept the DeepStream choice make_deb_jetson.sh passes it"
fi
# The helper installs "${package}", so a literal package name on one of these
# lines is a tool being installed somewhere else.
unguarded_tool_installs="$(grep -nE '^[[:space:]]*sudo apt-get install -y [a-z]' "${SCRIPT_DIR}/make_deb.sh" || true)"
if [[ -n "${unguarded_tool_installs}" ]]; then
  fail "make_deb.sh installs a packaging tool outside the guarded helper: ${unguarded_tool_installs}"
fi
if output="$(DEPLOY_DEEPSTREAM=2 bash "${SCRIPT_DIR}/make_deb.sh" --version 1.2.3 2>&1)"; then
  fail "make_deb.sh accepted an invalid DEPLOY_DEEPSTREAM option"
fi
expect_equal "${output}" 'ERROR: DEPLOY_DEEPSTREAM must be 0 or 1.' \
  "make_deb.sh rejects an invalid DeepStream option before packaging"

# The Jetson build installs its own missing dependencies on the node, so the
# light-deployment choice has to reach the builder, not only the installation
# after it.
if ! grep -q 'DEPLOY_DEEPSTREAM="${DEPLOY_DEEPSTREAM}"' "${SCRIPT_DIR}/deploy.sh"; then
  fail "deploy.sh does not pass the DeepStream choice to the Jetson package builder"
fi
if ! grep -q 'DEPLOY_DEEPSTREAM="${DEPLOY_DEEPSTREAM:-1}"' "${SCRIPT_DIR}/make_deb_jetson.sh"; then
  fail "make_deb_jetson.sh does not accept the DeepStream choice deploy.sh passes it"
fi
if output="$(DEPLOY_DEEPSTREAM=2 bash "${SCRIPT_DIR}/make_deb_jetson.sh" --host=stubby 2>&1)"; then
  fail "make_deb_jetson.sh accepted an invalid DEPLOY_DEEPSTREAM option"
fi
expect_equal "${output}" 'ERROR: DEPLOY_DEEPSTREAM must be 0 or 1.' \
  "make_deb_jetson.sh rejects an invalid DeepStream option before building"

# The Jetson build runs under a HOME made for that one build, while Bazel's
# output base stays in the build host's own cache for the next build.  Three
# places default to one under HOME and must not follow it.  One is Python's
# user base: tools/bazel starts Bazel with that base's scripts directory first
# on PATH, and an action that inherits PATH has it in its cache key, so a PATH
# no earlier build had runs those actions again for an unchanged source.  The
# others are the root bazelisk keeps the Bazel it downloaded under and the root
# Bazel unpacks its install base under.
#
# Run the script the builder sends to the Jetson as two builds with different
# temporary roots, each up to the point where it starts Bazel.  Its PATH holds
# only the stand-ins below, which answer or record and do nothing else, so a
# command without one fails here instead of running.  The one program that is
# not a stand-in is the python3 tools/bazel asks, by its own path, for the
# user's scripts directory: this host's /usr/bin/python3, which follows HOME
# and PYTHONUSERBASE as the Jetson's does.
fixture_root="$(mktemp -d)"
trap 'rm -rf "${fixture_root}"' EXIT
jetson_script="${fixture_root}/remote-build.sh"
awk "/<<'REMOTE_BUILD'\$/ { inside = 1; next } /^REMOTE_BUILD\$/ { inside = 0 } inside" \
  "${SCRIPT_DIR}/make_deb_jetson.sh" > "${jetson_script}"
[[ -s "${jetson_script}" ]] || fail "make_deb_jetson.sh has no REMOTE_BUILD script to send to the Jetson"
jetson_tools="${fixture_root}/tools"
mkdir -p "${jetson_tools}"
jetson_tool() {
  printf '#!%s\n%s\n' "${BASH}" "$2" > "${jetson_tools}/$1"
  chmod +x "${jetson_tools}/$1"
}
jetson_tool mkdir 'exit 0'
jetson_tool git 'exit 0'
jetson_tool python3 'exit 0'
jetson_tool sudo 'exit 0'
# Every build package reads as installed, so the script asks nothing of APT.
jetson_tool dpkg-query "printf 'install ok installed'"
# The two roots as bazelisk 1.27 and Bazel choose them.  bazelisk takes the
# variable named for the OS, then BAZELISK_HOME, then the user cache directory.
# Bazel takes --output_user_root, else a directory named for the user under
# HOME/.cache/bazel; any one name serves here.  bazelisk then starts the
# wrapper of the source it is in, tools/bazel, in place of the Bazel it names
# in BAZEL_REAL, unless BAZELISK_SKIP_WRAPPER is set: here a stand-in that
# prints the PATH it was started with.
jetson_tool bazel-real 'printf "%s\n" "${PATH}"'
jetson_tool bazelisk '
bazelisk_root="${BAZELISK_HOME_LINUX:-${BAZELISK_HOME:-${XDG_CACHE_HOME:-${HOME}/.cache}/bazelisk}}"
bazel_root="${HOME}/.cache/bazel/_bazel_user"
for argument in "$@"; do
  case "${argument}" in
    --output_user_root=*) bazel_root="${argument#*=}" ;;
    build) break ;;
  esac
done
if [ -n "${BAZELISK_SKIP_WRAPPER-}" ]; then
  bazel_path="$("${JETSON_TEST_BAZEL}" "$@")"
else
  bazel_path="$(BAZEL_REAL="${JETSON_TEST_BAZEL}" ./tools/bazel "$@")"
fi
printf "%s\n%s\n%s\n" "${bazelisk_root}" "${bazel_root}" "${bazel_path}" > "${JETSON_TEST_STARTED_FROM}"
exit 77'
jetson_started_from() {
  local root="${fixture_root}/$1"
  local status=0
  mkdir -p "${root}/source/tools"
  cp "${SCRIPT_DIR}/../tools/bazel" "${root}/source/tools/bazel"
  printf 'test-revision 0\n' > "${root}/source/.hstream-package-source"
  # A build host can set either variable itself.  bazelisk expands $HOME in
  # them when it starts, and by then that is the build's HOME.
  env -i HOME="${fixture_root}/login-home" PATH="${jetson_tools}" \
    'BAZELISK_HOME=$HOME/.cache/bazelisk' 'BAZELISK_HOME_LINUX=$HOME/.cache/bazelisk' \
    JETSON_TEST_STARTED_FROM="${root}/started-from" JETSON_TEST_BAZEL="${jetson_tools}/bazel-real" \
    "${BASH}" -s -- "${root}" 1.2.3 1 1 < "${jetson_script}" > "${root}/output" 2>&1 || status=$?
  if [[ "${status}" -ne 77 ]]; then
    fail "the Jetson build script stopped with status ${status} before starting Bazel: $(tail -n 2 "${root}/output" | tr '\n' ' ')"
  fi
  cat "${root}/started-from"
}
first_jetson_build="$(jetson_started_from tmp-build-one)"
second_jetson_build="$(jetson_started_from tmp-build-two)"
jetson_root_is_kept() {
  local first second
  first="$(sed -n "$1p" <<< "${first_jetson_build}")"
  second="$(sed -n "$1p" <<< "${second_jetson_build}")"
  # bazelisk expands $HOME and a leading ~ when it starts, and Bazel resolves a
  # relative root from the build's own source directory.
  if [[ "${first}" != /* || "${first}" == *'$'* ]]; then
    fail "$2 is not an absolute path used as written: ${first}"
  fi
  expect_equal "${second}" "${first}" "$2 in a second Jetson build"
}
jetson_root_is_kept 1 "bazelisk's cache root"
jetson_root_is_kept 2 "the root Bazel unpacks its install base under"
jetson_bazel_path="$(sed -n 3p <<< "${first_jetson_build}")"
if /usr/bin/python3 -c 'import sysconfig; sysconfig.get_preferred_scheme' 2> /dev/null; then
  # The scripts directory is in front, so the comparison below is of the entry that follows HOME.
  jetson_expected_path='/*:/usr/bin:/bin'
else
  echo "deploy_test: no /usr/bin/python3 here that names a user scheme; the Jetson PATH has no entry that could follow HOME" >&2
  jetson_expected_path='/usr/bin:/bin'
fi
# shellcheck disable=SC2053  # the right side is a pattern
if [[ "${jetson_bazel_path}" != ${jetson_expected_path} ]]; then
  fail "the Jetson build's Bazel is not started with the PATH tools/bazel gives it: ${jetson_bazel_path}"
fi
expect_equal "$(sed -n 3p <<< "${second_jetson_build}")" "${jetson_bazel_path}" \
  "the PATH Bazel is started with in a second Jetson build"
rm -rf "${fixture_root}"

# The installer is copied to each node on its own and carries no copy of this
# file.  Running it is what pins the option deploy.sh passes to the one it
# parses: an installer that dropped --no-deepstream would reject it as unknown
# rather than answer with the message below.
installer_rejection="$(bash "${SCRIPT_DIR}/install_deb.sh" --no-deepstream \
  --deepstream-deb=/dev/null --hstream-deb=/dev/null 2>&1 | head -n 1 || true)"
expect_equal "${installer_rejection}" \
  'ERROR: --no-deepstream and --deepstream-deb request opposite things.' \
  "the installer refuses to both keep and replace DeepStream"
installer_rejection="$(bash "${SCRIPT_DIR}/install_deb.sh" --hstream-deb=/dev/null 2>&1 | head -n 1 || true)"
expect_equal "${installer_rejection}" \
  'ERROR: --hstream-deb and --deepstream-deb are required.' \
  "the installer still requires a DeepStream artifact by default"

# Two requests of the installer change nothing on the host; all either writes
# is dpkg-deb's own temporary directory.  --print-deepstream-requirement
# says which DeepStream an HStream package requires: the Windows installer's
# build asks it for the package it will download, and the Windows installer
# asks it, inside WSL, for the HStream it has just installed.
# --check-artifacts judges the artifacts against each other and this host and
# stops, which is how the Windows installer refuses a wrong DeepStream package
# before it prepares Ubuntu.  Neither may need root, reach APT or the network,
# answer for a package that states no release, or take an option it would then
# ignore.
if ! command -v dpkg-deb >/dev/null || ! command -v dpkg-query >/dev/null; then
  echo "deploy_test: SKIPPING the installer's two requests that change nothing (dpkg unavailable)" >&2
else
  # Resolved: the installer prints the paths it was given as readlink -f gives
  # them, and the cases below compare whole messages.
  scratch_directory \
    || fail "no directory to work in: mktemp -d made no new directory in ${TMPDIR:-/tmp}, or readlink -f did not give it back"
  request_root="${scratch_made}"
  trap 'remove_scratch_directory "${request_root}"' EXIT
  request_arch="$(dpkg --print-architecture)"
  # The release the installer will take this host for, or nothing where it
  # would refuse the host itself: the cases that pass a host check need one.
  request_release="$(
    # shellcheck disable=SC1091
    source /etc/os-release 2>/dev/null || exit 0
    if [[ "${ID:-}" == ubuntu && ( "${VERSION_ID:-}" == 24.04 || "${VERSION_ID:-}" == 26.04 ) ]]; then
      printf '%s' "${VERSION_ID}"
    fi
  )"
  # make_request_package PATH PACKAGE VERSION ARCHITECTURE DEPENDS [TARGET-UBUNTU]
  make_request_package() {
    local path="$1" package="$2" version="$3" architecture="$4" depends="$5" target="${6:-}"
    local root
    root="${request_root}/build/$(basename "${path}")"
    mkdir -p "${root}/DEBIAN"
    {
      printf 'Package: %s\nVersion: %s\nArchitecture: %s\n' "${package}" "${version}" "${architecture}"
      printf 'Maintainer: test <test@example.invalid>\nDescription: deploy_test fixture\n'
      if [[ -n "${depends}" ]]; then printf 'Depends: %s\n' "${depends}"; fi
      if [[ -n "${target}" ]]; then printf 'X-HStream-Target-Ubuntu: %s\n' "${target}"; fi
    } >"${root}/DEBIAN/control"
    dpkg-deb --build --root-owner-group "${root}" "${path}" >/dev/null
  }
  needs_92="libc6 (>= 2.38), deepstream-9.2 (>= 9.2.0-1), deepstream-9.2 (<< 9.3~), hugin-tools"
  make_request_package "${request_root}/hstream-92.deb" hstream 1.2.3 "${request_arch}" \
    "${needs_92}" "${request_release:-24.04}"
  make_request_package "${request_root}/hstream-91.deb" hstream 1.2.3 "${request_arch}" \
    "deepstream-9.1 (>= 9.1.0-1), deepstream-9.1 (<< 9.2~)" "${request_release:-24.04}"
  make_request_package "${request_root}/hstream-none.deb" hstream 1.2.3 "${request_arch}" \
    "libc6 (>= 2.38)" "${request_release:-24.04}"
  make_request_package "${request_root}/hstream-two.deb" hstream 1.2.3 "${request_arch}" \
    "deepstream-9.1 (>= 9.1.0-1), deepstream-9.2 (<< 9.3~)" "${request_release:-24.04}"
  make_request_package "${request_root}/deepstream-92.deb" deepstream-9.2 9.2.0-1 "${request_arch}" ""
  make_request_package "${request_root}/deepstream-91.deb" deepstream-9.1 9.1.1-1 "${request_arch}" ""
  make_request_package "${request_root}/deepstream-92-early.deb" deepstream-9.2 9.1.9-1 "${request_arch}" ""
  foreign_arch=arm64
  if [[ "${request_arch}" == arm64 ]]; then foreign_arch=amd64; fi
  make_request_package "${request_root}/deepstream-92-foreign.deb" deepstream-9.2 9.2.0-1 "${foreign_arch}" ""

  # Anything that would change this host or reach the network goes through
  # one of these.  Each stand-in records that it was started and fails.
  mkdir "${request_root}/bin"
  for forbidden in apt-get apt-cache apt curl sudo; do
    printf '#!/bin/sh\necho "%s $*" >>"%s/touched"\nexit 99\n' "${forbidden}" "${request_root}" \
      >"${request_root}/bin/${forbidden}"
    chmod +x "${request_root}/bin/${forbidden}"
  done
  # A dpkg database of this test's own, so that "the HStream installed here"
  # is what a case says it is and not whatever this machine has.
  request_admin="${request_root}/admin"
  mkdir -p "${request_admin}/info" "${request_admin}/updates"
  write_installed_packages() {
    local hstream_status="$1" hstream_depends="$2"
    : >"${request_admin}/status"
    if [[ -n "${hstream_status}" ]]; then
      printf 'Package: hstream\nStatus: %s\nArchitecture: %s\nVersion: 1.2.3\nDepends: %s\n' \
        "${hstream_status}" "${request_arch}" "${hstream_depends}" >>"${request_admin}/status"
      printf 'Maintainer: test <test@example.invalid>\nDescription: fixture\n\n' >>"${request_admin}/status"
    fi
    printf 'Package: deepstream-9.2\nStatus: install ok installed\nArchitecture: %s\nVersion: 9.2.0-1\n' \
      "${request_arch}" >>"${request_admin}/status"
    printf 'Maintainer: test <test@example.invalid>\nDescription: fixture\n\n' >>"${request_admin}/status"
  }
  # installer_request ARGUMENT...: the installer's stdout, stderr and status in
  # request_stdout, request_stderr and request_status.
  installer_request() {
    request_status=0
    request_stdout="$(PATH="${request_root}/bin:${PATH}" DPKG_ADMINDIR="${request_admin}" \
      bash "${SCRIPT_DIR}/install_deb.sh" "$@" 2>"${request_root}/stderr")" || request_status=$?
    request_stderr="$(cat "${request_root}/stderr")"
    if [[ -e "${request_root}/touched" ]]; then
      fail "an installer request that changes nothing ($*) started: $(cat "${request_root}/touched")"
    fi
  }
  # expect_request_refused REASON LABEL ARGUMENT...: the installer fails, writes
  # nothing to stdout and gives REASON as its one reason: a whole line, and its
  # only line that begins "ERROR:".  A second reason after the first would be
  # the installer going on past what it refused.
  expect_request_refused() {
    local expected="$1" label="$2" reasons
    shift 2
    installer_request "$@"
    [[ "${request_status}" -ne 0 ]] || fail "${label}: the installer accepted it and said '${request_stdout}'"
    [[ -z "${request_stdout}" ]] || fail "${label}: a refusal wrote to stdout: ${request_stdout}"
    reasons="$(grep '^ERROR: ' <<<"${request_stderr}" || true)"
    [[ "${reasons}" == "${expected}" ]] \
      || fail "${label}: expected the one reason '${expected}', got '${request_stderr}'"
  }

  write_installed_packages "" ""
  for declared in 92 91; do
    installer_request --print-deepstream-requirement --hstream-deb="${request_root}/hstream-${declared}.deb"
    expect_equal "${request_status}" 0 "reading what an HStream artifact requires succeeds (${declared})"
    case "${declared}" in
      92) expected_requirement="deepstream-9.2 9.2.0-1 9.3~" ;;
      91) expected_requirement="deepstream-9.1 9.1.0-1 9.2~" ;;
    esac
    # Exactly this and nothing else: two callers split it into three words.
    expect_equal "${request_stdout}" "${expected_requirement}" \
      "the installer prints the package and both versions an HStream artifact declares (${declared})"
  done
  # A package that states no release, or two, is refused by its own name with
  # the field that was read.  Under errexit the bare call this replaced ended
  # the installer with status 1 and no message at all.
  for unstated in none two; do
    for request in print check; do
      case "${request}" in
        print) request_arguments=(--print-deepstream-requirement) ;;
        check) request_arguments=(--check-artifacts "--deepstream-deb=${request_root}/deepstream-92.deb") ;;
      esac
      expect_request_refused \
        "ERROR: ${request_root}/hstream-${unstated}.deb does not declare which DeepStream release it needs." \
        "an HStream artifact declaring ${unstated} DeepStream release, asked to ${request}" \
        "${request_arguments[@]}" --hstream-deb="${request_root}/hstream-${unstated}.deb"
      [[ "${request_stderr}" == *"Depends: "* ]] \
        || fail "the refusal of hstream-${unstated}.deb does not show the Depends field it read"
    done
  done
  expect_request_refused "ERROR: not an hstream package: ${request_root}/deepstream-92.deb" \
    "a requirement asked of a package that is not HStream" \
    --print-deepstream-requirement --hstream-deb="${request_root}/deepstream-92.deb"
  expect_request_refused "ERROR: Debian artifact not found: ${request_root}/missing.deb" \
    "a requirement asked of a file that is not there" \
    --print-deepstream-requirement --hstream-deb="${request_root}/missing.deb"
  # The question is about one package.  An option that asks for more is
  # refused, not dropped: dropping --deepstream-deb would read as checking it.
  for extra in "--deepstream-deb=${request_root}/deepstream-92.deb" --no-deepstream --check-artifacts \
    --simulate --force-hstream; do
    expect_request_refused "ERROR: --print-deepstream-requirement takes --hstream-deb and no other option." \
      "a requirement asked together with ${extra%%=*}" \
      --print-deepstream-requirement --hstream-deb="${request_root}/hstream-92.deb" "${extra}"
  done

  # dpkg-deb unpacks a package's control data into a temporary directory of its
  # own to answer.  A file it cannot read, or a temporary directory it cannot
  # make, is not "another package": dpkg-deb says what went wrong and the
  # installer says which file.
  printf 'not a package\n' >"${request_root}/text.deb"
  expect_request_refused "ERROR: dpkg-deb could not read ${request_root}/text.deb." \
    "a requirement asked of a file that is no package" \
    --print-deepstream-requirement --hstream-deb="${request_root}/text.deb"
  TMPDIR="${request_root}/no-such-directory" expect_request_refused \
    "ERROR: dpkg-deb could not read ${request_root}/hstream-92.deb." \
    "a requirement asked where dpkg-deb cannot make its temporary directory" \
    --print-deepstream-requirement --hstream-deb="${request_root}/hstream-92.deb"

  # Without an artifact the question is about the HStream installed here.  An
  # option given an empty value is not that: it names no artifact, and the
  # installed HStream must not answer in its place.
  write_installed_packages "install ok installed" "${needs_92}"
  expect_request_refused "ERROR: --hstream-deb names no artifact; leave it out to ask about the HStream installed here." \
    "a requirement asked of an artifact with an empty name" --print-deepstream-requirement --hstream-deb=
  expect_request_refused "ERROR: --hstream-deb names no artifact; leave it out to ask about the HStream installed here." \
    "a requirement asked of an artifact with an empty name, in two words" --print-deepstream-requirement --hstream-deb ""
  # The same for the option the question does not take: given empty, in either
  # spelling, it is still given, and the answer must not come without a word
  # about it.  HStream is installed here, so there is an answer to give.
  for artifact in "" "--hstream-deb=${request_root}/hstream-92.deb"; do
    for spelling in "one word" "two words"; do
      case "${spelling}" in
        "one word") empty_deepstream=(--deepstream-deb=) ;;
        "two words") empty_deepstream=(--deepstream-deb "") ;;
      esac
      expect_request_refused "ERROR: --print-deepstream-requirement takes --hstream-deb and no other option." \
        "a requirement asked together with an empty --deepstream-deb in ${spelling}${artifact:+, of an artifact}" \
        --print-deepstream-requirement ${artifact:+"${artifact}"} "${empty_deepstream[@]}"
    done
  done
  installer_request --print-deepstream-requirement
  expect_equal "${request_status}" 0 "reading what the installed HStream requires succeeds"
  expect_equal "${request_stdout}" "deepstream-9.2 9.2.0-1 9.3~" \
    "the installer prints what the installed HStream declares"
  write_installed_packages "install ok installed" "libc6 (>= 2.38)"
  expect_request_refused \
    "ERROR: the hstream package installed here does not declare which DeepStream release it needs." \
    "an installed HStream that declares no DeepStream release" --print-deepstream-requirement
  # dpkg still answers for a package that was removed with its configuration
  # left behind.  Its dependencies are not this host's any more.
  write_installed_packages "deinstall ok config-files" "${needs_92}"
  expect_request_refused "ERROR: hstream is not installed here; name an artifact with --hstream-deb." \
    "an HStream that was removed, its configuration left behind" --print-deepstream-requirement
  write_installed_packages "" ""
  expect_request_refused "ERROR: hstream is not installed here; name an artifact with --hstream-deb." \
    "a host without HStream" --print-deepstream-requirement

  # A check ends where the installer would start changing things, and refuses
  # what the installation would refuse, in the installation's own words.  The
  # two options that steer an installation have nothing to act on in a check,
  # so they are refused beside it, not dropped.
  for extra in --simulate --force-hstream; do
    expect_request_refused \
      "ERROR: --check-artifacts takes neither --simulate nor --force-hstream: it stops before either applies." \
      "a check asked together with ${extra}" \
      --check-artifacts "${extra}" --deepstream-deb="${request_root}/deepstream-92.deb" \
      --hstream-deb="${request_root}/hstream-92.deb"
    # The other way a check is asked, of the DeepStream installed here.
    expect_request_refused \
      "ERROR: --check-artifacts takes neither --simulate nor --force-hstream: it stops before either applies." \
      "a check of the installed DeepStream asked together with ${extra}" \
      --check-artifacts --no-deepstream "${extra}" --hstream-deb="${request_root}/hstream-92.deb"
  done
  # An installation reads an empty --deepstream-deb= beside --no-deepstream as
  # the option left out.  A check would then be dropping an option, so it says
  # what the two options are to each other.
  for spelling in "one word" "two words"; do
    case "${spelling}" in
      "one word") empty_deepstream=(--deepstream-deb=) ;;
      "two words") empty_deepstream=(--deepstream-deb "") ;;
    esac
    expect_request_refused "ERROR: --no-deepstream and --deepstream-deb request opposite things." \
      "a check of the installed DeepStream asked together with an empty --deepstream-deb in ${spelling}" \
      --check-artifacts --no-deepstream "${empty_deepstream[@]}" --hstream-deb="${request_root}/hstream-92.deb"
  done
  expect_request_refused \
    "ERROR: ${request_root}/hstream-92.deb needs deepstream-9.2, but this is deepstream-9.1: ${request_root}/deepstream-91.deb" \
    "a DeepStream artifact of another release than the HStream artifact declares" \
    --check-artifacts --deepstream-deb="${request_root}/deepstream-91.deb" --hstream-deb="${request_root}/hstream-92.deb"
  expect_request_refused "ERROR: deepstream-9.2 >= 9.2.0-1, << 9.3~ is required: ${request_root}/deepstream-92-early.deb" \
    "a DeepStream artifact older than the HStream artifact declares" \
    --check-artifacts --deepstream-deb="${request_root}/deepstream-92-early.deb" \
    --hstream-deb="${request_root}/hstream-92.deb"
  if [[ -z "${request_release}" ]]; then
    echo "deploy_test: SKIPPING the checks past the installer's host test (not Ubuntu 24.04 or 26.04)" >&2
  else
    expect_request_refused \
      "ERROR: ${request_root}/deepstream-92-foreign.deb targets ${foreign_arch}, but this host is ${request_arch}." \
      "a DeepStream artifact for another architecture" \
      --check-artifacts --deepstream-deb="${request_root}/deepstream-92-foreign.deb" \
      --hstream-deb="${request_root}/hstream-92.deb"
    installer_request --check-artifacts --deepstream-deb="${request_root}/deepstream-92.deb" \
      --hstream-deb="${request_root}/hstream-92.deb"
    expect_equal "${request_status}" 0 "artifacts that match pass the check: ${request_stderr}"
    expect_equal "${request_stdout}" \
      "Checked: ${request_root}/deepstream-92.deb is deepstream-9.2 9.2.0-1, which ${request_root}/hstream-92.deb needs (>= 9.2.0-1, << 9.3~)." \
      "a passed check says what it compared"
    # The same check for an installation that keeps this host's DeepStream.
    installer_request --check-artifacts --no-deepstream --hstream-deb="${request_root}/hstream-92.deb"
    expect_equal "${request_status}" 0 "an installed DeepStream that matches passes the check: ${request_stderr}"
    expect_equal "${request_stdout}" \
      "Checked: this host's deepstream-9.2 9.2.0-1 is what ${request_root}/hstream-92.deb needs (>= 9.2.0-1, << 9.3~)." \
      "a passed check of the installed DeepStream says what it compared"
    expect_request_refused "ERROR: --no-deepstream needs deepstream-9.1 >= 9.1.0-1, << 9.2~ installed here." \
      "an installed DeepStream of another release than the HStream artifact declares" \
      --check-artifacts --no-deepstream --hstream-deb="${request_root}/hstream-91.deb"
  fi
  # Only the two requests that read are exempt from root.
  if [[ "${EUID}" -ne 0 ]]; then
    expect_request_refused "ERROR: run this installer as root (for example, with sudo)." \
      "an installation asked for without root" \
      --deepstream-deb="${request_root}/deepstream-92.deb" --hstream-deb="${request_root}/hstream-92.deb"
    # An installation is as it was: an empty --deepstream-deb= beside
    # --no-deepstream is not refused as a request, and gets this far.
    expect_request_refused "ERROR: run this installer as root (for example, with sudo)." \
      "an installation that keeps DeepStream, given an empty --deepstream-deb= as well" \
      --no-deepstream --deepstream-deb= --hstream-deb="${request_root}/hstream-92.deb"
  fi
  remove_scratch_directory "${request_root}"
fi

# Installing deepstream-9.2 over deepstream-9.1 means taking paths dpkg still
# records as 9.1's, which it refuses without a Replaces.  NVIDIA's artifacts
# declare Conflicts and no Replaces at all, so build the transition copy the
# installer builds and read the fields back off it.
# The installer is a production script, so its helpers run in a subshell the
# way the dependency reader above is run.
installer_call() {
  HSTREAM_INSTALLER_SOURCE_ONLY=1 bash -c '
    # shellcheck disable=SC1090
    source "$1"
    shift
    "$@"
  ' _ "${SCRIPT_DIR}/install_deb.sh" "$@"
}

# Which installed releases the copy has to name.  dpkg's current status is
# what says a release still owns files: a held one and one an interrupted
# apt already marked for removal both do.
superseded_with() { installer_call superseded_deepstream_packages "$1"; }
# Checked assignments: an empty expectation would otherwise be satisfied by
# the filter failing outright.
# The expectation is the name count followed by the names, because the
# production caller reads this output into an array: one blank name would be
# an element there and would start a transition, but a plain command
# substitution strips it to the empty string that means no names at all.
expect_superseded() {
  local inventory="$1" expected="$2" label="$3"
  local -a found=()
  local name summary output_file
  # Into a file, not process substitution or a command substitution ending in
  # another command: the first loses the reader's exit status and the second
  # replaces it, so a reader that failed and said nothing would read as one
  # that found nothing.  A file also keeps a blank name a blank name.
  # %b: the fixtures carry dpkg's tab separator as an escape.
  output_file="$(mktemp)"
  printf '%b' "${inventory}" | superseded_with deepstream-9.2 >"${output_file}" \
    || fail "${label}: the filter failed"
  while IFS= read -r name; do
    found+=("${name}")
  done <"${output_file}"
  rm -f "${output_file}"
  summary="${#found[@]}"
  if [[ "${#found[@]}" -gt 0 ]]; then summary+=" ${found[*]}"; fi
  expect_equal "${summary}" "${expected}" "${label}"
}
expect_superseded 'deepstream-9.1:amd64\tii
deepstream-9.2:amd64\tii
' '1 deepstream-9.1' "the release being installed is not superseded by itself"
expect_superseded 'deepstream-9.1:amd64\thi
' '1 deepstream-9.1' "a held release still owns its files"
expect_superseded 'deepstream-9.1:amd64\tri
' '1 deepstream-9.1' "a release marked for removal still owns its files until it is gone"
expect_superseded 'deepstream-8.0:amd64\trc
deepstream-9.1:amd64\tpn
' 0 "a release down to config files or gone entirely owns none"
expect_superseded 'deepstream-9.1:amd64\tiU
' '1 deepstream-9.1' "a release left unpacked by an interrupted upgrade owns its files"
expect_superseded 'deepstream-sample-data\tii
deepstream-binaries-x86\tii
' 0 "split packages are left to the artifact's own conflicts"


installer_call removal_is_expected deepstream-9.1 hmstream deepstream-9.1 \
  || fail "a removal this installation asked for was not recognized"
installer_call removal_is_expected deepstream-9.1:arm64 deepstream-9.1 \
  || fail "APT's architecture-qualified name was not matched to the bare one"
installer_call removal_is_expected hmstream:arm64 hmstream deepstream-9.1 \
  || fail "the package HStream replaced was not matched when APT qualified it"
if installer_call removal_is_expected deepstream-9.10 deepstream-9.1; then
  fail "a different package was matched by a shared prefix"
fi
if installer_call removal_is_expected hmstream-extras hmstream; then
  fail "a dependent package was accepted as an expected removal"
fi
if installer_call removal_is_expected deepstream-9.1; then
  fail "a removal was accepted with nothing expected at all"
fi


# zstd is what NVIDIA compresses these artifacts with, and the installer runs
# tar against the executable rather than dpkg-deb's own library.
if ! command -v dpkg-deb >/dev/null || ! command -v ar >/dev/null ||
   ! command -v zstd >/dev/null; then
  echo "deploy_test: SKIPPING DeepStream transition checks (dpkg-deb, ar or zstd unavailable)" >&2
else
  transition_root="$(mktemp -d)"
  trap 'rm -rf "${transition_root}"' EXIT
  # dpkg-deb --build refuses a DEBIAN directory it cannot read back, which is
  # what mkdir gives it under a restrictive umask.
  umask 022

  # $1 is what the artifact declares before the rewrite, written verbatim so a
  # case can hand over a folded field or a trailing blank line; the payload
  # stands in for the gigabyte of DeepStream the copy carries through.
  make_transition_fixture() {
    local relationships="$1" path="$2"
    local root
    root="${transition_root}/build/$(basename "${path}" .deb)"
    mkdir -p "${root}/DEBIAN" "${root}/opt/nvidia/deepstream"
    head -c 4096 /dev/urandom >"${root}/opt/nvidia/deepstream/payload.bin"
    {
      printf 'Package: deepstream-9.2\nVersion: 9.2.0-1\nArchitecture: amd64\n'
      printf 'Maintainer: test <test@example.invalid>\n'
      printf 'Description: deploy_test fixture\n'
      [[ -n "${relationships}" ]] && printf '%s\n' "${relationships}"
    } >"${root}/DEBIAN/control"
    dpkg-deb -Zzstd --build --root-owner-group "${root}" "${path}" >/dev/null
  }

  build_transition() { installer_call build_deepstream_transition_deb "$@"; }

  # Exactly what deepstream-9.2_9.2.0-1_amd64.deb declares: a Conflicts to
  # extend and no Replaces to extend.
  make_transition_fixture 'Conflicts: libglapi-amber, deepstream-binaries-x86' \
    "${transition_root}/nvidia.deb"
  build_transition "${transition_root}/nvidia.deb" "${transition_root}/nvidia-transition.deb" \
    deepstream-9.1 || fail "the installer could not build a transition artifact"
  expect_equal "$(dpkg-deb -f "${transition_root}/nvidia-transition.deb" Conflicts)" \
    "libglapi-amber, deepstream-binaries-x86, deepstream-9.1" \
    "the transition copy keeps the artifact's own conflicts and adds the old release"
  expect_equal "$(dpkg-deb -f "${transition_root}/nvidia-transition.deb" Replaces)" \
    "deepstream-9.1" "the transition copy declares a Replaces the artifact does not have"
  expect_equal "$(dpkg-deb -f "${transition_root}/nvidia-transition.deb" Version)" 9.2.0-1 \
    "the transition copy is still the artifact it was made from"
  mkdir "${transition_root}/unpacked"
  dpkg-deb -x "${transition_root}/nvidia-transition.deb" "${transition_root}/unpacked" \
    || fail "the transition artifact does not unpack"
  cmp -s "${transition_root}/unpacked/opt/nvidia/deepstream/payload.bin" \
    "${transition_root}/build/nvidia/opt/nvidia/deepstream/payload.bin" \
    || fail "the transition artifact did not carry its data member through unchanged"
  # Contents alone would still pass if the member had been re-encoded, which
  # on the real artifact means a gigabyte of work the copy must not do.  Both
  # members are extracted to files first: ar p exits 0 for a member it does
  # not have, and cmp cannot tell two empty streams apart.
  for payload_source in nvidia nvidia-transition; do
    ar p "${transition_root}/${payload_source}.deb" \
      "$(ar t "${transition_root}/${payload_source}.deb" | grep '^data[.]tar')" \
      >"${transition_root}/${payload_source}.data" \
      || fail "could not read the data member of ${payload_source}.deb"
    [[ -s "${transition_root}/${payload_source}.data" ]] \
      || fail "the data member of ${payload_source}.deb is empty"
  done
  cmp -s "${transition_root}/nvidia.data" "${transition_root}/nvidia-transition.data" \
    || fail "the transition artifact re-encoded its data member instead of copying it"

  # An existing field is extended rather than replaced, and more than one
  # installed release is named in both fields.
  make_transition_fixture \
    'Conflicts: libglapi-amber
Replaces: deepstream-sample-data' "${transition_root}/both.deb"
  build_transition "${transition_root}/both.deb" "${transition_root}/both-transition.deb" \
    deepstream-9.1 deepstream-8.0 || fail "the installer could not extend existing relationships"
  expect_equal "$(dpkg-deb -f "${transition_root}/both-transition.deb" Replaces)" \
    "deepstream-sample-data, deepstream-9.1, deepstream-8.0" \
    "an existing Replaces is extended with every installed release"
  expect_equal "$(dpkg-deb -f "${transition_root}/both-transition.deb" Conflicts)" \
    "libglapi-amber, deepstream-9.1, deepstream-8.0" \
    "an existing Conflicts is extended with every installed release"

  # Neither field present: an artifact that declares nothing still gets both.
  make_transition_fixture '' "${transition_root}/bare.deb"
  build_transition "${transition_root}/bare.deb" "${transition_root}/bare-transition.deb" \
    deepstream-9.1 || fail "the installer could not add both relationships"
  expect_equal "$(dpkg-deb -f "${transition_root}/bare-transition.deb" Conflicts)" \
    "deepstream-9.1" "a Conflicts is added to an artifact that declares none"
  expect_equal "$(dpkg-deb -f "${transition_root}/bare-transition.deb" Replaces)" \
    "deepstream-9.1" "a Replaces is added to an artifact that declares none"

  # A control file that ends with the paragraph terminator.  An added field
  # printed after it starts a second paragraph, and dpkg rejects the file for
  # a missing Package rather than reading the relationship.
  make_transition_fixture 'Conflicts: libglapi-amber
' "${transition_root}/terminated.deb"
  build_transition "${transition_root}/terminated.deb" \
    "${transition_root}/terminated-transition.deb" deepstream-9.1 \
    || fail "the installer could not add a field to a terminated paragraph"
  expect_equal "$(dpkg-deb -f "${transition_root}/terminated-transition.deb" Replaces)" \
    "deepstream-9.1" "an added field joins the paragraph instead of starting a second one"
  expect_equal "$(dpkg-deb -f "${transition_root}/terminated-transition.deb" Package)" \
    "deepstream-9.2" "the paragraph a trailing blank line ends is still the package's"

  # A relationship folded over continuation lines: the list belongs after the
  # last of them, not after the comma that ends the first.
  make_transition_fixture 'Conflicts: libglapi-amber,
 deepstream-binaries-x86' "${transition_root}/folded.deb"
  build_transition "${transition_root}/folded.deb" "${transition_root}/folded-transition.deb" \
    deepstream-9.1 || fail "the installer could not extend a folded relationship"
  expect_equal "$(dpkg-deb -f "${transition_root}/folded-transition.deb" Conflicts)" \
    "libglapi-amber, deepstream-binaries-x86, deepstream-9.1" \
    "a folded Conflicts is extended at its end"

  # dpkg reads a control file that starts with a blank line.  Treating that
  # line as the end of the stanza puts the added fields in one of their own,
  # with no Package in it.
  make_transition_fixture '' "${transition_root}/leading.deb"
  leading_root="${transition_root}/build/leading"
  printf '\n%s' "$(cat "${leading_root}/DEBIAN/control")" >"${leading_root}/DEBIAN/control.new"
  printf '\n' >>"${leading_root}/DEBIAN/control.new"
  mv "${leading_root}/DEBIAN/control.new" "${leading_root}/DEBIAN/control"
  dpkg-deb -Zzstd --build --root-owner-group "${leading_root}" \
    "${transition_root}/leading.deb" >/dev/null
  build_transition "${transition_root}/leading.deb" \
    "${transition_root}/leading-transition.deb" deepstream-9.1 \
    || fail "the installer could not rewrite a control file that starts blank"
  expect_equal "$(dpkg-deb -f "${transition_root}/leading-transition.deb" Package)" \
    "deepstream-9.2" "a blank first line does not end the stanza before it starts"
  expect_equal "$(dpkg-deb -f "${transition_root}/leading-transition.deb" Replaces)" \
    "deepstream-9.1" "the added field joins the package's own stanza"

  # dpkg tolerates a space before the colon.  Not recognizing the field adds a
  # second one, and a control file with two Conflicts does not parse.
  make_transition_fixture 'Conflicts : libglapi-amber' "${transition_root}/spaced.deb"
  build_transition "${transition_root}/spaced.deb" "${transition_root}/spaced-transition.deb" \
    deepstream-9.1 || fail "the installer could not extend a spaced field name"
  expect_equal "$(dpkg-deb -f "${transition_root}/spaced-transition.deb" Conflicts)" \
    "libglapi-amber, deepstream-9.1" "a space before the colon still names the field"

  # dpkg accepts an empty relationship field when another field follows it.
  # A comma in front of the list turns it into a list with a hole in it.
  make_transition_fixture 'Conflicts:
Section: misc' "${transition_root}/blankfield.deb"
  build_transition "${transition_root}/blankfield.deb" \
    "${transition_root}/blankfield-transition.deb" deepstream-9.1 \
    || fail "the installer could not fill an empty relationship field"
  expect_equal "$(dpkg-deb -f "${transition_root}/blankfield-transition.deb" Conflicts)" \
    "deepstream-9.1" "an empty field is filled rather than given a leading comma"
  expect_equal "$(dpkg-deb -f "${transition_root}/blankfield-transition.deb" Section)" \
    "misc" "the field after the empty one is left alone"

  # dpkg reads a control file with CRLF endings.  The list belongs in front of
  # the carriage return; after it, the value carries a CR in the middle.  The
  # empty field here also makes the CR the only thing on the line, which must
  # not read as the field already having a value.
  make_transition_fixture 'Conflicts:
Section: misc' "${transition_root}/crlf.deb"
  crlf_root="${transition_root}/build/crlf"
  sed -i 's/$/\r/' "${crlf_root}/DEBIAN/control"
  dpkg-deb -Zzstd --build --root-owner-group "${crlf_root}" \
    "${transition_root}/crlf.deb" >/dev/null
  build_transition "${transition_root}/crlf.deb" "${transition_root}/crlf-transition.deb" \
    deepstream-9.1 || fail "the installer could not rewrite a CRLF control file"
  expect_equal "$(dpkg-deb -f "${transition_root}/crlf-transition.deb" Conflicts)" \
    "deepstream-9.1" "a CRLF line ending does not land inside the relationship"
  expect_equal "$(dpkg-deb -f "${transition_root}/crlf-transition.deb" Section)" \
    "misc" "the rest of a CRLF paragraph is left alone"
  # On the bytes, because dpkg strips a carriage return wherever it sits and
  # would read "Conflicts:<CR> deepstream-9.1" the same way.  Other readers of
  # this control file are not promised to.
  mkdir "${transition_root}/crlf-control"
  dpkg-deb -e "${transition_root}/crlf-transition.deb" "${transition_root}/crlf-control"
  expect_equal "$(grep -a '^Conflicts' "${transition_root}/crlf-control/control" | cat -A)" \
    'Conflicts: deepstream-9.1^M$' "the line still ends where it ended"

  # dpkg-deb -Znone writes control.tar and data.tar with no suffix after tar.
  make_transition_fixture 'Conflicts: libglapi-amber' "${transition_root}/plain.deb"
  dpkg-deb -Znone --build --root-owner-group "${transition_root}/build/plain" \
    "${transition_root}/plain.deb" >/dev/null
  build_transition "${transition_root}/plain.deb" "${transition_root}/plain-transition.deb" \
    deepstream-9.1 || fail "the installer rejected an uncompressed artifact"
  expect_equal "$(dpkg-deb -f "${transition_root}/plain-transition.deb" Replaces)" \
    "deepstream-9.1" "an uncompressed control member is rewritten like any other"

  # dpkg-deb --info and -f read the control member alone, so an artifact that
  # lost its payload would pass every field check the helper makes.
  cp "${transition_root}/nvidia.deb" "${transition_root}/payloadless.deb"
  ar d "${transition_root}/payloadless.deb" "$(ar t "${transition_root}/payloadless.deb" \
    | grep '^data[.]tar[.]')"
  payloadless_output="$(build_transition "${transition_root}/payloadless.deb" \
    "${transition_root}/payloadless-transition.deb" deepstream-9.1 2>&1 1>/dev/null)" \
    && fail "the installer built a transition artifact out of a package with no payload"
  expect_equal "${payloadless_output}" "ERROR: malformed DeepStream Debian artifact." \
    "a package with no payload is refused for the reason it is refused"
  [[ ! -e "${transition_root}/payloadless-transition.deb" ]] \
    || fail "the refused payloadless transition still left an artifact behind"

  # A source whose payload is shorter than its header promises.  Which layer
  # refuses it depends on the binutils version; what must hold either way is
  # that the path the caller hands APT does not become a usable artifact.
  truncated_source="${transition_root}/truncated.deb"
  head -c "$(( $(stat -c '%s' "${transition_root}/nvidia.deb") - 16 ))" \
    "${transition_root}/nvidia.deb" >"${truncated_source}"
  if build_transition "${truncated_source}" "${transition_root}/truncated-transition.deb" \
    deepstream-9.1 >/dev/null 2>&1; then
    fail "the installer built a transition artifact from a truncated package"
  fi
  [[ ! -e "${transition_root}/truncated-transition.deb" ]] \
    || fail "a truncated source still produced an artifact at the name APT is given"

  # With no release to name, the verification has nothing to look for and
  # would pass an artifact carrying two empty fields.  Assert the diagnostic:
  # without the guard this fixture fails later anyway, on the empty list it
  # writes into Conflicts, and the case would pass for the wrong reason.
  empty_output="$(build_transition "${transition_root}/nvidia.deb" \
    "${transition_root}/empty-transition.deb" 2>&1 1>/dev/null)" \
    && fail "the installer built a transition artifact against no release at all"
  expect_equal "${empty_output}" \
    "ERROR: no DeepStream release to declare the transition against." \
    "naming no release is refused before anything is built"
  [[ ! -e "${transition_root}/empty-transition.deb" ]] \
    || fail "the refused transition still left an artifact behind"

  # APT may only remove a package when this installation is the reason.  The
  # artifact's own Conflicts are part of that reason: a host still carrying
  # the legacy split packages has them removed by the release it installs,
  # and their names differ by architecture, so they are read off the artifact
  # rather than listed here a second time.
  make_transition_fixture 'Conflicts: libglapi-amber, deepstream-binaries-x86 (<< 9.2), deepstream-sample-data' \
    "${transition_root}/conflicts.deb"
  # The versioned relation in that fixture is deliberately absent: approving
  # the name alone would approve removing a version the artifact never
  # objected to, so the guard refuses it visibly instead.
  expect_equal "$(installer_call declared_conflicts "${transition_root}/conflicts.deb")" \
    "libglapi-amber
deepstream-sample-data" "the unversioned names an artifact declares a conflict with are read off it"
  bare_conflicts="$(installer_call declared_conflicts "${transition_root}/bare.deb")" \
    || fail "reading the conflicts of an artifact that declares none failed"
  expect_equal "${bare_conflicts}" "" "an artifact declaring no conflict names nothing"

  rm -rf "${transition_root}"
  trap - EXIT
fi

# //src/libs/media:video_still links -lavformat -lavcodec -lavutil -lswscale by
# hand, so both package builds have to install their headers.  The Jetson list
# carried none of the four and the build died on libswscale/swscale.h, while
# the desktop image only had them through a dependency of something else.
dockerfile="${SCRIPT_DIR}/../env/debian-package/Dockerfile"
if [[ ! -f "${dockerfile}" ]]; then
  fail "the desktop package builder Dockerfile is not readable from the test"
fi
for ffmpeg_dev in libavcodec-dev libavformat-dev libavutil-dev libswscale-dev; do
  grep -q -- "${ffmpeg_dev}" "${dockerfile}" \
    || fail "the desktop package builder does not install ${ffmpeg_dev}"
  grep -q -- "${ffmpeg_dev}" "${SCRIPT_DIR}/make_deb_jetson.sh" \
    || fail "the Jetson package build does not install ${ffmpeg_dev}"
done

# DeepStream is installed when the desktop builder image is built: BuildKit
# keys that step on the artifact's content and redoes it only for a different
# one.  The entrypoint runs in a new container for every package build, so
# whatever it installed would be paid for every time.  It installs nothing.
builder_entrypoint="${SCRIPT_DIR}/../env/debian-package/build-hstream-deb.sh"
if [[ ! -f "${builder_entrypoint}" ]]; then
  fail "the desktop package builder entrypoint is not readable from the test"
fi
entrypoint_package_commands="$(grep -nE '^[^#]*(^|[^[:alnum:]_-])(apt-get|apt|aptitude|dpkg)[[:space:]]' \
  "${builder_entrypoint}" | tr '\n' ' ' || true)"
if [[ -n "${entrypoint_package_commands}" ]]; then
  fail "the desktop package builder entrypoint runs a package manager: ${entrypoint_package_commands}"
fi

# make_deb_docker.sh hands the artifact it resolved to the image build, and no
# longer to the container.  Run it in a repository of its own against a
# stand-in docker that records what it is asked, for each target and kind of
# artifact, and hold the Dockerfile to the names it was given.
if ! command -v dpkg-deb >/dev/null || ! command -v git >/dev/null; then
  echo "deploy_test: SKIPPING desktop builder image checks (dpkg-deb or git unavailable)" >&2
else
  fixture_root="$(mktemp -d)"
  trap 'rm -rf "${fixture_root}"' EXIT
  runner_repo="${fixture_root}/repo"
  mkdir -p "${runner_repo}/scripts" "${runner_repo}/configs" "${runner_repo}/env/debian-package" \
    "${fixture_root}/bin" "${fixture_root}/home"
  cp "${SCRIPT_DIR}/make_deb_docker.sh" "${SCRIPT_DIR}/deepstream_artifact.sh" \
    "${SCRIPT_DIR}/remove_deb_dependencies.py" "${runner_repo}/scripts/"
  cat > "${runner_repo}/scripts/setup_pretrained_assets.py" <<'PYTHON'
#!/usr/bin/env python3
import os
import shutil

replacement = os.environ.get("DEEPSTREAM_TEST_REPLACE")
if replacement:
  target, source = replacement.split(":", 1)
  shutil.copyfile(source, target)
PYTHON
  chmod +x "${runner_repo}/scripts/setup_pretrained_assets.py"
  : > "${runner_repo}/configs/ds_hockey_app_config.yaml"
  : > "${runner_repo}/env/debian-package/Dockerfile"
  git -C "${runner_repo}" init -q
  git -C "${runner_repo}" add -A
  git -C "${runner_repo}" -c user.name=test -c user.email=test@example.invalid commit -q -m fixture
  # A build writes the image ID it was asked to; a run leaves the package and
  # installer the caller looks for afterwards.
  cat > "${fixture_root}/bin/docker" <<'DOCKER'
#!/usr/bin/env bash
set -euo pipefail
subcommand="$1"
shift
case "${subcommand}" in
  build)
    printf '%s\n' "$@" > "${DOCKER_TEST_RECORD}/build"
    while [[ $# -gt 0 ]]; do
      if [[ "$1" == --build-context ]]; then
        case "$2" in
          deepstream-artifact=*)
            context="${2#deepstream-artifact=}"
            test -f "${context}/deepstream.deb"
            test "$(find "${context}" -maxdepth 1 -type f | wc -l)" -eq 1
            sha256sum "${context}/deepstream.deb" > "${DOCKER_TEST_RECORD}/artifact-sha256"
            ;;
          hstream-scripts=*)
            context="${2#hstream-scripts=}"
            sha256sum "${context}/remove_deb_dependencies.py" > "${DOCKER_TEST_RECORD}/helper-sha256"
            ;;
        esac
      fi
      if [[ "$1" == --iidfile ]]; then printf 'sha256:image-of-this-build' > "$2"; fi
      shift
    done
    ;;
  volume) ;;
  run)
    printf '%s\n' "$@" > "${DOCKER_TEST_RECORD}/run"
    for argument in "$@"; do
      case "${argument}" in
        *:/output) output="${argument%:/output}" ;;
        PACKAGE_VERSION=*) version="${argument#PACKAGE_VERSION=}" ;;
      esac
    done
    : > "${output}/hstream_${version}_amd64.deb"
    printf '#!/bin/sh\n' > "${output}/install-hstream-deb"
    chmod +x "${output}/install-hstream-deb"
    ;;
  *) exit 1 ;;
esac
DOCKER
  chmod +x "${fixture_root}/bin/docker"
  make_deepstream_fixture "${fixture_root}/artifacts/deepstream-9.2_9.2.0-1_amd64.deb" \
    deepstream-9.2 9.2.0-1 amd64
  make_deepstream_fixture "${fixture_root}/artifacts/deepstream-9.2_9.2.0-1_ubuntu26.04_amd64.deb" \
    deepstream-9.2 9.2.0-1 amd64 runtime ubuntu26.04
  printf 'replacement package bytes\n' > "${fixture_root}/replacement.deb"
  artifact_dir="$(readlink -f "${fixture_root}/artifacts")"
  printf '*.deb\n' > "${artifact_dir}/.dockerignore"
  builder_dockerfile="${SCRIPT_DIR}/../env/debian-package/Dockerfile"
  while read -r target artifact relax; do
    rm -rf "${fixture_root}/record"
    mkdir -p "${fixture_root}/record"
    cp "${artifact_dir}/${artifact}" "${fixture_root}/original.deb"
    expected_artifact_sha256="$(sha256sum "${artifact_dir}/${artifact}" | awk '{ print $1 }')"
    if ! PATH="${fixture_root}/bin:${PATH}" HOME="${fixture_root}/home" SSH_AUTH_SOCK='' \
         HSTREAM_MODEL_CACHE_DIR="${fixture_root}/home/models" DOCKER_TEST_RECORD="${fixture_root}/record" \
         DEEPSTREAM_TEST_REPLACE="${artifact_dir}/${artifact}:${fixture_root}/replacement.deb" \
         bash "${runner_repo}/scripts/make_deb_docker.sh" --target-ubuntu="${target}" \
           --deepstream-deb="${artifact_dir}/${artifact}" --version=1.2.3 \
           --output-dir="${fixture_root}/out" > "${fixture_root}/runner.log" 2>&1; then
      cp "${fixture_root}/original.deb" "${artifact_dir}/${artifact}"
      fail "make_deb_docker.sh failed for Ubuntu ${target} with ${artifact}: $(tail -n 3 "${fixture_root}/runner.log" | tr '\n' ' ')"
    fi
    cp "${fixture_root}/original.deb" "${artifact_dir}/${artifact}"
    for expected in "DEEPSTREAM_DEB_NAME=deepstream.deb" "DEEPSTREAM_RELAX=${relax}"; do
      grep -qxF -- "${expected}" "${fixture_root}/record/build" \
        || fail "for Ubuntu ${target} and ${artifact} the builder image is not built with ${expected}"
    done
    actual_artifact_sha256="$(awk '{ print $1 }' "${fixture_root}/record/artifact-sha256")"
    expect_equal "${actual_artifact_sha256}" "${expected_artifact_sha256}" \
      "the image build receives the exact DeepStream artifact for Ubuntu ${target}"
    expected_helper_sha256="$(sha256sum "${runner_repo}/scripts/remove_deb_dependencies.py" | awk '{ print $1 }')"
    actual_helper_sha256="$(awk '{ print $1 }' "${fixture_root}/record/helper-sha256")"
    expect_equal "${actual_helper_sha256}" "${expected_helper_sha256}" \
      "the image build receives the frozen dependency helper for Ubuntu ${target}"
    source_mount="$(grep -E ':/source:ro$' "${fixture_root}/record/run" | tail -n 1)"
    source_snapshot="${source_mount%:/source:ro}"
    [[ -n "${source_snapshot}" && "${source_snapshot}" != "${source_mount}" ]] \
      || fail "the Ubuntu ${target} container has no immutable source mount"
    grep -qxF -- "hstream-scripts=${source_snapshot}/scripts" "${fixture_root}/record/build" \
      || fail "the Ubuntu ${target} image does not read its dependency helper from the immutable source snapshot"
    expect_equal "$(tail -n 1 "${fixture_root}/record/build")" "${source_snapshot}/env/debian-package" \
      "the Ubuntu ${target} image build context"
    if grep -qF -e "${artifact_dir}" -e /inputs/ "${fixture_root}/record/run"; then
      fail "for Ubuntu ${target} the container is still handed the DeepStream artifact"
    fi
    expect_equal "$(tail -n 1 "${fixture_root}/record/run")" sha256:image-of-this-build \
      "the image the Ubuntu ${target} container runs"
    grep -qE "^[[:space:]]*${relax}\)" "${builder_dockerfile}" \
      || fail "the builder Dockerfile has no case for DEEPSTREAM_RELAX=${relax}"
  done <<'CASES'
24.04 deepstream-9.2_9.2.0-1_amd64.deb none
26.04 deepstream-9.2_9.2.0-1_amd64.deb ubuntu24-and-cuda-minor
26.04 deepstream-9.2_9.2.0-1_ubuntu26.04_amd64.deb cuda-minor
CASES
  # The last build's names, read back from what docker was asked.
  while read -r context; do
    grep -qF -- "from=${context%%=*}," "${builder_dockerfile}" \
      || fail "the builder Dockerfile mounts nothing from the ${context%%=*} build context"
  done < <(grep -A1 -xF -- --build-context "${fixture_root}/record/build" | grep -vxF -e --build-context -e --)
  while read -r build_arg; do
    grep -qE "^ARG ${build_arg%%=*}(=|\$)" "${builder_dockerfile}" \
      || fail "the builder Dockerfile declares no ARG ${build_arg%%=*}"
  done < <(grep -A1 -xF -- --build-arg "${fixture_root}/record/build" | grep -vxF -e --build-arg -e --)
  rm -rf "${fixture_root}"
fi

for script in deploy.sh make_deb.sh make_deb_jetson.sh; do
  if output="$(JETSON_QT=invalid NODES=stubby bash "${SCRIPT_DIR}/${script}" 2>&1)"; then
    fail "${script} accepted an invalid JETSON_QT option"
  fi
  expect_equal "${output}" 'ERROR: JETSON_QT must be 0 or 1.' \
    "${script} rejects invalid Qt options before repository, SSH or package operations"
done

(
  NODE_TARGET[test]=desktop-test
  TARGET_DEB[desktop-test]=/test.deb
  TARGET_INSTALLER[desktop-test]=/installer
  PACKAGE_VERSION_NORMALIZED=1.2.3
  SSH_CONNECT_TIMEOUT=5
  deploy_desktop() { return 0; }
  query_installed_version() { echo "${installed_version}"; }
  ssh() {
    [[ "${*: -6}" == "test sudo -n /usr/bin/python3 -I /opt/hstream/scripts/restart_workflow_controllers.py" ]] || fail "incorrect restart invocation"
    invoked=1
    return "${restart_status}"
  }
  installed_version=old invoked=0 restart_status=0
  if deploy_node test; then fail "version mismatch accepted"; fi
  expect_equal "${invoked}" 0 "version mismatch skips restart"
  installed_version=1.2.3 restart_status=1
  if deploy_node test; then fail "failed restart accepted"; fi
  expect_equal "${NODE_RESULT[test]}" FAILED "failed restart marks node failed"
  restart_status=0 invoked=0
  deploy_node test
  expect_equal "${invoked}" 1 "verified package restarts running controllers"
  expect_equal "${NODE_RESULT[test]}" OK "verified restart completes deployment"
)

echo "deploy_test: PASS"
