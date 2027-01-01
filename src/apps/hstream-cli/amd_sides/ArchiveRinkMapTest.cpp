// The game's rink map on the archives of an AMD launch (ArchiveRinkMap.h), on stand-ins: what the settings
// make of a launch, the load's two outcomes and the one record of a map that cannot be loaded, word for word
// and as the two sources that say it have it, what an output is given, and the players' half: that the
// sinks' bin asks for it as it goes from NULL to READY and once a bin, that the application's own install
// then marks the pipeline, sets the play tracker's players bit, adds its probe and puts no element into a
// branch, and that no branch of a bin this side makes has an encoder, on which that rests. No device is
// needed.
//
//   ArchiveRinkMapTest OutputRinkMap.cpp AmdPipelineApp.cpp
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include <fcntl.h>
#include <gst/gst.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "hstream/src/libs/draw_display/RinkMiniMapOptions.h"
#include "src/apps/hstream-cli/OutputRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSinks.h"
#include "src/apps/hstream-cli/amd_sides/FakeSinks.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::application::amd;
using Map = std::shared_ptr<const hm::stitching::PlaybackRinkMap>;

int failures = 0;
int checks = 0;

// How many of GLib's own complaints the test has seen: a call on no object is answered with nothing and one
// of these, so a side that asks GLib about no element is told apart from one that does not ask.
int criticals = 0;
GLogWriterOutput CountCriticals(GLogLevelFlags level, const GLogField* fields, gsize count, gpointer) {
  if (level & G_LOG_LEVEL_CRITICAL)
    ++criticals;
  return g_log_writer_default(level, fields, count, nullptr);
}

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// What a call says on the standard error.
std::string Said(const std::function<void()>& call) {
  fflush(stderr);
  const fs::path file = fs::temp_directory_path() / ("archive-rink-map-" + std::to_string(getpid()) + ".err");
  const int saved = dup(STDERR_FILENO);
  const int capture = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  dup2(capture, STDERR_FILENO);
  close(capture);
  call();
  fflush(stderr);
  dup2(saved, STDERR_FILENO);
  close(saved);
  std::ifstream in(file);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  fs::remove(file);
  return text;
}

std::string Read(const char* file) {
  std::ifstream in(file);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// A launch's resolved document as far as the map reads it.
YAML::Node Document(const std::string& map, const std::string& game = "/games/reference") {
  std::string text = "output:\n  rink-map: " + map + "\npipeline:\n  ds-playtracker:\n    private-properties:";
  text += game.empty() ? " {}\n" : "\n      rink-camera-game-directory: " + game + "\n";
  return YAML::Load(text);
}
constexpr char kOn[] = "{enable: true, size: compact, position: upper-left, pool-frames: 8}";
constexpr char kOff[] = "{enable: false, size: compact, position: upper-left, pool-frames: 8}";

// A load that counts how often it is asked, and for which game.
struct Loads {
  int asked = 0;
  fs::path game;
  absl::StatusOr<Map> answer = Map(std::make_shared<hm::stitching::PlaybackRinkMap>());
  RinkMapLoad Load() {
    return [this](const fs::path& directory) {
      ++asked;
      game = directory;
      return answer;
    };
  }
};

// The play tracker's stand-in: an element with the one property the application's install reads and sets.
struct StandInTracker {
  GstElement parent;
  guint flags;
};
struct StandInTrackerClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(StandInTracker, stand_in_tracker, GST_TYPE_ELEMENT)
void SetFlags(GObject* object, guint, const GValue* value, GParamSpec*) {
  reinterpret_cast<StandInTracker*>(object)->flags = g_value_get_uint(value);
}
void GetFlags(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_uint(value, reinterpret_cast<StandInTracker*>(object)->flags);
}
void stand_in_tracker_class_init(StandInTrackerClass* klass) {
  G_OBJECT_CLASS(klass)->set_property = SetFlags;
  G_OBJECT_CLASS(klass)->get_property = GetFlags;
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      1,
      g_param_spec_uint("preview-overlay-flags", "flags", "flags", 0, G_MAXUINT, 0, G_PARAM_READWRITE));
}
void stand_in_tracker_init(StandInTracker*) {}

