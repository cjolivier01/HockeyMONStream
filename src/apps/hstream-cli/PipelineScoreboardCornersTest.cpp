// The scoreboard corners the application gives a running stitcher, which a stitcher that tones
// the panorama leaves untoned: the corners of every selection the cropper commits, the first of
// a run that started without corners among them, and the corners a command gives the cropper.
// Only in a run in which the configurator would have given the stitcher saved corners at launch;
// recorded so that a rebuilt stitcher is given them again; and no command names the stitcher's
// own corners. Corners selected under an output epoch that carries its own are that epoch's too.
// A rebuilt stitcher is given its epoch ahead of its corners, and the corners an epoch carries as
// its own take the place of the recorded ones.
//
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"

#include <opencv2/imgcodecs.hpp>
#include <tiffio.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace hm {
// What the configurator decides at launch, set here in its place: the decision has its own test.
struct ConfiguratorTestAccess {
  static void SetStitcherLeavesScoreboardUntoned(Configurator* configurator, bool value) {
    configurator->scoreboard_readings_enabled_ = true;
    configurator->stitcher_leaves_scoreboard_untoned_ = value;
  }
};
} // namespace hm

namespace {
namespace fs = std::filesystem;

void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}

std::string printed;
void Capture(const gchar* text) {
  printed += text;
}

// A stand-in for the stitcher and for the cropper: the properties the application reads and
// writes on them, and a list of what it wrote.
struct CornersElement {
  GstElement parent;
  gchar* ungraded;
  gchar* perspective;
  gchar* epoch;
  gboolean accepted;
  gboolean refuse;
  std::vector<std::string>* writes;
};
struct CornersElementClass {
  GstElementClass parent;
};
enum Property { kNone, kUngraded, kPerspective, kEpoch, kAccepted };
G_DEFINE_TYPE(CornersElement, corners_element, GST_TYPE_ELEMENT)

void Set(GObject* object, guint property, const GValue* value, GParamSpec* spec) {
  auto* element = reinterpret_cast<CornersElement*>(object);
  gchar** field = property == kUngraded ? &element->ungraded
      : property == kPerspective        ? &element->perspective
                                        : &element->epoch;
  const gchar* text = g_value_get_string(value);
  element->writes->push_back(std::string(spec->name) + "=" + (text ? text : ""));
  // As the stitcher's element does: a value its stitcher refuses is not kept.
  element->accepted = !(property == kUngraded && element->refuse);
  if (!element->accepted)
    return;
  g_free(*field);
  *field = g_value_dup_string(value);
}
void Get(GObject* object, guint property, GValue* value, GParamSpec*) {
  auto* element = reinterpret_cast<CornersElement*>(object);
  if (property == kAccepted)
    g_value_set_boolean(value, element->accepted);
  else
    g_value_set_string(
        value,
        property == kUngraded          ? element->ungraded
            : property == kPerspective ? element->perspective
                                       : element->epoch);
}
void Finalize(GObject* object) {
  auto* element = reinterpret_cast<CornersElement*>(object);
  g_free(element->ungraded);
  g_free(element->perspective);
  g_free(element->epoch);
  delete element->writes;
  G_OBJECT_CLASS(corners_element_parent_class)->finalize(object);
}
void corners_element_class_init(CornersElementClass* type) {
  auto* object = G_OBJECT_CLASS(type);
  object->set_property = Set;
  object->get_property = Get;
  object->finalize = Finalize;
  const auto flags = GParamFlags(G_PARAM_READWRITE | GST_PARAM_MUTABLE_PLAYING);
  g_object_class_install_property(
      object, kUngraded, g_param_spec_string("scoreboard-ungraded-polygon", "Ungraded", "Ungraded", nullptr, flags));
  g_object_class_install_property(
      object,
      kPerspective,
      g_param_spec_string("scoreboard-perspective-polygon", "Perspective", "Perspective", nullptr, flags));
  g_object_class_install_property(
      object, kEpoch, g_param_spec_string("stitched-output-epoch", "Epoch", "Epoch", nullptr, flags));
  g_object_class_install_property(
      object, kAccepted, g_param_spec_boolean("last-property-set-ok", "Accepted", "Accepted", TRUE, G_PARAM_READABLE));
}
void corners_element_init(CornersElement* element) {
  element->accepted = TRUE;
  element->writes = new std::vector<std::string>();
}

