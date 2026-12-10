#include "src/apps/hstream-ui/CameraExperimentSource.h"

#include "hstream/src/libs/recording/Database.h"
#include "src/apps/hstream-ui/HighlightPlan.h"

#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/common/pipeline_utils.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QUrl>

#include <gst-nvquery.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <sstream>

std::optional<std::string> CameraExperimentRecordingRunConfiguration(
    const hm::playtracker_replay::PrepareOptions& options) {
  if (!QString::fromStdString(options.manifest_path).endsWith(".db") &&
      !QString::fromStdString(options.manifest_path).endsWith(".sqlite"))
    return std::nullopt;
  hm::recording::Database db(options.manifest_path);
  db.Validate();
  hm::recording::Statement config(
      db.get(),
      "SELECT artifact_contents,octet_length(artifact_contents) FROM config_events "
      "WHERE run_id=? AND kind='run-configuration' ORDER BY event_id LIMIT 1");
  config.Bind(1, options.run_id);
  if (!config.Next())
    return std::nullopt;
  if (config.IsNull(0) || config.IsNull(1))
    throw std::invalid_argument("The selected recording's launch configuration is missing");
  if (config.Int(1) > int64_t(hm::playtracker_replay::kMaxRecordingArtifactBytes))
    throw std::invalid_argument("The selected recording's launch configuration exceeds 16 MiB");
  return config.Text(0);
}

// Telemetry PTS usually begins at zero even when the original cameras started
// later. Use the archived launch origin to bind the selected source moment.
std::optional<qint64> CameraExperimentRecordingSourceOrigin(const hm::playtracker_replay::PrepareOptions& options) {
  const auto archived = CameraExperimentRecordingRunConfiguration(options);
  if (!archived)
    return std::nullopt;
  const YAML::Node recorded = YAML::Load(*archived);
  const YAML::Node launch = recorded["launch"];
  if (launch && launch.IsMap() && launch["start-time-ns"])
    return launch["start-time-ns"].as<uint64_t>() / 1000000;
  // HockeyMON archives the resolved configuration directly. Older snapshots
  // lack the native launch envelope and use the explicit UI playback origin.
  const YAML::Node game_at_launch = recorded["game-at-launch"];
  const YAML::Node ui =
      game_at_launch && game_at_launch.IsMap() ? game_at_launch["hstream_ui"] : recorded["hstream_ui"];
  if (!ui || !ui.IsMap())
    return std::nullopt;
  const std::string value = ui["playback_start_time"].as<std::string>("");
  qint64 ms = 0;
  const YAML::Node job = ui["job"];
  if (job && job.IsMap() && job["arguments"] && job["arguments"].IsSequence() &&
      hm::ui::ParseHighlightTime(QString::fromStdString(value), &ms))
    for (const auto& arg : job["arguments"])
      if (arg.as<std::string>() == "--start-time=" + value)
        return ms;
  return std::nullopt;
}

// Qt must be parsed before the GL/X11 headers used by stitching.
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

// apps-common uses a logging category owned by its embedding application.
GST_DEBUG_CATEGORY(NVDS_APP);

namespace {
bool fail(std::string* error, const std::string& message) {
  if (error)
    *error = message;
  return false;
}

void set_batch_query_contract(GstElement* element, guint size) {
  GstPad* pad = gst_element_get_static_pad(element, "src");
  gst_pad_add_probe(
      pad,
      GST_PAD_PROBE_TYPE_QUERY_UPSTREAM,
      +[](GstPad*, GstPadProbeInfo* info, gpointer data) -> GstPadProbeReturn {
        GstQuery* query = GST_PAD_PROBE_INFO_QUERY(info);
        if (gst_nvquery_is_batch_size(query)) {
          gst_nvquery_batch_size_set(query, GPOINTER_TO_UINT(data));
          return GST_PAD_PROBE_HANDLED;
        }
        if (gst_nvquery_is_numStreams_size(query)) {
          gst_nvquery_numStreams_size_set(query, GPOINTER_TO_UINT(data));
          return GST_PAD_PROBE_HANDLED;
        }
        return GST_PAD_PROBE_OK;
      },
      GUINT_TO_POINTER(size),
      nullptr);
  gst_object_unref(pad);
}
} // namespace