// A stage's context as far as the install reads it: a pipeline, the play tracker's bin with its pad `src`
// and its element, and the sinks of one instance, made by this side's own builder for one Program archive.
struct Stage {
  std::unique_ptr<AppCtx> app = std::make_unique<AppCtx>();
  NvDsSinkSubBinConfig sinks[MAX_SINK_BINS] = {};
  GstElement* tracker = nullptr;
  GstPad* behind_the_tracker = nullptr;

  Stage() {
    app->pipeline.pipeline = gst_pipeline_new(nullptr);
    GstElement* bin = gst_bin_new("dsplaytracker_bin");
    GstElement* inside = gst_element_factory_make("identity", nullptr);
    gst_bin_add(GST_BIN(bin), inside);
    GstPad* out = gst_element_get_static_pad(inside, "src");
    gst_element_add_pad(bin, gst_ghost_pad_new("src", out));
    gst_object_unref(out);
    tracker = GST_ELEMENT(g_object_new(stand_in_tracker_get_type(), nullptr));
    gst_bin_add_many(GST_BIN(app->pipeline.pipeline), bin, tracker, nullptr);
    app->pipeline.dsplaytracker_bin.bin = bin;
    app->pipeline.dsplaytracker_bin.elem_dsplaytracker = tracker;
    behind_the_tracker = gst_element_get_static_pad(bin, "src");

    sinks[2].enable = TRUE;
    sinks[2].type = NV_DS_SINK_ENCODE_FILE;
    ArchiveSinksOutputs outputs;
    outputs.pending_events = 16;
    outputs.open_program =
        [](guint, GstElement*, ArchivePictureTaken) -> absl::StatusOr<std::unique_ptr<ArchiveOutput>> {
      return absl::InternalError("no picture comes in this test");
    };
    const absl::Status made = MakeArchiveSinks(MAX_SINK_BINS, sinks, &Sinks(), 0, std::move(outputs));
    Expect(made.ok() && Sinks().bin, "the archives' bin is made: " + std::string(made.message()));
    if (Sinks().bin)
      gst_bin_add(GST_BIN(app->pipeline.pipeline), Sinks().bin);
  }
  ~Stage() {
    gst_element_set_state(app->pipeline.pipeline, GST_STATE_NULL);
    gst_object_unref(behind_the_tracker);
    gst_object_unref(app->pipeline.pipeline);
  }

  NvDsSinkBin& Sinks() {
    return app->pipeline.instance_bins[0].sink_bin;
  }
  guint Flags() const {
    guint flags = 0;
    g_object_get(tracker, "preview-overlay-flags", &flags, nullptr);
    return flags;
  }
  bool Marked() const {
    return g_object_get_data(G_OBJECT(app->pipeline.pipeline), "hstream-output-rink-map") != nullptr;
  }
  int Probes() const {
    return GST_PAD_CAST(behind_the_tracker)->num_probes;
  }
  // How many elements the sinks' bin holds, through every branch.
  int Elements() {
    int count = 0;
    GstIterator* children = gst_bin_iterate_recurse(GST_BIN(Sinks().bin));
    GValue item = G_VALUE_INIT;
    while (gst_iterator_next(children, &item) == GST_ITERATOR_OK) {
      ++count;
      g_value_reset(&item);
    }
    g_value_unset(&item);
    gst_iterator_free(children);
    return count;
  }
  bool Goes(GstState state) {
    return gst_element_set_state(app->pipeline.pipeline, state) != GST_STATE_CHANGE_FAILURE;
  }
  // The errors on the pipeline's bus, as their words.
  std::vector<std::string> Errors() {
    std::vector<std::string> errors;
    GstBus* bus = gst_element_get_bus(app->pipeline.pipeline);
    while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
      GError* error = nullptr;
      gst_message_parse_error(message, &error, nullptr);
      errors.push_back(error ? error->message : "");
      g_clear_error(&error);
      gst_message_unref(message);
    }
    gst_object_unref(bus);
    return errors;
  }
};

std::shared_ptr<const ArchiveRinkMap> Loaded(const std::string& settings = kOn) {
  Loads loads;
  auto map = LoadArchiveRinkMap(Document(settings), loads.Load());
  return map.ok() ? *map : nullptr;
}

