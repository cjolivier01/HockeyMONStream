// What the AMD sides of the one application answer for a stitched playback into a sink that discards
// (unit 24): the sources' functions asked of a bin that was never made and of one made from two recorded
// cameras, what the sources' builder refuses and says, the start and the offsets, the number of pairs, the
// phases, and the sinks' and the audio's functions asked of an instance's bin. Synthetic chapters; no
// device is opened: a source is made and asked, and never started. What it plays is the hardware tests'
// (amd_stitched_source_graph_test) and the launch's.
// docs/gpu-backend-one-application-plan.md, unit 24.
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/media/CutFrameOffset.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "hstream/src/libs/program/VideoConverter.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/ApplicationStartup.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
namespace fs = std::filesystem;
using hm::program::VaStereoSourceElement;

int failures = 0;
int checked = 0;
// A descriptor of the test's own for what fails: cases read both standard streams.
const int report = dup(STDOUT_FILENO);

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    const std::string line = "FAILED: " + what + "\n";
    (void)!write(report, line.data(), line.size());
  }
}

// What `call` writes to a descriptor while it runs.
std::string Written(int descriptor, const std::function<void()>& call) {
  std::fflush(stdout);
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(descriptor);
  dup2(fileno(file), descriptor);
  call();
  std::fflush(stdout);
  std::fflush(stderr);
  dup2(saved, descriptor);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// What `call` writes to the standard error, with nothing on the standard output.
std::string Says(const std::string& name, const std::function<void()>& call) {
  std::string errors;
  const std::string printed = Written(STDOUT_FILENO, [&] { errors = Written(STDERR_FILENO, call); });
  Expect(printed.empty(), name + ": nothing on the standard output: " + printed);
  return errors;
}

void Silent(const std::string& name, const std::function<void()>& call) {
  const std::string errors = Says(name, call);
  Expect(errors.empty(), name + ": nothing is said: " + errors);
}

// The making of a source: nothing on the standard error, and on the standard output the one line the
// stream mux prints of itself when it is made, on either backend.
void SilentButForTheMux(const std::string& name, const std::function<void()>& call) {
  std::string errors;
  const std::string printed = Written(STDOUT_FILENO, [&] { errors = Written(STDERR_FILENO, call); });
  Expect(errors.empty(), name + ": nothing is said: " + errors);
  Expect(
      printed.rfind("max_fps_dur ", 0) == 0 && printed.find('\n') == printed.size() - 1,
      name + ": the mux's own line and no other on the standard output: " + printed);
}

std::string Refusal(const char* function, const char* what) {
  return std::string("The AMD application does not yet support ") + what + " (" + function + ")\n";
}

// What an application gives its preview object, with stages of this test's.
struct Application {
  std::map<std::string, guint64> windows;
  std::vector<guint64> source_windows;
  gint64 render_window = 0;
  hm::preview::RouteOwner routes;
  std::map<std::string, hm::application::PreviewChannel> channels;
  hm::pipeline_internal::PreviewOverlayRuntimeState overlays;
  gchar** game = nullptr;
  bool rink_requested = false, rink_active = false;
  volatile sig_atomic_t interrupted = 0, scan_interrupted = 0;
  std::optional<guint> layers;
  std::map<long, std::map<int, guintptr>> stage_windows;
  std::map<long, std::vector<std::shared_ptr<HmApp>>> stage_contexts;
  long stage = 0;
  gboolean quit = FALSE;
  GMainLoop* loop = nullptr;
  std::unique_ptr<hm::pipeline::PlayerFrameScan> scan;
  std::atomic<bool> recreation{false}, seek_blocks{false};
  std::mutex access;

  std::unique_ptr<hm::application::Preview> MakePreview() {
    return hm::application::MakePreview({windows, source_windows,   render_window,  routes,      channels,    overlays,
                                         game,    rink_requested,   rink_active,    interrupted, layers,      {},
                                         {},      stage_windows,    stage_contexts, stage,       quit,        loop,
                                         scan,    scan_interrupted, recreation,     access,      seek_blocks, nullptr,
                                         nullptr, nullptr,          nullptr});
  }
};

// The two cameras' chapters: the left one plays 25 frames a second in two chapters, the right one 50.
struct Chapters {
  fs::path left_first, left_second, right;
};

// A context whose configurator has loaded the baseline and a game, and whose configuration is a stitched
// playback of the two cameras as the application's parser leaves it: two enabled playlists at the pair's
// rate and the stitcher on, at ten bits.
std::shared_ptr<HmApp> Context(const fs::path& games, const std::string& name, const Chapters& chapters) {
  fs::create_directories(games / name / "_hockeymon");
  auto context = std::make_shared<HmApp>(name, "", 0);
  if (const absl::Status loaded = context->load_config(); !loaded.ok()) {
    std::cerr << "FAILED: the test's game does not load: " << loaded << std::endl;
    std::exit(2);
  }
  NvDsConfig& config = context->config;
  config.num_source_sub_bins = 2;
  const std::string lists[2] = {
      "file://" + chapters.left_first.string() + ";file://" + chapters.left_second.string(),
      "file://" + chapters.right.string()};
  for (int camera = 0; camera < 2; ++camera) {
    NvDsSourceConfig& source = config.multi_source_config[camera];
    source.type = NV_DS_SOURCE_URI_MULTIPLE;
    source.enable = TRUE;
    source.source_id = camera;
    source.uri_list = g_strdup(lists[camera].c_str());
    // The pair's rate, which the configurator gives both cameras of a pair of two rates.
    source.camera_fps_n = 25;
    source.camera_fps_d = 1;
  }
  config.hmsticher_config.enable = TRUE;
  config.hmsticher_config.plugin_properties.push_back({"high-bit-depth", "1"});
  return context;
}

// The sources' functions asked of a bin no source was made for: no, none, nothing, and nothing said.
void TheSourcesOfABinNeverMade() {
  using namespace hm::sources;
  NvDsSrcParentBin bin{};
  Silent("a bin never made", [&] {
    Expect(!ExactPair(&bin) && !HasPlaylist(&bin) && !AllPlaylists(&bin) && !Live(&bin), "no pair, no playlist");
    Expect(Count(&bin) == 0 && !Element(&bin) && !Mux(&bin) && !MuxIsLossless(&bin), "no source, no element, no mux");
    Expect(!PairFrameRate(&bin) && RecordedCameras(&bin).empty(), "no rate and no camera");
    Expect(!InitialOffsetsConfigured(&bin) && !InitialSeekPending(&bin), "no start given, no seek pending");
    guint64 frames = 7;
    Expect(
        uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_UNBOUNDED && frames == 0 &&
            uri_playlist_frame_limit_state(&bin) == URI_PLAYLIST_FRAMES_UNBOUNDED,
        "no bound");
    Expect(!set_uri_playlist_frame_limit(&bin, 5) && bin.uri_playlist_frame_limit == 0, "no source to bound");
    Expect(arm_uri_playlist_initial_seeks(&bin, TRUE) && seek_uri_playlist_initial_positions(&bin), "nothing to arm");
    Expect(uri_playlist_initial_seek_fallback_ns(&bin) == 0, "no fallback position");
    cancel_uri_playlist_frame_barrier(&bin);
    stop_uri_playlist_sources_gracefully(&bin);
    suspend_uri_playlist_main_context_callbacks(&bin);
    Expect(defer_uri_playlist_main_context_callbacks(&bin), "nothing to defer");
    resume_uri_playlist_main_context_callbacks(&bin);
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "no phase ever began");
    set_uri_playlist_waits_paused(&bin, TRUE);
    release_uri_playlist_generation_state(&bin);
    ForgetMux(&bin);
    TearDown(&bin);
    Expect(!RecoverFromError(&bin, nullptr, nullptr, nullptr, TRUE), "an error is the run's");
    const NvDsSrcParentBin none{};
    Expect(std::memcmp(&bin, &none, sizeof bin) == 0, "the bin is as it was");
  });
  std::string error;
  Silent("a start for a bin never made, with a place for its words", [&] {
    Expect(!configure_uri_playlist_initial_offsets(&bin, 1, 2, 0, 3, &error), "no start is taken");
  });
  Expect(error == "The cameras were given a start before they were made", "its words are its error: " + error);
  const std::string said = Says("a start for a bin never made", [&] {
    Expect(!configure_uri_playlist_initial_offsets(&bin, 1, 2, 0, 3), "no start is taken");
  });
  Expect(said == "The cameras were given a start before they were made\n", "its words are said: " + said);
}

