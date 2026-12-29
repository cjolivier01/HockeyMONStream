#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/publish_release.sh
source "${SCRIPT_DIR}/publish_release.sh"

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

expect_platforms() {
  local excluded="$1"
  local expected="$2"
  local label="$3"
  local actual
  actual="$(resolve_release_platforms "${excluded}" | tr '\n' ' ')" \
    || fail "${label}: resolution failed for '${excluded}'"
  actual="${actual% }"
  [[ "${actual}" == "${expected}" ]] \
    || fail "${label}: expected '${expected}', got '${actual}'"
}

expect_rejected() {
  local excluded="$1"
  local label="$2"
  if resolve_release_platforms "${excluded}" >/dev/null 2>&1; then
    fail "${label}: '${excluded}' was accepted"
  fi
}

expect_platforms "" "ubuntu24 ubuntu26 jetson windows" "no exclusions publishes everything"
expect_platforms "jetson" "ubuntu24 ubuntu26 windows" "the broken-Jetson case"
expect_platforms "jetson,windows" "ubuntu24 ubuntu26" "comma-separated list"
expect_platforms "jetson windows" "ubuntu24 ubuntu26" "space-separated list"
expect_platforms " jetson , windows " "ubuntu24 ubuntu26" "surrounding whitespace"
expect_platforms "jetson,jetson" "ubuntu24 ubuntu26 windows" "repeated platform"
expect_platforms "ubuntu24.04,windows" "ubuntu26 jetson" "dotted Ubuntu spelling"
expect_platforms "ubuntu26.04" "ubuntu24 jetson windows" "dotted Ubuntu 26 spelling"

# A plain `read` stops at the first newline, which would publish a platform the
# caller asked to leave out instead of failing.
expect_platforms $'jetson\nwindows' "ubuntu24 ubuntu26" "newline-separated list"
expect_platforms $'\njetson' "ubuntu24 ubuntu26 windows" "leading newline"
expect_rejected $'\nubuntu24\nubuntu26\njetson\nwindows' "excluding everything across newlines"

expect_rejected "arm64" "unknown platform"
expect_rejected "jetson,sbsa" "unknown platform beside a known one"
expect_rejected "Jetson" "platform names are case-sensitive"
expect_rejected "ubuntu24,ubuntu26,jetson,windows" "excluding everything"

# hstream-wsl.ps1 downloads hstream_<tag>_ubuntu24.04_amd64.deb from the same
# release, so that package cannot be dropped while the installer ships.
expect_rejected "ubuntu24" "Windows installer without its Ubuntu 24.04 payload"
expect_platforms "ubuntu24,windows" "ubuntu26 jetson" "Windows dropped along with its payload"
installer_deb="$(sed -n 's/.*\$hstreamName = "hstream_\${VersionTag}_\(.*\)"$/\1/p' \
  "${SCRIPT_DIR}/../packaging/windows/hstream-wsl.ps1")"
[[ "${installer_deb}" == "ubuntu24.04_amd64.deb" ]] \
  || fail "the Windows installer now downloads '${installer_deb}'; update the ubuntu24 dependency"

# The installer's dialog asks for the DeepStream release that package
# declares, and the installer is compiled before anything is downloaded.  So
# the release builds it from the Ubuntu 24.04 package it has just built, the
# file it then stages under the name the installer downloads, and the make
# target hands that file on.  Either link missing would not fail a release: the
# installer would be built without the package and its dialog would name no
# release at all.
publisher="${SCRIPT_DIR}/publish_release.sh"
installer_build="$(awk '/^  make windows-installer \\$/ { inside = 1 } inside { print } inside && !/\\$/ { exit }' \
  "${publisher}")"
installer_package="$(sed -n 's/^ *WINDOWS_INSTALLER_HSTREAM_DEB="\(.*\)" \\$/\1/p' <<< "${installer_build}")"
[[ -n "${installer_package}" ]] \
  || fail "the release does not build the Windows installer from an HStream package: ${installer_build}"
# shellcheck disable=SC2016 # The ${build_dir} searched for is the publisher's own text.
staged_package="$(sed -n \
  '/^if publishing ubuntu24; then$/,/^fi$/ s/^ *"\(\${build_dir}\/ubuntu24[.]04\/hstream_.*[.]deb\)" \\$/\1/p' \
  "${publisher}")"
expect_equal "${installer_package}" "${staged_package}" \
  "the package the Windows installer is built from is the Ubuntu 24.04 package the release stages"
