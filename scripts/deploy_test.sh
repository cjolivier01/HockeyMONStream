#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/deploy.sh
source "${SCRIPT_DIR}/deploy.sh"

fail() {
  local pid
  # printf, not echo: a case that replaces echo with a stand-in still says why
  # it failed.
  printf 'FAIL: %s\n' "$*" >&2
  # A case that fails leaves none of this shell's jobs running, whatever the
  # functions under test would have done about them: each job that is left is
  # killed, with the process group it leads where it leads one.
  for pid in $(jobs -p); do
    kill -KILL -- "-${pid}" 2> /dev/null || kill -KILL "${pid}" 2> /dev/null || true
  done
  exit 1
}

expect_equal() {
  local actual="$1"
  local expected="$2"
  local label="$3"
  [[ "${actual}" == "${expected}" ]] || fail "${label}: expected '${expected}', got '${actual}'"
}

# Waits until a condition holds, a tenth of a second at a time, and gives up
# after ten seconds.
await() {
  local tries=0
  until "$@"; do
    if (( ++tries > 100 )); then return 1; fi
    sleep 0.1
  done
}
gone() { ! kill -0 "$1" 2>/dev/null; }
printed() { grep -qF -- "$1" "$2" 2>/dev/null; }
signal_number() {
  case "$1" in
    HUP) echo 1 ;;
    INT) echo 2 ;;
    PIPE) echo 13 ;;
    TERM) echo 15 ;;
  esac
}
# A shell cannot trap a signal that was ignored when it started, and passes
# that on to what it starts.  A test started in the background of a script has
# the interrupt ignored, one started under nohup the hangup.  The cases that
# send such a signal are skipped, and say so.
ignored_at_start="$(( 16#$(awk '$1 == "SigIgn:" { print $2 }' /proc/$$/status) ))"
ignored_among() {
  local signal
  for signal in "$@"; do
    if (( ignored_at_start >> ($(signal_number "${signal}") - 1) & 1 )); then
      echo "${signal}"
      return 0
    fi
  done
  return 1
}
# The termination is what the script ends a job with, and a job inherits what
# this test was started with.
if ignored_among TERM > /dev/null; then
  fail "this test was started with the termination ignored; its jobs would ignore the termination that ends them"
fi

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
    "${SCRIPT_DIR}/package_assets.sh" "${SCRIPT_DIR}/remove_deb_dependencies.py" "${runner_repo}/scripts/"
  cat > "${runner_repo}/scripts/setup_pretrained_assets.py" <<'PYTHON'
#!/usr/bin/env python3
import os
import shutil
import sys

record = os.environ.get("DOCKER_TEST_RECORD")
if record:
  with open(os.path.join(record, "prefetch"), "w") as asked:
    asked.write("\n".join(sys.argv[1:]) + "\n")
replacement = os.environ.get("DEEPSTREAM_TEST_REPLACE")
if replacement:
  target, source = replacement.split(":", 1)
  shutil.copyfile(source, target)
sys.exit(int(os.environ.get("DOCKER_TEST_PREFETCH_STATUS", "0")))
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
    previous=""
    for argument in "$@"; do
      case "${argument}" in
        *:/output) output="${argument%:/output}" ;;
        PACKAGE_VERSION=*) version="${argument#PACKAGE_VERSION=}" ;;
      esac
      # As docker does it: the container's ID goes to a file that is not there yet.
      if [[ "${previous}" == --cidfile ]]; then
        [[ ! -e "${argument}" ]]
        printf 'container-of-this-run' > "${argument}"
      fi
      previous="${argument}"
    done
    if [[ -n "${DOCKER_TEST_HOLD:-}" ]]; then
      # A build that is still running.  docker run passes the termination
      # that ends its caller on to the container, whose first process has no
      # handler for one, and stays for as long as the container does: here
      # until the container is removed, and for half a minute at most.
      trap '' TERM
      : > "${DOCKER_TEST_RECORD}/running"
      for _ in $(seq 300); do
        if [[ -e "${DOCKER_TEST_RECORD}/removed" ]]; then exit 137; fi
        sleep 0.1 || true
      done
      exit 1
    fi
    # A container that fails by itself.
    if [[ -n "${DOCKER_TEST_RUN_STATUS:-}" ]]; then exit "${DOCKER_TEST_RUN_STATUS}"; fi
    : > "${output}/hstream_${version}_amd64.deb"
    printf '#!/bin/sh\n' > "${output}/install-hstream-deb"
    chmod +x "${output}/install-hstream-deb"
    ;;
  rm)
    printf '%s\n' "$@" > "${DOCKER_TEST_RECORD}/removed"
    # A termination that reaches the build while it cleans up.
    if [[ -n "${DOCKER_TEST_RM_TERMINATES:-}" ]]; then
      kill -TERM "${PPID}"
      sleep 0.2
    fi
    exit "${DOCKER_TEST_RM_STATUS:-0}"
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
  # The model cache exists, as it does once anything was fetched into it.
  mkdir -p "${fixture_root}/home/models"
  model_cache="$(readlink -f "${fixture_root}/home/models")"
  # The four temporary paths of the last build, as docker was told them: the
  # file for the image's ID, the context with the DeepStream artifact, the
  # source snapshot, and the directory of the file for the container's ID.
  build_temporaries() {
    grep -A1 -xF -- --iidfile "${fixture_root}/record/build" | tail -n 1
    sed -n 's/^deepstream-artifact=//p' "${fixture_root}/record/build"
    sed -n 's#:/source:ro$##p' "${fixture_root}/record/run"
    dirname "$(grep -A1 -xF -- --cidfile "${fixture_root}/record/run" | tail -n 1)"
  }
  left_of() {
    local path
    for path in "$@"; do
      if [[ -e "${path}" ]]; then printf '%s\n' "${path}"; fi
    done
  }
  # The builds make their temporary paths in a directory of this fixture.
  mkdir -p "${fixture_root}/tmp"
  while read -r target artifact relax; do
    rm -rf "${fixture_root}/record"
    mkdir -p "${fixture_root}/record"
    cp "${artifact_dir}/${artifact}" "${fixture_root}/original.deb"
    expected_artifact_sha256="$(sha256sum "${artifact_dir}/${artifact}" | awk '{ print $1 }')"
    if ! PATH="${fixture_root}/bin:${PATH}" HOME="${fixture_root}/home" SSH_AUTH_SOCK='' TMPDIR="${fixture_root}/tmp" \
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
    # The builder fills the model cache, where this host can, and mounts the
    # cache it filled.
    if python3 -c "import yaml" >/dev/null 2>&1; then
      expect_equal "$(cat "${fixture_root}/record/prefetch")" "--redistributable-only
--model-cache-dir=${fixture_root}/home/models
${runner_repo}/configs/ds_hockey_app_config.yaml" "what the Ubuntu ${target} build asks the asset setup for"
    else
      echo "deploy_test: SKIPPING what the Ubuntu ${target} build asks the asset setup for (no PyYAML here)" >&2
    fi
    grep -qxF -- "${model_cache}:/root/.hstream/models:ro" "${fixture_root}/record/run" \
      || fail "the Ubuntu ${target} container is not given the model cache the build filled"
    grep -qxF -- --cidfile "${fixture_root}/record/run" \
      || fail "the Ubuntu ${target} container's ID is written nowhere, so an ended build could not end it"
    mapfile -t temporaries < <(build_temporaries)
    expect_equal "${#temporaries[@]}" 4 "the number of temporary paths of the Ubuntu ${target} build"
    expect_equal "$(left_of "${temporaries[@]}")" "" "what the Ubuntu ${target} build left of its temporary paths"
    expect_equal "$(ls -A "${fixture_root}/tmp")" "" "what the Ubuntu ${target} build left in the temporary directory"
    [[ ! -e "${fixture_root}/record/removed" ]] \
      || fail "the Ubuntu ${target} build removed a container that had ended by itself"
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

  # The builder with this fixture's stand-ins: run_builder [NAME=VALUE...].
  run_builder() {
    env PATH="${fixture_root}/bin:${PATH}" HOME="${fixture_root}/home" SSH_AUTH_SOCK='' TMPDIR="${fixture_root}/tmp" \
      HSTREAM_MODEL_CACHE_DIR="${fixture_root}/home/models" DOCKER_TEST_RECORD="${fixture_root}/record" "$@" \
      bash "${runner_repo}/scripts/make_deb_docker.sh" --target-ubuntu=24.04 \
        --deepstream-deb="${artifact_dir}/deepstream-9.2_9.2.0-1_amd64.deb" --version=1.2.3 \
        --output-dir="${fixture_root}/out"
  }

  # A build that is ended while its container runs ends the container: docker
  # run alone would leave it building.  Run the build as the job a deployment
  # makes of it, with a stand-in container that stays until it is removed, and
  # stop the job.
  rm -rf "${fixture_root}/record"
  mkdir -p "${fixture_root}/record"
  held_build() { run_builder DOCKER_TEST_HOLD=1; }
  TMPDIR="${fixture_root}/tmp" start_job "a package build" held_build
  if ! await test -e "${fixture_root}/record/running"; then
    held_log="$(tail -n 3 "${JOB_DIR}/0.log" | tr '\n' ' ')"
    fail "the held package build never started its container: ${held_log}"
  fi
  mapfile -t temporaries < <(build_temporaries)
  expect_equal "${#temporaries[@]}:$(left_of "${temporaries[@]}" | wc -l)" "4:4" \
    "the temporary paths of a package build while its container runs"
  stop_jobs
  await test -e "${fixture_root}/record/removed" \
    || fail "a package build that was ended left its container running"
  expect_equal "$(cat "${fixture_root}/record/removed")" "-f
container-of-this-run" "how an ended package build ends its container"
  nothing_left() { [[ -z "$(left_of "${temporaries[@]}")" ]]; }
  await nothing_left \
    || fail "an ended package build kept temporary paths: $(left_of "${temporaries[@]}" | tr '\n' ' ')"
  expect_equal "$(ls -A "${fixture_root}/tmp")" "" "what an ended package build left in the temporary directory"

  # A container that fails by itself fails the build, and the temporary paths
  # go even where the removal of the container fails.
  rm -rf "${fixture_root}/record"
  mkdir -p "${fixture_root}/record"
  if run_builder DOCKER_TEST_RUN_STATUS=3 DOCKER_TEST_RM_STATUS=1 > "${fixture_root}/runner.log" 2>&1; then
    fail "a build whose container failed was reported as done"
  fi
  mapfile -t temporaries < <(build_temporaries)
  expect_equal "${#temporaries[@]}" 4 "the number of temporary paths of a build whose container failed"
  expect_equal "$(left_of "${temporaries[@]}")" "" "what a build whose container failed left of its temporary paths"
  expect_equal "$(ls -A "${fixture_root}/tmp")" "" "what a build whose container failed left in the temporary directory"
  expect_equal "$(cat "${fixture_root}/record/removed")" "-f