// The builder's refusals: one line on the standard error, FALSE, and the bin as it was.
void WhatTheBuilderRefuses(const fs::path& games, const Chapters& chapters) {
  Application application;
  const auto preview = application.MakePreview();
  const auto refused = [&](const std::string& what,
                           const std::function<void(HmApp&)>& change,
                           const std::string& line) {
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    change(*context);
    NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
    gboolean made = TRUE;
    const std::string said = Says(what, [&] {
      made = create_multi_source_bin(context->config.num_source_sub_bins, context->config.multi_source_config, &bin);
    });
    Expect(!made, what + ": no source is made");
    Expect(said == line, what + ": " + said);
    const NvDsSrcParentBin none{};
    Expect(std::memcmp(&bin, &none, sizeof bin) == 0, what + ": the bin is as it was");
    Expect(
        !context->config.multi_source_config[0].stitch_input_width &&
            !context->config.multi_source_config[1].stitch_input_width,
        what + ": the sources' configuration is as it was");
    application.stage_contexts[0].clear();
  };
  const auto unsupported = [](const char* what) { return Refusal("create_multi_source_bin", what); };
  refused("one source", [](HmApp& app) { app.config.num_source_sub_bins = 1; }, unsupported("a launch of 1 sources"));
  refused(
      "three sources", [](HmApp& app) { app.config.num_source_sub_bins = 3; }, unsupported("a launch of 3 sources"));
  const std::string playlist = unsupported("a source that is no playlist of recorded chapters");
  refused("a source that is off", [](HmApp& app) { app.config.multi_source_config[1].enable = FALSE; }, playlist);
  refused(
      "a source of another type",
      [](HmApp& app) { app.config.multi_source_config[0].type = NV_DS_SOURCE_URI; },
      playlist);
  refused(
      "a source without chapters",
      [](HmApp& app) {
        g_free(app.config.multi_source_config[1].uri_list);
        app.config.multi_source_config[1].uri_list = g_strdup("");
      },
      playlist);
  refused(
      "a source whose list names nothing",
      [](HmApp& app) {
        g_free(app.config.multi_source_config[1].uri_list);
        app.config.multi_source_config[1].uri_list = g_strdup(";;");
      },
      playlist);
  refused(
      "a looping source",
      [](HmApp& app) { app.config.multi_source_config[0].loop = TRUE; },
      unsupported("a recording that plays in a loop"));
  refused(
      "a looping list",
      [](HmApp& app) { app.config.multi_source_config[1].uri_list_loop = TRUE; },
      unsupported("a recording that plays in a loop"));
  refused(
      "a live source",
      [](HmApp& app) { app.config.multi_source_config[1].live_source = TRUE; },
      unsupported("a live source"));
  refused(
      "smart recording",
      [](HmApp& app) { app.config.multi_source_config[0].smart_record = 1; },
      unsupported("smart recording"));
  refused(
      "a dewarper",
      [](HmApp& app) { app.config.multi_source_config[0].dewarper_config.enable = TRUE; },
      unsupported("a dewarper"));
  refused(
      "a correction the converters have not",
      [](HmApp& app) { app.config.multi_source_config[1].camera_input_flip = 1; },
      unsupported("the camera correction 1 of a source"));
  refused(
      "no stitcher",
      [](HmApp& app) { app.config.hmsticher_config.enable = FALSE; },
      unsupported("sources without a stitcher behind them"));
  const std::string could_not = "The cameras' source could not be made: ";
  refused(
      "a pair rate that is not the cameras'",
      [](HmApp& app) { app.config.multi_source_config[0].camera_fps_n = 50; },
      could_not +
          "The sources are configured for 50/1 pairs a second, and the cameras deliver 25/1 "
          "(create_multi_source_bin)\n");
  refused(
      "a precision that is no switch",
      [](HmApp& app) { app.config.hmsticher_config.plugin_properties.push_back({"high_bit_depth", "perhaps"}); },
      could_not + "hmstitcher.properties.high-bit-depth is neither on nor off: perhaps (create_multi_source_bin)\n");
  {
    // A chapter that is not there: the reader of its header says which.
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    g_free(context->config.multi_source_config[1].uri_list);
    context->config.multi_source_config[1].uri_list = g_strdup("file:///no/such/chapter.mp4");
    gboolean made = TRUE;
    const std::string said = Says("a missing chapter", [&] {
      made = create_multi_source_bin(2, context->config.multi_source_config, &context->pipeline.multi_src_bin);
    });
    Expect(
        !made && said.rfind(could_not, 0) == 0 && said.find("/no/such/chapter.mp4") != std::string::npos &&
            said.size() > 26 && said.compare(said.size() - 27, 27, " (create_multi_source_bin)\n") == 0,
        "a missing chapter: " + said);
    application.stage_contexts[0].clear();
  }
  {
    // A bin that is no part of a pipeline of the stage, and a builder asked without its arguments.
    const auto context = Context(games, "refused", chapters);
    application.stage_contexts[0] = {context};
    NvDsSrcParentBin loose{};
    std::string said = Says("a bin of no context", [&] {
      Expect(!create_multi_source_bin(2, context->config.multi_source_config, &loose), "no source for a loose bin");
    });
    Expect(
        said ==
            could_not +
                "The sources' bin is no part of a pipeline of the stage the application is on "
                "(create_multi_source_bin)\n",
        "a bin of no context: " + said);
    said = Says("no configuration", [&] {
      Expect(
          !create_multi_source_bin(2, nullptr, &context->pipeline.multi_src_bin),
          "no source without its configuration");
    });
    Expect(
        said ==
            could_not +
                "The sources were asked for without their configuration or their bin "
                "(create_multi_source_bin)\n",
        "no configuration: " + said);
    application.stage_contexts[0].clear();
  }
}