bool WriteMappingTiff(const fs::path& path, uint32_t width, uint32_t height, float x_position) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  if (!tiff)
    return false;
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, height);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, x_position);
  TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
  const std::vector<uint8_t> row(width, 0);
  bool ok = true;
  for (uint32_t y = 0; y < height; ++y)
    ok = ok && TIFFWriteScanline(tiff, const_cast<uint8_t*>(row.data()), y, 0) >= 0;
  TIFFClose(tiff);
  return ok;
}

// The stitching artifacts of a calibrated game, small: two cameras side by side on a canvas 96 wide.
void WriteCalibration(const fs::path& state) {
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    std::ofstream(state / name, std::ios::binary) << name << '\n';
  Check(
      WriteMappingTiff(state / "mapping_0000.tif", 64, 32, 0.0f) &&
          WriteMappingTiff(state / "mapping_0001.tif", 64, 32, 32.0f),
      "Could not write the camera placements");
  const cv::Mat remap(32, 64, CV_16U, cv::Scalar(0));
  for (const char* name : {"mapping_0000_x.tif", "mapping_0000_y.tif", "mapping_0001_x.tif", "mapping_0001_y.tif"})
    Check(cv::imwrite((state / name).string(), remap), "Could not write a coordinate map");
  cv::Mat seam(32, 96, CV_8U, cv::Scalar(0));
  seam.colRange(48, seam.cols).setTo(255);
  Check(cv::imwrite((state / "seam_file.png").string(), seam), "Could not write the seam");
}

const char* const kSelected = "40.000000,6.000000,90.000000,6.000000,90.000000,22.000000,40.000000,22.000000";
const char* const kOff = "0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000";
const char* const kStitcherProperty = "scoreboard-ungraded-polygon";
} // namespace

struct PipelineScoreboardCornersTestAccess {
  // What a run starts with: whether its stitcher is one the configurator gives corners, and the
  // corners the game has saved, if any.
  struct Run {
    bool stitcher_leaves_scoreboard_untoned = true;
    const char* saved_corners = nullptr;
  };

  PipelineApplication application;
  std::shared_ptr<HmApp> context;
  fs::path game;
  std::string hugin_generation, output_generation;
  GstElement* pipeline{nullptr};
  CornersElement* cropper{nullptr};
  CornersElement* stitcher{nullptr};

  PipelineScoreboardCornersTestAccess(const fs::path& games, const std::string& name, const Run& run) {
    game = games / name;
    const fs::path state = game / "_hockeymon";
    fs::create_directories(state);
    WriteCalibration(state);
    {
      auto lock = hm::stitching::HuginProject::RecoverAndLock(game);
      Check(lock.ok(), "Could not lock the calibration: " + lock.status().ToString());
      const auto hugin = hm::stitching::HuginProject::GenerationId(game, **lock);
      Check(hugin.ok(), "Could not identify the calibration: " + hugin.status().ToString());
      hugin_generation = *hugin;
    }
    output_generation = OutputGeneration(0.0);
    Save(run.saved_corners, output_generation);

    context = std::make_shared<HmApp>(name, "", 0);
    const absl::Status loaded = context->load_config();
    Check(loaded.ok(), "Could not load the game's configuration: " + loaded.ToString());
    // The two things the application asks the configurator: the game the stitcher reads, and
    // whether this run's stitcher leaves the scoreboard untoned.
    Check(
        context->configurator().apply_config_item("pipeline.hmstitcher.config-file", game.string()).ok(),
        "Could not name the stitcher's game");
    hm::ConfiguratorTestAccess::SetStitcherLeavesScoreboardUntoned(
        &context->configurator(), run.stitcher_leaves_scoreboard_untoned);
    application.stage_app_contexts_[0] = {context};
    application.inspector_topology_generation_ = 1;
    BuildGraph();
  }
  ~PipelineScoreboardCornersTestAccess() {
    context->pipeline.pipeline = nullptr;
    if (pipeline)
      gst_object_unref(pipeline);
  }

  // The stitched output of this calibration at a rotation, as a frame names it.
  std::string OutputGeneration(double rotation) const {
    const auto generation = hm::stitching::stitched_output_generation_id(hugin_generation, rotation, 96, 32);
    Check(generation.ok(), "Could not name the stitched output");
    return *generation;
  }

