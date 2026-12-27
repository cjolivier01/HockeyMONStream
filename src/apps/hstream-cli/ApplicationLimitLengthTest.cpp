// The time limit as a length in the application's own file, with a side of the seam whose limit is not whole
// seconds.
//
// ApplicationStartup.h has the limit travel as a length: the backend's option entry reads it, and
// TimeLimitNanoseconds() gives what was read. NVIDIA's entry reads whole seconds, so one statement of
// PipelineApp.cpp can be reached by no NVIDIA launch: a player scan takes its search duration in whole seconds
// from 1 to 300, and a length with a remainder is outside that range, not the second below it. This test is
// the other backend there. Its five functions below are the side the application is linked with here, and
// its --time-limit reads seconds with a fraction.
//
// The application's library holds NVIDIA's side too, in an object nothing else of the library needs. The
// definitions here are the program's own and come first, as the select() of pipeline_seek_admission_test
// does. If they were not the ones linked, GLib would refuse `-t 1.5` and no case below would hold.
//
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "src/apps/hstream-cli/ApplicationStartup.h"

#include <glib.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

uint64_t limit_ns = 0;
int limits_asked = 0;

// SECONDS, or SECONDS.FRACTION with at most nine digits of fraction, read without floating point.
gboolean read_limit(const gchar*, const gchar* value, gpointer, GError** error) {
  const std::string text = value ? value : "";
  const auto point = text.find('.');
  const std::string whole = text.substr(0, point);
  std::string fraction = point == std::string::npos ? "" : text.substr(point + 1);
  const auto digits = [](const std::string& part) { return part.find_first_not_of("0123456789") == std::string::npos; };
  if (whole.empty() || whole.size() > 9 || fraction.size() > 9 || !digits(whole) || !digits(fraction)) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "The test's --time-limit takes SECONDS[.FRACTION]");
    return FALSE;
  }
  fraction.resize(9, '0');
  limit_ns = std::stoull(whole) * 1000000000 + std::stoull(fraction);
  return TRUE;
}

int failures = 0;

void expect_equal(const std::string& actual, const std::string& wanted, const std::string& message) {
  if (actual == wanted)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << "\n  got    " << actual << "\n  wanted " << wanted << '\n';
}

const char* const kScanRefused = "Invalid player scan arguments: use a completed baseline, 2..16 frames and -t=1..300";
const char* const kSamplingRefused =
    "INT8 sampling requires completed stitching and the full recording without preview or time limits";
// What the application's next test says of a command line that has an offline mode and a browser preview:
// the mode's own test let the launch through.
const char* const kAccepted = "Selectable WebRTC preview cannot share Qt targets or offline sampling";

// The status the application's command line comes to with `mode` and the limit `seconds` (none when empty).
std::string launch(const std::string& mode, const std::string& seconds) {
  std::vector<std::string> arguments = {"test", mode, "--web-preview-run-id=01234567-89ab-cdef-0123-456789abcdef"};
  if (!seconds.empty()) {
    arguments.push_back("-t");
    arguments.push_back(seconds);
  }
  std::vector<char*> argv;
  for (std::string& argument : arguments)
    argv.push_back(argument.data());
  argv.push_back(nullptr);
  PipelineApplication application;
  const absl::Status status = application.run(static_cast<int>(arguments.size()), argv.data());
  return std::string(status.message());
}

} // namespace

const char* hm::application::BackendName() {
  return "test";
}

std::optional<int> hm::application::StartUp(int, char*[]) {
  return std::nullopt;
}

GOptionEntry hm::application::TimeLimitOption() {
  limit_ns = 0;
  return {
      "time-limit",
      't',
      0,
      G_OPTION_ARG_CALLBACK,
      reinterpret_cast<gpointer>(&read_limit),
      "Stop after this much video",
      "SECONDS[.FRACTION]"};
}

uint64_t hm::application::TimeLimitNanoseconds() {
  ++limits_asked;
  return limit_ns;
}

bool hm::application::TakeCommandByte(char*) {
  return false;
}

int main() {
  // The command line is read with GStreamer's options beside the application's. No plugin is needed for that.
  const std::filesystem::path scratch = std::getenv("TEST_TMPDIR") ? std::getenv("TEST_TMPDIR") : "/tmp";
  g_setenv("GST_REGISTRY", (scratch / "application-limit-length-registry.bin").c_str(), TRUE);
  g_setenv("GST_PLUGIN_SYSTEM_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH", "", TRUE);

  const std::string scan = "--stitching-player-scan-output=" + (scratch / "scan.yaml").string();
  // Whole seconds, at the bounds: what an NVIDIA launch can ask for.
  expect_equal(launch(scan, ""), kScanRefused, "A scan without a limit");
  expect_equal(launch(scan, "0"), kScanRefused, "A scan of no seconds");
  expect_equal(launch(scan, "1"), kAccepted, "A scan of one second");
  expect_equal(launch(scan, "300"), kAccepted, "A scan of 300 seconds");
  expect_equal(launch(scan, "301"), kScanRefused, "A scan of 301 seconds");
  if (limits_asked != 5 || limit_ns != 301000000000) {
    ++failures;
    std::cerr << "FAILED: The application reads its limit from this test's side of the seam: asked " << limits_asked
              << " times, last length " << limit_ns << '\n';
  }
  // A length that is not whole seconds is not the second below it. Each of these is in range once cut.
  expect_equal(launch(scan, "1.000000001"), kScanRefused, "A scan of a nanosecond more than one second");
  expect_equal(launch(scan, "1.5"), kScanRefused, "A scan of one second and a half");
  expect_equal(launch(scan, "299.999999999"), kScanRefused, "A scan of a nanosecond less than 300 seconds");
  expect_equal(launch(scan, "300.000000001"), kScanRefused, "A scan of a nanosecond more than 300 seconds");
  expect_equal(launch(scan, "300.5"), kScanRefused, "A scan of 300 seconds and a half");
  // ... and these are out of range either way.
  expect_equal(launch(scan, "0.999999999"), kScanRefused, "A scan of a nanosecond less than one second");
  expect_equal(launch(scan, "0.5"), kScanRefused, "A scan of half a second");

  // Zero is no limit and any other length is one, a fraction of a second too.
  const std::string sampling = "--int8-sample-output=" + (scratch / "samples").string();
  expect_equal(launch(sampling, ""), kAccepted, "Sampling without a limit");
  expect_equal(launch(sampling, "0"), kAccepted, "Sampling with a limit of no length");
  expect_equal(launch(sampling, "0.000000001"), kSamplingRefused, "Sampling with a limit of a nanosecond");
  expect_equal(launch(sampling, "0.5"), kSamplingRefused, "Sampling with a limit of half a second");
  expect_equal(launch(sampling, "5"), kSamplingRefused, "Sampling with a limit of five seconds");

  std::cout << (failures ? "FAILED" : "PASSED") << '\n';
  return failures ? 1 : 0;
}
