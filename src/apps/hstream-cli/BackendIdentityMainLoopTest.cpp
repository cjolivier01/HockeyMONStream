// createMainLoop's question to the backend about its device, with a backend whose answer the test chooses.
//
// Built for anything but aarch64, createMainLoop asks BackendIdentity.h once for each pipeline whether the
// device is integrated, and pauses the pipeline for the models to initialise unless the device is integrated
// or HM_TEST_CONCURRENT_STITCHING_CALIBRATION is set. Built for aarch64 it does not ask and pauses every
// pipeline. No launch chooses what its device answers, so this test is the backend here: its six functions
// below are the side of the seam the application is linked with, and DeviceIsIntegrated answers what each
// case sets. The pipelines are stand-ins with no element in them. The state createMainLoop leaves one in says
// whether it was paused.
//
// The application's library holds NVIDIA's side too, in an object nothing else of the library needs. The
// definitions here are the program's own and come first, as in application_limit_length_test. If they were not
// the ones linked, CUDA would be asked and the count of questions below would stay at none.
//
// It needs no GPU and opens none: CUDA is told to use no device, and GStreamer is given no plugin to scan.
//
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "src/apps/hstream-cli/BackendIdentity.h"

#include <glib.h>
#include <gst/gst.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

bool device_is_integrated = false;
int questions = 0;
int other_questions = 0;
int failures = 0;

void expect(bool condition, const std::string& message) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << '\n';
}

struct Case {
  const char* name;
  bool integrated;
  bool concurrent;
  int pipelines;
};

// One call of createMainLoop for `test.pipelines` stand-in pipelines, with the device answering
// `test.integrated` and the variable set when `test.concurrent`.
void check(const fs::path& games, const Case& test) {
  const std::string name = test.name;
  if (test.concurrent)
    g_setenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION", "1", TRUE);
  else
    g_unsetenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION");
  device_is_integrated = test.integrated;
  questions = 0;

  std::vector<std::shared_ptr<HmApp>> contexts;
  std::vector<GstElement*> pipelines;
  for (int index = 0; index < test.pipelines; ++index) {
    const std::string game = name + "-" + std::to_string(index);
    fs::create_directories(games / game / "_hockeymon");
    auto context = std::make_shared<HmApp>(game, "", 0);
    const absl::Status loaded = context->load_config();
    if (!loaded.ok()) {
      expect(false, name + ": the game's configuration loads: " + loaded.ToString());
      return;
    }
    pipelines.push_back(gst_pipeline_new(game.c_str()));
    context->pipeline.pipeline = pipelines.back();
    contexts.push_back(std::move(context));
  }
  {
    PipelineApplication application;
    std::map<int, guintptr> windows;
    // The stage's cleanup runs when this goes out of scope, before the application does.
    CleanupStack cleanup;
    const absl::Status status = application.createMainLoop(contexts, windows, cleanup);
    expect(status.ok(), name + ": createMainLoop succeeds: " + status.ToString());
#if defined(__aarch64__)
    const bool paused = true;
    const int asked = 0;
#else
    const bool paused = !test.integrated && !test.concurrent;
    const int asked = test.pipelines;
#endif
    // Once for each pipeline where the device is asked at all, whether or not the variable is set.
    expect(
        questions == asked,
        name + ": the device is asked " + std::to_string(asked) + " times, and was asked " + std::to_string(questions) +
            " times");
    for (int index = 0; index < test.pipelines; ++index) {
      GstState state = GST_STATE_VOID_PENDING;
      gst_element_get_state(pipelines[index], &state, nullptr, 0);
      const GstState wanted = paused ? GST_STATE_PAUSED : GST_STATE_NULL;
      expect(
          state == wanted,
          name + ": pipeline " + std::to_string(index) + " is left " + gst_element_state_get_name(wanted) +
              ", and is " + gst_element_state_get_name(state));
    }
  }
  for (size_t index = 0; index < pipelines.size(); ++index) {
    contexts[index]->pipeline.pipeline = nullptr;
    gst_element_set_state(pipelines[index], GST_STATE_NULL);
    gst_object_unref(pipelines[index]);
  }
}

} // namespace

// Nothing here asks for the version, the runtime, a device's name or an engine's path: a call is counted and
// fails the test.
void hm::application::PrintVersion(bool) {
  ++other_questions;
}

const char* hm::application::OptionsSummary() {
  return "a test's own identity";
}

int hm::application::PrintInferenceRuntime() {
  ++other_questions;
  return 1;
}

absl::StatusOr<std::string> hm::application::DeviceName(unsigned) {
  ++other_questions;
  return std::string();
}

std::string hm::application::EnginePath(std::string path, const std::string&) {
  ++other_questions;
  return path;
}

bool hm::application::DeviceIsIntegrated() {
  ++questions;
  return device_is_integrated;
}

int main(int argc, char* argv[]) {
  // The game's root, the account's settings and CUDA's cache are the test's own, and no device is opened.
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("identity-main-loop-" + std::to_string(getpid()));
  const fs::path games = root / "games", home = root / "home";
  fs::create_directories(games);
  fs::create_directories(home);
  g_setenv("HOME", home.c_str(), TRUE);
  g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE);
  g_setenv("XDG_STATE_HOME", (home / "state").c_str(), TRUE);
  g_setenv("XDG_CACHE_HOME", (home / "cache").c_str(), TRUE);
  g_setenv("CUDA_CACHE_PATH", (root / "cuda-cache").c_str(), TRUE);
  g_setenv("CUDA_VISIBLE_DEVICES", "", TRUE);
  g_setenv("HM_GAME_DIR", games.c_str(), TRUE);
  g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE);
  // A pipeline with no element needs no plugin.
  g_setenv("GST_REGISTRY", (root / "registry.bin").c_str(), TRUE);
  g_setenv("GST_PLUGIN_SYSTEM_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH_1_0", "", TRUE);
  g_setenv("GST_PLUGIN_PATH", "", TRUE);
  gst_init(&argc, &argv);

  const Case cases[] = {
      {"discrete", /*integrated=*/false, /*concurrent=*/false, 1},
      {"integrated", /*integrated=*/true, /*concurrent=*/false, 1},
      {"discrete-concurrent", /*integrated=*/false, /*concurrent=*/true, 1},
      {"integrated-concurrent", /*integrated=*/true, /*concurrent=*/true, 1},
      {"discrete-two", /*integrated=*/false, /*concurrent=*/false, 2},
      {"integrated-two", /*integrated=*/true, /*concurrent=*/false, 2},
  };
  for (const Case& test : cases)
    check(games, test);
  expect(
      other_questions == 0,
      "createMainLoop asks the backend nothing but whether its device is integrated, and asked " +
          std::to_string(other_questions) + " other questions");

  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
#if defined(__aarch64__)
  std::cout << "createMainLoop pauses every pipeline for the models and does not ask the device: ok\n";
#else
  std::cout << "createMainLoop pauses a pipeline for the models exactly when the device is not integrated: ok\n";
#endif
  return 0;
}