  // Writes the game's saved configuration as the scoreboard selector leaves it: the corners, or
  // none, for a stitched output.
  void Save(const char* corners, const std::string& generation) {
    YAML::Node config(YAML::NodeType::Map);
    config["rink"]["stitched_output_generation"] = generation;
    if (corners)
      config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load(corners);
    std::ofstream(game / "_hockeymon/config.yaml") << config << '\n';
  }

  // A graph as a launch or a rebuild leaves it: a new stitcher and a new cropper, at a rotation.
  void BuildGraph(double rotation = 0.0, const std::string& authorization = {}) {
    GstElement* replacement = gst_pipeline_new(nullptr);
    cropper =
        reinterpret_cast<CornersElement*>(g_object_new(corners_element_get_type(), "name", "playcropper0", nullptr));
    stitcher =
        reinterpret_cast<CornersElement*>(g_object_new(corners_element_get_type(), "name", "hmstitcher0", nullptr));
    stitcher->epoch = g_strdup(hm::stitching::serialize_live_output_epoch({rotation, authorization, {}}).c_str());
    gst_bin_add_many(GST_BIN(replacement), GST_ELEMENT(cropper), GST_ELEMENT(stitcher), nullptr);
    context->pipeline.pipeline = replacement;
    context->pipeline.hmstitcher_bin.elem_hmstitcher = GST_ELEMENT(stitcher);
    context->pipeline.common_elements.hmplaycropper_bin.playcropper = GST_ELEMENT(cropper);
    if (pipeline)
      gst_object_unref(pipeline);
    pipeline = replacement;
  }

  // The cropper's receipt for a selection it committed on a frame, kept as the bus keeps it.
  void Selected(const char* polygon, const std::string& generation, const char* authorization = "") {
    GstMessage* message = gst_message_new_element(
        GST_OBJECT(cropper),
        gst_structure_new(
            "hstream-scoreboard-selected",
            "polygon",
            G_TYPE_STRING,
            polygon,
            "output-generation",
            G_TYPE_STRING,
            generation.c_str(),
            "authorization-id",
            G_TYPE_STRING,
            authorization,
            nullptr));
    {
      std::lock_guard<std::mutex> lock(context->scoreboard_selection_mu);
      context->pending_scoreboard_selection = std::shared_ptr<GstMessage>(gst_message_ref(message), gst_message_unref);
    }
    application.handle_element_message(context.get(), message);
    gst_message_unref(message);
  }

  // The end, or the start, of a selection phase as an element reports it.
  void SelectionPhase(bool active, CornersElement* source = nullptr) {
    GstMessage* message = gst_message_new_element(
        GST_OBJECT(source ? source : cropper),
        gst_structure_new("hstream-operator-selection-phase", "active", G_TYPE_BOOLEAN, active, nullptr));
    application.handle_element_message(context.get(), message);
    gst_message_unref(message);
  }

  // What the application has recorded for the stitcher's corners, or nothing.
  std::optional<std::string> Recorded(const char* element = "hmstitcher0", const char* property = kStitcherProperty) {
    for (const auto& assignment : application.runtime_property_overrides_)
      if (assignment.element_name == element && assignment.property_name == property)
        return assignment.value;
    return std::nullopt;
  }

  // Whether the stitcher was given exactly these corners, once, and has them recorded.
  bool Given(const std::string& corners) {
    return *stitcher->writes == std::vector<std::string>{std::string(kStitcherProperty) + "=" + corners} &&
        Recorded() == corners;
  }
  // Whether the stitcher was given nothing and nothing is recorded for it.
  bool Untouched() {
    return stitcher->writes->empty() && !Recorded();
  }