absl::Status ResolveExperimentStitchingSettings(
    const YAML::Node& config,
    bool automatic_high_bit_depth,
    hm::playtracker_replay::StitchingMedia* media,
    const YAML::Node& baseline,
    const YAML::Node& user,
    bool resolved_native_launch,
    std::optional<double> recorded_rotation) {
  try {
    const auto blend = hm::stitching::ResolveBlendSettings(baseline, user, config);
    if (!blend.ok())
      return blend.status();
    const auto mode = hm::stitching::ParseBlendMode(blend->mode);
    if (!mode.ok())
      return mode.status();
    media->blend_mode = hm::stitching::BlendModeName(*mode);
    media->blend_feather_fraction = blend->feather_fraction;
    media->rotation = 0;
    for (const char* path :
         {"pipeline.hmstitcher.post-stitch-rotate-degrees",
          "pipeline.hmstitcher.post_stitch_rotate_degrees",
          "stitching.post_stitch_rotate_degrees"}) {
      const auto value = hm::get_node(config, path);
      if (value && !value->IsNull()) {
        media->rotation = value->as<double>();
        break;
      }
    }
    if (recorded_rotation)
      media->rotation = *recorded_rotation;
    media->high_bit_depth = automatic_high_bit_depth;
    for (const char* path :
         {"pipeline.hmstitcher.properties.high-bit-depth", "hstream_ui.camera_controls.Use_10_Bit_Grading"}) {
      const auto value = hm::get_node(config, path);
      if (!value || value->IsNull())
        continue;
      std::string mode = value->as<std::string>();
      std::transform(mode.begin(), mode.end(), mode.begin(), [](unsigned char c) { return std::tolower(c); });
      if (mode == "true" || mode == "1")
        media->high_bit_depth = true;
      else if (mode == "false" || mode == "0")
        media->high_bit_depth = false;
      else if (mode != "auto")
        return absl::InvalidArgumentError(std::string(path) + " must be auto, true, false, 1, or 0");
      break;
    }
    auto tone = [&](const char* ui_name, const char* native_name, bool hundredths = false, bool boolean = false) {
      const std::string active = media->high_bit_depth ? "hmstitcher" : "hmplaycropper";
      const std::string other = media->high_bit_depth ? "hmplaycropper" : "hmstitcher";
      const std::string tone_key = std::string("video_out.tone.") +
          (std::string(ui_name) == "Bring_Up_Shadows"              ? "shadow_lift_percent"
               : std::string(ui_name) == "Lift_Shadow_Black_Point" ? "lift_shadow_black_point"
                                                                   : "exposure");
      const std::string ui_path = std::string("hstream_ui.camera_controls.") + ui_name;
      const std::string active_path = "pipeline." + active + ".properties." + native_name;
      const std::string other_path = "pipeline." + other + ".properties." + native_name;
      // Native launch envelopes archive the values the configurator already
      // selected and wrote into both elements. Those active values are final;
      // their lower-precedence canonical inputs must not win a second time.
      const std::vector<std::string> paths = resolved_native_launch
          ? std::vector<std::string>{active_path, other_path, tone_key, ui_path}
          : std::vector<std::string>{tone_key, ui_path, active_path, other_path};
      for (const auto& path : paths) {
        const auto value = hm::get_node(config, path);
        if (!value || value->IsNull())
          continue;
        if (boolean) {
          std::string raw = value->as<std::string>();
          std::transform(raw.begin(), raw.end(), raw.begin(), [](unsigned char c) { return std::tolower(c); });
          if (raw == "true" || raw == "1")
            return 1.0;
          if (raw == "false" || raw == "0")
            return 0.0;
          throw std::invalid_argument(path + " must be true, false, 1, or 0");
        }
        return value->as<double>() / (path == ui_path && hundredths ? 100.0 : 1.0);
      }
      return 0.0;
    };
    media->exposure = tone("Exposure_x100", "exposure", true);
    media->shadow_lift = tone("Bring_Up_Shadows", "shadow-lift");
    media->shadow_lift_black_point = tone("Lift_Shadow_Black_Point", "shadow-lift-black-point", false, true) != 0;
    if (!std::isfinite(media->rotation) || !std::isfinite(media->exposure) || media->exposure < 0 ||
        media->exposure > 1.3 || !std::isfinite(media->shadow_lift) || media->shadow_lift < 0 ||
        media->shadow_lift > 100)
      return absl::InvalidArgumentError("Recorded stitching rotation or color settings are invalid");
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid recorded stitching settings: ") + error.what());
  }
}

