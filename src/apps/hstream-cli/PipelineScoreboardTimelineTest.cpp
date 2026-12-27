// The scoreboard timeline the application keeps for a run with rink.scoreboard.readings.record. The play cropper
// posts each reading its reader publishes on the pipeline's bus. The application takes it there, on the thread
// that posts it, keeps it for the run and writes one file when the run ends well. Held here on stand-in elements,
// with no GPU pipeline: which messages are taken and kept, on the context of a launch, on the graph a seek builds
// again for it and on the context a calibration's restart puts in its place; where the file is written and under
// which name; that a managed run registers it for publication as kind `scoreboard`; which runs write none; and
// what the size limit drops.
//
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/scoreboard/GameTimeline.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace hm {
// Whether a launch keeps a timeline, where and how much of it is the configurator's to decide, from the launch's
// settings. It decides here with the function a launch decides with, for a graph that has a cropper.
struct ConfiguratorTestAccess {
  static absl::Status DecideScoreboard(Configurator* configurator) {
    YAML::Node pipeline = YAML::Load("{hmplaycropper: {}}");
    return configurator->apply_scoreboard_perspective(pipeline);
  }
};
} // namespace hm

namespace {
namespace fs = std::filesystem;

void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}

// What the application printed, and what it printed as errors: since the last check that cleared them, and in all.
std::string printed, errors, every_error;
void CapturePrinted(const gchar* text) {
  printed += text;
}
void CaptureErrors(const gchar* text) {
  errors += text;
  every_error += text;
}

size_t Count(const std::string& text, const std::string& part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size()))
    ++count;
  return count;
}

std::vector<std::string> Lines(const fs::path& path) {
  std::ifstream input(path);
  std::vector<std::string> lines;
  for (std::string line; std::getline(input, line);)
    lines.push_back(line);
  return lines;
}

// The timelines in a directory, by name. None in a directory that was never made.
std::vector<std::string> Timelines(const fs::path& directory) {
  std::vector<std::string> names;
  std::error_code error;
  for (fs::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error))
    if (entry->path().extension() == ".jsonl")
      names.push_back(entry->path().filename().string());
  std::sort(names.begin(), names.end());
  return names;
}

// A reading as the reader's Observation::JsonLine writes one, at a second of the game from 10 to 99: every line
// is then as long as the next.
std::string Reading(int second) {
  return R"({"schema":"hstream-scoreboard-reading-v1","layout":"test-arena","time_ns":)" + std::to_string(second) +
      R"(000000000,"fields":{"home_score":0,"game_clock":{"display":"15:00","milliseconds":900000}}})";
}

// A reading layout. The configurator keeps a timeline only for a launch that reads a board.
const char* const kLayout = R"({"schema":"hstream-scoreboard-layout-v1","name":"Test Arena","size":[60,40],"fields":{
"home_score":{"number":{"digits":[[1,1,7,11],[10,1,7,11]]}},
"away_penalty_2_clock":{"m:ss":{"digits":[[10,1,7,11],[20,1,7,11],[30,1,7,11]],"dots":[[18,2,1,2],[18,7,1,2]]}}
}})";

const char* const kReadingMessage = "hstream-scoreboard-reading";
const char* const kOtherMessage = "hstream-another-message";

// The test's games, its working output and its reading layout.
struct Places {
  fs::path games, work, layout;
};
// What a launch is asked for: whether the run keeps its readings (rink.scoreboard.readings.record) and the most it
// keeps of them (record_max_bytes).
struct Launch {
  bool record = true;
  uint64_t bytes = 1 << 20;
};
} // namespace

struct PipelineScoreboardTimelineTestAccess {
  PipelineApplication application;
  // The launch's cleanup, which gives the game back. As in run(), it goes before the application does.
  CleanupStack cleanup;
  const Places places;
  const Launch launch;
  std::string name, no_file;
  gchar* config_files[2]{};
  gchar* game_ids[2]{};
  GstElement* pipeline{nullptr};
  GstElement* cropper{nullptr};
  GstBus* bus{nullptr};

