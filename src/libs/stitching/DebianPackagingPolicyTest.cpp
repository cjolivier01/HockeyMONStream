#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {
std::string read(const char* path) {
  std::ifstream input(path);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

bool contains(const std::string& text, const std::string& token) {
  return text.find(token) != std::string::npos;
}

// How many lines of `text` after its first begin with `prefix`.
int lines_beginning(const std::string& text, const std::string& prefix) {
  const std::string token = "\n" + prefix;
  int count = 0;
  for (std::size_t at = text.find(token); at != std::string::npos; at = text.find(token, at + 1))
    ++count;
  return count;
}

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 13) {
    std::cerr << "FAIL: expected desktop/Jetson/Windows build and release policy inputs\n";
    return 1;
  }
  const std::string bazelrc = read(argv[1]);
  const std::string dockerfile = read(argv[2]);
  const std::string builder = read(argv[3]);
  const std::string packager = read(argv[4]);
  const std::string docker_runner = read(argv[5]);
  const std::string installer = read(argv[6]);
  const std::string jetson_builder = read(argv[7]);
  const std::string publisher = read(argv[8]);
  const std::string windows_builder = read(argv[9]);
  const std::string windows_nsis = read(argv[10]);
  const std::string windows_powershell = read(argv[11]);
  const std::string package_assets = read(argv[12]);
  bool ok = true;
  ok &= expect(
      contains(packager, " perl,") &&
          contains(packager, "${HSTREAM_CLI}.runfiles/$(bazel_repository_directory \"${HSTREAM_CLI}\" exiftool)") &&
          contains(packager, "/share/exiftool/") && contains(packager, "${exiftool_runtime}/lib") &&
          contains(packager, "${exiftool_runtime}/LICENSE"),
      "desktop and Jetson packages must include pinned ExifTool modules, license, and the Perl dependency");
  ok &= expect(
      contains(bazelrc, "build:deb_ubuntu24 --repo_env=CUDA_PATH=/usr/local/cuda-13.2") &&
          !contains(bazelrc, "build:deb_ubuntu24 --repo_env=CUDA_PATH=/usr/local/cuda-12"),
      "Ubuntu 24 package config must use the same CUDA 13.2 ABI as DeepStream 9.1");
  ok &= expect(
      contains(bazelrc, "build:deb_ubuntu24 --features=-default_link_flags") &&
          contains(bazelrc, "build:deb_ubuntu26 --features=-default_link_flags") &&
          !contains(bazelrc, "build:jetson --linkopt=-l:libsystemd.so.0"),
      "desktop package linkers must omit unused transitive libraries and Jetson must not inject libsystemd into every ELF");
  ok &= expect(
      contains(bazelrc, "build:deb_ubuntu24 --nostart_end_lib") &&
          contains(bazelrc, "build:deb_ubuntu26 --nostart_end_lib"),
      "desktop package configs turn off the toolchain's default link flags, which select gold on Ubuntu 24.04, so "
      "both must pass --nostart_end_lib to keep --start-lib groups away from GNU ld");
  ok &= expect(
      contains(dockerfile, "cuda-compiler-13-2") && !contains(dockerfile, "cuda-compiler-12") &&
          contains(dockerfile, "\"libnvinfer-headers-dev=${trt_version}\"") &&
          contains(dockerfile, "\"libnvinfer10=${trt_version}\"") && !contains(dockerfile, "Pin-Priority"),
      "package builder must use CUDA 13.2 and transaction-local TensorRT pins without a broad APT pin");
  ok &= expect(
      contains(builder, "TARGET_CUDA_ROOT=/usr/local/cuda-13.2") &&
          !contains(builder, "TARGET_CUDA_ROOT=/usr/local/cuda-12"),
      "every target-OS build must select CUDA 13.2");
  ok &= expect(
      contains(packager, "X-HStream-Target-Ubuntu: ${TARGET_UBUNTU}") &&
          contains(packager, "X-HStream-Target-Platform: ${TARGET_PLATFORM}") &&
          contains(packager, "Conflicts: hmstream") && contains(packager, "Replaces: hmstream") &&
          contains(packager, "EXPECTED_CUDA_SONAME") && contains(packager, "unexpected CUDA component ABI") &&
          contains(packager, "pretrained/native-calibration") && contains(packager, "model_cache_root") &&
          contains(packager, "--package-assets --verify") && contains(packager, "--package-assets --print-targets") &&
          contains(packager, "DeDoDe must be locally supplied") &&
          contains(packager, "hockey YOLO checkpoint likewise has no recorded redistribution grant") &&
          !contains(packager, "superpoint-lightglue-k2048-d63a61e3b1667c0b.onnx") &&
          contains(packager, "native_model_licenses") && contains(packager, "Apache-2.0-LICENSE.txt") &&
          contains(packager, "DeDoDe-LICENSE.txt") && contains(packager, "NOTICE.txt"),
      "package must carry platform provenance, enforce each platform's CUDA ABI, and stage verified native models "
      "with their notices");
  // LICENSING.md is the package's copyright file, and it names licence texts by their paths in the repository.
  // Three of them have to be in the package under that path beside it: the two MIT notices, and the text that
  // Apache-2.0 asks to be given with the DeepStream files the application is built on, the pin's LICENSE.
  ok &= expect(
      contains(packager, "install -m 0644 \"${TOPDIR}/LICENSING.md\" \"${package_doc}/copyright\"") &&
          contains(
              packager,
              "install -D -m 0644 \"${TOPDIR}/third_party/deepstream/LICENSE\" \\\n"
              "  \"${package_doc}/third_party/deepstream/LICENSE\"") &&
          contains(packager, "\"${package_doc}/third_party/DeepStream-Yolo-LICENSE.txt\"") &&
          contains(packager, "\"${package_doc}/third_party/DeepStream-samples-MIT.txt\""),
      "desktop and Jetson packages must carry, beside their copyright file, the licence texts it names: DeepStream's "
      "licence file with the Apache-2.0 text, and the two MIT notices");
  // The Docker runner fills the cache it mounts through scripts/package_assets.sh, which a deployment calls too.
  ok &= expect(
      contains(docker_runner, ":/root/.hstream/models:ro") &&
          contains(docker_runner, "MODEL_CACHE_SOURCE=\"$(package_model_cache_dir)\"") &&
          contains(package_assets, "HSTREAM_MODEL_CACHE_DIR"),
      "immutable Docker build must expose the content-addressed native model cache read-only");
  ok &= expect(
      contains(docker_runner, "\nprefetch_package_assets make_deb_docker\n") &&
          contains(package_assets, "setup_pretrained_assets.py") &&
          contains(package_assets, "--redistributable-only") &&
          contains(package_assets, "--model-cache-dir=\"${cache}\"") &&
          contains(package_assets, "configs/ds_hockey_app_config.yaml"),
      "host must prefetch package-owned pretrained assets before the read-only cache is mounted");
  ok &= expect(
      contains(installer, "X-HStream-Target-Ubuntu") && !contains(installer, "libc6 (>= 2.43)") &&
          !contains(installer, "Pin-Priority") && contains(installer, "old_deepstream_packages") &&
          contains(installer, "^deepstream-[0-9]+([.][0-9]+)*$") &&
          contains(installer, "${DEEPSTREAM_PACKAGE}-transition.deb") && contains(installer, "Conflicts") &&
          contains(installer, "Replaces") && !contains(installer, "apt-get remove -y --no-install-recommends") &&
          !contains(installer, "nccl") && !contains(installer, "NCCL"),
      "installer must validate OS provenance, replace older DeepStream atomically, and leave NCCL policy untouched");
  // deploy_test exercises the package matcher with exact names, lookalikes and architecture qualifiers.
  ok &= expect(
      contains(installer, R"sh(expected_removals=(hmstream "${old_deepstream_packages[@]}"))sh") &&
          contains(installer, R"(if removal_is_expected "${removed_package}" "${expected_removals[@]}")"),
      "the install plan must check each proposed removal against hmstream and the superseded DeepStream packages");
  ok &= expect(
      contains(installer, "hstream-cuda-ubuntu2404-compat.gpg") && contains(installer, "disable_cuda_compat_sources") &&
          contains(installer, "disable_installer_managed_cuda_sources") &&
          contains(installer, "CUDA_LEGACY_COMPAT_SOURCE") && contains(installer, "publish_cuda_compat_source") &&
          contains(installer, "restore_compat_source_transition") && contains(installer, "sync -d") &&
          contains(installer, "sync -f") && contains(installer, "Enabled: no") &&
          !contains(installer, "rollback_transaction") &&
          !contains(installer, "install -m 0644 \"${combined_keyring}\" /usr/share/keyrings/cuda-archive-keyring.gpg"),
      "Ubuntu 26 installer must own its key and interruption-safely replace duplicate compatibility sources");
  ok &= expect(
      contains(bazelrc, "\nbuild:deb_jetson --@rules_cuda//cuda:archs=sm_87;compute_87\n") &&
          contains(bazelrc, "\nbuild:jetson --@rules_cuda//cuda:archs=sm_87;compute_87\n") &&
          // One line begins with each of the two names and the flag, and none with the Qt build's name and the flag.
          lines_beginning(bazelrc, "build:deb_jetson --@rules_cuda//cuda:archs") == 1 &&
          lines_beginning(bazelrc, "build:jetson --@rules_cuda//cuda:archs") == 1 &&
          lines_beginning(bazelrc, "build:jetson-qt --@rules_cuda//cuda:archs") == 0 &&
          contains(jetson_builder, "--config=opt --config=deb_jetson") &&
          contains(jetson_builder, "output_base=\"${persistent_cache_root}/output\"") &&
          contains(jetson_builder, "stale_repository_names") &&
          contains(jetson_builder, "${external_root}/@${repository_name}.marker") &&
          !contains(jetson_builder, "--disk_cache") && contains(jetson_builder, "bazelisk --batch") &&
          contains(jetson_builder, "--sandbox_base=\"${sandbox_base}\"") &&
          contains(jetson_builder, "--action_env=TMPDIR=/var/tmp") &&
          contains(jetson_builder, "--sandbox_tmpfs_path=/var/tmp") && contains(jetson_builder, "--list-elf") &&
          // The call as a whole line: nothing stands before it on that line and nothing after it.
          contains(jetson_builder, "\nscripts/jetson_cuda_payload_check.sh \"${cuobjdump}\" \"${cuda_elfs[@]}\"\n") &&
          contains(jetson_builder, "apt-get -s install"),
      "Jetson release packages must contain verified native Orin code beside Orin PTX and pass an install simulation");
  ok &= expect(
      contains(packager, "nvidia-l4t-cuda | libcuda.so.1") &&
          contains(packager, "libopencv (>= %s), libopencv (<< %s)") &&
          contains(packager, "jetson_opencv_upper_version") && !contains(packager, "HSTREAM_HUGIN_TOOLS_DIR") &&
          contains(packager, "hugin-tools") && contains(packager, "enblend") &&
          contains(packager, "libmosquitto1, libcufft-dev-13-2, libcublas-dev-13-2") &&
          contains(jetson_builder, "HSTREAM_TARGET_UBUNTU=24.04") &&
          contains(jetson_builder, "HM_REQUIRE_CUDA_TESTS=1") &&
          contains(jetson_builder, "ONNX Runtime CUDA provider lacks native Orin kernels"),
      "Jetson packages must use Noble Hugin tools, L4T/OpenCV and tracker dependencies, and test Orin inference");
  // The shift-video tool is two programs: hstream-shifts starts hstream-shifts-scan from the directory of its own
  // file and looks for it nowhere else. A package that holds the tool without that program, or the two in two
  // directories, has a `scan` and a `detect` that end with status 69 wherever it is installed. Every line is held
  // whole, so one that is taken out or commented out is missed.
  ok &= expect(
      contains(builder, "\nmake HOST_CUDA_FLAGS=\"--config=${BAZEL_DEB_CONFIG}\" hstream-shifts\n") &&
          contains(jetson_builder, "\n  //src/apps/hstream-shifts:hstream-shifts \\\n") &&
          contains(jetson_builder, "\n  //src/apps/hstream-shifts:hstream-shifts-scan \\\n") &&
          contains(packager, "\nHSTREAM_SHIFTS=\"${TOPDIR}/bazel-bin/src/apps/hstream-shifts/hstream-shifts\"\n") &&
          contains(
              packager,
              "\nHSTREAM_SHIFTS_SCAN=\"${TOPDIR}/bazel-bin/src/apps/hstream-shifts/hstream-shifts-scan\"\n") &&
          contains(packager, R"sh(
if [[ ! -f "${HSTREAM_SHIFTS}" ]]; then
  echo "ERROR: ${HSTREAM_SHIFTS} not found. Run make hstream-shifts first." >&2
  exit 1
fi
if [[ ! -f "${HSTREAM_SHIFTS_SCAN}" ]]; then
  echo "ERROR: ${HSTREAM_SHIFTS_SCAN} not found. Run make hstream-shifts first: it builds both programs." >&2
  exit 1
fi
)sh") &&
          contains(
              packager, "\nvalidate_elf_arch \"${HSTREAM_SHIFTS}\"\nvalidate_elf_arch \"${HSTREAM_SHIFTS_SCAN}\"\n") &&
          contains(packager, "\nall_elfs+=(\"${HSTREAM_SHIFTS}\" \"${HSTREAM_SHIFTS_SCAN}\")\n"),
      "the desktop and the Jetson builder must build both programs of the shift-video tool, hstream-shifts and "
      "hstream-shifts-scan, and the packager must refuse to go on without either");
  ok &= expect(
      contains(packager, R"sh(
cp "${HSTREAM_SHIFTS}" "${STAGING}${INSTALL_PREFIX}/bin/hstream-shifts"
patchelf_rpath "${STAGING}${INSTALL_PREFIX}/bin/hstream-shifts"
package_elfs+=("${STAGING}${INSTALL_PREFIX}/bin/hstream-shifts")
cp "${HSTREAM_SHIFTS_SCAN}" "${STAGING}${INSTALL_PREFIX}/bin/hstream-shifts-scan"
patchelf_rpath "${STAGING}${INSTALL_PREFIX}/bin/hstream-shifts-scan"
package_elfs+=("${STAGING}${INSTALL_PREFIX}/bin/hstream-shifts-scan")
)sh") &&
          // Two lines copy a program of the tool, and no third one copies either to another place.
          lines_beginning(packager, "cp \"${HSTREAM_SHIFTS") == 2,
      "the packager must stage both programs of the shift-video tool in one directory, ${INSTALL_PREFIX}/bin, give "
      "each the package's library path and name each to the dependency analysis");
  ok &= expect(
      contains(packager, "\nln -s \"${INSTALL_PREFIX}/bin/hstream-shifts\" \"${STAGING}/usr/bin/hstream-shifts\"\n") &&
          // One line links a program of the tool: hstream-shifts-scan has no name in /usr/bin.
          lines_beginning(packager, "ln -s \"${INSTALL_PREFIX}/bin/hstream-shifts") == 1 && contains(packager, R"sh(
shifts_directory="$(dirname "$(readlink "${STAGING}/usr/bin/hstream-shifts" || true)")"
if [[ "${shifts_directory}" != "${INSTALL_PREFIX}/bin" ]] ||
   [[ ! -x "${STAGING}${shifts_directory}/hstream-shifts" ]] ||
   [[ ! -x "${STAGING}${shifts_directory}/hstream-shifts-scan" ]] ||
   [[ -e "${STAGING}/usr/bin/hstream-shifts-scan" || -L "${STAGING}/usr/bin/hstream-shifts-scan" ]]; then
  echo "ERROR: the shift-video tool was not staged as two programs in one directory behind one command." >&2
  exit 1
fi
)sh"),
      "the package must name the shift-video tool once in /usr/bin, as a link to hstream-shifts in the directory "
      "that holds both programs, and the packager must refuse a staging tree of another shape");
  ok &= expect(
      contains(publisher, "X-HStream-Source-Commit") && contains(publisher, "--repo \"${repository}\"") &&
          contains(publisher, "git remote get-url --push --all origin") &&
          contains(publisher, "jetson-ubuntu24.04_arm64.deb") && contains(publisher, "10#${patch}") &&
          contains(publisher, "(0|[1-9][0-9]*)") && contains(publisher, "windows-wsl-setup.exe") &&
          contains(publisher, "staged_assets+=(\"hstream_${release_tag}_windows-wsl-setup.exe\")") &&
          contains(publisher, "checksum_names+=(\"./${asset}\")") &&
          contains(publisher, "release_assets+=(\"${release_dir}/${asset}\")") &&
          contains(publisher, "sha256sum \"${checksum_names[@]}\"") &&
          !contains(publisher, "sha256sum ./*") && !contains(publisher, "\"${release_dir}\"/*.deb") &&
          !contains(publisher, "\"${release_dir}\"/*.exe") && !contains(publisher, "\"${release_dir}\"/*.sh") &&
          contains(publisher, "WINDOWS_INSTALLER_REPOSITORY=\"${repository}\"") &&
          contains(publisher, "WINDOWS_SIGNING_PKCS12") && contains(publisher, "WINDOWS_SIGNING_CA_FILE") &&
          contains(publisher, "-CAfile") && contains(publisher, "private/self-signed publisher certificate") &&
          contains(publisher, "osslsigncode verify"),
      "release publication must verify provenance/source compliance, increment strict semver, and publish Windows setup");
  // A release may omit a platform whose hardware or toolchain is unavailable.
  // Hashing and uploading an explicit staged list rather than globbing the
  // staging directory is what keeps that safe. Preserve the Windows coupling.
  ok &= expect(
      contains(publisher, "RELEASE_PLATFORMS=(ubuntu24 ubuntu26 jetson windows)") &&
          !contains(publisher, "hugin_build_script_asset") &&
          contains(publisher, "so excluding ubuntu24 also requires excluding windows.") &&
          contains(publisher, "every platform was excluded"),
      "releases must omit unbundled Hugin sources, keep Windows with its Ubuntu payload, and refuse empty releases");
  ok &= expect(
      contains(windows_builder, "makensis") && contains(windows_builder, "rsvg-convert") &&
          contains(windows_builder, "icotool") && contains(windows_builder, "PE32 executable") &&
          contains(windows_builder, "^v(0|[1-9][0-9]*)") && contains(windows_builder, "sha256sum") &&
          contains(windows_builder, "POWERSHELL_SHA256") && contains(windows_builder, "osslsigncode sign") &&
          contains(windows_builder, "-readpass") && contains(windows_builder, "WINDOWS_SIGNING_CA_FILE") &&
          contains(windows_builder, "-CAfile") && contains(windows_builder, "osslsigncode verify"),
      "Windows setup must cross-build a versioned native executable and preserve the HStream icon");
  ok &= expect(
      contains(windows_nsis, "File /oname=hstream-wsl.ps1") &&
          contains(windows_nsis, "File /oname=install-hstream-deb") &&
          !contains(windows_nsis, "File /oname=hstream.deb") && !contains(windows_nsis, "File /oname=deepstream.deb") &&
          contains(windows_nsis, "RequestExecutionLevel user") &&
          !contains(windows_nsis, "RequestExecutionLevel admin") &&
          contains(windows_nsis, "Select NVIDIA DeepStream") && contains(windows_nsis, "MB_DEFBUTTON2") &&
          contains(windows_nsis, "permanently deletes") && !contains(windows_nsis, "NSD_CreatePassword") &&
          !contains(windows_nsis, "GitHubTokenPage") && !contains(windows_nsis, "HSTREAM_GITHUB_TOKEN") &&
          !contains(windows_nsis, "-GitHubToken") && !contains(windows_nsis, "9.1.0-1+resolute2") &&
          contains(windows_nsis, "ExecShellWait \"runas\" \"$ElevatedPowerShellExe\"") &&
          contains(windows_nsis, "DisableX64FSRedirection") && contains(windows_nsis, "EnableX64FSRedirection") &&
          contains(windows_nsis, "START_MENU_FOLDER \"HStream Tools\"") &&
          contains(windows_nsis, "$SMPROGRAMS\\${START_MENU_FOLDER}\\HStream UI.lnk") &&
          contains(windows_nsis, "RemoveLegacyShortcuts") &&
          contains(windows_nsis, "Delete \"$SMPROGRAMS\\HStream\\HStream UI.lnk\"") &&
          contains(windows_nsis, "\"ShortcutFolder\" \"${START_MENU_FOLDER}\"") &&
          !contains(windows_nsis, "RMDir \"$SMPROGRAMS\\HStream\"") &&
          contains(windows_nsis, "elevation-launch-failed") && contains(windows_nsis, "POWERSHELL_SHA256") &&
          contains(windows_nsis, "ReadAllBytes") && contains(windows_nsis, "SHA256") &&
          contains(windows_nsis, "ScriptBlock]::Create") && contains(windows_nsis, "EnsureWslMachine") &&
          contains(windows_nsis, "HStream was not removed") && contains(windows_nsis, "Abort"),
      "Windows setup must remain a small bootstrapper, keep credentials off command lines, and confirm data deletion");
  ok &= expect(
      contains(windows_powershell, "Download-VerifiedFile") && contains(windows_powershell, "Get-FileHash") &&
          contains(windows_powershell, "cloud-images.ubuntu.com/wsl/releases/24.04/20240423") &&
          contains(windows_powershell, "UbuntuRootfsSha256") &&
          contains(windows_powershell, "releases/download/$VersionTag") &&
          contains(windows_powershell, "api.github.com/repos/$RepositoryName/releases/assets") &&
          contains(windows_powershell, "auth\", \"login") && contains(windows_powershell, "--web") &&
          contains(windows_powershell, "https://github.com/login/device") &&
          contains(windows_powershell, "Start-Process $GitHubDeviceLoginUri") &&
          contains(windows_powershell, "--clipboard") && contains(windows_powershell, "--insecure-storage") &&
          contains(windows_powershell, "GH_CONFIG_DIR") && contains(windows_powershell, "GH_PROMPT_DISABLED") &&
          contains(windows_powershell, "function Test-GitHubCliReleaseAccess") &&
          contains(windows_powershell, "release view $ReleaseTag --repo $RepositoryName --json tagName") &&
          contains(windows_powershell, "function Start-GitHubDeviceLogin") &&
          contains(windows_powershell, "cannot access $RepositoryName $ReleaseTag") &&
          contains(windows_powershell, "$ErrorActionPreference = \"Continue\"") &&
          contains(windows_powershell, "$ErrorActionPreference = \"SilentlyContinue\"") &&
          contains(windows_powershell, "Remove-GitHubCliStaging") &&
          contains(windows_powershell, "gh_2.98.0_windows_amd64.zip") &&
          contains(windows_powershell, "\"bin\\gh.exe\"") &&
          contains(windows_powershell, "C28C7B3B584967A05B74D9EAF7481BFF24DDC34930BF2D6E442C148236561EB1") &&
          contains(windows_powershell, "wsl.2.7.11.0.x64.msi") &&
          contains(windows_powershell, "A611DDACEE689D2FB1FB5319E58AF7F3998864D86CDCE632EADD8E61614A0F9D") &&
          contains(windows_powershell, "$MinimumWslVersion = [Version]\"2.0.0.0\"") &&
          contains(windows_powershell, "Get-WslRuntimeVersion") &&
          contains(windows_powershell, "WslPrerequisiteExitCode") && contains(windows_powershell, "EnsureWslMachine") &&
          !contains(windows_powershell, "-EncodedCommand") && !contains(windows_powershell, "-Verb RunAs") &&
          contains(windows_powershell, "[Environment]::SystemDirectory") &&
          contains(windows_powershell, "$env:PSModulePath = $WindowsPowerShellModules") &&
          contains(windows_powershell, "Dism\\Get-WindowsOptionalFeature") &&
          !contains(windows_powershell, "FilePath \"wsl.exe\"") && contains(windows_powershell, "HStream-WSL-") &&
          contains(windows_powershell, "[Guid]::NewGuid()") && contains(windows_powershell, "icacls.exe") &&
          contains(windows_powershell, "/inheritance:r") && contains(windows_powershell, "*S-1-5-18:(OI)(CI)F") &&
          contains(windows_powershell, "*S-1-5-32-544:(OI)(CI)F") &&
          contains(windows_powershell, "Get-AuthenticodeSignature") &&
          contains(windows_powershell, "O=Microsoft Corporation") && contains(windows_powershell, "msiexec.exe") &&
          contains(windows_powershell, "\"/qn\"") && !contains(windows_powershell, "wsl.exe --install") &&
          contains(windows_powershell, "^ID=ubuntu$") && contains(windows_powershell, "^VERSION_ID=.*24[.]04.*$") &&
          contains(windows_powershell, "/lib64/ld-linux-x86-64.so.2") &&
          contains(windows_powershell, "function Invoke-WslBashScript") &&
          contains(windows_powershell, "# hstream-wsl-stdin-terminator") &&
          contains(windows_powershell, "$scriptWithTerminator |") && contains(windows_powershell, "-- bash -s") &&
          contains(windows_powershell, "function Get-WslPackageState") &&
          contains(windows_powershell, "dpkg-query --status $Package") &&
          contains(windows_powershell, "$WindowsPath.Replace([char]92, [char]47)") &&
          contains(windows_powershell, "[Environment+SpecialFolder]::MyVideos") &&
          contains(windows_powershell, "function Set-HStreamVideoImportDirectory") &&
          contains(windows_powershell, "xdg-user-dirs-update") &&
          contains(windows_powershell, "Set-HStreamVideoImportDirectory\n    Invoke-Checked") &&
          !contains(windows_powershell, "HM_VIDEO_IMPORT_DIR") &&
          contains(windows_powershell, "function Sync-WindowsRootCertificates") &&
          contains(windows_powershell, "Cert:\\CurrentUser\\Root") &&
          contains(windows_powershell, "Cert:\\LocalMachine\\Root") &&
          contains(windows_powershell, "Cert:\\CurrentUser\\Disallowed") &&
          contains(windows_powershell, "Cert:\\LocalMachine\\Disallowed") &&
          contains(windows_powershell, "$disallowedThumbprints.ContainsKey($thumbprint)") &&
          contains(windows_powershell, "/usr/local/share/ca-certificates/hstream-windows") &&
          contains(windows_powershell, "update-ca-certificates") &&
          contains(
              windows_powershell,
              "Sync-WindowsRootCertificates\n    Invoke-WslBashScript -Name $DistroName -Script $bootstrap") &&
          contains(windows_powershell, "PROCESSOR_ARCHITEW6432") &&
          contains(windows_powershell, "Test-HStreamDistroOwnership") &&
          contains(windows_powershell, "hstream-wsl-bootstrapper-schema-1") &&
          contains(windows_powershell, "Refusing to unregister") &&
          contains(windows_powershell, "pending-wsl-import.json") &&
          contains(windows_powershell, "wsl-installation.json") &&
          contains(windows_powershell, "Write-WslRegistrationRecord") &&
          contains(windows_powershell, "Test-WslRegistrationRecord") &&
          contains(windows_powershell, "RegistrationId = $RegistrationId") &&
          contains(windows_powershell, "$record.Schema -eq 2") &&
          contains(windows_powershell, "Get-WslDistroRegistration") &&
          contains(windows_powershell, "Remove-AbandonedWslImport") &&
          contains(windows_powershell, "Bind-PendingWslRegistration") &&
          contains(windows_powershell, "^WSL-[0-9a-f]{32}$") &&
          contains(windows_powershell, "Removing the incomplete HStream WSL import") &&
          contains(windows_powershell, "--import\", $DistroName") &&
          contains(windows_powershell, "$hstreamState.Version -ne $expectedHStreamVersion") &&
          contains(windows_powershell, "$hstreamState.Status -ne \"install ok installed\"") &&
          contains(windows_powershell, "install ok installed") && !contains(windows_powershell, "9.1.0-1+resolute2") &&
          contains(windows_powershell, "/usr/lib/wsl/lib/libcuda.so.1") &&
          contains(windows_powershell, "Package: hstream-wsl-libcuda") &&
          !contains(windows_powershell, "nvidia-driver") && !contains(windows_powershell, "cuda-drivers"),
      "WSL provisioning must verify downloads, isolate HStream, and use only the Windows-projected CUDA driver");
  return ok ? 0 : 1;
}