// A source made from the two cameras and asked, as the application asks it between the making of its
// pipeline and its start.
void TheSourcesMade(const fs::path& games, const Chapters& chapters) {
  using namespace hm::sources;
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "made", chapters);
  application.stage_contexts[0] = {context};
  NvDsSourceConfig* configs = context->config.multi_source_config;
  NvDsSrcParentBin& bin = context->pipeline.multi_src_bin;
  // As the pipeline's making asks: the old state released, the mux forgotten, the sources made.
  SilentButForTheMux("making the sources", [&] {
    release_uri_playlist_generation_state(&bin);
    ForgetMux(&bin);
    Expect(create_multi_source_bin(2, configs, &bin), "the two cameras' source is made");
  });
  GstElement* element = Element(&bin);
  Expect(element && VaStereoSourceElement::Is(element), "the sources' element is the stereo source");
  if (!element)
    return;
  Silent("the sources' answers", [&] {
    Expect(ExactPair(&bin) && HasPlaylist(&bin) && AllPlaylists(&bin) && !Live(&bin), "an exact pair of playlists");
    Expect(Count(&bin) == 2, "two sources");
    Expect(Mux(&bin) && is_hstream_lossless_nvstreammux(Mux(&bin)) && MuxIsLossless(&bin), "the mux that keeps frames");
    const auto rate = PairFrameRate(&bin);
    Expect(rate && rate->numerator == 25 && rate->denominator == 1, "the pair's rate is the configuration's");
    const auto cameras = RecordedCameras(&bin);
    Expect(
        cameras.size() == 2 && cameras[0].element == element && cameras[1].element == element && cameras[0].playlist &&
            cameras[1].playlist,
        "two recorded cameras, both playlists");
    Expect(!InitialOffsetsConfigured(&bin) && !InitialSeekPending(&bin), "no start given yet, and no seek to wait for");
  });
  // Every camera is said to be converted on its own pad: the size it is displayed at.
  Expect(
      configs[0].stitch_input_width == 384 && configs[0].stitch_input_height == 192 &&
          configs[1].stitch_input_width == 256 && configs[1].stitch_input_height == 128,
      "each camera's stitch input is its own size");
  // The run's record begins with the source, and the source is told what comes out of the graph.
  Expect(
      hm::application::amd::run::PicturesOut() == 0 && !hm::application::amd::run::Positioned(),
      "the run begins with no picture out and no position");

  // The start: nanoseconds as the configurator cut them, at each camera's own rate (25 and 50 a second).
  std::string error = "untouched";
  std::string said = Says("a start whose offsets were saved with six decimals", [&] {
    const auto left = hm::media::CutFrameOffset(1.062687, 25, 1), right = hm::media::CutFrameOffset(0.25, 50, 1);
    Expect(
        left && right && configure_uri_playlist_initial_offsets(&bin, *left, *right, 1, 7 * GST_SECOND, &error),
        "the start is taken");
  });
  Expect(said.empty() && error == "untouched", "nothing is said of offsets as the application saves them: " + said);
  Expect(InitialOffsetsConfigured(&bin), "the start is given");
  // The frames the offsets were cut from, the start and the sound's camera are in the run's record, for a
  // sink's side.
  const auto begun = hm::application::amd::run::Positioned();
  Expect(
      begun && begun->start == 7 * GST_SECOND && begun->frame_offsets[0] == 1.062687 &&
          begun->frame_offsets[1] == 0.25 && begun->audio_source == 1,
      "where the cameras begin is in the run's record, in frames as they were saved");
  Expect(!hm::application::amd::run::First(), "a source that has not started has looked at no pair");
  said = Says("a start with an offset of more decimals", [&] {
    // A third of a frame is no multiple of a millionth: the least number of frames in its nanosecond.
    const auto left = hm::media::CutFrameOffset(1.0 / 3, 25, 1);
    Expect(left && configure_uri_playlist_initial_offsets(&bin, *left, 0, 0, 0), "the start is taken");
  });
  Expect(
      said ==
          "AMD cameras: an offset of this game is no multiple of a millionth of a frame (13333333 ns and 0 ns); "
          "the cameras begin at the least number of frames in its nanosecond.\n",
      "an offset of more decimals is said: " + said);
  Silent("the same again", [&] {
    const auto left = hm::media::CutFrameOffset(2.0 / 3, 25, 1);
    Expect(left && configure_uri_playlist_initial_offsets(&bin, *left, 0, 0, 0), "the start is taken");
  });

  // A number of pairs.
  guint64 frames = 0;
  Silent("the bound", [&] {
    Expect(uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_UNBOUNDED && frames == 0, "no bound");
    Expect(set_uri_playlist_frame_limit(&bin, 16) && bin.uri_playlist_frame_limit == 16, "sixteen pairs");
    Expect(
        uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_PENDING && frames == 16 &&
            uri_playlist_frame_limit_state(&bin) == URI_PLAYLIST_FRAMES_PENDING,
        "sixteen pairs pending");
  });
  said = Says("a bound of no pair", [&] { Expect(!set_uri_playlist_frame_limit(&bin, 0), "no pair is no bound"); });
  Expect(
      said == "The cameras' pairs could not be bounded: A bounded stereo source delivers at least one pair\n",
      "a bound of no pair: " + said);
  Expect(bin.uri_playlist_frame_limit == 16, "a refused bound leaves the bound");

  // The phases a stage reports, nested, and the time since the last one ended.
  Silent("the phases", [&] {
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "no phase began");
    update_uri_playlist_calibration_phase(&bin, TRUE);
    update_uri_playlist_calibration_phase(&bin, TRUE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "a phase is active");
    update_uri_playlist_calibration_phase(&bin, FALSE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) == 0, "the outer phase is still active");
    update_uri_playlist_calibration_phase(&bin, FALSE);
    g_usleep(20000);
    const gint64 idle = uri_playlist_calibration_idle_time_us(&bin);
    Expect(idle >= 20000 && idle < 5 * G_USEC_PER_SEC, "the time since the last phase ended: " + std::to_string(idle));
    // An end with no beginning changes nothing.
    update_uri_playlist_calibration_phase(&bin, FALSE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) >= idle, "an end without a beginning");
    update_uri_playlist_operator_selection_phase(&bin, TRUE);
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    update_uri_playlist_operator_selection_phase(&bin, FALSE);
    Expect(uri_playlist_calibration_idle_time_us(&bin) >= idle, "a selection is no calibration");
    set_uri_playlist_waits_paused(&bin, TRUE);
    set_uri_playlist_waits_paused(&bin, FALSE);
  });

  // A source that never started is cancelled and stopped at once, and what the pipeline's teardown asks
  // changes nothing of it.
  Silent("stopping what never started", [&] {
    const gint64 began = g_get_monotonic_time();
    stop_uri_playlist_sources_gracefully(&bin);
    cancel_uri_playlist_frame_barrier(&bin);
    cancel_uri_playlist_frame_barrier(&bin);
    suspend_uri_playlist_main_context_callbacks(&bin);
    Expect(defer_uri_playlist_main_context_callbacks(&bin), "nothing to defer");
    resume_uri_playlist_main_context_callbacks(&bin);
    Expect(g_get_monotonic_time() - began < G_USEC_PER_SEC, "nothing is waited for");
    Expect(arm_uri_playlist_initial_seeks(&bin, FALSE) && seek_uri_playlist_initial_positions(&bin), "nothing to arm");
    Expect(uri_playlist_initial_seek_fallback_ns(&bin) == 0, "no fallback position");
    Expect(!RecoverFromError(&bin, nullptr, nullptr, nullptr, TRUE), "an error is the run's");
    TearDown(&bin);
    Expect(Element(&bin) == element && Count(&bin) == 2, "a teardown leaves the bin's members to the application");
  });

  // The element is the side's own until the state is released, whatever the pipeline does with it.
  gpointer alive = element;
  g_object_add_weak_pointer(G_OBJECT(element), &alive);
  GstElement* pipeline = gst_pipeline_new(nullptr);
  Expect(gst_bin_add(GST_BIN(pipeline), element), "the pipeline takes the element");
  gst_object_unref(pipeline);
  Expect(alive == element, "the element outlives the pipeline that held it");
  Silent("asking after the pipeline is gone", [&] {
    cancel_uri_playlist_frame_barrier(&bin);
    stop_uri_playlist_sources_gracefully(&bin);
    Expect(uri_playlist_frame_limit_state(&bin, &frames) == URI_PLAYLIST_FRAMES_PENDING && frames == 16, "still asked");
    release_uri_playlist_generation_state(&bin);
  });
  Expect(alive == nullptr, "releasing the state lets the element go");
  // What the application does next: the pipeline's record is zeros again.
  bin = {};
  Silent("after the release", [&] {
    Expect(
        !PairFrameRate(&bin) && uri_playlist_frame_limit_state(&bin) == URI_PLAYLIST_FRAMES_UNBOUNDED, "nothing kept");
    Expect(uri_playlist_calibration_idle_time_us(&bin) == G_MAXINT64, "no phase kept");
    release_uri_playlist_generation_state(&bin);
  });

  // A stitcher at eight bits is as good as one at ten, and one that does not say is at eight.
  for (const char* precision : {"0", "false", "TRUE", ""}) {
    const auto other = Context(games, "made", chapters);
    application.stage_contexts[0] = {other};
    other->config.hmsticher_config.plugin_properties.clear();
    if (*precision)
      other->config.hmsticher_config.plugin_properties.push_back({"high-bit-depth", precision});
    NvDsSrcParentBin& made = other->pipeline.multi_src_bin;
    SilentButForTheMux(std::string("a stitcher whose precision is \"") + precision + "\"", [&] {
      Expect(create_multi_source_bin(2, other->config.multi_source_config, &made), "the source is made");
      release_uri_playlist_generation_state(&made);
    });
  }
  application.stage_contexts[0].clear();
}