  // A launch of one game from one configuration file which, as in the application's other tests on stand-in
  // elements, describes no pipeline: the application makes the contexts, configures them and is given a graph.
  PipelineScoreboardTimelineTestAccess(const Places& where, const std::string& game_id, const Launch& asked = {})
      : places(where), launch(asked), name(game_id) {
    fs::create_directories(places.games / name);
    config_files[0] = no_file.data();
    game_ids[0] = name.data();
    application.cfg_files_ = config_files;
    application.game_id_ = game_ids;
    const absl::Status launched = application.initializeInstances(cleanup);
    Check(launched.ok(), "The application could not make the launch's contexts: " + launched.ToString());
    Check(
        application.stage_app_contexts_.count(0) == 1 && Contexts().size() == 1,
        "The launch did not make one context of one stage");
    Configure();
    BuildGraph();
  }
  ~PipelineScoreboardTimelineTestAccess() {
    DropGraph();
  }

  std::vector<std::shared_ptr<HmApp>>& Contexts() {
    return application.stage_app_contexts_.at(0);
  }
  HmApp* Context() {
    return Contexts().front().get();
  }

  // What precedes each graph of a run: the launch's settings, given as --options gives them, the configurator's
  // decision from them, and the application's configuration of the stage's contexts.
  void Configure() {
    hm::Configurator& configurator = Context()->configurator();
    const absl::Status set = configurator.apply_config_options(
        {{"rink.scoreboard.readings.layout", places.layout.string()},
         {"rink.scoreboard.readings.record", launch.record ? "true" : "false"},
         {"rink.scoreboard.readings.record_max_bytes", std::to_string(launch.bytes)}});
    Check(set.ok(), "Could not give the launch its settings: " + set.ToString());
    const absl::Status decided = hm::ConfiguratorTestAccess::DecideScoreboard(&configurator);
    Check(decided.ok(), "The configurator could not decide the launch's scoreboard: " + decided.ToString());
    const absl::Status configured = application.configureInstances(0, Contexts());
    Check(configured.ok(), "The application could not configure the stage: " + configured.ToString());
    Check(Contexts().size() == 1, "The application's configuration did not keep the stage's context");
  }

  // A graph as create_pipeline leaves it: a pipeline whose bus has the application's synchronous handler with the
  // stage's context, and in it a stand-in for the play cropper.
  void BuildGraph() {
    DropGraph();
    pipeline = gst_pipeline_new(nullptr);
    cropper = gst_bin_new("playcropper0");
    gst_bin_add(GST_BIN(pipeline), cropper);
    bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
    gst_bus_set_sync_handler(bus, pipeline_bus_sync_handler, Context(), nullptr);
    Context()->pipeline.pipeline = pipeline;
  }
  void DropGraph() {
    if (!pipeline)
      return;
    gst_bus_set_sync_handler(bus, nullptr, nullptr, nullptr);
    gst_object_unref(bus);
    Context()->pipeline.pipeline = nullptr;
    gst_object_unref(pipeline);
    pipeline = cropper = nullptr;
    bus = nullptr;
  }

  // A calibration's restart: the graph has stopped, the application puts a new context in the place of the one
  // that ran it, and the stage is configured and built again.
  void Restart() {
    const HmApp* const stopped = Context();
    DropGraph();
    const absl::Status replaced = application.replace_stage_contexts(Contexts());
    Check(replaced.ok(), "The application could not replace the stage's context: " + replaced.ToString());
    Check(Contexts().size() == 1 && Context() != stopped, "A restart did not put a new context in the stage");
    Configure();
    BuildGraph();
  }

  // What the play cropper does with a reading its reader published: an element message of this name on its bus,
  // with the reading's line as its text.
  void Post(const std::string& text, const char* message = kReadingMessage) {
    Post(gst_structure_new(message, "reading", G_TYPE_STRING, text.c_str(), nullptr));
  }
  void Post(GstStructure* structure) {
    Check(
        gst_element_post_message(cropper, gst_message_new_element(GST_OBJECT(cropper), structure)),
        "The cropper's stand-in could not post on its bus");
  }

  // The name of the message the bus holds for the main loop, if it holds one. A message the application took on
  // the posting thread is not there.
  std::optional<std::string> Waiting() {
    GstMessage* const message = gst_bus_pop(bus);
    if (!message)
      return std::nullopt;
    const GstStructure* const structure = gst_message_get_structure(message);
    const std::string waiting = structure ? gst_structure_get_name(structure) : GST_MESSAGE_TYPE_NAME(message);
    gst_message_unref(message);
    return waiting;
  }