# The recipe's own line: make expands it to the option, or to nothing.
# shellcheck disable=SC2016 # The $( ) searched for are make's.
grep -qF -- '$(if $(WINDOWS_INSTALLER_HSTREAM_DEB),--hstream-deb="$(WINDOWS_INSTALLER_HSTREAM_DEB)",)' \
  "${SCRIPT_DIR}/../Makefile" \
  || fail "make windows-installer does not hand WINDOWS_INSTALLER_HSTREAM_DEB to the builder"

for platform in "${RELEASE_PLATFORMS[@]}"; do
  platform_label "${platform}" >/dev/null \
    || fail "no release-notes label for platform '${platform}'"
done

# One "release tag already exists" covered three unrelated states, so the
# classifier has to keep them apart. A lookup that could not answer is its own
# answer: every recovery the publisher prints from here deletes something.
expect_equal "$(classify_release_tag_collision absent absent absent)" "none" \
  "nothing exists anywhere"
expect_equal "$(classify_release_tag_collision published present absent)" "published" \
  "a published release"
expect_equal "$(classify_release_tag_collision draft absent absent)" "draft" \
  "a draft holding the tag name before the tag exists"
expect_equal "$(classify_release_tag_collision absent present absent)" "remote-tag" \
  "a tag on origin whose release creation failed"
expect_equal "$(classify_release_tag_collision absent absent present)" "local-tag" \
  "a tag left behind in this clone"
expect_equal "$(classify_release_tag_collision unknown absent absent)" "unknown-release" \
  "an unanswered release lookup is not an absent release"
expect_equal "$(classify_release_tag_collision absent unknown present)" "unknown-remote" \
  "an unanswered remote lookup is not an absent tag"

# The release lookup reads gh's own output, so pin what it expects: anything
# other than a confirmed "not found" has to come back unknown, or a GitHub
# outage turns into deletion advice. Stubbed rather than live, but the real
# responses were checked against this repository.
expect_release_state() {
  local expected="$1" label="$2" stub="$3"
  local actual
  actual="$(
    eval "gh() { ${stub}; }"
    github_release_state owner/repo v1.0.0
  )"
  expect_equal "${actual}" "${expected}" "${label}"
}
expect_release_state absent "gh reporting no such release" \
  'echo "release not found" >&2; return 1'
expect_release_state published "a real release" 'echo false'
expect_release_state draft "a draft holding the tag name" 'echo true'
expect_release_state unknown "an API error is not an absent release" \
  'echo "HTTP 503: unavailable" >&2; return 1'
# gh writes diagnostics to stderr on success too; merging the streams would
# make this draft read as a published release.
expect_release_state draft "a draft reported alongside stderr output" \
  'echo true; echo "warning: using cached credentials" >&2'
expect_release_state unknown "a successful call that did not answer the question" \
  'echo "null"'

# --generate-notes on its own starts the changelog at the previous tag, so a
# release deleted without its tag drops that tag's commits out of every later
# changelog. v0.1.5 is the real case: the tag is still on origin, the release
# is not, and v0.1.6 opened its notes at a tag nobody can download.
RELEASE_LISTING=$'v0.1.14\nv0.1.13\nv0.1.12\nv0.1.11\nv0.1.10\nv0.1.9\nv0.1.8\nv0.1.7\nv0.1.6\nv0.1.4\nv0.1.3\nv0.1.2\npretrained-assets-v1'
# The stub reads the listing from a file rather than a variable: a prefix
# assignment would put it in the environment, and the large case below is big
# enough that every external awk and sort then fails to exec. It is defined
# directly rather than through eval so a path containing a space still names
# one file.
notes_listing_file="$(mktemp "${TEST_TMPDIR:-/tmp}/publish-listing-XXXXXX")"
expect_notes_start_tag() {
  local expected="$1" tag="$2" listing="$3" label="$4"
  local actual
  printf '%s\n' "${listing}" > "${notes_listing_file}"
  actual="$(
    gh() { cat "${notes_listing_file}"; }
    previous_published_release_tag owner/repo "${tag}"
  )" || fail "${label}: the listing was reported as a failure"
  expect_equal "${actual}" "${expected}" "${label}"
}
expect_notes_start_tag v0.1.14 v0.1.15 "${RELEASE_LISTING}" \
  "the next release starts at the newest published one"
expect_notes_start_tag v0.1.4 v0.1.6 "${RELEASE_LISTING}" \
  "a tag whose release was deleted is skipped, not used as the baseline"