container-of-this-run" "the container a failed build asks to have removed"

  # A termination does not end the build's shell while it cleans up.  A second
  # signal, or the termination of the build arriving after its command has
  # died of the same one, would end the shell on the spot: the stand-in for
  # docker sends the build a termination from the removal of the container,
  # and the paths still go.  The cleanup ignores the hangup, the interrupt and
  # the broken pipe as well, which is held as it is written.  The removal
  # itself is not held here: the stand-in is a shell script, which keeps the
  # signals it inherits ignored, and the Docker client does not.
  expect_equal "$(sed -n '/^cleanup_snapshot() {$/,/^}$/p' "${SCRIPT_DIR}/make_deb_docker.sh" \
    | grep -v '^[[:space:]]*#' | sed -n '2p')" '  trap "" HUP INT TERM PIPE' "what the builder's cleanup does first"
  rm -rf "${fixture_root}/record"
  mkdir -p "${fixture_root}/record"
  if run_builder DOCKER_TEST_RUN_STATUS=3 DOCKER_TEST_RM_TERMINATES=1 > "${fixture_root}/runner.log" 2>&1; then
    fail "a build that was terminated during its cleanup was reported as done"
  fi
  mapfile -t temporaries < <(build_temporaries)
  expect_equal "${#temporaries[@]}" 4 "the number of temporary paths of a build that is terminated during its cleanup"
  expect_equal "$(left_of "${temporaries[@]}")" "" \
    "what a build that was terminated during its cleanup left of its temporary paths"
  expect_equal "$(ls -A "${fixture_root}/tmp")" "" \
    "what a build that was terminated during its cleanup left in the temporary directory"

  # A prefetch that fails fails the build before docker is asked for anything.
  if python3 -c "import yaml" >/dev/null 2>&1; then
    rm -rf "${fixture_root}/record"
    mkdir -p "${fixture_root}/record"
    if run_builder DOCKER_TEST_PREFETCH_STATUS=3 > "${fixture_root}/runner.log" 2>&1; then
      fail "a build whose pretrained assets could not be fetched was reported as done"
    fi
    [[ ! -e "${fixture_root}/record/build" && ! -e "${fixture_root}/record/run" ]] \
      || fail "docker was asked to build without the pretrained assets"
  else
    echo "deploy_test: SKIPPING the build whose prefetch fails (no PyYAML here)" >&2
  fi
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

# The model cache is filled by one function for the desktop package builder
# and for a deployment (scripts/package_assets.sh).  Stand-ins for the asset
# setup and for python3 record what is asked and answer as each case says.
assets_root="$(mktemp -d)"
trap 'rm -rf "${assets_root}"' EXIT
mkdir -p "${assets_root}/scripts" "${assets_root}/bin"
cat > "${assets_root}/scripts/setup_pretrained_assets.py" <<'SETUP'
#!/usr/bin/env bash
printf '%s\n' "$@" > "$(dirname "$0")/../asked"
exit "${ASSETS_TEST_SETUP_STATUS:-0}"
SETUP
printf '#!/usr/bin/env bash\nexit "${ASSETS_TEST_PYTHON_STATUS:-0}"\n' > "${assets_root}/bin/python3"
chmod +x "${assets_root}/scripts/setup_pretrained_assets.py" "${assets_root}/bin/python3"
prefetch_in_fixture() {
  TOPDIR="${assets_root}" HSTREAM_MODEL_CACHE_DIR=/cache/of/models PATH="${assets_root}/bin:${PATH}" \
    prefetch_package_assets tester
}
expect_equal "$(prefetch_in_fixture)" \
  "[tester] Prefetching package-owned pretrained assets into /cache/of/models..." "what a prefetch says"
expect_equal "$(cat "${assets_root}/asked")" "--redistributable-only
--model-cache-dir=/cache/of/models
${assets_root}/configs/ds_hockey_app_config.yaml" "what a prefetch asks the asset setup for"
if ASSETS_TEST_SETUP_STATUS=3 prefetch_in_fixture > /dev/null; then
  fail "a prefetch that could not fetch an asset was reported as done"
fi
# Without PyYAML the setup cannot run: the prefetch is skipped, and says so,
# because make_deb.sh still checks the assets later.
rm -f "${assets_root}/asked"
ASSETS_TEST_PYTHON_STATUS=1 prefetch_in_fixture > /dev/null 2> "${assets_root}/skipped" \
  || fail "a host without PyYAML fails the prefetch instead of skipping it"
[[ ! -e "${assets_root}/asked" ]] || fail "the asset setup was run on a host without PyYAML"
grep -q 'WARNING: python3 with PyYAML is unavailable' "${assets_root}/skipped" \
  || fail "a skipped prefetch was not announced"
expect_equal "$(HOME=/home/tester HSTREAM_MODEL_CACHE_DIR='' package_model_cache_dir)" \
  /home/tester/.hstream/models "the model cache of a user who names none"
rm -rf "${assets_root}"
trap - EXIT

# Package builds on different machines and installations on different nodes run
# at the same time, as jobs.  What follows runs the job functions against
# stand-ins that wait for one another, so that a case passes only when its
# jobs really overlap, and gives up after ten seconds where they do not.
jobs_root="$(mktemp -d)"
trap 'stop_jobs; rm -rf "${jobs_root}"' EXIT
OPERATION=deploy
# The jobs keep their output under TMPDIR.  Here that is a directory of this
# test's own, so that what a case leaves there is seen at the end.
saved_tmpdir="${TMPDIR-}"
mkdir "${jobs_root}/tmp"
export TMPDIR="${jobs_root}/tmp"
stopped() { [[ "$(awk '{ print $3 }' "/proc/$1/stat" 2>/dev/null)" == T ]]; }
# Ends what a case found still running, then fails.
fail_and_end() {
  local message="$1"
  shift
  kill -TERM -- "$@" 2> /dev/null || true
  fail "${message}"
}

# finish_jobs returns once its jobs have ended.  Which have not, it reads off
# bash's list, and a job that has ended and was not waited for is not on it.
# The shell that runs it here is one of its own, so that a finish_jobs that
# waits for ever is told within ten seconds.
ended_soon_job() { echo "the line of a job that ends at once"; }
(
  start_job "a job that ends at once" ended_soon_job
  finish_jobs > "${jobs_root}/output"
  clear_jobs
  : > "${jobs_root}/returned"
) &
waiting_shell=$!
await test -e "${jobs_root}/returned" \
  || fail_and_end "finish_jobs had not returned ten seconds after its job had ended" "${waiting_shell}"
wait "${waiting_shell}" || fail "the shell that ran finish_jobs for a job that ends at once failed"
expect_equal "$(cat "${jobs_root}/output")" "the line of a job that ends at once" "the output of a job that ends at once"

# Each of two jobs ends only once the other has started.  Their output comes
# out in the order they were started, whichever ends first; the line that
# announces a job that ended early is a case of its own below.
meet() {
  : > "${jobs_root}/$1.started"
  if ! await test -e "${jobs_root}/$2.started"; then
    echo "$1 never met $2"
    return 1
  fi
  echo "$1 met $2"
}
start_job "job one" meet one two
case "${JOB_DIR}" in
  "${TMPDIR}"/hstream-deploy-jobs.*) ;;
  *) fail "the jobs' directory is not under TMPDIR: ${JOB_DIR}" ;;
esac
start_job "job two" meet two one
finish_jobs > "${jobs_root}/output"
expect_equal "$(grep -v 'its output follows in turn' "${jobs_root}/output")" "one met two
two met one" "two jobs run at the same time and are shown in the order they were started"
expect_equal "${JOB_STATUS[0]}:${JOB_STATUS[1]}" "0:0" "the status of two jobs that succeeded"
jobs_dir="${JOB_DIR}"
clear_jobs
expect_equal "${#JOB_PIDS[@]}:${JOB_DIR}" "0:" "finished jobs are forgotten"
[[ ! -e "${jobs_dir}" ]] || fail "the jobs' output outlived them: ${jobs_dir}"

# start_job turns job control on for its one fork and off again, in the script
# and in the job.  Left on in the script, each command of the script would get
# a process group of its own, and the terminal's interrupt would go to that
# command alone.  Left on in a job, a script the job runs with SHELLOPTS
# exported would put what it starts into other groups than the job's.
show_options() { echo "$-"; }
start_job "a job that shows its options" show_options
case "$-" in
  *m*) fail "start_job left job control on in the script" ;;
esac
finish_jobs > "${jobs_root}/output"
case "$(cat "${jobs_root}/output")" in
  *m*) fail "job control is on in a job: $(cat "${jobs_root}/output")" ;;
esac
clear_jobs

# A job that ends before its turn is announced at once, and once, and its
# output still follows the output of the job started before it.  The second
# job waits for the first one's first line to be printed, and the first job
# for the announcement, so the four lines can come in one order only.  The
# first job then runs on for half a second, in which a job that was announced
# again would be seen.
slow_first() {
  echo "first job's first line"
  if ! await printed 'Second job has FAILED' "${jobs_root}/output"; then
    echo "the second job was never announced"
    return 1
  fi
  sleep 0.5
  echo "first job's last line"
}
quick_second() {
  await printed "first job's first line" "${jobs_root}/output" || return 4
  echo "second job's line"
  return 3
}
: > "${jobs_root}/output"
start_job "first job" slow_first
start_job "second job" quick_second
finish_jobs > "${jobs_root}/output"
expect_equal "$(cat "${jobs_root}/output")" "first job's first line
[deploy] Second job has FAILED; its output follows in turn.
first job's last line
second job's line" "a job that ends before its turn is announced, and shown in its turn"
expect_equal "${JOB_STATUS[0]}:${JOB_STATUS[1]}" "0:3" "the status of a job that failed beside one that succeeded"
clear_jobs

# The same for a job that succeeded.
quick_second() {
  await printed "first job's first line" "${jobs_root}/output" || return 4
  echo "second job's line"
}
slow_first() {
  echo "first job's first line"
  await printed 'Second job has finished' "${jobs_root}/output" || return 1
}
: > "${jobs_root}/output"
start_job "first job" slow_first
start_job "second job" quick_second
finish_jobs > "${jobs_root}/output"
expect_equal "$(cat "${jobs_root}/output")" "first job's first line
[deploy] Second job has finished; its output follows in turn.
second job's line" "a job that succeeds before its turn is announced as finished"
clear_jobs

# Announcements start a line of their own where the job whose turn it is has
# not finished a line, the second of two without a line left empty before it;
# and output that does not end its last line does not run into the next job's.
# The third job ends only once the second has been announced, and the first
# only once the third has.
unfinished_first() {
  printf "first job's unfinished line"
  await printed 'Third job has finished' "${jobs_root}/output" || return 1
  printf ", and its end without a line end"
}
quick_second() {
  await printed "first job's unfinished line" "${jobs_root}/output" || return 4
  echo "second job's line"
}
late_third() {
  await printed 'Second job has finished' "${jobs_root}/output" || return 4
  echo "third job's line"
}
: > "${jobs_root}/output"
start_job "first job" unfinished_first
start_job "second job" quick_second
start_job "third job" late_third
finish_jobs > "${jobs_root}/output"
expect_equal "$(cat "${jobs_root}/output")" "first job's unfinished line
[deploy] Second job has finished; its output follows in turn.
[deploy] Third job has finished; its output follows in turn.
, and its end without a line end
second job's line
third job's line" "what is printed around a line that a job left unfinished"
clear_jobs