  // A selection the cropper committed during the run reaches the stitcher, is recorded, and a
  // rebuilt stitcher is given it again.
  static void CheckCommittedSelection(const fs::path& games) {
    PipelineScoreboardCornersTestAccess run(games, "committed", {true, "[[1, 2], [30, 2], [30, 20], [1, 20]]"});
    printed.clear();
    run.Selected(kSelected, run.output_generation);
    Check(
        printed.find("HSTREAM_SCOREBOARD_SELECTION status=committed") != std::string::npos,
        "The committed selection was not accepted");
    Check(run.Given(kSelected), "The stitcher was not given the corners the cropper committed");
    Check(
        run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string(kSelected),
        "The cropper's own corners were not recorded");
    // The end of the same phase adds nothing: the run started with corners.
    run.SelectionPhase(false);
    Check(run.Given(kSelected), "The end of a selection the cropper was asked for gave the stitcher corners again");

    // The corners are no command's to give: the stitcher keeps what it has and so does the record.
    Check(
        !run.application.handle_runtime_command_line(
            "set-property hmstitcher0 scoreboard-ungraded-polygon=9,9,9,9,9,9,9,9"),
        "A command gave the stitcher scoreboard corners");
    Check(run.Given(kSelected), "A refused command changed the stitcher's corners or their record");

    // A rebuild: the new stitcher and the new cropper are each given what was recorded.
    run.application.begin_pipeline_recreation();
    run.BuildGraph();
    Check(run.application.reapply_runtime_properties(), "The recorded corners did not replay after a rebuild");
    run.application.end_pipeline_recreation(true);
    Check(run.Given(kSelected), "A rebuilt stitcher was not given the recorded corners");
    Check(
        *run.cropper->writes == std::vector<std::string>{std::string("scoreboard-perspective-polygon=") + kSelected},
        "A rebuilt cropper was not given its recorded corners");

    // Switching the scoreboard off takes the stitcher's corners away: it is given eight zeros.
    run.stitcher->writes->clear();
    run.Selected(kOff, run.output_generation);
    Check(run.Given(kOff), "The stitcher was not told that the scoreboard was switched off");

    // A command that moves the cropper's corners moves the stitcher's with them, alone or as one
    // of a command's several properties.
    const std::string property = "playcropper0 scoreboard-perspective-polygon=";
    for (const auto& [command, corners] :
         {std::pair{"set-property ", "42,6,92,6,92,22,42,22"}, std::pair{"set-properties ", "44,6,94,6,94,22,44,22"}}) {
      run.stitcher->writes->clear();
      Check(
          run.application.handle_runtime_command_line(command + property + corners),
          std::string("A command was not allowed to move the cropper's corners: ") + command);
      Check(
          run.Given(corners) && run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string(corners),
          std::string("The stitcher did not follow the corners a command gave the cropper: ") + command);
    }
    // A rebuild gives each element what was recorded for it, the stitcher once.
    run.application.begin_pipeline_recreation();
    run.BuildGraph();
    Check(run.application.reapply_runtime_properties(), "The commands' corners did not replay after a rebuild");
    run.application.end_pipeline_recreation(true);
    Check(run.Given("44,6,94,6,94,22,44,22"), "A rebuilt stitcher was not given a command's corners once");
  }

  // A selection that completes while the graph is torn down for a rebuild has no stitcher to
  // give: it is recorded for the one the rebuild creates.
  static void CheckSelectionDuringTeardown(const fs::path& games) {
    PipelineScoreboardCornersTestAccess run(games, "teardown", {true, "[[1, 2], [30, 2], [30, 20], [1, 20]]"});
    GstMessage* message = gst_message_new_element(
        GST_OBJECT(run.cropper),
        gst_structure_new(
            "hstream-scoreboard-selected",
            "polygon",
            G_TYPE_STRING,
            kSelected,
            "output-generation",
            G_TYPE_STRING,
            run.output_generation.c_str(),
            "authorization-id",
            G_TYPE_STRING,
            "",
            nullptr));
    run.context->pending_scoreboard_selection = std::shared_ptr<GstMessage>(message, gst_message_unref);
    const std::string epoch = run.stitcher->epoch;
    GstElement* retiring = GST_ELEMENT(gst_object_ref(run.cropper));
    // As destroy_pipeline leaves the context: no element of the old graph.
    run.context->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr;
    run.context->pipeline.common_elements.hmplaycropper_bin.playcropper = nullptr;
    run.application.remember_scoreboard_selection(run.context.get(), GST_OBJECT(retiring), epoch);
    gst_object_unref(retiring);
    Check(
        run.stitcher->writes->empty() && run.Recorded() == std::string(kSelected),
        "A selection committed during teardown was not recorded for the next stitcher");
    // For a stitcher that was torn down the answer is no: no element took the corners, and there is
    // none to give an output epoch with them.
    Check(
        !run.application.give_stitcher_scoreboard_corners(run.context.get(), kSelected) &&
            run.stitcher->writes->empty() && run.Recorded() == std::string(kSelected),
        "A stitcher that was torn down was said to have taken the scoreboard corners");
    run.BuildGraph();
    Check(run.application.reapply_runtime_properties(), "The recorded corners did not replay after the teardown");
    Check(run.Given(kSelected), "The stitcher built after the teardown was not given the recorded corners");
  }