void TheLoad() {
  // Off: nothing is loaded and nothing is said.
  {
    Loads loads;
    absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> map = absl::UnknownError("not asked");
    const std::string said = Said([&] { map = LoadArchiveRinkMap(Document(kOff), loads.Load()); });
    Expect(map.ok() && *map && !(*map)->map && !(*map)->settings.enabled, "a launch without the map has none");
    Expect(loads.asked == 0, "a launch without the map loads none");
    Expect(said.empty(), "a launch without the map says nothing: " + said);
    Expect(!RinkMapOfAnOutput(map.ok() ? *map : nullptr), "an output of a launch without the map is given none");
  }
  // On: one load, of the game the document names for the play tracker's map.
  {
    Loads loads;
    absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> map = absl::UnknownError("not asked");
    const std::string said = Said([&] { map = LoadArchiveRinkMap(Document(kOn), loads.Load()); });
    Expect(map.ok() && *map && (*map)->map == *loads.answer, "the map that was loaded is the launch's");
    Expect(map.ok() && (*map)->settings.enabled && (*map)->settings.pool_frames == 8, "with its settings");
    Expect(loads.asked == 1, "the map is loaded once, not " + std::to_string(loads.asked) + " times");
    Expect(loads.game == "/games/reference", "from the game the document names: " + loads.game.string());
    Expect(said.empty(), "a map that loads says nothing: " + said);
    // What an output is given: the map, at the settings' size and place, for no preview.
    const auto drawn = RinkMapOfAnOutput(map.ok() ? *map : nullptr);
    Expect(drawn.has_value(), "an output is given the map");
    if (drawn) {
      Expect(drawn->map == *loads.answer, "the output's map is the one that was loaded");
      Expect(
          drawn->options.size == hm::draw_display::RinkMiniMapOptions::Size::kCompact &&
              drawn->options.position == hm::draw_display::RinkMiniMapOptions::Position::kUpperLeft,
          "at the settings' size and place");
      Expect(!drawn->options.home_is_dark, "with no side named, as the launcher hands it");
      Expect(!drawn->preview_run && drawn->preview_channel == "program", "and for no preview");
    }
  }
  // A map that cannot be loaded: one line, in the words both sources have, and the launch goes on without.
  {
    Loads loads;
    loads.answer = absl::FailedPreconditionError("Save a reviewed rink map before using rink-aware framing");
    absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> map = absl::UnknownError("not asked");
    const std::string said = Said([&] { map = LoadArchiveRinkMap(Document(kOn), loads.Load()); });
    Expect(map.ok() && *map && !(*map)->map, "a map that cannot be loaded is no error and no map");
    Expect(map.ok() && (*map)->settings.enabled, "its settings stay");
    Expect(
        said ==
            "HSTREAM_OUTPUT_RINK_MAP status=unavailable message=FAILED_PRECONDITION: Save a reviewed rink map before "
            "using rink-aware framing\n",
        "the record of a map that cannot be loaded: " + said);
    Expect(loads.asked == 1, "it is asked for once");
    Expect(!RinkMapOfAnOutput(map.ok() ? *map : nullptr), "an output is given none");
  }
  // A load that answers with nothing is said the same way.
  {
    Loads loads;
    loads.answer = Map();
    absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> map = absl::UnknownError("not asked");
    const std::string said = Said([&] { map = LoadArchiveRinkMap(Document(kOn), loads.Load()); });
    Expect(map.ok() && *map && !(*map)->map, "a load that gives nothing gives no map");
    Expect(
        said == "HSTREAM_OUTPUT_RINK_MAP status=unavailable message=The game's rink map was loaded as nothing\n",
        "and says so: " + said);
  }
  // A document that names no game: nothing to load from.
  {
    Loads loads;
    absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> map = absl::UnknownError("not asked");
    const std::string said = Said([&] { map = LoadArchiveRinkMap(Document(kOn, ""), loads.Load()); });
    Expect(map.ok() && *map && !(*map)->map && loads.asked == 0, "a document that names no game loads nothing");
    Expect(
        said ==
            "HSTREAM_OUTPUT_RINK_MAP status=unavailable message=The launch's settings name no game directory for "
            "its rink map\n",
        "and says so: " + said);
    Expect(!RinkMapGameDirectory(YAML::Load("pipeline: 3")), "a pipeline that is no map names no game");
    Expect(!RinkMapGameDirectory(YAML::Node()), "an empty document names no game");
    const std::string settings = "pipeline: {ds-playtracker: {private-properties: {rink-camera-game-directory: ";
    Expect(!RinkMapGameDirectory(YAML::Load(settings + "''}}}")), "a name of no letter names no game");
    Expect(
        !RinkMapGameDirectory(YAML::Load(settings + "[/games/reference]}}}")), "a list in the name's place names none");
    Expect(!RinkMapGameDirectory(YAML::Load(settings + "{a: /games/reference}}}}")), "nor does a map");
    Expect(!RinkMapGameDirectory(YAML::Load(settings + "~}}}")), "nor a null");
    Expect(
        RinkMapGameDirectory(Document(kOn)) == fs::path("/games/reference"), "the game is the play tracker's own key");
    // The stitcher's key, the directory of the saved calibration, which the configurator writes for every
    // stage: the game of a stage whose play tracker names none, the panorama's (the stitched-only job, unit
    // 31g), and the game where both name one, whatever a layer left in the play tracker's. A stitcher's key
    // that is no name names none, and the play tracker's is asked then.
    const auto stitched = [](const std::string& tracker, const std::string& stitcher) {
      return YAML::Load(
          "pipeline: {ds-playtracker: {enable: 0, private-properties: {" + tracker + "}}, hmstitcher: {" + stitcher +
          "}}");
    };
    Expect(
        RinkMapGameDirectory(stitched("", "config-file: /games/panorama")) == fs::path("/games/panorama"),
        "a play tracker that names no game: the stitcher's");
    Expect(
        RinkMapGameDirectory(YAML::Load("pipeline: {hmstitcher: {config-file: /games/panorama}}")) ==
            fs::path("/games/panorama"),
        "no play tracker at all: the stitcher's");
    Expect(
        RinkMapGameDirectory(stitched("rink-camera-game-directory: /games/panorama", "config-file: /games/panorama")) ==
            fs::path("/games/panorama"),
        "both name one directory: that one");
    Expect(
        RinkMapGameDirectory(stitched("rink-camera-game-directory: /elsewhere", "config-file: /games/panorama")) ==
            fs::path("/games/panorama"),
        "a play tracker's key that a layer left on a stage whose play tracker is off: the stitcher's");
    Expect(
        RinkMapGameDirectory(stitched("rink-camera-game-directory: ''", "config-file: /games/panorama")) ==
            fs::path("/games/panorama"),
        "a play tracker's name of no letter: the stitcher's");
    Expect(
        RinkMapGameDirectory(stitched("rink-camera-game-directory: /games/reference", "config-file: ''")) ==
            fs::path("/games/reference"),
        "a stitcher's name of no letter: the play tracker's");
    for (const char* none :
         {"config-file: ''", "config-file: [/games/panorama]", "config-file: {a: b}", "config-file: ~", ""})
      Expect(
          !RinkMapGameDirectory(stitched("", none)),
          std::string("a stitcher's key that is no name names no game: ") + none);
    Expect(!RinkMapGameDirectory(YAML::Load("pipeline: {hmstitcher: 3}")), "nor does a stitcher that is no map");
    // The load takes the stitcher's game as it takes the play tracker's.
    {
      Loads panorama;
      YAML::Node document = stitched("", "config-file: /games/panorama");
      document["output"]["rink-map"] = YAML::Load(kOn);
      absl::StatusOr<std::shared_ptr<const ArchiveRinkMap>> loaded = absl::UnknownError("not asked");
      const std::string quiet = Said([&] { loaded = LoadArchiveRinkMap(document, panorama.Load()); });
      Expect(
          loaded.ok() && *loaded && (*loaded)->map && panorama.asked == 1 &&
              panorama.game == fs::path("/games/panorama") && quiet.empty(),
          "the map of a stage whose stitcher alone names the game is loaded from that game, once: " + quiet);
    }
  }
  // Settings that do not resolve are the resolver's to say.
  {
    Loads loads;
    const auto missing = LoadArchiveRinkMap(YAML::Load("output: {}"), loads.Load());
    Expect(
        !missing.ok() && missing.status().message().find("Missing or invalid output.rink-map settings") == 0,
        "settings that are not there: " + std::string(missing.status().message()));
    const auto wrong =
        LoadArchiveRinkMap(Document("{enable: true, size: vast, position: upper-left, pool-frames: 8}"), loads.Load());
    Expect(
        !wrong.ok() && wrong.status().message() == "Invalid output.rink-map size, position or pool-frames (2..32)",
        "a size that is none: " + std::string(wrong.status().message()));
    Expect(loads.asked == 0, "nothing is loaded for settings that do not resolve");
  }
  Expect(!RinkMapOfAnOutput(nullptr), "no launch's map is no output's");
}

