#include "src/apps/hstream-cli/amd_sides/WindowCalibration.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/OutputLabel.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"
#include "hstream/src/libs/stitching/CameraSourceStart.h"
#include "hstream/src/libs/stitching/ImuSynchronization.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"
#include "hstream/src/libs/tracking/ProgramCameraMapping.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/WindowLine.h"

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

// The rank of what a line's options and its overlay name, which they share.
constexpr int kLaunchRank = 3;

constexpr char kLabel[] = "output.label";
constexpr char kPace[] = "playback.realtime";
constexpr char kTiling[] = "pipeline.primary-gie.tiled-inference.enable";
constexpr char kBatchSize[] = "pipeline.primary-gie.batch-size";
constexpr char kCameraFile[] = "pipeline.ds-playtracker.config-file";
constexpr char kEngine[] = "pipeline.primary-gie.model-engine-file";
constexpr char kProfile[] = "runtime.gpu_memory_profile";
constexpr char kDatabaseGame[] = "pipeline.ds-playtracker.private-properties.telemetry-game-id";
constexpr char kHomeIsDark[] = "game.home_is_dark";
constexpr char kHomeIsDarkOfTheAnalytics[] = "pipeline.player-analytics.home-is-dark";
constexpr char kRenderer[] = "stitching.canvas_renderer";
// Where the scoreboard's settings stand: every key the window names of them is a leaf below this.
constexpr char kScoreboard[] = "rink.scoreboard.";
constexpr char kScoreboardScale[] = "rink.scoreboard.scoreboard_scale";

// The switches of a drawing that the window names. A canonical one and the cropper's own are a YAML boolean,
// as the configurator's mapping reads the canonical ones (Configurator::map_common_config_keys: `as<bool>`).
// The analytics' own five are left as written where a layer names them at the canonical key's rank or above,
// and are then read by the analytics' reader, which takes 1 and 0 beside a YAML boolean
// (player_analytics/Config.cpp, Flag; the AMD launcher's admission reads them the same way).
struct DrawingSwitch {
  const char* key;
  bool of_the_analytics;
};
constexpr DrawingSwitch kDrawingSwitches[] = {
    {"plot.plot_pose", false},
    {"pipeline.player-analytics.draw-pose", true},
    {"pipeline.player-analytics.pose.continuous-drawing", true},
    {"plot.plot_jersey_numbers", false},
    {"pipeline.player-analytics.draw-jerseys", true},
    {"plot.plot_actions", false},
    {"pipeline.player-analytics.draw-actions", true},
    {"plot.plot_teams", false},
    {"pipeline.player-analytics.draw-teams", true},
    {"plot.plot_individual_player_tracking", false},
    {"pipeline.hmplaycropper.plot-player-tracking", false},
};

// The camera's and the tracking's settings of the table: what the shared mapping reads of the window's line.
constexpr const char* kCameraSettings[] = {
    "rink.tracking.cam_ignore_referees",
    "rink.tracking.cam_ignore_goalies",
    "rink.tracking.cam_ignore_largest",
    "rink.tracking.cam_ignore_largest_count",
    "rink.tracking.cam_ignore_oversized",
    "rink.tracking.cam_oversized_percent",
    "rink.camera.follower_box_scale_width",
    "rink.camera.follower_box_scale_height",
    "rink.camera.zoom_in_aggressiveness",
};

int RankOf(const hm::config::ProgramConfiguration& configuration, const std::string& path) {
  const auto rank = configuration.ranks.find(path);
  return rank == configuration.ranks.end() ? 0 : std::max(0, rank->second);
}

bool TheLaunchNames(const hm::config::ProgramConfiguration& launch, const std::string& path) {
  const auto rank = launch.ranks.find(path);
  return rank != launch.ranks.end() && rank->second >= kLaunchRank;
}

std::string Unread(const std::string& what) {
  return "calibrating with a setting that does not read: " + what;
}