  // The stitcher is given nothing where the launch would have given it nothing, where the
  // selection is not accepted, and nothing is recorded for a stitcher that refused the corners.
  static void CheckSelectionsNotGiven(const fs::path& games) {
    const char* const saved = "[[1, 2], [30, 2], [30, 20], [1, 20]]";
    {
      // An 8-bit stitch, a run without a reading layout, or a board read from its own camera.
      PipelineScoreboardCornersTestAccess run(games, "toned-by-cropper", {false, saved});
      run.Selected(kSelected, run.output_generation);
      Check(
          run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string(kSelected),
          "The cropper's corners were not recorded in a run whose stitcher takes none");
      Check(run.Untouched(), "A stitcher that the launch gives no corners was given the selected ones");
      Check(
          run.application.handle_runtime_command_line(
              "set-property playcropper0 scoreboard-perspective-polygon=42,6,92,6,92,22,42,22") &&
              run.application.handle_runtime_command_line(
                  "set-properties playcropper0 scoreboard-perspective-polygon=44,6,94,6,94,22,44,22"),
          "A command was not allowed to move the cropper's corners in a run whose stitcher takes none");
      Check(run.Untouched(), "A stitcher that the launch gives no corners was given a command's");
    }
    {
      // A selection made on a frame of another stitched output is not accepted at all.
      PipelineScoreboardCornersTestAccess run(games, "other-output", {true, saved});
      run.Selected(kSelected, run.OutputGeneration(2.0));
      Check(
          run.Untouched() && !run.Recorded("playcropper0", "scoreboard-perspective-polygon"),
          "A selection made on another stitched output reached the stitcher");
      // Nor is one made under an authorization that is no longer the stitcher's.
      run.Selected(kSelected, run.output_generation, "superseded");
      Check(run.Untouched(), "A selection made under a superseded authorization reached the stitcher");
    }
    {
      // A replay that the stitcher refuses fails the rebuild, so refused corners are not recorded.
      PipelineScoreboardCornersTestAccess run(games, "refused", {true, saved});
      run.stitcher->refuse = TRUE;
      run.Selected(kSelected, run.output_generation);
      Check(
          run.stitcher->writes->size() == 1 && !run.Recorded(),
          "Corners the stitcher refused were recorded for its successor");
    }
  }