void TheWords(const char* shared, const char* launcher) {
  // The one string of the shared file that is written in a side: the format both sources say it with.
  std::string format = kRinkMapUnavailable;
  Expect(!format.empty() && format.back() == '\n', "the record ends its line");
  format.pop_back();
  const std::string literal = "\"" + format + "\\n\"";
  Expect(Read(shared).find(literal) != std::string::npos, std::string("the shared source says ") + literal);
  Expect(Read(launcher).find(literal) != std::string::npos, std::string("the launcher says ") + literal);
}

void NoEncoder() {
  // No branch of a bin this side makes has an encoder, a converter or a demux in the application's record:
  // with none the application's install puts no element anywhere.
  Stage stage;
  bool none = true;
  int branches = 0;
  for (const NvDsSinkBinSubBin& branch : stage.Sinks().sub_bins) {
    none = none && !branch.encoder && !branch.transform && !branch.batch_demux;
    branches += branch.bin != nullptr;
  }
  Expect(none, "no branch of the archives' bin has an encoder, a converter or a demux");
  Expect(branches == 1, "and the bin has its branch");
  NvDsSinkBin discards{};
  NvDsSinkSubBinConfig configs[1] = {};
  configs[0].enable = TRUE;
  configs[0].type = NV_DS_SINK_FAKE;
  const absl::Status made = MakeFakeSinks(1, configs, &discards, 0);
  Expect(made.ok() && discards.bin, "the bin of a sink that discards is made: " + std::string(made.message()));
  none = true;
  for (const NvDsSinkBinSubBin& branch : discards.sub_bins)
    none = none && !branch.encoder && !branch.transform && !branch.batch_demux;
  Expect(none, "no branch of the bin of a sink that discards has one either");
  if (discards.bin)
    gst_object_unref(gst_object_ref_sink(discards.bin));
}