// The sinks' and the audio's functions, asked of an instance's bin.
void TheSinks() {
  NvDsSinkBin none{};
  Silent("a sink bin never made", [&] {
    Expect(!sink_bin_element(&none) && !sink_bin_tee(&none) && !sink_bin_takes_stitched_canvas(&none), "no element");
    for (guint branch = 0; branch <= MAX_SINK_BINS; ++branch)
      Expect(!sink_bin_branch_sink(&none, branch) && !sink_bin_branch_queue(&none, branch), "no branch");
    Expect(!sink_bin_first_input_pad(&none), "no input pad");
    set_rtsp_audio_sink_ids(nullptr, 0);
    prepare_webrtc_sinks_for_stop(nullptr);
    destroy_sink_bin();
  });
  std::string said = Says("sound for a network sink", [] {
    const gint ids[] = {3};
    set_rtsp_audio_sink_ids(ids, 1);
  });
  Expect(
      said == Refusal("set_rtsp_audio_sink_ids", "sound for its network sinks"), "sound for a network sink: " + said);

  std::vector<NvDsSinkSubBinConfig> sinks(3);
  sinks[1].enable = TRUE;
  sinks[1].type = NV_DS_SINK_FAKE;
  NvDsSinkBin bin{};
  Silent("the sinks of a source whose one sink discards", [&] {
    Expect(create_sink_bin(sinks.size(), sinks.data(), &bin, 0), "the bin is made");
  });
  if (!bin.bin)
    return;
  gst_object_ref_sink(bin.bin);
  Silent("the sinks' answers", [&] {
    Expect(sink_bin_element(&bin) == bin.bin && sink_bin_tee(&bin) == bin.tee, "the bin and its tee");
    Expect(!sink_bin_takes_stitched_canvas(&bin), "no stitched canvas");
    Expect(
        sink_bin_branch_sink(&bin, 1) == bin.sub_bins[1].sink &&
            sink_bin_branch_queue(&bin, 1) == bin.sub_bins[1].queue && bin.sub_bins[1].sink && bin.sub_bins[1].queue,
        "the branch in its sink's place");
    Expect(
        !sink_bin_branch_sink(&bin, 0) && !sink_bin_branch_queue(&bin, 2) && !sink_bin_branch_sink(&bin, MAX_SINK_BINS),
        "no branch in another place, or past the last");
    GstPad* pad = sink_bin_first_input_pad(&bin);
    GstPad* own = gst_element_get_static_pad(bin.sub_bins[1].sink, "sink");
    Expect(pad && pad == own, "the first input pad is the sink's own");
    if (pad)
      gst_object_unref(pad);
    if (own)
      gst_object_unref(own);
  });
  // The audio's branches for such an instance are made of nothing.
  NvDsHmAudioBin audio{};
  NvDsHmAudioConfig audio_config{};
  NvDsSrcParentBin sources{};
  Silent("the audio of an instance whose sinks take no sound", [&] {
    Expect(create_hmaudio_bin(nullptr, &audio_config, &audio, &sources, sinks.data(), &bin), "made of nothing");
  });
  const NvDsHmAudioBin no_audio{};
  Expect(std::memcmp(&audio, &no_audio, sizeof audio) == 0, "the audio's bin is as it was");
  said = Says("the audio of an instance with no sinks", [&] {
    Expect(!create_hmaudio_bin(nullptr, &audio_config, &audio, &sources, sinks.data(), &none), "refused");
  });
  Expect(said == Refusal("create_hmaudio_bin", "the audio's branches"), "the audio without sinks: " + said);
  {
    // A sink that is no sink that discards: sound for it is not made yet.
    NvDsSinkBin other = bin;
    GstElement* identity = gst_element_factory_make("identity", nullptr);
    other.sub_bins[2].sink = identity;
    said = Says("the audio of an instance with another sink", [&] {
      Expect(!create_hmaudio_bin(nullptr, &audio_config, &audio, &sources, sinks.data(), &other), "refused");
    });
    Expect(said == Refusal("create_hmaudio_bin", "the audio's branches"), "the audio for another sink: " + said);
    gst_object_unref(gst_object_ref_sink(identity));
  }
  gst_object_unref(bin.bin);

  // What the builder refuses is said in one line, and nothing is made.
  const auto refused = [&](std::vector<NvDsSinkSubBinConfig> configs, guint index, const char* what) {
    NvDsSinkBin made{};
    const std::string words = Says(what, [&] {
      Expect(!create_sink_bin(configs.size(), configs.data(), &made, index), std::string(what) + ": no bin");
    });
    Expect(words == Refusal("create_sink_bin", what), std::string(what) + ": " + words);
    Expect(std::memcmp(&made, &none, sizeof made) == 0, std::string(what) + ": the bin is as it was");
  };
  auto file = sinks;
  file[1].type = NV_DS_SINK_ENCODE_FILE;
  refused(file, 0, "a sink of type 3");
  auto two = sinks;
  two[2] = two[1];
  refused(two, 0, "more than one sink for a source");
  refused(sinks, 1, "a source without a sink");
  said = Says("no configuration", [&] {
    NvDsSinkBin made{};
    Expect(!create_sink_bin(1, nullptr, &made, 0), "no bin without a configuration");
  });
  Expect(
      said ==
          "The sinks' bin could not be made: The sinks' bin was asked for without its configuration or its place "
          "(create_sink_bin)\n",
      "no configuration: " + said);

  // The run's last record is the sinks' to say when they are destroyed, once.
  namespace run = hm::application::amd::run;
  const std::string printed = Written(STDOUT_FILENO, [&] {
    run::Begin({});
    run::PictureOut(0);
    run::EndOut();
    destroy_sink_bin();
    destroy_sink_bin();
  });
  Expect(
      printed == "HSTREAM_AMD_FRAME sequence=0 time-ns=0\nHSTREAM_AMD_COMPLETE frames=1 track-observations=0\n",
      "the run's records through the sinks' side: " + printed);
}