# The line a job is announced on is decided by what the script has printed,
# not by what the job in turn has written since.  The stand-in for cat takes
# the script through this, step by step:
# - after a read that found nothing, it lets the second job end and the first
#   one write the first half of a line, and waits for both: the next pass
#   finds the second job ended and reads that half;
# - after that half is printed, and before the script looks at how it ended,
#   it lets the first job finish its line.
# The announcement then follows a half line on the screen and a whole line in
# the job's file, and it has to start a line of its own.
halves_first() {
  await test -e "${jobs_root}/go" || return 1
  printf "first half"
  await test -e "${jobs_root}/first-half-printed" || return 1
  echo ", second half"
  : > "${jobs_root}/second-half-written"
  await printed 'Second job has finished' "${jobs_root}/output" || return 1
}
quick_second() {
  await test -e "${jobs_root}/go" || return 4
  echo "second job's line"
}
(
  second_ended_and_first_wrote() {
    ! builtin kill -0 "${JOB_PIDS[1]}" 2> /dev/null && [[ -s "${JOB_DIR}/0.log" ]]
  }
  cat() {
    command cat "$@"
    if [[ "$#" -eq 0 && ! -e "${jobs_root}/go" ]]; then
      # The read of what is new, which has no argument.
      : > "${jobs_root}/go"
      await second_ended_and_first_wrote
    elif [[ "$#" -eq 1 && ! -e "${jobs_root}/first-half-printed" ]] && grep -q "first half" "$1"; then
      # The printing of what was read.
      : > "${jobs_root}/first-half-printed"
      await test -e "${jobs_root}/second-half-written"
    fi
  }
  : > "${jobs_root}/output"
  start_job "first job" halves_first
  start_job "second job" quick_second
  finish_jobs > "${jobs_root}/output"
  expect_equal "$(command cat "${jobs_root}/output")" "first half
[deploy] Second job has finished; its output follows in turn.
, second half
second job's line" "an announcement when the job in turn has just finished its line"
  clear_jobs
)
rm -f "${jobs_root}/go"

# A job that writes nothing adds nothing, not an empty line either: neither
# at the start nor after a job that left its line unfinished.  Whether the
# later jobs are announced depends on when they end, so those lines are left
# out.
silent_job() { :; }
one_line_job() { echo "the only line"; }
unfinished_job() { printf "a line without its end"; }
start_job "a job that writes nothing" silent_job
start_job "a job that leaves its line unfinished" unfinished_job
start_job "another job that writes nothing" silent_job
start_job "a job that writes a line" one_line_job
finish_jobs > "${jobs_root}/output"
expect_equal "$(grep -v 'its output follows in turn' "${jobs_root}/output"; echo end)" "a line without its end
the only line
end" "what jobs that write nothing add"
clear_jobs

# An announcement is for a job that ends while the script follows the output
# of another.  Jobs that had all ended before the script looked get none: the
# output of each follows at once.
quick_job() { echo "the line of job $1"; }
all_ended() { list_running_jobs && [[ -z "${RUNNING_JOBS}" ]]; }
start_job "the first quick job" quick_job 1
start_job "the second quick job" quick_job 2
start_job "the third quick job" quick_job 3
await all_ended || fail "three jobs that print one line each did not end"
finish_jobs > "${jobs_root}/output"
expect_equal "$(cat "${jobs_root}/output")" "the line of job 1
the line of job 2
the line of job 3" "what is printed for jobs that had all ended"
clear_jobs

# Between two looks at a job that has not ended the script pauses; without
# the pause it would spend a whole build asking for its jobs.  The job here
# ends once the script has paused, and the stand-in for sleep notes how long
# each pause was asked to be.  The script waits for the pause: the stand-in
# for jobs notes a look at the jobs that comes while a pause still runs.
paused_job() {
  local tries=0
  until [[ -s "${jobs_root}/pauses" ]]; do
    if (( ++tries > 100 )); then return 1; fi
    command sleep 0.1
  done
}
(
  sleep() {
    printf '%s\n' "$*" >> "${jobs_root}/pauses"
    : > "${jobs_root}/pausing"
    command sleep "$@"
    command rm -f "${jobs_root}/pausing"
  }
  jobs() {
    if [[ -e "${jobs_root}/pausing" ]]; then : > "${jobs_root}/looked-while-pausing"; fi
    builtin jobs "$@"
  }
  start_job "a job that waits for the script to pause" paused_job
  finish_jobs > /dev/null
  expect_equal "${JOB_STATUS[0]}" 0 "the status of a job that ends once the script has paused"
  expect_equal "$(sort -u "${jobs_root}/pauses")" "0.2" "how long the script pauses between two looks at its jobs"
  [[ ! -e "${jobs_root}/looked-while-pausing" ]] \
    || fail "the script looked at its jobs again while the pause before that look still ran"
  clear_jobs
)

# What a job writes just before it ends is printed: the script asks whether a
# job has ended before it reads the job's output, and not after.  The stand-in
# for cat lets the job write its last line and end right after the first read.
last_words() {
  echo "first words"
  await test -e "${jobs_root}/read-once" || return 1
  echo "last words"
}
(
  cat() {
    command cat "$@"
    if [[ ! -e "${jobs_root}/read-once" ]]; then
      : > "${jobs_root}/read-once"
      await gone "${JOB_PIDS[0]}"
    fi
  }
  start_job "a job with last words" last_words
  finish_jobs > "${jobs_root}/output"
  expect_equal "$(command cat "${jobs_root}/output")" "first words
last words" "what a job wrote just before it ended"
  clear_jobs
)

# What a job writes to its standard error is shown with the rest, where it
# was written.
two_streams() {
  echo "first, to standard output"
  echo "second, to standard error" >&2
  echo "third, to standard output"
}
start_job "a job that complains" two_streams
finish_jobs > "${jobs_root}/output" 2> "${jobs_root}/complaint"
expect_equal "$(cat "${jobs_root}/output")" "first, to standard output
second, to standard error
third, to standard output" "the two streams of a job"
expect_equal "$(cat "${jobs_root}/complaint")" "" "what a job's standard error adds to the script's"
clear_jobs

# A job's output is a regular file.  A script of a job that opened its own
# output again by name, with a redirection or with a program such as tee,
# would cut off what the job had written.  The shell scripts a job runs on
# this machine write to a descriptor: none of them names a standard stream at
# all.
for script in deploy.sh deepstream_artifact.sh package_assets.sh make_deb_docker.sh make_deb_jetson.sh; do
  if named="$(grep -nE '/dev/(stdin|stdout|stderr|fd/)|/proc/[^[:space:]]*/fd/' "${SCRIPT_DIR}/${script}")"; then
    fail "${script} names a standard stream; opened by that name, a job's output is cut off: ${named}"
  fi
done

# While it has jobs the script uses no command substitution and no process
# substitution, and runs no continue and no break.  In the child of a
# substitution bash passes a hangup on to every job, and bash 5.2 does not run
# a trap that is pending when it reads one; and bash drops a trapped signal
# that arrives while it runs a continue or a break.  The code that runs then
# is held to both rules as it is written: the three functions the script
# calls while it has jobs with every function of its own that one of them
# calls, and the two functions that start jobs, from the loop that starts
# them on.
# Two substitutions stay: start_job makes the jobs' directory with one, before
# the first job, and stop_jobs reads a list with one that it could not write.
#
# The functions are read from deploy.sh and the two scripts it sources, where
# each is written as NAME() { on a line of its own and ends with } on one, its
# name made of letters, digits and underscores.  The third line below is of
# the script a node is sent, which reads the node's own file.
job_sources=("${SCRIPT_DIR}/deploy.sh" "${SCRIPT_DIR}/deepstream_artifact.sh" "${SCRIPT_DIR}/package_assets.sh")
expect_equal "$(grep -hE '^[[:space:]]*(source|\.)[[:space:]]' "${job_sources[@]}")" \
  'source "${TOPDIR}/scripts/deepstream_artifact.sh"
source "${TOPDIR}/scripts/package_assets.sh"
. /etc/os-release' "the scripts that deploy.sh and the two scripts it sources read"
if unread="$(grep -nE '^[[:space:]]*(function[[:space:]]|[^[:space:]#=()]+[[:space:]]*\(\))' "${job_sources[@]}" \
  | grep -vE '^[^:]+:[0-9]+:[A-Za-z_][A-Za-z0-9_]*\(\) \{$')"; then
  fail "a function is written in a form this test does not read: ${unread}"
fi
function_text() {
  cat "${job_sources[@]}" | sed -n "/^$1() {\$/,/^}\$/p" | grep -v '^[[:space:]]*#'
}
substitutions_of() { grep -E '\$\(|`|[<>]\(' | sed 's/^[[:space:]]*//' || true; }
jumps_of() { grep -wE 'continue|break' | sed 's/^[[:space:]]*//' || true; }
script_functions="$(cat "${job_sources[@]}" | sed -n 's/^\([A-Za-z_][A-Za-z0-9_]*\)() {$/\1/p' | LC_ALL=C sort -u)"
while_jobs_run="start_job finish_jobs stop_jobs"
looked_through=""
until [[ "${looked_through}" == "${while_jobs_run}" ]]; do
  looked_through="${while_jobs_run}"
  for function in ${looked_through}; do
    [[ -n "$(function_text "${function}")" ]] || fail "deploy.sh has no function ${function}"
    while read -r called; do
      if [[ " ${while_jobs_run} " != *" ${called} "* ]]; then while_jobs_run+=" ${called}"; fi
    done < <(function_text "${function}" | grep -ow '[A-Za-z_][A-Za-z0-9_]*' | LC_ALL=C sort -u \
      | LC_ALL=C comm -12 - <(printf '%s\n' "${script_functions}"))
  done
done
expect_equal "$(tr ' ' '\n' <<< "${while_jobs_run}" | LC_ALL=C sort | tr '\n' ' ')" \
  "abandon_jobs clear_jobs end_job finish_jobs job_ended list_running_jobs proc_is_there start_job stop_jobs " \
  "the functions that run in the script while it has jobs"
for function in ${while_jobs_run}; do
  case "${function}" in
    start_job) allowed='JOB_DIR="$(mktemp -d "${TMPDIR:-/tmp}/hstream-deploy-jobs.XXXXXX")" || return 1' ;;
    stop_jobs) allowed='for pid in $(jobs -pr); do' ;;
    *) allowed="" ;;
  esac
  expect_equal "$(function_text "${function}" | substitutions_of)" "${allowed}" \
    "the command and process substitutions of ${function}"
  expect_equal "$(function_text "${function}" | jumps_of)" "" "the continue and break statements of ${function}"
done
# stop_jobs ends a command the script runs beside itself through bash, by the
# word its command begins with.  The words it names are those of the commands
# finish_jobs starts that way, each on a line that ends with an ampersand.
beside_commands="$(function_text finish_jobs | sed -n 's/^[[:space:]]*\([a-z]*\) .* &$/%\1/p' | LC_ALL=C sort -u)"
expect_equal "$(tr '\n' ' ' <<< "${beside_commands}")" "%cat %sleep %tail " \
  "the commands finish_jobs runs beside itself"
expect_equal "$(function_text stop_jobs | grep '%')" '  kill -TERM %cat %tail %sleep 2> /dev/null || true
  kill -CONT %cat %tail %sleep 2> /dev/null || true' "how stop_jobs ends a command the script runs beside itself"