  // A live rotation gives the stitcher an epoch that carries scoreboard corners of its own, none for
  // a turned output, and the stitcher puts an epoch's corners before the ones it is given. Corners
  // selected on the turned output are therefore given to the running stitcher twice: as corners,
  // and as the corners of its epoch, which keeps its rotation and its authorization. The record a
  // rebuilt stitcher is given says the same.
  static void CheckSelectionOnTurnedOutput(const fs::path& games) {
    const char* const saved = "[[1, 2], [30, 2], [30, 20], [1, 20]]";
    const char* const selected = "[[40, 6], [90, 6], [90, 22], [40, 22]]";
    const auto epoch = [](const char* scoreboard) {
      return hm::stitching::serialize_live_output_epoch({2.0, "a1", scoreboard});
    };
    // The desktop sends a rotation's epoch as a batch. The epochs after it here are single commands, so the
    // record of an epoch's corners is held on both paths.
    const std::string turn = "set-properties hmstitcher0 stitched-output-epoch=" + epoch("0,0,0,0,0,0,0,0");
    const std::string corners = std::string(kStitcherProperty) + "=" + kSelected;
    const std::string chosen = epoch(kSelected);
    {
      PipelineScoreboardCornersTestAccess run(games, "turned", {true, saved});
      const std::string turned = run.OutputGeneration(2.0);
      // The desktop's rotation, and then the turned output's mask and the selector's save in the game.
      Check(run.application.handle_runtime_command_line(turn), "The stitcher was not given the turned output's epoch");
      run.Save(selected, turned);
      run.stitcher->writes->clear();
      printed.clear();
      run.Selected(kSelected, turned, "a1");
      Check(
          *run.stitcher->writes == std::vector<std::string>{corners, "stitched-output-epoch=" + chosen},
          "Corners selected on a turned output were not given to the running stitcher as its epoch's own");
      Check(
          printed.find(std::string("hmstitcher: scoreboard corners given as its output epoch's own: ") + kSelected) !=
              std::string::npos,
          "The epoch given with the selected corners was not reported");
      Check(
          run.Recorded() == std::string(kSelected) && run.Recorded("hmstitcher0", "stitched-output-epoch") == chosen,
          "The corners selected on a turned output were not recorded with their epoch");
      // An epoch that carries the corners already is not given again.
      run.stitcher->writes->clear();
      run.Selected(kSelected, turned, "a1");
      Check(
          *run.stitcher->writes == std::vector<std::string>{corners},
          "The stitcher was given an epoch again that carries the selected corners already");
      // A second selection on the turned output moves the corners: the epoch is given with the new ones.
      const char* const moved = "42.000000,6.000000,92.000000,6.000000,92.000000,22.000000,42.000000,22.000000";
      run.stitcher->writes->clear();
      run.Selected(moved, turned, "a1");
      Check(
          *run.stitcher->writes ==
              std::vector<std::string>{
                  std::string(kStitcherProperty) + "=" + moved, "stitched-output-epoch=" + epoch(moved)},
          "Corners selected again on a turned output were not given to the stitcher as its epoch's own");
      run.stitcher->writes->clear();
      run.Selected(kSelected, turned, "a1");
      Check(
          *run.stitcher->writes == std::vector<std::string>{corners, "stitched-output-epoch=" + chosen},
          "The first corners selected once more were not given to the stitcher as its epoch's own");
      // A rebuilt stitcher is given what the running one has, the epoch ahead of the corners: a stitcher takes
      // corners for the rotation it has when it is given them, and a rebuilt one starts at the launch's.
      const auto rebuild = [&run](const char* failure) {
        run.application.begin_pipeline_recreation();
        run.BuildGraph();
        Check(run.application.reapply_runtime_properties(), failure);
        run.application.end_pipeline_recreation(true);
      };
      const std::string cropped = std::string("scoreboard-perspective-polygon=") + kSelected;
      rebuild("The turned output's corners did not replay after a rebuild");
      Check(
          *run.stitcher->writes == std::vector<std::string>{"stitched-output-epoch=" + chosen, corners},
          "A rebuilt stitcher was not given the turned output's epoch and then its corners, once each");
      // The desktop sends the turned output's own angle again when its rotation control ends there: an epoch
      // without authorization and without corners, under which both elements keep the corners they have. It is
      // recorded behind them, and a rebuilt stitcher is still given it first.
      const std::string same_angle = hm::stitching::serialize_live_output_epoch({2.0, "", ""});
      Check(
          run.application.handle_runtime_command_line("set-property hmstitcher0 stitched-output-epoch=" + same_angle),
          "The stitcher was not given the turned output's own angle again");
      Check(
          run.Recorded() == std::string(kSelected) &&
              run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string(kSelected),
          "An epoch without corners took the corners chosen on its output out of the record");
      rebuild("The corners chosen on a turned output did not replay behind its own angle");
      Check(
          *run.stitcher->writes == std::vector<std::string>{"stitched-output-epoch=" + same_angle, corners},
          "A stitcher rebuilt after the turned output's own angle was given its corners ahead of that epoch");
      Check(
          *run.cropper->writes == std::vector<std::string>{cropped},
          "A cropper rebuilt after the turned output's own angle was not given the corners chosen on that output");
    }
    {
      // Corners belong to the output they were chosen on. The epoch of the next rotation carries corners of its
      // own, none, which both elements take in place of theirs, and the record follows it: a graph rebuilt on
      // the second turned output, after that output's own angle was sent again, is told that there are none.
      PipelineScoreboardCornersTestAccess run(games, "turned-twice", {true, saved});
      const std::string turned = run.OutputGeneration(2.0);
      const std::string none = "0,0,0,0,0,0,0,0";
      const std::string epoch_property = "set-property hmstitcher0 stitched-output-epoch=";
      Check(run.application.handle_runtime_command_line(turn), "The stitcher was not given the turned output's epoch");
      Check(
          run.Recorded() == none && run.Recorded("playcropper0", "scoreboard-perspective-polygon") == none,
          "A turned output's epoch did not put its own corners, none, on record for both elements");
      run.Save(selected, turned);
      run.Selected(kSelected, turned, "a1");
      Check(run.Recorded() == std::string(kSelected), "The corners chosen on the turned output were not recorded");
      Check(
          run.application.handle_runtime_command_line(
              epoch_property + hm::stitching::serialize_live_output_epoch({3.0, "a2", none})),
          "The stitcher was not given the second turned output's epoch");
      Check(
          run.Recorded() == none && run.Recorded("playcropper0", "scoreboard-perspective-polygon") == none,
          "The record kept corners of the output the run had left");
      const std::string same_angle = hm::stitching::serialize_live_output_epoch({3.0, "", ""});
      Check(
          run.application.handle_runtime_command_line(epoch_property + same_angle),
          "The stitcher was not given the second turned output's own angle again");
      run.application.begin_pipeline_recreation();
      run.BuildGraph();
      Check(run.application.reapply_runtime_properties(), "The second turned output did not replay after a rebuild");
      run.application.end_pipeline_recreation(true);
      Check(
          *run.stitcher->writes ==
              std::vector<std::string>{
                  "stitched-output-epoch=" + same_angle, std::string(kStitcherProperty) + "=" + none},
          "A stitcher rebuilt on the second turned output was given corners of the first");
      Check(
          *run.cropper->writes == std::vector<std::string>{"scoreboard-perspective-polygon=" + none},
          "A cropper rebuilt on the second turned output was given corners of the first");
      // An epoch that brings corners with it, as a turn back to the completed output does before the turned
      // output's mask is published: they are both elements' corners, and a rebuilt stitcher needs them given.
      Check(
          run.application.handle_runtime_command_line(
              epoch_property + hm::stitching::serialize_live_output_epoch({2.0, "a3", kSelected})),
          "The stitcher was not given an epoch that brings corners");
      Check(
          run.Recorded() == std::string(kSelected) &&
              run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string(kSelected),
          "The corners an epoch brings were not recorded for both elements");
    }
    {
      // A stitcher that the launch gives no corners tones nothing, and keeps its epoch.
      PipelineScoreboardCornersTestAccess run(games, "turned-toned-by-cropper", {false, saved});
      const std::string turned = run.OutputGeneration(2.0);
      Check(run.application.handle_runtime_command_line(turn), "The stitcher was not given the turned output's epoch");
      Check(
          !run.Recorded() &&
              run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string("0,0,0,0,0,0,0,0"),
          "An epoch's corners were recorded for a stitcher that takes none, or not for the cropper");
      run.Save(selected, turned);
      run.stitcher->writes->clear();
      run.Selected(kSelected, turned, "a1");
      Check(
          run.stitcher->writes->empty() &&
              run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string(kSelected),
          "A stitcher that the launch gives no corners was given its epoch again after a selection");
    }
    {
      // A graph that only stitches has no cropper. Nothing is recorded for one: a replay fails on an element
      // it does not find.
      PipelineScoreboardCornersTestAccess run(games, "turned-stitched-only", {true, saved});
      run.context->pipeline.common_elements.hmplaycropper_bin.playcropper = nullptr;
      Check(run.application.handle_runtime_command_line(turn), "The stitcher was not given the turned output's epoch");
      Check(
          !run.Recorded("playcropper0", "scoreboard-perspective-polygon") &&
              run.Recorded() == std::string("0,0,0,0,0,0,0,0"),
          "An epoch's corners were recorded for a cropper the graph does not have");
    }
    {
      // A stitcher that refuses the corners is not given an epoch that names them.
      PipelineScoreboardCornersTestAccess run(games, "turned-refused", {true, saved});
      const std::string turned = run.OutputGeneration(2.0);
      Check(run.application.handle_runtime_command_line(turn), "The stitcher was not given the turned output's epoch");
      run.Save(selected, turned);
      run.stitcher->writes->clear();
      run.stitcher->refuse = TRUE;
      run.Selected(kSelected, turned, "a1");
      Check(
          *run.stitcher->writes == std::vector<std::string>{corners},
          "A stitcher that refused the selected corners was given its epoch with them");
    }
  }