YAML::Node ExperimentLaunchConfiguration(const std::string& contents, bool* native_launch) {
  const YAML::Node document = YAML::Load(contents);
  const std::string schema = document["schema"].as<std::string>("");
  if (native_launch)
    *native_launch = !schema.empty();
  if (!schema.empty()) {
    const YAML::Node resolved = document["resolved"];
    if (schema != "hstream-run-configuration-v1" || !resolved || !resolved.IsMap())
      throw std::invalid_argument("The selected recording has an unsupported launch configuration");
    const YAML::Node layers = document["input-layers"];
    const YAML::Node defaults = layers ? layers["defaults"] : YAML::Node();
    if (defaults && defaults.IsMap())
      throw std::invalid_argument("AMD launch recordings are not supported by Camera Experiments replay");
    return resolved;
  }
  const YAML::Node game = document["game"];
  if (!document.IsMap() || !game || !game.IsMap())
    throw std::invalid_argument("The selected recording has an unsupported launch configuration");
  return document;
}

std::vector<std::string> ExperimentLaunchCameraFiles(
    const YAML::Node& resolved,
    const YAML::Node& game,
    unsigned camera,
    bool staged_media) {
  if (camera >= 2)
    throw std::invalid_argument("Camera index must be left or right");
  if (!staged_media) {
    const YAML::Node launch = [&]() -> YAML::Node {
      const auto pipeline = resolved["pipeline"];
      if (!pipeline || !pipeline.IsMap())
        return {};
      const auto source = pipeline[camera == 0 ? "source0" : "source1"];
      if (!source || !source.IsMap())
        return {};
      return source["uri-list"];
    }();
    if (launch && launch.IsSequence() && launch.size() != 0) {
      std::vector<std::string> files;
      for (const auto& entry : launch) {
        const std::string uri = entry.as<std::string>();
        const QUrl url(QString::fromStdString(uri));
        if (uri.rfind("file://", 0) != 0 || url.scheme() != "file" ||
            (!url.host().isEmpty() && url.host().compare("localhost", Qt::CaseInsensitive) != 0))
          throw std::invalid_argument("Recorded camera URI is not a local file");
        // Native launch events store file:// followed by the raw path. Prefer
        // that exact file, and decode only a genuinely encoded URI fallback.
        const std::string raw = uri.substr(7);
        if (url.host().isEmpty() && std::filesystem::is_regular_file(raw)) {
          files.push_back(raw);
          continue;
        }
        // An unescaped fragment/query delimiter can truncate GLib's decoded
        // path to an unrelated existing file. Only an exact raw file may use
        // that spelling; percent-encoded delimiters still decode normally.
        const bool literal_delimiter = raw.find_first_of("#?") != std::string::npos;
        if (literal_delimiter && !url.host().isEmpty())
          throw std::invalid_argument("Recorded camera URI has an unescaped fragment or query delimiter");
        GError* error = nullptr;
        gchar* decoded = g_filename_from_uri(uri.c_str(), nullptr, &error);
        if (error)
          g_error_free(error);
        if (decoded && !literal_delimiter && (!url.host().isEmpty() || std::filesystem::is_regular_file(decoded))) {
          // Keep a decoded localhost target even when it is missing. A raw
          // localhost/... fallback would name an unrelated game-relative file.
          files.emplace_back(decoded);
        } else if (url.host().isEmpty()) {
          files.push_back(raw);
        } else {
          throw std::invalid_argument("Recorded localhost camera URI could not be decoded");
        }
        g_free(decoded);
      }
      return files;
    }
  }
  const YAML::Node saved = game["videos"][camera == 0 ? "left" : "right"];
  if (!saved.IsSequence() || saved.size() == 0)
    throw std::invalid_argument("The recording has no launch camera playlist");
  std::vector<std::string> files;
  for (const auto& entry : saved)
    files.push_back(entry.as<std::string>());
  return files;
}