void TheInstall() {
  const auto map = Loaded();
  Expect(map && map->map, "a loaded map for the install");
  // A bin that keeps no map goes up and installs nothing.
  {
    Stage stage;
    Expect(stage.Goes(GST_STATE_READY), "a bin without a map goes up");
    Expect(!stage.Marked() && stage.Flags() == 0 && stage.Probes() == 0, "and nothing is installed");
    Expect(!ArchiveRinkMapOf(stage.Sinks().bin), "it keeps no map");
    Expect(InstallArchiveRinkMap(stage.Sinks().bin), "asked again by hand it has nothing to install");
  }
  // A map that could not be loaded is not kept: nothing is installed for it.
  {
    Stage stage;
    int asked = 0;
    const bool kept = KeepArchiveRinkMap(stage.Sinks().bin, Loaded(kOff), 0, [&](const hm::rink_map::Configuration&) {
      ++asked;
      return absl::OkStatus();
    });
    Expect(!kept, "a launch whose map is off keeps none");
    const int complaints = criticals;
    Expect(!KeepArchiveRinkMap(nullptr, map, 0, {}), "no element keeps no map");
    Expect(criticals == complaints, "and nothing is asked of no element");
    Expect(!KeepArchiveRinkMap(stage.Sinks().bin, nullptr, 0, {}), "nor is no launch's map kept");
    Expect(stage.Goes(GST_STATE_READY) && asked == 0, "a launch without a map installs nothing");
    Expect(!ArchiveRinkMapOf(stage.Sinks().bin), "and keeps none");
  }
  // The application's own install, asked by the bin as it goes up: the pipeline's mark, the play tracker's
  // players bit, one probe behind the play tracker, and no element in any branch.
  {
    Stage stage;
    AppCtx* const app = stage.app.get();
    int asked = 0;
    hm::rink_map::Configuration given{};
    const bool kept =
        KeepArchiveRinkMap(stage.Sinks().bin, map, 3, [&, app](const hm::rink_map::Configuration& configuration) {
          ++asked;
          given = configuration;
          return hm::InstallOutputRinkMap(*app, configuration);
        });
    Expect(kept, "a launch's map is kept with its sinks' bin");
    Expect(ArchiveRinkMapOf(stage.Sinks().bin) == map->map, "the bin keeps the launch's map for whoever draws it too");
    Expect(asked == 0 && !stage.Marked(), "nothing is installed before the bin goes up");
    const int elements = stage.Elements();
    g_object_set(stage.tracker, "preview-overlay-flags", 4u, nullptr);
    Expect(stage.Goes(GST_STATE_READY), "the bin goes up");
    Expect(asked == 1, "the install is asked for as the bin goes up");
    Expect(given.map == map->map && given.device == 3 && given.settings.enabled, "with the map and the device");
    Expect(stage.Marked(), "the pipeline is marked for the application's lines");
    Expect(stage.Flags() == 5u, "the play tracker's players bit is set beside what it had");
    Expect(stage.Probes() == 1, "one probe stands behind the play tracker");
    Expect(stage.Elements() == elements, "no element is put into a branch");
    Expect(stage.Errors().empty(), "and nothing is an error");
    // Once a bin: down and up again, and asked by hand, nothing more is installed.
    Expect(stage.Goes(GST_STATE_NULL) && stage.Goes(GST_STATE_READY), "the bin goes down and up again");
    Expect(asked == 1 && stage.Probes() == 1, "a bin that goes up again installs nothing more");
    Expect(InstallArchiveRinkMap(stage.Sinks().bin) && asked == 1 && stage.Probes() == 1, "nor asked by hand");
    Expect(stage.Elements() == elements, "and still no element");
  }
  // An install that fails: the bin does not go up, the failure is its error, and nothing is marked.
  {
    Stage stage;
    int asked = 0;
    KeepArchiveRinkMap(stage.Sinks().bin, map, 0, [&](const hm::rink_map::Configuration&) {
      ++asked;
      return absl::InternalError("Cannot find rink-map snapshot pad");
    });
    Expect(!stage.Goes(GST_STATE_READY), "a bin whose install fails does not go up");
    const auto errors = stage.Errors();
    Expect(
        errors.size() == 1 &&
            errors[0] == "The rink map's players could not be installed: Cannot find rink-map snapshot pad",
        "the failure is the bin's error, once: " + (errors.empty() ? std::string("none") : errors[0]));
    Expect(asked == 1, "asked once");
    Expect(!InstallArchiveRinkMap(stage.Sinks().bin) && asked == 2, "a failed install is not marked as made");
    stage.Errors();
  }
  // A map kept without an install is a failure by name, not a call of nothing.
  {
    Stage stage;
    KeepArchiveRinkMap(stage.Sinks().bin, map, 0, {});
    Expect(!InstallArchiveRinkMap(stage.Sinks().bin), "a map kept without its install is not installed");
    const auto errors = stage.Errors();
    Expect(
        errors.size() == 1 &&
            errors[0] == "The rink map's players could not be installed: The rink map was kept without its install",
        "and says so: " + (errors.empty() ? std::string("none") : errors[0]));
  }
  // The application's install outside a stage: no context holds the address.
  {
    Stage stage;
    const absl::Status outside = TheRinkMapInstall(&stage.Sinks())({map->settings, map->map, 0});
    Expect(
        absl::IsFailedPrecondition(outside) &&
            outside.message() == "The rink map's players were asked for outside the pipeline of a stage",
        "the application's install outside a stage: " + std::string(outside.message()));
    Expect(!stage.Marked(), "and nothing is marked");
  }
  const int complaints = criticals;
  Expect(InstallArchiveRinkMap(nullptr), "no element has nothing to install");
  Expect(!ArchiveRinkMapOf(nullptr), "and keeps no map");
  Expect(criticals == complaints, "and neither asks GLib about no element");
}
} // namespace

int main(int argc, char* argv[]) {
  g_log_set_writer_func(CountCriticals, nullptr, nullptr);
  gst_init(&argc, &argv);
  if (argc != 3) {
    std::cerr << "ArchiveRinkMapTest OutputRinkMap.cpp AmdPipelineApp.cpp" << std::endl;
    return 2;
  }
  TheLoad();
  TheWords(argv[1], argv[2]);
  NoEncoder();
  TheInstall();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