  // A run that starts without corners: the cropper opens the selector by itself, and its receipt
  // for the corners the operator saved gives them to the stitcher, as after any other selection.
  static void CheckFirstSelection(const fs::path& games) {
    const char* const selected = "[[40, 6], [90, 6], [90, 22], [40, 22]]";
    {
      PipelineScoreboardCornersTestAccess run(games, "first", {true, nullptr});
      // The phase starts and ends, and nothing is saved: the selection was cancelled.
      run.SelectionPhase(true);
      run.SelectionPhase(false);
      Check(run.Untouched(), "A selection that saved nothing gave the stitcher corners");
      // The operator saves corners. The end of the phase gives nothing by itself: the corners are
      // the receipt's, which names the frame they were selected on.
      run.Save(selected, run.output_generation);
      run.SelectionPhase(true);
      run.SelectionPhase(false);
      Check(run.Untouched(), "The end of a selection phase gave the stitcher corners");
      run.Selected(kSelected, run.output_generation);
      Check(run.Given(kSelected), "The stitcher was not given the corners of the game's first selection");
      Check(
          run.Recorded("playcropper0", "scoreboard-perspective-polygon") == std::string(kSelected),
          "The corners of the first selection were not recorded for the cropper");
      // A rebuilt stitcher is given them again.
      run.BuildGraph();
      Check(run.application.reapply_runtime_properties(), "The first selection did not replay after a rebuild");
      Check(run.Given(kSelected), "A rebuilt stitcher was not given the corners of the first selection");
    }
    {
      PipelineScoreboardCornersTestAccess run(games, "first-toned-by-cropper", {false, nullptr});
      run.Save(selected, run.output_generation);
      run.Selected(kSelected, run.output_generation);
      Check(run.Untouched(), "A stitcher that the launch gives no corners was given the first selection");
    }
    {
      // The operator chose no scoreboard: the stitcher is told that there are no corners.
      PipelineScoreboardCornersTestAccess run(games, "first-off", {true, nullptr});
      run.Save("[[0, 0], [0, 0], [0, 0], [0, 0]]", run.output_generation);
      run.Selected(kOff, run.output_generation);
      Check(run.Given(kOff), "A first selection of no scoreboard did not reach the stitcher as none");
    }
    {
      // A launch rotation that is no single-precision number. The stitcher runs at 1.1, which is
      // what its frames and the saved output name, and its element reads the rotation back as the
      // nearest such number. The frame's output says whose corners these are, not that number.
      PipelineScoreboardCornersTestAccess run(games, "first-rotated", {true, nullptr});
      const std::string rotated = run.OutputGeneration(1.1);
      run.BuildGraph(static_cast<double>(1.1f));
      run.Save(selected, rotated);
      run.Selected(kSelected, rotated);
      Check(run.Given(kSelected), "The stitcher was not given a first selection made at a rotation of 1.1");
    }
    {
      // Saved corners are coordinates in the saved output. A first selection made on a frame of
      // another output, or saved for another calibration's, is not the stitcher's.
      PipelineScoreboardCornersTestAccess run(games, "first-other-output", {true, nullptr});
      run.Save(selected, run.output_generation);
      run.Selected(kSelected, run.OutputGeneration(2.0));
      Check(run.Untouched(), "A first selection made on a frame of another output reached the stitcher");
      run.Save(selected, "another calibration's output");
      run.Selected(kSelected, "another calibration's output");
      Check(run.Untouched(), "The stitcher was given corners saved for another calibration's output");
      run.Save(selected, run.output_generation);
      run.Selected(kSelected, run.output_generation);
      Check(run.Given(kSelected), "The stitcher was not given corners saved for the output it produces");
    }
  }
};

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  const GPrintFunc previous = g_set_print_handler(Capture);
  try {
    // The game's root, the account's settings and the run's scratch are the test's own.
    const char* const scratch = g_getenv("TEST_TMPDIR");
    const fs::path root =
        fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("scoreboard-corners-" + std::to_string(getpid()));
    const fs::path games = root / "games", home = root / "home";
    fs::create_directories(games);
    fs::create_directories(home);
    Check(
        g_setenv("HM_GAME_DIR", games.c_str(), TRUE) && g_setenv("HOME", home.c_str(), TRUE) &&
            g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE) &&
            g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE),
        "Could not set the test's environment");
    PipelineScoreboardCornersTestAccess::CheckCommittedSelection(games);
    PipelineScoreboardCornersTestAccess::CheckSelectionDuringTeardown(games);
    PipelineScoreboardCornersTestAccess::CheckSelectionsNotGiven(games);
    PipelineScoreboardCornersTestAccess::CheckSelectionOnTurnedOutput(games);
    PipelineScoreboardCornersTestAccess::CheckFirstSelection(games);
    g_set_print_handler(previous);
    std::cout << "scoreboard corners handed to the stitcher: ok\n";
    return 0;
  } catch (const std::exception& error) {
    g_set_print_handler(previous);
    std::cerr << error.what() << '\n' << printed;
    return 1;
  }
}