// The windows of a context that has a render sink are not made yet: opening the display for them is
// refused, and making one is said.
void TheWindowsOfARenderSink(const fs::path& games, const Chapters& chapters) {
  Application application;
  const auto preview = application.MakePreview();
  const auto context = Context(games, "windows", chapters);
  application.stage_contexts[0] = {context};
  const std::vector<std::shared_ptr<HmApp>> contexts{context};
  NvDsConfig& config = context->config;
  config.num_sink_sub_bins = 2;
  config.sink_bin_sub_bin_config[0].enable = TRUE;
  config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_FAKE;
  // A render sink that is off takes no window.
  config.sink_bin_sub_bin_config[1].enable = FALSE;
  config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_RENDER_EGL;
  Silent("the windows of a context whose sink discards", [&] {
    Expect(preview->OpenWindows(contexts).ok(), "nothing to open");
    std::map<int, guintptr> made;
    preview->MakeWindows(contexts, 0, made, nullptr);
    preview->MakeWindows(contexts, 5, made, nullptr);
    Expect(made.empty(), "no window is made");
  });
  for (const NvDsSinkType type : {NV_DS_SINK_RENDER_EGL, NV_DS_SINK_RENDER_DRM}) {
    config.sink_bin_sub_bin_config[1].enable = TRUE;
    config.sink_bin_sub_bin_config[1].type = type;
    absl::Status opened;
    Silent("opening the display for a render sink", [&] { opened = preview->OpenWindows(contexts); });
    Expect(
        absl::IsUnimplemented(opened) &&
            std::string(opened.message()) + "\n" ==
                Refusal("hm::application::Preview::OpenWindows", "opening the display for its windows"),
        "a render sink's display is refused: " + opened.ToString());
    std::map<int, guintptr> made;
    const std::string said =
        Says("a window for a render sink", [&] { preview->MakeWindows(contexts, 0, made, nullptr); });
    Expect(
        said == Refusal("hm::application::Preview::MakeWindows", "making windows for its sinks") && made.empty(),
        "a render sink's window is said and not made: " + said);
  }
  // A sink past the configuration's count is not the configuration's.
  config.num_sink_sub_bins = 1;
  Silent("a render sink past the count", [&] { Expect(preview->OpenWindows(contexts).ok(), "nothing to open"); });
}

// A command is acted on when its line has ended: its bytes are handed on then, in order, the newline last.
void TheCommandBytes() {
  using hm::application::TakeCommandByte;
  int ends[2];
  if (pipe(ends) != 0) {
    Expect(false, "a pipe for the launch's input");
    return;
  }
  const int saved = dup(STDIN_FILENO);
  dup2(ends[0], STDIN_FILENO);
  const auto send = [&](const std::string& text) { (void)!write(ends[1], text.data(), text.size()); };
  const auto taken = [] {
    std::string bytes;
    for (char byte = 0; TakeCommandByte(&byte);)
      bytes.push_back(byte);
    return bytes;
  };
  Silent("the launch's input", [&] {
    Expect(taken().empty(), "no input, no byte");
    Expect(!TakeCommandByte(nullptr), "no place for a byte takes none");
    send("q");
    Expect(taken().empty(), "a stop whose line has not ended is not handed on");
    Expect(taken().empty(), "however often it is asked");
    send("\n");
    Expect(taken() == "q\n", "the line's end hands it on, the newline last");
    Expect(taken().empty(), "once");
    send("@seek 1 2\nq\n@partial");
    char byte = 0;
    Expect(TakeCommandByte(&byte) && byte == '@', "a byte at a time");
    Expect(taken() == "seek 1 2\nq\n", "two lines that have ended, and not the third");
    send(" command\r\n\n");
    Expect(taken() == "@partial command\r\n\n", "the third when it ends, and an empty line");
    // A line longer than any command is handed on as it stands.
    send(std::string(5000, 'x'));
    const std::string longest = taken();
    Expect(longest == std::string(4097, 'x'), "a line too long for a command: " + std::to_string(longest.size()));
    send("\n");
    Expect(taken() == std::string(903, 'x') + "\n", "and the rest of it at its end");
    // The end of the input with a line that has not ended: nothing is handed on.
    send("q");
    close(ends[1]);
    Expect(taken().empty() && taken().empty(), "an unfinished line at the input's end is no command");
  });
  dup2(saved, STDIN_FILENO);
  close(saved);
  close(ends[0]);
}

