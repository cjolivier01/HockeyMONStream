#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <yaml-cpp/yaml.h>

#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

namespace {

namespace fs = std::filesystem;

constexpr auto kCalibrationTimeout = std::chrono::minutes(4);
constexpr auto kControlTimeout = std::chrono::seconds(20);

std::string user_home() {
  if (const char* home = std::getenv("HOME"); home && *home) {
    return home;
  }
  const passwd* entry = ::getpwuid(::getuid());
  return entry && entry->pw_dir ? entry->pw_dir : "";
}

bool expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
  }
  return condition;
}

bool write_all(int fd, const std::string& value) {
  size_t written = 0;
  while (written < value.size()) {
    const ssize_t result = ::write(fd, value.data() + written, value.size() - written);
    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    written += static_cast<size_t>(result);
  }
  return true;
}

bool run_command(
    const std::vector<std::string>& arguments,
    const std::vector<std::pair<std::string, std::string>>& env) {
  const pid_t child = ::fork();
  if (child == 0) {
    for (const auto& [name, value] : env) {
      ::setenv(name.c_str(), value.c_str(), 1);
    }
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const std::string& argument : arguments) {
      argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    ::execvp(argv[0], argv.data());
    _exit(127);
  }
  int status = 0;
  return child > 0 && ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

class PipelineProcess {
 public:
  ~PipelineProcess() {
    if (pid_ > 0) {
      ::kill(pid_, SIGKILL);
      ::waitpid(pid_, nullptr, 0);
    }
    if (input_ >= 0) {
      ::close(input_);
    }
    if (output_ >= 0) {
      ::close(output_);
    }
  }

  bool Start(
      const fs::path& executable,
      const fs::path& pipeline_config,
      const fs::path& game_root,
      const fs::path& plugin_directory,
      const std::string& invalidation_id,
      int control_points,
      bool start_from_features,
      const std::string& stitch_frame_time = {},
      int time_limit_seconds = 0,
      const std::string& stitch_rotate_degrees = {},
      bool supply_runtime_invalidation = true,
      int rink_inference_delay_ms = 0,
      bool supply_control_points_environment = true,
      int same_stage_instances = 1,
      int completion_timeout_ms = 0,
      bool suppress_calibration_completion = false,
      int pipeline_recreate_seconds = 0,
      const std::string& enabled_source_type = "URI-MULTIPLE",
      const fs::path& same_stage_peer_config = {},
      bool suppress_restart_playing = false,
      int restart_timeout_ms = 0,
      bool inject_calibration_error = false,
      bool inject_replacement_eos = false,
      bool inject_calibration_eos = false) {
    // The launch has the caller's HOME, for its model caches, and none of the caller's preferences: an account
    // whose Defaults name another control-point budget has the configurator refuse this calibration's.
    const fs::path user_config = pipeline_config.parent_path() / "user-config.yaml";
    if (!std::getenv("HSTREAM_USER_CONFIG_SNAPSHOT")) {
      std::ofstream snapshot(user_config);
      snapshot << "schema: 1\nsource_path: \"\"\nvalues: {}\n";
      if (!snapshot.flush())
        return false;
    }
    int input_pipe[2];
    int output_pipe[2];
    if (::pipe(input_pipe) != 0 || ::pipe(output_pipe) != 0) {
      return false;
    }
    pid_ = ::fork();
    if (pid_ == 0) {
      ::dup2(input_pipe[0], STDIN_FILENO);
      ::dup2(output_pipe[1], STDOUT_FILENO);
      ::dup2(output_pipe[1], STDERR_FILENO);
      ::close(input_pipe[0]);
      ::close(input_pipe[1]);
      ::close(output_pipe[0]);
      ::close(output_pipe[1]);
      ::setenv("HM_GAME_DIR", game_root.c_str(), 1);
      ::setenv("HSTREAM_USER_CONFIG_SNAPSHOT", user_config.c_str(), 0);
      const std::string home = user_home();
      if (!home.empty()) {
        ::setenv("HOME", home.c_str(), 1);
      }
      if (supply_runtime_invalidation) {
        ::setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
        ::setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", invalidation_id.c_str(), 1);
      } else {
        ::unsetenv("HSTREAM_CALIBRATION_PENDING");
        ::unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
      }
      if (supply_control_points_environment) {
        ::setenv("HM_MAX_CONTROL_POINTS", std::to_string(control_points).c_str(), 1);
      } else {
        ::unsetenv("HM_MAX_CONTROL_POINTS");
      }
      ::setenv("USE_NEW_NVSTREAMMUX", "yes", 1);
      ::setenv("GST_DEBUG", "NVDS_APP:4", 1);
      ::setenv("GST_PLUGIN_PATH", plugin_directory.c_str(), 1);
      if (rink_inference_delay_ms > 0) {
        ::setenv("HM_TEST_RINK_INFERENCE_DELAY_MS", std::to_string(rink_inference_delay_ms).c_str(), 1);
      } else {
        ::unsetenv("HM_TEST_RINK_INFERENCE_DELAY_MS");
      }
      ::setenv("HM_TEST_RINK_FORCE_PROFILE", "1", 1);
      if (same_stage_instances > 1 || !same_stage_peer_config.empty()) {
        // dGPU startup normally serializes PAUSED preroll. Exercise the same
        // concurrent calibration path used on integrated/ARM systems.
        ::setenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION", "1", 1);
      } else {
        ::unsetenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION");
      }
      if (completion_timeout_ms > 0) {
        ::setenv("HM_TEST_STITCH_FRAME_COMPLETION_TIMEOUT_MS", std::to_string(completion_timeout_ms).c_str(), 1);
      } else {
        ::unsetenv("HM_TEST_STITCH_FRAME_COMPLETION_TIMEOUT_MS");
      }
      if (suppress_calibration_completion) {
        ::setenv("HM_TEST_SUPPRESS_STITCHING_CALIBRATION_COMPLETION", "1", 1);
      } else {
        ::unsetenv("HM_TEST_SUPPRESS_STITCHING_CALIBRATION_COMPLETION");
      }
      if (suppress_restart_playing) {
        ::setenv("HM_TEST_SUPPRESS_STITCH_FRAME_RESTART_PLAYING", "1", 1);
      } else {
        ::unsetenv("HM_TEST_SUPPRESS_STITCH_FRAME_RESTART_PLAYING");
      }
      if (restart_timeout_ms > 0) {
        ::setenv("HM_TEST_STITCH_FRAME_RESTART_TIMEOUT_MS", std::to_string(restart_timeout_ms).c_str(), 1);
      } else {
        ::unsetenv("HM_TEST_STITCH_FRAME_RESTART_TIMEOUT_MS");
      }
      if (inject_calibration_error) {
        ::setenv("HM_TEST_INJECT_STITCHING_CALIBRATION_ERROR", "1", 1);
      } else {
        ::unsetenv("HM_TEST_INJECT_STITCHING_CALIBRATION_ERROR");
      }
      if (inject_replacement_eos) {
        ::setenv("HM_TEST_STITCH_FRAME_REPLACEMENT_EOS", "1", 1);
      } else {
        ::unsetenv("HM_TEST_STITCH_FRAME_REPLACEMENT_EOS");
      }
      if (inject_calibration_eos) {
        ::setenv("HM_TEST_INJECT_STITCHING_CALIBRATION_EOS", "1", 1);
        ::setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", "1", 1);
      } else {
        ::unsetenv("HM_TEST_INJECT_STITCHING_CALIBRATION_EOS");
        ::unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
      }
      if (start_from_features && supply_runtime_invalidation) {
        ::setenv("HSTREAM_CALIBRATION_START_STAGE", "features", 1);
      } else {
        ::unsetenv("HSTREAM_CALIBRATION_START_STAGE");
      }
      std::vector<std::string> arguments = {
          executable.string(),
          "-g",
          "proto",
      };
      for (int instance = 0; instance < same_stage_instances; ++instance) {
        arguments.push_back("-c");
        arguments.push_back(pipeline_config.string());
      }
      if (!same_stage_peer_config.empty()) {
        arguments.push_back("-c");
        arguments.push_back(same_stage_peer_config.string());
      }
      arguments.push_back("--enable-sources=" + enabled_source_type);
      arguments.push_back("--enable-sinks=FAKE");
      if (supply_runtime_invalidation) {
        arguments.push_back("--clean-expected-invalidation-id=" + invalidation_id);
      }
      if (!stitch_frame_time.empty()) {
        arguments.push_back("--stitch-frame-time=" + stitch_frame_time);
      }
      if (time_limit_seconds > 0) {
        arguments.push_back("--time-limit=" + std::to_string(time_limit_seconds));
      }
      if (!stitch_rotate_degrees.empty()) {
        arguments.push_back("--stitch-rotate-degrees=" + stitch_rotate_degrees);
      }
      if (pipeline_recreate_seconds > 0) {
        arguments.push_back(
            "--options=pipeline.tests.pipeline-recreate-sec=" + std::to_string(pipeline_recreate_seconds));
      }
      arguments.insert(arguments.end(), extra_arguments_.begin(), extra_arguments_.end());
      std::vector<char*> argv;
      argv.reserve(arguments.size() + 1);
      for (std::string& argument : arguments) {
        argv.push_back(argument.data());
      }
      argv.push_back(nullptr);
      ::execv(executable.c_str(), argv.data());
      _exit(127);
    }
    ::close(input_pipe[0]);
    ::close(output_pipe[1]);
    input_ = input_pipe[1];
    output_ = output_pipe[0];
    const int flags = ::fcntl(output_, F_GETFL, 0);
    return pid_ > 0 && flags >= 0 && ::fcntl(output_, F_SETFL, flags | O_NONBLOCK) == 0;
  }

  // One more argument for the command line Start builds.
  void AddArgument(const std::string& argument) {
    extra_arguments_.push_back(argument);
  }

  bool Send(const std::string& command) const {
    return write_all(input_, command);
  }

  bool Interrupt() const {
    return pid_ > 0 && ::kill(pid_, SIGINT) == 0;
  }

  size_t Mark() {
    Drain();
    return output_text_.size();
  }

  bool WaitFor(
      const std::string& text,
      size_t after = 0,
      std::chrono::steady_clock::duration timeout = kControlTimeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      Drain();
      if (output_text_.find(text, after) != std::string::npos) {
        return true;
      }
      int status = 0;
      if (::waitpid(pid_, &status, WNOHANG) == pid_) {
        pid_ = -1;
        return false;
      }
      pollfd fd{output_, POLLIN, 0};
      ::poll(&fd, 1, 50);
    }
    Drain();
    return output_text_.find(text, after) != std::string::npos;
  }

  bool WaitForProgressAtOrBeyond(
      int minimum_video_seconds,
      size_t after,
      std::chrono::steady_clock::duration timeout = kControlTimeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      Drain();
      if (HasProgressAtOrBeyond(minimum_video_seconds, after)) {
        return true;
      }
      int status = 0;
      if (::waitpid(pid_, &status, WNOHANG) == pid_) {
        pid_ = -1;
        return false;
      }
      pollfd fd{output_, POLLIN, 0};
      ::poll(&fd, 1, 50);
    }
    Drain();
    return HasProgressAtOrBeyond(minimum_video_seconds, after);
  }

  bool WaitForExit(
      int* exit_code,
      std::chrono::steady_clock::duration timeout = kControlTimeout,
      bool* exited_normally = nullptr) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      Drain();
      int status = 0;
      if (::waitpid(pid_, &status, WNOHANG) == pid_) {
        pid_ = -1;
        if (exited_normally) {
          *exited_normally = WIFEXITED(status);
        }
        if (exit_code) {
          *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
  }

  const std::string& output() {
    Drain();
    return output_text_;
  }

  void DumpOutput(const char* label) {
    std::cerr << "--- " << label << " output ---\n" << output() << "\n--- end output ---\n";
  }

 private:
  bool HasProgressAtOrBeyond(int minimum_video_seconds, size_t after) const {
    size_t position = after;
    while ((position = output_text_.find("**PERF:", position)) != std::string::npos) {
      const size_t line_end = output_text_.find('\n', position);
      const size_t video_position = output_text_.find("Video ", position);
      if (video_position != std::string::npos && (line_end == std::string::npos || video_position < line_end)) {
        int hours = 0;
        int minutes = 0;
        int seconds = 0;
        if (std::sscanf(output_text_.c_str() + video_position, "Video %d:%d:%d", &hours, &minutes, &seconds) == 3 &&
            hours * 3600 + minutes * 60 + seconds >= minimum_video_seconds) {
          return true;
        }
      }
      position += 7;
    }
    return false;
  }

  void Drain() {
    char buffer[4096];
    while (output_ >= 0) {
      const ssize_t size = ::read(output_, buffer, sizeof(buffer));
      if (size > 0) {
        output_text_.append(buffer, static_cast<size_t>(size));
        continue;
      }
      if (size < 0 && errno == EINTR) {
        continue;
      }
      break;
    }
  }

  pid_t pid_{-1};
  int input_{-1};
  int output_{-1};
  std::string output_text_;
  std::vector<std::string> extra_arguments_;
};