# Target v0.2.0 rather than v0.1.11: a plain lexical sort happens to answer
# v0.1.10 for v0.1.11 too, so that target would pass whether or not the
# versions were ordered numerically.
expect_notes_start_tag v0.1.10 v0.2.0 $'v0.1.9\nv0.1.10' \
  "versions are ordered numerically, not as text"
expect_notes_start_tag v0.1.14 v0.2.0 "${RELEASE_LISTING}" \
  "a gap in the numbering does not reach past the newest release"
expect_notes_start_tag v0.1.3 v0.1.4 "${RELEASE_LISTING}" \
  "a baseline is never a release above the tag being published"
expect_notes_start_tag "" v0.1.0 "" \
  "no earlier release leaves nothing to start from"
expect_notes_start_tag "" v0.1.0 "pretrained-assets-v1" \
  "an asset bundle is not a version to start from"
# sort -V compares a zero-padded spelling equal to the plain one. Validating
# after the sort let the padded spelling win the comparison and then be thrown
# away, dropping v0.1.14 and republishing changes it already covered.
expect_notes_start_tag v0.1.14 v0.1.15 $'v0.1.014\nv0.1.14\nv0.1.13' \
  "a padded spelling does not displace the release it compares equal to"

# Stopping at the target instead of reading to the end SIGPIPEs sort when more
# than a pipe buffer still sorts above it. The answer is still right, but
# pipefail turns it into a failed lookup and the publisher falls back to
# exactly the baseline this is meant to avoid. These have to be real versions
# above v0.1.15, not junk: the filter ahead of sort drops anything else, and
# then nothing is left to block on. expect_notes_start_tag fails the run on a
# nonzero status, so the size is the whole point of this case.
long_listing="$(
  padding="$(printf '%0.s9' {1..200})"
  for index in {1..3000}; do printf 'v9.0.%s%s\n' "${padding}" "${index}"; done
  printf 'v0.1.14\nv0.1.13\n'
)"
expect_notes_start_tag v0.1.14 v0.1.15 "${long_listing}" \
  "a listing larger than the pipe buffer is not reported as a failed lookup"
rm -f "${notes_listing_file}"

# Empty output means there is no earlier published release. A failed lookup has
# to be told apart from that, because only one of the two is worth warning
# about: GitHub's own baseline is right for a first release and wrong for a
# release whose predecessor was deleted.
if (
  eval 'gh() { echo "HTTP 503: unavailable" >&2; return 1; }'
  previous_published_release_tag owner/repo v0.1.15 >/dev/null 2>&1
); then
  fail "a failed release listing was reported as success"
fi

# A draft holds a tag name that may not exist yet, and a baseline GitHub cannot
# resolve is a validation error rather than something to fall back from. The
# listing is paginated because gh orders releases by creation time, so any cap
# is a window on recent releases rather than on the version history.
listing_args="$(
  eval 'gh() { printf "%s\n" "$*" >&2; }'
  previous_published_release_tag owner/repo v0.1.15 2>&1 >/dev/null
)"
[[ "${listing_args}" == *"select(.draft | not)"* ]] \
  || fail "the release listing does not exclude drafts: ${listing_args}"
[[ "${listing_args}" == *"--paginate"* ]] \
  || fail "the release listing is capped instead of paginated: ${listing_args}"
[[ "${listing_args}" == *"repos/owner/repo/releases"* ]] \
  || fail "the release listing does not name the repository: ${listing_args}"

# The notes are generated here rather than through gh's --notes-start-tag, so
# that a baseline GitHub rejects costs the changelog instead of the publish.
# The tag is already pushed and every package built by then.
notes_body="$(
  eval 'gh() { printf "## What'"'"'s Changed\n* a change\n"; }'
  generated_release_notes owner/repo v0.1.15 v0.1.14
)" || fail "generated notes were reported as a failure"
expect_equal "${notes_body}" "$(printf "## What's Changed\n* a change")" \
  "the generated changelog is returned verbatim"
# The stub answers on stderr only, so the helper correctly reports no notes;
# the arguments it asked for are what this checks.
notes_args="$(
  eval 'gh() { printf "%s\n" "$*" >&2; }'
  generated_release_notes owner/repo v0.1.15 v0.1.14 2>&1 >/dev/null
)" || true
[[ "${notes_args}" == *"previous_tag_name=v0.1.14"* ]] \
  || fail "the notes request does not name the baseline: ${notes_args}"
[[ "${notes_args}" == *"tag_name=v0.1.15"* ]] \
  || fail "the notes request does not name the release: ${notes_args}"