// The start-up, asked as main asks it.
std::optional<int> Start(std::vector<std::string> words) {
  std::vector<char*> pointers;
  for (auto& word : words)
    pointers.push_back(word.data());
  pointers.push_back(nullptr);
  return hm::application::StartUp(static_cast<int>(words.size()), pointers.data());
}

// A saved game whose stitching calibration is complete, as far as the start-up reads it: its settings,
// with two cameras, their offsets and a calibration that is complete under an owner, and each file of the
// alignment, a few bytes each.
const char kCompleteSettings[] =
    "game:\n"
    "  videos:\n"
    "    left: [GX010107.MP4, GX020107.MP4]\n"
    "    right: [GX010106.MP4]\n"
    "  stitching:\n"
    "    frame_offsets: {left: 1.062687, right: 0}\n"
    "hstream_ui:\n"
    "  stitching_calibration:\n"
    "    status: complete\n"
    "    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n";
const char* const kAlignment[] = {
    "hm_project.pto",
    "autooptimiser_out.pto",
    "mapping_0000.tif",
    "mapping_0000_x.tif",
    "mapping_0000_y.tif",
    "mapping_0001.tif",
    "mapping_0001_x.tif",
    "mapping_0001_y.tif",
    "left.png",
    "right.png",
    "stitching_canvas_provenance",
    "seam_file.png"};

void WriteGame(const fs::path& game, const std::string& settings) {
  fs::remove_all(game);
  fs::create_directories(game / "_hockeymon");
  if (!settings.empty())
    std::ofstream(game / "_hockeymon" / "config.yaml") << settings;
  for (const char* name : kAlignment)
    std::ofstream(game / "_hockeymon" / name) << "alignment\n";
}

