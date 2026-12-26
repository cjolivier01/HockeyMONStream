// NVIDIA's side of the application's start-up, which ApplicationStartup.h declares: what prepares
// the process for DeepStream before GStreamer starts, and what NVIDIA's application answers where
// the two backends differ on purpose.
//
// The preparation: the replacement nvstreammux is selected; a launch from a Bazel output tree has
// to find the six artifacts built with its executable, and ends with status 78 without them; a
// runtime cache and a GStreamer registry are chosen and exported; the plugin and loader paths get
// the installation's and DeepStream's directories; a Bazel tree's plugins and runtime libraries
// are staged under the runtime cache.
//
// The loader has read its path by then, so the process executes itself again, once.
// HSTREAM_RUNTIME_ENV_READY says that an environment was prepared, and HSTREAM_RUNTIME_ENV_PID by
// which process: a process that finds its own number there prepares nothing, and one that finds
// READY set is not executed again.

#include "ApplicationStartup.h"

#include "InputPoll.h"
#include "PipelineRuntimeEnvironment.h"
#include "PipelineRuntimePaths.h"
#include "RunningExecutablePath.h"
#include "hstream/src/libs/common/utils.h"

#include <gst/gst.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_split.h"

namespace fs = std::filesystem;

namespace {

using hm::pipeline_internal::running_executable_path;

std::string host_arch_name() {
#if defined(__x86_64__)
  return "x86_64";
#elif defined(__aarch64__)
  return "aarch64";
#else
  return "unknown";
#endif
}

std::string bazel_solib_directory_name() {
#if defined(__x86_64__)
  return "_solib_k8";
#elif defined(__aarch64__)
  return "_solib_aarch64";
#else
  return {};
#endif
}

std::string runtime_host_key() {
  gchar* digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, g_get_host_name(), -1);
  const std::string key(digest, 16);
  g_free(digest);
  return key;
}

std::string runtime_launch_key() {
  return "launch-" + runtime_host_key() + "-" + std::to_string(static_cast<unsigned long>(::getpid()));
}

void prepend_env_path(const char* name, const fs::path& dir) {
  if (dir.empty() || !fs::is_directory(dir)) {
    return;
  }
  const std::string dir_str = dir.string();
  const char* existing_env = std::getenv(name);
  if (!existing_env || std::string(existing_env).empty()) {
    setenv(name, dir_str.c_str(), 1);
    return;
  }
  const std::string existing(existing_env);
  for (const auto& part : absl::StrSplit(existing, ':')) {
    if (part == dir_str) {
      return;
    }
  }
  const std::string updated = dir_str + ":" + existing;
  setenv(name, updated.c_str(), 1);
}

absl::StatusOr<fs::path> select_runtime_cache_root(const fs::path& root) {
  std::vector<fs::path> candidates;
  auto add_environment_candidate = [&candidates](const char* name, const fs::path& suffix = {}) {
    if (const char* value = std::getenv(name); value && *value)
      candidates.push_back(fs::path(value) / suffix);
  };
  add_environment_candidate("HSTREAM_RUNTIME_CACHE_DIR");
  add_environment_candidate("TEST_TMPDIR", "hstream-runtime-cache");
  add_environment_candidate("HOME", ".hstream");
  candidates.push_back(root / ".cache");

  std::error_code ec;
  for (const fs::path& candidate : candidates) {
    if (candidate.empty())
      continue;
    fs::create_directories(candidate, ec);
    if (ec) {
      ec.clear();
      continue;
    }
    const fs::path probe = candidate / (".write-probe-" + runtime_launch_key());
    fs::remove(probe, ec);
    ec.clear();
    if (!fs::create_directory(probe, ec) || ec) {
      ec.clear();
      continue;
    }
    fs::remove(probe, ec);
    if (!ec)
      return candidate;
    ec.clear();
  }

  const fs::path temp = fs::temp_directory_path(ec);
  if (!ec) {
    std::string pattern = (temp / "hstream-runtime-XXXXXX").string();
    std::vector<char> mutable_pattern(pattern.begin(), pattern.end());
    mutable_pattern.push_back('\0');
    if (char* directory = ::mkdtemp(mutable_pattern.data()))
      return fs::path(directory);
  }
  return absl::PermissionDeniedError("Could not find a writable hstream runtime cache directory");
}