// Whether a document holds a value at `path` that is not null.
bool Holds(const YAML::Node& document, const std::string& path) {
  const auto node = get_node(document, path);
  return node && node->IsDefined() && !node->IsNull();
}

// Whether a document holds a camera's offset, where the configurator takes the offsets from
// (hm::stitching::ensure_game_frame_offsets_node): the game's own map, and the older key's map where the
// game's own is none.
bool HoldsOffset(const YAML::Node& document, const std::string& role) {
  const auto own = get_node(document, "game.stitching.frame_offsets");
  return Holds(document, (own && own->IsMap() ? "game.stitching.frame_offsets." : "stitching.frame_offsets.") + role);
}

std::string Lowered(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return text;
}

// One of the tone's three as the configurator's table has it.
struct ToneSpec {
  const char* ui_name;
  const char* native_name;
  const char* canonical;
  double minimum;
  double maximum;
  bool boolean;
  bool ui_hundredths;
};
constexpr ToneSpec kTone[] = {
    {"Bring_Up_Shadows", "shadow-lift", "shadow_lift_percent", 0.0, 100.0, false, false},
    {"Lift_Shadow_Black_Point", "shadow-lift-black-point", "lift_shadow_black_point", 0.0, 1.0, true, false},
    {"Exposure_x100", "exposure", "exposure", 0.0, 1.3, false, true},
};

// Why the value the configurator takes for one of the tone's three does not read, in its words, where the
// stitch is of ten bits (`high_bit_depth`) or of eight: nothing where it reads, or where no layer holds one.
std::optional<std::string> ToneSettingDoesNotRead(
    const hm::config::ProgramConfiguration& resolved,
    const ToneSpec& spec,
    bool high_bit_depth) {
  struct Candidate {
    YAML::Node value;
    std::string path;
    int rank;
    int priority;
    bool ui_value;
  };
  std::vector<Candidate> candidates;
  const auto consider = [&](const std::string& path, int priority, bool ui_value) {
    const auto value = get_node(resolved.values, path);
    if (value && value->IsDefined() && !value->IsNull())
      candidates.push_back({YAML::Clone(*value), path, RankOf(resolved, path), priority, ui_value});
  };
  consider(std::string("video_out.tone.") + spec.canonical, 4, false);
  consider(std::string("hstream_ui.camera_controls.") + spec.ui_name, 3, true);
  consider(std::string("pipeline.hmstitcher.properties.") + spec.native_name, high_bit_depth ? 2 : 1, false);
  consider(std::string("pipeline.hmplaycropper.properties.") + spec.native_name, high_bit_depth ? 1 : 2, false);
  if (candidates.empty())
    return std::nullopt;
  const Candidate* selected = &candidates.front();
  for (const Candidate& candidate : candidates)
    if (candidate.rank > selected->rank ||
        (candidate.rank == selected->rank && candidate.priority > selected->priority))
      selected = &candidate;
  try {
    if (spec.boolean) {
      std::string normalized = selected->value.as<std::string>();
      std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
      });
      if (normalized != "true" && normalized != "1" && normalized != "false" && normalized != "0")
        return selected->path + " must be true, false, 1, or 0";
      return std::nullopt;
    }
    double value = selected->value.as<double>();
    if (selected->ui_value && spec.ui_hundredths)
      value /= 100.0;
    if (!std::isfinite(value) || value < spec.minimum || value > spec.maximum) {
      std::ostringstream words;
      words << selected->path << " must be from " << spec.minimum << " through " << spec.maximum;
      return words.str();
    }
  } catch (const YAML::Exception& error) {
    return "Invalid " + selected->path + ": " + error.what();
  }
  return std::nullopt;
}