# Without the projection gh answers with the whole JSON object, and the
# publisher would paste that into a Markdown release body.
[[ "${notes_args}" == *"--jq .body"* ]] \
  || fail "the notes request does not project .body: ${notes_args}"
for stub in 'echo "HTTP 422: no commits between" >&2; return 1' 'printf ""'; do
  if (
    eval "gh() { ${stub}; }"
    generated_release_notes owner/repo v0.1.15 v0.1.14 >/dev/null 2>&1
  ); then
    fail "a changelog GitHub would not produce was reported as success: ${stub}"
  fi
done

# The body always reaches gh through a file. A changelog spanning several
# deleted releases does not fit in one argument, and the E2BIG would land
# after the tag is pushed and every package is built.
notes_body_file="$(mktemp "${TEST_TMPDIR:-/tmp}/publish-body-XXXXXX")"
PREAMBLE="$(printf 'Product blurb.\n\n[Overview](https://example.invalid/)')"
CHANGELOG="$(printf "## What's Changed\n* a change by @someone in #1")"
# $1 is the release listing gh answers with, $2 the generated changelog, or
# "fail" from either to make that request report an error.
expect_notes_arguments() {
  # Prefixed names: bash scopes dynamically, and write_release_notes_body has
  # locals of its own called listing and changelog that would shadow these
  # inside the stub.
  local stub_listing="$1" stub_changelog="$2" expected_mode="$3" expected_body="$4"
  local expected_warning="$5" label="$6"
  local actual_mode="" warnings=""
  : > "${notes_body_file}"
  local warnings_file
  warnings_file="$(mktemp "${TEST_TMPDIR:-/tmp}/publish-warn-XXXXXX")"
  actual_mode="$(
    # Plain ifs, not '[[ ]] && return': a false test ends the AND-list with
    # status 1, and errexit then fails the stub itself.
    gh() {
      if [[ "$1" == "api" && "$2" == "-X" ]]; then
        if [[ "${stub_changelog}" == "fail" ]]; then return 1; fi
        printf '%s\n' "${stub_changelog}"
      else
        if [[ "${stub_listing}" == "fail" ]]; then return 1; fi
        printf '%s\n' "${stub_listing}"
      fi
    }
    # Redirected here rather than on the assignment: expansion happens before
    # a redirection on the assignment applies, so the warnings would escape to
    # the test's own stderr and every fallback would look silent.
    write_release_notes_body owner/repo v0.1.15 "${PREAMBLE}" "${notes_body_file}" v0.1.14 \
      2>"${warnings_file}"
  )" || fail "${label}: writing the body was reported as a failure"
  warnings="$(cat "${warnings_file}")"
  rm -f "${warnings_file}"
  expect_equal "${actual_mode}" "${expected_mode}" "${label}: mode"
  # cmp, not "$(cat ...)": command substitution strips trailing newlines, and
  # whether the body ends in one is exactly what the join has to get right.
  printf '%s' "${expected_body}" > "${notes_body_file}.expected"
  cmp -s "${notes_body_file}.expected" "${notes_body_file}" \
    || fail "${label}: body differs: $(cmp "${notes_body_file}.expected" "${notes_body_file}" 2>&1)"
  rm -f "${notes_body_file}.expected"
  # Silence is only correct when nothing was lost. Every path that gives up
  # part of the range has to say so, including the one that still returns a
  # complete body because it replaced the entries with a link.
  if [[ "${expected_warning}" == warns && -z "${warnings}" ]]; then
    fail "${label}: gave up part of the changelog without warning"
  fi
  if [[ "${expected_warning}" == silent && -n "${warnings}" ]]; then
    fail "${label}: warned about a changelog it produced correctly: ${warnings}"
  fi
}
expect_notes_arguments "${RELEASE_LISTING}" "${CHANGELOG}" \
  generated "$(printf '%s\n\n%s' "${PREAMBLE}" "${CHANGELOG}")" silent \
  "a resolved baseline puts preamble, blank line and changelog in the file"
expect_notes_arguments fail "${CHANGELOG}" fallback "${PREAMBLE}" warns \
  "a failed listing falls back with the preamble alone"
expect_notes_arguments "${RELEASE_LISTING}" fail fallback "${PREAMBLE}" warns \
  "a refused changelog falls back with the preamble alone"
# The case this whole change exists for, taken to its limit: every earlier
# release deleted, their tags still on origin. Nothing can be resolved, so the
# fallback is all that is left -- but it must not be silent.
expect_notes_arguments "" "${CHANGELOG}" fallback "${PREAMBLE}" warns \
  "no published release below the tag still warns when origin has earlier ones"