std::vector<std::string> ExperimentDirectHockeyMonCameraFiles(
    const YAML::Node& resolved,
    const YAML::Node& game,
    unsigned camera,
    const std::string& directory) {
  if (camera >= 2)
    throw std::invalid_argument("Camera index must be left or right");
  const auto archived = resolved["source_video_paths"];
  if (archived && archived.IsSequence() && archived.size() != 0) {
    std::vector<std::string> actual;
    for (const auto& entry : archived) {
      const std::string path = entry.as<std::string>();
      if (path.empty())
        throw std::invalid_argument("Recorded launch camera path is empty");
      actual.push_back(path);
    }
    if (actual.size() == 2)
      return {actual[camera]};
    if (actual.size() < 2)
      throw std::invalid_argument("Direct recording does not have two launch cameras");
    const auto saved_left = game["videos"]["left"].as<std::vector<std::string>>();
    const auto saved_right = game["videos"]["right"].as<std::vector<std::string>>();
    auto normalized = [&](const std::string& value) {
      std::filesystem::path path(value);
      if (path.is_relative())
        path = std::filesystem::path(directory) / path;
      return path.lexically_normal().string();
    };
    std::vector<std::string> saved = saved_left;
    saved.insert(saved.end(), saved_right.begin(), saved_right.end());
    if (saved.size() == actual.size()) {
      const bool matches = std::equal(
          saved.begin(), saved.end(), actual.begin(), [&](const std::string& left, const std::string& right) {
            return normalized(left) == normalized(right);
          });
      if (matches)
        return camera == 0 ? saved_left : saved_right;
    }
    throw std::invalid_argument(
        "Direct recording's launch chapters cannot be partitioned between cameras; select its uncropped stitched archive");
  }
  const auto saved = game["videos"][camera == 0 ? "left" : "right"];
  if (!saved || !saved.IsSequence() || saved.size() == 0)
    throw std::invalid_argument("The recording has no launch camera playlist");
  return saved.as<std::vector<std::string>>();
}

bool ExperimentStitchingGenerationRequired(
    bool native_launch,
    bool sqlite_recording,
    bool archived,
    const std::string& output_generation) {
  return (native_launch && archived) || (sqlite_recording && !archived) || !output_generation.empty();
}

std::string ExperimentCameraUri(const std::string& path) {
  return QUrl::fromLocalFile(QString::fromStdString(path))
      .toString(QUrl::FullyEncoded)
      .replace(';', "%3B")
      .toUtf8()
      .toStdString();
}

absl::Status ValidateExperimentStitchingGeneration(
    const std::string& recorded_generation,
    const std::string& artifact_generation,
    double rotation,
    unsigned width,
    unsigned height) {
  if (recorded_generation.empty())
    return absl::FailedPreconditionError(
        "The recording has no stitched-output identity; select its uncropped stitched archive");
  auto generation = hm::stitching::stitched_output_generation_id(artifact_generation, rotation, width, height);
  auto generation_without_dimensions = hm::stitching::stitched_output_generation_id(artifact_generation, rotation);
  if (!generation.ok())
    return generation.status();
  if (!generation_without_dimensions.ok())
    return generation_without_dimensions.status();
  if (recorded_generation != *generation && recorded_generation != *generation_without_dimensions)
    return absl::FailedPreconditionError(
        "The selected stitching maps or rotation differ from this recording; select its uncropped stitched archive");
  return absl::OkStatus();
}