  // How many readings the application holds for the run.
  size_t Kept() const {
    return application.scoreboard_timeline_ ? application.scoreboard_timeline_->readings() : 0;
  }

  // The file a run wrote: one header, of this game and playback start, and then these readings as they were
  // posted, once each.
  void CheckFile(const fs::path& file, const std::vector<std::string>& readings, int64_t start_ms) {
    Check(fs::is_regular_file(file), "The run wrote no timeline at " + file.string());
    const std::vector<std::string> lines = Lines(file);
    Check(
        lines.size() == readings.size() + 1 && std::equal(readings.begin(), readings.end(), lines.begin() + 1),
        "The timeline does not hold the readings as they were posted, once each: " + file.string());
    const auto timeline = hm::scoreboard::ReadTimeline(file.string(), hm::scoreboard::kMaximumTimelineBytes);
    Check(timeline.ok(), "The timeline does not read: " + timeline.status().ToString());
    Check(
        timeline->header && timeline->header->game_id == name && timeline->header->start_time_ms == start_ms,
        "The timeline's header does not name the run's game and playback start: " + file.string());
    Check(timeline->readings.size() == readings.size(), "The timeline's reader did not take each reading");
  }

  // A launch with the key. Each reading the cropper posts is taken off the bus and kept once, on the launch's
  // context and on the graph a seek builds again for it, and nothing else is. The run ends well and writes the
  // readings into the directory the configurator names, under the first number that is free there.
  static void CheckDirectRun(const Places& places) {
    PipelineScoreboardTimelineTestAccess run(places, "direct");
    run.application.start_time_ns_ = 372 * GST_SECOND;
    Check(run.application.scoreboard_timeline_ != nullptr, "A launch that keeps a timeline made no recorder");
    errors.clear();

    run.Post(Reading(10));
    Check(!run.Waiting(), "A reading the cropper posted was left on the bus for the main loop");
    Check(run.Kept() == 1, "A reading the cropper posted was not kept once");
    run.Post(Reading(11));
    Check(!run.Waiting() && run.Kept() == 2, "The cropper's next reading was not taken and kept once");

    // A message of another name is the main loop's, whatever it carries.
    run.Post(Reading(12), kOtherMessage);
    Check(run.Waiting() == std::string(kOtherMessage), "A message of another name did not reach the bus");
    Check(!run.Waiting(), "A message of another name reached the bus more than once");
    Check(run.Kept() == 2, "A message of another name was kept as a reading");

    // A reading message is the application's whatever its text. A text that is no reading is not kept, and the
    // application says so once.
    run.Post("not a reading");
    run.Post(R"({"schema":"hstream-scoreboard-timeline-v1","game_id":"direct","start_time_ms":0})");
    run.Post(gst_structure_new_empty(kReadingMessage));
    Check(!run.Waiting(), "A reading message whose text is no reading was left on the bus");
    Check(run.Kept() == 2, "A text that is no reading was kept");
    Check(
        Count(errors, "Scoreboard timeline: ") == 1 && errors.find("Not a scoreboard reading") != std::string::npos,
        "A text that is no reading was not refused by name, once: " + errors);

    // A seek builds the graph again and keeps the context: the new cropper's readings go on into the same timeline.
    run.BuildGraph();
    run.Post(Reading(13));
    Check(!run.Waiting(), "A reading posted on the graph a seek built was left on the bus");
    Check(run.Kept() == 3, "A reading posted on the graph a seek built was not kept in the run's timeline");

    // Two earlier runs' timelines are in the working output. This run's takes the first number that is free.
    const fs::path directory = places.work / "direct";
    fs::create_directories(directory);
    for (const char* earlier : {"direct_scoreboard-1.jsonl", "direct_scoreboard-3.jsonl"})
      std::ofstream(directory / earlier) << "an earlier run's timeline\n";
    printed.clear();
    const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
    Check(ended.ok(), "A run that ended well could not write its timeline: " + ended.ToString());
    const fs::path file = directory / "direct_scoreboard-2.jsonl";
    Check(
        Timelines(directory) ==
            std::vector<std::string>{
                "direct_scoreboard-1.jsonl", "direct_scoreboard-2.jsonl", "direct_scoreboard-3.jsonl"},
        "A direct run did not write one timeline under the first free number of its working output");
    run.CheckFile(file, {Reading(10), Reading(11), Reading(13)}, 372000);
    for (const char* earlier : {"direct_scoreboard-1.jsonl", "direct_scoreboard-3.jsonl"})
      Check(
          Lines(directory / earlier) == std::vector<std::string>{"an earlier run's timeline"},
          "An earlier run's timeline was written over");
    Check(
        printed.find("Scoreboard timeline: 3 readings in " + file.string() + "\n") != std::string::npos,
        "The run did not say how many readings it wrote, and where: " + printed);
    Check(errors.find("were not kept") == std::string::npos, "A run under its limit said that readings were dropped");
  }