bool write_pipeline_config(const fs::path& path) {
  std::ofstream output(path);
  output << R"YAML(pretrained-assets:
  - name: superpoint-lightglue
    on-demand: true
    redistributable: false
    url: https://github.com/cjolivier01/HockeyMONStream/releases/download/pretrained-assets-v1/superpoint-lightglue-k2048-d63a61e3b1667c0b.onnx
    sha256: d63a61e3b1667c0bdf89bea9c5508df9dc98472944ca1dea0b46f3facfc00935
    path: $HOME/.hstream/models/superpoint-lightglue-k2048-d63a61e3b1667c0b.onnx
  - name: superpoint-lightglue-cuda
    on-demand: true
    redistributable: false
    url: https://github.com/cjolivier01/HockeyMONStream/releases/download/pretrained-assets-v1/superpoint-lightglue-cuda-k2048-59460a88dac888ad.onnx
    sha256: 59460a88dac888adeccb6bd4a7870b5193a0755e3b0fdc57de249177b7f47bc4
    path: $HOME/.hstream/models/superpoint-lightglue-cuda-k2048-59460a88dac888ad.onnx

application:
  stage: 0
  enable-perf-measurement: 1
  perf-measurement-interval-sec: 1
  complete-configuration: 1
tiled-display:
  enable: 0
primary-gie:
  enable: 0
source0:
  enable: 1
  type: 3
  num-sources: 1
  gpu-id: 0
  cuda-memory-type: 0
  source-id: 0
source1:
  enable: 1
  type: 3
  num-sources: 1
  gpu-id: 0
  cuda-memory-type: 0
  source-id: 1
sink0:
  enable: 1
  sink-id: 0
  type: 1
  sync: 1
  source-id: 0
  gpu-id: 0
streammux:
  width: 640
  height: 480
  batch-size: 2
  live-source: 0
  buffer-pool-size: 8
  num-surfaces-per-frame: 1
  batched-push-timeout: 2147483647
  sync-inputs: 0
hmstitcher:
  enable: 1
  gpu-id: 0
  nvbuf-memory-type: 0
  plugin-type: hmstitcher
  one-pass-mode: 1
  show: 0
  num-batch-buffers: 1
  num-output-buffers: 4
)YAML";
  return output.good();
}

bool write_ordinary_uri_pipeline_config(const fs::path& path) {
  if (!write_pipeline_config(path)) {
    return false;
  }
  try {
    YAML::Node config = YAML::LoadFile(path.string());
    config["source0"]["type"] = 2;
    config["source1"]["type"] = 2;
    std::ofstream output(path);
    output << YAML::Dump(config) << '\n';
    return output.good();
  } catch (const YAML::Exception&) {
    return false;
  }
}

bool write_configure_only_pipeline_config(const fs::path& path) {
  if (!write_pipeline_config(path)) {
    return false;
  }
  try {
    YAML::Node config = YAML::LoadFile(path.string());
    config["application"]["stage"] = -1;
    config["hmstitcher"]["configure-only"] = 1;
    config["hmstitcher"]["one-pass-mode"] = 0;
    std::ofstream output(path);
    output << YAML::Dump(config) << '\n';
    return output.good();
  } catch (const YAML::Exception&) {
    return false;
  }
}

bool replace_seam_with_uniform_image(const fs::path& seam_path) {
  const fs::path replacement = seam_path.parent_path() / ".uniform-seam.png";
  const fs::path backup = seam_path.parent_path() / ".configure-only-valid-seam.png";
  std::error_code error;
  fs::copy_file(seam_path, backup, fs::copy_options::overwrite_existing, error);
  if (error) {
    return false;
  }
  if (!run_command(
          {"ffmpeg",
           "-hide_banner",
           "-loglevel",
           "error",
           "-y",
           "-i",
           seam_path.string(),
           "-vf",
           "format=gray,lutyuv=y=255",
           "-frames:v",
           "1",
           replacement.string()},
          {})) {
    return false;
  }
  fs::rename(replacement, seam_path, error);
  return !error;
}

bool restore_configure_only_seam(const fs::path& seam_path) {
  const fs::path backup = seam_path.parent_path() / ".configure-only-valid-seam.png";
  std::error_code error;
  fs::rename(backup, seam_path, error);
  return !error;
}

bool write_nonstitch_peer_pipeline_config(
    const fs::path& path,
    const fs::path& game_dir,
    const fs::path& media_path = {}) {
  if (!write_pipeline_config(path)) {
    return false;
  }
  try {
    YAML::Node config = YAML::LoadFile(path.string());
    // Baseline properties recreate an omitted section during layering.
    config["hmstitcher"]["enable"] = 0;
    config["application"]["complete-configuration"] = 0;
    const std::string left_uri = "file://" + (media_path.empty() ? game_dir / "left.mp4" : media_path).string();
    const std::string right_uri = "file://" + (media_path.empty() ? game_dir / "right.mp4" : media_path).string();
    config["source0"]["uri"] = left_uri;
    config["source0"]["uri-list"].push_back(left_uri);
    config["source1"]["uri"] = right_uri;
    config["source1"]["uri-list"].push_back(right_uri);
    std::ofstream output(path);
    output << YAML::Dump(config) << '\n';
    return output.good();
  } catch (const YAML::Exception&) {
    return false;
  }
}

// The number of bands the capture of a retained rink-mask input reported, or 0.
int capture_bands(const std::string& output) {
  const size_t record = output.find("step=mask-capture-read ");
  if (record == std::string::npos)
    return 0;
  const size_t bands = output.find("bands=", record);
  return bands < output.find('\n', record) ? std::atoi(output.c_str() + bands + 6) : 0;
}

// On 8-bit cameras without rotation the retained input is the canvas s.png was
// made from, so every row of the capture's GPU copies has to be in its place.
bool retained_input_is_the_snapshot(const fs::path& game, const std::string& input_id) {
  using namespace hm::stitching;
  // The limits configs/baseline.yaml ships.
  const auto input = InspectRinkMaskInput(game, input_id, RinkMaskInputLimits{2147483648ULL, 2214592512ULL});
  const cv::Mat snapshot = cv::imread((game / "_hockeymon/s.png").string(), cv::IMREAD_COLOR);
  if (!input.ok() || input->description.format != "rgba8" || snapshot.empty() ||
      snapshot.cols != static_cast<int>(input->description.width) ||
      snapshot.rows != static_cast<int>(input->description.height))
    return false;
  const auto same_row = [&](uint32_t y, const void* row, size_t) -> absl::Status {
    const auto* rgba = static_cast<const unsigned char*>(row);
    const cv::Vec3b* bgr = snapshot.ptr<cv::Vec3b>(static_cast<int>(y));
    for (int x = 0; x < snapshot.cols; ++x)
      if (bgr[x][0] != rgba[x * 4 + 2] || bgr[x][1] != rgba[x * 4 + 1] || bgr[x][2] != rgba[x * 4])
        return absl::DataLossError("a retained row differs from s.png");
    return absl::OkStatus();
  };
  return ReadRinkMaskInputRows(*input, same_row).ok();
}

size_t count_occurrences(const std::string& value, const std::string& needle, size_t begin, size_t end) {
  size_t count = 0;
  size_t position = begin;
  while (position < end && (position = value.find(needle, position)) != std::string::npos && position < end) {
    ++count;
    position += needle.size();
  }
  return count;
}

// Whether calibration ran this Hugin tool: it prints one timing record for each tool it runs.
bool tool_ran(const std::string& output, const std::string& tool) {
  const std::string record = "HSTREAM_TIMING scope=calibration step=tool ";
  const std::string detail = " detail=" + tool;
  for (size_t position = output.find(record); position != std::string::npos;
       position = output.find(record, position + 1)) {
    const size_t end = std::min(output.find('\n', position), output.size());
    if (end - position >= detail.size() && output.compare(end - detail.size(), detail.size(), detail) == 0)
      return true;
  }
  return false;
}

bool write_game_config(
    const fs::path& path,
    int control_points,
    const std::string& invalidation_id,
    bool artifacts_invalidated,
    int frame_count = 0,
    const std::string& control_point_matcher = "superpoint-lightglue") {
  std::ofstream output(path);
  // The synthetic views were generated for this geometry. Keep the fixture
  // independent of changes to the shipped physical-camera defaults. The
  // repeated grid also needs the neural matcher used to qualify this fixture;
  // dedicated AKAZE cases select that matcher explicitly.
  output << "game:\n"
         << "  videos:\n"
         << "    left: [left.mp4]\n"
         << "    right: [right.mp4]\n"
         << "  stitching:\n"
         << "    frame_offsets:\n"
         << "      left: 0\n"
         << "      right: 0\n"
         << "stitching:\n"
         // These cases exercise masks taken from the first stitched frame,
         // including multi-context runs that timed preparation rejects. The
         // timed case below selects its own frames.
         << "  rink_mask_frame_time: auto\n"
         << "  camera_config: gopro-mission-1\n"
         << "  camera_fov:\n"
         << "    horizontal_fov: 127.2\n"
         << "    vertical_fov: 95.0\n";
  if (frame_count > 0)
    output << "  calibration_frame_count: " << frame_count << "\n";
  if (!control_point_matcher.empty())
    output << "  control_point_matcher: " << control_point_matcher << "\n";
  output << "hstream_ui:\n"
         << "  video_roles:\n"
         << "    left: [left.mp4]\n"
         << "    right: [right.mp4]\n"
         << "  stitching_calibration:\n"
         << "    control_points: " << control_points << "\n"
         << (frame_count > 0 ? "    frame_count: " + std::to_string(frame_count) + "\n" : "") << "    status: pending\n"
         << "    stale_from: features\n"
         << "    artifacts_invalidated: " << (artifacts_invalidated ? "true" : "false") << "\n"
         << "    invalidation_id: " << invalidation_id << "\n";
  return output.good();
}

bool write_saved_stitch_time_invalidation(
    const fs::path& path,
    const std::string& stitch_frame_time,
    const std::string& invalidation_id) {
  try {
    YAML::Node config = YAML::LoadFile(path.string());
    config["game"]["stitching"]["frame_offsets"]["left"] = 0;
    config["game"]["stitching"]["frame_offsets"]["right"] = 0;
    config["stitching"]["stitch_frame_time"] = stitch_frame_time;
    config["stitching"]["calibration_frame_count"] = 4;
    YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    calibration["frame_count"] = 4;
    calibration["status"] = "pending";
    calibration["stale_from"] = "input";
    calibration["artifacts_invalidated"] = false;
    calibration["invalidation_id"] = invalidation_id;
    // path is <game>/_hockeymon/config.yaml, so the game is two levels up.
    return hm::stitching::publish_game_config(path.parent_path().parent_path(), YAML::Dump(config) + "\n").ok();
  } catch (const YAML::Exception&) {
    return false;
  }
}

bool write_rink_mask_invalidation(const fs::path& path, const std::string& invalidation_id) {
  try {
    YAML::Node config = YAML::LoadFile(path.string());
    YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "pending";
    calibration["stale_from"] = "rink-mask";
    calibration["artifacts_invalidated"] = true;
    calibration["invalidation_id"] = invalidation_id;
    std::error_code error;
    // The masks sit beside this config inside the private directory, so this
    // scan keeps the single parent while the publication below takes two.
    fs::directory_iterator masks(path.parent_path(), error);
    if (error)
      return false;
    for (const auto& entry : masks) {
      const std::string name = entry.path().filename().string();
      if (name.rfind("rink_mask_", 0) == 0 && entry.path().extension() == ".png") {
        fs::remove(entry.path(), error);
        if (error)
          return false;
      }
    }
    return hm::stitching::publish_game_config(path.parent_path().parent_path(), YAML::Dump(config) + "\n").ok();
  } catch (const YAML::Exception&) {
    return false;
  }
}

bool remove_rink_masks(const fs::path& game_dir) {
  std::error_code error;
  // Masks live in the private directory, so scanning the game root matched
  // nothing and every "must remove the saved rink mask" check passed on an
  // untouched mask.
  fs::directory_iterator entries(game_dir / "_hockeymon", error);
  if (error)
    return false;
  for (const auto& entry : entries) {
    const std::string name = entry.path().filename().string();
    if (name.rfind("rink_mask_", 0) == 0 && entry.path().extension() == ".png") {
      fs::remove(entry.path(), error);
      if (error)
        return false;
    }
  }
  return true;
}

bool clean_from_control_points(
    const fs::path& executable,
    const fs::path& pipeline_config,
    const fs::path& game_root,
    const std::string& invalidation_id) {
  return run_command(
      {executable.string(),
       "-g",
       "proto",
       "-c",
       pipeline_config.string(),
       "--clean-from-control-points",
       "--clean-expected-invalidation-id=" + invalidation_id},
      {{"HM_GAME_DIR", game_root.string()}, {"USE_NEW_NVSTREAMMUX", "yes"}});
}