double ExperimentCameraOffsetNs(
    const YAML::Node& config,
    unsigned camera,
    double fps,
    bool archived,
    bool direct_hockeymon) {
  if (camera >= 2)
    throw std::invalid_argument("Camera index must be left or right");
  const char* side = camera == 0 ? "left" : "right";
  const auto saved_offset = [&](const YAML::Node& root) -> YAML::Node {
    if (!root || !root.IsMap())
      return {};
    const auto stitching = root["stitching"];
    if (!stitching || !stitching.IsMap())
      return {};
    const auto offsets = stitching["frame_offsets"];
    if (!offsets || !offsets.IsMap())
      return {};
    return offsets[side];
  };
  const YAML::Node game = config["game"];
  const YAML::Node nested_offset = game && game.IsMap() ? saved_offset(game) : YAML::Node();
  const YAML::Node top_level_offset = saved_offset(config);
  // Direct HockeyMON normalization preserves an existing top-level value when
  // it migrates nested stitching settings. Native fallback retains its mapping.
  const YAML::Node& offset = direct_hockeymon
      ? (top_level_offset && !top_level_offset.IsNull() ? top_level_offset : nested_offset)
      : (nested_offset && !nested_offset.IsNull() ? nested_offset : top_level_offset);
  const YAML::Node archived_offset = [&]() -> YAML::Node {
    const auto pipeline = config["pipeline"];
    if (!pipeline || !pipeline.IsMap())
      return {};
    const auto stitcher = pipeline["hmstitcher"];
    if (!stitcher || !stitcher.IsMap())
      return {};
    return stitcher[camera == 0 ? "left-frame-offset-ns" : "right-frame-offset-ns"];
  }();
  double ns = 0;
  if (!std::isfinite(fps) || fps <= 0)
    throw std::invalid_argument("Camera frame rate or synchronization offset is invalid");
  if (archived && archived_offset && archived_offset.IsScalar()) {
    ns = static_cast<double>(archived_offset.as<uint64_t>());
  } else {
    if (!offset || !offset.IsScalar())
      throw std::invalid_argument("The game needs its recorded synchronization offsets");
    // Match Configurator::apply_frame_offsets_and_sizes: offsets in YAML are
    // decimal frames, not seconds, and conversion truncates to ns.
    ns = offset.as<double>() / fps * GST_SECOND;
  }
  if (!std::isfinite(ns) || ns < 0 || ns > G_MAXINT64)
    throw std::invalid_argument("Camera frame rate or synchronization offset is invalid");
  return ns;
}

