// The start of a launch for AMD, in the one application (ApplicationStartup.h). At this unit the
// application answers what it is asked about itself and starts nothing: a launch that would start work
// ends here, before diagnostics, before GStreamer and before a game is claimed, with one line that says
// so. No runtime is selected and no driver is loaded for it.
// docs/gpu-backend-one-application-plan.md, unit 22.
#include "src/apps/hstream-cli/ApplicationStartup.h"

#include <cstring>
#include <exception>
#include <string>

#include "hstream/src/libs/common/utils.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace {
// A word that asks the application about itself: its option table or its version.
bool IsAQuestion(const char* word) {
  for (const char* question : {"--help", "-h", "-?", "--help-all", "--help-gst", "--version", "-v", "--version-all"}) {
    if (std::strcmp(word, question) == 0)
      return true;
  }
  return false;
}

// Whether the command line asks a question the application answers without starting anything. It does when
// it is one of the three forms main answers through a seam's function, matched as main matches them, which
// that function then refuses for itself; or when every word of it is a question. One question word among
// others makes no question: an option takes the next word as its value whatever that word begins with, so
// `--label -v` names a run `-v`, and once the version is answered nothing asks a seam before the game is
// claimed. No option is named here, so an option that the application's table gains cannot open that again.
bool AsksAQuestion(int argc, char* argv[]) {
  if (argc == 2 && std::strcmp(argv[1], "--tensorrt-runtime-info") == 0)
    return true;
  if (argc == 3 &&
      (std::strcmp(argv[1], "--resolve-engine-path") == 0 || std::strcmp(argv[1], "--int8-sample-verify") == 0))
    return true;
  if (argc < 2)
    return false;
  for (int index = 1; index < argc; ++index) {
    if (!IsAQuestion(argv[index]))
      return false;
  }
  return true;
}

// `--time-limit` as the AMD command line gives it: seconds, or hours, minutes and seconds.
uint64_t time_limit_ns = 0;

gboolean TakeTimeLimit(const gchar*, const gchar* value, gpointer, GError** error) {
  try {
    const uint64_t time = hm::hhmmss_to_nanoseconds(value);
    if (time == 0 || time > static_cast<uint64_t>(INT64_MAX)) {
      g_set_error_literal(
          error,
          G_OPTION_ERROR,
          G_OPTION_ERROR_BAD_VALUE,
          time == 0 ? "Time limit must be positive" : "Time exceeds the signed video clock");
      return FALSE;
    }
    time_limit_ns = hm::hhmmss_to_nearest_nanoseconds(value);
    return TRUE;
  } catch (const std::exception& problem) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid --time-limit: %s", problem.what());
    return FALSE;
  }
}
} // namespace

const char* hm::application::BackendName() {
  return "amd";
}

std::optional<int> hm::application::StartUp(int argc, char* argv[]) {
  if (AsksAQuestion(argc, argv))
    return std::nullopt;
  std::string asked;
  for (int index = 1; index < argc; ++index)
    asked += std::string(asked.empty() ? "" : " ") + argv[index];
  const std::string what = "starting a launch" + (asked.empty() ? std::string() : ": " + asked);
  amd::SayUnsupported("hm::application::StartUp", what.c_str());
  return amd::kRefusedLaunch;
}

GOptionEntry hm::application::TimeLimitOption() {
  time_limit_ns = 0;
  return {
      "time-limit",
      't',
      0,
      G_OPTION_ARG_CALLBACK,
      reinterpret_cast<gpointer>(+TakeTimeLimit),
      "Completed video duration",
      "SECONDS|HH:MM:SS"};
}

uint64_t hm::application::TimeLimitNanoseconds() {
  return time_limit_ns;
}

bool hm::application::TakeCommandByte(char*) {
  amd::SayUnsupported("hm::application::TakeCommandByte", "commands from the launch's input");
  return false;
}