  // A calibration's restart builds the stage's graph again on a new context and configures it again. The run
  // keeps its recorder and what it holds, and the new context's cropper goes on filling it.
  static void CheckRestart(const Places& places) {
    PipelineScoreboardTimelineTestAccess run(places, "restart");
    run.Post(Reading(10));
    run.Post(Reading(11));
    run.Restart();
    Check(run.Kept() == 2, "The restart's configuration did not keep the run's recorder and its readings");
    run.Post(Reading(12));
    Check(!run.Waiting(), "A reading posted on the restarted graph's context was left on the bus");
    Check(run.Kept() == 3, "A reading posted on the restarted graph's context was not kept in the run's timeline");
    run.Post(Reading(13), kOtherMessage);
    Check(
        run.Waiting() == std::string(kOtherMessage) && run.Kept() == 3,
        "The restarted graph's context took a message of another name");
    const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
    Check(ended.ok(), "A restarted run that ended well could not write its timeline: " + ended.ToString());
    // The working output had no directory for this game: the run makes it, and its file is the first there.
    const fs::path directory = places.work / "restart";
    Check(
        Timelines(directory) == std::vector<std::string>{"restart_scoreboard-1.jsonl"},
        "A restarted run did not write one timeline, the first of its working output");
    run.CheckFile(directory / "restart_scoreboard-1.jsonl", {Reading(10), Reading(11), Reading(12)}, 0);
  }