for function in build_packages deploy_nodes; do
  # From the line before the first start_job, which opens the loop that starts
  # the jobs, to the end of the function.
  with_jobs="$(function_text "${function}" | awk '
    started { print; next }
    /start_job / { if (previous !~ /^[[:space:]]*for .*; do$/) exit 3; print previous; print; started = 1; next }
    { previous = $0 }
    END { if (!started) exit 4 }')" \
    || fail "deploy.sh's ${function} does not start its jobs in a loop of their own"
  [[ "${with_jobs}" == *finish_jobs* ]] || fail "deploy.sh's ${function} does not finish the jobs it starts"
  expect_equal "$(substitutions_of <<< "${with_jobs}")" "" \
    "the command and process substitutions of ${function} from its first job on"
  expect_equal "$(jumps_of <<< "${with_jobs}")" "" \
    "the continue and break statements of ${function} from its first job on"
done

# A job is given no input: in a process group of its own, a read from the
# terminal would stop it.
read_job() {
  local line
  if read -r line; then echo "read: ${line}"; else echo "nothing to read"; fi
}
echo "a line for the script" > "${jobs_root}/input"
start_job "a job that reads" read_job < "${jobs_root}/input"
finish_jobs > "${jobs_root}/output"
expect_equal "$(cat "${jobs_root}/output")" "nothing to read" "what a job reads of the script's input"
clear_jobs

# What a job found comes back through a file, whatever it holds, and a job
# that was ended before it could say leaves nothing that reads as a result.
save_fields "${jobs_root}/fields" "" "two words" $'a line\nand another'
load_fields "${jobs_root}/fields" 3 || fail "three saved fields were not read back as three"
expect_equal "${FIELDS[0]}|${FIELDS[1]}|${FIELDS[2]}" $'|two words|a line\nand another' \
  "saved fields are read back as they were written"
if load_fields "${jobs_root}/fields" 2; then fail "three fields were read as a record of two"; fi
if load_fields "${jobs_root}/no-such-record" 3 2> "${jobs_root}/complaint"; then
  fail "a missing record was read"
fi
expect_equal "$(cat "${jobs_root}/complaint")" "" "what is said about a job that left no record"
[[ ! -e "${jobs_root}/fields.partial" ]] || fail "a saved record left the file it was written through"
# The record takes its name in one step, after it is written: a job that is
# ended before that step has left no record.
(
  mv() { return 1; }
  if save_fields "${jobs_root}/ended-early" one two three; then fail "a record that got no name was reported as saved"; fi
  if load_fields "${jobs_root}/ended-early" 3; then fail "a record that was never finished was read"; fi
)

# stop_jobs ends a job with everything it started: here a script, and the
# sleep that script started.
tree_job() {
  bash -c 'echo "$$" > "$1/tree.script"; sleep 300 & echo "$!" > "$1/tree.sleep"; wait' _ "${jobs_root}"
}
start_job "a job with children" tree_job
await test -s "${jobs_root}/tree.sleep" || fail "the job's children never started"
tree_leader="${JOB_PIDS[0]}"
tree_script="$(cat "${jobs_root}/tree.script")"
tree_sleep="$(cat "${jobs_root}/tree.sleep")"
expect_equal "$(ps -o pgid= -p "${tree_leader}" | tr -d ' ')" "${tree_leader}" \
  "the process group a job leads"
expect_equal "$(ps -o pgid= -p "${tree_sleep}" | tr -d ' ')" "${tree_leader}" \
  "the process group of what a job started"
jobs_dir="${JOB_DIR}"
stop_jobs
for tree_pid in "${tree_leader}" "${tree_script}" "${tree_sleep}"; do
  await gone "${tree_pid}" || fail "process ${tree_pid} of a stopped job is still running"
done
expect_equal "${#JOB_PIDS[@]}:${JOB_DIR}" "0:" "stopped jobs are forgotten"
[[ ! -e "${jobs_dir}" ]] || fail "the output of stopped jobs was kept: ${jobs_dir}"
rm -f "${jobs_root}"/tree.*

# stop_jobs goes by bash's own list of jobs.  So it ends a job that the script
# has not noted yet, as when a signal arrives between the job's fork and the
# next command.
start_job "a job with children" tree_job
await test -s "${jobs_root}/tree.sleep" || fail "the job's children never started"
tree_leader="${JOB_PIDS[0]}"
tree_sleep="$(cat "${jobs_root}/tree.sleep")"
JOB_PIDS=() JOB_LABELS=() JOB_STATUS=()
stop_jobs
for tree_pid in "${tree_leader}" "${tree_sleep}"; do
  await gone "${tree_pid}" || fail "process ${tree_pid} of a job the script had not noted is still running"
done
rm -f "${jobs_root}"/tree.*

# Where the list cannot be written to a file, the jobs are ended all the same.
start_job "a job with children" tree_job
await test -s "${jobs_root}/tree.sleep" || fail "the job's children never started"
tree_leader="${JOB_PIDS[0]}"
tree_sleep="$(cat "${jobs_root}/tree.sleep")"
jobs_dir="${JOB_DIR}"
JOB_DIR="${jobs_root}/no-such-directory"
stop_jobs
for tree_pid in "${tree_leader}" "${tree_sleep}"; do
  await gone "${tree_pid}" || fail "process ${tree_pid} of a job whose list could not be written is still running"
done
rm -rf "${jobs_dir}" "${jobs_root}"/tree.*

# While finish_jobs prints, a list it cannot write is the end: the jobs are
# ended and the script with them, at once.  The job here removes the jobs'
# directory and would go on for half a minute.  finish_jobs ends the shell it
# runs in, so it runs in one of its own, which also starts the job.
vandal_job() {
  # Once the script has listed its jobs it has this job's output open.  It
  # makes files in the directory at every look, so one removal can find the
  # directory not empty.
  await test -e "${JOB_DIR}/running" || return 1
  until rm -rf "${JOB_DIR}" 2> /dev/null; do :; done
  sleep 30 &
  echo "$!" > "${jobs_root}/vandal.sleep"
  wait
}
vandal_start="${SECONDS}"
vandal_status=0
(
  start_job "a job that removes the jobs' directory" vandal_job
  echo "${JOB_PIDS[0]} ${JOB_DIR}" > "${jobs_root}/vandal.job"
  finish_jobs > /dev/null 2> "${jobs_root}/vandal.complaint"
  echo "finish_jobs returned $?" >> "${jobs_root}/vandal.complaint"
) || vandal_status=$?
read -r vandal_leader vandal_directory < "${jobs_root}/vandal.job"
expect_equal "${vandal_status}" 1 "the exit status of a script whose jobs' directory is gone"
# Which of its files the script misses first depends on where the removal
# finds it; it says so last.
case "$(tail -n 1 "${jobs_root}/vandal.complaint")" in
  "[deploy] ERROR: "*" in ${vandal_directory}; the jobs were ended.") ;;
  *) fail "what a script says whose jobs' directory is gone: $(tr '\n' ' ' < "${jobs_root}/vandal.complaint")" ;;
esac
if (( SECONDS - vandal_start > 10 )); then
  fail "finish_jobs waited for a job to end by itself when it could not list the jobs"
fi
await gone "${vandal_leader}" || fail_and_end "a job outlived a script that could not list its jobs" "-${vandal_leader}"
if [[ -s "${jobs_root}/vandal.sleep" ]]; then
  await gone "$(cat "${jobs_root}/vandal.sleep")" \
    || fail_and_end "what a job started outlived a script that could not list its jobs" "$(cat "${jobs_root}/vandal.sleep")"
fi

# A list that cannot be written is told from an empty one also where the file
# can be opened and the write fails, as on a full disk: bash's jobs does not
# say so, and the list would read as empty.  Here writes fail through a file
# size limit of nothing, in a shell that ignores the signal that comes with
# it.  The script still ends its job, by the list it reads without a file.
full_disk_job() { sleep 30; }
for full_disk_step in list_running_jobs stop_jobs finish_jobs; do
  full_disk_status=0
  (
    start_job "a job on a full disk" full_disk_job
    echo "${JOB_PIDS[0]} ${JOB_DIR}" > "${jobs_root}/full-disk.job"
    trap '' XFSZ
    ulimit -f 0
    case "${full_disk_step}" in
      list_running_jobs)
        if list_running_jobs; then exit 90; fi
        stop_jobs
        ;;
      stop_jobs) stop_jobs ;;
      finish_jobs)
        finish_jobs > /dev/null 2>&1
        exit 91
        ;;
    esac
  ) || full_disk_status=$?
  read -r full_disk_leader full_disk_directory < "${jobs_root}/full-disk.job"
  case "${full_disk_step}" in
    finish_jobs) expect_equal "${full_disk_status}" 1 "the exit status of finish_jobs where the list cannot be written" ;;
    *) expect_equal "${full_disk_status}" 0 "what ${full_disk_step} makes of a list whose write fails" ;;
  esac
  await gone "${full_disk_leader}" \
    || fail_and_end "a job outlived ${full_disk_step} where the list could not be written" "-${full_disk_leader}"
  [[ ! -e "${full_disk_directory}" ]] || fail "${full_disk_step} left the jobs' directory where the list could not be written"
done

# An old list that cannot be replaced is not taken for a new one, and neither
# is a list that lacks the line that closes it.  The first needs a file that
# this user cannot write, which nothing is for the superuser.
(
  start_job "a job whose list cannot be replaced" full_disk_job
  list_running_jobs || fail "the list of one running job could not be made"
  expect_equal "${RUNNING_JOBS}" "${JOB_PIDS[0]}"$'\n' "the list of one running job"
  if (( EUID == 0 )); then
    echo "deploy_test: SKIPPING the list that cannot be replaced: the superuser can write any file" >&2
  else
    chmod a-w "${JOB_DIR}/running"
    if list_running_jobs; then fail "an old list that could not be replaced was taken for a new one"; fi
    chmod u+w "${JOB_DIR}/running"
  fi
  echo() { :; }
  if list_running_jobs; then fail "a list without the line that closes it was taken"; fi
  unset -f echo
  stop_jobs
)

# The script cannot go on where it cannot write one of the two files it makes
# at every look, here with a directory in the file's place, or cannot open
# what a job writes, here removed.  It says which, ends its job and itself,
# and leaves nothing.
blocked_job() {
  echo "a line of a job that will be ended"
  sleep 30
}
while read -r blocked_how blocked_file blocked_complaint; do
  blocked_status=0
  (
    start_job "a job that will be ended" blocked_job
    echo "${JOB_PIDS[0]} ${JOB_DIR}" > "${jobs_root}/blocked.job"
    case "${blocked_how}" in
      as-a-directory) mkdir "${JOB_DIR}/${blocked_file}" ;;
      removed) rm -f "${JOB_DIR}/${blocked_file}" ;;
    esac
    finish_jobs > /dev/null 2> "${jobs_root}/blocked.complaint"
    echo "finish_jobs returned $?" >> "${jobs_root}/blocked.complaint"
  ) || blocked_status=$?
  read -r blocked_leader blocked_directory < "${jobs_root}/blocked.job"
  blocked_case="${blocked_file} ${blocked_how//-/ }"
  expect_equal "${blocked_status}" 1 "the exit status of a script with ${blocked_case}"
  expect_equal "$(tail -n 1 "${jobs_root}/blocked.complaint")" \
    "[deploy] ERROR: ${blocked_complaint} in ${blocked_directory}; the jobs were ended." \
    "what a script says with ${blocked_case}"
  await gone "${blocked_leader}" || fail_and_end "a job outlived a script with ${blocked_case}" "-${blocked_leader}"
  [[ ! -e "${blocked_directory}" ]] || fail "a script with ${blocked_case} left its jobs' directory"