absl::StatusOr<hm::playtracker_replay::StitchingMedia> PrepareExperimentSources(
    const std::string& directory,
    unsigned width,
    unsigned height,
    const hm::playtracker_replay::PrepareOptions& recording,
    bool staged_media,
    const std::string& output_generation,
    std::optional<double> post_stitch_rotation) {
  namespace fs = std::filesystem;
  try {
    hm::playtracker_replay::StitchingMedia media;
    media.directory = fs::absolute(directory).string();
    const QString manifest = QString::fromStdString(recording.manifest_path);
    const bool sqlite_recording = manifest.endsWith(".db") || manifest.endsWith(".sqlite");
    QFile file(QString::fromStdString((fs::path(media.directory) / "_hockeymon/config.yaml").string()));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024)
      return absl::InvalidArgumentError("Select the game directory containing the recorded camera configuration");
    media.config_contents = file.readAll().toStdString();
    YAML::Node config = YAML::Load(media.config_contents);
    const YAML::Node staged_config = YAML::Clone(config);
    std::optional<YAML::Node> archived;
    bool native_launch = false;
    if (const auto contents = CameraExperimentRecordingRunConfiguration(recording)) {
      archived.emplace(ExperimentLaunchConfiguration(*contents, &native_launch));
      config = *archived;
      media.config_contents = *contents;
    }
    // Web workers rebase admitted source-run media into the job root. Keep
    // archived timing/render settings, but open only those staged playlists.
    const auto game = staged_media && archived ? staged_config["game"] : config["game"];
    for (unsigned i = 0; i < 2; ++i) {
      const char* side = i == 0 ? "left" : "right";
      std::vector<std::string> files;
      if (!archived)
        files = game["videos"][side].as<std::vector<std::string>>();
      else if (native_launch || staged_media)
        files = ExperimentLaunchCameraFiles(config, game, i, staged_media);
      else
        files = ExperimentDirectHockeyMonCameraFiles(config, game, i, media.directory);
      if (files.empty())
        return absl::InvalidArgumentError(
            "The game needs its recorded left/right playlists and synchronization offsets");
      auto& camera = media.cameras[i];
      for (const auto& entry : files) {
        fs::path path(entry);
        if (path.is_relative())
          path = fs::path(media.directory) / path;
        if (!std::filesystem::is_regular_file(path))
          return absl::NotFoundError("Original camera chapter is missing: " + path.string());
        camera.files.push_back(path.string());
      }
      QProcess probe;
      probe.start(
          "ffprobe",
          {"-v",
           "error",
           "-select_streams",
           "v:0",
           "-show_entries",
           "stream=width,height,avg_frame_rate",
           "-of",
           "json",
           QString::fromStdString(camera.files.front())});
      if (!probe.waitForStarted(3000) || !probe.waitForFinished(10000) || probe.exitCode() != 0) {
        probe.kill();
        probe.waitForFinished(1000);
        return absl::InvalidArgumentError("Could not inspect original camera video with ffprobe");
      }
      const auto streams = QJsonDocument::fromJson(probe.readAllStandardOutput()).object()["streams"].toArray();
      if (streams.empty())
        return absl::InvalidArgumentError("Original camera file contains no video");
      const auto video = streams.first().toObject();
      const auto rate = video["avg_frame_rate"].toString().split('/');
      const double fps = rate.size() == 2 ? rate[0].toDouble() / rate[1].toDouble() : 0;
      const double ns =
          ExperimentCameraOffsetNs(config, i, fps, static_cast<bool>(archived), archived && !native_launch);
      const int camera_width = video["width"].toInt();
      const int camera_height = video["height"].toInt();
      if (camera_width <= 0 || camera_height <= 0)
        return absl::InvalidArgumentError("Camera video dimensions are invalid");
      camera.width = camera_width;
      camera.height = camera_height;
      camera.offset_ns = static_cast<std::uint64_t>(ns);
    }
    bool automatic_high_bit_depth = true;
    for (const auto& camera : media.cameras) {
      for (const auto& path : camera.files) {
        const auto depth = hm::getVideoBitDepth(path);
        automatic_high_bit_depth = automatic_high_bit_depth && depth.has_value() && *depth >= 10;
      }
    }
    const auto baseline = hm::baseline_config::load();
    if (!baseline.ok())
      return baseline.status();
    const auto user = hm::user_config::load_or_create();
    if (!user.ok())
      return user.status();
    const auto settings = ResolveExperimentStitchingSettings(
        config,
        automatic_high_bit_depth,
        &media,
        archived ? YAML::Node() : baseline->values,
        archived ? YAML::Node() : *user,
        native_launch,
        archived && !native_launch ? post_stitch_rotation : std::optional<double>{});
    if (!settings.ok())
      return settings;
    if (archived) {
      const auto cap = config["pipeline"]["hmstitcher"]["properties"]["max-output-width"];
      if (cap && !cap.IsNull())
        media.max_output_width = cap.as<size_t>();
    }
    {
      // Replay the published maps at their original cap, even when current
      // next-run settings ask for a different one. The subsequent locked load
      // still validates dimensions and freezes the complete artifact revision.
      auto lock = hm::stitching::try_lock_canvas_constraint_artifacts(media.directory);
      if (!lock.ok())
        return lock.status();
      if (!*lock)
        return absl::UnavailableError("Stitching calibration is changing; prepare the experiment again");
      auto provenance = hm::stitching::HuginProject::ReadCanvasProvenanceLocked(media.directory);
      if (!provenance.ok())
        return provenance.status();
      if (provenance->has_value() && !media.max_output_width)
        media.max_output_width = (**provenance).max_output_width;
    }
    auto artifacts = hm::stitching::lock_validated_stitching_artifacts(media.directory, media.max_output_width);
    if (!artifacts.ok())
      return artifacts.status();
    if (!artifacts->artifact_lock)
      return absl::FailedPreconditionError(
          "The recorded stitching maps are missing; select the corresponding game directory");
    if (artifacts->canvas_size.width != width || artifacts->canvas_size.height != height)
      return absl::FailedPreconditionError(
          "These stitching maps produce " + std::to_string(artifacts->canvas_size.width) + "x" +
          std::to_string(artifacts->canvas_size.height) + "; the recording uses " + std::to_string(width) + "x" +
          std::to_string(height) + ". Select the maps used for this recording.");
    if (ExperimentStitchingGenerationRequired(
            native_launch, sqlite_recording, static_cast<bool>(archived), output_generation)) {
      if (output_generation.empty())
        return absl::FailedPreconditionError(
            "The selected recording segment has no stitched-output identity; select its uncropped stitched archive");
      auto rotation = hm::stitching::stitched_output_generation_rotation(output_generation, artifacts->generation_id);
      if (!rotation.ok())
        return rotation.status();
      media.rotation = *rotation;
      auto generation = ValidateExperimentStitchingGeneration(
          output_generation, artifacts->generation_id, media.rotation, width, height);
      if (!generation.ok())
        return generation;
    }
    gchar* digest = g_compute_checksum_for_string(
        G_CHECKSUM_SHA256, artifacts->artifact_revision.data(), artifacts->artifact_revision.size());
    media.artifact_revision = digest;
    g_free(digest);
    // Preserve the inputs if Save trial is pointed at a calibration file
    // (including a hard-link alias outside the game directory).
    for (const auto& entry : fs::directory_iterator(fs::path(media.directory) / "_hockeymon")) {
      const auto extension = entry.path().extension();
      const auto name = entry.path().filename();
      if (entry.is_regular_file() &&
          (extension == ".tif" || extension == ".png" || extension == ".pto" || name == "stitching_canvas_provenance" ||
           name == "stitching_generation_id"))
        media.artifact_paths.push_back(entry.path().string());
    }
    media.artifact_paths.push_back((fs::path(media.directory) / "_hockeymon/rink-map.yaml").string());
    return media;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Could not prepare original camera inputs: ") + error.what());
  }
}

