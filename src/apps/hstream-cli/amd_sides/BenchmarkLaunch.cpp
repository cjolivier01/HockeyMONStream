// What the start-up does for a benchmark (BenchmarkLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 31c.
#include "src/apps/hstream-cli/amd_sides/BenchmarkLaunch.h"

#include <glib.h>
#include <gst/gst.h>

#include <cstdio>
#include <exception>
#include <iostream>
#include <set>

#include "hstream/src/apps/hstream-cli/benchmark/DecodeBenchmark.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/ProcessDiagnostics.h"
#include "hstream/src/libs/common/RuntimeConsole.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"

namespace hm::application::amd {

int FinishDecodeBenchmark(int argc, char* argv[], const std::filesystem::path& selected_va_plugin) {
  hm::diagnostics::Initialize("hstream-cli", argv[0]);
  g_set_print_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stdout", message ? message : "");
    hm::WriteRuntimeConsole(message);
  });
  g_set_printerr_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stderr", message ? message : "");
    if (message) {
      std::fputs(message, stderr);
      std::fflush(stderr);
    }
  });
  g_log_set_default_handler(
      +[](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer data) {
        const char* category = (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL))
            ? "glib-error"
            : ((level & G_LOG_LEVEL_WARNING) ? "glib-warning" : (domain ? domain : "glib"));
        hm::diagnostics::Log(category, message ? message : "");
        if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_FLAG_FATAL))
          hm::diagnostics::Breadcrumb(category, message ? message : "");
        g_log_default_handler(domain, level, message, data);
      },
      nullptr);
  if (!hm::diagnostics::Directory().empty())
    g_printerr("HStream diagnostics: %s\n", hm::diagnostics::Directory().c_str());
  SayStartUpRecord();
  gst_init(nullptr, nullptr);
  const auto va = hm::gpu::RequireAmdGstPlugin("va", selected_va_plugin);
  if (!va.ok())
    std::cerr << va << '\n';
  const int code = va.ok() ? hm::benchmark::Decode(argc, argv) : 1;
  hm::diagnostics::Finish(code);
  return code;
}

std::optional<hm::program::AmdPipelineOptions> ReadAsItsPlayback(const hm::program::AmdPipelineOptions& launch) {
  if (!launch.benchmark_detection)
    return launch;
  if (launch.sinks != std::set<std::string>{"FAKE"} || !launch.limit)
    return std::nullopt;
  hm::program::AmdPipelineOptions stitched = launch;
  stitched.benchmark_detection = false;
  stitched.calibration_only = true;
  return stitched;
}

std::optional<std::string> DetectionBenchmarkNotRun(const ProgramLaunch& launch) {
  const auto refused = [](const std::string& words) { return "a benchmark the AMD launcher refuses: " + words; };
  try {
    // The launcher's benchmark measures its own stitch stage, which does not rotate, and refuses settings
    // that would: a launch it refuses is not opened as another graph's benchmark.
    const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration);
    if (!rotation.ok())
      return refused(std::string(rotation.status().message()));
    if (*rotation != 0)
      return refused(kBenchmarkIsUnrotated);
    const auto stitching = get_node(launch.configuration.values, "stitching.enabled");
    if (!stitching || !stitching->as<bool>())
      return refused(kBenchmarkIsStitched);
    // A replay of a recording takes the detector's place: there is then nothing to measure.
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return refused(std::string(replay.status().message()));
    if (replay->mode != hm::recording::ReplayMode::kOff)
      return refused(kBenchmarkNeedsADetector);
  } catch (const std::exception& error) {
    // What the launcher's loader makes of a document it cannot read a key of.
    return refused(std::string("Program startup configuration: ") + error.what());
  }
  return std::nullopt;
}

} // namespace hm::application::amd