  // A managed run writes into its own directory under a name without a number, which publication gives the file
  // with the run's archives, and registers the file in the run's manifest as kind `scoreboard`.
  static void CheckManagedRun(const Places& places) {
    // The supervisor's part: a run's manifest, begun or not, and its name in the launch's environment.
    const auto supervise = [&places](const std::string& game, bool begin) {
      fs::path manifest;
      try {
        fs::create_directories(places.games / game);
        manifest = hm::publication::CreateRun(places.games / game, places.work / "managed-runs", game + "-run");
        if (begin)
          hm::publication::BeginRun(manifest);
      } catch (const std::exception& failure) {
        Check(false, std::string("Could not start a managed run: ") + failure.what());
      }
      Check(g_setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), TRUE), "Could not name the managed run to the launch");
      return manifest;
    };
    {
      const fs::path manifest = supervise("managed", true);
      PipelineScoreboardTimelineTestAccess run(places, "managed");
      run.application.start_time_ns_ = 60 * GST_SECOND;
      run.Post(Reading(10));
      run.Post(Reading(11));
      const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
      Check(ended.ok(), "A managed run that ended well could not write its timeline: " + ended.ToString());
      const fs::path file = manifest.parent_path() / "managed_scoreboard.jsonl";
      Check(
          Timelines(manifest.parent_path()) == std::vector<std::string>{"managed_scoreboard.jsonl"},
          "A managed run did not write one timeline into its own directory, under the name publication numbers");
      run.CheckFile(file, {Reading(10), Reading(11)}, 60000);
      Check(Timelines(places.work / "managed").empty(), "A managed run wrote a timeline beside a direct run's");
      const YAML::Node outputs = YAML::LoadFile(manifest.string())["outputs"];
      Check(outputs.IsSequence() && outputs.size() == 1, "A managed run did not register one output, its timeline");
      Check(
          outputs[0]["kind"].as<std::string>() == "scoreboard",
          "A managed run registered its timeline as kind " + outputs[0]["kind"].as<std::string>());
      Check(
          outputs[0]["path"].as<std::string>() == file.string(),
          "A managed run registered another file than the timeline it wrote");
    }
    {
      // A timeline that cannot be registered is the run's failure. This manifest was never begun, and takes no
      // output.
      const fs::path manifest = supervise("unbegun", false);
      PipelineScoreboardTimelineTestAccess run(places, "unbegun");
      run.Post(Reading(10));
      const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
      Check(
          ended.code() == absl::StatusCode::kInternal,
          "A managed run whose timeline could not be registered did not fail: " + ended.ToString());
      Check(YAML::LoadFile(manifest.string())["outputs"].size() == 0, "A manifest that was not begun took an output");
    }
    g_unsetenv("HSTREAM_JOB_MANIFEST");
  }

  // A run that was interrupted or failed writes none, and keeps its result. Nor does a run in which the reader
  // published nothing, or a launch without the key, which makes no recorder.
  static void CheckRunsThatWriteNone(const Places& places) {
    {
      PipelineScoreboardTimelineTestAccess run(places, "interrupted");
      run.Post(Reading(10));
      Check(run.Kept() == 1, "The interrupted run's reading was not kept before the interrupt");
      run.application.cintr_ = TRUE;
      const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
      Check(ended.ok(), "An interrupted run's result was changed: " + ended.ToString());
      Check(Timelines(places.work / "interrupted").empty(), "A run that was interrupted wrote a timeline");
    }
    {
      PipelineScoreboardTimelineTestAccess run(places, "failed");
      run.Post(Reading(10));
      Check(run.Kept() == 1, "The failed run's reading was not kept before the failure");
      const absl::Status ended = run.application.finish_scoreboard_timeline(absl::InternalError("the graph failed"));
      Check(
          ended.code() == absl::StatusCode::kInternal && ended.message() == "the graph failed",
          "A failed run's result was changed: " + ended.ToString());
      Check(Timelines(places.work / "failed").empty(), "A run that failed wrote a timeline");
    }
    {
      PipelineScoreboardTimelineTestAccess run(places, "unread");
      const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
      Check(ended.ok(), "A run whose reader published nothing did not end well: " + ended.ToString());
      Check(Timelines(places.work / "unread").empty(), "A run whose reader published nothing wrote a timeline");
    }
    {
      // Without the key the cropper posts nothing. A reading that came all the same is taken, and kept nowhere.
      PipelineScoreboardTimelineTestAccess run(places, "unkept", {false});
      Check(
          run.application.scoreboard_timeline_ == nullptr,
          "A launch without rink.scoreboard.readings.record made a recorder");
      run.Post(Reading(10));
      Check(!run.Waiting() && run.Kept() == 0, "A launch without the key left a reading on the bus, or kept it");
      const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
      Check(ended.ok(), "A run without the key did not end well: " + ended.ToString());
      Check(Timelines(places.work / "unkept").empty(), "A run without the key wrote a timeline");
    }
  }

  // The file a run writes is at most rink.scoreboard.readings.record_max_bytes, its header included. Readings
  // past that are taken like any other, dropped, and the run says how many when it ends.
  static void CheckSizeLimit(const Places& places) {
    const uint64_t limit = 1024;
    const int posted = 40;
    PipelineScoreboardTimelineTestAccess run(places, "limited", {true, limit});
    errors.clear();
    for (int reading = 0; reading < posted; ++reading) {
      run.Post(Reading(10 + reading));
      Check(!run.Waiting(), "A reading past the size limit was left on the bus");
    }
    printed.clear();
    const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
    Check(ended.ok(), "A run that met its size limit could not write its timeline: " + ended.ToString());
    const fs::path file = places.work / "limited" / "limited_scoreboard-1.jsonl";
    Check(fs::is_regular_file(file), "A run that met its size limit wrote no timeline");
    const size_t kept = Lines(file).size() - 1;
    Check(kept > 0 && kept < static_cast<size_t>(posted), "The size limit kept every reading, or none");
    std::vector<std::string> first;
    for (size_t reading = 0; reading < kept; ++reading)
      first.push_back(Reading(10 + static_cast<int>(reading)));
    run.CheckFile(file, first, 0);
    const uint64_t size = fs::file_size(file);
    Check(size <= limit, "The timeline is larger than its limit");
    Check(size + Reading(10).size() + 1 > limit, "The timeline dropped a reading that its limit had room for");
    Check(
        errors.find(
            "Scoreboard timeline: " + std::to_string(posted - kept) +
            " readings past rink.scoreboard.readings.record_max_bytes were not kept\n") != std::string::npos,
        "The run did not say how many readings its limit dropped: " + errors);
    Check(
        printed.find("Scoreboard timeline: " + std::to_string(kept) + " readings in " + file.string() + "\n") !=
            std::string::npos,
        "The run did not say how many readings it wrote: " + printed);
  }

  // A direct run numbers its timeline from 1 to 9999. It takes the last of those where only that one is free, and
  // where none is free it writes nothing and fails.
  static void CheckLastNumber(const Places& places) {
    const fs::path directory = places.work / "crowded";
    fs::create_directories(directory);
    for (int number = 1; number < 9999; ++number)
      std::ofstream(directory / ("crowded_scoreboard-" + std::to_string(number) + ".jsonl"));
    {
      PipelineScoreboardTimelineTestAccess run(places, "crowded");
      run.Post(Reading(10));
      const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
      Check(ended.ok(), "A direct run did not take the last number that was free: " + ended.ToString());
      run.CheckFile(directory / "crowded_scoreboard-9999.jsonl", {Reading(10)}, 0);
    }
    PipelineScoreboardTimelineTestAccess run(places, "crowded");
    run.Post(Reading(11));
    const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
    Check(
        ended.code() == absl::StatusCode::kResourceExhausted,
        "A direct run with no number free did not fail for that: " + ended.ToString());
    Check(Timelines(directory).size() == 9999, "A direct run with no number free wrote a timeline");
  }

  // A timeline that cannot be written is the run's failure: the run kept readings and has no file to publish.
  static void CheckWriteFailure(const Places& places) {
    fs::create_directories(places.work);
    std::ofstream(places.work / "unwritable") << "a file where the game's working output would be\n";
    PipelineScoreboardTimelineTestAccess run(places, "unwritable");
    run.Post(Reading(10));
    const absl::Status ended = run.application.finish_scoreboard_timeline(absl::OkStatus());
    Check(
        !ended.ok() && ended.message().find("unwritable_scoreboard-1.jsonl") != std::string::npos,
        "A run whose timeline could not be written did not fail by the file's name: " + ended.ToString());
  }
};

