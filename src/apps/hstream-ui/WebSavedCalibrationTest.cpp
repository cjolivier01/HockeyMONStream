#include <opencv2/imgcodecs.hpp>
#include <sys/stat.h>
#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <QtGui/QGuiApplication>
#include <array>
#include <fstream>
#include <functional>
#include <iostream>
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/stitching/AutoInputLens.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "src/apps/hstream-ui/WebCalibrationControls.h"
#include "src/apps/hstream-ui/WebJobSpec.h"
namespace fs = std::filesystem;
namespace {
using namespace hm::stitching;
void require(const absl::Status& status) {
  if (!status.ok())
    throw std::runtime_error(status.ToString());
}
template <typename T>
T value(absl::StatusOr<T> result) {
  require(result.status());
  return std::move(*result);
}
void write(const fs::path& path, const std::string& bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << bytes;
}
StitchingBackendChoices choices(const YAML::Node& config) {
  StitchingBackendChoices result;
  result.control_point_matcher = ControlPointMatcherName(value(resolve_control_point_matcher(config)));
  result.mapping_backend = config["stitching"]["mapping_backend"].as<std::string>();
  result.projection = config["stitching"]["projection"].as<std::string>();
  result.run_autooptimizer = config["stitching"]["run_autooptimizer"].as<bool>();
  result.projection_parameters =
      value(read_stitch_projection_parameters(config, value(ParseStitchProjection(result.projection))));
  result.projection_framing = value(read_stitch_projection_framing(config));
  result.camera = value(read_stitch_camera_selection(config));
  result.control_point_resolution = value(read_control_point_resolution(config));
  result.control_point_selection = value(read_control_point_selection(config));
  result.control_point_filtering = value(read_control_point_filtering(config));
  result.control_point_execution_provider = value(read_control_point_execution_provider(config));
  result.calibration_frame_selection_fingerprint = value(player_frame_selection_fingerprint(config));
  result.manual_control_point_fingerprint = value(manual_control_point_fingerprint(config));
  return result;
}

YAML::Node fixture(const fs::path& root) {
  fs::create_directories(root);
  auto config = YAML::Clone(value(hm::baseline_config::load()).values);
  config["stitching"]["calibration_frame_count"] = 2;
  // Pin the matcher so this fixture keeps exercising a resolution-bearing
  // neural backend rather than following the shipped baseline default.
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  config["stitching"]["control_point_resolution"] = "native";
  write_control_point_filtering(config, {false, false});
  config["stitching"]["control_point_execution_provider"] = "cpu";
  config["stitching"]["max_output_width"] = 0;
  config["stitching"]["max_output_dimension"] = 0;
  config["stitching"]["rink_config"] = "";
  StitchProjectionFraming framing;
  framing.rotation_degrees = {0, -15, 3};
  write_stitch_projection_framing(config, framing);
  write_stitch_camera_selection(config, {"gopro-mission-1", 109, 64});
  auto state = config["hstream_ui"]["stitching_calibration"];
  state["status"] = "complete";
  state["invalidation_id"] = "completed-solve";
  state["control_points"] = 1500;
  state["frame_count"] = 2;
  require(reserve_stitching_backend_generation_in_config(config, "completed-solve", choices(config)));
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    write(
        root / "_hockeymon" / name,
        "p f19 w64 h32 v180\ni w512 h256 f0 v109 r0 p0 y0 n\"left.png\"\ni w512 h256 f0 v109 r0 p0 y45 n\"right.png\"\nc n0 N1 x1 y2 X3 Y4 t0\n");
  for (const char* name :
       {"mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"})
    if (!cv::imwrite((root / "_hockeymon" / name).string(), cv::Mat(32, 64, CV_16UC1, cv::Scalar(1))))
      throw std::runtime_error("Cannot create TIFF fixture");
  for (const char* name : {"left.png", "right.png", "seam_file.png"})
    if (!cv::imwrite((root / "_hockeymon" / name).string(), cv::Mat(256, 512, CV_8UC3, cv::Scalar(1, 2, 3))))
      throw std::runtime_error("Cannot create PNG fixture");
  return config;
}

void provenance(
    const fs::path& root,
    const std::string& fingerprint = {},
    const std::string& diagnostics = {},
    StitchProjection projection = StitchProjection::kGeneralPanini,
    double horizontal_fov = 180) {
  const auto parameters = FormatStitchProjectionParameters(DefaultStitchProjectionParameters(projection));
  write(
      root / "_hockeymon/stitching_canvas_provenance",
      "version=10\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=64\nsource-canvas-height=32\n"
      "canvas-width=64\ncanvas-height=32\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n"
      "mapping-backend=nona\nprojection=" +
          std::string(StitchProjectionName(projection)) +
          "\nprojection-parameters=" + (parameters.empty() ? "none" : parameters) +
          "\nprojection-auto-fov=0\n"
          "projection-horizontal-fov=" +
          std::to_string(horizontal_fov) +
          "\nprojection-auto-canvas=1\nprojection-auto-crop=0\n"
          "camera-configuration=gopro-mission-1\ncamera-horizontal-fov=109\ncamera-vertical-fov=64\n"
          "control-point-matcher=superpoint-lightglue\nakaze-calibration-fingerprint=not-applicable\n"
          "projection-rotation-0=0\nprojection-rotation-1=-15\nprojection-rotation-2=3\n"
          "projection-crop-0=0\nprojection-crop-1=1\nprojection-crop-2=0\nprojection-crop-3=1\n"
          "control-point-resolution=native\ncalibration-frame-selection=" +
          (fingerprint.empty() ? "none" : fingerprint) +
          "\ncalibration-frame-diagnostics=" + (diagnostics.empty() ? "none" : diagnostics) + "\n");
}

QJsonObject invoke(
    const QString& binary,
    const fs::path& root,
    const char* operation,
    const QJsonObject& payload,
    bool success = true,
    const QJsonArray& authorized_media = {}) {
  fs::remove(root / "operation-result.json");
  hm::web::WriteObject(
      root / "operation-request.json",
      {{"schema", 1},
       {"run_id", "saved-view-contract"},
       {"operation", operation},
       {"root", QString::fromStdString(root.string())},
       {"game_dir", "game"},
       {"authorized_media", authorized_media},
       {"payload", payload}});
  QProcess child;
  child.start(binary, {"--request", QString::fromStdString((root / "operation-request.json").string())});
  if (!child.waitForFinished(120000)) {
    child.kill();
    throw std::runtime_error("Saved view timed out");
  }
  if ((child.exitCode() == 0) != success) {
    std::cerr << child.readAllStandardOutput().constData() << child.readAllStandardError().constData();
    throw std::runtime_error("Unexpected saved view outcome");
  }
  const auto receipt = hm::web::ReadObject(root / "operation-result.json");
  if (success) {
    for (const auto& item : receipt.value("artifacts").toArray()) {
      const auto artifact = item.toObject();
      struct stat info{};
      const auto path = root / artifact.value("path").toString().toStdString();
      if (::lstat(path.c_str(), &info) != 0 || artifact.value("inode").toString().toULongLong() != info.st_ino ||
          artifact.value("size").toString().toLongLong() != info.st_size ||
          artifact.value("mtime_ns").toString().toLongLong() !=
              qint64(info.st_mtim.tv_sec) * 1000000000 + info.st_mtim.tv_nsec)
        throw std::runtime_error("Saved-view receipt must pin final artifact identities");
    }
  }
  return receipt.value("result").toObject();
}
void expect(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
  std::ifstream input(path);
  return std::string(std::istreambuf_iterator<char>(input), {});
}
QString digest(const std::string& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(QByteArray::fromStdString(bytes), QCryptographicHash::Sha256).toHex());
}
QJsonObject controls_payload(const fs::path& game, const QJsonObject& before, const QJsonObject& desired) {
  const auto hugin = [&] {
    auto lock = value(lock_canvas_constraint_artifacts(game));
    return value(stitch_artifact_preflight_generation_id_locked(game));
  }();
  const std::string generation = "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(hugin.size()) + "\n" +
      hugin + "post-stitch-rotate-degrees:0\noutput-size:64x32\n";
  auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
  config["rink"]["stitched_output_generation"] = generation;
  config["rink"]["stitched_output_persisted_rotation_degrees"] = 0;
  write(game / "_hockeymon/config.yaml", YAML::Dump(config));
  return {
      {"version", 1},
      {"source",
       QJsonObject{
           {"generation", QString::fromStdString(generation)},
           {"config_sha256", digest(read(game / "_hockeymon/config.yaml"))}}},
      {"before_controls", before},
      {"desired_controls", desired},
      {"defaults", QJsonObject{}},
      {"sources", QJsonArray{}}};
}