done <<'CASES'
as-a-directory running the list of running jobs cannot be written or read back
as-a-directory printing what the jobs wrote cannot be copied
removed 0.log what a job that will be ended writes cannot be read
CASES

# A job is signalled once: a second termination can cut short the cleanup a
# build makes after the first.  stop_jobs does nothing once it has run.  The
# job here counts its terminations and goes on for three seconds, whatever
# ends the sleep it waits for; they are counted once it has ended, however
# long its shell took to run the trap.
counting_job() {
  trap 'echo termination >> "${jobs_root}/terminations"' TERM
  echo "the line of a job that counts its terminations"
  : > "${jobs_root}/counting.started"
  local turn
  for turn in $(seq 30); do sleep 0.1 || true; done
}
: > "${jobs_root}/terminations"
start_job "a job that counts its terminations" counting_job
await test -e "${jobs_root}/counting.started" || fail "the job that counts its terminations never started"
counting_leader="${JOB_PIDS[0]}"
stop_jobs
stop_jobs
await gone "${counting_leader}" \
  || fail_and_end "the job that counts its terminations did not end" "-${counting_leader}"
expect_equal "$(wc -l < "${jobs_root}/terminations")" 1 "the terminations a job gets from two stop_jobs in a row"

# Nor does a trap end the jobs a second time while abandon_jobs ends them: it
# makes the script deaf first, and nothing else in the script stops the jobs
# but the exit trap, which is deaf too.  Here the script has the traps of a
# deployment and is sent a termination right after it has signalled its job:
# the stand-in for kill sends it.  The script ends its jobs for one of two
# reasons: it cannot list them, or it cannot print what they wrote, its
# output being a device that is full.
expect_equal "$(function_text abandon_jobs | sed -n '2,3p')" '  trap "" HUP INT TERM PIPE
  stop_jobs' "what abandon_jobs does first"
expect_equal "$(grep -v '^[[:space:]]*#' "${SCRIPT_DIR}/deploy.sh" | grep -w stop_jobs | sed 's/^[[:space:]]*//')" \
  "stop_jobs
stop_jobs() {
trap 'trap \"\" HUP INT TERM PIPE; stop_jobs' EXIT" "the lines of deploy.sh that name stop_jobs"
for deaf_case in "cannot list its jobs" "cannot print what its jobs wrote"; do
  : > "${jobs_root}/terminations"
  rm -f "${jobs_root}/counting.started" "${jobs_root}/counting.leader"
  deaf_status=0
  (
    end_jobs_with_script
    kill() {
      builtin kill "$@"
      if [[ "$1" == -CONT ]]; then builtin kill -TERM "${BASHPID}"; fi
    }
    start_job "a job that counts its terminations" counting_job
    echo "${JOB_PIDS[0]}" > "${jobs_root}/counting.leader"
    await test -e "${jobs_root}/counting.started" || exit 99
    if [[ "${deaf_case}" == "cannot list its jobs" ]]; then
      mkdir "${JOB_DIR}/running"
      finish_jobs > /dev/null 2>&1
    else
      finish_jobs > /dev/full 2> /dev/null
    fi
  ) || deaf_status=$?
  if [[ -s "${jobs_root}/counting.leader" ]]; then
    counting_leader="$(cat "${jobs_root}/counting.leader")"
    await gone "${counting_leader}" \
      || fail_and_end "the job that counts its terminations did not end" "-${counting_leader}"
  fi
  expect_equal "${deaf_status}" 1 \
    "the exit status of a script that ${deaf_case} and is sent a termination while it ends its jobs"
  expect_equal "$(wc -l < "${jobs_root}/terminations")" 1 \
    "the terminations a job gets when a script that ${deaf_case} is sent one while it ends its jobs"
done

# clear_jobs removes the jobs' directory and no other.
JOB_DIR="${jobs_root}/a-directory-of-somebody-else"
mkdir "${JOB_DIR}"
clear_jobs
[[ -d "${jobs_root}/a-directory-of-somebody-else" ]] || fail "clear_jobs removed a directory that is not the jobs'"

# A job that is stopped is ended too: it takes the termination once it is
# told to go on.
stopped_job() {
  echo "${BASHPID}" > "${jobs_root}/stopped.pid"
  kill -STOP "${BASHPID}"
  sleep 300
}
start_job "a job that is stopped" stopped_job
await test -s "${jobs_root}/stopped.pid" || fail "the job that stops itself never started"
stopped_leader="$(cat "${jobs_root}/stopped.pid")"
await stopped "${stopped_leader}" || fail "the job that stops itself did not stop"
stop_jobs
await gone "${stopped_leader}" || fail "a stopped job was not ended"

# stop_jobs signals a process group, and a group is named by a negative
# number: -1 would name every process of the account, and 0 the group of the
# script itself.  With stand-ins for bash's list and for kill, which only
# records, a number that is not the number of an ordinary process is never
# signalled.  A command the script runs beside itself is ended through bash,
# by the word its command begins with, and never by a number.
#
# The process started here leads a process group and is a child of this
# test's shell, not of the shell below that stops the jobs.
set -m
sleep 30 &
foreign_leader=$!
set +m
recorder_status=0
(
  kill() { printf '%s\n' "$*" >> "${jobs_root}/kill"; }
  by_number() { grep -v '%' "${jobs_root}/kill" || true; }
  # stop_jobs forgets the jobs' directory; each call here gets one.
  with_directory() {
    JOB_DIR="${TMPDIR}/hstream-deploy-jobs.stand-in"
    mkdir -p "${JOB_DIR}"
  }
  # A number is not signalled that is not a job's now, whatever bash listed a
  # moment ago: bash goes on reaping, and a number it has reaped can be
  # another process's.  The kernel is asked, and only a child of this shell
  # that leads a process group is signalled.  The list here names two jobs, a
  # command beside the script, which is a child and leads no group, the
  # process above, which leads a group and is no child of this shell, and a
  # number that bash has reaped.
  sleeper() { sleep 30; }
  start_job "a job" sleeper
  start_job "another job" sleeper
  first_job="${JOB_PIDS[0]}"
  second_job="${JOB_PIDS[1]}"
  sleep 30 &
  beside=$!
  : &
  reaped=$!
  wait "${reaped}"
  jobs() { printf '%s\n' "${first_job}" "${beside}" "${foreign_leader}" "${reaped}" "${second_job}"; }
  : > "${jobs_root}/kill"
  stop_jobs
  builtin kill -TERM -- "-${first_job}" "-${second_job}" "${beside}"
  wait "${first_job}" "${second_job}" "${beside}" 2> /dev/null || true
  expect_equal "$(by_number)" "-TERM -- -${first_job}
-CONT -- -${first_job}
-TERM -- -${second_job}
-CONT -- -${second_job}" "what is sent by number for a list of two jobs and three numbers that are not jobs"

  # What the script has noted of a job does not get it signalled.
  : > "${jobs_root}/kill"
  jobs() { :; }
  JOB_PIDS=(4242) JOB_LABELS=(job) JOB_STATUS=("")
  with_directory
  stop_jobs
  expect_equal "$(by_number)" "" "what is sent to a job that bash does not list"

  # Where the kernel cannot be asked, a number is signalled as bash listed it,
  # and what then keeps a number that names no single process from being
  # signalled is end_job's own look at it.
  proc_is_there() { return 1; }
  : > "${jobs_root}/kill"
  for bad_pid in 0 1 -1 -5 007 abc; do
    jobs() { printf '%s\n' "${bad_pid}"; }
    with_directory
    stop_jobs
  done
  expect_equal "$(by_number | tr '\n' ';')" "" "what is sent for a number that names no single process"
  expect_equal "$(sort "${jobs_root}/kill" | uniq -c | tr -s ' ' | tr '\n' ';')" \
    " 6 -CONT %cat %tail %sleep; 6 -TERM %cat %tail %sleep;" "how six calls end a command beside the script"
  : > "${jobs_root}/kill"
  jobs() { printf '%s\n' 4242 4343; }
  with_directory
  stop_jobs
  expect_equal "$(by_number)" "-TERM -- -4242
-CONT -- -4242
-TERM -- -4343
-CONT -- -4343" "how the listed jobs are ended where the kernel cannot be asked"
) || recorder_status=$?
kill -TERM -- "-${foreign_leader}"
wait "${foreign_leader}" 2> /dev/null || true
# The shell above has said what failed.
(( recorder_status == 0 )) || exit "${recorder_status}"

# A job that has ended is not signalled: its number may be another process's
# by now.  bash still knows a job that ended and was not waited for, and
# leaves it out of the list of those that have not ended.  kill only records
# here; the built-in one tells when the job is gone.
(
  kill() { printf '%s\n' "$*" >> "${jobs_root}/kill"; }
  : > "${jobs_root}/kill"
  quick_job() { :; }
  start_job "a job that ends at once" quick_job
  ended_job="${JOB_PIDS[0]}"
  ended() { ! builtin kill -0 "${ended_job}" 2> /dev/null; }
  await ended || fail "the job that ends at once did not end"
  stop_jobs
  expect_equal "$(grep -v '%' "${jobs_root}/kill" || true)" "" \
    "what is sent to a job that ended and was not waited for"
)

# Whether a job has ended is also read off bash's list, not off the process
# number: a job is not taken for running because another process has its
# number.  Here the script's own number stands for a job that bash does not
# list.
(
  JOB_PIDS=("$$") JOB_LABELS=(job) JOB_STATUS=("")
  job_ended 0 "" || fail "a job that bash does not list was taken for running because a process has its number"
  JOB_PIDS=(4242) JOB_LABELS=(job) JOB_STATUS=("")
  if job_ended 0 $'4141\n4242\n4343\n'; then fail "a job on bash's list was taken for ended"; fi
  if job_ended 0 $'42424\n14242\n'; then :; else fail "a job was taken for running because its number is part of a listed one"; fi
)

# When the reader of the output has gone, the jobs are ended instead of going
# on unseen, and the script with them: it exits with the status of the copy
# that could not be printed.  head ends after one line; the job would print
# for a minute.  The copy is ended by the broken pipe, which is status 141.
# Started with that signal ignored, as a service's commands are, the copy
# inherits that: it reports the write error itself and fails with status 1.
noisy_job() {
  echo "${BASHPID}" > "${jobs_root}/noisy.pid"
  local line
  for line in $(seq 600); do
    echo "line ${line}"
    sleep 0.1
  done
}
reader_status=0
(
  start_job "a job that keeps printing" noisy_job
  finish_jobs
  echo "finish_jobs returned $?" >&2
) 2> "${jobs_root}/reader.complaint" | head -n 1 > "${jobs_root}/output" || reader_status="${PIPESTATUS[0]}"
noisy_leader="$(cat "${jobs_root}/noisy.pid")"
await gone "${noisy_leader}" \
  || fail_and_end "a job went on printing after the reader of its output left" "-${noisy_leader}"
if ignored_among PIPE > /dev/null; then
  expect_equal "${reader_status}" 1 \
    "the exit status of a script whose output nobody reads any more, started with the broken pipe ignored"
  expect_equal "$(tail -n 1 "${jobs_root}/reader.complaint")" \
    "[deploy] ERROR: the jobs' output can no longer be printed; the jobs were ended." \
    "what a script says last whose output nobody reads any more"
else
  expect_equal "${reader_status}" 141 "the exit status of a script whose output nobody reads any more"
  expect_equal "$(cat "${jobs_root}/reader.complaint")" \
    "[deploy] ERROR: the jobs' output can no longer be printed; the jobs were ended." \
    "what a script says whose output nobody reads any more"
fi
expect_equal "$(cat "${jobs_root}/output")" "line 1" "what was read before the reader left"

# The script ends its jobs however it ends.  Run a script of its own that
# traps as deploy.sh does when it is executed, and signal it while its job
# runs: it exits with the status of the first signal and the job's processes
# are gone.
#
# A terminal that is closed sends its hangup twice, and bash ends a shell
# where it stands when a second signal arrives while it runs the exit trap for
# the first.  So there are three kinds of case.  One signal.  Several right
# after one another.  And "held": a second signal sent while the exit trap for
# the first runs, which a stand-in for bash's list of jobs makes sure of, by
# holding stop_jobs until the second signal has been sent.
#
# A fourth kind, "slow", holds the script to waiting for its own commands
# with the wait builtin, beside which they run.  bash acts on a trapped signal
# only after a command it waits for in the ordinary way has ended, and handles
# an interrupt during such a wait by itself, with two defects.  Here one of
# the script's commands is a stand-in that takes half a minute, and the script
# is sent a termination while that runs: it ends at once, and the stand-in
# with it.
cat > "${jobs_root}/trapped.sh" <<'TRAPPED'
#!/usr/bin/env bash
source "$1"
jobs_root="$2"
tree_job() {
  echo "a line of the job"
  bash -c 'echo "$$" > "$1/tree.script"; sleep 300 & echo "$!" > "$1/tree.sleep"; wait' _ "${jobs_root}"
}
# A command of the script's that takes half a minute, by a stand-in that
# becomes a sleep.
slow_command() {
  echo "${BASHPID}" > "${jobs_root}/slow.pid"
  exec sleep 30
}
case "${3:-}" in
  # The copy of what a job wrote reads its input; the print is given a file.
  slow-copy) cat() { if (( $# == 0 )); then slow_command; else command cat "$@"; fi; } ;;
  slow-print) cat() { if (( $# == 1 )); then slow_command; else command cat "$@"; fi; } ;;
  slow-tail) tail() { slow_command; } ;;
  slow-sleep) sleep() { slow_command; } ;;
esac
if [[ "${3:-}" == held ]]; then
  jobs() {
    local turn
    if [[ " ${FUNCNAME[*]} " == *" stop_jobs "* && ! -e "${jobs_root}/in-exit-trap" ]]; then
      : > "${jobs_root}/in-exit-trap"
      # Not a command to wait for: bash acts on a signal between two commands.
      for ((turn = 0; turn < 5000000; turn++)); do
        if [[ -e "${jobs_root}/second-sent" ]]; then break; fi
      done
    fi
    builtin jobs "$@"
  }
fi
end_jobs_with_script
echo "$$" > "${jobs_root}/trapped.pid"
start_job "a job with children" tree_job
finish_jobs
TRAPPED
signal_script() {
  local held="$1"
  shift
  local signal pid
  await test -s "${jobs_root}/tree.sleep" || return 1
  pid="$(cat "${jobs_root}/trapped.pid")"
  if [[ "${held}" == slow-* ]]; then
    await test -s "${jobs_root}/slow.pid" || return 1
    date +%s > "${jobs_root}/slow.signalled"
  fi
  if [[ "${held}" == held ]]; then
    kill "-$1" "${pid}"
    await test -e "${jobs_root}/in-exit-trap" || return 1
    kill "-$2" "${pid}" 2> /dev/null || true
    : > "${jobs_root}/second-sent"
    return 0
  fi
  for signal in "$@"; do
    kill "-${signal}" "${pid}" 2> /dev/null || true
  done
}
while read -r -a signals; do
  sent="${signals[*]}"
  held=""
  case "${signals[0]}" in
    burst)
      sent="thirty ${signals[1]} in a row"
      for _ in $(seq 29); do signals+=("${signals[1]}"); done
      signals=("${signals[@]:1}")
      ;;
    held)
      held=held
      signals=("${signals[@]:1}")
      sent="${signals[0]}, and ${signals[1]} while the exit trap runs"
      ;;
    slow)
      held="slow-${signals[1]}"
      sent="TERM while the script waits for its ${signals[1]}"
      signals=(TERM)
      ;;
  esac
  if ignored="$(ignored_among "${signals[@]}")"; then
    echo "deploy_test: SKIPPING the case of ${sent}: this test was started with ${ignored} ignored" >&2
    continue
  fi
  rm -f "${jobs_root}"/tree.* "${jobs_root}/trapped.pid" "${jobs_root}/in-exit-trap" "${jobs_root}/second-sent" \
    "${jobs_root}"/slow.*
  signal_script "${held:-free}" "${signals[@]}" &
  trapped_status=0
  # A script that does not end by the signal is ended after half a minute.
  timeout 30 bash "${jobs_root}/trapped.sh" "${SCRIPT_DIR}/deploy.sh" "${jobs_root}" "${held}" \
    > "${jobs_root}/trapped.log" 2>&1 || trapped_status=$?
  wait "$!" || fail "the script that traps ${sent} did not get that far: $(tail -n 3 "${jobs_root}/trapped.log" | tr '\n' ' ')"
  tree_pids=("$(cat "${jobs_root}/tree.script")" "$(cat "${jobs_root}/tree.sleep")")
  for tree_pid in "${tree_pids[@]}"; do
    await gone "${tree_pid}" \
      || fail_and_end "process ${tree_pid} outlived a deployment ended by ${sent}" "${tree_pids[@]}"
  done
  # The script acts on a signal at once.  Of two that follow each other at
  # once, the second can arrive before the trap of the first has made the
  # script deaf, and then it is the second one's trap that ends the script.
  # Where the second is held back until the exit trap runs, the first decides.
  statuses=" $((128 + $(signal_number "${signals[0]}"))) "
  if [[ -z "${held}" ]]; then
    for signal in "${signals[@]}"; do statuses+="$((128 + $(signal_number "${signal}"))) "; done
  fi
  [[ "${statuses}" == *" ${trapped_status} "* ]] \
    || fail "the exit status of a deployment ended by ${sent}: expected one of${statuses}, got '${trapped_status}'"
  expect_equal "$(ls -A "${jobs_root}/tmp")" "" "what a deployment ended by ${sent} left of its jobs' output"
  if [[ "${held}" == slow-* ]]; then
    slow_seconds="$(( $(date +%s) - $(cat "${jobs_root}/slow.signalled") ))"
    (( slow_seconds < 10 )) || fail "a deployment took ${slow_seconds} s to end after ${sent}"
    slow_pid="$(cat "${jobs_root}/slow.pid")"
    await gone "${slow_pid}" || fail_and_end "the command a deployment waited for outlived it after ${sent}" "${slow_pid}"
  fi
