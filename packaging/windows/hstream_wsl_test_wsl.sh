#!/usr/bin/env bash
# A stand-in for wsl.exe, for hstream_wsl_test: hstream-wsl.ps1's functions run
# against it under PowerShell 7 on Linux.  The distribution it stands for is a
# directory, HSTREAM_WSL_TEST_SCENARIO:
#   trace              every call, in order, one per line
#   distro-registered  exists while "the HStream distribution" is registered
#   admin/             the distribution's dpkg database, read by the real
#                      dpkg-query through DPKG_ADMINDIR
#
# Real, and unchanged: the bundled helper's --check-artifacts and
# --print-deepstream-requirement (the second against that database) and
# dpkg-query --status.  Emulated: the installation.  The helper's own check
# decides whether it would be refused, and on success the two packages are
# written into the database as dpkg records an installed package.  A script
# handed to "bash -s" is read and dropped, so Ubuntu's preparation never runs.
# Nothing outside the scenario directory is written.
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

# record_installed FILE: the package of a .deb, as dpkg records one it installed.
record_installed() {
  local deb="$1" depends
  depends="$(dpkg-deb -f "${deb}" Depends 2>/dev/null || true)"
  {
    printf 'Package: %s\nStatus: install ok installed\n' "$(dpkg-deb -f "${deb}" Package)"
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
        for argument in "$@"; do
          case "${argument}" in
            --deepstream-deb=* | --hstream-deb=*) record_installed "${argument#*=}" ;;
          esac
        done
        ;;
    esac
    ;;
  *) echo "stand-in wsl: unexpected command: ${command_name} $*" >&2; exit 97 ;;
esac