YAML::Node selected_frames() {
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 2;
  plan.sources = {{"/selected/left.mp4", 1, 0}, {"/selected/right.mp4", 1, 0}};
  for (const char* key :
       {"source_context",
        "baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "retained";
  for (int i = 0; i < 2; ++i) {
    PlayerFrameObservation frame;
    frame.pair.timeline_pts_ns = i * kPlayerFrameSecond;
    for (int camera = 0; camera < 2; ++camera)
      frame.pair.cameras[camera] = {plan.sources[camera].path, frame.pair.timeline_pts_ns};
    frame.coverage = {0};
    frame.eligible_people = 1;
    frame.size_band_counts = {1, 0, 0};
    frame.quality = 1;
    plan.selected.push_back(frame);
  }
  plan.fingerprint = value(PlayerFrameSelectionFingerprint(plan));
  return PlayerFrameSelectionPlanYaml(plan);
}

void restart_controls_staging(const QString& binary, const fs::path& source) {
  const auto original = read(source / "_hockeymon/config.yaml");
  expect(
      hm::web::Capabilities().value("features").toArray().contains("calibration-controls-restart-v1"),
      "Explicit Restart must advertise its deployment capability");
  for (const bool force : {false, true}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto old = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    old["stitching"].remove("control_point_selection");
    old["hstream_ui"]["stitching_calibration"]["backend_generation"].remove("control_point_selection");
    write(game / "_hockeymon/config.yaml", YAML::Dump(old));
    auto payload = controls_payload(game, {}, {});
    payload["force_reconfigure"] = force;
    const auto result = invoke(binary, root, "calibration-controls-stage", payload);
    expect(
        result.value("pending").toBool() && result.value("start_stage").toString() == (force ? "input" : "features"),
        "Old claims authenticate before Play or Restart adopts the new default");
  }
  for (const std::string evidence : {"none", "manual", "selected-manual"}) {
    for (const std::string action : {"play", "false", "restart", "null", "number", "string", "array", "object"}) {
      if (evidence != "none" && action != "play" && action != "false" && action != "restart")
        continue;
      QTemporaryDir temporary;
      const fs::path root(temporary.path().toStdString()), game = root / "game";
      fs::copy(source, game, fs::copy_options::recursive);
      auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      const bool selected = evidence == "selected-manual", manual = evidence != "none";
      if (selected) {
        config["stitching"]["calibration_frame_selection"] = selected_frames();
        config["stitching"]["calibration_frame_inputs_fingerprint"] =
            config["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>();
      }
      if (manual) {
        config["stitching"]["manual_control_points"] = std::string(64, 'a');
        config["hstream_ui"]["stitching_calibration"]["match_snapshot"] = "manual-evidence";
      }
      config["hstream_ui"]["stitching_calibration"].remove("backend_generation");
      require(reserve_stitching_backend_generation_in_config(config, "completed-solve", choices(config)));
      write(game / "_hockeymon/config.yaml", YAML::Dump(config));
      auto payload = controls_payload(game, {}, {});
      if (action == "false" || action == "restart")
        payload["force_reconfigure"] = action == "restart";
      else if (action == "null")
        payload["force_reconfigure"] = QJsonValue::Null;
      else if (action == "number")
        payload["force_reconfigure"] = 1;
      else if (action == "string")
        payload["force_reconfigure"] = "true";
      else if (action == "array")
        payload["force_reconfigure"] = QJsonArray{true};
      else if (action == "object")
        payload["force_reconfigure"] = QJsonObject{{"value", true}};
      const auto initial = read(game / "_hockeymon/config.yaml");
      const bool restart = action == "restart", success = restart || action == "play" || action == "false";
      const auto result = invoke(binary, root, "calibration-controls-stage", payload, success);
      if (!success) {
        expect(
            read(game / "_hockeymon/config.yaml") == initial && fs::exists(game / "_hockeymon/mapping_0000.tif") &&
                fs::exists(game / "_hockeymon/left.png"),
            "A nonboolean Restart flag must fail before changing config or calibration artifacts");
        continue;
      }
      const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      const auto state = stored["hstream_ui"]["stitching_calibration"];
      expect(
          result.value("pending").toBool() == restart && !result.value("alignment_reused").toBool() &&
              result.value("start_stage").toString() == (restart ? "input" : "") &&
              result.value("cleanup").toString() == (restart ? (selected ? "control-points" : "all") : "none") &&
              result.value("cleanup_completed").toBool() &&
              state["status"].as<std::string>() == (restart ? "pending" : "complete") &&
              (!restart || state["artifacts_invalidated"].as<bool>()),
          "Unchanged Restart must own input regeneration while ordinary Play retains the completed solve");
      expect(
          result.value("retained_selected_frames").toBool() == selected &&
              result.value("retained_manual_matches").toBool() == (manual && !restart) &&
              value(player_frame_selection_fingerprint(stored)) == value(player_frame_selection_fingerprint(config)) &&
              bool(stored["stitching"]["manual_control_points"]) == (manual && !restart) &&
              bool(state["match_snapshot"]) == (manual && !restart) &&
              fs::exists(game / "_hockeymon/mapping_0000.tif") != restart &&
              fs::exists(game / "_hockeymon/left.png") == (!restart || selected),
          "Restart must use native selected-frame retention and manual-match release/cleanup policy");
      expect(
          stored["stitching"]["calibration_frame_count"].as<int>() == 2 && state["frame_count"].as<int>() == 2 &&
              state["control_points"].as<int>() == 1500 &&
              YAML::Dump(stored["stitching"]["projection_framing"]) ==
                  YAML::Dump(config["stitching"]["projection_framing"]) &&
              result.value("config_sha256").toString() == digest(read(game / "_hockeymon/config.yaml")),
          "Restart must preserve sampling/framing and bind the final staged config");
    }
  }
  expect(
      read(source / "_hockeymon/config.yaml") == original,
      "Restart staging changed the immutable selected calibration");
}

void restart_pending_reset(const QString& binary, const fs::path& source, const QJsonObject& reset) {
  const auto original = read(source / "_hockeymon/config.yaml");
  expect(
      reset.value("config_sha256").toString() == digest(original), "Restart fixture must use the exact Reset receipt");
  const auto saved = YAML::Load(original);
  const auto stage = saved["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>();
  for (const std::string failure :
       {"",
        "historical",
        "no-force",
        "missing-marker",
        "owner",
        "stage",
        "status",
        "claim",
        "cleanup",
        "hash",
        "live",
        "reframe"}) {
    if (failure == "reframe" && stage != "canvas")
      continue;
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto config = YAML::Load(original);
    auto state = config["hstream_ui"]["stitching_calibration"];
    if (failure == "historical") {
      config["stitching"].remove("control_point_selection");
      config["hstream_ui"].remove("generated_control_point_selection");
      if (stage == "canvas") {
        state["reframe"]["source_solver"].remove("control_point_selection");
        state["reframe"]["source_backend_generation"].remove("control_point_selection");
      }
    }
    if (failure == "status")
      state["status"] = "complete";
    if (failure == "claim")
      state["backend_generation"] = YAML::Node(YAML::NodeType::Map);
    if (failure == "cleanup")
      state["artifacts_invalidated"] = stage != "canvas";
    if (failure == "live")
      config["rink"]["stitched_output_pending_authorization_id"] = "live-transaction";
    if (failure == "reframe")
      state["reframe"]["desired_owner"] = "unrelated-reframe-owner";
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    const auto initial = read(game / "_hockeymon/config.yaml");
    QJsonObject identity{
        {"generation", QJsonValue::Null}, {"config_sha256", failure == "hash" ? QString(64, '0') : digest(initial)}};
    if (failure != "missing-marker")
      identity["pending_reset"] = QJsonObject{
          {"invalidation_id", failure == "owner" ? QJsonValue("other-owner") : reset.value("invalidation_id")},
          {"start_stage",
           QString::fromStdString(failure == "stage" ? (stage == "input" ? "canvas" : "input") : stage)}};
    const QJsonObject payload{
        {"version", 1},
        {"source", identity},
        {"before_controls", QJsonObject{}},
        {"desired_controls", QJsonObject{}},
        {"defaults", QJsonObject{}},
        {"sources", QJsonArray{}},
        {"force_reconfigure", failure != "no-force"}};
    const bool accepted = failure.empty() || failure == "historical";
    const auto result = invoke(binary, root, "calibration-controls-stage", payload, accepted);
    if (!accepted) {
      expect(
          read(game / "_hockeymon/config.yaml") == initial &&
              read(game / "_hockeymon/mapping_0000.tif") == read(source / "_hockeymon/mapping_0000.tif") &&
              read(game / "_hockeymon/left.png") == read(source / "_hockeymon/left.png"),
          "An unverified pending Reset Restart must preserve the exact config and artifacts");
      continue;
    }
    const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    const auto pending = stored["hstream_ui"]["stitching_calibration"];
    expect(
        result.value("source").toObject() == identity && result.value("pending").toBool() &&
            result.value("start_stage").toString() == "input" && !result.value("alignment_reused").toBool() &&
            result.value("cleanup").toString() == "all" && result.value("cleanup_completed").toBool() &&
            pending["status"].as<std::string>() == "pending" && pending["artifacts_invalidated"].as<bool>() &&
            !pending["reframe"] && !fs::exists(game / "_hockeymon/mapping_0000.tif") &&
            !fs::exists(game / "_hockeymon/left.png") &&
            result.value("invalidation_id") != reset.value("invalidation_id") &&
            result.value("config_sha256").toString() == digest(read(game / "_hockeymon/config.yaml")),
        "A verified pending Reset Restart must retire its exact owner/reframe and stage a new input solve");
    expect(
        YAML::Dump(stored["stitching"]["projection_framing"]) == YAML::Dump(saved["stitching"]["projection_framing"]) &&
            stored["stitching"]["calibration_frame_count"].as<int>() ==
                saved["stitching"]["calibration_frame_count"].as<int>(),
        "Restarting a pending Reset must preserve its accepted framing and sampling choices");
  }
  expect(read(source / "_hockeymon/config.yaml") == original, "Restart changed the selected pending Reset source");
}

void clean_stitching(const QString& binary, const fs::path& source) {
  const auto original = read(source / "_hockeymon/config.yaml");
  for (const char* kind :
       {"clean",
        "hash",
        "directory-alias",
        "artifact-alias",
        "unclaimed-clean",
        "retired-state",
        "pending-view",
        "older-clean",
        "selected-clean"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    config["stitching"]["auto_input_lens_frozen"] = true;
    config["hstream_ui"]["show_crop_dialog"] = true;
    config["hstream_ui"]["show_leveling_dialog"] = true;
    const std::string name(kind);
    if (name == "pending-view") {
      // A staged Reset, or a reframe that stopped: the cleanup itself refuses to
      // delete the alignment such an edit would reuse. An explicit Clean
      // cancels the edit first, as the desktop's and the CLI's do.
      auto state = config["hstream_ui"]["stitching_calibration"];
      state["status"] = "pending";
      state["stale_from"] = "canvas";
      state["artifacts_invalidated"] = true;
      state["reframe"] = "a pending view edit";
    }
    // The record hstream-cli leaves in a game whose camera roles it inferred.
    // The adapter never reads what it holds.
    const auto record_sources = [](YAML::Node& saved) { saved["game"]["stitching"]["source_identity"]["version"] = 1; };
    if (name == "selected-clean") {
      config["stitching"]["calibration_frame_selection"] = selected_frames();
      config["stitching"]["calibration_frame_inputs_fingerprint"] =
          config["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>();
      config["game"]["stitching"]["frame_offsets"]["left"] = 1;
      config["game"]["stitching"]["frame_offsets"]["right"] = 0;
      record_sources(config);
    }
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    const bool rejected = name == "hash" || name == "directory-alias" || name == "artifact-alias";
    if (name == "directory-alias")
      fs::create_directory_symlink(source, game / "cam1");
    if (name == "artifact-alias") {
      fs::remove(game / "_hockeymon/left.png");
      fs::create_symlink(source / "_hockeymon/left.png", game / "_hockeymon/left.png");
    }
    const auto initial = read(game / "_hockeymon/config.yaml");
    const auto cleaned = invoke(
        binary,
        root,
        "calibration-clean",
        {{"config_sha256", name == "hash" ? QString(64, '0') : digest(initial)}},
        !rejected);
    if (rejected) {
      expect(
          read(game / "_hockeymon/config.yaml") == initial && fs::exists(game / "_hockeymon/hm_project.pto"),
          "Rejected Clean must leave private config and calibration untouched");
      continue;
    }
    auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        cleaned.value("cleaned").toBool() &&
            cleaned.value("config_sha256").toString() == digest(read(game / "_hockeymon/config.yaml")) &&
            !fs::exists(game / "_hockeymon/hm_project.pto") && !fs::exists(game / "_hockeymon/mapping_0000.tif") &&
            !fs::exists(game / "_hockeymon/stitching_generation_id") &&
            !stored["hstream_ui"]["stitching_calibration"]["status"] &&
            !stored["hstream_ui"]["stitching_calibration"]["reframe"] &&
            stored["stitching"]["auto_input_lens_frozen"].as<bool>() &&
            stored["hstream_ui"]["stitching_calibration"]["control_points"].as<int>() == 1500 &&
            stored["hstream_ui"]["show_crop_dialog"].as<bool>() &&
            stored["hstream_ui"]["show_leveling_dialog"].as<bool>(),
        "Clean retires the solve while preserving sampling, iteration and frozen optics");
    if (name == "pending-view")
      continue;
    if (name == "retired-state") {
      stored["rink"]["stitched_output_pending_generation"] = "old-generation";
      write(game / "_hockeymon/config.yaml", YAML::Dump(stored));
    }
    const auto recorded = [](const YAML::Node& saved) {
      const auto game = saved["game"];
      const auto stitching = game.IsDefined() && game.IsMap() ? game["stitching"] : YAML::Node();
      return stitching.IsDefined() && stitching.IsMap() && stitching["source_identity"].IsDefined();
    };
    if (name == "selected-clean")
      expect(
          recorded(stored) && stored["game"]["stitching"]["frame_offsets"].IsMap(),
          "Clean with a retained frame selection keeps the offsets and the source record");
    if (name == "older-clean") {
      // An adapter built before the record existed cleaned this game: the
      // record a newer hstream-cli wrote is still there.
      record_sources(stored);
      write(game / "_hockeymon/config.yaml", YAML::Dump(stored));
    }
    QJsonObject identity{
        {"generation", QJsonValue::Null}, {"config_sha256", digest(read(game / "_hockeymon/config.yaml"))}};
    if (name != "unclaimed-clean")
      identity["cleaned"] = true;
    const auto staged = invoke(
        binary,
        root,
        "calibration-controls-stage",
        {{"version", 1},
         {"source", identity},
         {"before_controls", QJsonObject{}},
         {"desired_controls", QJsonObject{}},
         {"defaults", QJsonObject{}},
         {"sources", QJsonArray{}}},
        name == "clean" || name == "older-clean" || name == "selected-clean");
    if (name == "clean" || name == "older-clean" || name == "selected-clean")
      expect(
          staged.value("pending").toBool() && !staged.value("alignment_reused").toBool() &&
              staged.value("start_stage").toString() == "input" && staged.value("cleanup_completed").toBool(),
          "The next Play after Clean must own a fresh input solve, never reuse old alignment");
    const auto launched = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    if (name == "older-clean")
      expect(
          !recorded(launched),
          "A source that an older adapter cleaned must stage without the record that Clean now removes");
    if (name == "selected-clean")
      expect(
          recorded(launched) && launched["game"]["stitching"]["frame_offsets"].IsMap(),
          "Staging a source cleaned with a retained frame selection keeps the offsets and the source record");
  }
  expect(
      read(source / "_hockeymon/config.yaml") == original && fs::exists(source / "_hockeymon/hm_project.pto"),
      "Cleaning private descendants must never change the historical source");
}

void fresh_controls_staging(const QString& binary) {
  for (const std::string failure :
       {"",
        "auto",
        "center",
        "operation-lock",
        "operation-lock-data",
        "operation-lock-alias",
        "journal",
        "hash",
        "generation",
        "state",
        "artifact",
        "directory-alias",
        "artifact-alias",
        "unauthorized",
        "source-role",
        "unclaimed",
        "controls"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::create_directories(game);
    const bool automatic = failure == "auto";
    const bool success = failure.empty() || automatic || failure == "center" || failure == "operation-lock";
    YAML::Node config;
    config["game"]["videos"] = YAML::Node(YAML::NodeType::Map);
    config["hstream_ui"]["video_roles"] = YAML::Node(YAML::NodeType::Map);
    QJsonArray authorized, rows;
    std::vector<std::string> roles{"left", "right"};
    if (failure == "center")
      roles.push_back("center");
    for (const auto& role : roles) {
      const auto relative = automatic
          ? (role == "left" ? std::string("cam3/GH010001.MP4") : std::string("cam4/GH010002.MP4"))
          : role + "/input.mp4";
      const auto original = root / (std::string(role) + ".mp4");
      // Metadata-unavailable recordings exercise the native profile fallback;
      // no decoder or GPU pipeline is started by this configuration operation.
      write(original, "recording without optics metadata");
      fs::create_directories((game / relative).parent_path());
      fs::create_symlink(original, game / relative);
      if (!automatic) {
        config["game"]["videos"][role] = std::vector<std::string>{relative};
        config["hstream_ui"]["video_roles"][role] = std::vector<std::string>{relative};
      }
      authorized.append(QString::fromStdString(original.string()));
      rows.append(
          QJsonObject{
              {"id", QString::fromStdString(role)},
              {"before_role", automatic ? "auto" : QString::fromStdString(role)},
              {"after_role", automatic ? "auto" : QString::fromStdString(role)},
              {"before_alias", QString::fromStdString(relative)},
              {"after_alias", QString::fromStdString(relative)}});
    }
    if (failure == "state")
      config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    if (failure == "operation-lock" || failure == "operation-lock-data")
      write(game / "_hockeymon/.game-operation.lock", failure == "operation-lock" ? "" : "unowned data");
    if (failure == "operation-lock-alias")
      fs::create_symlink(root / "left.mp4", game / "_hockeymon/.game-operation.lock");
    const auto initial = read(game / "_hockeymon/config.yaml");
    QJsonObject source{{"fresh", true}, {"generation", QJsonValue::Null}, {"config_sha256", digest(initial)}};
    if (failure == "hash")
      source["config_sha256"] = QString(64, '0');
    if (failure == "generation")
      source["generation"] = "claimed-old-generation";
    if (failure == "artifact")
      write(game / "_hockeymon/s.png", "prior saved still");
    if (failure == "journal")
      write(game / ".hstream-stitch-journal-v1", "prior transaction");
    if (failure == "directory-alias")
      fs::create_directory_symlink(root, game / "previous");
    if (failure == "artifact-alias")
      fs::create_symlink(root / "left.mp4", game / "_hockeymon/s.png");
    if (failure == "unauthorized")
      authorized.removeLast();
    if (failure == "source-role") {
      auto row = rows[0].toObject();
      row["after_role"] = "right";
      rows[0] = row;
    }
    if (failure == "unclaimed")
      source.remove("fresh");
    const QJsonObject desired{
        {"stitching",
         QJsonObject{
             {"control_point_limit", 2000},
             {"calibration_frame_count", 2},
             {"stitch_frame_time", "00:00:01"},
             {"camera_config", "auto"}}}};
    const QJsonObject payload{
        {"version", 1},
        {"source", source},
        {"before_controls", failure == "controls" ? desired : QJsonObject{}},
        {"desired_controls", desired},
        {"defaults", QJsonObject{}},
        {"sources", rows}};
    const auto staged = invoke(binary, root, "calibration-controls-stage", payload, success, authorized);
    if (!success) {
      expect(
          read(game / "_hockeymon/config.yaml") == initial, "Rejected fresh staging must not change admitted config");
      continue;
    }
    const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        staged.value("pending").toBool() && staged.value("start_stage").toString() == "input" &&
            !staged.value("alignment_reused").toBool() && staged.value("cleanup_completed").toBool(),
        "Fresh source must use the native planner and complete its input-stage cleanup");
    expect(
        !stored["stitching"]["auto_input_lens_frozen"].as<bool>() &&
            stored["hstream_ui"]["stitching_calibration"]["control_points"].as<int>() == 2000 &&
            stored["stitching"]["calibration_frame_count"].as<int>() == 2 &&
            stored["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() ==
                staged.value("invalidation_id").toString().toStdString(),
        "Fresh source must publish checked controls, resolved optics and real native ownership");
    auto reopen_config = YAML::Clone(value(hm::baseline_config::load()).values);
    for (const auto& entry : stored["stitching"])
      reopen_config["stitching"][entry.first.as<std::string>()] = YAML::Clone(entry.second);
    reopen_config["game"] = YAML::Clone(stored["game"]);
    reopen_config["hstream_ui"] = YAML::Clone(stored["hstream_ui"]);
    const auto camera = value(read_stitch_camera_selection(reopen_config));
    const auto reopened = ReadAutoInputLensForGame(game, reopen_config, camera, automatic);
    auto qt_config = YAML::Clone(reopen_config);
    qt_config["stitching"]["auto_input_lens_frozen"] = false;
    const auto qt_reopened = ReadAutoInputLensForGame(game, qt_config, camera, automatic);
    expect(
        reopened.fov_message == qt_reopened.fov_message && reopened.lens_message == qt_reopened.lens_message &&
            reopened.recording_message == qt_reopened.recording_message,
        "Fresh automatic sources must reopen with Qt's metadata resolver, not an invented experiment snapshot");
    expect(
        stored["hstream_ui"]["video_roles"].size() == (automatic ? 0 : roles.size()),
        "Fresh staging must preserve Center metadata and leave Auto orientation to native discovery");
    invoke(binary, root, "calibration-controls-stage", payload, false, authorized);
  }
}

std::string write_crop_evidence(const fs::path& game) {
  auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
  const auto generation = value(stitch_artifact_generation_id_locked(game));
  const auto output = value(stitched_output_generation_id(generation, 0.0, 64, 32));
  auto rink = config["rink"];
  rink["stitched_output_generation"] = output;
  rink["mask_frame"]["manually_reviewed"] = true;
  rink["ice_contours_mask_count"] = 1;
  rink["scoreboard"]["perspective_polygon"] = YAML::Load("[[3, 3], [25, 3], [25, 18], [3, 18]]");
  write(game / "_hockeymon/config.yaml", YAML::Dump(config));
  expect(
      cv::imwrite((game / "_hockeymon/rink_mask_0.png").string(), cv::Mat(32, 64, CV_8UC1, cv::Scalar(255))),
      "Write the reviewed mask for the completed source generation");
  return output;
}

void expect_crop_evidence(const fs::path& game, const YAML::Node& config, const std::string& output) {
  const auto rink = config["rink"];
  expect(
      rink["stitched_output_generation"].as<std::string>("") == output &&
          rink["mask_frame"]["manually_reviewed"].as<bool>(false) &&
          rink["scoreboard"]["perspective_polygon"].size() == 4 &&
          cv::countNonZero(cv::imread((game / "_hockeymon/rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE)) == 64 * 32,
      "Auto reframe staging must retain the previous generation's reviewed ice and scoreboard");
}

void controls_staging(const QString& binary, const fs::path& source) {
  const auto original = read(source / "_hockeymon/config.yaml");
  for (const char* kind :
       {"unchanged",
        "width-alias",
        "budget",
        "camera",
        "view",
        "auto-view",
        "time",
        "count",
        "hash",
        "unknown",
        "cancel",
        "cancel-after-commit",
        "cancel-after-cleanup",
        "roles"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    // The form's hidden default differs from the actual accepted saved view.
    // An unchanged leaf must not replace those accepted leveling angles.
    QJsonObject before{
        {"stitching",
         QJsonObject{
             {"control_point_limit", 1500},
             {"calibration_frame_count", 2},
             {"stitch_frame_time", "00:00:00"},
             {"camera_fov", QJsonObject{{"horizontal_fov", 109}, {"vertical_fov", 64}}},
             {"camera_automation", QJsonObject{{"fov", false}, {"lens", false}}},
             {"projection_framing",
              QJsonObject{{"rotation_degrees", QJsonArray{0, 0, 0}}, {"crop", QJsonArray{0, 1, 0, 1}}}}}}};
    auto desired = before;
    auto stitching = desired.value("stitching").toObject();
    const std::string name(kind);
    if (name == "budget" || name == "cancel-after-commit" || name == "cancel-after-cleanup")
      stitching["control_point_limit"] = 1600;
    if (name == "camera")
      stitching["camera_fov"] = QJsonObject{{"horizontal_fov", 105}, {"vertical_fov", 64}};
    if (name == "view" || name == "auto-view") {
      auto framing = stitching.value("projection_framing").toObject();
      if (name == "auto-view")
        framing["auto_crop"] = true;
      else
        framing["crop"] = QJsonArray{0.1, 0.9, 0.1, 0.9};
      stitching["projection_framing"] = framing;
    }
    if (name == "time")
      stitching["stitch_frame_time"] = "00:00:01";
    if (name == "count")
      stitching["calibration_frame_count"] = 3;
    desired["stitching"] = stitching;
    const std::string retained_output = name == "auto-view" ? write_crop_evidence(game) : std::string();
    if (name == "width-alias") {
      auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      config["stitching"].remove("max_output_width");
      config["pipeline"]["hmstitcher"]["properties"]["max-output-width"] = 1280;
      write(game / "_hockeymon/config.yaml", YAML::Dump(config));
      auto canvas_provenance = read(game / "_hockeymon/stitching_canvas_provenance");
      const std::string saved_limit = "max-output-width=0\n";
      const auto limit = canvas_provenance.find(saved_limit);
      expect(limit != std::string::npos, "Width-alias fixture needs published canvas provenance");
      canvas_provenance.replace(limit, saved_limit.size(), "max-output-width=1280\n");
      write(game / "_hockeymon/stitching_canvas_provenance", canvas_provenance);
    }
    QJsonArray authorized;
    if (name == "roles") {
      auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      for (const char* role : {"left", "right"}) {
        const auto media = root / (std::string(role) + ".mp4");
        write(media, "immutable media fixture");
        fs::create_directories(game / "media");
        const auto alias = "media/" + std::string(role) + ".mp4";
        fs::create_symlink(media, game / alias);
        config["game"]["videos"][role] = std::vector<std::string>{alias};
        config["hstream_ui"]["video_roles"][role] = std::vector<std::string>{alias};
        authorized.append(QString::fromStdString(media.string()));
      }
      config["stitching"]["camera_automation"]["fov"] = false;
      config["stitching"]["camera_automation"]["lens"] = false;
      config["rink"]["mask_frame"]["input_id"] = std::string(64, 'a');
      write(game / "_hockeymon/config.yaml", YAML::Dump(config));
      fs::create_directories(game / "_hockeymon/rink-mask-input" / "historical");
      write(game / "_hockeymon/rink-mask-input" / "historical" / "manifest.yaml", "historical source provenance");
    }
    auto payload = controls_payload(game, before, desired);
    if (name == "roles") {
      QJsonArray roles;
      for (const char* role : {"left", "right"}) {
        const QString alias = "media/" + QString::fromLatin1(role) + ".mp4";
        roles.append(
            QJsonObject{
                {"id", QString::fromLatin1(role)},
                {"before_role", QString::fromLatin1(role)},
                {"after_role", std::string(role) == "left" ? "right" : "left"},
                {"before_alias", alias},
                {"after_alias", alias}});
      }
      payload["sources"] = roles;
    }
    const auto initial = read(game / "_hockeymon/config.yaml");
    if (name == "hash") {
      auto identity = payload.value("source").toObject();
      identity["config_sha256"] = QString(64, '0');
      payload["source"] = identity;
    }
    if (name == "unknown")
      payload["desired_controls"] = QJsonObject{{"hstream_ui", QJsonObject{{"job", "untrusted recipe"}}}};
    if (name == "cancel") {
      hm::web::Request request{root, game, "staging-cancellation", "calibration-controls-stage", payload, {}, {}};
      for (const int cancel_at : {1, 3}) {
        int checks = 0;
        bool cancelled = false;
        try {
          hm::web::RunCalibrationControlsStage(request, [&] { return ++checks >= cancel_at; });
        } catch (const std::exception& error) {
          cancelled = std::string(error.what()).find("cancelled") != std::string::npos;
        }
        expect(
            cancelled && read(game / "_hockeymon/config.yaml") == initial &&
                fs::exists(game / "_hockeymon/mapping_0000.tif"),
            "Cancellation before native commit must preserve the exact private source");
      }
      continue;
    }
    if (name == "cancel-after-commit" || name == "cancel-after-cleanup") {
      hm::web::Request request{root, game, "staging-cancellation", "calibration-controls-stage", payload, {}, {}};
      const bool cleaned = name == "cancel-after-cleanup";
      int checks = 0;
      bool cancelled = false;
      try {
        hm::web::RunCalibrationControlsStage(request, [&] { return ++checks >= (cleaned ? 5 : 4); });
      } catch (const std::exception& error) {
        cancelled = std::string(error.what()).find("cancelled") != std::string::npos;
      }
      const auto state =
          YAML::LoadFile((game / "_hockeymon/config.yaml").string())["hstream_ui"]["stitching_calibration"];
      expect(
          cancelled && state["status"].as<std::string>() == "pending" &&
              state["stale_from"].as<std::string>() == "features" && !state["artifacts_invalidated"].as<bool>() &&
              fs::exists(game / "_hockeymon/mapping_0000.tif") != cleaned && fs::exists(game / "_hockeymon/left.png"),
          "Postcommit cancellation must leave an incomplete private workspace without a completion receipt");
      continue;
    }
    const bool success = name != "hash" && name != "unknown";
    const auto result = invoke(binary, root, "calibration-controls-stage", payload, success, authorized);
    if (!success) {
      expect(
          read(game / "_hockeymon/config.yaml") == initial && fs::exists(game / "_hockeymon/mapping_0000.tif"),
          "Rejected staging must preserve config and calibration artifacts");
      continue;
    }
    const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        result.value("staged").toBool() && result.value("cleanup_completed").toBool() &&
            result.value("source") == payload.value("source") &&
            result.value("config_sha256").toString() == digest(read(game / "_hockeymon/config.yaml")) &&
            result.value("invalidation_id").toString().toStdString() ==
                stored["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>(),
        "Native controls receipt must bind original source, new owner and exact final config bytes");
    expect(
        value(read_stitch_projection_framing(stored)).rotation_degrees == std::array<double, 3>{0, -15, 3},
        "Ordinary controls staging must preserve accepted hidden leveling");
    const bool unchanged = name == "unchanged" || name == "width-alias";
    const bool reframe = name == "view" || name == "auto-view";
    expect(
        result.value("pending").toBool() != unchanged && result.value("alignment_reused").toBool() == reframe,
        "Native controls staging confused unchanged, reframe and fresh solve");
    const QString stage = unchanged   ? ""
        : reframe || name == "camera" ? "canvas"
        : name == "budget"            ? "features"
                                      : "input";
    expect(
        result.value("start_stage").toString() == stage, "Native controls adapter chose a different dependency stage");
    expect(
        fs::exists(game / "_hockeymon/mapping_0000.tif") == (unchanged || reframe),
        "Native cleanup retained the wrong mapping generation");
    expect(
        fs::exists(game / "_hockeymon/left.png") == (unchanged || reframe || name == "budget"),
        "Native cleanup lost or retained the wrong original frames");
    if (reframe) {
      auto launch = YAML::Clone(stored);
      if (name == "auto-view") {
        expect_crop_evidence(game, stored, retained_output);
      } else {
        launch["hstream_ui"]["stitching_calibration"]["reframe"]["desired_view"]["projection_framing"]["crop"] =
            YAML::Load("[0.1, 0.9, 0.1, 0.9]");
      }
      write(game / "_hockeymon/config.yaml", YAML::Dump(launch));
      auto artifact_lock = value(lock_canvas_constraint_artifacts(game));
      auto config_lock = value(GameConfigTransactionLock::Acquire(game));
      const auto playback =
          ValidateStitchingReframeIntentLocked(game, YAML::LoadFile((game / "_hockeymon/config.yaml").string()));
      expect(
          playback.ok(), "Native playback must consume staged intent after outer launch YAML shortens numeric scalars");
    }
    if (name == "roles")
      expect(
          stored["game"]["videos"]["left"][0].as<std::string>() == "media/right.mp4" &&
              (!stored["rink"]["mask_frame"] || !stored["rink"]["mask_frame"]["input_id"]) &&
              read(game / "_hockeymon/rink-mask-input" / "historical" / "manifest.yaml") ==
                  "historical source provenance",
          "Role staging must rebind private playlists without rewriting historical source provenance");
  }
  expect(
      read(source / "_hockeymon/config.yaml") == original, "Draft staging changed the immutable selected calibration");
}

void frozen_optics_staging(const QString& binary, const fs::path& source) {
  for (const bool cleaned : {false, true}) {
    for (const bool release : {false, true}) {
      QTemporaryDir temporary;
      const fs::path root(temporary.path().toStdString()), game = root / "game";
      fs::copy(source, game, fs::copy_options::recursive);
      auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      auto camera = value(read_stitch_camera_selection(config));
      camera.auto_fov = false;
      camera.auto_lens = true;
      camera.input_lens.distortion[1] = 0.12345678;
      write_stitch_camera_selection(config, camera);
      config["stitching"]["auto_input_lens_frozen"] = true;
      QJsonArray authorized;
      for (const char* role : {"left", "right"}) {
        const auto original = root / (std::string(role) + ".mp4");
        write(original, "No original recording metadata");
        const auto relative = std::string(role) + ".mp4";
        fs::create_symlink(original, game / relative);
        config["hstream_ui"]["video_roles"][role] = std::vector<std::string>{relative};
        authorized.append(QString::fromStdString(original.string()));
      }
      config["hstream_ui"]["stitching_calibration"].remove("backend_generation");
      require(reserve_stitching_backend_generation_in_config(config, "completed-solve", choices(config)));
      write(game / "_hockeymon/config.yaml", YAML::Dump(config));
      QJsonObject before{
          {"stitching",
           QJsonObject{
               {"camera_config", "gopro-mission-1"},
               {"camera_automation", QJsonObject{{"fov", false}, {"lens", true}}},
               {"camera_fov", QJsonObject{{"horizontal_fov", 109}, {"vertical_fov", 64}}}}}};
      auto desired = before;
      auto stitching = desired.value("stitching").toObject();
      stitching["camera_fov"] = QJsonObject{{"horizontal_fov", 111.1234}, {"vertical_fov", 64}};
      if (release)
        stitching["auto_input_lens_frozen"] = false;
      desired["stitching"] = stitching;
      auto payload = controls_payload(game, before, desired);
      if (cleaned) {
        invoke(
            binary,
            root,
            "calibration-clean",
            {{"config_sha256", digest(read(game / "_hockeymon/config.yaml"))},
             {"before_controls", before},
             {"desired_controls", desired}},
            true,
            authorized);
        payload["source"] = QJsonObject{
            {"generation", QJsonValue::Null},
            {"cleaned", true},
            {"config_sha256", digest(read(game / "_hockeymon/config.yaml"))}};
        payload["before_controls"] = desired;
      }
      const auto staged = invoke(binary, root, "calibration-controls-stage", payload, true, authorized);
      if (cleaned)
        expect(
            staged.value("start_stage").toString() == "input" && !staged.value("alignment_reused").toBool(),
            "Cleaned optics staging must restart at input after retiring its saved alignment");
      const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      const auto result = value(read_stitch_camera_selection(stored));
      expect(
          stored["stitching"]["auto_input_lens_frozen"].as<bool>() != release,
          "Explicit Auto release must remain released on reopen; manual-only edits keep the saved snapshot");
      expect(result.horizontal_fov == 111.1234, "Manual FOV must survive frozen optics staging");
      expect(
          (result.input_lens.distortion[1] == 0.12345678) != release,
          "Manual-only edits retain frozen automatic lens; explicit release rereads even after policy revert");
    }
  }
}

void controls_staging_regressions(const QString& binary, const fs::path& source) {
  for (const std::string name :
       {"legacy-count",
        "mask-time",
        "generated-mask-time",
        "angles",
        "angles-null",
        "angles-null-unchanged",
        "angles-null-default",
        "split-angles",
        "unsupported-mask-time",
        "blend-mode",
        "blend-feather",
        "added-group",
        "removed-group",
        "sync-view"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    QJsonObject before, desired;
    if (name == "legacy-count") {
      config["stitching"].remove("calibration_frame_count");
      before["stitching"] = QJsonObject{{"calibration_frame_count", 2}};
      desired = before;
    } else if (name == "mask-time") {
      config["stitching"]["rink_mask_frame_time"] = "00:00:30";
      before["stitching"] = QJsonObject{{"rink_mask_frame_time", "00:00:30"}};
      desired["stitching"] = QJsonObject{{"rink_mask_frame_time", "00:01:00"}};
    } else if (name == "generated-mask-time") {
      config["stitching"]["rink_config"] = "vallco";
      config["stitching"]["rink_configs"]["vallco"]["rink_mask_frame_time"] = "00:00:30";
      config["stitching"]["rink_configs"]["sharks-ice"]["rink_mask_frame_time"] = "00:01:00";
      config["stitching"]["rink_mask_frame_time"] = "00:00:30";
      config["hstream_ui"]["generated_rink_mask_frame_time"]["generated"] = "00:00:30";
      config["hstream_ui"]["generated_rink_mask_frame_time"]["previous"] = YAML::Node(YAML::NodeType::Null);
      before["stitching"] = QJsonObject{{"rink_config", "vallco"}, {"rink_mask_frame_time", QJsonValue::Null}};
      desired["stitching"] = QJsonObject{{"rink_config", "sharks-ice"}, {"rink_mask_frame_time", QJsonValue::Null}};
    } else if (name == "angles") {
      config["pipeline"]["hmplaycropper"]["fixed-edge-rotation-angle-left"] = 7;
      before["rink"] = QJsonObject{{"camera", QJsonObject{{"fixed_edge_rotation_angle", 10}}}};
      desired["rink"] = QJsonObject{{"camera", QJsonObject{{"fixed_edge_rotation_angle", QJsonArray{1, 2}}}}};
    } else if (name == "angles-null" || name == "angles-null-unchanged") {
      config["rink"]["camera"]["fixed_edge_rotation_angle"] =
          name == "angles-null" ? YAML::Node(10) : YAML::Node(YAML::NodeType::Null);
      before["rink"] = QJsonObject{
          {"camera",
           QJsonObject{
               {"fixed_edge_rotation_angle", name == "angles-null" ? QJsonValue(10) : QJsonValue(QJsonValue::Null)}}}};
      desired["rink"] = QJsonObject{{"camera", QJsonObject{{"fixed_edge_rotation_angle", QJsonValue::Null}}}};
    } else if (name == "split-angles") {
      desired["rink"] = QJsonObject{
          {"camera", QJsonObject{{"fixed_edge_rotation_angle_left", 1}, {"fixed_edge_rotation_angle_right", 2}}}};
    } else if (name == "unsupported-mask-time") {
      desired["rink"] = QJsonObject{{"mask_frame", QJsonObject{{"time", "00:01:00"}}}};
    } else if (name == "blend-mode" || name == "blend-feather") {
      config["pipeline"]["hmstitcher"]["blend-mode"] = "alpha";
      config["pipeline"]["hmstitcher"]["private-properties"]["blend-feather-fraction"] = 0.15;
      before["stitching"] = QJsonObject{{"blend_mode", "alpha"}, {"blend_feather_fraction", 0.15}};
      desired["stitching"] = QJsonObject{
          {"blend_mode", name == "blend-mode" ? "laplacian" : "alpha"},
          {"blend_feather_fraction", name == "blend-feather" ? 0.2 : 0.15}};
    } else if (name == "added-group") {
      desired["stitching"] = QJsonObject{{"blend_mode", "alpha"}};
    } else if (name == "removed-group") {
      config["stitching"]["blend_mode"] = "alpha";
      before["stitching"] = QJsonObject{{"blend_mode", "alpha"}};
    } else if (name == "sync-view") {
      before["stitching"] =
          QJsonObject{{"sync_method", "audio"}, {"projection_framing", QJsonObject{{"crop", QJsonArray{0, 1, 0, 1}}}}};
      desired["stitching"] = QJsonObject{
          {"sync_method", "imu"}, {"projection_framing", QJsonObject{{"crop", QJsonArray{0.1, 0.9, 0.1, 0.9}}}}};
    }
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    write(game / "_hockeymon/rink_mask_0.png", "old mask artifact");
    auto payload = controls_payload(game, before, desired);
    if (name == "angles-null-default")
      payload["defaults"] =
          QJsonObject{{"rink", QJsonObject{{"camera", QJsonObject{{"fixed_edge_rotation_angle", QJsonValue::Null}}}}}};
    const auto original = read(game / "_hockeymon/config.yaml");
    const bool rejected = name == "split-angles" || name == "unsupported-mask-time";
    const auto result = invoke(binary, root, "calibration-controls-stage", payload, !rejected);
    if (rejected) {
      expect(
          read(game / "_hockeymon/config.yaml") == original && fs::exists(game / "_hockeymon/rink_mask_0.png"),
          "Unsupported calibration spellings must fail before changing private config or artifacts");
      continue;
    }
    const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        result.value("pending").toBool() == (name == "sync-view") && !result.value("alignment_reused").toBool(),
        "Only synchronization plus view edits in this matrix should restart calibration");
    if (name == "legacy-count")
      expect(
          stored["stitching"]["calibration_frame_count"].as<int>() == 2 &&
              stored["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 2 &&
              fs::exists(game / "_hockeymon/left.png") && fs::exists(game / "_hockeymon/mapping_0000.tif"),
          "Unchanged legacy completed count must retain its actual two inputs and maps");
    if (name == "mask-time" || name == "generated-mask-time")
      expect(
          value(read_rink_mask_frame_time(stored)) == "00:01:00" && result.value("output_changed").toBool() &&
              fs::exists(game / "_hockeymon/mapping_0000.tif") && !fs::exists(game / "_hockeymon/rink_mask_0.png"),
          "Canonical mask time and inherited rink edits must select the new time and retire only output artifacts");
    if (name == "angles")
      expect(
          stored["rink"]["camera"]["fixed_edge_rotation_angle"].as<std::vector<double>>() ==
                  std::vector<double>{1, 2} &&
              !stored["pipeline"]["hmplaycropper"]["fixed-edge-rotation-angle-left"],
          "Fixed-edge edits must persist the scalar-or-pair key consumed by the native runner");
    if (name == "angles-null" || name == "angles-null-unchanged")
      expect(
          stored["rink"]["camera"]["fixed_edge_rotation_angle"].IsNull(),
          "Explicit and unchanged null fixed-edge angles must retain the native disabled mapping");
    if (name == "blend-mode" || name == "blend-feather") {
      const auto blend = value(ResolveBlendSettings(value(hm::baseline_config::load()).values, YAML::Node(), stored));
      expect(
          blend.mode == (name == "blend-mode" ? "laplacian" : "alpha") &&
              blend.feather_fraction == (name == "blend-feather" ? 0.2 : 0.15),
          "Changing one blend control must preserve the other control's effective native alias");
    }
    if (name == "added-group" || name == "removed-group") {
      const auto blend = value(ResolveBlendSettings(value(hm::baseline_config::load()).values, YAML::Node(), stored));
      expect(
          blend.mode == (name == "added-group" ? "alpha" : "laplacian") &&
              YAML::Dump(stored["stitching"]["camera_fov"]) == YAML::Dump(config["stitching"]["camera_fov"]) &&
              YAML::Dump(stored["stitching"]["projection_framing"]) ==
                  YAML::Dump(config["stitching"]["projection_framing"]) &&
              stored["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 2 &&
              fs::exists(game / "_hockeymon/mapping_0000.tif") && fs::exists(game / "_hockeymon/left.png"),
          "Sparse control group additions and removals must preserve unmentioned saved geometry and inputs");
    }
    if (name == "sync-view")
      expect(
          result.value("start_stage").toString() == "input" && result.value("cleanup").toString() == "all" &&
              !fs::exists(game / "_hockeymon/mapping_0000.tif") && !fs::exists(game / "_hockeymon/left.png"),
          "Changed synchronization cannot reuse the saved alignment for a simultaneous crop edit");
  }
}
void promoted_review_staging(const QString& binary, const fs::path& source) {
  for (bool leveling : {false, true}) {
    for (bool crop : {false, true}) {
      QTemporaryDir temporary;
      const fs::path root(temporary.path().toStdString()), game = root / "game";
      fs::copy(source, game, fs::copy_options::recursive);
      auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      config["hstream_ui"]["stitching_calibration"]["review_pending"] = true;
      config["hstream_ui"].remove("projection_crop_geometry");
      config["hstream_ui"]["show_leveling_dialog"] = leveling;
      config["hstream_ui"]["show_crop_dialog"] = crop;
      write(game / "_hockeymon/config.yaml", YAML::Dump(config));
      const auto payload = controls_payload(game, {}, {});
      const auto result = invoke(binary, root, "calibration-controls-stage", payload);
      const auto staged = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      expect(
          result.value("pending").toBool() == (leveling || crop) &&
              result.value("alignment_reused").toBool() == (leveling || crop) &&
              result.value("cleanup").toString() == "none" &&
              staged["hstream_ui"]["stitching_calibration"]["review_pending"].as<bool>() &&
              read(game / "_hockeymon/mapping_0000.tif") == read(source / "_hockeymon/mapping_0000.tif"),
          "Browser Play must honor review preferences and preserve the selected alignment");
    }
  }
}

// Who renders a saved view. The service names the renderer with the save, the operator's choice
// at that moment; the cloned calibration's own configuration decides only for a request that
// names none. Wrappers around the real tools leave a marker each: pano_trafo is the in-process
// renderer's, nona and enblend are the Hugin path's. The preview a save also makes runs nona by
// name and not through HM_NONA, so it leaves none.
void saved_view_renderer(const QString& binary, const fs::path& source) {
  QTemporaryDir temporary;
  const fs::path root(temporary.path().toStdString()), game = root / "game";
  fs::copy(source, game, fs::copy_options::recursive);
  const fs::path config_path = game / "_hockeymon/config.yaml", marks = root / "marks";
  const std::array<const char*, 3> tools{"pano_trafo", "nona", "enblend"};
  // HM_PANO_TRAFO, HM_NONA and HM_ENBLEND: where the calibration looks for each tool first.
  const auto variable = [](const char* tool) { return "HM_" + QString::fromLatin1(tool).toUpper().toStdString(); };
  for (const char* tool : tools) {
    const fs::path script = marks / (std::string(tool) + ".sh");
    write(script, "#!/bin/sh\ntouch '" + (marks / tool).string() + ".ran'\nexec " + tool + " \"$@\"\n");
    fs::permissions(script, fs::perms::owner_all);
    qputenv(variable(tool).c_str(), QByteArray::fromStdString(script.string()));
  }
  const auto ran = [&] {
    std::string names;
    for (const char* tool : tools)
      if (fs::exists(marks / (std::string(tool) + ".ran")))
        names += (names.empty() ? "" : " ") + std::string(tool);
    return names;
  };
  // Two crops the in-process renderer takes for this fixture. A save alternates between them,
  // because one that changes nothing renders nothing.
  double inset = 0.12;
  // The editor's snapshot names the published artifacts, not config.yaml, so each save's own
  // answer opens the next one and the game's renderer can change in between.
  auto snapshot = invoke(binary, root, "calibration-view-read", {{"kind", "crop"}}).value("snapshot");
  // Saves another crop with `configured` in the game's configuration and `requested`, when
  // defined, in the request. Returns the tools the reframe ran, or "refused".
  const auto save = [&](const char* configured, const QJsonValue& requested, bool success) {
    auto config = YAML::LoadFile(config_path.string());
    config["stitching"]["canvas_renderer"] = configured;
    write(config_path, YAML::Dump(config));
    for (const char* tool : tools)
      fs::remove(marks / (std::string(tool) + ".ran"));
    QJsonObject request{
        {"kind", "crop"},
        {"snapshot", snapshot},
        {"crop", QJsonArray{inset, 1 - inset, inset, 1 - inset}},
        {"automatic", false}};
    if (!requested.isUndefined())
      request.insert("canvas_renderer", requested);
    const auto before = read(config_path);
    const auto result = invoke(binary, root, "calibration-view-save", request, success);
    if (success) {
      expect(
          result.value("saved").toBool() && result.value("alignment_reused").toBool(),
          "A changed crop must reframe the saved alignment");
      snapshot = result.value("snapshot");
      inset = inset == 0.12 ? 0.16 : 0.12;
      return ran();
    }
    const auto error = hm::web::ReadObject(root / "operation-result.json").value("error").toString();
    expect(
        error.contains("stitching.canvas_renderer must be \"native\" or \"hugin\""),
        "A renderer that names none must fail the save by name");
    expect(
        read(config_path) == before && ran().empty(),
        "A refused renderer must leave the view as it was: nothing pending and nothing rendered");
    return std::string("refused");
  };
  expect(
      save("native", QJsonValue::Undefined, true) == "pano_trafo",
      "A save that names no renderer must use the cloned calibration's own: here the in-process one");
  expect(
      save("native", "hugin", true) == "nona enblend",
      "The renderer named with the save must win over the calibration's: nona and enblend, with no in-process attempt");
  expect(
      save("hugin", "native", true) == "pano_trafo",
      "The renderer named with the save must win over the calibration's: in process, without nona or enblend");
  expect(
      save("hugin", QJsonValue::Undefined, true) == "nona enblend",
      "A save that names no renderer must use the Hugin tools the cloned calibration names");
  save("native", "enblend", false);
  save("native", 7, false);
  save("enblend", QJsonValue::Undefined, false);
  for (const char* tool : tools)
    qunsetenv(variable(tool).c_str());
}

void saved_view_controls_staging(const QString& binary, const fs::path& source) {
  const auto original = read(source / "_hockeymon/config.yaml");
  const auto saved = YAML::Load(original);
  expect(
      saved["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "complete" &&
          !saved["rink"]["stitched_output_generation"],
      "Real saved-crop output must exercise the absent rendered-output identity");
  for (const std::string name :
       {"absent",
        "null",
        "legacy-no-claim",
        "present",
        "null-for-present",
        "string-for-absent",
        "omitted",
        "wrong-type",
        "empty",
        "nonscalar",
        "hash",
        "pending",
        "stale",
        "reframe",
        "live-authorization",
        "claim-controls",
        "claim-owner",
        "claim-malformed",
        "stale-output",
        "missing-map",
        "malformed-hugin"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto config = YAML::Load(original);
    QJsonObject payload{
        {"version", 1},
        {"source", QJsonObject{{"generation", QJsonValue::Null}}},
        {"before_controls", QJsonObject{}},
        {"desired_controls", QJsonObject{}},
        {"defaults", QJsonObject{}},
        {"sources", QJsonArray{}}};
    if (name == "present" || name == "null-for-present") {
      payload = controls_payload(game, {}, {});
      config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    }
    auto identity = payload.value("source").toObject();
    if (name == "null-for-present")
      identity["generation"] = QJsonValue::Null;
    if (name == "null")
      config["rink"]["stitched_output_generation"] = YAML::Node(YAML::NodeType::Null);
    if (name == "legacy-no-claim")
      config["hstream_ui"]["stitching_calibration"].remove("backend_generation");
    if (name == "string-for-absent")
      identity["generation"] = "unrelated-generation";
    if (name == "omitted")
      identity.remove("generation");
    if (name == "wrong-type")
      identity["generation"] = false;
    if (name == "empty")
      config["rink"]["stitched_output_generation"] = "";
    if (name == "nonscalar")
      config["rink"]["stitched_output_generation"]["invalid"] = true;
    if (name == "pending")
      config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    if (name == "stale")
      config["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
    if (name == "reframe")
      config["hstream_ui"]["stitching_calibration"]["reframe"] = YAML::Node(YAML::NodeType::Map);
    if (name == "live-authorization")
      config["rink"]["stitched_output_pending_authorization_id"] = "unfinished-live-owner";
    if (name == "claim-controls")
      config["stitching"]["projection_framing"]["crop"][0] = 0.2;
    if (name == "claim-owner")
      config["hstream_ui"]["stitching_calibration"]["backend_generation"]["invalidation_id"] = "other-owner";
    if (name == "claim-malformed")
      config["hstream_ui"]["stitching_calibration"]["backend_generation"] = YAML::Node(YAML::NodeType::Map);
    if (name == "stale-output") {
      const std::string stale =
          "hstream-stitched-output-v1\nhugin-bytes:6\nstale\n"
          "post-stitch-rotate-degrees:0\noutput-size:64x32\n";
      config["rink"]["stitched_output_generation"] = stale;
      identity["generation"] = QString::fromStdString(stale);
    }
    if (name == "missing-map")
      fs::remove(game / "_hockeymon/mapping_0000.tif");
    if (name == "malformed-hugin")
      write(game / "_hockeymon/stitching_generation_id", "not-a-generation");
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    const auto initial = read(game / "_hockeymon/config.yaml");
    identity["config_sha256"] = name == "hash" ? QString(64, '0') : digest(initial);
    payload["source"] = identity;
    const bool success = name == "absent" || name == "null" || name == "legacy-no-claim" || name == "present";
    const auto result = invoke(binary, root, "calibration-controls-stage", payload, success);
    if (!success) {
      expect(
          read(game / "_hockeymon/config.yaml") == initial,
          "Rejected saved-view staging must preserve the exact source config");
      continue;
    }
    const auto staged = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        result.value("source").toObject() == identity && !result.value("pending").toBool() &&
            result.value("cleanup").toString() == "none" && result.value("cleanup_completed").toBool() &&
            result.value("config_sha256").toString() == digest(read(game / "_hockeymon/config.yaml")) &&
            !result.value("invalidation_id").toString().isEmpty() &&
            result.value("invalidation_id").toString().toStdString() !=
                config["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() &&
            result.value("invalidation_id").toString().toStdString() ==
                staged["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() &&
            read(game / "_hockeymon/mapping_0000.tif") == read(source / "_hockeymon/mapping_0000.tif"),
        "Saved-view no-op staging must bind exact nullable identity and a fresh owner without discarding alignment");
    expect(
        YAML::Dump(staged["stitching"]["projection_framing"]) == YAML::Dump(config["stitching"]["projection_framing"]),
        "Saved-view staging must preserve accepted crop/leveling");
    if (name != "present")
      expect(
          !staged["rink"]["stitched_output_generation"] || staged["rink"]["stitched_output_generation"].IsNull(),
          "Staging cannot fabricate a rendered-output identity for a saved view");
  }
  expect(read(source / "_hockeymon/config.yaml") == original, "Staging checks changed the saved-crop source");
}
// The publication of a turned output's rink mask removes the seven keys of a
// live rotation's authorization and leaves the record that the rotation retired
// saved scoreboard corners. No process owns that record: the game is complete,
// and the controls staging, which every launch that names its calibration
// passes, takes it. The authorization stays another process's. The rotation
// staging goes on refusing the record with the rest of the family.
void retired_scoreboard_staging(const QString& binary, const fs::path& source) {
  const std::string retired = "stitched_output_pending_scoreboard_polygon_invalidated";
  const std::string unknown = "stitched_output_pending_unknown";
  const std::string adopted = " cannot adopt a pending live authorization";
  const std::string unrecognized = " cannot adopt an unknown pending stitched-output key: " + unknown;
  std::vector<std::pair<std::vector<std::string>, std::string>> cases{
      {{retired}, ""}, {{unknown}, unrecognized}, {{retired, unknown}, unrecognized}};
  for (const char* key :
       {"stitched_output_pending_generation",
        "stitched_output_pending_authorization_id",
        "stitched_output_pending_owner_process",
        "stitched_output_pending_previous_generation",
        "stitched_output_pending_previous_authorization_id",
        "stitched_output_pending_previous_owner_process",
        "stitched_output_pending_completed_scoreboard_polygon"}) {
    cases.push_back({{key}, adopted});
    cases.push_back({{retired, key}, adopted});
  }
  const auto refusal = [](const fs::path& root) {
    return hm::web::ReadObject(root / "operation-result.json").value("error").toString().toStdString();
  };
  for (const auto& [keys, error] : cases) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto payload = controls_payload(game, {}, {});
    auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
    for (const auto& key : keys)
      config["rink"][key] = key == retired ? YAML::Node(true) : YAML::Node(std::string("another-process"));
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    const auto initial = read(game / "_hockeymon/config.yaml");
    auto identity = payload.value("source").toObject();
    identity["config_sha256"] = digest(initial);
    payload["source"] = identity;
    const auto result = invoke(binary, root, "calibration-controls-stage", payload, error.empty());
    const std::string held = "Controls staging of a game that holds " + keys.back();
    if (!error.empty()) {
      expect(
          refusal(root) == "Calibration staging" + error && read(game / "_hockeymon/config.yaml") == initial,
          (held + " must refuse it by its name and leave the game as it was").c_str());
      continue;
    }
    const auto staged = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        !result.value("pending").toBool() && result.value("cleanup").toString() == "none" &&
            staged["rink"][retired].as<bool>(false) && staged["rink"]["scoreboard"]["perspective_polygon"].IsNull() &&
            staged["rink"]["stitched_output_generation"].as<std::string>() ==
                config["rink"]["stitched_output_generation"].as<std::string>(),
        (held + " must carry it into the staged copy of the completed game").c_str());
  }
  // A turned game as a Play leaves it: the saved output is of the turned rotation, the record is beside a
  // null polygon, and the config's own rotation is still none.
  const auto turned_game = [&](const fs::path& game, QJsonObject* payload) {
    const auto unturned = payload->value("source").toObject().value("generation").toString().toStdString();
    const std::string from = "post-stitch-rotate-degrees:0\n", to = "post-stitch-rotate-degrees:-3\n";
    const auto field = unturned.find(from);
    expect(field != std::string::npos, "The fixture's saved output must name its rotation");
    const std::string turned = std::string(unturned).replace(field, from.size(), to);
    auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    config["rink"]["stitched_output_generation"] = turned;
    config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
    config["rink"][retired] = true;
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    write(game / "_hockeymon/rink_mask_0.png", "the turned output's mask");
    (*payload)["source"] = QJsonObject{
        {"generation", QString::fromStdString(turned)},
        {"config_sha256", digest(read(game / "_hockeymon/config.yaml"))}};
    return turned;
  };
  {
    // A Play from the page as the stopped run left it. The Rotation control still holds the turned value,
    // which the calibration's own run never had: the staging is asked for a changed rotation, although the
    // saved output is already of that rotation. It retires the output and the record with it, before the run.
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    QJsonObject before, desired;
    desired["stitching"] = QJsonObject{{"post_stitch_rotate_degrees", -3}};
    auto payload = controls_payload(game, before, desired);
    turned_game(game, &payload);
    const auto result = invoke(binary, root, "calibration-controls-stage", payload);
    const auto staged = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        result.value("output_changed").toBool() && !staged["rink"][retired] &&
            !staged["rink"]["stitched_output_generation"] &&
            staged["rink"]["scoreboard"]["perspective_polygon"].IsNull() &&
            staged["stitching"]["post_stitch_rotate_degrees"].as<double>(0.0) == -3.0 &&
            staged["hstream_ui"]["stitching_calibration"]["rink_mask_status"].as<std::string>("") == "pending" &&
            !fs::exists(game / "_hockeymon/rink_mask_0.png"),
        "Controls staging with a changed rotation must retire the turned output and the record of retired "
        "scoreboard corners with it");
  }
  {
    // A Play from a page loaded again asks for the saved rotation, which is the calibration's own: nothing
    // changes for the staging, the turned output and the record stay in the staged copy, and the launcher
    // drops both in the run (ConfiguratorPersistenceTest, the rotation rule's rows of retired corners).
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto payload = controls_payload(game, {}, {});
    const auto turned = turned_game(game, &payload);
    const auto result = invoke(binary, root, "calibration-controls-stage", payload);
    const auto staged = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        !result.value("output_changed").toBool() && !result.value("pending").toBool() &&
            staged["rink"][retired].as<bool>(false) &&
            staged["rink"]["stitched_output_generation"].as<std::string>("") == turned &&
            fs::exists(game / "_hockeymon/rink_mask_0.png"),
        "Controls staging with the saved rotation must leave the turned output and the record to the launcher");
  }
  QTemporaryDir temporary;
  const fs::path root(temporary.path().toStdString()), game = root / "game";
  fs::copy(source, game, fs::copy_options::recursive);
  const auto generation = controls_payload(game, {}, {}).value("source").toObject().value("generation");
  auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
  config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  config["rink"][retired] = true;
  write(game / "_hockeymon/config.yaml", YAML::Dump(config));
  const auto marked = read(game / "_hockeymon/config.yaml");
  // The rotation staging decides by the saved output's rotation and would take a turned game's own angle for
  // unchanged, so it refuses the record as it refuses the authorization: with the same words, changing nothing.
  for (const double degrees : {0.0, 7.0}) {
    invoke(
        binary,
        root,
        "calibration-view-rotation-stage",
        QJsonObject{{"source_generation", generation}, {"post_stitch_rotate_degrees", degrees}},
        false);
    expect(
        refusal(root) == "FAILED_PRECONDITION: Saved rotation" + adopted &&
            read(game / "_hockeymon/config.yaml") == marked,
        "Rotation staging must refuse a game that holds the record of retired scoreboard corners");
  }
}
void sparse_controls_changed_defaults(const QString& binary, const fs::path& source) {
  const auto original = read(source / "_hockeymon/config.yaml");
  const auto source_config = YAML::Load(original);
  expect(
      !source_config["stitching"]["camera_fov"] && !source_config["stitching"]["input_lens"] &&
          !source_config["stitching"]["camera_configs"] &&
          source_config["hstream_ui"]["stitching_calibration"]["backend_generation"].IsMap(),
      "The completed sparse source must use a modern profile-derived optics claim");
  for (const std::string name : {"changed-defaults", "wrong-source-controls", "wrong-private-optics", "wrong-owner"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::copy(source, game, fs::copy_options::recursive);
    auto config = YAML::Load(original);
    auto state = config["hstream_ui"]["stitching_calibration"];
    state["control_points"] = YAML::Clone(config["stitching"]["control_point_limit"]);
    state["frame_count"] = YAML::Clone(config["stitching"]["calibration_frame_count"]);
    QJsonObject before_stitching{
        {"camera_config", "gopro-mission-1"},
        {"projection_framing", QJsonObject{{"rotation_degrees", QJsonArray{0, 0, 0}}}}};
    QJsonObject current_stitching{
        {"camera_config", "gopro-mission-1"},
        {"camera_fov", QJsonObject{{"horizontal_fov", 110}, {"vertical_fov", 80}}},
        {"camera_automation", QJsonObject{{"fov", false}, {"lens", false}}},
        {"input_lens", QJsonObject{{"projection", "rectilinear"}, {"optimization", "refine"}}}};
    auto desired_stitching = before_stitching;
    for (auto item = current_stitching.begin(); item != current_stitching.end(); ++item)
      desired_stitching[item.key()] = item.value();
    if (name == "wrong-source-controls")
      before_stitching["camera_fov"] = QJsonObject{{"horizontal_fov", 112}, {"vertical_fov", 70}};
    if (name == "wrong-private-optics")
      config["stitching"]["camera_fov"]["horizontal_fov"] = 112;
    if (name == "wrong-owner")
      state["backend_generation"]["invalidation_id"] = "unrelated-owner";
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    const auto initial = read(game / "_hockeymon/config.yaml");
    const QJsonObject payload{
        {"version", 1},
        {"source", QJsonObject{{"generation", QJsonValue::Null}, {"config_sha256", digest(initial)}}},
        {"before_controls", QJsonObject{{"stitching", before_stitching}}},
        {"desired_controls", QJsonObject{{"stitching", desired_stitching}}},
        {"defaults", QJsonObject{{"stitching", current_stitching}}},
        {"sources", QJsonArray{}}};
    const bool success = name == "changed-defaults";
    const auto result = invoke(binary, root, "calibration-controls-stage", payload, success);
    if (!success) {
      expect(
          read(game / "_hockeymon/config.yaml") == initial,
          "Conflicting old optics or claims must fail before staging");
      continue;
    }
    const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    const auto camera = value(read_stitch_camera_selection(stored));
    expect(
        result.value("source") == payload.value("source") && result.value("pending").toBool() &&
            result.value("start_stage").toString() == "canvas" && result.value("cleanup_completed").toBool() &&
            camera.horizontal_fov == 110 && camera.vertical_fov == 80 &&
            stored["stitching"]["input_lens"]["optimization"].as<std::string>() == "refine" &&
            YAML::Dump(stored["stitching"]["projection_framing"]) ==
                YAML::Dump(config["stitching"]["projection_framing"]),
        "New Defaults must change desired optics without corrupting the source claim or replacing saved framing");
  }
  expect(read(source / "_hockeymon/config.yaml") == original, "Defaults staging changed the completed sparse source");
}
void sparse_still_defaults(const QString& binary) {
  QTemporaryDir temporary;
  const fs::path root(temporary.path().toStdString()), game = root / "game", home = root / "home";
  fs::create_directories(game);
  fs::create_directories(home);
  const auto original_home = qgetenv("HOME");
  qputenv("HOME", QByteArray::fromStdString(home.string()));
  fixture(game); // Native completion still verifies the ordinary map/project artifacts.
  auto effective = YAML::Clone(value(hm::baseline_config::load()).values);
  effective["stitching"]["camera_config"] = "gopro-mission-1";
  PreserveLegacyInputLensSelection(effective, effective);
  auto sparse = YAML::Clone(effective);
  for (const char* key : {"camera_configs", "camera_fov", "input_lens"})
    sparse["stitching"].remove(key);
  sparse["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  sparse["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "sparse-still";
  sparse["hstream_ui"]["stitching_calibration"].remove("stale_from");
  require(reserve_stitching_backend_generation_in_config(sparse, "sparse-still", choices(effective)));
  write(game / "_hockeymon/config.yaml", YAML::Dump(sparse));
  expect(
      cv::imwrite((game / "_hockeymon/s.png").string(), cv::Mat(32, 64, CV_8UC3, cv::Scalar(3, 2, 1))),
      "Cannot write sparse still");
  // With no embedded catalog or optics this resolves 108/90 and the fixed
  // fisheye profile, rather than the historical 127.2/95/no-lens fallbacks.
  const auto complete = [&] {
    return invoke(binary, root, "calibration-complete", {{"invalidation_id", "sparse-still"}});
  };
  expect(
      complete().value("preview").toString() == "game/_hockeymon/setup-preview.png",
      "Sparse modern completion must inherit baseline camera optics");
  expect(fs::is_empty(home), "Read-only completion must not create user preferences");
  sparse_controls_changed_defaults(binary, game);
  auto user = YAML::Load(
      "stitching: {camera_fov: {horizontal_fov: 113, vertical_fov: 71}, input_lens: {optimization: fixed}}\n");
  effective["stitching"]["camera_fov"] = YAML::Clone(user["stitching"]["camera_fov"]);
  effective["stitching"]["input_lens"] = YAML::Clone(user["stitching"]["input_lens"]);
  PreserveLegacyInputLensSelection(effective, user);
  PreserveLegacyInputLensSelection(effective, sparse);
  // The native worker freezes nondefault resolved optics in its game config;
  // a custom claim with no corresponding worker-visible settings is invalid.
  write_stitch_camera_selection(sparse, value(read_stitch_camera_selection(effective)));
  sparse["hstream_ui"]["stitching_calibration"].remove("backend_generation");
  require(reserve_stitching_backend_generation_in_config(sparse, "sparse-still", choices(effective)));
  write(game / "_hockeymon/config.yaml", YAML::Dump(sparse));
  const auto defaults = home / ".config/hstream-ui/defaults.yaml";
  fs::create_directories(defaults.parent_path());
  write(defaults, YAML::Dump(user));
  const auto before = read(defaults);
  expect(
      complete().value("preview").toString() == "game/_hockeymon/setup-preview.png",
      "Completion must honor frozen private user camera defaults");
  expect(
      read(defaults) == before && !fs::exists(home / ".hstream"),
      "Still export must leave private user files unchanged");
  user["stitching"]["camera_fov"]["horizontal_fov"] = 114;
  user["stitching"]["input_lens"]["optimization"] = "refine";
  write(defaults, YAML::Dump(user));
  expect(
      complete().value("preview").toString() == "game/_hockeymon/setup-preview.png",
      "Later Defaults changes must not override explicit frozen game optics");
  sparse["stitching"]["camera_fov"]["horizontal_fov"] = 114;
  write(game / "_hockeymon/config.yaml", YAML::Dump(sparse));
  invoke(binary, root, "calibration-complete", {{"invalidation_id", "sparse-still"}}, false);
  qputenv("HOME", original_home);
}

// Reset as the service asks for it, of a game as the product writes one. The service states every control
// with the Reset, the synchronization method and the reference time among them, and states them in JSON,
// where a string is quoted. A game's own file holds the two as plain scalars: the service's writer and this
// build's yaml-cpp both write them so. The fixture above is a dump of the bundled baseline instead, which
// keeps the quotes the baseline has, and the requests above name neither setting, so neither shows what a
// Reset of a real game compares.

// The crop review record of the completed solve, as its publication writes it.
std::string crop_review_record(const fs::path& game) {
  return projection_crop_geometry(
      read(game / "_hockeymon/autooptimiser_out.pto"),
      value(read_stitch_projection_framing(YAML::LoadFile((game / "_hockeymon/config.yaml").string()))));
}
// A copy of the completed game whose file is as the product writes one: the two settings as plain scalars,
// the crop review record of its own project, inspected matches. `edit` changes the configuration before it
// is written. Returns the file's text.
std::string service_game(
    const fs::path& source,
    const fs::path& game,
    const std::function<void(YAML::Node&)>& edit = {}) {
  fs::copy(source, game, fs::copy_options::recursive);
  auto config = YAML::LoadFile((source / "_hockeymon/config.yaml").string());
  // Parsed plain scalars: assigning a string to the baseline's quoted scalar would keep its quotes.
  config["stitching"]["sync_method"] = YAML::Load("audio");
  config["stitching"]["stitch_frame_time"] = YAML::Load("00:00:00");
  config["hstream_ui"]["projection_crop_geometry"] = crop_review_record(source);
  config["hstream_ui"]["stitching_calibration"]["match_snapshot"] = "inspected-matches";
  if (edit)
    edit(config);
  write(game / "_hockeymon/config.yaml", YAML::Dump(config));
  return read(game / "_hockeymon/config.yaml");
}
// What the page's form holds after Reset Controls, beside the cameras' optics: the saved settings where they
// are the defaults. And the request that states them.
QJsonObject reset_controls(QJsonObject controls, const char* rink) {
  controls.insert("rink_config", rink);
  controls.insert("sync_method", "audio");
  controls.insert("stitch_frame_time", "00:00:00");
  controls.insert("calibration_frame_count", 2);
  controls.insert("control_point_matcher", "superpoint-lightglue");
  controls.insert("control_point_selection", "legacy");
  controls.insert("control_point_resolution", "native");
  controls.insert("mapping_backend", "nona");
  controls.insert("projection", "general-panini");
  controls.insert("run_autooptimizer", true);
  return controls;
}
QJsonObject reset_payload(const QJsonObject& controls, const QJsonObject& defaults, bool settings_changed) {
  return {
      {"config", QJsonObject{{"stitching", controls}}},
      {"defaults", QJsonObject{{"stitching", defaults}}},
      {"source_changed", false},
      {"settings_changed", settings_changed},
      {"output_changed", false}};
}
// The account's defaults: a rink whose inherited angles are another view, or the saved framing itself.
QJsonObject another_view() {
  return {{"rink_config", "sharks-ice"}};
}
QJsonObject saved_view() {
  return {
      {"projection_framing",
       QJsonObject{{"auto_fov", false}, {"horizontal_fov", 180}, {"rotation_degrees", QJsonArray{0, -15, 3}}}}};
}

void reset_service_requests(const QString& binary, const fs::path& source, const QJsonObject& optics) {
  const auto original = read(source / "_hockeymon/config.yaml");
  // The crop review record of the completed solve, and the same of a solve whose first camera came out with
  // another field of view.
  const auto reviewed = crop_review_record(source);
  auto other_project = read(source / "_hockeymon/autooptimiser_out.pto");
  const auto camera = other_project.find(" v109");
  expect(camera != std::string::npos, "The fixture's project must state its first camera's field of view");
  other_project.replace(camera, 5, " v110");
  const auto another =
      projection_crop_geometry(other_project, value(read_stitch_projection_framing(YAML::Load(original))));
  expect(!reviewed.empty() && !another.empty() && another != reviewed, "The fixture needs two crop geometries");
  for (const std::string name :
       {"defaults",
        "framing",
        "sync",
        "time",
        "no-method",
        "auto-canvas-off",
        "selected-frames",
        "selected-frames-other-text",
        "selected-frames-time",
        "selected-frames-no-time"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    // One game writes its reference time with its milliseconds: the same time in another text.
    const std::string saved_time = name == "selected-frames-other-text" ? "00:00:00.000" : "00:00:00";
    const bool selected = name.rfind("selected-frames", 0) == 0;
    const auto saved = service_game(source, game, [&](YAML::Node& config) {
      config["stitching"]["stitch_frame_time"] = YAML::Load(saved_time);
      if (!selected)
        return;
      config["stitching"]["calibration_frame_selection"] = selected_frames();
      config["stitching"]["calibration_frame_inputs_fingerprint"] =
          config["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>();
      config["hstream_ui"]["stitching_calibration"].remove("backend_generation");
      require(reserve_stitching_backend_generation_in_config(config, "completed-solve", choices(config)));
    });
    expect(
        saved.find("\n  sync_method: audio\n") != std::string::npos &&
            saved.find("\n  stitch_frame_time: " + saved_time + "\n") != std::string::npos,
        "The game file must hold its synchronization method and reference time as the product writes them");
    // Two requests state no value for one setting (a JSON null), which the service never does.
    const bool view = !selected && name != "defaults";
    auto controls = reset_controls(optics, view ? "sharks-ice" : "");
    if (name == "sync")
      controls.insert("sync_method", "imu");
    if (name == "no-method")
      controls.insert("sync_method", QJsonValue());
    if (name == "time" || name == "selected-frames-time")
      controls.insert("stitch_frame_time", "00:00:05");
    if (name == "selected-frames-no-time")
      controls.insert("stitch_frame_time", QJsonValue());
    auto defaults = view ? another_view() : saved_view();
    if (name == "auto-canvas-off") {
      // The account's default framing has Auto canvas off, which no saved alignment can be reframed to.
      controls.insert("projection_framing", QJsonObject{{"auto_canvas", false}});
      defaults.insert("projection_framing", QJsonObject{{"auto_canvas", false}});
    }
    const auto payload = reset_payload(controls, defaults, view);
    const bool no_reframe = name == "auto-canvas-off";
    if (no_reframe || name == "selected-frames-time" || name == "selected-frames-no-time") {
      invoke(binary, root, "calibration-view-reset", payload, false);
      expect(
          hm::web::ReadObject(root / "operation-result.json")
                  .value("error")
                  .toString()
                  .contains(
                      no_reframe ? "requires projection_framing.auto_canvas=true"
                                 : "Restore the saved reference time") &&
              read(game / "_hockeymon/config.yaml") == saved,
          no_reframe ? "A Reset to a view the saved alignment cannot be reframed to must be refused with the "
                       "planner's reason, as the desktop's Save Preset is, and change nothing"
              : name == "selected-frames-time"
              ? "A Reset to another reference time must be refused while the selected frames stay, and change nothing"
              : "A Reset that states no reference time must be refused as one to another time, and change nothing");
      continue;
    }
    const auto reset = invoke(binary, root, "calibration-view-reset", payload);
    const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    const auto state = stored["hstream_ui"]["stitching_calibration"];
    if (name == "selected-frames-other-text") {
      // The same time, so the adapter does not refuse it for the selected frames. What the Reset then stages
      // is the shared planner's answer, which compares two forms' references as text.
      expect(
          reset.value("staged").toBool() && stored["stitching"]["calibration_frame_selection"].IsMap() &&
              stored["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:00",
          "A Reset to the saved reference time written another way must not be refused for its selected frames");
      continue;
    }
    if (!view) {
      expect(
          reset.value("staged").toBool() && !reset.value("changed").toBool() && !reset.value("pending").toBool() &&
              !reset.value("alignment_reused").toBool() && reset.value("invalidation_id").toString().isEmpty() &&
              read(game / "_hockeymon/config.yaml") == saved,
          selected ? "A Reset to the saved reference time must keep the selected frames and change nothing"
                   : "A Reset to the settings the game already has must change nothing and leave no solve pending");
      continue;
    }
    const bool solve = name != "framing";
    expect(
        reset.value("changed").toBool() && reset.value("pending").toBool() &&
            reset.value("alignment_reused").toBool() == !solve && state["status"].as<std::string>() == "pending" &&
            state["stale_from"].as<std::string>() == (solve ? "input" : "canvas") && bool(state["reframe"]) == !solve &&
            state["artifacts_invalidated"].as<bool>() == !solve,
        name == "no-method"
            ? "A Reset that states no synchronization method must stage a new solve, as one that changes it"
            : solve ? "A Reset that changes the synchronization method or the reference time must stage a new solve"
                    : "A Reset that changes the view alone must reuse the saved alignment");
    expect(
        bool(state["match_snapshot"]) == !solve,
        "Only a Reset that stages a new solve may release the matches of the saved alignment");
    // The record is the text of the geometry that was reviewed. A Reset keeps it, as the desktop's does. The
    // solve's own check of the staged configuration then finds this geometry reviewed and another one not.
    expect(
        stored["hstream_ui"]["projection_crop_geometry"].as<std::string>("") == reviewed &&
            projection_crop_reviewed(stored, reviewed) && !projection_crop_reviewed(stored, another),
        solve ? "A Reset that stages a new solve must keep the crop review record, for the solve to compare"
              : "A Reset that reuses the saved alignment must keep its crop review record");
    expect(
        (name == "no-method" ||
         stored["stitching"]["sync_method"].as<std::string>() == (name == "sync" ? "imu" : "audio")) &&
            stored["stitching"]["stitch_frame_time"].as<std::string>() == (name == "time" ? "00:00:05" : "00:00:00"),
        "Reset must stage the synchronization method and reference time its request states");
  }
  expect(read(source / "_hockeymon/config.yaml") == original, "Reset changed the selected source");
}

// A calibration older than the match-selection setting: neither its file nor its claim names a selection,
// which reads back as the legacy policy it was matched by. The baseline's default is another one today, so
// the saved calibration's own selection, not the baseline's, is what a Reset is compared with.
void reset_of_an_older_calibration(const QString& binary, const fs::path& source, const QJsonObject& optics) {
  const auto today = value(hm::baseline_config::load()).values["stitching"]["control_point_selection"];
  expect(today.as<std::string>() != "legacy", "The baseline's match selection must be another than the legacy one");
  for (const std::string name : {"default-selection-view", "default-selection", "legacy-selection-view"}) {
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    service_game(source, game, [](YAML::Node& config) {
      config["stitching"].remove("control_point_selection");
      config["hstream_ui"]["stitching_calibration"]["backend_generation"].remove("control_point_selection");
    });
    const bool view = name != "default-selection", solve = name != "legacy-selection-view";
    auto controls = reset_controls(optics, view ? "sharks-ice" : "");
    if (solve)
      controls.insert("control_point_selection", QString::fromStdString(today.as<std::string>()));
    const auto reset = invoke(
        binary, root, "calibration-view-reset", reset_payload(controls, view ? another_view() : saved_view(), view));
    const auto state =
        YAML::LoadFile((game / "_hockeymon/config.yaml").string())["hstream_ui"]["stitching_calibration"];
    expect(
        reset.value("changed").toBool() && reset.value("pending").toBool() &&
            reset.value("alignment_reused").toBool() == !solve &&
            state["stale_from"].as<std::string>() == (solve ? "input" : "canvas") && bool(state["reframe"]) == !solve,
        solve ? "A Reset to another match selection than an older calibration was made with must stage a new solve"
              : "A Reset that keeps an older calibration's match selection and changes the view must reuse the "
                "saved alignment");
  }
}

// A Reset that keeps the alignment leaves its request in the game's file, and the web service writes that
// file again, with PyYAML, before Play or Restart Stage reads it. A source start then comes back in its
// shortest spelling (3.2 for the 3.2000000000000002 yaml-cpp wrote) and the request's copy of a reference
// time with a fraction of a second as the number YAML 1.1 reads it as (5.5 for 00:00:05.500).
void reset_request_after_the_service_rewrite(const QString& binary, const fs::path& source, const QJsonObject& optics) {
  QTemporaryDir temporary;
  const fs::path root(temporary.path().toStdString()), game = root / "game";
  service_game(source, game, [](YAML::Node& config) {
    config["stitching"]["input_start_times"]["right.mp4"] = 3.2;
    // A setting the service states as a string, as its writer leaves it.
    config["stitching"]["stitch_frame_time"] = YAML::Load("'00:00:05.500'");
    config["hstream_ui"]["stitching_calibration"].remove("backend_generation");
    require(reserve_stitching_backend_generation_in_config(config, "completed-solve", choices(config)));
  });
  auto controls = reset_controls(optics, "sharks-ice");
  controls.insert("stitch_frame_time", "00:00:05.500");
  controls.insert("input_start_times", QJsonObject{{"right.mp4", 3.2}});
  const auto reset = invoke(binary, root, "calibration-view-reset", reset_payload(controls, another_view(), true));
  expect(
      reset.value("pending").toBool() && reset.value("alignment_reused").toBool(),
      "A Reset that changes the view of a game with a source start and a reference time must reuse its alignment");
  auto staged = read(game / "_hockeymon/config.yaml");
  const auto respell = [&](const std::string& from, const std::string& to) {
    size_t count = 0;
    for (auto at = staged.find(from); at != std::string::npos; at = staged.find(from, at + to.size())) {
      staged.replace(at, from.size(), to);
      ++count;
    }
    return count;
  };
  // The request's own copy of the reference is plain; the game's setting is quoted and stays a string.
  expect(
      respell("right.mp4: 3.2000000000000002\n", "right.mp4: 3.2\n") >= 2 &&
          respell("stitch_frame_time: 00:00:05.500\n", "stitch_frame_time: 5.5\n") == 1,
      "The staged configuration must hold the source start and the request's reference as yaml-cpp writes them");
  write(game / "_hockeymon/config.yaml", staged);
  {
    auto artifact_lock = value(lock_canvas_constraint_artifacts(game));
    auto config_lock = value(GameConfigTransactionLock::Acquire(game));
    const auto playback =
        ValidateStitchingReframeIntentLocked(game, YAML::LoadFile((game / "_hockeymon/config.yaml").string()));
    if (!playback.ok())
      std::cerr << playback.status() << '\n';
    expect(playback.ok(), "Play must accept a Reset's request after the service wrote the game's file again");
  }
  QJsonObject identity{{"generation", QJsonValue::Null}, {"config_sha256", digest(staged)}};
  identity["pending_reset"] =
      QJsonObject{{"invalidation_id", reset.value("invalidation_id")}, {"start_stage", "canvas"}};
  const auto restart = invoke(
      binary,
      root,
      "calibration-controls-stage",
      {{"version", 1},
       {"source", identity},
       {"before_controls", QJsonObject{}},
       {"desired_controls", QJsonObject{}},
       {"defaults", QJsonObject{}},
       {"sources", QJsonArray{}},
       {"force_reconfigure", true}});
  expect(
      restart.value("pending").toBool() && restart.value("start_stage").toString() == "input" &&
          !restart.value("alignment_reused").toBool(),
      "Restart Stage must accept a Reset's request after the service wrote the game's file again");
}
} // namespace

int main(int argc, char** argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  qputenv("HOME", home.path().toUtf8());
  QGuiApplication app(argc, argv);
  try {
    const bool promotion_only = argc == 3 && std::string(argv[2]) == "--promotion-review-only";
    expect(argc == 2 || promotion_only, "Pass adapter binary and optional --promotion-review-only");
    if (!promotion_only) {
      fresh_controls_staging(argv[1]);
      sparse_still_defaults(argv[1]);
    }
    // Uniform synthetic images do not always support Enblend seam optimization.
    // Exercise the explicitly enabled native hard-seam path for these tiny stills.
    qputenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1");
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    auto config = fixture(game);
    QProcess normalize;
    normalize.setWorkingDirectory(QString::fromStdString((game / "_hockeymon").string()));
    normalize.start("pano_modify", {"--rotate=0,-15,3", "--output=canonical.pto", "autooptimiser_out.pto"});
    expect(normalize.waitForFinished(30000) && normalize.exitCode() == 0, "Cannot prepare canonical real-Hugin source");
    fs::copy_file(
        game / "_hockeymon/canonical.pto",
        game / "_hockeymon/autooptimiser_out.pto",
        fs::copy_options::overwrite_existing);
    fs::copy_file(
        game / "_hockeymon/canonical.pto", game / "_hockeymon/hm_project.pto", fs::copy_options::overwrite_existing);
    provenance(game);
    write(game / "_hockeymon/config.yaml", YAML::Dump(config));
    promoted_review_staging(argv[1], game);
    if (promotion_only)
      return 0;

    {
      QTemporaryDir absolute_temporary;
      const fs::path absolute_root(absolute_temporary.path().toStdString()), absolute_game = absolute_root / "game";
      fs::copy(game, absolute_game, fs::copy_options::recursive);
      for (const char* project_name : {"hm_project.pto", "autooptimiser_out.pto"}) {
        const auto path = absolute_game / "_hockeymon" / project_name;
        auto project = QString::fromStdString(read(path));
        for (const char* image : {"left.png", "right.png"}) {
          const QString original = QString("n\"%1\"").arg(image);
          expect(project.contains(original), "Absolute-image regression requires relative source images");
          project.replace(
              original,
              QString("n\"%1\"").arg(QString::fromStdString((absolute_game / "_hockeymon" / image).string())));
        }
        write(path, project.toStdString());
      }
      const auto original_project = read(absolute_game / "_hockeymon/autooptimiser_out.pto");
      cv::Mat reviewed_mask(32, 64, CV_8U, cv::Scalar(0));
      reviewed_mask(cv::Rect(16, 8, 32, 16)).setTo(255);
      expect(
          cv::imwrite((absolute_game / "_hockeymon/panorama_crop_mask.png").string(), reviewed_mask),
          "Cannot prepare the reviewed ice mask");
      const auto crop_view = invoke(argv[1], absolute_root, "calibration-view-read", {{"kind", "crop"}});
      const auto overlay = cv::imread(
          (absolute_root / crop_view.value("rink_mask").toString().toStdString()).string(), cv::IMREAD_UNCHANGED);
      expect(
          !overlay.empty() && overlay.type() == CV_8UC4 && overlay.at<cv::Vec4b>(0, 0)[3] == 0 &&
              overlay.at<cv::Vec4b>(overlay.rows / 2, overlay.cols / 2)[3] > 0,
          "Saved crop reads publish a transparent overlay of the reviewed ice");
      // Feed distinct stills to the display and analysis paths. Real NONA
      // already rendered the hard seam above; keep this comparison deterministic.
      QTemporaryDir seam_tools;
      const fs::path tools(seam_tools.path().toStdString());
      fs::copy_file(absolute_root / crop_view.value("preview").toString().toStdString(), tools / "hard.png");
      expect(
          cv::imwrite((tools / "blend.png").string(), cv::Mat(overlay.size(), CV_8UC3, cv::Scalar(0, 255, 0))),
          "Cannot prepare the blended preview");
      write(tools / "nona", R"(#!/bin/sh
case "$5" in
  --seam=blend) cp "${0%/*}/blend.png" "$7" ;;
  --seam=hard) cp "${0%/*}/hard.png" "$7" ;;
  *) exit 64 ;;
esac
)");
      fs::permissions(tools / "nona", fs::perms::owner_all);
      const auto original_path = qgetenv("PATH");
      qputenv("PATH", seam_tools.path().toUtf8() + ":" + original_path);
      const QJsonObject blend_request{
          {"kind", "crop"},
          {"snapshot", crop_view.value("snapshot")},
          {"blend", true},
          {"crop", crop_view.value("crop")},
          {"automatic", crop_view.value("automatic")}};
      const auto blended = invoke(argv[1], absolute_root, "calibration-view-preview", blend_request);
      const auto blended_overlay = cv::imread(
          (absolute_root / blended.value("rink_mask").toString().toStdString()).string(), cv::IMREAD_UNCHANGED);
      expect(
          blended.value("auto_crop") == crop_view.value("auto_crop") && !blended_overlay.empty() &&
              cv::norm(overlay, blended_overlay, cv::NORM_INF) == 0 &&
              read(absolute_root / blended.value("preview").toString().toStdString()) == read(tools / "blend.png"),
          "Seam blending must preserve Auto bounds and ice pixels");
      fs::remove(tools / "hard.png");
      const auto display_only = invoke(argv[1], absolute_root, "calibration-view-preview", blend_request);
      expect(
          !display_only.contains("auto_crop") && !display_only.contains("rink_mask") &&
              read(absolute_root / display_only.value("preview").toString().toStdString()) == read(tools / "blend.png"),
          "Optional hard seam failure preserves the blended preview");
      qputenv("PATH", original_path);
      const auto absolute_view = invoke(argv[1], absolute_root, "calibration-view-read", {{"kind", "leveling"}});
      QJsonArray cameras;
      for (int camera = 0; camera < 2; ++camera) {
        QJsonArray points;
        for (int x : {128, 256, 384}) {
          points.append(QJsonArray{x, 64});
          points.append(QJsonArray{x, 192});
        }
        cameras.append(points);
      }
      const auto estimated = invoke(
          argv[1],
          absolute_root,
          "calibration-view-estimate",
          {{"kind", "leveling"},
           {"snapshot", absolute_view.value("snapshot")},
           {"angles", QJsonArray{0, 0, 0}},
           {"method", "posts"},
           {"points", cameras}});
      const auto angles = estimated.value("angles").toArray();
      expect(
          angles.size() == 3 && std::abs(angles[1].toDouble()) < 1e-4 && std::abs(angles[2].toDouble()) < 1e-4 &&
              read(absolute_game / "_hockeymon/autooptimiser_out.pto") == original_project,
          "Saved editors must localize absolute private image paths without changing the saved project");
    }
    {
      QTemporaryDir start_temporary;
      const fs::path start_root(start_temporary.path().toStdString()), start_game = start_root / "game";
      fs::copy(game, start_game, fs::copy_options::recursive);
      auto with_start = YAML::Clone(config);
      with_start["stitching"]["input_start_times"]["right.mp4"] = 102;
      with_start["hstream_ui"]["stitching_calibration"].remove("backend_generation");
      require(reserve_stitching_backend_generation_in_config(with_start, "completed-solve", choices(with_start)));
      write(start_game / "_hockeymon/config.yaml", YAML::Dump(with_start));
      const auto opened_start = invoke(argv[1], start_root, "calibration-view-read", {{"kind", "leveling"}});
      QJsonObject selected_start{
          {"kind", "leveling"}, {"snapshot", opened_start.value("snapshot")}, {"angles", QJsonArray{0, -20, 4}}};
      invoke(argv[1], start_root, "calibration-view-preview", selected_start);
      selected_start.insert("preview_verified", true);
      const auto saved_start = invoke(argv[1], start_root, "calibration-view-save", selected_start);
      const auto stored_start = YAML::LoadFile((start_game / "_hockeymon/config.yaml").string());
      expect(
          saved_start.value("alignment_reused").toBool() && saved_start.value("calibration_complete").toBool() &&
              value(read_stitch_camera_selection(stored_start)).input_start_times.at("right.mp4") == 102 &&
              value(read_stitch_projection_framing(stored_start)).rotation_degrees == std::array<double, 3>{0, -20, 4},
          "Web leveling must preserve source starts and complete with the existing alignment");
    }
    const auto opened = invoke(argv[1], root, "calibration-view-read", {{"kind", "leveling"}});
    controls_staging(argv[1], game);
    restart_controls_staging(argv[1], game);
    frozen_optics_staging(argv[1], game);
    controls_staging_regressions(argv[1], game);
    clean_stitching(argv[1], game);
    const auto snap = opened.value("snapshot");
    expect(opened.value("image_sizes").toArray().size() == 2, "Original images must be exposed");
    // Reset only stages configuration. The selected source and its optimized
    // camera alignment remain unchanged until Save Preset and the next run.
    const auto source_bytes = [&] {
      std::ifstream input(game / "_hockeymon/config.yaml");
      return std::string(std::istreambuf_iterator<char>(input), {});
    }();
    const QJsonObject optics{
        {"camera_config", "gopro-mission-1"},
        {"camera_fov", QJsonObject{{"horizontal_fov", 109}, {"vertical_fov", 64}}},
        {"input_lens",
         QJsonObject{
             {"projection", "rectilinear"},
             {"optimization", "auto"},
             {"distortion", QJsonArray{0, 0, 0}},
             {"center_offset", QJsonArray{0, 0}}}},
        {"camera_automation", QJsonObject{{"fov", false}, {"lens", false}}},
        {"rink_config", "sharks-ice"}};
    for (const char* backend : {"opencv-magsac", "opencv-affine-ransac"}) {
      QTemporaryDir reset_temporary;
      const fs::path reset_root(reset_temporary.path().toStdString()), reset_game = reset_root / "game";
      auto opencv = fixture(reset_game);
      opencv["stitching"]["mapping_backend"] = backend;
      opencv["stitching"]["projection"] = "rectilinear";
      opencv["stitching"]["run_autooptimizer"] = false;
      opencv["hstream_ui"]["stitching_calibration"].remove("backend_generation");
      require(reserve_stitching_backend_generation_in_config(opencv, "completed-solve", choices(opencv)));
      write(reset_game / "_hockeymon/config.yaml", YAML::Dump(opencv));
      // OpenCV's completed maps do not provide a NONA optimized project or
      // Hugin canvas provenance. Its saved image editors must still reject it.
      for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
        fs::remove(reset_game / "_hockeymon" / name);
      for (const char* kind : {"leveling", "crop"})
        invoke(argv[1], reset_root, "calibration-view-read", {{"kind", kind}}, false);
      auto controls = optics;
      controls.insert("mapping_backend", "nona");
      controls.insert("projection", "general-panini");
      controls.insert("run_autooptimizer", true);
      const QJsonObject payload{
          {"config", QJsonObject{{"stitching", controls}}},
          {"defaults", QJsonObject{{"stitching", QJsonObject{{"rink_config", "sharks-ice"}}}}},
          {"source_changed", false},
          {"settings_changed", true},
          {"output_changed", false}};
      const auto reset = invoke(argv[1], reset_root, "calibration-view-reset", payload);
      const auto stored = YAML::LoadFile((reset_game / "_hockeymon/config.yaml").string());
      const auto state = stored["hstream_ui"]["stitching_calibration"];
      expect(
          reset.value("changed").toBool() && reset.value("pending").toBool() &&
              !reset.value("alignment_reused").toBool() && state["status"].as<std::string>() == "pending" &&
              state["stale_from"].as<std::string>() == "input" && !state["reframe"] && !state["backend_generation"] &&
              stored["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
              stored["stitching"]["projection"].as<std::string>() == "general-panini",
          "Reset from either completed OpenCV backend must stage a full default NONA solve without Hugin artifacts");
      expect(
          reset.value("rotation_inherited").toBool() && reset.value("angles").toArray() == QJsonArray{0, -15, 0} &&
              stored["stitching"]["projection_framing"]["rotation_degrees"].IsNull(),
          "An OpenCV Reset must preserve inherited default framing");
      restart_pending_reset(argv[1], reset_game, reset);
      const auto pending_bytes = YAML::Dump(stored);
      invoke(argv[1], reset_root, "calibration-view-reset", payload, false);
      expect(
          YAML::Dump(YAML::LoadFile((reset_game / "_hockeymon/config.yaml").string())) == pending_bytes,
          "Config-only Reset inspection must still reject an unfinished calibration without changing it");
    }
    for (bool solver_changed : {false, true}) {
      QTemporaryDir reset_temporary;
      const fs::path reset_root(reset_temporary.path().toStdString());
      fs::copy(game, reset_root / "game", fs::copy_options::recursive);
      auto controls = optics;
      if (solver_changed)
        controls.insert("calibration_frame_count", 3);
      const auto reset = invoke(
          argv[1],
          reset_root,
          "calibration-view-reset",
          {{"config", QJsonObject{{"stitching", controls}}},
           {"defaults", QJsonObject{{"stitching", QJsonObject{{"rink_config", "sharks-ice"}}}}},
           {"source_changed", false},
           {"settings_changed", true},
           {"output_changed", false}});
      if (reset.value("alignment_reused").toBool() != !solver_changed) {
        std::cerr << QJsonDocument(reset).toJson().constData();
      }
      expect(
          reset.value("staged").toBool() && reset.value("pending").toBool() &&
              reset.value("alignment_reused").toBool() == !solver_changed,
          "Reset must distinguish preserved alignment from changed solve inputs");
      expect(
          reset.value("rotation_inherited").toBool() && reset.value("angles").toArray() == QJsonArray{0, -15, 0},
          "Reset inherits the resolved nonzero rink default instead of inventing zero angles");
      expect(
          reset.value("rink_config").toString() == "sharks-ice" &&
              reset.value("rink_profiles").toObject().value("sharks-ice").toBool(),
          "Reset carries native rink ownership for dormant browser fixed-edge controls");
      const auto reset_config = YAML::LoadFile((reset_root / "game/_hockeymon/config.yaml").string());
      const auto state = reset_config["hstream_ui"]["stitching_calibration"];
      expect(
          reset_config["stitching"]["projection_framing"]["rotation_degrees"].IsNull(),
          "Reset preserves null/inherited leveling in private YAML");
      expect(
          state["status"].as<std::string>() == "pending" &&
              state["stale_from"].as<std::string>() == (solver_changed ? "input" : "canvas") &&
              reset_config["rink"]["scoreboard"]["perspective_polygon"].IsNull(),
          "Reset owns pending regeneration and invalidates dependent scoreboard geometry");
      expect(reset.value("config_sha256").toString().size() == 64, "Reset receipt must bind the exact staged config");
      restart_pending_reset(argv[1], reset_root / "game", reset);
      invoke(argv[1], reset_root, "calibration-view-read", {{"kind", "leveling"}}, false);
    }
    {
      QTemporaryDir reset_temporary;
      const fs::path reset_root(reset_temporary.path().toStdString()), reset_game = reset_root / "game";
      fs::copy(game, reset_game, fs::copy_options::recursive);
      const auto output = write_crop_evidence(reset_game);
      const QJsonObject defaults{
          {"rink_config", "sharks-ice"},
          {"projection_framing", QJsonObject{{"auto_crop", true}, {"rotation_degrees", QJsonArray{0, -15, 3}}}}};
      const auto reset = invoke(
          argv[1],
          reset_root,
          "calibration-view-reset",
          {{"config", QJsonObject{{"stitching", optics}}},
           {"defaults", QJsonObject{{"stitching", defaults}}},
           {"source_changed", false},
           {"settings_changed", true},
           {"output_changed", false}});
      expect(reset.value("alignment_reused").toBool() && reset.value("automatic").toBool(), "Reset stages Auto Crop");
      expect_crop_evidence(reset_game, YAML::LoadFile((reset_game / "_hockeymon/config.yaml").string()), output);
    }
    {
      QTemporaryDir reset_temporary;
      const fs::path reset_root(reset_temporary.path().toStdString());
      fs::copy(game, reset_root / "game", fs::copy_options::recursive);
      auto controls = optics;
      controls.insert("rink_config", "");
      const auto reset = invoke(
          argv[1],
          reset_root,
          "calibration-view-reset",
          {{"config", QJsonObject{{"stitching", controls}}},
           {"defaults",
            QJsonObject{
                {"stitching",
                 QJsonObject{
                     {"projection_framing",
                      QJsonObject{
                          {"auto_fov", false},
                          {"horizontal_fov", 180},
                          {"rotation_degrees", QJsonArray{0, -15, 3}}}}}}}},
           {"source_changed", false},
           {"settings_changed", false},
           {"output_changed", false}});
      expect(
          !reset.value("changed").toBool() && !reset.value("pending").toBool(),
          "Identical default framing does not invalidate or adopt a new calibration");
    }
    reset_service_requests(argv[1], game, optics);
    reset_of_an_older_calibration(argv[1], game, optics);
    reset_request_after_the_service_rewrite(argv[1], game, optics);
    const auto unchanged_bytes = [&] {
      std::ifstream input(game / "_hockeymon/config.yaml");
      return std::string(std::istreambuf_iterator<char>(input), {});
    }();
    expect(source_bytes == unchanged_bytes, "Staging or cancelling Reset must preserve the selected source bytes");
    QJsonArray cameras;
    for (int camera = 0; camera < 2; ++camera) {
      QJsonArray points;
      for (int x : {128, 256, 384}) {
        points.append(QJsonArray{x, 64});
        points.append(QJsonArray{x, 192});
      }
      cameras.append(points);
    }
    const auto estimate = invoke(
        argv[1],
        root,
        "calibration-view-estimate",
        {{"kind", "leveling"},
         {"snapshot", snap},
         {"angles", QJsonArray{0, 0, 0}},
         {"method", "posts"},
         {"points", cameras}});
    const auto recovered = estimate.value("angles").toArray();
    expect(
        recovered.size() == 3 && std::abs(recovered[1].toDouble()) < 1e-4 && std::abs(recovered[2].toDouble()) < 1e-4,
        "Saved estimator must remove the published rotation before fitting original-image posts");
    invoke(
        argv[1],
        root,
        "calibration-view-landmarks",
        {{"kind", "leveling"}, {"snapshot", snap}, {"angles", QJsonArray{0, 0, 0}}},
        false);
    const QJsonArray angles{0, -20, 4};
    const QJsonObject selected{{"kind", "leveling"}, {"snapshot", snap}, {"angles", angles}};
    auto preview = invoke(argv[1], root, "calibration-view-preview", selected);
    expect(
        preview.value("angles") == angles && fs::is_regular_file(root / "view-preview.png"),
        "Actual Hugin preview must match selected angles");
    invoke(argv[1], root, "calibration-view-save", selected, false);
    auto saving = selected;
    saving.insert("preview_verified", true);
    const auto saved = invoke(argv[1], root, "calibration-view-save", saving);
    expect(
        saved.value("saved").toBool() && saved.value("calibration_complete").toBool() &&
            saved.value("alignment_reused").toBool(),
        "Save must reuse and publish the saved alignment");
    const auto stored = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    expect(
        value(read_stitch_projection_framing(stored)).rotation_degrees == std::array<double, 3>{0, -20, 4},
        "Selected rotation must be published");
    invoke(argv[1], root, "calibration-view-preview", selected, false);
    const auto crop = invoke(argv[1], root, "calibration-view-read", {{"kind", "crop"}});
    const QJsonObject cropped{
        {"kind", "crop"},
        {"snapshot", crop.value("snapshot")},
        {"crop", QJsonArray{0.1, 0.9, 0.1, 0.9}},
        {"automatic", false}};
    const auto final = invoke(argv[1], root, "calibration-view-save", cropped);
    expect(
        final.value("saved").toBool() && final.value("calibration_complete").toBool(),
        "Crop save must publish a new view");
    saved_view_renderer(argv[1], game);
    saved_view_controls_staging(argv[1], game);
    retired_scoreboard_staging(argv[1], game);
    const auto hugin = [&]() {
      auto lock = value(lock_canvas_constraint_artifacts(game));
      return value(stitch_artifact_generation_id_locked(game));
    }();
    const std::string output = "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(hugin.size()) + "\n" +
        hugin + "post-stitch-rotate-degrees:0\noutput-size:64x32\n";
    auto output_config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    output_config["rink"]["stitched_output_generation"] = output;
    output_config["rink"]["stitched_output_persisted_rotation_degrees"] = 0.0;
    write(game / "_hockeymon/config.yaml", YAML::Dump(output_config));
    const auto rotation = invoke(
        argv[1],
        root,
        "calibration-view-rotation-stage",
        {{"source_generation", QString::fromStdString(output)}, {"post_stitch_rotate_degrees", 7.0}});
    expect(
        rotation.value("changed").toBool() && rotation.value("hugin_generation").toString().toStdString() == hugin &&
            YAML::LoadFile((game / "_hockeymon/config.yaml").string())["stitching"]["post_stitch_rotate_degrees"]
                    .as<double>() == 7.0,
        "Private rotation staging must preserve exact Hugin input and publish checked artifact receipts");
    invoke(
        argv[1],
        root,
        "calibration-view-rotation-stage",
        {{"source_generation", QString::fromStdString(output)}, {"post_stitch_rotate_degrees", 8.0}},
        false);
    std::cout << "Saved calibration real-Hugin tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