done <<'SIGNALS'
INT
TERM
HUP
PIPE
INT INT
TERM TERM
HUP HUP
PIPE PIPE
HUP TERM
burst HUP
burst TERM
burst INT
burst PIPE
held HUP HUP
held HUP TERM
held TERM TERM
held TERM HUP
held INT INT
held INT TERM
held PIPE PIPE
slow copy
slow print
slow tail
slow sleep
SIGNALS

# Desktop packages are built on this machine and the Jetson package on a
# Jetson, so the two machines build at the same time, and this machine builds
# its two packages one after the other.  The stand-in for a build records when
# it starts and ends.  A desktop build ends only once the Jetson build has
# started, and the Jetson build only once the last desktop build has: neither
# could end if one machine waited for the other.  The first desktop build also
# gives the second one a second in which to start beside it.
(
  second_started() { printed "start desktop-ubuntu26.04-amd64" "${jobs_root}/events"; }
  build_target() {
    local target_key="$1"
    if [[ ! -e "${jobs_root}/model-cache-filled" ]]; then
      echo "${target_key} started before the model cache was filled" >> "${jobs_root}/events"
    fi
    echo "start ${target_key}" >> "${jobs_root}/events"
    case "${target_key}" in
      desktop-ubuntu24.04-amd64)
        await test -e "${jobs_root}/jetson-is-building" || return 1
        sleep 1
        if second_started; then echo "overlap" >> "${jobs_root}/events"; fi
        ;;
      desktop-*) await test -e "${jobs_root}/jetson-is-building" || return 1 ;;
      jetson-*)
        : > "${jobs_root}/jetson-is-building"
        await second_started || return 1
        ;;
    esac
    echo "built on ${target_key}"
    echo "end ${target_key}" >> "${jobs_root}/events"
    TARGET_DEB["${target_key}"]="/dist/${target_key}.deb"
    TARGET_INSTALLER["${target_key}"]="/scripts/install for ${target_key}"
  }
  # Filling the model cache takes a moment, in which a build that was started
  # too early would be under way.
  prefetch_package_assets() {
    echo "prefetch for $1" >> "${jobs_root}/events"
    sleep 0.3
    : > "${jobs_root}/model-cache-filled"
  }
  TARGET_KEYS=(desktop-ubuntu24.04-amd64 jetson-ubuntu24.04-arm64 desktop-ubuntu26.04-amd64)
  TARGET_BUILD_HOST=([jetson-ubuntu24.04-arm64]=stubby)
  TARGET_DEB=() TARGET_INSTALLER=() TARGET_BUILD_ERROR=()
  build_packages > "${jobs_root}/output" || fail "three builds that succeed were reported as a failure: $(tr '\n' ';' < "${jobs_root}/events")"
  expect_equal "$(grep -v '^start jetson\|^end jetson' "${jobs_root}/events")" "prefetch for deploy
start desktop-ubuntu24.04-amd64
end desktop-ubuntu24.04-amd64
start desktop-ubuntu26.04-amd64
end desktop-ubuntu26.04-amd64" "the model cache is filled first, and this machine builds one package after the other"
  expect_equal "$(grep -c jetson "${jobs_root}/events")" 2 "the Jetson build beside them"
  for target_key in "${TARGET_KEYS[@]}"; do
    expect_equal "${TARGET_DEB[${target_key}]}" "/dist/${target_key}.deb" "the package a build job reports for ${target_key}"
    expect_equal "${TARGET_INSTALLER[${target_key}]}" "/scripts/install for ${target_key}" \
      "the installer a build job reports for ${target_key}"
  done
  expect_equal "$(grep -v 'its output follows in turn' "${jobs_root}/output")" "
[deploy] Building on 2 machines at the same time, one package at a time on each:
[deploy]   this machine: desktop-ubuntu24.04-amd64 desktop-ubuntu26.04-amd64
[deploy]   stubby: jetson-ubuntu24.04-arm64
[deploy] Their output follows one machine at a time.
built on desktop-ubuntu24.04-amd64
built on desktop-ubuntu26.04-amd64
built on jetson-ubuntu24.04-arm64" "what a deployment prints of builds on two machines"
  expect_equal "${JOB_DIR}" "" "the build jobs are forgotten once their results are read"
)
rm -f "${jobs_root}/events" "${jobs_root}/jetson-is-building"