// Why the camera's and the tracking's settings of a resolved launch do not read, in the shared mapping's
// words; nothing where the mapping takes them. The mapping is asked as the AMD launcher's loader asks it
// (program/ProgramLaunchConfig.cpp, LoadProgramAnalytics): of the launch's document and its layers' ranks,
// over the play tracker's file the launch names, found in the directories a file of a layer is looked for.
std::optional<std::string> CameraDoesNotRead(const ProgramLaunch& launch) {
  const hm::config::ProgramConfiguration& resolved = launch.configuration;
  const auto named = get_node(resolved.values, kCameraFile);
  if (!named || !named->IsScalar())
    return std::string("Missing configuration reference: ") + kCameraFile;
  const auto baseline = hm::baseline_config::load();
  if (!baseline.ok())
    return std::string(baseline.status().message());
  const auto account = hm::user_config::load_snapshot();
  if (!account.ok())
    return std::string(account.status().message());
  const auto configs = hm::baseline_config::resolve_root();
  if (!configs.ok())
    return std::string(configs.status().message());
  const hm::config::ReferenceRoots roots{
      fs::absolute(*configs), baseline->root, launch.game, account->path.parent_path(), fs::current_path()};
  const int rank = RankOf(resolved, kCameraFile);
  const auto file = hm::config::ResolveReference(named->as<std::string>(), rank, roots, kCameraFile);
  if (!file.ok())
    return std::string(file.status().message());
  std::ifstream input(*file, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  if (!input.is_open() || input.bad())
    return "Cannot read " + file->string();
  const auto camera = hm::tracking::ResolveProgramCameraConfig(resolved.values, resolved.ranks, rank, YAML::Load(text));
  if (!camera.ok())
    return std::string(camera.status().message());
  return std::nullopt;
}

} // namespace

bool WindowCalibrationMayName(const std::string& path, bool program) {
  return std::any_of(
      std::begin(kWindowCalibrationSettings), std::end(kWindowCalibrationSettings), [&](const WindowSetting& open) {
        return path == open.key && (program || open.lines == WindowLines::kBoth);
      });
}