void stage_bazel_gst_plugins(const fs::path& cache_root, const fs::path& bazel_bin) {
  const fs::path bazel_plugin_root = bazel_bin / "src/gst-plugins";
  if (!fs::is_directory(bazel_plugin_root)) {
    return;
  }

  std::error_code ec;
  const std::string output_configuration =
      bazel_bin.parent_path().filename().empty() ? "unknown-output" : bazel_bin.parent_path().filename().string();
  const fs::path runtime_plugin_dir =
      cache_root / "gst-plugin-path" / host_arch_name() / output_configuration / runtime_launch_key();
  fs::create_directories(runtime_plugin_dir, ec);
  if (ec) {
    return;
  }
  for (const fs::directory_entry& entry : fs::directory_iterator(runtime_plugin_dir, ec)) {
    if (!ec && entry.path().extension() == ".so" && fs::is_symlink(entry.symlink_status())) {
      fs::remove(entry.path(), ec);
    }
  }

  for (auto it = fs::recursive_directory_iterator(bazel_plugin_root, ec);
       !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    const fs::directory_entry& entry = *it;
    const std::string name = entry.path().filename().string();
    // Reject subtrees before entering them. Filtering their files afterwards
    // still walks thousands of runfiles on every UI/CLI launch.
    if (name == "testutils" || name == "_objs" || name == "_virtual_includes" ||
        entry.path().extension() == ".runfiles") {
      it.disable_recursion_pending();
      continue;
    }
    if (ec || !entry.is_regular_file()) {
      continue;
    }
    const fs::path path = entry.path();
    const std::string path_str = path.string();
    const std::string filename = path.filename().string();
    if (path_str.find("/testutils/") != std::string::npos || path_str.find(".runfiles/") != std::string::npos) {
      continue;
    }
    if (path.extension() == ".so") {
      prepend_env_path("LD_LIBRARY_PATH", path.parent_path());
    }
    if ((filename.rfind("libnvdsgst_", 0) == 0 || filename.rfind("libgst", 0) == 0) && path.extension() == ".so") {
      std::error_code link_ec;
      const fs::path canonical = fs::canonical(path, link_ec);
      if (link_ec) {
        continue;
      }
      const fs::path link_path = runtime_plugin_dir / path.filename();
      fs::remove(link_path, link_ec);
      fs::create_symlink(canonical, link_path, link_ec);
    }
  }
  prepend_env_path("GST_PLUGIN_PATH", runtime_plugin_dir);
}

absl::Status validate_bazel_runtime_artifacts(const hm::pipeline_internal::RuntimePaths& runtime) {
  if (!runtime.bazel_output)
    return absl::OkStatus();
  const std::vector<fs::path> required = {
      "src/gst-plugins/gst-dsxvideoconvert/libgstdsxvideoconvert.so",
      "src/gst-plugins/gst-fieldmask/libnvdsgst_dsfieldmask.so",
      "src/gst-plugins/gst-player-analytics/libgsthmplayeranalytics.so",
      "src/gst-plugins/gst-playtracker/libgstplaytracker.so",
      "src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so",
      "src/libs/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so",
  };
  for (const fs::path& relative_path : required) {
    const fs::path artifact = runtime.bazel_bin / relative_path;
    std::error_code ec;
    if (!fs::is_regular_file(artifact, ec) || ec)
      return absl::NotFoundError(TO_STRING("Matching Bazel runtime artifact is missing: " << artifact));
  }
  return absl::OkStatus();
}