# GitHub answers 422 past its body limit, after the tag is pushed. Falling
# back to --generate-notes would not help: GitHub would pick this same
# baseline and generate this same oversized changelog. The link is the only
# way to keep the range reachable, and it is what GitHub's own notes end with.
expect_notes_arguments "${RELEASE_LISTING}" \
  "$(printf '## Changed\n%*s' "${MAXIMUM_RELEASE_BODY_BYTES}" '')" \
  generated \
  "$(printf '%s\n\n**Full Changelog**: https://github.com/owner/repo/compare/v0.1.14...v0.1.15' \
    "${PREAMBLE}")" \
  warns \
  "a changelog past GitHub's body limit becomes a link to the same range"
expect_notes_arguments "${RELEASE_LISTING}" \
  "$(printf '%*s' "$((MAXIMUM_RELEASE_BODY_BYTES - ${#PREAMBLE} - 2))" '')" \
  generated \
  "$(printf '%s\n\n%*s' "${PREAMBLE}" "$((MAXIMUM_RELEASE_BODY_BYTES - ${#PREAMBLE} - 2))" '')" \
  silent \
  "a changelog exactly at the limit is still sent"
# Both fixtures above size themselves from the constant, so they would follow
# a typo in it. Pin the external number once, here.
expect_equal "${MAXIMUM_RELEASE_BODY_BYTES}" 125000 \
  "the release body limit still matches the one GitHub enforces"
# Bytes, not characters: ${#body} counts code points under a UTF-8 locale and
# bytes under C, so the same body would be accepted or rejected depending on
# how the publisher's shell happened to be configured.
# This body is exactly at the limit in code points and one over it in bytes,
# so the two counts disagree about it and only one of them is deliberate.
multibyte_changelog="$(printf '%*s' "$((MAXIMUM_RELEASE_BODY_BYTES - ${#PREAMBLE} - 3))" '')é"
expect_notes_arguments "${RELEASE_LISTING}" "${multibyte_changelog}" \
  generated \
  "$(printf '%s\n\n**Full Changelog**: https://github.com/owner/repo/compare/v0.1.14...v0.1.15' \
    "${PREAMBLE}")" \
  warns \
  "a multibyte body is measured in bytes, not in the locale's characters"

# The historical case driven through the writer, with the two tags distinct:
# origin still has v0.1.5, its release is gone, so the notes have to be asked
# for from v0.1.4. Every fixture above passes one tag as both the target's
# predecessor and origin's newest, so none of them would notice the writer
# requesting origin's newest tag instead of the baseline it resolved.
requested_baseline="$(
  gh() {
    if [[ "$1" == "api" && "$2" == "-X" ]]; then
      printf '%s\n' "$*" >&2
      printf 'a changelog\n'
    else
      printf '%s\n' "${RELEASE_LISTING}"
    fi
  }
  write_release_notes_body owner/repo v0.1.6 "${PREAMBLE}" "${notes_body_file}" v0.1.5 \
    2>&1 >/dev/null
)"
[[ "${requested_baseline}" == *"previous_tag_name=v0.1.4"* ]] \
  || fail "the notes were not requested from the resolved baseline: ${requested_baseline}"
[[ "${requested_baseline}" != *"previous_tag_name=v0.1.5"* ]] \
  || fail "the notes were requested from the tag whose release was deleted"

# A repository publishing its first release has nothing to lose and nothing to
# say about it. ${newest_tag} empty is what separates it from the case above.
first_release_warnings="$(
  gh() { printf '\n'; }
  write_release_notes_body owner/repo v0.1.0 "${PREAMBLE}" "${notes_body_file}" "" 2>&1 >/dev/null
)"
[[ -z "${first_release_warnings}" ]] \
  || fail "a repository's first release warned about a baseline: ${first_release_warnings}"

# An unwritable body file is the one thing this reports as a failure: the
# caller cannot publish an empty release body.
if (
  gh() { printf '%s\n' "${RELEASE_LISTING}"; }
  write_release_notes_body owner/repo v0.1.15 "${PREAMBLE}" \
    "${notes_body_file}/not-a-directory/body.md" v0.1.14 >/dev/null 2>&1
); then
  fail "an unwritable release body was reported as success"
fi
rm -f "${notes_body_file}"

# Each message has to carry the command that clears the state it describes,
# and the local-tag case has to show both commits: that is what separates a
# leftover from a tag someone created on purpose.
local_report="$(report_release_tag_collision local-tag v1.2.3 owner/repo abc1234 def5678 "" 2>&1)"
[[ "${local_report}" == *"git tag -d v1.2.3"* ]] \
  || fail "the local-tag message does not say how to remove the tag"
[[ "${local_report}" == *abc1234* && "${local_report}" == *def5678* ]] \
  || fail "the local-tag message does not contrast the stray tag with HEAD"
remote_report="$(report_release_tag_collision remote-tag v1.2.3 owner/repo "" def5678 "" 2>&1)"
[[ "${remote_report}" == *"make delete-release RELEASE_TAG=v1.2.3"* ]] \
  || fail "the remote-tag message does not say how to drop the tag"
[[ "${remote_report}" == *"in progress"* ]] \
  || fail "the remote-tag message offers deletion without warning about a live publish"
# Deleting the tag alone does not unblock a retry; the staging directory stops
# the next run a few lines later.
staged_report="$(report_release_tag_collision local-tag v1.2.3 owner/repo abc1234 def5678 /tmp/staged 2>&1)"
[[ "${staged_report}" == *"/tmp/staged"* ]] \
  || fail "a leftover staging directory is not mentioned in the recovery advice"

# Publishing the tag is two steps, and anything that ends the process between
# them leaves a tag the next run cannot get past: the version comes from the
# remote, so a local-only tag is never counted but still collides.
tag_repo="$(mktemp -d "${TEST_TMPDIR:-/tmp}/publish-tag-XXXXXX")"
trap 'rm -rf "${tag_repo}"' EXIT
# Redirecting the config files is not enough on its own: an inherited
# GIT_CONFIG would send the fixture's config writes to the developer's own
# file, and GIT_CONFIG_COUNT can rewrite the fixture's remote URL.
unset GIT_CONFIG GIT_CONFIG_COUNT GIT_CONFIG_PARAMETERS GIT_DIR GIT_WORK_TREE \
  GIT_COMMON_DIR GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_ALTERNATE_OBJECT_DIRECTORIES \
  GIT_NAMESPACE GIT_CEILING_DIRECTORIES
export GIT_CONFIG_GLOBAL="${tag_repo}/gitconfig" GIT_CONFIG_SYSTEM=/dev/null
export HOME="${tag_repo}/home"
mkdir -p "${HOME}"
: > "${GIT_CONFIG_GLOBAL}"
work="${tag_repo}/work"
git init --quiet --bare "${tag_repo}/remote.git"
git init --quiet "${work}"
git -C "${work}" config user.email "release-test@example.com"
git -C "${work}" config user.name "Release Test"
git -C "${work}" commit --quiet --allow-empty -m "base commit"
work_head="$(git -C "${work}" rev-parse HEAD)"

expect_no_tag() {
  local tag="$1" label="$2"
  if git -C "${work}" rev-parse -q --verify "refs/tags/${tag}" >/dev/null; then
    fail "${label}: ${tag} was left behind in the local clone"
  fi
}

# An unreachable remote: the push fails on its own.
( cd "${work}" && push_release_tag v9.9.9 "${work_head}" "${tag_repo}/missing.git" ) \
  && fail "push_release_tag reported success against an unreachable remote"
expect_no_tag v9.9.9 "a failed push"

# A tag that appeared between the final check and this call belongs to someone
# else. Pushing it would attach these packages to another commit, and the
# cleanup must not delete it either.
other_head="$(git -C "${work}" commit --quiet --allow-empty -m "another commit" \
  && git -C "${work}" rev-parse HEAD)"
git -C "${work}" tag -a v9.9.6 -m "someone else's tag" "${other_head}"
( cd "${work}" && push_release_tag v9.9.6 "${work_head}" "${tag_repo}/remote.git" ) \
  && fail "push_release_tag pushed a tag it did not create"
expect_equal "$(git -C "${work}" rev-parse "refs/tags/v9.9.6^{commit}")" "${other_head}" \
  "a tag this run did not create was left untouched"
if git -C "${tag_repo}/remote.git" rev-parse -q --verify refs/tags/v9.9.6 >/dev/null; then
  fail "a tag this run did not create was pushed to the remote"
fi

# Losing the race the other way: the name is free at the check and taken by
# the time this run creates it. The tag now under that name belongs to
# whoever won, so the cleanup has to keep its hands off it.
git -C "${work}" tag -a v9.9.4 -m "the race winner's tag" "${other_head}"
race_status=0
(
  cd "${work}"
  precheck_done=0
  git() {
    if [[ "${1:-}" == "rev-parse" && "$*" == *"refs/tags/v9.9.4"* && "${precheck_done}" -eq 0 ]]; then
      precheck_done=1
      return 1
    fi
    if [[ "${1:-}" == "tag" && "${2:-}" == "-a" ]]; then
      return 128
    fi
    command git "$@"
  }
  push_release_tag v9.9.4 "${work_head}" "${tag_repo}/remote.git"
) >/dev/null 2>&1 || race_status=$?
[[ "${race_status}" -ne 0 ]] || fail "push_release_tag succeeded after losing the creation race"
expect_equal "$(git -C "${work}" rev-parse "refs/tags/v9.9.4^{commit}")" "${other_head}" \
  "the tag that won the creation race survived"

# Interrupted mid-push, which is how the tag survived before: the old code
# only cleaned up when git push returned a failing status. SIGTERM rather than
# SIGINT, because a shell started as a background job inherits SIGINT ignored
# and then cannot install the handler at all.
signal_status=0
(
  cd "${work}"
  git() {
    if [[ "${1:-}" == "push" ]]; then
      kill -TERM "${BASHPID}"
      # Reaching this line means the signal was swallowed and the real push
      # is about to happen, which would make the case pass for the wrong
      # reason. The distinct status says so.
      exit 70
    fi
    command git "$@"
  }
  push_release_tag v9.9.8 "${work_head}" "${tag_repo}/remote.git"
) || signal_status=$?
expect_equal "${signal_status}" "143" "an interrupted push exits on the signal"
expect_no_tag v9.9.8 "an interrupted push"

# The same interrupt after the remote accepted the push: the tag is on the
# remote now, so the cleanup has to leave the local copy alone.
accepted_status=0
(
  cd "${work}"
  git() {
    if [[ "${1:-}" == "push" ]]; then
      command git "$@"
      kill -TERM "${BASHPID}"
      exit 70
    fi
    command git "$@"
  }
  push_release_tag v9.9.5 "${work_head}" "${tag_repo}/remote.git"
) >/dev/null 2>&1 || accepted_status=$?
expect_equal "${accepted_status}" "143" "an interrupt after a successful push exits on the signal"
git -C "${work}" rev-parse -q --verify refs/tags/v9.9.5 >/dev/null \
  || fail "the cleanup deleted a tag the remote had already accepted"

# The tag is created by name and its id read back by name, so a replacement
# in that gap would be adopted and pushed under packages built from another
# commit. The read-back has to peel to this run's revision, and a tag that
# does not is left where it is rather than deleted.
replaced_status=0
(
  cd "${work}"
  git() {
    if [[ "${1:-}" == "tag" && "${2:-}" == "-a" ]]; then
      command git tag -a "$3" -m "a replacement tag" "${other_head}"
      return 0
    fi
    command git "$@"
  }
  push_release_tag v9.9.2 "${work_head}" "${tag_repo}/remote.git"
) >/dev/null 2>&1 || replaced_status=$?
[[ "${replaced_status}" -ne 0 ]] || fail "push_release_tag pushed a tag off this run's revision"
expect_equal "$(git -C "${work}" rev-parse "refs/tags/v9.9.2^{commit}")" "${other_head}" \
  "a tag pointing somewhere else was left in place"
if git -C "${tag_repo}/remote.git" rev-parse -q --verify refs/tags/v9.9.2 >/dev/null; then
  fail "a tag off this run's revision reached the remote"
fi

# A push that reaches the remote and then reports failure: the acknowledgement
# can be lost after origin has already installed the ref, so the cleanup has
# to ask the remote rather than trust the exit status.
lost_ack_status=0
(
  cd "${work}"
  git() {
    if [[ "${1:-}" == "push" ]]; then
      command git "$@"
      return 1
    fi
    command git "$@"
  }
  push_release_tag v9.9.3 "${work_head}" "${tag_repo}/remote.git"
) >/dev/null 2>&1 || lost_ack_status=$?
[[ "${lost_ack_status}" -ne 0 ]] || fail "push_release_tag ignored a failing push"
git -C "${work}" rev-parse -q --verify refs/tags/v9.9.3 >/dev/null \
  || fail "a failed push deleted a tag the remote had already accepted"

# The ordinary success path keeps the tag on both sides.
( cd "${work}" && push_release_tag v9.9.7 "${work_head}" "${tag_repo}/remote.git" ) \
  || fail "push_release_tag failed against a reachable remote"
git -C "${work}" rev-parse -q --verify refs/tags/v9.9.7 >/dev/null \
  || fail "a pushed release tag was deleted from the local clone"
git -C "${tag_repo}/remote.git" rev-parse -q --verify refs/tags/v9.9.7 >/dev/null \
  || fail "the release tag never reached the remote"

# The state lookup the classifier runs on, against a real remote.
expect_equal "$(remote_tag_state "${tag_repo}/remote.git" v9.9.7)" "present" \
  "a tag the remote has"
expect_equal "$(remote_tag_state "${tag_repo}/remote.git" v0.0.0)" "absent" \
  "a tag the remote does not have"
expect_equal "$(remote_tag_state "${tag_repo}/missing.git" v0.0.0)" "unknown" \
  "a remote that cannot be reached is not an absent tag"

rm -rf "${tag_repo}"
trap - EXIT

# Stage a Jetson-excluded release the way the publisher does and check that
# what it hashes is exactly what it uploads, with no stray glob. The staging
# directory carries an ampersand on purpose: "${staged_assets[@]/#/${dir}/}"
# would drop it under bash 5.2's patsub_replacement and name files that do not
# exist, and only after the release tag had already been pushed.
staging="$(mktemp -d "${TEST_TMPDIR:-/tmp}/publish-r&d-XXXXXX")"
trap 'rm -rf "${staging}"' EXIT
[[ "${staging}" == *"r&d"* ]] || fail "the staging path lost its ampersand before the test ran"
staged_assets=(
  "hstream_v1.2.3_ubuntu24.04_amd64.deb"
  "hstream_v1.2.3_ubuntu26.04_amd64.deb"
  "hstream_v1.2.3_windows-wsl-setup.exe"
  "install-hstream-deb.sh"
)
for asset in "${staged_assets[@]}"; do
  printf 'contents of %s\n' "${asset}" > "${staging}/${asset}"
done

# These two loops are the publisher's, verbatim.
checksum_names=()
for asset in "${staged_assets[@]}"; do
  checksum_names+=("./${asset}")
done
release_assets=()
for asset in "${staged_assets[@]}"; do
  release_assets+=("${staging}/${asset}")
done
release_assets+=("${staging}/SHA256SUMS")

(cd "${staging}" && sha256sum "${checksum_names[@]}" > SHA256SUMS)
(cd "${staging}" && sha256sum --check --status SHA256SUMS) \
  || fail "the staged checksum file does not verify"
expect_equal "$(wc -l < "${staging}/SHA256SUMS")" "${#staged_assets[@]}" \
  "every staged asset is hashed exactly once"
if grep -q '[*]' "${staging}/SHA256SUMS"; then
  fail "an unexpanded glob reached SHA256SUMS"
fi
for asset in "${release_assets[@]}"; do
  [[ -f "${asset}" ]] || fail "upload list names a file that does not exist: ${asset}"
done
expect_equal "${#release_assets[@]}" "$((${#staged_assets[@]} + 1))" \
  "the upload list is the staged assets plus SHA256SUMS"

# Every name in SHA256SUMS must be uploaded, so a consumer can verify what it
# downloaded against the entry that describes it. Checking that each name is
# in the upload list, not merely on disk, is what separates the two: the
# staging directory holds files that are deliberately neither.
for checksum_name in $(awk '{ print $2 }' "${staging}/SHA256SUMS"); do
  checksum_asset="${staging}/${checksum_name#./}"
  asset_is_uploaded=0
  for asset in "${release_assets[@]}"; do
    if [[ "${asset}" == "${checksum_asset}" ]]; then
      asset_is_uploaded=1
      break
    fi
  done
  [[ "${asset_is_uploaded}" -eq 1 ]] \
    || fail "SHA256SUMS names a file that is not uploaded: ${checksum_name}"
done

# The publisher writes the release body into this same directory, after the
# checksums and the upload list are built from the explicit asset names. A
# change that globbed the directory instead would hash and upload it.
printf 'release body text\n' > "${staging}/release-notes.md"
(cd "${staging}" && sha256sum --check --status SHA256SUMS) \
  || fail "a file beside the assets invalidated the staged checksums"
expect_equal "$(wc -l < "${staging}/SHA256SUMS")" "${#staged_assets[@]}" \
  "a file beside the assets was hashed"
for asset in "${release_assets[@]}"; do
  if [[ "${asset}" == "${staging}/release-notes.md" ]]; then
    fail "the release body was added to the upload list"
  fi
done
[[ -f "${staging}/release-notes.md" ]] \
  || fail "the release body was removed from the staging directory"

echo "PASS"
