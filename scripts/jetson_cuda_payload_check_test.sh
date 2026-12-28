#!/usr/bin/env bash
set -euo pipefail

check_script=$1
test_root=$(mktemp -d "${TEST_TMPDIR:-/tmp}/cuda-payload-check-test.XXXXXX")
trap 'rm -rf "${test_root}"' EXIT
inspector=${test_root}/cuobjdump
# A stand-in for cuobjdump that answers by the file's name, in the SDK's own words.
cat > "${inspector}" <<'INSPECTOR'
#!/usr/bin/env bash
mode=$1
elf=$2
no_elf() { echo "cuobjdump info    : No ELF file found to extract from '${elf}'. You may try with -all option." >&2; }
no_ptx() { echo "cuobjdump info    : No PTX file found to extract from '${elf}'. You may try with -all option." >&2; }
cubins() { local n=0 arch; for arch in "$@"; do n=$((n + 1)); echo "ELF file    ${n}: ${elf}.${n}.${arch}.cubin"; done; }
ptx() { local n=0 arch; for arch in "$@"; do n=$((n + 1)); echo "PTX file    ${n}: ${elf}.${n}.${arch}.ptx"; done; }
listing() {  # listing "NATIVE TARGETS" "PTX TARGETS"
  local native ptx
  read -r -a native <<< "$1"
  read -r -a ptx <<< "$2"
  if [[ ${mode} == --list-elf ]]; then
    if [[ ${#native[@]} -eq 0 ]]; then no_elf; else cubins "${native[@]}"; fi
  else
    if [[ ${#ptx[@]} -eq 0 ]]; then no_ptx; else ptx "${ptx[@]}"; fi
  fi
}
case "${elf}" in
  orin | orin-plugin) listing 'sm_87 sm_87' 'sm_87 sm_87' ;;
  ptx-only) listing '' 'sm_87' ;;
  native-only) listing 'sm_87' '' ;;
  other-native) listing 'sm_87 sm_72' 'sm_87' ;;
  wrong-native) listing 'sm_72' 'sm_87' ;;
  other-ptx) listing 'sm_87' 'sm_87 sm_75' ;;
  wrong-ptx) listing 'sm_87' 'sm_75' ;;
  host-only)
    echo "cuobjdump info    : File '${elf}' does not contain device code" >&2
    ;;
  host-only-fatal)
    echo "cuobjdump fatal   : File '${elf}' does not contain device code" >&2
    exit 255
    ;;
  missing)
    echo "cuobjdump fatal   : Could not open input file '${elf}'" >&2
    exit 255
    ;;
  broken)
    echo "cuobjdump fatal   : Invalid ELF file '${elf}'" >&2
    exit 1
    ;;
  unlisted-native | unlisted-ptx)  # one of the two listings fails; the other is a sound binary's
    if [[ ${elf}${mode} == unlisted-native--list-elf || ${elf}${mode} == unlisted-ptx--list-ptx ]]; then
      echo "cuobjdump fatal   : Could not list '${elf}'" >&2
      exit 1
    fi
    listing 'sm_87' 'sm_87'
    ;;
  *) exit 2 ;;
esac
INSPECTOR
chmod +x "${inspector}"

accepted() {  # accepted SUMMARY ELF...
  local summary=$1
  shift
  if ! "${check_script}" "${inspector}" "$@" >"${test_root}/out" 2>"${test_root}/err"; then
    echo "Refused: $*" >&2
    cat "${test_root}/err" >&2
    exit 1
  fi
  if [[ $(< "${test_root}/out") != "${summary}" || -s ${test_root}/err ]]; then
    echo "Unexpected output for: $*" >&2
    cat "${test_root}/out" "${test_root}/err" >&2
    exit 1
  fi
}

refused() {  # refused MESSAGE ELF...
  local message=$1
  shift
  if "${check_script}" "${inspector}" "$@" >"${test_root}/out" 2>"${test_root}/err"; then
    echo "Accepted: $*" >&2
    exit 1
  fi
  if ! grep -qF -- "${message}" "${test_root}/err" || [[ -s ${test_root}/out ]]; then
    echo "Refused without '${message}': $*" >&2
    cat "${test_root}/out" "${test_root}/err" >&2
    exit 1
  fi
}

accepted 'Jetson CUDA payloads: 1 of 1 binaries carry native sm_87 code and compute_87 PTX' orin
accepted 'Jetson CUDA payloads: 2 of 4 binaries carry native sm_87 code and compute_87 PTX' \
  host-only orin host-only-fatal orin-plugin

native='ERROR: Jetson release ELF lacks native sm_87-only CUDA code: '
fallback='ERROR: Jetson release ELF lacks a compute_87-only PTX payload: '
refused "${native}ptx-only" ptx-only
refused "${native}other-native" other-native
refused "${native}wrong-native" wrong-native
refused "${fallback}native-only" native-only
refused "${fallback}other-ptx" other-ptx
refused "${fallback}wrong-ptx" wrong-ptx
# Every binary is looked at, wherever it stands in the list.
refused "${native}ptx-only" orin ptx-only
refused "${fallback}native-only" host-only orin native-only orin-plugin
refused "${native}ptx-only" ptx-only orin

none='ERROR: no CUDA payloads were found in the Jetson release binaries.'
refused "${none}" host-only host-only-fatal
refused "${none}"

stopped() {  # stopped MESSAGE ELF...: the inspector failed, and the check ended there without a verdict of its own
  refused "$@"
  if grep -q '^ERROR: ' "${test_root}/err"; then
    echo "Went on after the inspector failed: ${*:2}" >&2
    cat "${test_root}/err" >&2
    exit 1
  fi
}

stopped "Could not open input file 'missing'" orin missing
stopped "Invalid ELF file 'broken'" broken orin
stopped "Could not list 'unlisted-native'" unlisted-native
stopped "Could not list 'unlisted-ptx'" orin unlisted-ptx
echo 'CUDA payload check takes native Orin code beside Orin PTX and refuses every other payload'
