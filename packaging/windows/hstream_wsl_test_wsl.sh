#!/usr/bin/env bash
# A stand-in for wsl.exe, for hstream_wsl_test: hstream-wsl.ps1's functions run
# against it under PowerShell 7 on Linux.  The distribution it stands for is a
# directory, HSTREAM_WSL_TEST_SCENARIO:
#   trace              every call, in order, one per line
#   distro-registered  exists while "the HStream distribution" is registered
#   admin/             the distribution's dpkg database, read by the real
#                      dpkg-query through DPKG_ADMINDIR
#   deepstream-after-installation
#                      what an installation leaves of DeepStream: "installed"
#                      (also when the file is not there), "absent" or "removed"
#
# Real, and unchanged: the bundled helper's --check-artifacts and
# --print-deepstream-requirement (the second against that database) and
# dpkg-query --status.  Emulated: the installation.  The helper's own check
# decides whether it would be refused.  On success HStream is written into the
# database as dpkg records an installed package, and DeepStream as the
# scenario says: installed too, not at all, or as dpkg keeps a package that
# was removed with its configuration left.  A script handed to "bash -s" is
# read and dropped, so Ubuntu's preparation never runs.
# This writes into the scenario directory and nowhere else.  The helper it
# runs has dpkg-deb make and remove temporary directories under TMPDIR, which
# the test sets to a directory of its own.
set -u
scenario="${HSTREAM_WSL_TEST_SCENARIO:?}"
printf 'wsl %s\n' "$*" >>"${scenario}/trace"

case "${1:-}" in
  --version) echo "WSL version: 2.7.11.0"; exit 0 ;;
  --status | --set-default-version | --terminate | --unregister) exit 0 ;;
  --list)
    if [[ -e "${scenario}/distro-registered" ]]; then echo "HStream"; fi
    exit 0
    ;;
  --import) : >"${scenario}/distro-registered"; exit 0 ;;
  --distribution) ;;
  *) echo "stand-in wsl: unexpected: $*" >&2; exit 97 ;;
esac
shift 2
if [[ "${1:-}" == --user ]]; then shift 2; fi
if [[ "${1:-}" == -- ]]; then shift; fi
command_name="${1:-}"
shift

# record_installed FILE [STATUS]: the package of a .deb as dpkg records one it
# installed, or with another STATUS.
record_installed() {
  local deb="$1" status="${2:-install ok installed}" depends
  depends="$(dpkg-deb -f "${deb}" Depends 2>/dev/null || true)"
  {
    printf 'Package: %s\nStatus: %s\n' "$(dpkg-deb -f "${deb}" Package)" "${status}"
    printf 'Architecture: %s\nVersion: %s\n' "$(dpkg-deb -f "${deb}" Architecture)" "$(dpkg-deb -f "${deb}" Version)"
    if [[ -n "${depends}" ]]; then printf 'Depends: %s\n' "${depends}"; fi
    printf 'Maintainer: test <test@example.invalid>\nDescription: recorded by the stand-in wsl\n\n'
  } >>"${scenario}/admin/status"
}

case "${command_name}" in
  # The test's "Windows" paths are Linux paths already.
  wslpath) printf '%s\n' "${@: -1}" ;;
  /bin/grep | grep | sh | /usr/bin/test | /usr/bin/xdg-user-dirs-update) exit 0 ;;
  dpkg-query) DPKG_ADMINDIR="${scenario}/admin" exec dpkg-query "$@" ;;
  bash)
    if [[ "${1:-}" == -s ]]; then
      cat >/dev/null
      exit 0
    fi
    helper="$1"
    shift
    case " $* " in
      *" --check-artifacts "*) exec bash "${helper}" "$@" ;;
      *" --print-deepstream-requirement "*) DPKG_ADMINDIR="${scenario}/admin" exec bash "${helper}" "$@" ;;
      *)
        bash "${helper}" --check-artifacts "$@" >/dev/null || exit $?
        outcome="$(cat "${scenario}/deepstream-after-installation" 2>/dev/null || echo installed)"
        for argument in "$@"; do
          case "${argument}" in
            --hstream-deb=*) record_installed "${argument#*=}" ;;
            --deepstream-deb=*)
              case "${outcome}" in
                installed) record_installed "${argument#*=}" ;;
                removed) record_installed "${argument#*=}" "deinstall ok config-files" ;;
                absent) ;;
                *) echo "stand-in wsl: unknown outcome: ${outcome}" >&2; exit 97 ;;
              esac
              ;;
          esac
        done
        ;;
    esac
    ;;
  *) echo "stand-in wsl: unexpected command: ${command_name} $*" >&2; exit 97 ;;
esac