# A build that fails takes its own target down and no other; a build job that
# ends without a word fails its targets; a target that had failed before is
# not built; and one machine's builds are not announced as several.
(
  build_target() {
    echo "start $1" >> "${jobs_root}/events"
    case "$1" in
      desktop-ubuntu24.04-amd64)
        TARGET_BUILD_ERROR["$1"]="package build failed"
        return 1
        ;;
      desktop-ubuntu26.04-amd64) TARGET_DEB["$1"]="/dist/$1.deb" ;;
    esac
  }
  prefetch_package_assets() { :; }
  TARGET_KEYS=(desktop-ubuntu24.04-amd64 desktop-ubuntu26.04-amd64 jetson-ubuntu24.04-arm64)
  TARGET_BUILD_HOST=([jetson-ubuntu24.04-arm64]=stubby)
  TARGET_DEB=() TARGET_INSTALLER=()
  TARGET_BUILD_ERROR=([jetson-ubuntu24.04-arm64]="Jetson package version must have MAJOR.MINOR.PATCH form")
  if build_packages > "${jobs_root}/output"; then fail "a failed build was reported as success"; fi
  expect_equal "$(cat "${jobs_root}/events")" "start desktop-ubuntu24.04-amd64
start desktop-ubuntu26.04-amd64" "a target that failed before the builds is not built"
  expect_equal "$(cat "${jobs_root}/output")" "" "what is said about builds on one machine alone"
  expect_equal "${TARGET_BUILD_ERROR[desktop-ubuntu24.04-amd64]}" "package build failed" \
    "the error a failed build job reports"
  expect_equal "${TARGET_DEB[desktop-ubuntu24.04-amd64]:-none}" none "the package of a failed build"
  expect_equal "${TARGET_DEB[desktop-ubuntu26.04-amd64]}" "/dist/desktop-ubuntu26.04-amd64.deb" \
    "the package built after a failed build on the same machine"
  expect_equal "${TARGET_BUILD_ERROR[jetson-ubuntu24.04-arm64]}" \
    "Jetson package version must have MAJOR.MINOR.PATCH form" "an error from before the builds is kept"

  build_target() { exit 9; }
  TARGET_KEYS=(desktop-ubuntu24.04-amd64 desktop-ubuntu26.04-amd64)
  TARGET_DEB=() TARGET_INSTALLER=() TARGET_BUILD_ERROR=()
  if build_packages > /dev/null; then fail "a build job that ended without a result was reported as success"; fi
  for target_key in "${TARGET_KEYS[@]}"; do
    expect_equal "${TARGET_BUILD_ERROR[${target_key}]}" "package build ended without a result" \
      "the error of ${target_key}, whose build job ended without a result"
  done

  # Without the models a package ships, nothing is built.  The prefetch takes
  # a moment to fail, in which a build that was started too early would have
  # left its mark.
  build_target() { echo "built" >> "${jobs_root}/built-without-assets"; }
  prefetch_package_assets() {
    sleep 0.3
    return 1
  }
  TARGET_KEYS=(desktop-ubuntu24.04-amd64 jetson-ubuntu24.04-arm64)
  TARGET_DEB=() TARGET_INSTALLER=() TARGET_BUILD_ERROR=()
  if build_packages > /dev/null; then fail "builds went ahead without the pretrained assets"; fi
  [[ ! -e "${jobs_root}/built-without-assets" ]] || fail "a package was built without the pretrained assets"
  for target_key in "${TARGET_KEYS[@]}"; do
    expect_equal "${TARGET_BUILD_ERROR[${target_key}]}" "pretrained assets unavailable" \
      "the error of ${target_key} when the pretrained assets cannot be fetched"
  done

  # And with nothing left to build, nothing is fetched.
  prefetch_package_assets() { echo "fetched" >> "${jobs_root}/fetched-for-nothing"; }
  TARGET_BUILD_ERROR=([desktop-ubuntu24.04-amd64]="DeepStream build artifact unavailable" [jetson-ubuntu24.04-arm64]="x")
  build_packages > /dev/null || fail "nothing to build was reported as a failure"
  [[ ! -e "${jobs_root}/fetched-for-nothing" ]] || fail "the pretrained assets were fetched for no build"
)
rm -f "${jobs_root}/events"

# The job of a build machine and the job of a node fail when what they ran
# failed: the line that announces one that ended before its turn goes by that.
(
  JOB_DIR="${jobs_root}/reported"
  mkdir "${JOB_DIR}"
  build_target() { [[ "$1" != failing-target ]]; }
  build_lane a-target another-target || fail "a build machine whose builds succeeded reported a failure"
  if build_lane a-target failing-target; then fail "a build machine whose last build failed reported success"; fi
  if build_lane failing-target a-target; then fail "a build machine whose first build failed reported success"; fi
  deploy_node() { [[ "$1" != failing-node ]]; }
  deploy_node_job a-node || fail "a node whose installation succeeded reported a failure"
  if deploy_node_job failing-node; then fail "a node whose installation failed reported success"; fi
)

# Every node is installed at the same time: each of three installations ends
# only once all three have started.  A node whose package was not built is
# failed without an installation, and what each installation found, a failure
# among them, is back in the script that started it.
(
  all_started() {
    local node
    for node in monster mini stubby; do
      [[ -e "${jobs_root}/${node}.installing" ]] || return 1
    done
  }
  deploy_node() {
    local node="$1"
    # The process that was asked: the script itself, or a job.
    echo "${BASHPID}" > "${jobs_root}/${node}.asked"
    if [[ -z "${TARGET_DEB[${NODE_TARGET[${node}]}]:-}" ]]; then
      NODE_RESULT["${node}"]="FAILED"
      NODE_DETAIL["${node}"]="${TARGET_BUILD_ERROR[${NODE_TARGET[${node}]}]}"
      return 1
    fi
    : > "${jobs_root}/${node}.installing"
    echo "installing on ${node}"
    if ! await all_started; then
      NODE_RESULT["${node}"]="FAILED"
      NODE_DETAIL["${node}"]="installed alone"
      return 1
    fi
    if [[ "${node}" == mini ]]; then
      NODE_INSTALLED["${node}"]="unknown"
      NODE_RESULT["${node}"]="FAILED"
      NODE_DETAIL["${node}"]="post-install version verification failed"
      return 1
    fi
    NODE_INSTALLED["${node}"]="1.2.3"
    NODE_RESULT["${node}"]="OK"
    NODE_DETAIL["${node}"]="updated"
  }
  NODES_LIST=(monster ripper mini stubby gone)
  NODE_TARGET=([monster]=desktop-a [ripper]=desktop-b [mini]=desktop-a [stubby]=jetson [gone]=unsupported)
  NODE_RESULT=([gone]=FAILED) NODE_DETAIL=([gone]="SSH or OS detection failed")
  NODE_INSTALLED=([monster]=1.2.2 [mini]=1.2.2 [stubby]=1.2.2 [ripper]=1.2.2)
  TARGET_DEB=([desktop-a]=/a.deb [jetson]=/j.deb) TARGET_BUILD_ERROR=([desktop-b]="package build failed")
  if deploy_nodes > "${jobs_root}/output"; then fail "failed installations were reported as success"; fi
  expect_equal "$(grep -v 'its output follows in turn' "${jobs_root}/output")" "
[deploy] Installing on 3 nodes at the same time; their output follows one node at a time.
installing on monster
installing on mini
installing on stubby" "what a deployment prints of three installations"
  expect_equal "${NODE_RESULT[monster]}: ${NODE_DETAIL[monster]}, ${NODE_INSTALLED[monster]}" "OK: updated, 1.2.3" \
    "what the first installation reports"
  expect_equal "${NODE_RESULT[mini]}: ${NODE_DETAIL[mini]}, ${NODE_INSTALLED[mini]}" \
    "FAILED: post-install version verification failed, unknown" "what a failed installation reports"
  expect_equal "${NODE_RESULT[stubby]}: ${NODE_DETAIL[stubby]}, ${NODE_INSTALLED[stubby]}" "OK: updated, 1.2.3" \
    "what the last installation reports"
  expect_equal "${NODE_RESULT[ripper]}: ${NODE_DETAIL[ripper]}" "FAILED: package build failed" \
    "a node whose package was not built"
  # Why a node has no package is recorded by the script itself, not by a job;
  # an installation is a job; and a node that had failed before is not asked.
  expect_equal "$(cat "${jobs_root}/ripper.asked")" "${BASHPID}" \
    "the process that records why a node has no package"
  if [[ "$(cat "${jobs_root}/monster.asked")" == "${BASHPID}" ]]; then
    fail "an installation ran in the script itself and not as a job"
  fi
  [[ ! -e "${jobs_root}/gone.asked" ]] || fail "a node that had failed before the installations was asked again"
  expect_equal "${NODE_DETAIL[gone]}" "SSH or OS detection failed" "a node that failed before the installations"
  expect_equal "${JOB_DIR}" "" "the installation jobs are forgotten once their results are read"

  # One installation is not announced as several, and one that ends without a
  # word is a failure.
  deploy_node() { echo "installing on $1"; NODE_RESULT["$1"]="OK"; NODE_DETAIL["$1"]="installed"; }
  NODES_LIST=(monster) NODE_RESULT=() NODE_DETAIL=()
  deploy_nodes > "${jobs_root}/output" || fail "one installation that succeeds was reported as a failure"
  expect_equal "$(cat "${jobs_root}/output")" "installing on monster" "what a deployment prints of one installation"
  deploy_node() { exit 9; }
  NODE_RESULT=() NODE_DETAIL=()
  if deploy_nodes > /dev/null; then fail "an installation that ended without a result was reported as success"; fi
  expect_equal "${NODE_RESULT[monster]}: ${NODE_DETAIL[monster]}" "FAILED: installation ended without a result" \
    "an installation that ended without a result"
  # A node without a package is a failure of the deployment by itself.
  deploy_node() { NODE_RESULT["$1"]="FAILED"; NODE_DETAIL["$1"]="package build failed"; return 1; }
  NODES_LIST=(ripper) NODE_RESULT=() NODE_DETAIL=()
  if deploy_nodes > /dev/null; then fail "a node without a package was reported as success"; fi
)