absl::Status stage_bazel_runtime_libraries(
    const hm::pipeline_internal::RuntimePaths& runtime,
    const fs::path& cache_root) {
  const fs::path& bazel_bin = runtime.bazel_bin;
  if (!fs::is_directory(bazel_bin))
    return absl::OkStatus();
  std::error_code ec;
  fs::path onnxruntime;
  const fs::path solib = bazel_bin / bazel_solib_directory_name();
  if (!fs::is_directory(solib, ec)) {
    if (runtime.bazel_output)
      return absl::NotFoundError(TO_STRING("Matching Bazel shared-library tree is missing: " << solib));
    return absl::OkStatus();
  }
  for (const fs::directory_entry& entry : fs::recursive_directory_iterator(solib, ec)) {
    if (ec)
      return absl::InternalError(TO_STRING("Could not inspect Bazel runtime libraries: " << ec.message()));
    if (entry.path().filename() == "libonnxruntime.so.1" && entry.is_regular_file(ec) && !ec) {
      onnxruntime = fs::canonical(entry.path(), ec);
      break;
    }
  }
  if (ec)
    return absl::InternalError(TO_STRING("Could not inspect Bazel runtime libraries: " << ec.message()));
  if (runtime.bazel_output && onnxruntime.empty())
    return absl::NotFoundError(TO_STRING("Matching Bazel ONNX Runtime library is missing below " << bazel_bin));
  const fs::path yolo = bazel_bin / "src/libs/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so";
  if (onnxruntime.empty() && !fs::is_regular_file(yolo, ec))
    return absl::OkStatus();

  const fs::path runtime_dir =
      cache_root / "runtime-lib-path" / host_arch_name() / runtime.output_configuration / runtime_launch_key();
  fs::create_directories(runtime_dir, ec);
  if (ec)
    return absl::InternalError(
        TO_STRING("Could not create runtime-library cache " << runtime_dir << ": " << ec.message()));
  auto stage_library = [&runtime_dir](const fs::path& source, const fs::path& name) -> absl::Status {
    if (source.empty())
      return absl::OkStatus();
    std::error_code link_ec;
    const fs::path canonical = fs::canonical(source, link_ec);
    if (link_ec)
      return absl::InternalError(
          TO_STRING("Could not resolve runtime library " << source << ": " << link_ec.message()));
    const fs::path link = runtime_dir / name;
    fs::remove(link, link_ec);
    link_ec.clear();
    fs::create_symlink(canonical, link, link_ec);
    if (link_ec) {
      std::error_code existing_ec;
      const fs::path existing = fs::canonical(link, existing_ec);
      if (!existing_ec && existing == canonical)
        return absl::OkStatus();
      return absl::InternalError(TO_STRING("Could not stage runtime library " << link << ": " << link_ec.message()));
    }
    return absl::OkStatus();
  };
  auto status = stage_library(onnxruntime, "libonnxruntime.so.1");
  if (!status.ok())
    return status;
  // ORT resolves dlopen-only providers beside the path used to load its core,
  // including this per-launch SONAME link. LD_LIBRARY_PATH alone cannot supply
  // a provider when ORT constructs an absolute path under runtime_dir.
  if (!onnxruntime.empty()) {
    for (const char* provider : {"libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"}) {
      status = stage_library(onnxruntime.parent_path() / provider, provider);
      if (!status.ok())
        return status;
    }
  }
  if (fs::is_regular_file(yolo, ec) && !ec) {
    status = stage_library(yolo, "libnvdsinfer_custom_impl_Yolo.so");
    if (!status.ok())
      return status;
  }
  prepend_env_path("LD_LIBRARY_PATH", runtime_dir);
  return absl::OkStatus();
}