// Which launch the start-up opens: a stitched playback of a saved game into a sink that discards, written
// as both option tables read it, for a game whose saved calibration is complete. Every other line is refused
// as a launch, and a game the application would calibrate first is refused for that, by name.
void TheLaunchTheStartUpOpens(const fs::path& games) {
  for (const char* name :
       {"HSTREAM_AMD_VA_RUNTIME",
        "HSTREAM_AMD_MIGRAPHX_RUNTIME",
        "LD_LIBRARY_PATH",
        "LIBVA_DRIVER_NAME",
        "USE_NEW_NVSTREAMMUX",
        "HSTREAM_CONFIGURATOR_GUARD_OUTPUT",
        "HSTREAM_CALIBRATION_PENDING",
        "HSTREAM_JOB_MANIFEST",
        "GST_PLUGIN_PATH_1_0",
        "GST_PLUGIN_PATH"})
    unsetenv(name);
  // The selection of the runtime makes no registry's directory where one is named.
  setenv("GST_REGISTRY_1_0", (games.parent_path() / "home" / "registry.bin").c_str(), 1);
  const fs::path game = games / "saved";
  const std::vector<std::string> playback{
      "p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--stitching-calibration-only"};
  const auto with = [&](std::vector<std::string> more) {
    std::vector<std::string> line = playback;
    line.insert(line.end(), more.begin(), more.end());
    return line;
  };
  const auto asked = [](const std::vector<std::string>& line) {
    std::string words;
    for (size_t word = 1; word < line.size(); ++word)
      words += (word > 1 ? " " : "") + line[word];
    return words;
  };
  // Refused as a launch: the words name the whole line, the status is 78, nothing is on the standard output.
  const auto refused = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(line); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said == Refusal("hm::application::StartUp", ("starting a launch: " + asked(line)).c_str()),
        why + ": refused as a launch: " + said);
  };
  // Refused for the calibration, by the game's name.
  const auto uncalibrated = [&](const std::string& settings, const std::string& reason, const std::string& why) {
    if (settings != "(as it is)")
      WriteGame(game, settings);
    std::optional<int> finished;
    const std::string said = Says(why, [&] { finished = Start(with({"--start-time=1", "-t=0.251"})); });
    Expect(finished && *finished == 78, why + ": refused with 78");
    Expect(
        said ==
            Refusal(
                "hm::application::StartUp",
                ("calibrating: the saved stitching calibration of saved is not complete (" + reason + ")").c_str()),
        why + ": " + said);
  };
  const auto opened = [&](const std::vector<std::string>& line, const std::string& why) {
    std::optional<int> finished = 1;
    Silent(why, [&] { finished = Start(line); });
    Expect(!finished, why + ": the launch goes on");
  };

  // The game is complete: the line is opened in each form both tables read alike.
  WriteGame(game, kCompleteSettings);
  const std::string before = hm::deepstream::normalize_video_converter_element_name("nvvideoconvert");
  Expect(before == "nvvideoconvert", "before a launch goes on each converter name answers itself");
  opened(playback, "the stitched playback into a sink that discards");
  // What a launch that goes on is given: the one converter serves both names.
  Expect(
      Says(
          "the converter's line",
          [] {
            Expect(
                std::string(hm::deepstream::normalize_video_converter_element_name("nvvideoconvert")) ==
                    "dsxvideoconvert",
                "the one converter serves NVIDIA's name");
          }).rfind("AMD session: the saved video converter nvvideoconvert is served by dsxvideoconvert", 0) == 0,
      "and says so once");

  // And nothing else of GStreamer's environment: after the start-up the plugin path, the registry's place
  // and every other variable GStreamer reads are what the AMD launcher's main leaves for the same line. The
  // launcher's main makes two calls before GStreamer starts, the runtime's selection and the VA driver's
  // (AmdPipelineApp.cpp); they are made here from the same environment the start-up is then given. A
  // start-up that put this build's graph plugins on the plugin path had the registry's scanner load them
  // beside NVIDIA's, where a host has those installed, and the scanner did not return: the plugins are
  // loaded by file instead, by model preparation (amd_resolved_document_test holds that step).
  const auto gstreamer = [] {
    std::map<std::string, std::string> found;
    for (char** entry = environ; entry && *entry; ++entry) {
      const std::string text = *entry;
      if (text.rfind("GST_", 0) == 0 || text.rfind("LIBVA_", 0) == 0)
        found[text.substr(0, text.find('='))] = text.substr(text.find('=') + 1);
    }
    return found;
  };
  const auto listed = [](const std::map<std::string, std::string>& found) {
    std::string text;
    for (const auto& [name, value] : found)
      text += name + "=" + value + " ";
    return text;
  };
  const auto given = [&](const std::map<std::string, std::string>& environment) {
    for (const auto& [name, value] : gstreamer())
      unsetenv(name.c_str());
    for (const auto& [name, value] : environment)
      setenv(name.c_str(), value.c_str(), 1);
  };
  const std::string registry = (games.parent_path() / "home" / "registry.bin").string();
  for (const auto& environment : std::vector<std::map<std::string, std::string>>{
           {{"GST_REGISTRY_1_0", registry}},
           {{"GST_REGISTRY_1_0", registry}, {"GST_PLUGIN_PATH", "/somewhere/plugins"}},
           {{"GST_REGISTRY_1_0", registry},
            {"GST_PLUGIN_PATH", "/somewhere/plugins"},
            {"GST_PLUGIN_PATH_1_0", "/elsewhere/plugins:/third"},
            {"GST_PLUGIN_SYSTEM_PATH_1_0", "/system/plugins"}},
           {{"GST_REGISTRY", registry}, {"GST_PLUGIN_PATH_1_0", ""}, {"LIBVA_DRIVER_NAME", "nvidia"}}}) {
    const std::string name = "from " + (environment.size() > 1 ? listed(environment) : std::string("a registry alone"));
    given(environment);
    std::vector<std::string> words = playback;
    std::vector<char*> arguments;
    for (auto& word : words)
      arguments.push_back(word.data());
    arguments.push_back(nullptr);
    std::vector<std::string> notes;
    std::filesystem::path va_plugin;
    absl::Status selected = absl::OkStatus();
    Silent("the launcher's two calls", [&] {
      selected = hm::gpu::UseAmdRuntime(arguments.data(), &notes, &va_plugin);
      (void)hm::gpu::UseAmdVaDriver();
    });
    Expect(selected.ok(), name + ": the launcher's selection of its runtime: " + selected.ToString());
    const auto launcher = gstreamer();
    given(environment);
    opened(playback, name + ": the stitched playback");
    const auto application = gstreamer();
    Expect(
        application == launcher,
        name + ": GStreamer's environment after the start-up is the launcher's: " + listed(application) + "| " +
            listed(launcher));
  }
  given({{"GST_REGISTRY_1_0", registry}});
  for (const auto& line : std::vector<std::vector<std::string>>{
           {"p", "--game-id=saved", "--enable-sinks", "FAKE", "--stitching-calibration-only"},
           {"p",
            "--stitching-calibration-only",
            "--enable-sinks=FAKE",
            "--game-id",
            "saved",
            "--enable-sources",
            "URI-MULTIPLE"},
           with({"--start-time=1", "-t=0.251"}),
           with({"-s", "0:01", "-t", "2", "--clip-end-time", "0:03"}),
           with({"--time-limit=2", "--options", "runtime.amd.operation_timeout_ms=1000", "--options=a.b=1"}),
           with({"--settings-overlay", "/no/such/overlay.yaml", "--output-label", "x", "--label=y"}),
           with({"--stitch-rotate-degrees", "1.5", "--stitching-calibration-only"}),
           // A value in its option's own word is a value whatever it begins with.
           with({"--label=--force-reconfigure", "--output-label", "word"}),
           with({"--stitch-rotate-degrees=-1.5", "--label=-f"})})
    opened(line, "opened: " + asked(line));

  // The same game, and a line that is no such playback: refused as a launch.
  refused({"p", "-g", "saved", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE"}, "Program");
  refused(
      {"p", "-g", "saved", "--enable-sinks=RENDER", "--stitching-calibration-only"}, "a playback into a window's sink");
  refused({"p", "-g", "saved", "--enable-sinks=FAKE,RENDER", "--stitching-calibration-only"}, "two sinks");
  refused({"p", "-g", "saved", "--enable-sinks=ENCODE_FILE", "--stitching-calibration-only"}, "an archive");
  refused({"p", "-g", "saved", "--stitching-calibration-only"}, "no sink");
  refused({"p", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "no game");
  refused(
      {"p", "-g", "saved", "--enable-sources=URI", "--enable-sinks=FAKE", "--stitching-calibration-only"},
      "another kind of source");
  // Another option, however harmless, is one the two tables were not shown to read alike here.
  for (const auto& more : std::vector<std::vector<std::string>>{
           {"--stitching-calibration-with-ice-mask"},
           {"--stitching-materialize-selected-frames", "--clean-expected-invalidation-id", "x"},
           {"--progress-ui"},
           {"--require-telemetry-replay"},
           {"--stitch-frame-time", "0:01"},
           {"--show-scaled", "0.5"},
           {"--render-realtime"},
           {"--render-window-id", "5"},
           {"--cfg-file", "x.yaml"},
           {"-c", "x.yaml"},
           {"--gpu-id", "0"},
           {"-p", "a=b"},
           {"-o", "a=b"},
           {"--encode-job"},
           {"--tiledtext"},
           {"--show"},
           {"--benchmark-stitching"},
           {"--gst-debug=2"},
           {"--stitching-calibration-only=1"},
           {"--stitching-player-scan-output", "x"}})
    refused(with(more), "another option: " + more.front());
  // The end of the options, a word that stands alone, a group of letters, a letter with its value.
  refused(with({"--"}), "the end of the options");
  refused(with({"--", "word"}), "a word behind the end of the options");
  refused(with({"word"}), "a word that stands alone");
  refused({"p", "word", "-g", "saved", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "a word in front");
  refused({"p", "-sg", "1", "saved", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "a group of letters");
  refused({"p", "-gsaved", "--enable-sinks=FAKE", "--stitching-calibration-only"}, "a letter with its value");
  refused(with({"-t"}), "an option without its value");
  refused(with({"--label"}), "a long option without its value");
  // The game, the sinks and the sources, each named once: the application takes each as a list.
  refused(with({"-g", "other"}), "two games");
  refused(with({"--game-id=other"}), "a game spelled both ways");
  refused(with({"--enable-sinks=FAKE"}), "two lists of sinks");
  refused(with({"--enable-sources=URI-MULTIPLE"}), "two lists of sources");
  // The words as another option's VALUE make no playback.
  refused(
      {"p", "-g", "saved", "--label", "--stitching-calibration-only", "--enable-sinks=FAKE"},
      "the stage's word as a label");
  refused(
      {"p", "-g", "saved", "--options", "--enable-sinks=FAKE", "--stitching-calibration-only"},
      "the sinks as an option's value");
  // A cleanup's word and a forced reconfiguration as a word of their own, wherever they stand, and any
  // other value that is a word of its own and begins with a dash.
  refused(with({"--label", "--clean"}), "a cleanup's word as a value");
  refused(with({"--label", "--force-reconfigure"}), "a forced reconfiguration as a value");
  refused(with({"--label", "-f"}), "its letter as a value");
  refused(with({"--label", "--", "--output-label", "word"}), "the end of the options as a value");
  refused(with({"--stitch-rotate-degrees", "-1.5"}), "a negative number as a word of its own");
  refused(with({"-s", "-1"}), "a letter's value that begins with a dash");
  // The environment asks for a calibration to be completed, or for a managed run.
  setenv("HSTREAM_CALIBRATION_PENDING", "1", 1);
  refused(playback, "a calibration left pending for the launch");
  setenv("HSTREAM_CALIBRATION_PENDING", "0", 1);
  opened(playback, "a calibration that is not pending");
  unsetenv("HSTREAM_CALIBRATION_PENDING");
  setenv("HSTREAM_JOB_MANIFEST", "/no/such/manifest.json", 1);
  refused(playback, "a managed run");
  unsetenv("HSTREAM_JOB_MANIFEST");
  // A parent's number is no reason to refuse: the playback's record is printed under it.
  setenv("HSTREAM_UI_PARENT_PID", "1", 1);
  opened(playback, "under a desktop's number");
  unsetenv("HSTREAM_UI_PARENT_PID");

  // The game: what is saved of its calibration decides.
  const std::string complete = kCompleteSettings;
  const auto without = [&](const std::string& text) {
    std::string settings = complete;
    const size_t at = settings.find(text);
    Expect(at != std::string::npos, "the test's settings have: " + text);
    if (at != std::string::npos)
      settings.erase(at, text.size());
    return settings;
  };
  const auto replaced = [&](const std::string& text, const std::string& by) {
    std::string settings = complete;
    const size_t at = settings.find(text);
    Expect(at != std::string::npos, "the test's settings have: " + text);
    if (at != std::string::npos)
      settings.replace(at, text.size(), by);
    return settings;
  };
  uncalibrated(replaced("status: complete", "status: pending"), "status pending", "a calibration that is pending");
  uncalibrated(replaced("status: complete", "status: failed"), "status failed", "a calibration that failed");
  uncalibrated(without("    status: complete\n"), "status none", "a calibration without a status");
  uncalibrated(
      "game:\n  videos:\n    left: [a.mp4]\n    right: [b.mp4]\n", "no saved calibration", "no calibration saved");
  uncalibrated(
      replaced("  stitching_calibration:\n", "  stitching_calibration: none\n  other:\n"),
      "no saved calibration",
      "a calibration that is no map");
  uncalibrated(without("    invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e\n"), "no owner", "no owner");
  uncalibrated(
      replaced("invalidation_id: 8829c680-ca2d-4a48-90ac-4c39669a597e", "invalidation_id: ''"),
      "no owner",
      "an empty owner");
  uncalibrated(complete + "    reframe: {requested: true}\n", "a view edit is pending", "a view edit that is pending");
  uncalibrated(replaced("    right: [GX010106.MP4]\n", "    right: []\n"), "no saved cameras", "no right camera");
  uncalibrated(
      replaced("frame_offsets: {left: 1.062687, right: 0}", "frame_offsets: {left: 1.062687}"),
      "no saved cameras",
      "an offset that is not saved");
  uncalibrated(
      replaced("    right: [GX010106.MP4]\n", "    right: GX010106.MP4\n"),
      "no saved cameras",
      "cameras that are no list");
  uncalibrated("not: [a, map", "settings that cannot be read", "settings that are no YAML");
  uncalibrated("- a\n- list\n", "settings that cannot be read", "settings that are no map");
  for (const char* name : kAlignment) {
    WriteGame(game, complete);
    fs::remove(game / "_hockeymon" / name);
    uncalibrated("(as it is)", "a file of the alignment is missing", std::string("without ") + name);
  }
  // No settings, no game, settings that are a link, settings too large to be settings.
  WriteGame(game, "");
  uncalibrated("(as it is)", "no saved settings", "a game without settings");
  fs::remove_all(game);
  uncalibrated("(as it is)", "no saved settings", "no game");
  WriteGame(game, "");
  std::ofstream(games / "elsewhere.yaml") << complete;
  fs::create_symlink(games / "elsewhere.yaml", game / "_hockeymon" / "config.yaml");
  uncalibrated("(as it is)", "settings that cannot be read", "settings that are a link");
  WriteGame(game, complete + "# " + std::string(5 * 1024 * 1024, 'x') + "\n");
  uncalibrated("(as it is)", "settings that cannot be read", "settings of five megabytes");
  // The game's root is the application's: the game is looked for under it and nowhere else.
  fs::remove_all(game);
  WriteGame(games.parent_path() / "other-root" / "saved", complete);
  uncalibrated("(as it is)", "no saved settings", "a game that is complete under another root");
  WriteGame(game, complete);
  opened(playback, "the complete game again");
}

// The arithmetic the offsets are read back by is the configurator's own: the statement stands in its
// source as media/CutFrameOffset.h writes it. A change of the one is then a change of the other.
void TheConfiguratorsCut(const char* source) {
  std::ifstream file(source);
  std::stringstream text;
  text << file.rdbuf();
  const std::string code = text.str();
  Expect(!code.empty(), std::string("the configurator's source is read: ") + source);
  for (const char* statement :
       {"const auto frames = get_node_value<double>(offsets, side, 0.0);",
        "const long double ns = static_cast<long double>(frames) * format.fps_d * GST_SECOND / format.fps_n;",
        "if (!std::isfinite(ns) || ns < 0 || ns >= GST_CLOCK_TIME_NONE)",
        "pipeline[\"hmstitcher\"][side + \"-frame-offset-ns\"] = std::to_string(static_cast<uint64_t>(ns));",
        "HM_ASSIGN_OR_RETURN(format, "
        "stitching::ReadCameraTrackFormat(file_maybe_in_game_dir(playlists[camera]->front())));"}) {
    const size_t first = code.find(statement);
    Expect(
        first != std::string::npos && code.find(statement, first + 1) == std::string::npos,
        std::string("the configurator's statement stands once: ") + statement);
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc != 2) {
    std::cerr << "usage: " << argv[0] << " <configurator.cpp>" << std::endl;
    return 2;
  }
  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root =
      fs::path(scratch && *scratch ? scratch : "/tmp") / ("amd-playing-sides-" + std::to_string(getpid()));
  const fs::path games = root / "games", home = root / "home";
  fs::create_directories(games);
  fs::create_directories(home);
  fs::create_directories(root / "tmp");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_CONFIG_HOME", (home / "config").c_str(), 1);
  setenv("XDG_STATE_HOME", (home / "state").c_str(), 1);
  setenv("XDG_CACHE_HOME", (home / "cache").c_str(), 1);
  setenv("TMPDIR", (root / "tmp").c_str(), 1);
  setenv("HM_GAME_DIR", games.c_str(), 1);
  // A managed reader makes no first-run preferences in the home.
  setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", 1);
  const Chapters chapters{root / "left 1.mp4", root / "left 2.mp4", root / "right.mp4"};
  hm::gpu::test::WriteMain10Camera(chapters.left_first, 384, 192, 25, 3, 96);
  hm::gpu::test::WriteMain10Camera(chapters.left_second, 384, 192, 25, 5, 80);
  hm::gpu::test::WriteMain10Camera(chapters.right, 256, 128, 50, 16, 120);
  TheConfiguratorsCut(argv[1]);
  TheSourcesOfABinNeverMade();
  WhatTheBuilderRefuses(games, chapters);
  TheSourcesMade(games, chapters);
  TheSinks();
  TheWindowsOfARenderSink(games, chapters);
  TheCommandBytes();
  // Last: a launch that goes on changes what a converter's name answers for the rest of the process.
  TheLaunchTheStartUpOpens(games);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