std::optional<std::string> WindowConstantIsAnother(const ProgramLaunch& launch) {
  try {
    for (const WindowSetting& setting : kWindowCalibrationSettings) {
      if (setting.kind != WindowSettingKind::kConstant || !TheLaunchNames(launch.configuration, setting.key))
        continue;
      const auto value = get_node(launch.configuration.values, setting.key);
      if (value && value->IsDefined() && value->IsScalar() && value->Scalar() == setting.value)
        continue;
      return "a constant of the desktop's lines at another value: the launch's options or overlay name " +
          std::string(setting.key) +
          (value && value->IsDefined() && value->IsScalar() ? " at " + value->Scalar() : " with no one value") +
          ", and a line names it at " + setting.value + " alone";
    }
  } catch (const std::exception& error) {
    return std::string("a launch whose settings do not read: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> ToneDoesNotRead(const ProgramLaunch& launch) {
  // As the configurator resolves the launch.
  const hm::config::ProgramConfiguration& resolved = launch.Restored();
  for (const ToneSpec& spec : kTone)
    for (const bool high_bit_depth : {true, false})
      if (const auto unread = ToneSettingDoesNotRead(resolved, spec, high_bit_depth))
        return unread;
  return std::nullopt;
}

std::optional<std::string> ParsersRefuse(
    const ProgramLaunch& launch,
    bool program,
    const std::filesystem::path& structural_directory) {
  try {
    const hm::config::ProgramConfiguration& resolved = launch.Restored();
    // The other backend's compiled detector, whichever layer holds its path, where Program's graph is the
    // launch's: the detector's parser (parse_gie_yaml) reads the key wherever the detector's section is on,
    // as one value, and resolves the path with the function asked here, against the structural file's
    // directory. A path that does not exist resolves; one whose resolution fails otherwise ends the parser.
    if (program) {
      const auto engine = get_node(resolved.values, kEngine);
      if (engine && engine->IsDefined() && (engine->IsMap() || engine->IsSequence()))
        return std::string(kEngine) + " is " + (engine->IsMap() ? "a map" : "a list") +
            " where the application reads one value";
      if (engine && engine->IsDefined()) {
        const std::string path = engine->as<std::string>();
        std::string resolved_path;
        if (!getAbsoluteFilePathYaml(structural_directory.string(), path, resolved_path))
          return std::string(kEngine) + " is a path the detector's parser does not resolve (" + path +
              "): Could not parse model-engine-file in primary-gie";
      }
    }
    // The game's name in the play tracker's database, whichever layer holds it. Where a recording is made the
    // launcher's resolver has held the name to a plain text, or a managed run has its own; where none is
    // made nothing reads or replaces the name before the parser of the play tracker's private properties
    // (append_plugin_private_properties_from_yaml), which reads them whether the play tracker is in the
    // graph or not and refuses a value that holds `=`, `;` or a NUL, in the words said here.
    if (const auto name = get_node(resolved.values, kDatabaseGame); name && name->IsDefined()) {
      bool recorded = false;
      if (program) {
        const auto recording = LaunchersRecording(launch, launch.game.filename().string());
        recorded = !recording.ok() || !recording->directory.empty();
      }
      // The property's text as that parser makes it (yaml_scalar_to_string): a scalar's own, and anything
      // else as YAML writes it.
      std::string text;
      if (name->IsScalar()) {
        text = name->as<std::string>();
      } else {
        YAML::Emitter written;
        written << *name;
        text = written.c_str();
      }
      if (!recorded && text.find_first_of(std::string_view("=;\0", 3)) != std::string::npos)
        return std::string(kDatabaseGame) + ": " +
            (text.find_first_of("=;") == std::string::npos
                 ? "Private plugin property 'telemetry-game-id' must not contain a NUL character"
                 : "Private plugin property value for 'telemetry-game-id' must not contain '=' or ';'") +
            " (the launch records nothing, so the play tracker's parser reads the name as it stands)";
    }
  } catch (const std::exception& error) {
    return std::string(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> ScoreboardSettingsDoNotRead(const ProgramLaunch& launch) {
  try {
    const hm::config::ProgramConfiguration& resolved = launch.Restored();
    // The readings', the display's and the sides' settings, by the library's reader, as the configurator
    // asks it.
    if (const auto readings = hm::scoreboard::ResolveReadingSettings(resolved.values); !readings.ok())
      return std::string(readings.status().message());
    // The scale: the highest of the canonical key and the cropper's six, the later among equals; the
    // baseline's where that value is null.
    YAML::Node scale;
    int scale_rank = -1;
    for (const char* path : hm::scoreboard::kScalePaths) {
      const auto value = get_node(resolved.values, path);
      if (!value || !value->IsDefined())
        continue;
      const int rank = RankOf(resolved, path);
      if (rank >= scale_rank) {
        scale.reset(YAML::Clone(*value));
        scale_rank = rank;
      }
    }
    if (scale.IsNull()) {
      const auto baseline =
          resolved.layers.empty() ? std::nullopt : get_node(resolved.layers.front(), kScoreboardScale);
      if (!baseline || !baseline->IsDefined())
        return std::string("Scoreboard scale reset requires its baseline value");
      scale.reset(YAML::Clone(*baseline));
    }
    const char unscaled[] = "Scoreboard scale must be finite and positive";
    if (!scale.IsScalar())
      return std::string(unscaled);
    try {
      const double value = scale.as<double>();
      if (!std::isfinite(value) || value <= 0)
        return std::string(unscaled);
    } catch (const YAML::Exception&) {
      return std::string(unscaled);
    }
    // The position: each of the seven that stands at least as high as the ones before it.
    int position_rank = -1;
    for (const char* path : hm::scoreboard::kPositionPaths) {
      const auto value = get_node(resolved.values, path);
      if (!value || !value->IsDefined())
        continue;
      const int rank = RankOf(resolved, path);
      if (rank < position_rank)
        continue;
      if (!value->IsNull() && (!value->IsScalar() || !hm::scoreboard::ParsePosition(value->Scalar())))
        return std::string("Scoreboard position must be upper-left, upper-center or upper-right");
      position_rank = rank;
    }
    // The two flips: the canonical key's value, or the baseline's where it is null.
    for (const std::string axis : {"horizontal", "vertical"}) {
      const std::string path = "rink.scoreboard.flip_" + axis;
      auto value = get_node(resolved.values, path);
      if ((!value || !value->IsDefined() || value->IsNull()) && !resolved.layers.empty())
        value = get_node(resolved.layers.front(), path);
      if (!value || !value->IsDefined() || !value->IsScalar())
        return path + " requires a boolean";
      try {
        (void)value->as<bool>();
      } catch (const YAML::Exception&) {
        return path + " requires a boolean";
      }
    }
  } catch (const std::exception& error) {
    return std::string(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> WindowSettingDoesNotRead(
    const ProgramLaunch& launch,
    bool program,
    const std::filesystem::path& structural_directory) {
  try {
    const hm::config::ProgramConfiguration& resolved = launch.Restored();
    // The outputs' label, as the configurator gives it to the publication: one value, read as text, that the
    // label's own normalizer takes. (A value that is null reads as the text `null` there, and is a label.)
    if (const auto label = get_node(resolved.values, kLabel); label && label->IsDefined()) {
      if (label->IsMap() || label->IsSequence())
        return Unread(
            std::string(kLabel) + " is " + (label->IsMap() ? "a map" : "a list") +
            " where the application reads one value");
      try {
        (void)hm::output_label::Normalize(label->as<std::string>());
      } catch (const std::exception& error) {
        return Unread(error.what());
      }
    }
    // The pace, as the application resolves the playback's settings before it configures anything.
    // A null is none to that reader (`playback["realtime"].as<bool>()`), as a word that is no boolean.
    if (const auto pace = get_node(resolved.values, kPace); pace && pace->IsDefined()) {
      try {
        (void)pace->as<bool>();
      } catch (const YAML::Exception&) {
        return Unread(std::string(kPace) + " is no boolean");
      }
    }
    if (const auto tone = ToneDoesNotRead(launch))
      return Unread(*tone);
    if (program && std::any_of(std::begin(kCameraSettings), std::end(kCameraSettings), [&](const char* key) {
          return TheLaunchNames(launch.configuration, key);
        }))
      if (const auto camera = CameraDoesNotRead(launch))
        return Unread(*camera);
    if (TheLaunchNames(launch.configuration, kTiling)) {
      const auto tiles = get_node(resolved.values, "pipeline.primary-gie.tiled-inference");
      const auto read = hm::detection::ReadTileInferenceSettings(tiles ? *tiles : YAML::Node());
      if (!read.ok())
        return Unread(std::string(read.status().message()));
      // The configurator's next statement: two tiles are one batch of two, and a batch size that a layer
      // names at another value is refused there.
      if (*read && RankOf(resolved, kBatchSize) >= 1) {
        const auto batch = get_node(resolved.values, kBatchSize);
        int size = 0;
        try {
          size = batch ? batch->as<int>() : 0;
        } catch (const YAML::Exception& error) {
          return Unread(std::string("Invalid ") + kBatchSize + ": " + error.what());
        }
        if (size != 2)
          return Unread("Two-tile inference requires primary-gie.batch-size=2");
      }
    }
    // The scoreboard's settings, where Program's line names one: as the configurator's mapping reads them
    // (ScoreboardSettingsDoNotRead). The application applies the mapping ahead of everything it writes of a
    // calibration, a line's other reference included (PipelineApp.cpp,
    // Configurator::apply_supported_baseline_mappings), so a value a layer under the line's gives ends the
    // launch with nothing of its game written.
    const auto& ranks = launch.configuration.ranks;
    if (program && std::any_of(ranks.begin(), ranks.end(), [](const auto& named) {
          return named.second >= kLaunchRank && named.first.rfind(kScoreboard, 0) == 0;
        }))
      if (const auto board = ScoreboardSettingsDoNotRead(launch))
        return Unread(*board);
    // The other backend's compiled detector and the game's name in the play tracker's database, whichever
    // layer holds them, as the application's own parsers read them (ParsersRefuse).
    if (const auto refused = ParsersRefuse(launch, program, structural_directory))
      return Unread(*refused);
    // The play tracker's database is asked nothing here: what the launch records is read by the question
    // every Program line is asked of its recording, before this one (RecordingLaunch.h), with the launcher's
    // own resolver, and where that resolver reads no directory model preparation takes the directory's keys
    // out of the play tracker's section before a parser reads them.
    // Which sweater is Home's, where the launch names it, under either of the two keys the window writes: as
    // the configurator's mapping reads it (Configurator::map_common_config_keys), in its words.
    for (const char* key : {kHomeIsDark, kHomeIsDarkOfTheAnalytics}) {
      if (!TheLaunchNames(launch.configuration, key))
        continue;
      const auto value = get_node(resolved.values, key);
      if (!value || !value->IsDefined() || value->IsNull())
        continue;
      if (!value->IsScalar())
        return Unread(std::string(kHomeIsDark) + " must be a boolean or 0/1");
      const std::string& side = value->Scalar();
      if (side == "null" || side == "~" || side == "1" || side == "0")
        continue;
      try {
        (void)value->as<bool>();
      } catch (const YAML::Exception& error) {
        return Unread(std::string("Invalid ") + kHomeIsDark + ": " + error.what());
      }
    }
    for (const DrawingSwitch& drawing : kDrawingSwitches) {
      if (!TheLaunchNames(launch.configuration, drawing.key))
        continue;
      const auto value = get_node(resolved.values, drawing.key);
      if (!value || !value->IsDefined() || value->IsNull())
        continue;
      if (drawing.of_the_analytics && value->IsScalar() && (value->Scalar() == "1" || value->Scalar() == "0"))
        continue;
      try {
        (void)value->as<bool>();
      } catch (const YAML::Exception&) {
        return Unread(std::string(drawing.key) + " is no boolean");
      }
    }
  } catch (const std::exception& error) {
    return Unread(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> MemoryProfileNotOpened(const ProgramLaunch& launch) {
  if (!TheLaunchNames(launch.configuration, kProfile))
    return std::nullopt;
  try {
    const auto value = get_node(launch.configuration.values, kProfile);
    if (value && value->IsDefined() && (value->IsMap() || value->IsSequence()))
      return Unread(
          std::string(kProfile) + " is " + (value->IsMap() ? "a map" : "a list") +
          " where the application reads one value");
    // The launch's word as the configurator reads it; none where the key holds nothing.
    std::string profile = value && value->IsDefined() && !value->IsNull() ? Lowered(value->as<std::string>()) : "auto";
    std::replace(profile.begin(), profile.end(), '_', '-');
    if (profile == "low-memory")
      profile = "low";
    if (profile == "full" || profile == "normal")
      profile = "standard";
    if (profile != "auto" && profile != "low" && profile != "standard")
      return Unread(std::string(kProfile) + " must be auto, low, or standard (got '" + profile + "')");
  } catch (const std::exception& error) {
    return Unread(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> SynchronizationNotOpened(const ProgramLaunch& launch, bool forced) {
  try {
    const hm::config::ProgramConfiguration& resolved = launch.Restored();
    const auto method = get_node(resolved.values, kSynchronizationMethod);
    if (!method || !method->IsDefined() || method->IsNull())
      return Unread(std::string(kSynchronizationMethod) + " is not set");
    std::string name;
    try {
      name = method->as<std::string>();
    } catch (const YAML::Exception& error) {
      return Unread(std::string("Invalid ") + kSynchronizationMethod + ": " + error.what());
    }
    const auto parsed = hm::stitching::parse_synchronization_method(name);
    if (!parsed.ok())
      return Unread(std::string(parsed.status().message()));
    const std::string game = launch.game.filename().string();
    // Whether the launch synchronizes the cameras, and why.
    std::string why;
    if (forced) {
      why = "--force-reconfigure";
    } else if (!HoldsOffset(resolved.values, "left") || !HoldsOffset(resolved.values, "right")) {
      why = "the game saves no offset of its cameras";
    } else {
      const auto wanted = hm::stitching::ReadCameraSourceStarts(
          get_node(resolved.values, "stitching.input_start_times").value_or(YAML::Node()));
      if (!wanted.ok())
        return Unread(std::string(wanted.status().message()));
      const auto made = hm::stitching::ReadCameraSourceStarts(
          get_node(resolved.values, "game.stitching.input_start_times").value_or(YAML::Node()));
      if (!made.ok())
        return Unread(std::string(made.status().message()));
      if (*wanted != *made)
        why = "the cameras' starts are not the ones the saved offsets were made for";
    }
    if (!why.empty()) {
      if (std::find(std::begin(kSynchronizedBy), std::end(kSynchronizedBy), *parsed) != std::end(kSynchronizedBy))
        return std::nullopt;
      return "synchronizing the cameras by " + name + ": the launch synchronizes the cameras of " + game + " (" + why +
          "), and no launch of the one application has synchronized by that method";
    }
    // The offsets are kept. A method the line names is then the launch's without it, or the configurator
    // takes a game's generated camera roles for expired (the rule of a line that plays: WindowLine.h,
    // SynchronizationIsNotTheSavedGames). Compared as methods, not as texts.
    if (TheLaunchNames(launch.configuration, kSynchronizationMethod) && launch.configuration.layers.size() >= 3) {
      YAML::Node lower = YAML::Clone(launch.configuration.layers[0]);
      for (size_t layer = 1; layer < 3; ++layer)
        lower = hm::config::MergeNodes(lower, YAML::Clone(launch.configuration.layers[layer]), false);
      const std::string without = hm::get_node_value(lower, kSynchronizationMethod, std::string());
      const auto under = hm::stitching::parse_synchronization_method(without);
      if (!under.ok() || *under != *parsed)
        return "naming another synchronization method on a launch that keeps the cameras' offsets: the launch's "
               "options or overlay name " +
            std::string(kSynchronizationMethod) + " as " + name + " and " + game + " resolves " +
            (without.empty() ? std::string("none") : without) +
            " without it: the application takes a game's generated camera roles for expired where the method is "
            "not the one they were made with";
    }
  } catch (const std::exception& error) {
    return Unread(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> SynchronizationDoesNotRead(const ProgramLaunch& launch) {
  try {
    const auto method = get_node(launch.Restored().values, kSynchronizationMethod);
    if (!method || !method->IsScalar())
      return Unread(std::string(kSynchronizationMethod) + " is not set");
    const auto parsed = hm::stitching::parse_synchronization_method(method->as<std::string>());
    if (!parsed.ok())
      return Unread(std::string(parsed.status().message()));
  } catch (const std::exception& error) {
    return Unread(std::string("Invalid ") + kSynchronizationMethod + ": " + error.what());
  }
  return std::nullopt;
}

std::optional<std::string> PrecisionNotOpened(const ProgramLaunch& launch, bool stitched_archive) {
  if (!stitched_archive)
    return std::nullopt;
  try {
    const hm::config::ProgramConfiguration& resolved = launch.Restored();
    // The mode, by the configurator's rule (WindowLine.h). A mode that names none and a forced one are asked
    // of every line before this (StitchPrecision.h, PrecisionNotPlayed): what is left is the automatic mode.
    const auto chosen = ChooseStitchPrecision(resolved.values, resolved.ranks);
    if (chosen) {
      const auto mode = ReadStitchPrecisionMode(chosen->value);
      if (!mode || *mode != StitchPrecisionMode::kAuto)
        return std::nullopt;
    }
    // Cameras the game saves were read by that question too. Left: a game that saves none yet, whose
    // chapters the stitching library finds in its directory, as the configurator will.
    const auto saved = hm::program::HasSavedProgramCalibrationSources(launch.saved);
    if (!saved.ok() || *saved)
      return std::nullopt;
    const auto found = hm::stitching::get_available_videos(launch.game.string(), false, &resolved.values);
    // A game whose cameras are not found ends where they are looked for.
    if (!found.ok())
      return std::nullopt;
    for (const auto& camera : *found)
      for (const auto& chapter : camera.second) {
        const fs::path path =
            fs::path(chapter.second).is_absolute() ? fs::path(chapter.second) : launch.game / chapter.second;
        const auto format = hm::stitching::ReadCameraTrackFormat(path.lexically_normal().string());
        // A header that does not say is the configurator's to settle with a decoder, once the game is claimed.
        if (format.ok() && format->bit_depth > 0 && format->bit_depth < 10)
          return "a stitched archive from a panorama that is not the stitcher's ten-bit one (" +
              (chosen ? chosen->key + "=" + chosen->value.Scalar() + " stitches at the cameras' eight bits"
                      : std::string("no setting names the stitch precision, and the cameras are eight bits")) +
              ": " + path.filename().string() + " has " + std::to_string(format->bit_depth) + " bits a sample, and " +
              launch.game.filename().string() + " saves no cameras yet)";
      }
  } catch (const std::exception& error) {
    return Unread(error.what());
  }
  return std::nullopt;
}

std::optional<std::string> RendererNotOpened(const ProgramLaunch& launch) {
  const auto renderer = hm::program::ResolveCalibrationCanvasRenderer(launch.configuration);
  if (!renderer.ok())
    return Unread(std::string(renderer.status().message()));
  if (std::find(std::begin(kRenderedBy), std::end(kRenderedBy), *renderer) != std::end(kRenderedBy))
    return std::nullopt;
  return std::string("rendering a calibration's maps with another renderer: the launch resolves ") + kRenderer +
      " as " + hm::stitching::CanvasRendererName(*renderer) +
      ", and no launch of the one application has rendered a calibration with it";
}

namespace {
// A refusal of a value that does not read, in the words of a launch that only turns the saved output: such a
// launch calibrates nothing.
std::optional<std::string> AsATurns(std::optional<std::string> refused, bool turns) {
  constexpr std::string_view calibrating = "calibrating with a setting that does not read: ";
  if (turns && refused && refused->rfind(calibrating, 0) == 0)
    return "turning the stitched output with a setting that does not read: " + refused->substr(calibrating.size());
  return refused;
}
} // namespace

std::optional<std::string> WindowCalibrationNotOpened(
    const ProgramLaunch& launch,
    bool program,
    bool forced,
    bool stitched_archive,
    const std::filesystem::path& structural_directory,
    bool job,
    bool turns) {
  // The sound's switch on an exported job's line is the closed table's, 0 or 1 (unit 31j), and so it is on a
  // launch that only turns the saved output: that launch passes no calibration's graph, and every value the
  // closed table admits there reads.
  if (!job && !turns)
    if (const auto constant = WindowConstantIsAnother(launch))
      return constant;
  if (const auto unread = WindowSettingDoesNotRead(launch, program, structural_directory))
    return AsATurns(unread, turns);
  if (const auto profile = MemoryProfileNotOpened(launch))
    return AsATurns(profile, turns);
  // A launch that only turns the saved output keeps its calibration: the method and the precision its line
  // names are asked by the rule of a line that plays (WindowLine.h, WindowLineNotPlayed), behind this. That
  // the method it resolves reads is asked here, whichever layer holds it: the configurator gathers the game's
  // playlists behind the turn's drop, and a word that is no method ends the launch there.
  if (turns) {
    if (const auto method = SynchronizationDoesNotRead(launch))
      return AsATurns(method, turns);
  } else {
    if (const auto method = SynchronizationNotOpened(launch, forced))
      return method;
    if (const auto precision = PrecisionNotOpened(launch, stitched_archive))
      return precision;
  }
  return AsATurns(RendererNotOpened(launch), turns);
}

} // namespace hm::application::amd