bool stop_successfully(PipelineProcess* process, const char* message) {
  if (!expect(process->Interrupt(), message)) {
    return false;
  }
  int exit_code = -1;
  return expect(process->WaitForExit(&exit_code), "pipeline must stop promptly after SIGINT") &&
      expect(exit_code == 0, "pipeline must exit successfully after SIGINT");
}

bool runtime_caps_succeeded(PipelineProcess* process, const char* message) {
  const std::string& output = process->output();
  return expect(
      output.find("Failed to update runtime output caps downstream") == std::string::npos &&
          output.find("Failed to push runtime output caps downstream") == std::string::npos,
      message);
}

bool restart_completed_after_running(PipelineProcess* process, size_t after, size_t required_running_events = 1) {
  if (!process->WaitFor("HSTREAM_CALIBRATION stage=playback-restart status=complete", after, kCalibrationTimeout)) {
    return false;
  }
  const std::string& output = process->output();
  const size_t completion = output.find("HSTREAM_CALIBRATION stage=playback-restart status=complete", after);
  return completion != std::string::npos &&
      count_occurrences(output, "Pipeline running", after, completion) >= required_running_events;
}

} // namespace

int main(int argc, char** argv) {
  ::signal(SIGPIPE, SIG_IGN);
  if (argc != 3) {
    std::cerr << "FAIL: expected hstream-cli and videoprep plugin paths\n";
    return 1;
  }
  bool ok = true;
  std::string pattern = (fs::temp_directory_path() / "pipeline-stitching-calibration-test-XXXXXX").string();
  if (::mkdtemp(pattern.data()) == nullptr) {
    std::cerr << "FAIL: unable to create test directory\n";
    return 1;
  }
  const fs::path root(pattern);
  const fs::path game_root = root / "games";
  const fs::path game = game_root / "proto";
  const fs::path pipeline_config = root / "pipeline.yaml";
  const fs::path configure_only_pipeline_config = root / "configure-only-pipeline.yaml";
  const fs::path ordinary_uri_pipeline_config = root / "ordinary-uri-pipeline.yaml";
  const fs::path nonstitch_peer_pipeline_config = root / "nonstitch-peer-pipeline.yaml";
  const fs::path short_nonstitch_peer_pipeline_config = root / "short-nonstitch-peer-pipeline.yaml";
  const fs::path short_peer_media = root / "short-peer.mp4";
  const fs::path plugin_directory = fs::path(argv[2]).parent_path();
  // Root left.mp4/right.mp4 also give configure-only discovery explicit roles.
  // Synthetic patterns cannot provide rink evidence to orient unnamed cameras.
  // write_game_config uses a bare ofstream, which will not create the private
  // directory its config moved into. Without this every call to it failed and
  // the scenarios that depend on a game config never ran.
  fs::create_directories(game / "_hockeymon");
  ok &= expect(write_pipeline_config(pipeline_config), "pipeline config must be written");
  ok &= expect(
      write_configure_only_pipeline_config(configure_only_pipeline_config),
      "configure-only pipeline config must be written");
  ok &= expect(
      write_ordinary_uri_pipeline_config(ordinary_uri_pipeline_config), "ordinary URI pipeline config must be written");
  ok &= expect(
      write_nonstitch_peer_pipeline_config(nonstitch_peer_pipeline_config, game),
      "same-stage non-stitch peer config must be written");
  ok &= expect(
      write_nonstitch_peer_pipeline_config(short_nonstitch_peer_pipeline_config, game, short_peer_media),
      "short same-stage non-stitch peer config must be written");
  ok &= expect(
      run_command(
          {"ffmpeg",
           "-hide_banner",
           "-loglevel",
           "error",
           "-y",
           "-f",
           "lavfi",
           "-i",
           // Use the same qualified view at zero and delayed calibration times.
           // Moving testsrc patterns can produce ambiguous matches at time zero.
           "testsrc2=size=960x540:rate=15,drawgrid=width=37:height=29:thickness=2:color=white@0.6,"
           "trim=start_frame=899:end_frame=900,loop=loop=-1:size=1:start=0,setpts=N/(15*TB),format=yuv420p",
           "-f",
           "lavfi",
           "-i",
           "sine=frequency=1000:sample_rate=48000",
           "-filter_complex",
           "[0:v]split=2[l][r];[l]crop=640:480:0:30[left];[r]crop=640:480:320:30[right];"
           "[1:a]asplit=2[left_audio][right_audio]",
           "-map",
           "[left]",
           "-map",
           "[left_audio]",
           "-t",
           "60",
           "-c:v",
           "libx264",
           "-preset",
           "ultrafast",
           "-g",
           "15",
           "-pix_fmt",
           "yuv420p",
           "-c:a",
           "aac",
           (game / "left.mp4").string(),
           "-map",
           "[right]",
           "-map",
           "[right_audio]",
           "-t",
           "60",
           "-c:v",
           "libx264",
           "-preset",
           "ultrafast",
           "-g",
           "15",
           "-pix_fmt",
           "yuv420p",
           "-c:a",
           "aac",
           (game / "right.mp4").string()},
          {}),
      "overlapping camera videos must be generated");
  ok &= expect(
      run_command(
          {"ffmpeg",
           "-hide_banner",
           "-loglevel",
           "error",
           "-y",
           "-i",
           (game / "left.mp4").string(),
           "-t",
           "0.25",
           "-c",
           "copy",
           short_peer_media.string()},
          {}),
      "short ordinary-peer video must be generated");

  if (std::getenv("HM_TEST_STOP_REQUEST_ONLY")) {
    // A stop request made through the game's operation record, as the desktop's Request stop and a
    // revocation are, at moments when the stage's loop is not running. The pipeline looks at the record
    // while a stage's loop runs and at no other time, on a thread of the game operation library, and only
    // the thread that runs the loop may act on what that thread finds. A stop recorded at another time is
    // found by the first look, made as the loop is about to run, and acted on when that look returns: at
    // the loop's first turn or just after it.
    namespace op = hm::game_operation;
    ok &= expect(
        write_game_config(game / "_hockeymon/config.yaml", 128, "stop-request", false, 1, "akaze-hamming"),
        "stop-request fixture must be written");
    YAML::Node config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    // Synthetic rectilinear crops, as in the watchdog fixture.
    config["stitching"]["camera_config"] = "manual";
    config["stitching"]["camera_automation"]["fov"] = false;
    config["stitching"]["camera_automation"]["lens"] = false;
    config["stitching"]["input_lens"] =
        YAML::Load("{projection: rectilinear, optimization: auto, distortion: [0, 0, 0], center_offset: [0, 0]}");
    config["stitching"]["mapping_backend"] = "opencv-magsac";
    config["stitching"]["projection"] = "rectilinear";
    std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(config) << '\n';
    // The stop of the claim the pipeline made for itself, written as an owner's stop is.
    const auto request_stop = [&game] {
      auto lock = op::Lock::Acquire(game);
      if (!lock.ok())
        return false;
      const auto owner = (*lock)->Read();
      return owner.ok() && owner->has_value() && (*lock)->RequestCancel((*owner)->token, (*owner)->revision).ok();
    };
    // A case that fails prints what its pipeline said, and the cases after it still run: each stands for a
    // moment of its own.
    bool every_case = true;
    const auto judged = [&ok, &every_case](PipelineProcess* process, const char* label) {
      if (!ok) {
        process->DumpOutput(label);
        every_case = false;
      }
      ok = true;
    };
    const auto played_on = [](PipelineProcess* process, size_t after) {
      return process->WaitForProgressAtOrBeyond(1, after, std::chrono::seconds(0));
    };
    const std::string mask_started = "HSTREAM_CALIBRATION stage=rink-mask status=started";
    const std::string restarted = "HSTREAM_CALIBRATION stage=playback-restart status=complete";
    const std::string loop_reached = "Runtime commands:";
    const std::string preroll_interrupted = "Interrupt received during pipeline preroll";
    const auto has = [](PipelineProcess* process, const std::string& text, size_t after = 0) {
      return process->output().find(text, after) != std::string::npos;
    };
    // The pipeline counts its looks at the record for these cases (HM_TEST_REPORT_STOP_LOOKS) and says the count as
    // each stage begins (`stage`), when its pause for the models is over (`paused`), when its loop has returned
    // (`loop-ended`) and when the stage has been taken down (`stage-ended`). `beside_loops` is the looks between a
    // stage's `paused` and its `loop-ended`: the loop's own, those the watch makes while a test holds the stage before
    // its loop, and with them any that were made in the stage's steps before the watch starts (the post-configuration,
    // the state change to playing), which no report divides from the loop. `outside` is every other look between the
    // first report and the last: the pauses, the teardowns and what lies between two stages. Looks before the first
    // report and after the last are not counted, and a pipeline that ends without a report it owed, as a process does
    // that is ended, is judged by the reports it made.
    ::setenv("HM_TEST_REPORT_STOP_LOOKS", "1", 1);
    struct Looks {
      long outside = 0, beside_loops = 0;
      int loops = 0;
    };
    const auto looks = [](PipelineProcess* process) {
      const std::string& output = process->output();
      const std::string marker = "HSTREAM_TEST_STOP_LOOKS at=";
      Looks result;
      std::string previous;
      long first = -1, last = -1;
      for (size_t at = output.find(marker); at != std::string::npos; at = output.find(marker, at + 1)) {
        const size_t name = at + marker.size(), space = output.find(' ', name);
        const size_t count = output.find("looks=", name);
        if (space == std::string::npos || count == std::string::npos)
          break;
        const std::string where = output.substr(name, space - name);
        const long made = std::strtol(output.c_str() + count + 6, nullptr, 10);
        if (first < 0)
          first = made;
        if (previous == "paused" && where == "loop-ended") {
          result.beside_loops += made - last;
          ++result.loops;
        }
        previous = where;
        last = made;
      }
      result.outside = first < 0 ? -1 : last - first - result.beside_loops;
      return result;
    };
    // What a run did, for the log of a run of these cases.
    const auto report = [&](PipelineProcess* process, const char* label, size_t requested, int exit_code) {
      std::cerr << "HSTREAM_TEST_STOP_REQUEST case=" << label << " exit=" << exit_code
                << " loop_reached_after_request=" << has(process, loop_reached, requested)
                << " loops_reached=" << count_occurrences(process->output(), loop_reached, 0, process->output().size())
                << " preroll_interrupted=" << has(process, preroll_interrupted)
                << " restarted_after_request=" << has(process, restarted, requested)
                << " played_a_second_after_request=" << played_on(process, requested)
                << " looks_outside_loops=" << looks(process).outside
                << " looks_beside_loops=" << looks(process).beside_loops << " loops=" << looks(process).loops << '\n';
    };

    // The calibration these cases start from, run to its end.
    {
      PipelineProcess calibration;
      int exit_code = -1;
      ok &= expect(
          calibration.Start(
              argv[1], pipeline_config, game_root, plugin_directory, "stop-request", 128, false, "00:00:00", 1),
          "calibration for the stop requests must start");
      ok &= expect(
          calibration.WaitForExit(&exit_code, kCalibrationTimeout), "calibration for the stop requests must finish");
      ok &= expect(exit_code == 0, "calibration for the stop requests must succeed");
      if (!ok) {
        calibration.DumpOutput("stop request calibration");
        std::cerr << "fixture retained at " << root << '\n';
        return 1;
      }
    }

    // During a calibration stage's preroll: the mask is made in the pause for the models, which lasts the eight seconds
    // the test gives the inference. The stop is the record's alone. The pause ends early only for an interrupt signal,
    // so it goes to its end, the stage's loop is reached, and the stage ends when the first look returns, at the loop's
    // first turn or just after it: no playback follows. In those eight seconds, and while the stage is taken down, the
    // pipeline makes no look: a look holds the game's shared admission, and a plugin that asks for the game's admission
    // without waiting is refused during one. The play tracker asks so for its rink map whenever its caps are set, which
    // for the first graph of a stage that prerolls, as this fixture's is made to, is in this pause.
    ::setenv("HM_TEST_MODEL_INITIALIZATION_TIMEOUT_MS", "2000", 1);
    {
      ok &= expect(
          write_rink_mask_invalidation(game / "_hockeymon/config.yaml", "stop-preroll"),
          "the mask must be invalidated for the stop during preroll");
      PipelineProcess preroll;
      ok &= expect(
          preroll.Start(
              argv[1],
              pipeline_config,
              game_root,
              plugin_directory,
              "stop-preroll",
              128,
              false,
              /*stitch_frame_time=*/"00:00:00",
              /*time_limit_seconds=*/1,
              /*stitch_rotate_degrees=*/{},
              /*supply_runtime_invalidation=*/true,
              /*rink_inference_delay_ms=*/8000),
          "the pipeline for the stop during preroll must start");
      ok &= expect(preroll.WaitFor(mask_started, 0, kCalibrationTimeout), "the mask must start during preroll");
      const size_t requested = preroll.Mark();
      ok &= expect(!has(&preroll, loop_reached), "the mask must start before the stage's loop is reached");
      ok &= expect(request_stop(), "a stop must be recorded for the pipeline's claim during preroll");
      int exit_code = -1;
      ok &= expect(
          preroll.WaitForExit(&exit_code, kCalibrationTimeout), "a stop recorded during preroll must end the run");
      report(&preroll, "preroll", requested, exit_code);
      ok &= expect(exit_code == 0, "a run stopped during preroll must exit as a stopped run does");
      ok &= expect(
          has(&preroll, loop_reached, requested) && !has(&preroll, preroll_interrupted),
          "a stop of the record must leave the pause to its end and wait for the stage's loop");
      ok &= expect(
          !has(&preroll, restarted, requested) && !played_on(&preroll, requested),
          "the stage must end as its loop starts, before playback");
      ok &= expect(
          looks(&preroll).outside == 0 && looks(&preroll).loops >= 1 && looks(&preroll).beside_loops >= 1,
          "a stage must look for a stop while its loop runs, and neither in its pause nor in its teardown");
      judged(&preroll, "stop during preroll");
    }

    // The same with an interrupt signal beside the record's stop. The signal is the pause's own to see, and
    // the record's stop takes nothing from it: the pause cancels its work and the run ends without reaching the
    // stage's loop. Its exit status is the pause's as well, and is not judged here: under the two seconds this
    // fixture gives the pause, the cancelled preroll is reported as a timeout, whichever thread looks at the
    // record.
    {
      ok &= expect(
          write_rink_mask_invalidation(game / "_hockeymon/config.yaml", "stop-preroll-signal"),
          "the mask must be invalidated for the stop with a signal");
      PipelineProcess signalled;
      ok &= expect(
          signalled.Start(
              argv[1],
              pipeline_config,
              game_root,
              plugin_directory,
              "stop-preroll-signal",
              128,
              false,
              /*stitch_frame_time=*/"00:00:00",
              /*time_limit_seconds=*/1,
              /*stitch_rotate_degrees=*/{},
              /*supply_runtime_invalidation=*/true,
              /*rink_inference_delay_ms=*/30000),
          "the pipeline for the stop with a signal must start");
      ok &= expect(signalled.WaitFor(mask_started, 0, kCalibrationTimeout), "the mask must start during preroll");
      const size_t requested = signalled.Mark();
      ok &= expect(request_stop(), "a stop must be recorded beside the signal");
      // Long enough for two looks, if any were made in the pause: none is, and the signal alone ends it.
      std::this_thread::sleep_for(std::chrono::milliseconds(1000));
      ok &= expect(signalled.Interrupt(), "the signal must be sent");
      int exit_code = -1;
      ok &= expect(signalled.WaitForExit(&exit_code), "a signal beside the record's stop must end the pause at once");
      report(&signalled, "preroll-signal", requested, exit_code);
      ok &= expect(
          has(&signalled, preroll_interrupted, requested) && !has(&signalled, loop_reached),
          "the pause must take the signal, and the stage's loop must not be reached");
      ok &= expect(looks(&signalled).outside == 0, "a pause that a signal ends must have made no look");
      judged(&signalled, "stop with a signal during preroll");
    }
    ::unsetenv("HM_TEST_MODEL_INITIALIZATION_TIMEOUT_MS");

    // While a preparation pass is taken down. A mask taken at a chosen time of the recording is made in a
    // pass of its own: the pass ends its loop when the mask is there, its graph is destroyed, and the next
    // pass plays. The stop is recorded when the mask is complete, as the preparation pass's loop ends. While
    // that pass is taken down and the next is prepared nothing looks; the first look of the playing pass,
    // made as its loop is about to run, finds the stop. The preparation is whole all the same, and the
    // playing pass's loop ends when that look returns, at its first turn or just after it: no playback follows.
    const std::string prepared = "HSTREAM_CALIBRATION stage=calibration status=complete";
    {
      config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      config["stitching"]["rink_mask_frame_time"] = "00:00:05";
      std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(config) << '\n';
      ok &= expect(
          write_rink_mask_invalidation(game / "_hockeymon/config.yaml", "stop-teardown"),
          "the mask must be invalidated for the stop between passes");
      PipelineProcess between;
      ok &= expect(
          between.Start(
              argv[1], pipeline_config, game_root, plugin_directory, "stop-teardown", 128, false, "00:00:00", 0),
          "the pipeline for the stop between passes must start");
      const std::string mask_complete = "HSTREAM_CALIBRATION stage=rink-mask status=complete";
      ok &= expect(between.WaitFor(mask_complete, 0, kCalibrationTimeout), "the mask must complete in its own pass");
      const size_t requested = between.Mark();
      ok &= expect(request_stop(), "a stop must be recorded between the passes");
      int exit_code = -1;
      ok &= expect(
          between.WaitForExit(&exit_code, kCalibrationTimeout), "a stop recorded between passes must end the run");
      report(&between, "between-passes", requested, exit_code);
      // The preparation's last line follows the mask's by a fifth of a second: looked for after the mask's
      // line, not after the moment this test got round to recording the stop.
      const size_t mask_said = between.output().find(mask_complete);
      std::cerr << "HSTREAM_TEST_STOP_REQUEST case=between-passes prepared_after_mask="
                << has(&between, prepared, mask_said)
                << " preparing=" << has(&between, "Preparing mask at recording time") << '\n';
      ok &= expect(exit_code == 0, "a run stopped between passes must exit as a stopped run does");
      ok &= expect(
          has(&between, "Preparing mask at recording time") && mask_said != std::string::npos &&
              has(&between, prepared, mask_said),
          "a stop recorded as a preparation pass ends must leave the preparation whole");
      ok &= expect(
          has(&between, loop_reached, requested) && !played_on(&between, requested),
          "the playing pass's loop must end as it starts, before playback");
      ok &= expect(looks(&between).outside == 0, "no look may be made while a pass is taken down or the next prepared");
      judged(&between, "stop between passes");
    }

    // As a run starts: the stop is in the record as soon as the pipeline has made its claim, while the graph is
    // still being built or the models are prepared. Nothing looks for it then, and nothing ends the pause for
    // it. The first look, made as the stage's loop is about to run, finds it, and the run ends when that look
    // returns, at the loop's first turn or just after it.
    {
      PipelineProcess starting;
      ok &= expect(
          starting.Start(
              argv[1],
              pipeline_config,
              game_root,
              plugin_directory,
              "stop-teardown",
              128,
              false,
              /*stitch_frame_time=*/"00:00:00",
              /*time_limit_seconds=*/0,
              /*stitch_rotate_degrees=*/{},
              /*supply_runtime_invalidation=*/false),
          "the pipeline that is stopped as it starts must start");
      bool recorded = false;
      const auto give_up = std::chrono::steady_clock::now() + kControlTimeout;
      while (!(recorded = request_stop()) && std::chrono::steady_clock::now() < give_up)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      const size_t requested = starting.Mark();
      ok &= expect(
          recorded && !has(&starting, loop_reached), "the stop must be recorded before the stage's loop is reached");
      int exit_code = -1;
      ok &= expect(
          starting.WaitForExit(&exit_code, kCalibrationTimeout), "a stop recorded as a run starts must end the run");
      report(&starting, "start", requested, exit_code);
      ok &= expect(exit_code == 0, "a run stopped as it starts must exit as a stopped run does");
      ok &= expect(
          !has(&starting, preroll_interrupted) && !played_on(&starting, requested),
          "a stop recorded as a run starts must not interrupt the pause, and no playback may follow");
      ok &= expect(looks(&starting).outside == 0, "a run that is stopped as it starts must look only beside its loop");
      judged(&starting, "stop as the run starts");
    }

    // Between the watch's start and the loop's first turn: the stage is held there for three seconds, with
    // its graph playing, its watch looking and its loop not yet running, and the stop is recorded then. The
    // graph plays on for those seconds, and the loop's first turn ends the run. A quit asked of the loop
    // while it is held would be lost, and the run would play on until the test's twenty seconds are over.
    ::setenv("HM_TEST_MAIN_LOOP_START_DELAY_MS", "3000", 1);
    {
      PipelineProcess held;
      ok &= expect(
          held.Start(
              argv[1],
              pipeline_config,
              game_root,
              plugin_directory,
              "stop-teardown",
              128,
              false,
              /*stitch_frame_time=*/"00:00:00",
              /*time_limit_seconds=*/0,
              /*stitch_rotate_degrees=*/{},
              /*supply_runtime_invalidation=*/false),
          "the pipeline whose loop is held must start");
      ok &= expect(held.WaitFor(loop_reached, 0, kCalibrationTimeout), "the held stage must reach its loop");
      const size_t requested = held.Mark();
      ok &= expect(request_stop(), "a stop must be recorded while the loop is held");
      int exit_code = -1;
      ok &= expect(held.WaitForExit(&exit_code), "a stop found before the loop's first turn must end the run");
      report(&held, "held-loop", requested, exit_code);
      ok &= expect(exit_code == 0, "a run stopped before its loop's first turn must exit as a stopped run does");
      ok &= expect(
          count_occurrences(held.output(), loop_reached, 0, held.output().size()) == 1 &&
              !has(&held, "Preparing mask at recording time"),
          "the held run must be one playing pass");
      // The watch looks every 0.4 s through the three seconds the stage is held. Were no watch started, the
      // loop's timer would make the look itself, once, when the loop runs.
      ok &= expect(
          looks(&held).outside == 0 && looks(&held).beside_loops >= 2,
          "the held run must look for the stop while it is held, on the watch's thread, and at no other time");
      judged(&held, "stop before the loop's first turn");
    }
    ::unsetenv("HM_TEST_MAIN_LOOP_START_DELAY_MS");
    ::unsetenv("HM_TEST_REPORT_STOP_LOOKS");
    if (!every_case) {
      std::cerr << "fixture retained at " << root << '\n';
      return 1;
    }
    fs::remove_all(root);
    return 0;
  }

  if (std::getenv("HM_TEST_CALIBRATION_WATCHDOG_ONLY")) {
    ok &= expect(
        write_game_config(game / "_hockeymon/config.yaml", 128, "watchdog", false, 1, "akaze-hamming"),
        "watchdog fixture must be written");
    YAML::Node config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    // These are synthetic rectilinear crops, not footage from the named lens
    // profile used by the older lifecycle fixtures.
    config["stitching"]["camera_config"] = "manual";
    config["stitching"]["camera_automation"]["fov"] = false;
    config["stitching"]["camera_automation"]["lens"] = false;
    config["stitching"]["input_lens"] =
        YAML::Load("{projection: rectilinear, optimization: auto, distortion: [0, 0, 0], center_offset: [0, 0]}");
    config["stitching"]["mapping_backend"] = "opencv-magsac";
    config["stitching"]["projection"] = "rectilinear";
    std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(config) << '\n';
    ::setenv("HM_URI_PLAYLIST_BARRIER_STALL_SECONDS", "2", 1);
    PipelineProcess calibration;
    ok &= expect(
        calibration.Start(
            argv[1],
            pipeline_config,
            game_root,
            plugin_directory,
            "watchdog",
            128,
            false,
            /*stitch_frame_time=*/"00:00:00",
            /*time_limit_seconds=*/1,
            /*stitch_rotate_degrees=*/{},
            /*supply_runtime_invalidation=*/true,
            /*rink_inference_delay_ms=*/8000,
            /*supply_control_points_environment=*/true,
            // Concurrent contexts skip serialized PAUSED preroll, so only the
            // calibration phase messages can suspend the playlist watchdog.
            /*same_stage_instances=*/2,
            /*completion_timeout_ms=*/2000,
            /*suppress_calibration_completion=*/false,
            /*pipeline_recreate_seconds=*/0,
            /*enabled_source_type=*/"URI-MULTIPLE",
            /*same_stage_peer_config=*/{},
            /*suppress_restart_playing=*/false,
            /*restart_timeout_ms=*/0,
            /*inject_calibration_error=*/false,
            /*inject_replacement_eos=*/false,
            /*inject_calibration_eos=*/true),
        "slow calibration must start with both watchdog budgets shorter than rink inference");
    ::unsetenv("HM_URI_PLAYLIST_BARRIER_STALL_SECONDS");
    int exit_code = -1;
    ok &= expect(calibration.WaitForExit(&exit_code, kCalibrationTimeout), "slow calibration must finish");
    ok &= expect(exit_code == 0, "slow calibration must survive both watchdog budgets");
    ok &= expect(
        calibration.output().find("HSTREAM_CALIBRATION stage=rink-mask status=started") != std::string::npos &&
            calibration.output().find("HSTREAM_CALIBRATION stage=playback-restart status=complete") !=
                std::string::npos,
        "slow rink calibration must complete and restart playback");
    ok &= expect(
        calibration.output().find("no-progress watchdog expired") == std::string::npos &&
            calibration.output().find("Timed out waiting for stitching calibration completion") == std::string::npos,
        "neither watchdog may expire while calibration owns the decoders");
    if (!ok) {
      calibration.DumpOutput("calibration watchdog");
      std::cerr << "fixture retained at " << root << '\n';
      return 1;
    }
    ok &= expect(
        write_rink_mask_invalidation(game / "_hockeymon/config.yaml", "preroll-watchdog"),
        "preroll watchdog must invalidate the rink mask");
    ::setenv("HM_TEST_MODEL_INITIALIZATION_TIMEOUT_MS", "2000", 1);
    PipelineProcess preroll;
    ok &= expect(
        preroll.Start(
            argv[1],
            pipeline_config,
            game_root,
            plugin_directory,
            "preroll-watchdog",
            128,
            false,
            /*stitch_frame_time=*/"00:00:00",
            /*time_limit_seconds=*/1,
            /*stitch_rotate_degrees=*/{},
            /*supply_runtime_invalidation=*/true,
            /*rink_inference_delay_ms=*/8000),
        "slow calibration must start during native PAUSED preroll");
    ::unsetenv("HM_TEST_MODEL_INITIALIZATION_TIMEOUT_MS");
    exit_code = -1;
    ok &= expect(preroll.WaitForExit(&exit_code, kCalibrationTimeout), "preroll calibration must finish");
    ok &= expect(exit_code == 0, "calibration must not spend the model-initialization budget");
    ok &= expect(
        preroll.output().find("HSTREAM_CALIBRATION stage=rink-mask status=started") != std::string::npos &&
            preroll.output().find("HSTREAM_CALIBRATION stage=playback-restart status=complete") != std::string::npos,
        "calibration must finish before the preroll pipeline restarts playback");
    ok &= expect(
        preroll.output().find("HSTREAM_CALIBRATION stage=rink-mask status=started") <
            preroll.output().find("Runtime commands:"),
        "the slow mask must start during preroll, before the main loop dispatches bus messages");
    if (!ok) {
      preroll.DumpOutput("preroll watchdog");
      std::cerr << "fixture retained at " << root << '\n';
      return 1;
    }
    fs::remove_all(root);
    return 0;
  }

  if (std::getenv("HM_TEST_RINK_MASK_TIME_ONLY")) {
    ok &= expect(
        write_game_config(game / "_hockeymon/config.yaml", 128, "timed-mask", false, 1, "akaze-hamming"),
        "Timed mask fixture must be written");
    YAML::Node config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    // Synthetic rectilinear crops, as in the watchdog fixture: the named lens
    // profile of the older fixtures needs the NONA backend.
    config["stitching"]["camera_config"] = "manual";
    config["stitching"]["camera_automation"]["fov"] = false;
    config["stitching"]["camera_automation"]["lens"] = false;
    config["stitching"]["input_lens"] =
        YAML::Load("{projection: rectilinear, optimization: auto, distortion: [0, 0, 0], center_offset: [0, 0]}");
    config["stitching"]["mapping_backend"] = "opencv-magsac";
    config["stitching"]["projection"] = "rectilinear";
    config["stitching"]["rink_mask_frame_time"] = "-00:00:01";
    config["stitching"]["stitch_frame_time"] = "00:00:59.900";
    std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(config) << '\n';
    // The canvas fits one band of the retained input many times over. A band of
    // 64 KiB makes the stitcher copy it from the GPU in several.
    ::setenv("HSTREAM_RINK_MASK_INPUT_BAND_BYTES", "65536", 1);
    std::string first_generation;
    int pass = 0;
    for (const std::string selection : {"-00:00:01", "00:00:05", "00:00:05"}) {
      config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      config["stitching"]["rink_mask_frame_time"] = selection;
      std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(config) << '\n';
      const auto mask_before = fs::exists(game / "_hockeymon/rink_mask_0.png")
          ? fs::last_write_time(game / "_hockeymon/rink_mask_0.png")
          : fs::file_time_type{};
      PipelineProcess timed;
      int exit_code = -1;
      ok &= expect(
          timed.Start(
              argv[1], pipeline_config, game_root, plugin_directory, "timed-mask", 128, false, "00:00:59.900", 1),
          "Timed mask pipeline must start");
      ok &= expect(
          timed.WaitForExit(&exit_code, kCalibrationTimeout), "Timed mask run must finish after normal playback");
      ok &= expect(exit_code == 0, "Timed mask run must succeed");
      if (!ok) {
        timed.DumpOutput("timed mask");
        std::cerr << "fixture retained at " << root << '\n';
        return 1;
      }
      config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      const YAML::Node frame = config["rink"]["mask_frame"];
      ok &= expect(
          frame["selection"].as<std::string>() == selection &&
              frame["recording_time_ns"].as<uint64_t>() ==
                  (selection.front() == '-' ? 59000000000ULL : 5000000000ULL) &&
              frame["sources"].size() == 2,
          "Mask provenance must identify the selected recording frame and both camera sources");
      const std::string generation = config["rink"]["stitched_output_generation"].as<std::string>();
      if (first_generation.empty())
        first_generation = generation;
      ok &= expect(first_generation == generation, "Changing only the mask time must preserve alignment/maps");
      const bool prepared = timed.output().find("Preparing mask at recording time") != std::string::npos;
      ok &= expect(prepared == (pass < 2), "Only new mask selections must run preparation");
      if (prepared) {
        ok &= expect(
            capture_bands(timed.output()) > 1 &&
                retained_input_is_the_snapshot(game, frame["input_id"].as<std::string>("")),
            "The retained input, captured in several bands, must hold the frame the mask was made from");
        // The forced profile's session is a stand-in, created the way the
        // model's is: started beside the capture and taken for inference, so
        // no session is created that does not run one.
        ok &= expect(
            timed.output().find("step=rink-session-wait ") != std::string::npos &&
                count_occurrences(timed.output(), "step=rink-session ", 0, timed.output().size()) ==
                    count_occurrences(timed.output(), "step=rink-infer ", 0, timed.output().size()),
            "Mask preparation must take the session it started beside the capture");
        const std::string restart_event = "HSTREAM_CALIBRATION stage=playback-restart status=complete";
        const size_t restart = timed.output().find(restart_event);
        ok &= expect(
            restart != std::string::npos &&
                count_occurrences(timed.output(), restart_event, 0, timed.output().size()) == 1 &&
                count_occurrences(timed.output(), "Pipeline running", 0, restart) == (pass == 0 ? 3 : 2),
            "Timed mask preparation must acknowledge normal PLAYING exactly once so the UI closes calibration");
      }
      if (pass == 2)
        ok &= expect(
            fs::last_write_time(game / "_hockeymon/rink_mask_0.png") == mask_before,
            "A repeated time must reuse the saved mask");
      for (const auto& source : frame["sources"])
        ok &= expect(
            std::abs(source["seconds"].as<double>() - (pass == 0 ? 59.0 : 5.0)) < 0.1,
            "Actual sampled camera timestamps must match the mask target");
      ++pass;
      ok &= expect(
          timed.output().find("Ignoring stale stitching completion") == std::string::npos,
          "Preparation completion must retain stage/run ownership");
      if (!ok) {
        timed.DumpOutput("timed mask provenance");
        std::cerr << "fixture retained at " << root << '\n';
        return 1;
      }
    }
    config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    config["stitching"]["rink_mask_frame_time"] = "00:00:07";
    std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(config) << '\n';
    PipelineProcess cancelled;
    int cancelled_exit = -1;
    ok &= expect(
        cancelled.Start(
            argv[1],
            pipeline_config,
            game_root,
            plugin_directory,
            "timed-mask",
            128,
            false,
            "00:00:59.900",
            1,
            {},
            true,
            3000),
        "Cancellable mask preparation must start");
    ok &= expect(
        cancelled.WaitFor("Looking for the ice surface", 0, kCalibrationTimeout),
        "Cancellation fixture must reach mask preparation");
    ok &= expect(
        cancelled.Interrupt() && cancelled.WaitForExit(&cancelled_exit),
        "Cancelling mask preparation must promptly stop the pipeline");
    ok &= expect(
        cancelled.output().find("stage=playback-restart status=complete") == std::string::npos,
        "Cancelled mask preparation must not acknowledge normal playback");
    config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    ok &= expect(
        config["rink"]["mask_frame"]["selection"].as<std::string>() == "00:00:05" &&
            config["rink"]["stitched_output_generation"].as<std::string>() == first_generation,
        "Cancellation must not publish a replacement mask or alter alignment");
    if (!ok) {
      cancelled.DumpOutput("cancelled mask");
      std::cerr << "fixture retained at " << root << '\n';
      return 1;
    }
    // A Stop while the session is still being created, five seconds here, and
    // the mask is waiting for it. The stitcher gives its frame up without the
    // session: its worker reports the cancellation before the creation ends.
    // The process then waits for the creation where it destroys the stitcher,
    // and exits.
    ::setenv("HM_TEST_RINK_SESSION_DELAY_MS", "5000", 1);
    PipelineProcess creating;
    int creating_exit = -1;
    ok &= expect(
        creating.Start(
            argv[1], pipeline_config, game_root, plugin_directory, "timed-mask", 128, false, "00:00:59.900", 1),
        "Mask preparation with a slow session must start");
    ::unsetenv("HM_TEST_RINK_SESSION_DELAY_MS");
    ok &= expect(
        creating.WaitFor("step=mask-readback ", 0, kCalibrationTimeout),
        "The slow-session fixture must reach the frame its mask is made from");
    ok &= expect(
        creating.Interrupt() && creating.WaitForExit(&creating_exit),
        "A Stop during the session's creation must stop the pipeline");
    // main returns the code of its status, and a stopped mask preparation ends
    // CANCELLED, which is 1. Any other exit after the wait is a fault on the
    // way out: a signal, or the 70 of a teardown watchdog.
    if (creating_exit != 1)
      std::cerr << "exit status after a Stop during the session's creation: " << creating_exit << '\n';
    ok &= expect(creating_exit == 1, "A Stop during the session's creation must exit as a cancelled run");
    {
      // The stitcher prints the status twice and its worker once more when the
      // frame has returned: all three come before the creation's own record.
      const std::string cancellation = "Rink-mask calibration cancelled before inference";
      const std::string& output = creating.output();
      const size_t session = output.find("step=rink-session ");
      ok &= expect(
          session != std::string::npos && count_occurrences(output, cancellation, 0, output.size()) == 3 &&
              count_occurrences(output, cancellation, 0, session) == 3,
          "A Stop during the session's creation must end the stitcher's frame before the creation ends");
      // The stitcher's destruction is what waits, and it says so first.
      const size_t waiting = output.find("Waiting for the rink model's session");
      ok &= expect(
          waiting != std::string::npos && waiting < session && count_occurrences(output, cancellation, 0, waiting) == 3,
          "The stitcher's destruction must say that it waits for the session's creation");
      ok &= expect(
          output.find("step=rink-infer ") == std::string::npos &&
              output.find("stage=playback-restart status=complete") == std::string::npos,
          "A Stop during the session's creation must not run inference or restart playback");
    }
    config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    ok &= expect(
        config["rink"]["mask_frame"]["selection"].as<std::string>() == "00:00:05" &&
            config["rink"]["stitched_output_generation"].as<std::string>() == first_generation,
        "A Stop during the session's creation must not publish a mask or alter alignment");
    if (!ok) {
      creating.DumpOutput("mask stopped during session creation");
      std::cerr << "fixture retained at " << root << '\n';
      return 1;
    }
    YAML::Node legacy_pipeline = YAML::LoadFile(pipeline_config.string());
    legacy_pipeline["application"]["stage"] = -1;
    legacy_pipeline["hmstitcher"]["configure-only"] = 1;
    legacy_pipeline["hmstitcher"]["one-pass-mode"] = 0;
    std::ofstream(pipeline_config) << YAML::Dump(legacy_pipeline) << '\n';
    PipelineProcess legacy_stage;
    int legacy_exit = -1;
    ok &= expect(
        legacy_stage.Start(
            argv[1], pipeline_config, game_root, plugin_directory, "timed-mask", 128, false, "00:00:59.900", 1) &&
            legacy_stage.WaitForExit(&legacy_exit, kCalibrationTimeout) && legacy_exit == 0,
        "Legacy calibration stage must prepare the selected mask before finishing");
    config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    ok &= expect(
        config["rink"]["mask_frame"]["recording_time_ns"].as<uint64_t>() == 7000000000ULL &&
            config["rink"]["stitched_output_generation"].as<std::string>() == first_generation,
        "Legacy calibration stage must reuse alignment and honor the custom mask time");
    if (!ok) {
      legacy_stage.DumpOutput("legacy mask preparation");
      std::cerr << "fixture retained at " << root << '\n';
      return 1;
    }
    fs::remove_all(root);
    return ok ? 0 : 1;
  }

  {
    // The legacy graph sees a single reference pair. Its two calibration inputs
    // must still come from the signed sampling plan, including the wrapped pair.
    const fs::path signed_root = root / "signed-games";
    const fs::path signed_game = signed_root / "proto";
    const fs::path config_path = signed_game / "_hockeymon/config.yaml";
    fs::create_directories(config_path.parent_path());
    for (const char* camera : {"left.mp4", "right.mp4"})
      fs::create_symlink(game / camera, signed_game / camera);
    ok &= expect(write_game_config(config_path, 128, "unused", false, 2, "akaze-hamming"), "Write signed fixture");
    auto config = YAML::LoadFile(config_path.string());
    config["hstream_ui"].remove("stitching_calibration");
    config["stitching"]["control_point_limit"] = 128;
    config["stitching"]["camera_config"] = "manual";
    config["stitching"]["camera_automation"]["fov"] = false;
    config["stitching"]["camera_automation"]["lens"] = false;
    config["stitching"]["input_lens"] =
        YAML::Load("{projection: rectilinear, optimization: auto, distortion: [0, 0, 0], center_offset: [0, 0]}");
    config["stitching"]["mapping_backend"] = "opencv-magsac";
    config["stitching"]["projection"] = "rectilinear";
    std::ofstream(config_path) << YAML::Dump(config) << '\n';
    PipelineProcess legacy;
    legacy.AddArgument("--options=stitching.stitch_frame_time=-00:00:01,playback.start_seconds=10");
    int exit_code = -1;
    ok &= expect(
        legacy.Start(
            argv[1], configure_only_pipeline_config, signed_root, plugin_directory, {}, 128, false, {}, 0, {}, false) &&
            legacy.WaitForExit(&exit_code, kCalibrationTimeout) && exit_code == 0,
        "First configure-only stage must solve from its effective signed reference");
    // At 15 fps on this one-minute fixture the first sample is at 59 s.
    // Half the interval from 10 s to the end wraps the second sample to 34 s.
    for (const char* camera : {"left.mp4", "right.mp4"})
      for (const int sample : {59, 34}) {
        const auto still = std::string("keyframe seek/decode \"") + camera + "\" requested=" + std::to_string(sample) +
            " decoded=" + std::to_string(sample) + " ";
        ok &= expect(legacy.output().find(still) != std::string::npos, still.c_str());
      }
    if (!ok) {
      legacy.DumpOutput("first signed configure-only solve");
      std::cerr << "fixture retained at " << root << '\n';
      return 1;
    }
    if (std::getenv("HM_TEST_SIGNED_CONFIGURE_ONLY")) {
      fs::remove_all(root);
      return 0;
    }
  }

  PipelineProcess ordinary_uri;
  if (ok) {
    ok = [&] {
      if (!expect(
              write_game_config(game / "_hockeymon/config.yaml", 128, "ordinary-uri", false, 0, "akaze-hamming"),
              "ordinary URI calibration config must be written") ||
          !expect(
              ordinary_uri.Start(
                  argv[1],
                  ordinary_uri_pipeline_config,
                  game_root,
                  plugin_directory,
                  "ordinary-uri",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:30",
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/true,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/true,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI"),
              "ordinary URI calibration pipeline must start") ||
          !expect(
              ordinary_uri.WaitFor("A nonzero calibration start requires exactly two URI-MULTIPLE camera sources"),
              "unsupported ordinary URI calibration must fail before preroll")) {
        return false;
      }
      int exit_code = 0;
      return expect(ordinary_uri.WaitForExit(&exit_code), "unsupported ordinary URI calibration must exit promptly") &&
          expect(exit_code != 0, "unsupported ordinary URI calibration must return a failure") &&
          expect(ordinary_uri.output().find("HSTREAM_CALIBRATION stage=calibration status=complete") ==
                     std::string::npos,
                 "unsupported ordinary URI calibration must not publish completion from frame zero");
    }();
  }

  PipelineProcess periodic_recreation;
  if (ok) {
    ok = [&] {
      if (!expect(
              write_game_config(game / "_hockeymon/config.yaml", 128, "periodic-recreation", false, 1),
              "periodic recreation calibration config must be written") ||
          !expect(
              periodic_recreation.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "periodic-recreation",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:59.900",
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/true,
                  // Keep calibration active until the one-second timer fires.
                  /*rink_inference_delay_ms=*/3000,
                  /*supply_control_points_environment=*/true,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/1),
              "periodic recreation calibration pipeline must start") ||
          !expect(
              periodic_recreation.WaitFor(
                  "Deferring periodic pipeline recreation until stitching calibration completes",
                  0,
                  kCalibrationTimeout),
              "periodic recreation must defer while one-pass calibration is active")) {
        return false;
      }
      return stop_successfully(
          &periodic_recreation, "periodic recreation deferral must leave calibration interruptible");
    }();
  }

  PipelineProcess partial_eos;
  if (ok) {
    ok = [&] {
      if (!expect(
              write_game_config(game / "_hockeymon/config.yaml", 128, "partial-eos", false),
              "partial-EOS config must be written") ||
          !expect(
              partial_eos.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "partial-eos",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:59.900",
                  /*time_limit_seconds=*/1),
              "partial-EOS calibration pipeline must start") ||
          !expect(
              partial_eos.WaitFor("Stitching calibration reached EOS after capturing", 0, kCalibrationTimeout),
              "partial-EOS calibration must reject fewer than the requested frame pairs")) {
        return false;
      }
      int exit_code = 0;
      return expect(partial_eos.Interrupt(), "partial-EOS calibration must remain interruptible after under-capture") &&
          expect(partial_eos.WaitForExit(&exit_code, std::chrono::seconds(10)),
                 "partial-EOS calibration must exit after interruption") &&
          expect(exit_code != 0, "partial-EOS calibration must return a failure status");
    }();
  }

  PipelineProcess initial;
  if (ok) {
    ok = [&] {
      if (!expect(
              write_game_config(game / "_hockeymon/config.yaml", 128, "initial", false, 1),
              "initial game config must be written") ||
          !expect(
              initial.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "initial",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:59.900",
                  /*time_limit_seconds=*/1),
              "initial calibration pipeline must start") ||
          !expect(
              initial.WaitFor("HSTREAM_CALIBRATION stage=input status=complete", 0, kCalibrationTimeout),
              "initial calibration must capture synchronized inputs") ||
          !expect(
              initial.WaitFor("HSTREAM_CALIBRATION stage=orientation status=complete", 0, kCalibrationTimeout),
              "initial calibration must configure orientation") ||
          !expect(
              initial.WaitFor("Received EOS while awaiting calibration restart", 0, kCalibrationTimeout),
              "near-EOS calibration must preserve the bus watch until its restart is scheduled") ||
          !expect(
              initial.WaitFor("HSTREAM_CALIBRATION stage=calibration status=complete", 0, kCalibrationTimeout),
              "initial calibration must complete") ||
          !expect(
              initial.WaitFor("playback restarted after stitch-frame calibration", 0, kCalibrationTimeout),
              "a near-EOS stitch frame beyond the time limit must still restart normal playback") ||
          !expect(initial.WaitFor("Stitched canvas size:"), "initial calibration must publish the real canvas")) {
        return false;
      }
      if (!expect(
              restart_completed_after_running(&initial, 0),
              "normal playback must reach PLAYING before stitch-frame restart completes")) {
        return false;
      }
      return stop_successfully(
          &initial, "post-calibration playback must remain controllable after bypassing the calibration time limit");
    }();
  }

  PipelineProcess cached_pending;
  if (ok) {
    ok = [&] {
      if (!expect(
              cached_pending.Start(
                  argv[1], pipeline_config, game_root, plugin_directory, "initial", 128, false, "00:00:59.900"),
              "Program must resume pending calibration with cached stitching and rink artifacts") ||
          !expect(
              cached_pending.WaitFor(
                  "HSTREAM_CALIBRATION stage=playback-restart status=complete", 0, kCalibrationTimeout),
              "cached pending Program calibration must acknowledge playback restart") ||
          !expect(
              cached_pending.WaitForProgressAtOrBeyond(1, cached_pending.Mark()),
              "cached pending Program calibration must continue playing") ||
          !expect(
              cached_pending.output().find("Ignoring stale stitching completion") == std::string::npos,
              "cached pending Program must not emit unowned completion after playback reconstruction")) {
        return false;
      }
      return stop_successfully(&cached_pending, "cached pending Program playback must stop cleanly");
    }();
  }

  PipelineProcess configure_only_invalid_seam;
  if (ok) {
    ok = [&] {
      if (!expect(
              replace_seam_with_uniform_image(game / "_hockeymon/seam_file.png"),
              "configured seam must be replaceable with a same-size uniform image") ||
          !expect(
              configure_only_invalid_seam.Start(
                  argv[1],
                  configure_only_pipeline_config,
                  game_root,
                  plugin_directory,
                  {},
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false),
              "configure-only pipeline with invalid seam must start") ||
          !expect(
              configure_only_invalid_seam.WaitFor("Pipeline running"),
              "configure-only must run calibration after content validation rejects the existing seam")) {
        return false;
      }
      return stop_successfully(
                 &configure_only_invalid_seam,
                 "configure-only regression must release game ownership before the next scenario") &&
          expect(restore_configure_only_seam(game / "_hockeymon/seam_file.png"),
                 "configure-only regression must restore the valid seam fixture");
    }();
  }

  PipelineProcess one_pass_invalid_seam;
  if (ok) {
    ok = [&] {
      if (!expect(
              replace_seam_with_uniform_image(game / "_hockeymon/seam_file.png"),
              "one-pass seam must be replaceable with a same-size uniform image") ||
          !expect(
              one_pass_invalid_seam.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  {},
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/1),
              "one-pass pipeline with invalid seam must start") ||
          !expect(
              one_pass_invalid_seam.WaitFor(
                  "HSTREAM_CALIBRATION stage=calibration status=complete", 0, kCalibrationTimeout),
              "one-pass invalid-seam recovery must enter the tracked calibration lifecycle") ||
          !expect(
              one_pass_invalid_seam.WaitFor(
                  "playback restarted after stitch-frame calibration", 0, kCalibrationTimeout),
              "one-pass invalid-seam recovery must restart playback after calibration") ||
          !expect(
              restart_completed_after_running(&one_pass_invalid_seam, 0),
              "one-pass invalid-seam playback must reach PLAYING before restart completes")) {
        return false;
      }
      const size_t recreation_mark = one_pass_invalid_seam.Mark();
      std::error_code remove_error;
      fs::remove(game / "_hockeymon/seam_file.png", remove_error);
      int recreation_exit_code = 0;
      bool recreation_exited_normally = false;
      const bool replay_rejected = !remove_error &&
          one_pass_invalid_seam.WaitFor(
              "HSTREAM_PIPELINE_RECREATE status=failed reason=periodic-reconstruction",
              recreation_mark,
              kCalibrationTimeout) &&
          one_pass_invalid_seam.WaitForExit(&recreation_exit_code, kCalibrationTimeout, &recreation_exited_normally) &&
          recreation_exited_normally && recreation_exit_code != 0 &&
          one_pass_invalid_seam.output().find("captured stitching calibration frame", recreation_mark) ==
              std::string::npos;
      return expect(
                 replay_rejected,
                 "post-calibration recreation must reject artifact loss without replaying calibration authority") &&
          expect(restore_configure_only_seam(game / "_hockeymon/seam_file.png"),
                 "one-pass invalid-seam regression must restore the valid seam fixture");
    }();
  }

  PipelineProcess missing_completion;
  PipelineProcess zero_missing_completion;
  PipelineProcess zero_eos_completion;
  if (ok) {
    ok = [&] {
      if (!expect(
              write_rink_mask_invalidation(game / "_hockeymon/config.yaml", "missing-completion"),
              "missing-completion rink invalidation must be written") ||
          !expect(
              missing_completion.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "missing-completion",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:59.900",
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/true,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/true,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/15'000,
                  /*suppress_calibration_completion=*/true),
              "missing-completion calibration pipeline must start") ||
          !expect(
              missing_completion.WaitFor(
                  "suppressing calibration completion for lifecycle test", 0, kCalibrationTimeout),
              "missing-completion calibration must reach its completion boundary") ||
          !expect(
              missing_completion.WaitFor(
                  "Timed out waiting for stitching calibration completion after EOS", 0, std::chrono::seconds(30)),
              "EOS without a valid stitching completion must fail after a bounded wait")) {
        return false;
      }
      int exit_code = 0;
      return expect(
                 missing_completion.WaitForExit(&exit_code, std::chrono::seconds(10)),
                 "missing-completion calibration must exit after its completion timeout") &&
          expect(exit_code != 0, "missing-completion calibration must return a failure status");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(
              write_game_config(game / "_hockeymon/config.yaml", 128, "zero-missing-completion", false, 1),
              "zero-time missing-completion config must be written") ||
          !expect(
              zero_missing_completion.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "zero-missing-completion",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:00",
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/true,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/true,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/500,
                  /*suppress_calibration_completion=*/true,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI-MULTIPLE",
                  /*same_stage_peer_config=*/{},
                  /*suppress_restart_playing=*/false,
                  /*restart_timeout_ms=*/0,
                  /*inject_calibration_error=*/false,
                  /*inject_replacement_eos=*/false,
                  /*inject_calibration_eos=*/true),
              "zero-time missing-completion calibration must start") ||
          !expect(
              zero_missing_completion.WaitFor(
                  "Received EOS while awaiting calibration restart", 0, kCalibrationTimeout),
              "zero-time calibration EOS must be deferred while completion is pending") ||
          !expect(
              zero_missing_completion.WaitFor(
                  "Timed out waiting for stitching calibration completion after EOS", 0, kCalibrationTimeout),
              "zero-time calibration without completion must fail after a bounded wait")) {
        return false;
      }
      int exit_code = 0;
      return expect(
                 zero_missing_completion.WaitForExit(&exit_code, std::chrono::seconds(10)),
                 "zero-time missing completion must exit after its timeout") &&
          expect(exit_code != 0, "zero-time missing completion must return a failure status") &&
          expect(zero_missing_completion.output().find("HSTREAM_CALIBRATION stage=playback-restart status=complete") ==
                     std::string::npos,
                 "zero-time missing completion must not publish restart completion");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(
              write_game_config(game / "_hockeymon/config.yaml", 128, "zero-eos-completion", false, 1),
              "zero-time EOS completion config must be written") ||
          !expect(
              zero_eos_completion.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "zero-eos-completion",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:00",
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/true,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/true,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/30'000,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI-MULTIPLE",
                  /*same_stage_peer_config=*/{},
                  /*suppress_restart_playing=*/false,
                  /*restart_timeout_ms=*/0,
                  /*inject_calibration_error=*/false,
                  /*inject_replacement_eos=*/false,
                  /*inject_calibration_eos=*/true),
              "zero-time EOS completion calibration must start") ||
          !expect(
              zero_eos_completion.WaitFor("Received EOS while awaiting calibration restart", 0, kCalibrationTimeout),
              "zero-time calibration must consume EOS while waiting for completion") ||
          !expect(
              zero_eos_completion.WaitFor(
                  "HSTREAM_CALIBRATION stage=playback-restart status=complete", 0, kCalibrationTimeout),
              "zero-time calibration completion must finalize consumed EOS")) {
        return false;
      }
      int exit_code = 0;
      return expect(
                 zero_eos_completion.WaitForExit(&exit_code, std::chrono::seconds(10)),
                 "zero-time consumed EOS must terminate after completion") &&
          expect(exit_code == 0, "zero-time consumed EOS must remain a successful terminal condition");
    }();
  }

  PipelineProcess rotated;
  PipelineProcess saved_config;
  PipelineProcess completed_missing;
  PipelineProcess multi_context_nonzero;
  PipelineProcess nonstitch_peer;
  PipelineProcess short_nonstitch_peer;
  PipelineProcess fatal_error_with_peer;
  PipelineProcess replacement_eos;
  PipelineProcess restart_timeout;
  PipelineProcess multi_context_zero;
  std::string zero_time_invalidation_id;
  if (ok) {
    ok = [&] {
      if (!expect(
              write_saved_stitch_time_invalidation(
                  game / "_hockeymon/config.yaml", "00:00:00.500", "saved-config-time"),
              "saved stitch-time invalidation must be written over existing artifacts") ||
          !expect(
              saved_config.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false),
              "standalone launch must start from the saved invalidation") ||
          !expect(
              saved_config.WaitFor(
                  "Using persisted stitching calibration control-point limit 128", 0, kCalibrationTimeout),
              "standalone launch must restore the saved control-point limit without a pre-seeded environment") ||
          !expect(
              saved_config.WaitFor("HSTREAM_CALIBRATION stage=features status=started", 0, kCalibrationTimeout),
              "standalone launch must rebuild existing artifacts after a saved stitch-time change")) {
        return false;
      }
      const size_t restart_mark = saved_config.Mark();
      if (!expect(
              saved_config.WaitFor(
                  "playback restarted after stitch-frame calibration", restart_mark, kCalibrationTimeout),
              "standalone launch must honor the nonzero fractional stitch time from config.yaml") ||
          !expect(
              restart_completed_after_running(&saved_config, restart_mark),
              "standalone saved-time playback must reach PLAYING before restart completes")) {
        return false;
      }
      return stop_successfully(&saved_config, "standalone saved-time playback must accept Stop/SIGINT");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "completed-config fixture must remove only the saved rink mask") ||
          !expect(
              completed_missing.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false),
              "completed config with a missing artifact must start standalone recalibration") ||
          !expect(
              completed_missing.WaitFor(
                  "Using persisted stitching calibration control-point limit 128", 0, kCalibrationTimeout),
              "runtime-discovered recalibration must restore completed config control points") ||
          !expect(
              completed_missing.WaitFor("playback restarted after stitch-frame calibration", 0, kCalibrationTimeout),
              "runtime-discovered recalibration must honor the saved nonzero stitch time") ||
          !expect(
              restart_completed_after_running(&completed_missing, 0),
              "runtime-discovered recalibration must reach PLAYING before restart completes")) {
        return false;
      }
      return stop_successfully(
          &completed_missing, "runtime-discovered completed-config recalibration must accept Stop/SIGINT");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "multi-context nonzero fixture must remove the saved rink mask") ||
          !expect(
              multi_context_nonzero.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/2000,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/2),
              "two same-stage nonzero calibration contexts must start") ||
          !expect(
              multi_context_nonzero.WaitFor(
                  "HSTREAM_CALIBRATION stage=rink-mask status=started", 0, kCalibrationTimeout),
              "same-stage nonzero calibration must enter cancellable rink-mask work") ||
          !expect(
              multi_context_nonzero.WaitFor(
                  "playback restarted after stitch-frame calibration", 0, kCalibrationTimeout),
              "shared nonzero completion must recreate every calibration context") ||
          !expect(
              restart_completed_after_running(&multi_context_nonzero, 0, 2),
              "same-stage nonzero replacements must reach PLAYING before restart completes") ||
          !expect(
              multi_context_nonzero.output().find("Failed to pause pipeline before stitch-frame restart") ==
                  std::string::npos,
              "shared nonzero completion must not pause a busy calibration peer") ||
          !expect(
              multi_context_nonzero.output().find("ERROR from hmstitcher") == std::string::npos,
              "intentional peer calibration cancellation must not post a pipeline error")) {
        return false;
      }
      return stop_successfully(&multi_context_nonzero, "same-stage nonzero playback must remain controllable");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "non-stitch peer fixture must remove the saved rink mask") ||
          !expect(
              nonstitch_peer.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI-MULTIPLE",
                  /*same_stage_peer_config=*/nonstitch_peer_pipeline_config),
              "calibration pipeline with an ordinary same-stage peer must start") ||
          !expect(
              nonstitch_peer.WaitFor("HSTREAM_CALIBRATION stage=calibration status=complete", 0, kCalibrationTimeout),
              "calibration pipeline with an ordinary peer must complete") ||
          !expect(
              nonstitch_peer.WaitFor(
                  "HSTREAM_CALIBRATION stage=playback-restart status=complete", 0, kCalibrationTimeout),
              "calibration pipeline and its ordinary peer must restart")) {
        return false;
      }
      const std::string& output = nonstitch_peer.output();
      const size_t calibration_position = output.rfind("HSTREAM_CALIBRATION stage=calibration status=complete");
      const size_t restart_position =
          output.find("HSTREAM_CALIBRATION stage=playback-restart status=complete", calibration_position);
      if (!expect(
              calibration_position != std::string::npos && restart_position != std::string::npos &&
                  count_occurrences(output, "Pipeline running", calibration_position, restart_position) >= 2,
              "replacement calibration and ordinary peer pipelines must both reach PLAYING before restart completes")) {
        return false;
      }
      return stop_successfully(
          &nonstitch_peer, "playback with a restarted ordinary same-stage peer must remain controllable");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "short non-stitch peer fixture must remove the saved rink mask") ||
          !expect(
              short_nonstitch_peer.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/3000,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI-MULTIPLE",
                  /*same_stage_peer_config=*/short_nonstitch_peer_pipeline_config),
              "calibration pipeline with a short ordinary same-stage peer must start") ||
          !expect(
              short_nonstitch_peer.WaitFor(
                  "HSTREAM_CALIBRATION stage=rink-mask status=started", 0, kCalibrationTimeout),
              "short-peer calibration must enter delayed rink-mask work") ||
          !expect(
              short_nonstitch_peer.WaitFor("Received EOS. Exiting", 0, kCalibrationTimeout),
              "short ordinary peer must finish while stitching calibration is active") ||
          !expect(
              short_nonstitch_peer.WaitFor(
                  "HSTREAM_CALIBRATION stage=playback-restart status=complete", 0, kCalibrationTimeout),
              "a cleanly finished ordinary peer must not prevent playback restart")) {
        return false;
      }
      if (!expect(
              short_nonstitch_peer.output().find("HSTREAM_CALIBRATION stage=playback-restart status=failed") ==
                  std::string::npos,
              "ordinary peer EOS during calibration must not be classified as restart failure")) {
        return false;
      }
      return stop_successfully(
          &short_nonstitch_peer, "playback must remain controllable after a same-stage peer reaches EOS");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "restart timeout fixture must remove the saved rink mask") ||
          !expect(
              restart_timeout.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI-MULTIPLE",
                  /*same_stage_peer_config=*/{},
                  /*suppress_restart_playing=*/true,
                  /*restart_timeout_ms=*/500),
              "suppressed-PLAYING calibration pipeline must start") ||
          !expect(
              restart_timeout.WaitFor(
                  "HSTREAM_CALIBRATION stage=playback-restart status=failed", 0, kCalibrationTimeout),
              "a replacement that never reaches PLAYING must publish a bounded restart failure")) {
        return false;
      }
      int exit_code = 0;
      return expect(
                 restart_timeout.output().find("HSTREAM_CALIBRATION stage=playback-restart status=complete") ==
                     std::string::npos,
                 "a timed-out replacement must not publish playback-restart completion") &&
          expect(restart_timeout.WaitForExit(&exit_code, std::chrono::seconds(10)),
                 "a timed-out replacement must exit promptly") &&
          expect(exit_code != 0, "a timed-out replacement must return a failure status");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "fatal calibration error fixture must remove the saved rink mask") ||
          !expect(
              fatal_error_with_peer.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI-MULTIPLE",
                  /*same_stage_peer_config=*/nonstitch_peer_pipeline_config,
                  /*suppress_restart_playing=*/false,
                  /*restart_timeout_ms=*/0,
                  /*inject_calibration_error=*/true),
              "calibration error pipeline with an ordinary same-stage peer must start") ||
          !expect(
              fatal_error_with_peer.WaitFor(
                  "HSTREAM_CALIBRATION stage=calibration status=failed", 0, kCalibrationTimeout),
              "a fatal calibration error must publish structured failure for the whole stage")) {
        return false;
      }
      int exit_code = 0;
      return expect(
                 fatal_error_with_peer.WaitForExit(&exit_code, std::chrono::seconds(15)),
                 "a fatal calibration error must stop an ordinary same-stage peer promptly") &&
          expect(exit_code != 0, "a fatal calibration error with an ordinary peer must return failure") &&
          expect(fatal_error_with_peer.output().find("HSTREAM_CALIBRATION stage=playback-restart status=complete") ==
                     std::string::npos,
                 "a fatal calibration error must not publish playback restart completion");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "replacement EOS fixture must remove the saved rink mask") ||
          !expect(
              replacement_eos.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/{},
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/0,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/1,
                  /*completion_timeout_ms=*/0,
                  /*suppress_calibration_completion=*/false,
                  /*pipeline_recreate_seconds=*/0,
                  /*enabled_source_type=*/"URI-MULTIPLE",
                  /*same_stage_peer_config=*/{},
                  /*suppress_restart_playing=*/false,
                  /*restart_timeout_ms=*/0,
                  /*inject_calibration_error=*/false,
                  /*inject_replacement_eos=*/true),
              "replacement EOS calibration pipeline must start") ||
          !expect(
              replacement_eos.WaitFor("posting replacement EOS before restart finalization", 0, kCalibrationTimeout),
              "replacement EOS must be posted while restart finalization is pending") ||
          !expect(
              replacement_eos.WaitFor(
                  "HSTREAM_CALIBRATION stage=playback-restart status=complete", 0, kCalibrationTimeout),
              "replacement EOS must allow restart bookkeeping to finish")) {
        return false;
      }
      int exit_code = 0;
      return expect(
                 replacement_eos.WaitForExit(&exit_code, std::chrono::seconds(10)),
                 "replacement EOS must terminate finite playback promptly") &&
          expect(exit_code == 0, "replacement EOS must remain a normal successful end of playback") &&
          expect(replacement_eos.output().find("HSTREAM_CALIBRATION stage=playback-restart status=failed") ==
                     std::string::npos,
                 "replacement EOS must not be misclassified as restart failure");
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(remove_rink_masks(game), "multi-context zero fixture must remove the saved rink mask") ||
          !expect(
              multi_context_zero.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  "saved-config-time",
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:00",
                  /*time_limit_seconds=*/0,
                  /*stitch_rotate_degrees=*/{},
                  /*supply_runtime_invalidation=*/false,
                  /*rink_inference_delay_ms=*/2000,
                  /*supply_control_points_environment=*/false,
                  /*same_stage_instances=*/2),
              "two same-stage zero-time calibration contexts must start") ||
          !expect(
              multi_context_zero.WaitFor("HSTREAM_CALIBRATION stage=rink-mask status=started", 0, kCalibrationTimeout),
              "same-stage zero-time calibration must enter cancellable rink-mask work") ||
          !expect(
              multi_context_zero.WaitFor("playback restarted after stitch-frame calibration", 0, kCalibrationTimeout),
              "shared zero-time completion must recreate peers to quiesce redundant workers") ||
          !expect(
              restart_completed_after_running(&multi_context_zero, 0, 2),
              "same-stage zero-time replacements must reach PLAYING before restart completes")) {
        return false;
      }
      // Retire playback before inspecting its completed generation: a running
      // context may briefly hold the admission lock while publishing inventory.
      if (!stop_successfully(&multi_context_zero, "same-stage zero-time playback must remain controllable"))
        return false;
      const auto persisted = hm::stitching::load_game_config_file(game / "_hockeymon/config.yaml", true);
      if (!expect(persisted.ok(), persisted.status().ToString().c_str()))
        return false;
      if (persisted.ok() && persisted->has_value()) {
        zero_time_invalidation_id =
            (**persisted)["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>("");
      }
      if (!expect(
              persisted.ok() && persisted->has_value() && !(**persisted)["stitching"]["stitch_frame_time"] &&
                  !zero_time_invalidation_id.empty(),
              "an explicit zero CLI time must remove the nonzero dependency and own its new generation")) {
        return false;
      }
      return true;
    }();
  }

  if (ok) {
    ok = [&] {
      if (!expect(
              rotated.Start(
                  argv[1],
                  pipeline_config,
                  game_root,
                  plugin_directory,
                  zero_time_invalidation_id,
                  128,
                  false,
                  /*stitch_frame_time=*/"00:00:02",
                  /*time_limit_seconds=*/1,
                  /*stitch_rotate_degrees=*/"5"),
              "rotation-invalidated calibration pipeline must start") ||
          !expect(
              rotated.WaitFor("HSTREAM_CALIBRATION stage=calibration status=complete", 0, kCalibrationTimeout),
              "rotation-invalidated rink calibration must complete") ||
          !expect(
              rotated.WaitFor("playback restarted after stitch-frame calibration", 0, kCalibrationTimeout),
              "rotation invalidation must be reflected in the stitch-frame startup snapshot")) {
        return false;
      }
      if (!expect(
              restart_completed_after_running(&rotated, 0),
              "rotation-invalidated playback must reach PLAYING before restart completes")) {
        return false;
      }
      if (!stop_successfully(
              &rotated, "rotation-invalidated post-calibration playback must remain controllable after restart"))
        return false;
      const auto state =
          YAML::LoadFile((game / "_hockeymon/config.yaml").string())["hstream_ui"]["stitching_calibration"];
      const auto successor = state["invalidation_id"].as<std::string>();
      return expect(
          !successor.empty() && successor != zero_time_invalidation_id &&
              state["backend_generation"]["invalidation_id"].as<std::string>() == successor &&
              state["backend_generation"]["stitch_frame_time"].as<std::string>() == "00:00:02",
          "A guarded edit of a completed calibration must solve under a new owner with its requested reference");
    }();
  }

  if (ok) {
    ok = expect(
             write_game_config(game / "_hockeymon/config.yaml", 96, "cp-change", false),
             "CP-change config must be written") &&
        expect(
             clean_from_control_points(argv[1], pipeline_config, game_root, "cp-change"),
             "CP-change cleanup must invalidate only dependent artifacts") &&
        expect(
             fs::exists(game / "_hockeymon/left.png") && fs::exists(game / "_hockeymon/right.png"),
             "CP cleanup must preserve inputs") &&
        expect(!fs::exists(game / "_hockeymon/hm_project.pto"), "CP cleanup must remove Hugin artifacts");
  }

  PipelineProcess resumed;
  size_t mark = 0;
  if (ok) {
    ok = [&] {
      if (!expect(
              resumed.Start(argv[1], pipeline_config, game_root, plugin_directory, "cp-change", 96, true),
              "CP-change calibration pipeline must start") ||
          !expect(
              resumed.WaitFor("HSTREAM_CALIBRATION stage=features status=started", 0, kCalibrationTimeout),
              "CP-change calibration must resume at features") ||
          !expect(
              resumed.WaitFor("HSTREAM_CALIBRATION stage=matching status=complete", 0, kCalibrationTimeout),
              "CP-change calibration must match control points") ||
          !expect(
              resumed.WaitFor("HSTREAM_CALIBRATION stage=optimizer status=complete", 0, kCalibrationTimeout),
              "CP-change calibration must optimize the panorama") ||
          !expect(
              resumed.WaitFor("HSTREAM_CALIBRATION stage=canvas status=complete", 0, kCalibrationTimeout),
              "CP-change calibration must generate the canvas") ||
          !expect(
              resumed.WaitFor("HSTREAM_CALIBRATION stage=calibration status=complete", 0, kCalibrationTimeout),
              "CP-change calibration must complete") ||
          !expect(
              resumed.output().find("HSTREAM_CALIBRATION stage=input status=") == std::string::npos &&
                  resumed.output().find("HSTREAM_CALIBRATION stage=orientation status=") == std::string::npos,
              "CP-change resume must not rediscover inputs or orientation") ||
          !runtime_caps_succeeded(&resumed, "CP-change resume must negotiate runtime output caps")) {
        return false;
      }
      mark = resumed.Mark();
      if (!expect(resumed.WaitForProgressAtOrBeyond(1, mark), "CP-change resume must push stitched video")) {
        return false;
      }
      mark = resumed.Mark();
      if (!expect(resumed.Send("p"), "pause command must be delivered to stitched pipeline") ||
          !expect(resumed.WaitFor("Pipeline paused", mark), "stitched pipeline must pause")) {
        return false;
      }
      mark = resumed.Mark();
      if (!expect(resumed.Send("r"), "resume command must be delivered to stitched pipeline") ||
          !expect(resumed.WaitFor("Pipeline running", mark), "stitched pipeline must resume")) {
        return false;
      }
      mark = resumed.Mark();
      if (!expect(
              resumed.WaitForProgressAtOrBeyond(1, mark), "stitched pipeline must keep advancing after pause/resume")) {
        return false;
      }
      if (!expect(
              resumed.output().find("Lossless camera frame barrier failed") == std::string::npos,
              "pause/resume must not disturb exact frame pairing")) {
        return false;
      }
      return stop_successfully(&resumed, "resumed calibrated pipeline must accept Stop/SIGINT");
    }();
  }

  if (ok) {
    ok = expect(
             write_game_config(game / "_hockeymon/config.yaml", 80, "interrupted", false),
             "interruption config must be written") &&
        expect(
             clean_from_control_points(argv[1], pipeline_config, game_root, "interrupted"),
             "interruption cleanup must invalidate only dependent artifacts");
  }
  PipelineProcess interrupted;
  if (ok) {
    ok = expect(
             interrupted.Start(argv[1], pipeline_config, game_root, plugin_directory, "interrupted", 80, true),
             "interruptible calibration pipeline must start") &&
        expect(
             interrupted.WaitFor("HSTREAM_CALIBRATION stage=features status=started", 0, kCalibrationTimeout),
             "interruptible calibration must reach features") &&
        stop_successfully(&interrupted, "in-progress calibration must accept Stop/SIGINT") &&
        runtime_caps_succeeded(&interrupted, "interrupted calibration shutdown must not report a caps failure");
  }

  PipelineProcess recovered;
  if (ok) {
    ok = [&] {
      if (!expect(
              recovered.Start(argv[1], pipeline_config, game_root, plugin_directory, "interrupted", 80, true),
              "interrupted calibration must relaunch") ||
          !expect(
              recovered.WaitFor("HSTREAM_CALIBRATION stage=calibration status=complete", 0, kCalibrationTimeout),
              "interrupted calibration relaunch must complete") ||
          !runtime_caps_succeeded(&recovered, "interrupted calibration relaunch must negotiate runtime output caps")) {
        return false;
      }
      mark = recovered.Mark();
      return expect(
                 recovered.WaitForProgressAtOrBeyond(1, mark), "interrupted calibration relaunch must stitch video") &&
          stop_successfully(&recovered, "recovered calibrated pipeline must stop cleanly");
    }();
  }

  PipelineProcess interrupted_rink;
  if (ok) {
    ok = expect(
             write_rink_mask_invalidation(game / "_hockeymon/config.yaml", "interrupted-rink"),
             "rink interruption config must preserve stitch maps while invalidating the rink mask") &&
        expect(
             interrupted_rink.Start(
                 argv[1],
                 pipeline_config,
                 game_root,
                 plugin_directory,
                 "interrupted-rink",
                 80,
                 false,
                 /*stitch_frame_time=*/{},
                 /*time_limit_seconds=*/0,
                 /*stitch_rotate_degrees=*/{},
                 /*supply_runtime_invalidation=*/true,
                 /*rink_inference_delay_ms=*/30000),
             "interruptible rink-mask pipeline must start") &&
        expect(
             interrupted_rink.WaitFor("HSTREAM_CALIBRATION stage=rink-mask status=started", 0, kCalibrationTimeout),
             "interruptible calibration must reach rink-mask inference") &&
        stop_successfully(&interrupted_rink, "in-progress rink-mask inference must accept Stop/SIGINT");
  }

  // The other renderer, named as the desktop names it: on the command line, over a game that
  // names none and a baseline that names the in-process one. The option reaches the solve through
  // the configurator, the private configuration the bin builder writes for the stitcher, and the
  // property the stitcher keeps for the solve it runs. A link that dropped it would not fail: the
  // solve would render in process. So nona and enblend have to be seen running.
  PipelineProcess hugin_renderer;
  if (ok) {
    ok = [&] {
      hugin_renderer.AddArgument("--options=stitching.canvas_renderer=hugin");
      if (!expect(
              write_game_config(game / "_hockeymon/config.yaml", 80, "hugin-renderer", false),
              "renderer config must be written") ||
          !expect(
              clean_from_control_points(argv[1], pipeline_config, game_root, "hugin-renderer"),
              "renderer cleanup must invalidate the maps") ||
          !expect(
              hugin_renderer.Start(argv[1], pipeline_config, game_root, plugin_directory, "hugin-renderer", 80, true),
              "calibration with the Hugin renderer must start") ||
          !expect(
              hugin_renderer.WaitFor("HSTREAM_CALIBRATION stage=calibration status=complete", 0, kCalibrationTimeout),
              "calibration with the Hugin renderer must complete")) {
        return false;
      }
      const std::string& output = hugin_renderer.output();
      if (!expect(
              tool_ran(output, "nona") && tool_ran(output, "enblend") &&
                  output.find("step=render-native") == std::string::npos,
              "stitching.canvas_renderer=hugin on the command line must render with nona and enblend, not in "
              "process")) {
        return false;
      }
      mark = hugin_renderer.Mark();
      return expect(
                 hugin_renderer.WaitForProgressAtOrBeyond(1, mark),
                 "the maps nona and enblend rendered must stitch video") &&
          stop_successfully(&hugin_renderer, "the pipeline calibrated with the Hugin renderer must stop cleanly");
    }();
  }

  if (!ok) {
    periodic_recreation.DumpOutput("periodic recreation");
    initial.DumpOutput("initial calibration");
    ordinary_uri.DumpOutput("unsupported ordinary URI calibration");
    configure_only_invalid_seam.DumpOutput("configure-only invalid-seam validation");
    one_pass_invalid_seam.DumpOutput("one-pass invalid-seam validation");
    partial_eos.DumpOutput("partial-EOS calibration");
    missing_completion.DumpOutput("missing-completion calibration");
    zero_missing_completion.DumpOutput("zero-time missing-completion calibration");
    zero_eos_completion.DumpOutput("zero-time consumed-EOS completion calibration");
    saved_config.DumpOutput("standalone saved-time calibration");
    completed_missing.DumpOutput("completed config with missing artifact");
    multi_context_nonzero.DumpOutput("same-stage nonzero calibration");
    nonstitch_peer.DumpOutput("same-stage non-stitch peer calibration");
    short_nonstitch_peer.DumpOutput("short same-stage non-stitch peer calibration");
    fatal_error_with_peer.DumpOutput("fatal calibration error with peer");
    replacement_eos.DumpOutput("replacement EOS calibration");
    restart_timeout.DumpOutput("suppressed-PLAYING restart calibration");
    multi_context_zero.DumpOutput("same-stage zero calibration");
    rotated.DumpOutput("rotation-invalidated calibration");
    resumed.DumpOutput("CP-change resume");
    interrupted.DumpOutput("interrupted calibration");
    recovered.DumpOutput("recovered calibration");
    interrupted_rink.DumpOutput("interrupted rink-mask calibration");
    hugin_renderer.DumpOutput("calibration with the Hugin renderer");
    std::cerr << "fixture retained at " << root << '\n';
  } else {
    fs::remove_all(root);
  }
  return ok ? 0 : 1;
}