struct CameraExperimentSource::Impl {
  std::unique_ptr<NvDsSrcParentBin> sources = std::make_unique<NvDsSrcParentBin>();
  NvDsSourceConfig configs[2]{};
  GstElement* root{nullptr};
};

CameraExperimentSource::CameraExperimentSource() : impl_(std::make_unique<Impl>()) {}
CameraExperimentSource::~CameraExperimentSource() {
  if (impl_->root)
    gst_object_unref(impl_->root);
  release_uri_playlist_generation_state(impl_->sources.get());
  for (auto& config : impl_->configs) {
    g_free(config.uri);
    g_free(config.uri_list);
  }
}

bool CameraExperimentSource::Build(
    GstElement* graph,
    const hm::playtracker_replay::StitchingMedia& media,
    std::uint64_t start_ns,
    std::string* error) {
  auto& s = *impl_;
  static std::once_flag category;
  std::call_once(
      category, [] { GST_DEBUG_CATEGORY_INIT(NVDS_APP, "hstream-experiment", 0, "Camera experiment sources"); });
  s.root = gst_bin_new("experiment-original-cameras");
  gst_object_ref_sink(s.root);
  gst_bin_add(GST_BIN(graph), s.root);
  for (unsigned i = 0; i < 2; ++i) {
    auto& config = s.configs[i];
    config.type = NV_DS_SOURCE_URI_MULTIPLE;
    config.enable = TRUE;
    config.camera_id = config.source_id = i;
    config.camera_width = media.cameras[i].width;
    config.camera_height = media.cameras[i].height;
    config.num_extra_surfaces = 1;
    QStringList uris;
    for (const auto& path : media.cameras[i].files)
      uris.push_back(QString::fromStdString(ExperimentCameraUri(path)));
    if (uris.empty())
      return fail(error, "The original camera playlist is empty");
    config.uri = g_strdup(uris.front().toUtf8().constData());
    config.uri_list = g_strdup(uris.join(';').toUtf8().constData());
  }
  const bool created = create_multi_source_bin(2, s.configs, s.sources.get());
  if (s.sources->bin)
    gst_bin_add(GST_BIN(s.root), s.sources->bin);
  if (!created)
    return fail(error, "Could not create the production camera source graph");
  // Build runs on the preview worker, before any decoder starts. Callback
  // ownership transfers back to Qt's GLib context when Poll resumes it.
  if (!defer_uri_playlist_main_context_callbacks(s.sources.get()))
    return fail(error, "Could not defer camera source callbacks");
  g_object_set(s.sources->streammux, "batch-size", 2U, "sync-inputs", FALSE, nullptr);
  // The SDK mux holds its batch mutex while pushing events. A concurrent
  // converter CAPS query acquires that mutex under a pad stream lock, which
  // can deadlock a flushing seek. This graph has a fixed two-camera batch.
  set_batch_query_contract(s.sources->streammux, 2);
  if (!configure_uri_playlist_initial_offsets(
          s.sources.get(),
          media.cameras[0].offset_ns,
          media.cameras[1].offset_ns,
          media.cameras[0].offset_ns <= media.cameras[1].offset_ns ? 0 : 1,
          start_ns) ||
      !arm_uri_playlist_initial_seeks(s.sources.get()))
    return fail(error, "The selected passage is outside the original camera playlists");
  GstElement* converter = gst_element_factory_make("nvvideoconvert", nullptr);
  GstElement* capsfilter = gst_element_factory_make("capsfilter", nullptr);
  GstElement* stitcher = gst_element_factory_make("videoprep", "experiment-stitcher");
  for (auto* element : {converter, capsfilter, stitcher})
    if (element)
      gst_bin_add(GST_BIN(s.root), element);
  if (!converter || !capsfilter || !stitcher)
    return fail(error, "Could not create the GPU stitcher");
  g_object_set(converter, "nvbuf-memory-type", 2U, "compute-hw", 1U, "output-buffers", 2U, nullptr);
  GstCaps* caps = gst_caps_from_string(
      media.high_bit_depth ? "video/x-raw(memory:NVMM),format=RGB10A2_LE" : "video/x-raw(memory:NVMM),format=RGBA");
  g_object_set(capsfilter, "caps", caps, nullptr);
  gst_caps_unref(caps);
  std::ostringstream properties;
  properties.precision(17);
  properties << "one-pass-mode=0;configure-only=0;show=0;stitch-compute-precision=fp16;expected-artifact-revision="
             << media.artifact_revision << ";left-frame-offset-ns=" << media.cameras[0].offset_ns
             << ";right-frame-offset-ns=" << media.cameras[1].offset_ns << ";blend-mode=" << media.blend_mode
             << ";blend-feather-fraction=" << media.blend_feather_fraction
             << ";post-stitch-rotate-degrees=" << media.rotation << ";high-bit-depth=" << media.high_bit_depth
             << ";exposure=" << (media.high_bit_depth ? media.exposure : 0.0)
             << ";shadow-lift=" << (media.high_bit_depth ? media.shadow_lift : 0.0)
             << ";shadow-lift-black-point=" << (media.high_bit_depth && media.shadow_lift_black_point);
  properties << ";max-output-width=" << media.max_output_width;
  g_object_set(
      stitcher,
      "plugin-type",
      "hmstitcher",
      "config-file",
      media.directory.c_str(),
      "num-output-buffers",
      2U,
      "num-batch-buffers",
      1U,
      "high-bit-depth",
      media.high_bit_depth ? TRUE : FALSE,
      "high-bit-depth-output",
      FALSE,
      "post-stitch-rotate-degrees",
      media.rotation,
      "plugin-private-config",
      properties.str().c_str(),
      nullptr);
  if (!gst_element_link_many(s.sources->bin, converter, capsfilter, stitcher, nullptr))
    return fail(error, "Could not link the original cameras to the GPU stitcher");
  // Stitching collapses the stereo batch to one panorama. Downstream
  // converters must query that output contract, not the two-camera mux.
  set_batch_query_contract(stitcher, 1);
  GstPad* output = gst_element_get_static_pad(stitcher, "src");
  const bool ghosted = gst_element_add_pad(s.root, gst_ghost_pad_new("src", output));
  gst_object_unref(output);
  return ghosted || fail(error, "Could not expose the stitched experiment frames");
}

GstElement* CameraExperimentSource::output() const {
  return impl_->root;
}
void CameraExperimentSource::Suspend() {
  suspend_uri_playlist_main_context_callbacks(impl_->sources.get());
}
void CameraExperimentSource::Resume() {
  resume_uri_playlist_main_context_callbacks(impl_->sources.get());
}
void CameraExperimentSource::Cancel() {
  cancel_uri_playlist_frame_barrier(impl_->sources.get());
}
bool CameraExperimentSource::Position() {
  return seek_uri_playlist_initial_positions(impl_->sources.get());
}