# A whole deployment, with stand-ins for the nodes, the builds and the
# installations: whole_deployment NODES FAILING_TARGET FAILING_NODE.  Every
# build has ended before the first installation starts, the summary holds what
# the jobs found, and the deployment fails when a build or an installation
# does.
whole_deployment() {
  local node_list="$1"
  local failing_target="$2"
  local failing_node="$3"
  rm -f "${jobs_root}/events"
  (
    ssh() {
      while [[ "$1" == -o ]]; do shift 2; done
      case "$1" in
        monster) printf '__HSTREAM_DEPLOY__|ubuntu|24.04|debian|noble|x86_64|desktop|hstream|1.2.2|\n' ;;
        meshy) printf '__HSTREAM_DEPLOY__|ubuntu|26.04|debian|resolute|x86_64|desktop|hstream|1.2.2|\n' ;;
        stubby) printf '__HSTREAM_DEPLOY__|ubuntu|24.04|debian|noble|aarch64|jetson|||\n' ;;
        *) return 255 ;;
      esac
    }
    require_local_commands() { :; }
    require_clean_repository() { :; }
    resolve_target_deepstream_deb() { TARGET_DEEPSTREAM_DEB["$1"]=/artifacts/deepstream.deb; }
    prefetch_package_assets() { :; }
    build_target() {
      echo "build $1 starts" >> "${jobs_root}/events"
      sleep 0.3
      echo "build $1 ends" >> "${jobs_root}/events"
      if [[ "$1" == "${failing_target}" ]]; then
        TARGET_BUILD_ERROR["$1"]="package build failed"
        return 1
      fi
      TARGET_DEB["$1"]="/dist/$1.deb"
    }
    deploy_node() {
      local node="$1"
      if [[ -z "${TARGET_DEB[${NODE_TARGET[${node}]}]:-}" ]]; then
        NODE_RESULT["${node}"]="FAILED"
        NODE_DETAIL["${node}"]="${TARGET_BUILD_ERROR[${NODE_TARGET[${node}]}]}"
        return 1
      fi
      echo "install ${node} with ${TARGET_DEB[${NODE_TARGET[${node}]}]}" >> "${jobs_root}/events"
      if [[ "${node}" == "${failing_node}" ]]; then
        NODE_RESULT["${node}"]="FAILED"
        NODE_DETAIL["${node}"]="upload or installation failed"
        return 1
      fi
      NODE_INSTALLED["${node}"]="${PACKAGE_VERSION_NORMALIZED}"
      NODE_RESULT["${node}"]="OK"
      NODE_DETAIL["${node}"]="updated"
    }
    reset_node_state
    NODE_OS=() NODE_PLATFORM=() NODE_PREVIOUS=() NODE_PREVIOUS_PACKAGE=() NODE_INSTALLED=()
    TARGET_DEB=() TARGET_INSTALLER=() TARGET_BUILD_ERROR=()
    REQUESTED_PACKAGE_VERSION=1.2.3 DEPLOY_DEEPSTREAM=1
    main --nodes="${node_list}" > "${jobs_root}/output" 2> "${jobs_root}/errors"
  )
}
deployment_summary() {
  sed -n '/^Deployment summary$/,$p' "${jobs_root}/output" | sed -n '4,$p' | sed 's/  */ /g; s/ $//'
}

whole_deployment monster,meshy,stubby none none \
  || fail "a deployment in which every build and installation succeeded failed: $(tail -n 3 "${jobs_root}/errors" | tr '\n' ' ')"
# The stand-in for a build takes a third of a second, and says when it ends.
expect_equal "$(sed '/^install/,$d' "${jobs_root}/events" | grep ' ends$' | sort)" \
  "build desktop-ubuntu24.04-amd64 ends
build desktop-ubuntu26.04-amd64 ends
build jetson-ubuntu24.04-arm64 ends" "the builds that have ended when the first installation of a deployment starts"
expect_equal "$(grep '^install' "${jobs_root}/events" | sort)" \
  "install meshy with /dist/desktop-ubuntu26.04-amd64.deb
install monster with /dist/desktop-ubuntu24.04-amd64.deb
install stubby with /dist/jetson-ubuntu24.04-arm64.deb" "the installations of a deployment"
expect_equal "$(deployment_summary)" "monster ubuntu 24.04 desktop/amd64 1.2.2 1.2.3 OK: updated
meshy ubuntu 26.04 desktop/amd64 1.2.2 1.2.3 OK: updated
stubby ubuntu 24.04 jetson/arm64 -- 1.2.3 OK: updated" "the summary of a deployment that succeeded"

if whole_deployment monster,meshy,stubby desktop-ubuntu26.04-amd64 none; then
  fail "a deployment in which a build failed succeeded"
fi
expect_equal "$(grep '^install' "${jobs_root}/events" | sort)" \
  "install monster with /dist/desktop-ubuntu24.04-amd64.deb
install stubby with /dist/jetson-ubuntu24.04-arm64.deb" "the installations of a deployment in which a build failed"
expect_equal "$(deployment_summary)" "monster ubuntu 24.04 desktop/amd64 1.2.2 1.2.3 OK: updated
meshy ubuntu 26.04 desktop/amd64 1.2.2 1.2.2 FAILED: package build failed
stubby ubuntu 24.04 jetson/arm64 -- 1.2.3 OK: updated" "the summary of a deployment in which a build failed"

if whole_deployment monster,meshy,stubby none stubby; then
  fail "a deployment in which an installation failed succeeded"
fi
expect_equal "$(deployment_summary)" "monster ubuntu 24.04 desktop/amd64 1.2.2 1.2.3 OK: updated
meshy ubuntu 26.04 desktop/amd64 1.2.2 1.2.3 OK: updated
stubby ubuntu 24.04 jetson/arm64 -- -- FAILED: upload or installation failed" \
  "the summary of a deployment in which an installation failed"

if whole_deployment monster,offline none none; then
  fail "a deployment with a node that could not be reached succeeded"
fi
expect_equal "$(deployment_summary)" "monster ubuntu 24.04 desktop/amd64 1.2.2 1.2.3 OK: updated
offline unknown unknown -- -- FAILED: SSH or OS detection failed" \
  "the summary of a deployment with a node that could not be reached"

# Each of the five traps first ignores the four signals.  One trap that did
# not would be covered by the others in every case above but for a second
# signal within microseconds of the first, or an exit that no signal caused,
# so the traps are also held as they are written, and as bash holds them once
# they are set.  bash does not set a trap for a signal that was ignored when
# it started.
#
# The order they are set in is held too, the exit trap last: set first, it
# makes bash hand a job, for the moment after its fork, a handler that runs
# this script's exit trap in the job.  That moment is a millisecond at most,
# so no case here can be sure to hit it.
expect_equal "$(function_text end_jobs_with_script)" "end_jobs_with_script() {
  trap 'trap \"\" HUP INT TERM PIPE; exit 129' HUP
  trap 'trap \"\" HUP INT TERM PIPE; exit 130' INT
  trap 'trap \"\" HUP INT TERM PIPE; exit 143' TERM
  trap 'trap \"\" HUP INT TERM PIPE; exit 141' PIPE
  trap 'trap \"\" HUP INT TERM PIPE; stop_jobs' EXIT
}" "the traps of a deployment as they are written"
if ignored="$(ignored_among HUP INT PIPE TERM)"; then
  echo "deploy_test: SKIPPING the traps as bash holds them: this test was started with ${ignored} ignored" >&2
else
  expect_equal "$(end_jobs_with_script; trap -p EXIT HUP INT PIPE TERM; trap - EXIT)" \
    "trap -- 'trap \"\" HUP INT TERM PIPE; stop_jobs' EXIT
trap -- 'trap \"\" HUP INT TERM PIPE; exit 129' SIGHUP
trap -- 'trap \"\" HUP INT TERM PIPE; exit 130' SIGINT
trap -- 'trap \"\" HUP INT TERM PIPE; exit 141' SIGPIPE
trap -- 'trap \"\" HUP INT TERM PIPE; exit 143' SIGTERM" "the traps of a deployment as bash holds them"
fi

# deploy.sh run as the program it is, in a repository of its own, with
# stand-ins on its PATH for ssh and for the Jetson builder, which stays until
# it is ended.  The program sets its traps where it starts, so that ending it
# ends its build: with a termination, and with the two hangups of a terminal
# that is closed.
if ! command -v git >/dev/null || ! command -v dpkg >/dev/null; then
  echo "deploy_test: SKIPPING deploy.sh run as a program (git or dpkg unavailable)" >&2
else
  program_repo="${jobs_root}/program"
  mkdir -p "${program_repo}/scripts" "${program_repo}/configs" "${jobs_root}/program-bin"
  cp "${SCRIPT_DIR}/deploy.sh" "${SCRIPT_DIR}/deepstream_artifact.sh" "${SCRIPT_DIR}/package_assets.sh" \
    "${program_repo}/scripts/"
  printf '#!/usr/bin/env bash\nexit 0\n' > "${program_repo}/scripts/setup_pretrained_assets.py"
  cat > "${program_repo}/scripts/make_deb_jetson.sh" <<'BUILDER'
#!/usr/bin/env bash
# A build that stays until it is ended, and for half a minute at most.
sleep 30 &
printf '%s %s\n' "$$" "$!" > "${PROGRAM_TEST_BUILDER}"
wait
BUILDER
  chmod +x "${program_repo}/scripts/setup_pretrained_assets.py" "${program_repo}/scripts/make_deb_jetson.sh"
  : > "${program_repo}/configs/ds_hockey_app_config.yaml"
  git -C "${program_repo}" init -q
  git -C "${program_repo}" add -A
  git -C "${program_repo}" -c user.name=test -c user.email=test@example.invalid commit -q -m fixture
  cat > "${jobs_root}/program-bin/ssh" <<'SSH'
#!/usr/bin/env bash
# Every node is a Jetson without HStream.
printf '__HSTREAM_DEPLOY__|ubuntu|24.04|debian|noble|aarch64|jetson|||\n'
SSH
  printf '#!/usr/bin/env bash\nexit 1\n' > "${jobs_root}/program-bin/scp"
  chmod +x "${jobs_root}/program-bin/ssh" "${jobs_root}/program-bin/scp"
  while read -r -a signals; do
    if ignored="$(ignored_among "${signals[@]}")"; then
      echo "deploy_test: SKIPPING deploy.sh ended by ${signals[*]}: this test was started with ${ignored} ignored" >&2
      continue
    fi
    rm -f "${jobs_root}/builder"
    env PATH="${jobs_root}/program-bin:${PATH}" NODES=stubby PACKAGE_VERSION=1.2.3 JETSON_QT=0 DEPLOY_DEEPSTREAM=1 \
      DEPLOY_OUTPUT_DIR="${jobs_root}/program-dist" PROGRAM_TEST_BUILDER="${jobs_root}/builder" \
      bash "${program_repo}/scripts/deploy.sh" > "${jobs_root}/program.log" 2>&1 &
    program_pid=$!
    if ! await test -s "${jobs_root}/builder"; then
      fail "deploy.sh as a program never started its build: $(tail -n 3 "${jobs_root}/program.log" | tr '\n' ' ')"
    fi
    read -r builder_pid builder_child < "${jobs_root}/builder"
    for signal in "${signals[@]}"; do
      kill "-${signal}" "${program_pid}" 2> /dev/null || true
    done
    program_status=0
    wait "${program_pid}" || program_status=$?
    for builder_process in "${builder_pid}" "${builder_child}"; do
      await gone "${builder_process}" \
        || fail_and_end "process ${builder_process} of the build outlived deploy.sh ended by ${signals[*]}" \
          "${builder_pid}" "${builder_child}"
    done
    expect_equal "${program_status}" "$((128 + $(signal_number "${signals[0]}")))" \
      "the exit status of deploy.sh ended by ${signals[*]}"
    expect_equal "$(ls -A "${jobs_root}/tmp")" "" "what deploy.sh ended by ${signals[*]} left of its jobs' output"
  done <<'SIGNALS'
TERM
HUP HUP
SIGNALS
fi

expect_equal "$(ls -A "${jobs_root}/tmp")" "" "what the job cases left in the temporary directory"
if [[ -n "${saved_tmpdir}" ]]; then export TMPDIR="${saved_tmpdir}"; else unset TMPDIR; fi
rm -rf "${jobs_root}"
trap - EXIT

echo "deploy_test: PASS"