int main(int argc, char** argv) {
  // As hstream-cli's main does before anything can start a helper: a launch's cleanup proves that none is left
  // before it gives the game back.
  const absl::Status proof = hm::game_operation::EnableIsolatedChildProof();
  gst_init(&argc, &argv);
  const GPrintFunc previous = g_set_print_handler(CapturePrinted);
  const GPrintFunc previous_errors = g_set_printerr_handler(CaptureErrors);
  const auto restore = [&] {
    g_set_print_handler(previous);
    g_set_printerr_handler(previous_errors);
  };
  try {
    Check(proof.ok(), "Could not establish the launch's cleanup proof: " + proof.ToString());
    // The games, the account's settings and the working output are the test's own.
    const char* const scratch = g_getenv("TEST_TMPDIR");
    const fs::path root =
        fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("scoreboard-timeline-" + std::to_string(getpid()));
    const fs::path home = root / "home";
    const Places places{root / "games", root / "work", root / "layout.json"};
    fs::create_directories(places.games);
    fs::create_directories(home);
    std::ofstream(places.layout) << kLayout;
    Check(
        g_setenv("HM_GAME_DIR", places.games.c_str(), TRUE) &&
            g_setenv("HM_OUTPUT_WORK_DIR", places.work.c_str(), TRUE) && g_setenv("HOME", home.c_str(), TRUE) &&
            g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE) &&
            g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE),
        "Could not set the test's environment");
    g_unsetenv("HSTREAM_JOB_MANIFEST");
    PipelineScoreboardTimelineTestAccess::CheckDirectRun(places);
    PipelineScoreboardTimelineTestAccess::CheckRestart(places);
    PipelineScoreboardTimelineTestAccess::CheckManagedRun(places);
    PipelineScoreboardTimelineTestAccess::CheckRunsThatWriteNone(places);
    PipelineScoreboardTimelineTestAccess::CheckSizeLimit(places);
    PipelineScoreboardTimelineTestAccess::CheckLastNumber(places);
    PipelineScoreboardTimelineTestAccess::CheckWriteFailure(places);
    Check(
        every_error.find("Game admission cleanup") == std::string::npos,
        "A launch did not give its game back: " + every_error);
    restore();
    std::cout << "scoreboard timeline kept by the application: ok\n";
    return 0;
  } catch (const std::exception& error) {
    restore();
    std::cerr << error.what() << '\n' << printed << errors;
    return 1;
  }
}