absl::Status configure_pipeline_runtime_environment(const char* argv0) {
  if (!hm::pipeline_internal::configure_streammux_runtime_environment())
    return absl::InternalError("Could not select DeepStream's replacement nvstreammux implementation");

  std::error_code error;
  const fs::path working_directory = fs::current_path(error);
  const fs::path executable = running_executable_path(argv0).value_or(argv0 ? fs::path(argv0) : fs::path());
  const hm::pipeline_internal::RuntimePaths runtime =
      hm::pipeline_internal::select_runtime_paths(executable, error ? fs::path() : working_directory);
  const fs::path& root = runtime.root;
  const fs::path& bazel_bin = runtime.bazel_bin;
  auto runtime_status = validate_bazel_runtime_artifacts(runtime);
  if (!runtime_status.ok())
    return runtime_status;
  auto cache_root = select_runtime_cache_root(root);
  if (!cache_root.ok())
    return cache_root.status();
  // Preserve an atomically created fallback across the one-time re-exec and
  // keep any UI-selected private cache root coherent in the child process.
  setenv("HSTREAM_RUNTIME_CACHE_DIR", cache_root->c_str(), 1);
  const fs::path packaged_native_models = root / "pretrained/native-calibration";
  if (!std::getenv("HM_PACKAGED_NATIVE_MODEL_DIR") && fs::is_directory(packaged_native_models)) {
    setenv("HM_PACKAGED_NATIVE_MODEL_DIR", packaged_native_models.c_str(), 1);
  }
  std::error_code ec;
  fs::path registry_dir = hm::pipeline_internal::select_registry_directory(*cache_root);
  fs::create_directories(registry_dir, ec);
  if (ec) {
    if (const char* home = std::getenv("HOME"); home && *home) {
      registry_dir = fs::path(home) / ".hstream/gstreamer-1.0";
      ec.clear();
      fs::create_directories(registry_dir, ec);
    }
  }
  if (!ec) {
    const std::string registry = (registry_dir /
                                  ("registry.hstream.native-onnx-v1." + host_arch_name() + "." + runtime_host_key() +
                                   "." + runtime.output_configuration + ".bin"))
                                     .string();
    setenv("GST_REGISTRY", registry.c_str(), 1);
  }

  prepend_env_path("GST_PLUGIN_PATH", root / "lib/gst-plugins");
  prepend_env_path("GST_PLUGIN_PATH", "/opt/nvidia/deepstream/deepstream/lib/gst-plugins");
  prepend_env_path("LD_LIBRARY_PATH", root / "lib");
  prepend_env_path("LD_LIBRARY_PATH", root / "lib/gst-plugins");
  prepend_env_path("LD_LIBRARY_PATH", "/opt/nvidia/deepstream/deepstream/lib");
  prepend_env_path("LD_LIBRARY_PATH", "/opt/nvidia/deepstream/deepstream/lib/gst-plugins");
  stage_bazel_gst_plugins(*cache_root, bazel_bin);
  runtime_status = stage_bazel_runtime_libraries(runtime, *cache_root);
  if (!runtime_status.ok())
    return runtime_status;
  const fs::path staged_custom_library_dir =
      *cache_root / "runtime-lib-path" / host_arch_name() / runtime.output_configuration / runtime_launch_key();
  const fs::path staged_yolo = staged_custom_library_dir / "libnvdsinfer_custom_impl_Yolo.so";
  const fs::path installed_yolo = root / "lib/libnvdsinfer_custom_impl_Yolo.so";
  if (fs::is_regular_file(staged_yolo, ec) && !ec) {
    setenv("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", staged_custom_library_dir.c_str(), 1);
  } else {
    ec.clear();
    if (fs::is_regular_file(installed_yolo, ec) && !ec)
      setenv("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", installed_yolo.parent_path().c_str(), 1);
  }
  return absl::OkStatus();
}

// What --time-limit is read into: whole seconds.
gint time_limit_seconds = 0;

} // namespace

const char* hm::application::BackendName() {
  return "nvidia";
}

// Once in a process. In the application's own file the compiler saw that for itself, since main alone
// called this code; it is told here, so that the code stays as small as it was.
[[gnu::cold]] std::optional<int> hm::application::StartUp(int argc, char* argv[]) {
  const std::string runtime_pid = std::to_string(static_cast<unsigned long>(::getpid()));
  const char* prepared_pid = std::getenv("HSTREAM_RUNTIME_ENV_PID");
  const auto runtime_status = prepared_pid && runtime_pid == prepared_pid
      ? absl::OkStatus()
      : configure_pipeline_runtime_environment(argc > 0 ? argv[0] : nullptr);
  if (!runtime_status.ok()) {
    g_printerr("hstream-cli runtime setup failed: %s\n", runtime_status.ToString().c_str());
    return 78;
  }
  if (!std::getenv("HSTREAM_RUNTIME_ENV_READY")) {
    setenv("HSTREAM_RUNTIME_ENV_PID", runtime_pid.c_str(), 1);
    setenv("HSTREAM_RUNTIME_ENV_READY", "1", 1);
    if (argc > 0 && argv[0]) {
      if (std::strchr(argv[0], '/')) {
        execv(argv[0], argv);
      } else {
        execvp(argv[0], argv);
      }
      std::perror("hstream-cli re-exec failed");
    }
  }
  return std::nullopt;
}

GOptionEntry hm::application::TimeLimitOption() {
  time_limit_seconds = 0;
  return {
      "time-limit",
      't',
      0,
      G_OPTION_ARG_INT,
      &time_limit_seconds,
      "Stop after processing this many seconds of video",
      "N"};
}

uint64_t hm::application::TimeLimitNanoseconds() {
  return time_limit_seconds > 0 ? static_cast<uint64_t>(time_limit_seconds) * GST_SECOND : 0;
}

bool hm::application::TakeCommandByte(char* out) {
  return hm::TakeReadyByte(STDIN_FILENO, out);
}
