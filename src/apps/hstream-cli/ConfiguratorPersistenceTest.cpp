#include "src/apps/hstream-cli/StitcherOnePassConfig.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/configurator.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>

#include <gst/gst.h>
#include <opencv2/imgcodecs.hpp>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/program/ScoreboardReadingProperty.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/SourceIdentity.h"

GST_DEBUG_CATEGORY(NVDS_APP);

namespace hm {

struct ConfiguratorTestAccess {
  static absl::Status configure_encode_job(Configurator* configurator, bool stitching_calibration_only = false) {
    YAML::Node pipeline = configurator->config_["pipeline"];
    return configurator->configure_encode_job(pipeline, stitching_calibration_only);
  }
  static absl::Status configure_program_watch(Configurator* configurator) {
    auto pipeline = configurator->config_["pipeline"];
    return configurator->configure_program_watch(pipeline);
  }
  static absl::Status configure_encode_file_outputs(Configurator* configurator) {
    YAML::Node pipeline = configurator->config_["pipeline"];
    return configurator->configure_encode_file_outputs(pipeline, {});
  }
  static absl::Status reconcile_selected_frame_count_override(
      Configurator* configurator,
      const std::string& expected_invalidation_id = {}) {
    return configurator->reconcile_selected_frame_count_override(expected_invalidation_id);
  }
  static const std::string& active_stitching_generation(const Configurator& configurator) {
    return configurator.active_stitching_invalidation_id_;
  }
  static absl::Status invalidate_rotation_dependent_cache(Configurator* configurator) {
    return configurator->invalidate_rotation_dependent_cache_if_needed(configurator->resolved_game_dir());
  }
  static absl::Status configure_source_bit_depth(Configurator* configurator, bool stitching_calibration_only) {
    YAML::Node pipeline = configurator->config_["pipeline"];
    return configurator->configure_source_bit_depth(pipeline, {}, stitching_calibration_only);
  }

  static absl::Status configure_stitching_calibration_archive_name(Configurator* configurator) {
    YAML::Node pipeline = configurator->config_["pipeline"];
    return configurator->configure_stitching_calibration_archive_name(pipeline);
  }

  static void set_explicit_null_output_path(Configurator* configurator) {
    configurator->config_["video_out"]["output_video_path"] = YAML::Node(YAML::NodeType::Null);
    configurator->explicit_value_ranks_["video_out.output_video_path"] = 3;
  }

  static void set_explicit_rank(Configurator* configurator, const std::string& path, int rank) {
    configurator->explicit_value_ranks_[path] = rank;
  }

  static int explicit_rank(const Configurator* configurator, const std::string& path) {
    return configurator->explicit_value_rank(path);
  }

  static void set_config(Configurator* configurator, const YAML::Node& config) {
    configurator->config_ = YAML::Clone(config);
    if (!configurator->config_["output"])
      configurator->config_["output"] = YAML::Clone(hm::baseline_config::load()->values["output"]);
    configurator->explicit_value_ranks_.clear();
  }

  static absl::Status apply_scoreboard(Configurator* configurator) {
    auto pipeline = configurator->config_["pipeline"];
    return configurator->apply_scoreboard_perspective(pipeline);
  }

  static absl::Status import_stitching_orientation(Configurator* configurator, const std::filesystem::path& game_dir) {
    return stitching::ImportCalibrationOrientation(
        game_dir, configurator->active_stitching_invalidation_id_, configurator->config_, configurator->private_config_);
  }

  static void set_memory_profile_layers(
      Configurator* configurator,
      const YAML::Node& baseline,
      const YAML::Node& user,
      const YAML::Node& game) {
    configurator->recording_config_layers_ = YAML::Node(YAML::NodeType::Map);
    configurator->recording_config_layers_["baseline"] = YAML::Clone(baseline);
    configurator->recording_config_layers_["user"] = YAML::Clone(user);
    configurator->recording_config_layers_["game"] = YAML::Clone(game);
    configurator->explicit_value_ranks_.clear();
    configurator->record_explicit_overlay(user, {}, 1);
    configurator->record_explicit_overlay(game, {}, 2);
  }

  static absl::Status apply_gpu_memory_profile(Configurator* configurator, uint64_t total_memory_bytes) {
    YAML::Node pipeline = configurator->config_["pipeline"];
    return configurator->apply_gpu_memory_profile(pipeline, total_memory_bytes);
  }
};

} // namespace hm

namespace {

namespace fs = std::filesystem;

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

absl::StatusOr<YAML::Node> player_selection_fixture(
    const fs::path& directory,
    size_t frame_count = 1,
    double left_frame_offset = 0.0,
    bool frozen_optics = false,
    bool store_reference = true) {
  using namespace hm::stitching;
  YAML::Node config;
  if (store_reference)
    config["stitching"]["stitch_frame_time"] = "00:00:08";
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = frame_count;
  PlayerFrameObservation anchor;
  anchor.pair.timeline_pts_ns = 8 * kPlayerFrameSecond;
  StitchCameraSelection frozen_camera{"manual", 108, 90};
  frozen_camera.auto_fov = frozen_camera.auto_lens = false;
  for (size_t index = 0; index < 2; ++index) {
    const auto source_path = directory / (index ? "source-right.bin" : "source-left.bin");
    std::ofstream(source_path) << "physical source binding fixture";
    const auto source = BindPlayerFrameSource(source_path);
    if (!source.ok())
      return source.status();
    plan.sources.push_back(*source);
    anchor.pair.cameras[index] = {source->path, 8 * kPlayerFrameSecond, static_cast<uint32_t>(index), 0};
    config["game"]["videos"][index ? "right" : "left"].push_back(source->path);
    config["game"]["stitching"]["frame_offsets"][index ? "right" : "left"] = index ? 0.0 : left_frame_offset;
    if (frozen_optics) {
      StitchCameraOptics optics{frozen_camera.horizontal_fov, frozen_camera.vertical_fov, frozen_camera.input_lens};
      optics.configuration = "manual";
      optics.auto_fov = optics.auto_lens = false;
      optics.frozen = true;
      frozen_camera.input_cameras[stitch_input_camera_key(directory, source_path)] = optics;
    }
  }
  if (frozen_optics) {
    write_stitch_camera_selection(config, frozen_camera);
    config["stitching"]["auto_input_lens_frozen"] = true;
  }
  plan.selected.push_back(anchor);
  for (size_t index = 1; index < frame_count; ++index) {
    PlayerFrameObservation frame = anchor;
    frame.pair.timeline_pts_ns += index * kPlayerFrameSecond;
    for (auto& camera : frame.pair.cameras)
      camera.source_pts_ns += index * kPlayerFrameSecond;
    frame.coverage = {0};
    frame.eligible_people = 1;
    frame.size_band_counts = {1, 0, 0};
    frame.quality = 1;
    plan.selected.push_back(frame);
  }
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  plan.context["decode_anchor_ns"] = std::to_string(anchor.pair.timeline_pts_ns);
  const auto context = player_frame_source_context(config, anchor.pair.timeline_pts_ns);
  if (!context.ok())
    return context.status();
  plan.context["source_context"] = *context;
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return fingerprint.status();
  plan.fingerprint = *fingerprint;
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  return config;
}

} // namespace

int main() {
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  bool ok = true;
  {
    const auto directory = fs::temp_directory_path() / ("hstream-settings-overlay-" + std::to_string(getpid()));
    fs::create_directories(directory);
    fs::create_directories(directory / "_hockeymon");
    const auto path = directory / "session.yaml";
    hm::Configurator overlay_config("overlay", "configs", -1);
    hm::ConfiguratorTestAccess::set_config(
        &overlay_config,
        YAML::Load(
            "pipeline: {hmstitcher: {properties: {config-file: original.pto}}, sink0: {enable: 0}}\n"
            "stitching: {post_stitch_rotate_degrees: 0}\n"));
    const std::string contents =
        "game: {videos: {left: ['first,chapter=.mp4', second.mp4], right: [right.mp4]}}\n"
        "stitching: {post_stitch_rotate_degrees: 5, projection_framing: {crop: [1, 20, 3, 40]}}\n"
        "pipeline: {sink0: {enable: 1}}\n";
    std::ofstream(path) << contents;
    const auto applied = overlay_config.apply_settings_overlay(path);
    const auto values = overlay_config.config();
    ok &= expect(
        applied.ok() && values["game"]["videos"]["left"][0].as<std::string>() == "first,chapter=.mp4" &&
            values["game"]["videos"]["left"].size() == 2 &&
            values["stitching"]["projection_framing"]["crop"].size() == 4 &&
            values["pipeline"]["hmstitcher"]["properties"]["config-file"].as<std::string>() == "original.pto" &&
            values["pipeline"]["sink0"]["enable"].as<int>() == 1,
        "session overlays preserve chapter punctuation, arrays and structural native properties");
    ok &= expect(
        overlay_config.apply_config_item("stitching.post_stitch_rotate_degrees", "7").ok() &&
            overlay_config.config()["stitching"]["post_stitch_rotate_degrees"].as<double>() == 7,
        "explicit CLI leaf options override a session overlay");
    const auto before = YAML::Dump(overlay_config.config());
    std::ofstream(path) << "[not, a, mapping]\n";
    ok &= expect(
        !overlay_config.apply_settings_overlay(path).ok() && YAML::Dump(overlay_config.config()) == before,
        "invalid session overlays fail without changing the runtime configuration");
    const auto link = directory / "link.yaml";
    fs::create_symlink(path, link);
    ok &= expect(!overlay_config.apply_settings_overlay(link).ok(), "runtime overlays reject symlink inputs");
    std::ofstream(path) << std::string(16 * 1024 * 1024 + 1, 'x');
    ok &= expect(!overlay_config.apply_settings_overlay(path).ok(), "runtime overlays enforce the metadata byte limit");
    fs::remove_all(directory);
  }
  {
    const auto directory = fs::temp_directory_path() / ("hstream-preparation-output-" + std::to_string(getpid()));
    fs::create_directories(directory / "game");
    const auto manifest = hm::publication::CreateRun(directory / "game", directory / "work", "preparation-test");
    hm::publication::BeginRun(manifest);
    std::map<std::string, std::optional<std::string>> previous_environment;
    for (const char* name : {"HOME", "HSTREAM_JOB_MANIFEST", "HSTREAM_ARCHIVE_RUN_ID", "HSTREAM_FFMPEG"}) {
      const char* previous = std::getenv(name);
      previous_environment[name] = previous ? std::make_optional<std::string>(previous) : std::nullopt;
    }
    const auto preparation_home = directory / "home";
    fs::create_directories(preparation_home);
    ::setenv("HOME", preparation_home.c_str(), 1);
    ::setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
    ::setenv("HSTREAM_ARCHIVE_RUN_ID", "preparation-test", 1);
    // Timed mask preparation replaces HmApp/Configurator before playback. Its
    // empty reservation can be retired and recreated without entering the set
    // of outputs that successful pipeline completion must publish.
    for (int generation = 0; generation < 2; ++generation) {
      hm::Configurator preparation("game", "configs", -1);
      YAML::Node fixture = YAML::Load(
          "pipeline:\n"
          "  application: {complete-configuration: 1}\n"
          "  sink6: {type: 9, sink-id: 6, enable: 1, container: 2}\n");
      fixture["paths"]["output-root"] = (directory / "work").string();
      fixture["pipeline"]["sink6"]["output-file"] = (manifest.parent_path() / "program.mkv").string();
      hm::ConfiguratorTestAccess::set_config(&preparation, fixture);
      const auto status = hm::ConfiguratorTestAccess::configure_encode_file_outputs(&preparation);
      if (!status.ok())
        std::cerr << "Preparation output configuration: " << status << '\n';
      ok &= expect(status.ok(), "Replacement preparation can reserve the same archive pathname");
      ok &= expect(
          YAML::LoadFile(manifest.string())["outputs"].size() == 0,
          "Preparatory output reservations are not registered before effective graph selection");
    }

    const auto custom = directory / "custom" / "program.mkv";
    const auto configure_custom_output = [&](bool record) -> fs::path {
      hm::Configurator configured("game", "configs", -1);
      YAML::Node fixture = YAML::Load(
          "pipeline:\n"
          "  application: {complete-configuration: 1}\n"
          "  sink6: {type: 9, sink-id: 6, enable: 1, container: 2}\n");
      fixture["paths"]["output-root"] = (directory / "work").string();
      fixture["pipeline"]["sink6"]["output-file"] = custom.string();
      hm::ConfiguratorTestAccess::set_config(&configured, fixture);
      const auto status = hm::ConfiguratorTestAccess::configure_encode_file_outputs(&configured);
      if (!status.ok())
        throw std::runtime_error(status.ToString());
      const fs::path output = configured.config()["pipeline"]["sink6"]["output-file"].as<std::string>();
      if (record) {
        std::ofstream(output) << "completed managed custom archive";
        hm::publication::RegisterOutput(output, "program");
      }
      return output;
    };
    const auto unused_custom = configure_custom_output(false);
    const auto completed_custom = configure_custom_output(true);
    hm::publication::CompletePipeline(true, 0);
    ::setenv("HSTREAM_FFMPEG", "/bin/false", 1);
    bool publication_failed = false;
    try {
      hm::publication::Finalize(manifest);
    } catch (const std::exception& error) {
      publication_failed = std::string(error.what()).find("ffmpeg did not finish") != std::string::npos;
    }
    ok &= expect(publication_failed, "Custom archive publication can be retried after remux failure");

    const auto later_manifest = hm::publication::CreateRun(directory / "game", directory / "work", "later-custom-run");
    hm::publication::BeginRun(later_manifest);
    ::setenv("HSTREAM_JOB_MANIFEST", later_manifest.c_str(), 1);
    ::setenv("HSTREAM_ARCHIVE_RUN_ID", "later-custom-run", 1);
    const auto later_custom = configure_custom_output(false);
    const auto legacy_recovery = hm::configurator_internal::recover_stale_archive_work_files(custom);
    ok &= expect(
        legacy_recovery.ok() && legacy_recovery->empty() && fs::exists(completed_custom) && fs::exists(unused_custom) &&
            fs::exists(completed_custom.string() + ".hstream-owner-lock") && later_custom != completed_custom,
        "Later custom-path jobs and legacy recovery must preserve manifest-owned sources and reservations");

    // This regression exercises ownership and cleanup. The publication library's
    // media test separately verifies real ffmpeg stream-copy and faststart.
    const auto remux = directory / "copy-remux.sh";
    std::ofstream(remux) << "#!/bin/sh\ninput=\nprevious=\nfor argument do\n"
                            "  if [ \"$previous\" = -i ]; then input=$argument; fi\n"
                            "  previous=$argument\ndone\nexec /bin/cp -- \"$input\" \"$previous\"\n";
    fs::permissions(remux, fs::perms::owner_all);
    ::setenv("HSTREAM_FFMPEG", remux.c_str(), 1);
    const auto published = hm::publication::Finalize(manifest);
    ok &= expect(
        published.size() == 2 && fs::is_regular_file(published.front().path) && !fs::exists(manifest.parent_path()) &&
            !fs::exists(unused_custom) && !fs::exists(unused_custom.string() + ".hstream-owner-lock") &&
            !fs::exists(completed_custom) && !fs::exists(completed_custom.string() + ".hstream-owner-lock") &&
            fs::exists(later_custom) && fs::exists(later_custom.string() + ".hstream-owner-lock"),
        "Publication retry removes its unused external calibration reservations without touching a later run");
    for (const auto& [name, previous] : previous_environment) {
      if (previous)
        ::setenv(name.c_str(), previous->c_str(), 1);
      else
        ::unsetenv(name.c_str());
    }
    fs::remove_all(directory);
  }
  {
    auto baseline = hm::baseline_config::load();
    if (!expect(baseline.ok(), "Watch test needs the canonical baseline"))
      return 1;
    hm::Configurator watch("program-watch", "configs", -1);
    auto config = YAML::Clone(baseline->values);
    config["pipeline"]["sink4"] = YAML::Load("{type: 7, enable: 1, width: 1280, height: 720, bitrate: 4000000}");
    config["pipeline"]["sink6"] = YAML::Load("{type: 9, enable: 1, bitrate: 24000000}");
    config["web_preview"].remove("pending_events"); // Used only by the selectable preview.
    hm::ConfiguratorTestAccess::set_config(&watch, config);
    hm::ConfiguratorTestAccess::set_explicit_rank(&watch, "pipeline.sink4.bitrate", 2);
    auto check_watch = [&](unsigned bitrate) {
      if (!hm::ConfiguratorTestAccess::configure_program_watch(&watch).ok())
        return false;
      auto sink = watch.config()["pipeline"]["sink4"];
      return sink["width"].as<unsigned>() == config["web_preview"]["width"].as<unsigned>() &&
          sink["bitrate"].as<unsigned>() == bitrate &&
          sink["watch-rate-numerator"].as<unsigned>() == config["web_preview"]["rate_numerator"].as<unsigned>() &&
          sink["iframeinterval"].as<unsigned>() == config["web_preview"]["idr_interval"].as<unsigned>() &&
          watch.config()["pipeline"]["sink6"]["bitrate"].as<unsigned>() == 24000000;
    };
    ok &= expect(check_watch(4000000), "Program Watch must preserve an explicit sink bitrate and the archive");
    hm::ConfiguratorTestAccess::set_explicit_rank(&watch, "web_preview.bitrate", 3);
    ok &= expect(
        check_watch(config["web_preview"]["bitrate"].as<unsigned>()),
        "Program Watch must honor higher-precedence canonical preview settings");
  }
  {
    const auto directory = fs::temp_directory_path() / ("hstream-encode-job-" + std::to_string(getpid()));
    const char* original_home = std::getenv("HOME");
    const std::optional<std::string> saved_home =
        original_home ? std::make_optional<std::string>(original_home) : std::nullopt;
    const auto job_home = directory / "home";
    fs::create_directories(job_home);
    ::setenv("HOME", job_home.c_str(), 1);
    hm::Configurator job("job-test", "configs", -1);
    job.set_encode_job(true);
    YAML::Node fixture = YAML::Load(
        "pipeline:\n"
        "  application: {complete-configuration: 1}\n"
        "  sink1: {type: 2, enable: 1}\n"
        "  sink6: {type: 9, sink-id: 6, enable: 1, container: 2}\n"
        "  hmplaycropper: {enable: 1, show: 1, private-properties: {show: 1}}\n"
        "  ds-playtracker: {enable: 1, show: 1}\n");
    fixture["paths"]["output-root"] = directory.string();
    fixture["paths"]["game-root"] = (directory / "games").string();
    fixture["pipeline"]["sink6"]["output-file"] = (directory / "custom.mkv").string();
    fixture["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"] = directory.string();
    hm::ConfiguratorTestAccess::set_config(&job, fixture);
    const auto job_status = hm::ConfiguratorTestAccess::configure_encode_job(&job);
    const char* previous_root = std::getenv("HM_OUTPUT_WORK_DIR");
    const std::optional<std::string> saved_root =
        previous_root ? std::make_optional<std::string>(previous_root) : std::nullopt;
    ::setenv("HM_OUTPUT_WORK_DIR", directory.c_str(), 1);
    const auto output_status = hm::ConfiguratorTestAccess::configure_encode_file_outputs(&job);
    if (!job_status.ok() || !output_status.ok())
      std::cerr << "Encoding job configuration: " << job_status << "; outputs: " << output_status << '\n';
    ok &= expect(
        job_status.ok() && output_status.ok() && !job.config()["pipeline"]["sink1"]["enable"].as<int>() &&
            !job.config()["pipeline"]["ds-playtracker"]["show"].as<int>() &&
            !job.config()["pipeline"]["hmplaycropper"]["show"].as<int>() &&
            !job.config()["pipeline"]["hmplaycropper"]["private-properties"]["show"].as<int>() &&
            job.config()["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-game-id"].as<std::string>() ==
                "job-test" &&
            job.config()["pipeline"]["sink6"]["output-file"].as<std::string>() == (directory / "custom.mp4").string() &&
            job.config()["pipeline"]["sink6"]["container"].as<int>() == NV_DS_CONTAINER_MP4,
        "Encoding jobs must disable rendering, capture telemetry, and convert custom archive paths to MP4");
    fixture["hstream_ui"]["job"]["capture_telemetry"] = false;
    hm::ConfiguratorTestAccess::set_config(&job, fixture);
    ok &= expect(
        hm::ConfiguratorTestAccess::configure_encode_job(&job).ok() &&
            job.config()["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"]
                .as<std::string>()
                .empty(),
        "Encoding jobs must honor an explicit unchecked DriveGPT checkbox");
    for (const char* aliases :
         {"{telemetry-db-dir: /first, telemetry-csv-dir: /last}",
          "{telemetry_csv_dir: /first, telemetry_db_dir: /last}",
          "{telemetry-csv-dir: /custom}"}) {
      for (bool capture : {false, true}) {
        fixture["hstream_ui"]["job"]["capture_telemetry"] = capture;
        fixture["pipeline"]["ds-playtracker"]["private-properties"] = YAML::Load(aliases);
        hm::ConfiguratorTestAccess::set_config(&job, fixture);
        const auto status = hm::ConfiguratorTestAccess::configure_encode_job(&job);
        const auto resolved = job.config()["pipeline"]["ds-playtracker"]["private-properties"];
        const std::string expected =
            !capture ? "" : (std::string(aliases).find("/last") != std::string::npos ? "/last" : "/custom");
        ok &= expect(
            status.ok() && resolved["telemetry-db-dir"].as<std::string>() == expected &&
                !resolved["telemetry-csv-dir"].IsDefined() && !resolved["telemetry_csv_dir"].IsDefined() &&
                !resolved["telemetry_db_dir"].IsDefined(),
            "Encoding jobs must resolve legacy telemetry aliases in runtime order and honor capture opt-out");
      }
    }
    for (const char* spelling : {"plugin-private-config", "plugin_private_config"}) {
      for (bool capture : {false, true}) {
        auto typed_fixture = YAML::Clone(fixture);
        typed_fixture["hstream_ui"]["job"]["capture_telemetry"] = capture;
        for (const char* element : {"hmstitcher", "ds-playtracker", "hmplaycropper"})
          typed_fixture["pipeline"][element]["properties"][spelling] = "show=1";
        typed_fixture["pipeline"]["ds-playtracker"]["properties"][spelling] =
            "show=1;draw=1;telemetry_db_dir=/first;telemetry-csv-dir=/typed";
        hm::ConfiguratorTestAccess::set_config(&job, typed_fixture);
        const auto status = hm::ConfiguratorTestAccess::configure_encode_job(&job);
        ok &= expect(status.ok(), "Encoding jobs must accept typed private configuration overrides");
        for (const char* element : {"hmstitcher", "hmplaycropper"})
          ok &= expect(
              job.config()["pipeline"][element]["properties"][spelling].as<std::string>() == "show=1;show=0",
              "Typed private configuration cannot re-enable job previews");
        const std::string directory = capture ? "/typed" : "";
        ok &= expect(
            job.config()["pipeline"]["ds-playtracker"]["properties"][spelling].as<std::string>() ==
                    "show=1;draw=1;telemetry_db_dir=/first;telemetry-csv-dir=/typed;show=0;telemetry-db-dir=" +
                        directory + ";telemetry-game-id=job-test" &&
                job.config()["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"]
                        .as<std::string>() == directory,
            "Typed overrides retain unrelated settings and obey the final telemetry selection");
      }
    }
    auto stitched_fixture = YAML::Clone(fixture);
    stitched_fixture["hstream_ui"]["job"]["capture_telemetry"] = true;
    stitched_fixture["pipeline"]["sink6"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    for (const char* stage : {"primary-gie", "tracker", "ds-fieldmask", "ds-playtracker", "hmplaycropper"})
      stitched_fixture["pipeline"][stage]["enable"] = 1;
    hm::pipeline_internal::configure_stitching_calibration_pipeline(stitched_fixture["pipeline"]);
    hm::ConfiguratorTestAccess::set_config(&job, stitched_fixture);
    const auto stitched_job_status = hm::ConfiguratorTestAccess::configure_encode_job(&job, true);
    const auto stitched_output_status = hm::ConfiguratorTestAccess::configure_encode_file_outputs(&job);
    if (!stitched_job_status.ok() || !stitched_output_status.ok())
      std::cerr << "Stitched job configuration: " << stitched_job_status << "; outputs: " << stitched_output_status
                << '\n';
    ok &= expect(
        stitched_job_status.ok() && stitched_output_status.ok() &&
            job.config()["pipeline"]["sink6"]["enable"].as<int>() == 1 &&
            job.config()["pipeline"]["sink6"]["container"].as<int>() == NV_DS_CONTAINER_MP4 &&
            job.config()["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"]
                .as<std::string>()
                .empty(),
        "Stitched-only jobs must encode MP4 without requiring DriveGPT or a Program tracker");
    for (const char* stage : {"primary-gie", "tracker", "ds-fieldmask", "ds-playtracker", "hmplaycropper"})
      ok &= expect(
          job.config()["pipeline"][stage]["enable"].as<int>() == 0,
          "Stitched-only jobs must keep Program processing disabled");
    for (const auto type :
         {NV_DS_SINK_ENCODE_FILE, NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE}) {
      stitched_fixture["pipeline"]["sink2"]["enable"] = 1;
      stitched_fixture["pipeline"]["sink2"]["type"] = static_cast<int>(type);
      hm::ConfiguratorTestAccess::set_config(&job, stitched_fixture);
      ok &= expect(
          !hm::ConfiguratorTestAccess::configure_encode_job(&job, true).ok(),
          "Stitching-only jobs must reject either Program archive even when Stitched is also enabled");
    }
    fixture["pipeline"]["sink6"]["enable"] = 0;
    hm::ConfiguratorTestAccess::set_config(&job, fixture);
    ok &= expect(
        !hm::ConfiguratorTestAccess::configure_encode_job(&job).ok(),
        "A final configuration with no file encoder must fail before running");
    if (saved_root)
      ::setenv("HM_OUTPUT_WORK_DIR", saved_root->c_str(), 1);
    else
      ::unsetenv("HM_OUTPUT_WORK_DIR");
    if (saved_home)
      ::setenv("HOME", saved_home->c_str(), 1);
    else
      ::unsetenv("HOME");
    fs::remove_all(directory);
  }
  const auto memory_profile_fixture = [] {
    return YAML::Load(
        "pipeline:\n"
        "  application: {global-gpu-id: 0}\n"
        "  source0: {num-extra-surfaces: 4, low-latency-mode: 0}\n"
        "  source1: {num-extra-surfaces: 4, low-latency-mode: 0}\n"
        "  hmstitcher:\n"
        "    num-output-buffers: 2\n"
        "    pre-converter-output-buffers: 0\n"
        "    properties: {output-pool-extra-buffers: 4}\n"
        "    private-properties: {compact-workspace: false}\n"
        "  hmplaycropper:\n"
        "    num-output-buffers: 3\n"
        "    properties: {output-pool-extra-buffers: 4}\n"
        "  primary-gie: {batch-size: 2, config-file: config_infer_yolov8_hockey.yaml}\n");
  };
  constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
  hm::Configurator automatic_low_memory("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&automatic_low_memory, memory_profile_fixture());
  const bool automatic_low_memory_applied =
      hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&automatic_low_memory, 8 * kGiB).ok();
  const YAML::Node automatic_low_pipeline = automatic_low_memory.config()["pipeline"];
  ok &= expect(
      automatic_low_memory_applied && automatic_low_pipeline["source0"]["num-extra-surfaces"].as<int>() == 0 &&
          automatic_low_pipeline["source1"]["low-latency-mode"].as<int>() == 1 &&
          automatic_low_pipeline["hmstitcher"]["num-output-buffers"].as<int>() == 1 &&
          automatic_low_pipeline["hmstitcher"]["pre-converter-output-buffers"].as<int>() == 1 &&
          automatic_low_pipeline["hmstitcher"]["properties"]["output-pool-extra-buffers"].as<int>() == 0 &&
          automatic_low_pipeline["hmstitcher"]["private-properties"]["compact-workspace"].as<bool>() &&
          automatic_low_pipeline["hmplaycropper"]["num-output-buffers"].as<int>() == 1 &&
          automatic_low_pipeline["primary-gie"]["batch-size"].as<int>() == 1 &&
          automatic_low_pipeline["primary-gie"]["workspace-size"].as<int>() == 64 &&
          automatic_low_pipeline["primary-gie"]["config-file"].as<std::string>() ==
              "config_infer_yolov8_hockey_fp16.yaml",
      "The automatic profile must apply the qualified low-memory settings at exactly 8 GiB");

  hm::Configurator automatic_standard_memory("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&automatic_standard_memory, memory_profile_fixture());
  const bool automatic_standard_memory_applied =
      hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&automatic_standard_memory, 8 * kGiB + 1).ok();
  const YAML::Node automatic_standard_pipeline = automatic_standard_memory.config()["pipeline"];
  ok &= expect(
      automatic_standard_memory_applied &&
          automatic_standard_pipeline["source0"]["num-extra-surfaces"].as<int>() == 4 &&
          automatic_standard_pipeline["hmstitcher"]["num-output-buffers"].as<int>() == 2 &&
          !automatic_standard_pipeline["hmstitcher"]["private-properties"]["compact-workspace"].as<bool>() &&
          automatic_standard_pipeline["hmplaycropper"]["num-output-buffers"].as<int>() == 3 &&
          automatic_standard_pipeline["primary-gie"]["batch-size"].as<int>() == 2 &&
          automatic_standard_pipeline["primary-gie"]["config-file"].as<std::string>() ==
              "config_infer_yolov8_hockey.yaml",
      "GPUs above 8 GiB must retain the configured buffer and batch sizes");

  hm::Configurator game_profile_ignored("", "", hm::Configurator::kUseConfigFileGpu);
  YAML::Node game_profile_fixture = memory_profile_fixture();
  game_profile_fixture["runtime"]["gpu_memory_profile"] = "low";
  hm::ConfiguratorTestAccess::set_config(&game_profile_ignored, game_profile_fixture);
  hm::ConfiguratorTestAccess::set_memory_profile_layers(
      &game_profile_ignored,
      YAML::Node(YAML::NodeType::Map),
      YAML::Load("runtime: {gpu_memory_profile: standard}"),
      YAML::Load("runtime: {gpu_memory_profile: low}"));
  ok &= expect(
      hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&game_profile_ignored, 8 * kGiB).ok() &&
          game_profile_ignored.config()["runtime"]["resolved_gpu_memory_profile"].as<std::string>() == "standard" &&
          game_profile_ignored.config()["pipeline"]["source0"]["num-extra-surfaces"].as<int>() == 4,
      "A game profile must not override the machine-local user memory policy");

  hm::Configurator user_profile_forced("", "", hm::Configurator::kUseConfigFileGpu);
  YAML::Node user_profile_fixture = memory_profile_fixture();
  user_profile_fixture["runtime"]["gpu_memory_profile"] = "standard";
  hm::ConfiguratorTestAccess::set_config(&user_profile_forced, user_profile_fixture);
  hm::ConfiguratorTestAccess::set_memory_profile_layers(
      &user_profile_forced,
      YAML::Node(YAML::NodeType::Map),
      YAML::Load("runtime: {gpu-memory-profile: low}"),
      YAML::Load("runtime: {gpu_memory_profile: standard}"));
  ok &= expect(
      hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&user_profile_forced, 16 * kGiB).ok() &&
          user_profile_forced.config()["runtime"]["resolved_gpu_memory_profile"].as<std::string>() == "low" &&
          user_profile_forced.config()["pipeline"]["source0"]["num-extra-surfaces"].as<int>() == 0,
      "The machine-local user profile must apply independently of a game profile");

  hm::Configurator explicit_memory_settings("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&explicit_memory_settings, memory_profile_fixture());
  ok &= expect(
      explicit_memory_settings.apply_config_item("pipeline.source0.num_extra_surfaces", "3").ok() &&
          explicit_memory_settings.apply_config_item("pipeline.source1.low_latency_mode", "0").ok() &&
          explicit_memory_settings.apply_config_item("pipeline.hmstitcher.num_output_buffers", "5").ok() &&
          explicit_memory_settings.apply_config_item("pipeline.hmstitcher.pre_converter_output_buffers", "3").ok() &&
          explicit_memory_settings.apply_config_item("pipeline.hmstitcher.properties.output_pool_extra_buffers", "2")
              .ok() &&
          explicit_memory_settings
              .apply_config_item("pipeline.hmstitcher.private-properties.compact-workspace", "false")
              .ok() &&
          explicit_memory_settings.apply_config_item("pipeline.hmplaycropper.num_output_buffers", "4").ok() &&
          explicit_memory_settings.apply_config_item("pipeline.hmplaycropper.properties.output_pool_extra_buffers", "3")
              .ok() &&
          explicit_memory_settings.apply_config_item("pipeline.primary-gie.batch-size", "2").ok() &&
          explicit_memory_settings.apply_config_item("pipeline.primary-gie.workspace-size", "128").ok() &&
          explicit_memory_settings
              .apply_config_item("pipeline.primary-gie.config-file", "config_infer_yolov8_hockey_bf16.yaml")
              .ok() &&
          hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&explicit_memory_settings, 8 * kGiB).ok() &&
          explicit_memory_settings.config()["pipeline"]["source0"]["num_extra_surfaces"].as<int>() == 3 &&
          explicit_memory_settings.config()["pipeline"]["source1"]["low_latency_mode"].as<int>() == 0 &&
          explicit_memory_settings.config()["pipeline"]["hmstitcher"]["num_output_buffers"].as<int>() == 5 &&
          explicit_memory_settings.config()["pipeline"]["hmstitcher"]["pre_converter_output_buffers"].as<int>() == 3 &&
          explicit_memory_settings.config()["pipeline"]["hmstitcher"]["properties"]["output_pool_extra_buffers"]
                  .as<int>() == 2 &&
          !explicit_memory_settings.config()["pipeline"]["hmstitcher"]["private-properties"]["compact-workspace"]
               .as<bool>() &&
          explicit_memory_settings.config()["pipeline"]["hmplaycropper"]["num_output_buffers"].as<int>() == 4 &&
          explicit_memory_settings.config()["pipeline"]["hmplaycropper"]["properties"]["output_pool_extra_buffers"]
                  .as<int>() == 3 &&
          explicit_memory_settings.config()["pipeline"]["primary-gie"]["batch-size"].as<int>() == 2 &&
          explicit_memory_settings.config()["pipeline"]["primary-gie"]["workspace-size"].as<int>() == 128 &&
          explicit_memory_settings.config()["pipeline"]["primary-gie"]["config-file"].as<std::string>() ==
              "config_infer_yolov8_hockey_bf16.yaml",
      "Explicit memory and batch settings must override the automatic low-memory profile");

  hm::Configurator custom_detector_memory("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&custom_detector_memory, memory_profile_fixture());
  ok &= expect(
      custom_detector_memory.apply_config_item("pipeline.primary-gie.config-file", "custom-static-batch.yaml").ok() &&
          hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&custom_detector_memory, 8 * kGiB).ok() &&
          custom_detector_memory.config()["pipeline"]["primary-gie"]["batch-size"].as<int>() == 2 &&
          !custom_detector_memory.config()["pipeline"]["primary-gie"]["workspace-size"],
      "An explicit custom detector must retain its existing batch and builder contract");

  // The UI writes both config-file and model-engine-file for every model it
  // offers, so a catalogued non-default detector must not read as the user's own.
  hm::Configurator catalog_detector_memory("", "", hm::Configurator::kUseConfigFileGpu);
  YAML::Node catalog_fixture = memory_profile_fixture();
  catalog_fixture["hstream_ui"]["detector_models"] = YAML::Load(
      "- {id: default, config_prefix: config_infer_yolov8_hockey}\n"
      "- {id: distilled-s, config_prefix: config_infer_yolov8s_hockey}\n");
  hm::ConfiguratorTestAccess::set_config(&catalog_detector_memory, catalog_fixture);
  ok &= expect(
      catalog_detector_memory
              .apply_config_item("pipeline.primary-gie.config-file", "config_infer_yolov8s_hockey_fp16.yaml")
              .ok() &&
          catalog_detector_memory.apply_config_item("pipeline.primary-gie.model-engine-file", "distilled_fp16.engine")
              .ok() &&
          hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&catalog_detector_memory, 8 * kGiB).ok() &&
          catalog_detector_memory.config()["pipeline"]["primary-gie"]["batch-size"].as<int>() == 1 &&
          catalog_detector_memory.config()["pipeline"]["primary-gie"]["workspace-size"].as<int>() == 64,
      "A catalogued non-default detector must receive the low-memory batch and workspace sizing");

  // The FP32 config of whichever catalogued model is in force upgrades to FP16.
  hm::Configurator catalog_fp16_upgrade("", "", hm::Configurator::kUseConfigFileGpu);
  YAML::Node upgrade_fixture = memory_profile_fixture();
  upgrade_fixture["hstream_ui"]["detector_models"] = YAML::Load(
      "- {id: default, config_prefix: config_infer_yolov8_hockey}\n"
      "- {id: distilled-s, config_prefix: config_infer_yolov8s_hockey}\n");
  upgrade_fixture["pipeline"]["primary-gie"]["config-file"] = "config_infer_yolov8s_hockey.yaml";
  hm::ConfiguratorTestAccess::set_config(&catalog_fp16_upgrade, upgrade_fixture);
  ok &= expect(
      hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&catalog_fp16_upgrade, 8 * kGiB).ok() &&
          catalog_fp16_upgrade.config()["pipeline"]["primary-gie"]["config-file"].as<std::string>() ==
              "config_infer_yolov8s_hockey_fp16.yaml",
      "The low-memory FP16 upgrade must follow the catalogued model rather than the default");

  // The profile's other answer: a detector file that is no catalogued model's as shipped, set where
  // the catalogued one is set. Model preparation has no file for it, so the profile keeps the file
  // in force and still applies its other settings.
  for (const char* own : {"detectors/own_detector.yaml", "config_infer_yolov8_hockey_bf16.yaml"}) {
    hm::Configurator own_detector_memory("", "", hm::Configurator::kUseConfigFileGpu);
    YAML::Node own_detector_fixture = memory_profile_fixture();
    own_detector_fixture["pipeline"]["primary-gie"]["config-file"] = own;
    hm::ConfiguratorTestAccess::set_config(&own_detector_memory, own_detector_fixture);
    const bool applied = hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&own_detector_memory, 8 * kGiB).ok();
    const YAML::Node kept = own_detector_memory.config()["pipeline"]["primary-gie"]["config-file"];
    const std::string message =
        std::string("The low-memory profile must keep a detector file it is answered no FP16 file for: ") + own;
    ok &= expect(
        applied && kept.IsScalar() && kept.as<std::string>() == own &&
            own_detector_memory.config()["pipeline"]["hmstitcher"]["num-output-buffers"].as<int>() == 1,
        message.c_str());
  }

  // The question is asked of the structural file's detector alone. A file that a layer above it names is the
  // operator's, a bundled FP32 file like any other: the profile keeps it, and sizes the detector as it does
  // for every bundled one.
  hm::Configurator chosen_detector_memory("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&chosen_detector_memory, memory_profile_fixture());
  ok &= expect(
      chosen_detector_memory.apply_config_item("pipeline.primary-gie.config-file", "config_infer_yolov8_hockey.yaml")
              .ok() &&
          hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&chosen_detector_memory, 8 * kGiB).ok() &&
          chosen_detector_memory.config()["pipeline"]["primary-gie"]["config-file"].as<std::string>() ==
              "config_infer_yolov8_hockey.yaml" &&
          chosen_detector_memory.config()["pipeline"]["primary-gie"]["batch-size"].as<int>() == 1,
      "The low-memory profile must keep a bundled detector file that a layer above the structural file names");

  // The question is asked with the detector's path as the pipeline has it, directory and all. The answer is a
  // file beside the one asked about: a bundled detector's file in a directory gets the profile's file there.
  hm::Configurator placed_detector_memory("", "", hm::Configurator::kUseConfigFileGpu);
  YAML::Node placed_detector_fixture = memory_profile_fixture();
  placed_detector_fixture["pipeline"]["primary-gie"]["config-file"] = "detectors/config_infer_yolov8_hockey.yaml";
  hm::ConfiguratorTestAccess::set_config(&placed_detector_memory, placed_detector_fixture);
  ok &= expect(
      hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&placed_detector_memory, 8 * kGiB).ok() &&
          placed_detector_memory.config()["pipeline"]["primary-gie"]["config-file"].as<std::string>() ==
              "detectors/config_infer_yolov8_hockey_fp16.yaml",
      "The low-memory profile's detector file must stand in the directory of the bundled file it replaces");

  hm::Configurator custom_engine_memory("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&custom_engine_memory, memory_profile_fixture());
  ok &= expect(
      custom_engine_memory.apply_config_item("pipeline.primary-gie.model-engine-file", "custom-batch-two.engine")
              .ok() &&
          hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&custom_engine_memory, 8 * kGiB).ok() &&
          custom_engine_memory.config()["pipeline"]["primary-gie"]["batch-size"].as<int>() == 2 &&
          !custom_engine_memory.config()["pipeline"]["primary-gie"]["workspace-size"],
      "An explicit custom detector engine must retain its existing batch and builder contract");

  hm::Configurator forced_standard_memory("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&forced_standard_memory, memory_profile_fixture());
  ok &= expect(
      forced_standard_memory.apply_config_item("runtime.gpu_memory_profile", "standard").ok() &&
          hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&forced_standard_memory, 8 * kGiB).ok() &&
          forced_standard_memory.config()["pipeline"]["hmstitcher"]["num-output-buffers"].as<int>() == 2,
      "An explicit standard profile must retain normal settings on an 8 GiB GPU");

  hm::Configurator forced_low_memory("", "", hm::Configurator::kUseConfigFileGpu);
  hm::ConfiguratorTestAccess::set_config(&forced_low_memory, memory_profile_fixture());
  ok &= expect(
      forced_low_memory.apply_config_item("runtime.gpu_memory_profile", "low").ok() &&
          hm::ConfiguratorTestAccess::apply_gpu_memory_profile(&forced_low_memory, 16 * kGiB).ok() &&
          forced_low_memory.config()["pipeline"]["hmstitcher"]["num-output-buffers"].as<int>() == 1 &&
          forced_low_memory.config()["pipeline"]["primary-gie"]["batch-size"].as<int>() == 1,
      "An explicit low profile must apply low-memory settings on a GPU larger than 8 GiB");

  if (std::getenv("HSTREAM_CONFIGURATOR_MEMORY_PROFILE_ONLY"))
    return ok ? 0 : 1;

  const auto automatic_10_bit = hm::configurator_internal::decide_automatic_high_bit_depth({10U, 12U, 10U});
  const auto automatic_8_bit = hm::configurator_internal::decide_automatic_high_bit_depth({10U, 8U});
  const auto automatic_unknown = hm::configurator_internal::decide_automatic_high_bit_depth({10U, std::nullopt});
  const auto automatic_empty = hm::configurator_internal::decide_automatic_high_bit_depth({});
  ok &= expect(
      automatic_10_bit.enabled && automatic_10_bit.minimum_source_bit_depth == 10 &&
          automatic_10_bit.unknown_source_count == 0 && !automatic_8_bit.enabled &&
          automatic_8_bit.minimum_source_bit_depth == 8 && !automatic_unknown.enabled &&
          automatic_unknown.unknown_source_count == 1 && !automatic_empty.enabled,
      "Automatic high-bit selection must require every discovered source to be known and at least 10-bit");
  ok &= expect(
      hm::configurator_internal::bitrate_density_greater(
          /*candidate=*/20'000'000,
          1920ULL * 1080,
          /*selected=*/40'000'000,
          3840ULL * 2160) &&
          !hm::configurator_internal::bitrate_density_greater(
              /*candidate=*/40'000'000,
              3840ULL * 2160,
              /*selected=*/20'000'000,
              1920ULL * 1080),
      "Stitched bitrate selection must prefer higher bitrate per pixel even when its absolute bitrate is lower");
  const auto stitched_preview_size = hm::configurator_internal::scaled_render_sink_dimensions(
      YAML::Load(
          "hmplaycropper:\n"
          "  enable: 0\n"
          "  output-width: 7680\n"
          "  output-height: 4320\n"
          "streammux:\n"
          "  width: 5312\n"
          "  height: 2988\n"
          "hmstitcher:\n"
          "  enable: 1\n"
          "  output-width: 15287\n"
          "  output-height: 6958\n"),
      0.3012048193);
  ok &= expect(
      stitched_preview_size.has_value() && stitched_preview_size->width == 1600 && stitched_preview_size->height == 728,
      "Scaled stitched preview must fit the streammux preview box while preserving hmstitcher aspect");
  const auto cropper_preview_size = hm::configurator_internal::scaled_render_sink_dimensions(
      YAML::Load(
          "hmplaycropper:\n"
          "  enable: 1\n"
          "  output-width: 1920\n"
          "  output-height: 1080\n"
          "streammux:\n"
          "  width: 5312\n"
          "  height: 2988\n"
          "hmstitcher:\n"
          "  enable: 1\n"
          "  output-width: 15287\n"
          "  output-height: 6958\n"),
      0.3012048193);
  ok &= expect(
      cropper_preview_size.has_value() && cropper_preview_size->width == 578 && cropper_preview_size->height == 324,
      "Scaled program preview must keep using active hmplaycropper dimensions");
  const auto rotation_value = [](const YAML::Node& config) {
    return hm::configurator_internal::effective_stitch_output_rotation(config);
  };
  const auto missing_rotation = rotation_value(YAML::Load("{}"));
  const auto global_null_rotation = rotation_value(YAML::Load("stitching:\n  post_stitch_rotate_degrees: null\n"));
  const auto global_rotation = rotation_value(YAML::Load("stitching:\n  post_stitch_rotate_degrees: 2.5\n"));
  const auto pipeline_null_fallback = rotation_value(
      YAML::Load(
          "stitching:\n  post_stitch_rotate_degrees: 2.5\n"
          "pipeline:\n  hmstitcher:\n    post-stitch-rotate-degrees: null\n"));
  const auto pipeline_override = rotation_value(
      YAML::Load(
          "stitching:\n  post_stitch_rotate_degrees: invalid-lower-priority-value\n"
          "pipeline:\n  hmstitcher:\n    post-stitch-rotate-degrees: 5\n"));
  const auto underscored_pipeline_override = rotation_value(
      YAML::Load(
          "stitching:\n  post_stitch_rotate_degrees: invalid-lower-priority-value\n"
          "pipeline:\n  hmstitcher:\n    post_stitch_rotate_degrees: 7.5\n"));
  const auto underscored_pipeline_null_fallback = rotation_value(
      YAML::Load(
          "stitching:\n  post_stitch_rotate_degrees: 2.5\n"
          "pipeline:\n  hmstitcher:\n    post_stitch_rotate_degrees: null\n"));
  const auto all_null_rotation = rotation_value(
      YAML::Load(
          "stitching:\n  post_stitch_rotate_degrees: null\n"
          "pipeline:\n  hmstitcher:\n    post-stitch-rotate-degrees: null\n"
          "    post_stitch_rotate_degrees: null\n"));
  const auto malformed_pipeline = rotation_value(
      YAML::Load(
          "stitching:\n  post_stitch_rotate_degrees: 2.5\n"
          "pipeline:\n  hmstitcher:\n    post-stitch-rotate-degrees: invalid\n"));
  const auto non_finite_pipeline =
      rotation_value(YAML::Load("pipeline:\n  hmstitcher:\n    post-stitch-rotate-degrees: .nan\n"));
  const auto malformed_underscored_pipeline =
      rotation_value(YAML::Load("pipeline:\n  hmstitcher:\n    post_stitch_rotate_degrees: invalid\n"));
  const auto non_finite_underscored_pipeline =
      rotation_value(YAML::Load("pipeline:\n  hmstitcher:\n    post_stitch_rotate_degrees: .inf\n"));
  const auto malformed_global = rotation_value(YAML::Load("stitching:\n  post_stitch_rotate_degrees: invalid\n"));
  const auto non_finite_global = rotation_value(YAML::Load("stitching:\n  post_stitch_rotate_degrees: -.inf\n"));
  ok &= expect(
      missing_rotation.ok() && *missing_rotation == 0.0 && global_null_rotation.ok() && *global_null_rotation == 0.0 &&
          global_rotation.ok() && *global_rotation == 2.5 && pipeline_null_fallback.ok() &&
          *pipeline_null_fallback == 2.5 && pipeline_override.ok() && *pipeline_override == 5.0 &&
          underscored_pipeline_override.ok() && *underscored_pipeline_override == 7.5 &&
          underscored_pipeline_null_fallback.ok() && *underscored_pipeline_null_fallback == 2.5 &&
          all_null_rotation.ok() && *all_null_rotation == 0.0 && absl::IsInvalidArgument(malformed_pipeline.status()) &&
          absl::IsInvalidArgument(non_finite_pipeline.status()) &&
          absl::IsInvalidArgument(malformed_underscored_pipeline.status()) &&
          absl::IsInvalidArgument(non_finite_underscored_pipeline.status()) &&
          absl::IsInvalidArgument(malformed_global.status()) && absl::IsInvalidArgument(non_finite_global.status()),
      "Stitch output rotation must use the highest-priority non-null value and reject an invalid active value");
  ok &= expect(
      !hm::OnePassCalibrationRequired(
          /*one_pass_mode=*/false, /*stitching_configured=*/false, /*field_mask_configured=*/false) &&
          !hm::OnePassCalibrationRequired(
              /*one_pass_mode=*/true, /*stitching_configured=*/true, /*field_mask_configured=*/true) &&
          hm::OnePassCalibrationRequired(
              /*one_pass_mode=*/true, /*stitching_configured=*/false, /*field_mask_configured=*/false) &&
          hm::OnePassCalibrationRequired(
              /*one_pass_mode=*/true, /*stitching_configured=*/true, /*field_mask_configured=*/false),
      "One-pass calibration must include missing mappings and mask-only resume state");
  const fs::path root = fs::temp_directory_path() / ("configurator-persistence-test-" + std::to_string(::getpid()));
  fs::remove_all(root);
  const std::string original_home = ::getenv("HOME") ? ::getenv("HOME") : "";
  const std::string original_game_root = ::getenv("HM_GAME_DIR") ? ::getenv("HM_GAME_DIR") : "";
  const std::string original_output_root = ::getenv("HM_OUTPUT_WORK_DIR") ? ::getenv("HM_OUTPUT_WORK_DIR") : "";
  const std::string original_xdg_runtime_dir = ::getenv("XDG_RUNTIME_DIR") ? ::getenv("XDG_RUNTIME_DIR") : "";
  const fs::path test_home = root / "home";
  fs::create_directories(test_home);
  ::setenv("HOME", test_home.c_str(), 1);
  ::unsetenv("HM_OUTPUT_WORK_DIR");

  const auto bundled_baseline = hm::baseline_config::load();
  auto first_user_config = hm::user_config::load_or_create();
  const fs::path user_config_path = test_home / ".hstream" / "hstream.yaml";
  struct stat user_config_stat{};
  ok &= expect(
      first_user_config.ok() && fs::is_regular_file(user_config_path) &&
          (*first_user_config)[hm::user_config::kPathsKey][hm::user_config::kOutputRootKey].as<std::string>() ==
              (test_home / "hstream_output").string() &&
          !(*first_user_config)[hm::user_config::kPathsKey][hm::user_config::kGameRootKey] &&
          ::stat(user_config_path.c_str(), &user_config_stat) == 0 && (user_config_stat.st_mode & 0777) == 0600,
      "First config read must create a private user overlay containing only the HOME hstream_output default");

  const fs::path games = root / "games";
  const fs::path game_dir = games / "first-save";
  fs::create_directories(game_dir);
  fs::create_directories(game_dir / "_hockeymon");
  ::setenv("HM_GAME_DIR", games.c_str(), 1);

  const fs::path baseline_root = root / "baseline";
  fs::create_directories(baseline_root);
  YAML::Node test_baseline =
      bundled_baseline.ok() ? YAML::Clone(bundled_baseline->values) : YAML::Node(YAML::NodeType::Map);
  test_baseline["pipeline"]["layered-value"] = "baseline";
  test_baseline["pipeline"]["baseline-only"] = "yes";
  test_baseline["stitching"]["stitch_frame_time"] = "00:00:07";
  std::ofstream(baseline_root / "baseline.yaml") << YAML::Dump(test_baseline) << '\n';
  YAML::Node user_overlay = first_user_config.ok() ? YAML::Clone(*first_user_config) : YAML::Node(YAML::NodeType::Map);
  user_overlay["pipeline"]["layered-value"] = "user";
  user_overlay["pipeline"]["user-only"] = "yes";
  user_overlay["stitching"]["stitch_frame_time"] = "00:00:08";
  user_overlay[hm::user_config::kPathsKey][hm::user_config::kGameRootKey] = games.string();
  user_overlay[hm::user_config::kPathsKey][hm::user_config::kOutputRootKey] = (root / "configured-output").string();
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

  // Resolution follows baseline -> user -> game -> CLI and generated worker values
  // must not turn a temporary override into persistent game intent.
  YAML::Node filtering_user = YAML::Clone(user_overlay);
  hm::stitching::write_control_point_filtering(filtering_user, {false, true});
  std::ofstream(user_config_path) << YAML::Dump(filtering_user) << '\n';
  for (bool game_override : {false, true}) {
    const std::string game = game_override ? "filtering-game" : "filtering-user";
    fs::create_directories(games / game);
    fs::create_directories(games / game / "_hockeymon");
    if (game_override)
      std::ofstream(games / game / "_hockeymon/config.yaml")
          << "stitching: {control_point_filtering: {epipolar_ransac: true}}\n";
    hm::Configurator configured(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const auto loaded = configured.configure();
    const hm::stitching::ControlPointFiltering expected{game_override, true};
    ok &= expect(
        loaded.ok() && hm::stitching::read_control_point_filtering(configured.config()).value() == expected,
        "Filtering must merge baseline, user and partial game overrides");
    if (!loaded.ok())
      continue;
    ok &= expect(
        configured.apply_config_item("stitching.control_point_filtering.homography_consistency", "false").ok() &&
            configured.persist_effective_stitching_backend_choices().ok() &&
            configured.persist_effective_stitching_backend_choices().ok(),
        "CLI filter override must survive repeated worker materialization");
    const auto persisted = YAML::LoadFile((games / game / "_hockeymon/config.yaml").string());
    ok &= expect(
        hm::stitching::read_control_point_filtering(persisted).value() ==
            hm::stitching::ControlPointFiltering{game_override, false},
        "The worker must receive both effective filter values");
    hm::Configurator reloaded(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const auto reload_status = reloaded.configure();
    const auto reloaded_filtering = hm::stitching::read_control_point_filtering(reloaded.config());
    if (!reload_status.ok() || !reloaded_filtering.ok() || *reloaded_filtering != expected)
      std::cerr << "Filter reload " << game << ": status=" << reload_status
                << "; saved=" << YAML::Dump(persisted["stitching"]["control_point_filtering"])
                << "; marker=" << YAML::Dump(persisted["hstream_ui"]["generated_control_point_filtering"])
                << "; loaded=" << YAML::Dump(reloaded.config()["stitching"]["control_point_filtering"]) << '\n';
    ok &= expect(
        reload_status.ok() && reloaded_filtering.ok() && *reloaded_filtering == expected,
        "Reload must restore partial private intent instead of keeping a temporary CLI filter override");
  }
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

  YAML::Node resolution_user = YAML::Clone(user_overlay);
  resolution_user["stitching"]["control_point_resolution"] = "2k";
  std::ofstream(user_config_path) << YAML::Dump(resolution_user) << '\n';
  for (const bool game_override : {false, true}) {
    const std::string game = game_override ? "resolution-game" : "resolution-user";
    fs::create_directories(games / game);
    fs::create_directories(games / game / "_hockeymon");
    if (game_override)
      std::ofstream(games / game / "_hockeymon/config.yaml") << "stitching: {control_point_resolution: native}\n";
    hm::Configurator resolution_config(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool loaded = resolution_config.configure().ok();
    ok &= expect(
        loaded &&
            resolution_config.config()["stitching"]["control_point_resolution"].as<std::string>() ==
                (game_override ? "native" : "2k"),
        "Game resolution must override the user setting, which overrides the native baseline");
    if (!loaded)
      continue;
    ok &= expect(
        resolution_config.apply_config_item("stitching.control_point_resolution", "1k").ok() &&
            resolution_config.persist_effective_stitching_backend_choices().ok() &&
            resolution_config.persist_effective_stitching_backend_choices().ok(),
        "Explicit resolution overrides must survive repeated worker publication");
    const auto persisted = YAML::LoadFile((games / game / "_hockeymon/config.yaml").string());
    ok &= expect(
        hm::stitching::read_control_point_resolution(persisted).value() == hm::stitching::ControlPointResolution::k1K,
        "The worker must receive the effective CLI resolution");
    hm::Configurator reloaded(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        reloaded.configure().ok() &&
            reloaded.config()["stitching"]["control_point_resolution"].as<std::string>() ==
                (game_override ? "native" : "2k"),
        "Reload must restore original game intent or inherit the user resolution again");
  }
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

  // Execution provider follows baseline -> user -> game -> CLI and generated worker values
  // must not turn a temporary override into persistent game intent.
  YAML::Node provider_user = YAML::Clone(user_overlay);
  provider_user["stitching"]["control_point_execution_provider"] = "cpu";
  std::ofstream(user_config_path) << YAML::Dump(provider_user) << '\n';
  for (const bool game_override : {false, true}) {
    const std::string game = game_override ? "provider-game" : "provider-user";
    fs::create_directories(games / game);
    fs::create_directories(games / game / "_hockeymon");
    if (game_override)
      std::ofstream(games / game / "_hockeymon/config.yaml") << "stitching: {control_point_execution_provider: cuda}\n";
    hm::Configurator provider_config(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool loaded = provider_config.configure().ok();
    ok &= expect(
        loaded &&
            provider_config.config()["stitching"]["control_point_execution_provider"].as<std::string>() ==
                (game_override ? "cuda" : "cpu"),
        "Game provider must override the user setting, which overrides the cuda baseline");
    if (!loaded)
      continue;
    ok &= expect(
        provider_config.apply_config_item("stitching.control_point_execution_provider", game_override ? "cpu" : "cuda")
                .ok() &&
            provider_config.persist_effective_stitching_backend_choices().ok() &&
            provider_config.persist_effective_stitching_backend_choices().ok(),
        "Explicit provider overrides must survive repeated worker publication");
    const auto persisted = YAML::LoadFile((games / game / "_hockeymon/config.yaml").string());
    ok &= expect(
        hm::stitching::read_control_point_execution_provider(persisted).value() ==
            (game_override ? hm::onnx::ExecutionProvider::kCpu : hm::onnx::ExecutionProvider::kCuda),
        "The worker must receive the effective CLI provider");
    hm::Configurator reloaded(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        reloaded.configure().ok() &&
            reloaded.config()["stitching"]["control_point_execution_provider"].as<std::string>() ==
                (game_override ? "cuda" : "cpu"),
        "Reload must restore original game intent or inherit the user provider again");
  }
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

  // A play-tracker file that a desktop save generated and the game still records, and that is not there: the
  // launch reads the game as naming the file's recorded base, and the game it saves back keeps the name.
  {
    const std::string file_key = "pipeline.ds-playtracker.config-file";
    const std::string generated = "_hockeymon/hstream-ui/play_tracker_config_gone.yaml";
    const fs::path elsewhere = root / "checkout" / "configs" / "play_tracker_config.yaml";
    fs::create_directories(elsewhere.parent_path());
    std::ofstream(elsewhere) << "play-tracker: {live-boxes: []}\n";
    const fs::path absent = root / "old-checkout" / "configs" / "play_tracker_config.yaml";
    YAML::Node tracker_user = YAML::Clone(user_overlay);
    tracker_user["pipeline"]["ds-playtracker"]["config-file"] = "user_tracker.yaml";
    std::ofstream(user_config_path) << YAML::Dump(tracker_user) << '\n';
    struct TrackerCase {
      std::string game, base, record, expected;
      int rank;
      bool file_there = false, in_application = false;
      // What the launch says on its error output, after "A save generated it from this game's settings"; empty
      // where it says nothing.
      std::string said = {};
    };
    const std::string intro =
        "Play-tracker file " + generated + " cannot be read. A save generated it from this game's settings";
    const std::string inherited = ", so the inherited play-tracker configuration is used instead.";
    const std::vector<TrackerCase> cases{
        // No base, a null one and an empty one: what the layers below name, at their rank.
        {"tracker-no-base", "", generated, "user_tracker.yaml", 1, false, false, inherited},
        {"tracker-null-base", "~", generated, "user_tracker.yaml", 1, false, false, inherited},
        {"tracker-empty-base", "''", generated, "user_tracker.yaml", 1, false, false, inherited},
        {"tracker-no-record", "~", "", "user_tracker.yaml", 1, false, false, inherited},
        // A relative base is the game's own reference again; nobody asks here whether it is there.
        {"tracker-relative-base",
         "custom_tracker.yaml",
         generated,
         "custom_tracker.yaml",
         2,
         false,
         false,
         ", so its recorded base custom_tracker.yaml is used instead."},
        // A full path is used where its file is, and gives way where it is not.
        {"tracker-path-there",
         elsewhere.string(),
         generated,
         elsewhere.string(),
         2,
         false,
         false,
         ", so its recorded base " + elsewhere.string() + " is used instead."},
        {"tracker-path-gone",
         absent.string(),
         generated,
         "user_tracker.yaml",
         1,
         false,
         false,
         ", and its recorded base " + absent.string() + " is not available either" + inherited},
        // Not generated, or readable: as written.
        {"tracker-replaced", "~", "_hockeymon/hstream-ui/play_tracker_config_other.yaml", generated, 2},
        {"tracker-there", "~", generated, generated, 2, true},
        {"tracker-in-application", "~", generated, generated, 2, false, true},
    };
    for (const auto& item : cases) {
      const fs::path directory = games / item.game;
      fs::create_directories(directory / "_hockeymon");
      YAML::Node saved;
      saved["pipeline"]["ds-playtracker"]["config-file"] = generated;
      saved["hstream_ui"]["generated_runtime_keys"].push_back(file_key);
      if (!item.record.empty())
        saved["hstream_ui"]["generated_runtime_values"][file_key] = item.record;
      if (!item.base.empty())
        saved["hstream_ui"]["playtracker_config_base"] = YAML::Load(item.base);
      const std::string written = YAML::Dump(saved);
      std::ofstream(directory / "_hockeymon/config.yaml") << written << '\n';
      if (item.file_there) {
        fs::create_directories((directory / generated).parent_path());
        std::ofstream(directory / generated) << "play-tracker: {live-boxes: []}\n";
      }
      const fs::path application = root / "application" / item.game;
      if (item.in_application) {
        fs::create_directories((application / generated).parent_path());
        std::ofstream(application / generated) << "play-tracker: {live-boxes: []}\n";
      }
      hm::Configurator configured(item.game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      // A launch names the application's directory, where a game's reference is also looked for.
      configured.set_application_config_directory(application);
      // The launch says what it reads in the file's place on its error output, once for this load, and says
      // nothing of a file it can read or of a name no save generated.
      std::ostringstream output;
      auto* const terminal = std::cerr.rdbuf(output.rdbuf());
      const bool loaded = configured.configure().ok();
      std::cerr.rdbuf(terminal);
      const std::string heard = output.str();
      const std::string sentence = item.said.empty() ? std::string() : intro + item.said + "\n";
      const auto first = heard.find("Play-tracker file ");
      const bool said_once = sentence.empty()
          ? first == std::string::npos
          : first != std::string::npos && heard.compare(first, sentence.size(), sentence) == 0 &&
              heard.find("Play-tracker file ", first + 1) == std::string::npos;
      if (!said_once)
        std::cerr << item.game << ": the launch said: " << heard << '\n';
      ok &= expect(said_once, "A launch must say once what it reads in place of an unreadable generated file");
      const auto merged = loaded ? hm::get_node(configured.config(), file_key) : std::nullopt;
      if (!merged || !merged->IsScalar() || merged->as<std::string>() != item.expected ||
          hm::ConfiguratorTestAccess::explicit_rank(&configured, file_key) != item.rank)
        std::cerr << item.game << ": loaded=" << loaded
                  << " merged=" << (merged && merged->IsScalar() ? merged->as<std::string>() : std::string("(none)"))
                  << " rank=" << hm::ConfiguratorTestAccess::explicit_rank(&configured, file_key) << '\n';
      ok &= expect(
          merged && merged->IsScalar() && merged->as<std::string>() == item.expected &&
              hm::ConfiguratorTestAccess::explicit_rank(&configured, file_key) == item.rank,
          "A launch must read an unreadable generated play-tracker file as its recorded base, and no other");
      if (!loaded)
        continue;
      // What the launch saves back is the game as it was loaded, with the launch's own change alone.
      ok &= expect(
          configured.apply_config_item("stitching.control_point_resolution", "1k").ok() &&
              configured.persist_effective_stitching_backend_choices().ok(),
          "The launch's own save must still work for a game whose generated play-tracker file is gone");
      const auto persisted = YAML::LoadFile((directory / "_hockeymon/config.yaml").string());
      YAML::Node expected_saved = YAML::Load(written);
      const auto saved_file = hm::get_node(persisted, file_key);
      const auto saved_base = hm::get_node(persisted, "hstream_ui.playtracker_config_base");
      const auto written_base = hm::get_node(expected_saved, "hstream_ui.playtracker_config_base");
      ok &= expect(
          hm::stitching::read_control_point_resolution(persisted).value() ==
                  hm::stitching::ControlPointResolution::k1K &&
              saved_file && saved_file->as<std::string>() == generated &&
              YAML::Dump(persisted["hstream_ui"]["generated_runtime_keys"]) ==
                  YAML::Dump(expected_saved["hstream_ui"]["generated_runtime_keys"]) &&
              saved_base.has_value() == written_base.has_value() &&
              (!saved_base || YAML::Dump(*saved_base) == YAML::Dump(*written_base)),
          "A launch must not write the fallback into the game: the saved name, listing and base stay");
    }
    {
      // A file of the flat layout that the folder still holds is read where it is, at the game's rank: nothing
      // goes back to a base, and nothing is said.
      const std::string flat = "hstream-ui/play_tracker_config_flat.yaml";
      const fs::path directory = games / "tracker-flat-there";
      fs::create_directories(directory / "_hockeymon");
      fs::create_directories(directory / "hstream-ui");
      std::ofstream(directory / flat) << "play-tracker: {live-boxes: []}\n";
      YAML::Node saved;
      saved["pipeline"]["ds-playtracker"]["config-file"] = flat;
      saved["hstream_ui"]["generated_runtime_keys"].push_back(file_key);
      saved["hstream_ui"]["generated_runtime_values"][file_key] = flat;
      saved["hstream_ui"]["playtracker_config_base"] = YAML::Node(YAML::NodeType::Null);
      std::ofstream(directory / "_hockeymon/config.yaml") << YAML::Dump(saved) << '\n';
      hm::Configurator configured("tracker-flat-there", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      std::ostringstream output;
      auto* const terminal = std::cerr.rdbuf(output.rdbuf());
      const bool loaded = configured.configure().ok();
      std::cerr.rdbuf(terminal);
      const auto merged = loaded ? hm::get_node(configured.config(), file_key) : std::nullopt;
      ok &= expect(
          merged && merged->IsScalar() && merged->as<std::string>() == flat &&
              hm::ConfiguratorTestAccess::explicit_rank(&configured, file_key) == 2 &&
              output.str().find("Play-tracker file ") == std::string::npos,
          "A flat-layout play-tracker file that the folder still holds must be read as the game names it");
    }
    // Without the application's directory the same file there is not found, and the launch goes back to the base.
    hm::Configurator unnamed("tracker-in-application", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool unnamed_loaded = unnamed.configure().ok();
    const auto unnamed_file = unnamed_loaded ? hm::get_node(unnamed.config(), file_key) : std::nullopt;
    ok &= expect(
        unnamed_file && unnamed_file->as<std::string>() == "user_tracker.yaml",
        "The application's directory is one of the places a game's play-tracker file is looked for");
    std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';
  }

  const fs::path mapping_structure_path = root / "mapping-structure.yaml";
  YAML::Node mapping_structure(YAML::NodeType::Map);
  mapping_structure["application"] = YAML::Node(YAML::NodeType::Map);
  mapping_structure["hmstitcher"] = YAML::Node(YAML::NodeType::Map);
  mapping_structure["hmplaycropper"] = YAML::Node(YAML::NodeType::Map);
  mapping_structure["ds-playtracker"] = YAML::Node(YAML::NodeType::Map);
  mapping_structure["ds-fieldmask"] = YAML::Node(YAML::NodeType::Map);
  mapping_structure["sink0"]["type"] = 3; // NV_DS_SINK_ENCODE_FILE
  mapping_structure["sink6"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
  mapping_structure["sink6"]["output-file"] = "program_4k_output.mkv";
  mapping_structure["sink6"]["bitrate"] = 45000000;
  mapping_structure["sink7"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE);
  mapping_structure["sink7"]["output-file"] = "program_mobile_output.mkv";
  std::ofstream(mapping_structure_path) << YAML::Dump(mapping_structure) << '\n';

  fs::create_directories(games / "mapping-defaults");
  hm::Configurator mapping_defaults("mapping-defaults", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_defaults_loaded = mapping_defaults.configure().ok() &&
      mapping_defaults.underlay_config("pipeline", mapping_structure_path.string());
  const absl::Status mapping_defaults_status = mapping_defaults_loaded
      ? mapping_defaults.apply_supported_baseline_mappings()
      : absl::InternalError("mapping defaults fixture did not load");
  const absl::Status mapping_defaults_second_status = mapping_defaults.apply_supported_baseline_mappings();
  const auto mapping_defaults_rotation =
      hm::configurator_internal::effective_stitch_output_rotation(mapping_defaults.config());
  const YAML::Node mapped_defaults = mapping_defaults.config()["pipeline"];
  YAML::Node recording_snapshot = mapping_defaults.recording_configuration();
  ok &= expect(
      recording_snapshot["resolved"].IsMap() && recording_snapshot["input-layers"]["baseline"].IsMap() &&
          recording_snapshot["input-layers"]["user"].IsMap() && recording_snapshot["input-documents"].size() == 1 &&
          recording_snapshot["input-documents"][0]["path"].as<std::string>() == mapping_structure_path.string(),
      "Recording configuration must contain all loaded layers and structural app configuration");
  recording_snapshot["resolved"]["pipeline"]["hmstitcher"]["enable"] = 999;
  ok &= expect(
      mapping_defaults.config()["pipeline"]["hmstitcher"]["enable"].as<int>() == 1,
      "Recording configuration snapshots must not alias live configuration");
  ok &= expect(
      mapping_defaults_status.ok() && mapping_defaults_second_status.ok() && mapping_defaults_rotation.ok() &&
          *mapping_defaults_rotation == 0.0 && mapped_defaults["hmstitcher"]["enable"].as<int>() == 1 &&
          mapped_defaults["hmstitcher"]["use-cuda-pano-n"].as<int>() == 0 &&
          mapped_defaults["application"]["video-converter"].as<std::string>() == "nvvideoconvert" &&
          !mapped_defaults["hmstitcher"]["properties"]["max-output-width"].IsDefined() &&
          mapped_defaults["hmstitcher"]["stitch-compute-precision"].as<std::string>() == "fp32" &&
          mapped_defaults["hmstitcher"]["canvas-renderer"].as<std::string>() == "native" &&
          mapped_defaults["hmstitcher"]["blend-mode"].as<std::string>() == "laplacian" &&
          mapped_defaults["hmstitcher"]["blend-feather-fraction"].as<double>() == 0.05 &&
          mapped_defaults["hmplaycropper"]["no-crop"].as<int>() == 0 &&
          mapped_defaults["hmplaycropper"]["plot-play-tracking"].as<int>() == 0 &&
          mapped_defaults["hmplaycropper"]["plot-player-tracking"].as<int>() == 0 &&
          mapped_defaults["ds-playtracker"]["draw"].as<int>() == 0 &&
          mapped_defaults["ds-fieldmask"]["properties"]["raise-bbox-center-by-height-ratio"].as<double>() == -0.1 &&
          mapped_defaults["ds-fieldmask"]["properties"]["lower-bbox-bottom-by-height-ratio"].as<double>() == 0.1 &&
          !mapped_defaults["sink0"]["bitrate"].IsDefined() && !mapped_defaults["sink0"]["output-file"].IsDefined() &&
          !mapped_defaults["sink0"]["width"].IsDefined() && !mapped_defaults["sink0"]["height"].IsDefined() &&
          mapped_defaults["sink6"]["interpolation-method"].as<int>() == 3 &&
          // The mobile copy takes its whole shape from video_out.program_mobile.
          // These two lines are the only cover for that mapping, and the shipped
          // ceiling happens to equal the 4K route's compiled-in clamp, so they
          // cannot tell a working mapping from a hard-coded UHD pair. The AMD
          // resolver's equivalent is pinned against a narrower ceiling in
          // ProgramArchiveConfigTest.
          mapped_defaults["sink7"]["max-output-width"].as<int>() == 3840 &&
          mapped_defaults["sink7"]["max-output-height"].as<int>() == 2160 &&
          mapped_defaults["sink7"]["bitrate"].as<int>() == 24000000 &&
          mapped_defaults["sink7"]["codec"].as<int>() == NV_DS_ENCODER_H264 &&
          mapped_defaults["sink7"]["profile"].as<int>() == 4 &&
          mapped_defaults["sink7"]["interpolation-method"].as<int>() == 3 &&
          mapped_defaults["hmplaycropper"]["fixed-edge-rotation-angle"].as<double>() == 10.0 &&
          mapped_defaults["ds-playtracker"]["fixed-edge-rotation-angle"].as<double>() == 10.0 &&
          mapped_defaults["hmplaycropper"]["scoreboard-projected-width"].as<std::string>() == "%10" &&
          mapped_defaults["hmplaycropper"]["scoreboard-projected-height"].as<std::string>() == "%20" &&
          mapped_defaults["hmplaycropper"]["private-properties"]["scoreboard-flip-horizontal"].as<int>() == 0 &&
          mapped_defaults["hmplaycropper"]["private-properties"]["scoreboard-flip-vertical"].as<int>() == 0 &&
          mapped_defaults["hmplaycropper"]["scoreboard-scale"].as<double>() == 1.0 &&
          !mapped_defaults["hmplaycropper"]["scoreboard-perspective-polygon"].IsDefined(),
      "Every supported non-tracker native default must be filled from the bundled canonical baseline");

  // stitching.canvas_renderer follows baseline -> user -> game -> CLI on its way to the
  // stitcher's canvas-renderer property, with a native property outranking the canonical key of
  // its own layer only. Those two keys are its only spellings: the stitcher's underscore and
  // private-property ones, which the bin builder would serialize after the resolved value, are
  // dropped whatever they hold. It is a render-time choice: resolving it writes nothing to the
  // game and is part of nothing the worker's claim binds.
  {
    const fs::path hugin_baseline_root = root / "baseline-hugin-renderer";
    const fs::path missing_baseline_root = root / "baseline-no-renderer";
    for (const auto& [directory, renderer] :
         {std::pair{hugin_baseline_root, "hugin"}, std::pair{missing_baseline_root, ""}}) {
      fs::create_directories(directory);
      YAML::Node baseline = YAML::Clone(test_baseline);
      if (*renderer)
        baseline["stitching"]["canvas_renderer"] = renderer;
      else
        baseline["stitching"].remove("canvas_renderer");
      std::ofstream(directory / "baseline.yaml") << YAML::Dump(baseline) << '\n';
    }
    struct RendererCase {
      const char* name;
      const fs::path* baseline;
      const char* user; // YAML for the user layer's stitching/pipeline keys, or empty.
      const char* game; // The game's config.yaml, or empty for none.
      const char* cli; // A canonical or native --options value, or empty.
      const char* cli_key;
      const char* expected; // The mapped property, or empty when mapping must fail.
      const char* error;
    };
    const char* const canonical = "stitching.canvas_renderer";
    const char* const native = "pipeline.hmstitcher.canvas-renderer";
    const char* const private_property = "pipeline.hmstitcher.private-properties.canvas-renderer";
    const char* const underscored = "pipeline.hmstitcher.canvas_renderer";
    const char* const invalid = "stitching.canvas_renderer must be \"native\" or \"hugin\"";
    // A value the stitcher's own key holds is reported under that key: the canonical one may be good.
    const char* const invalid_native = "pipeline.hmstitcher.canvas-renderer must be \"native\" or \"hugin\"";
    int renderer_case_index = 0;
    for (const RendererCase& test : std::vector<RendererCase>{
             {"the shipped baseline", &baseline_root, "", "", "", canonical, "native", ""},
             {"another baseline", &hugin_baseline_root, "", "", "", canonical, "hugin", ""},
             {"user over baseline",
              &baseline_root,
              "stitching: {canvas_renderer: hugin}",
              "",
              "",
              canonical,
              "hugin",
              ""},
             {"game over user",
              &baseline_root,
              "stitching: {canvas_renderer: hugin}",
              "stitching: {canvas_renderer: native}",
              "",
              canonical,
              "native",
              ""},
             {"game over baseline",
              &baseline_root,
              "",
              "stitching: {canvas_renderer: Hugin}",
              "",
              canonical,
              "hugin",
              ""},
             {"CLI over game and user",
              &baseline_root,
              "stitching: {canvas_renderer: native}",
              "stitching: {canvas_renderer: native}",
              "hugin",
              canonical,
              "hugin",
              ""},
             {"CLI over a baseline of the other value",
              &hugin_baseline_root,
              "",
              "",
              "native",
              canonical,
              "native",
              ""},
             {"a null game value",
              &baseline_root,
              "stitching: {canvas_renderer: hugin}",
              "stitching: {canvas_renderer: null}",
              "",
              canonical,
              "",
              invalid},
             {"native property over the canonical key of its layer",
              &baseline_root,
              "",
              "stitching: {canvas_renderer: native}\npipeline: {hmstitcher: {canvas-renderer: hugin}}",
              "",
              canonical,
              "hugin",
              ""},
             {"canonical key of a higher layer over a native property",
              &baseline_root,
              "",
              "pipeline: {hmstitcher: {canvas-renderer: hugin}}",
              "native",
              canonical,
              "native",
              ""},
             {"native CLI property over the game's canonical key",
              &baseline_root,
              "",
              "stitching: {canvas_renderer: native}",
              "hugin",
              native,
              "hugin",
              ""},
             {"an unknown game value",
              &baseline_root,
              "",
              "stitching: {canvas_renderer: enblend}",
              "",
              canonical,
              "",
              invalid},
             {"an unknown user value",
              &baseline_root,
              "stitching: {canvas_renderer: nona}",
              "",
              "",
              canonical,
              "",
              invalid},
             {"private properties under the game's canonical key",
              &baseline_root,
              "",
              "stitching: {canvas_renderer: native}\n"
              "pipeline: {hmstitcher: {private-properties: {canvas-renderer: hugin, canvas_renderer: hugin}}}",
              "",
              canonical,
              "native",
              ""},
             {"a private property that names no renderer",
              &hugin_baseline_root,
              "",
              "pipeline: {hmstitcher: {private-properties: {canvas-renderer: enblend}}}",
              "",
              canonical,
              "hugin",
              ""},
             {"a private CLI property under the user's canonical key",
              &baseline_root,
              "stitching: {canvas_renderer: native}",
              "",
              "hugin",
              private_property,
              "native",
              ""},
             {"the underscore spelling in the game",
              &baseline_root,
              "",
              "pipeline: {hmstitcher: {canvas_renderer: hugin}}",
              "",
              canonical,
              "native",
              ""},
             {"the underscore spelling on the CLI", &baseline_root, "", "", "hugin", underscored, "native", ""},
             {"an unknown CLI value", &baseline_root, "", "", "both", canonical, "", invalid},
             {"an unknown native value",
              &baseline_root,
              "",
              "",
              "enblend",
              native,
              "",
              "pipeline.hmstitcher.canvas-renderer must be \"native\" or \"hugin\", not \"enblend\""},
             {"an unknown native value beside the canonical key of its layer",
              &baseline_root,
              "",
              "stitching: {canvas_renderer: native}\npipeline: {hmstitcher: {canvas-renderer: enblend}}",
              "",
              canonical,
              "",
              invalid_native},
             {"a null native value",
              &baseline_root,
              "",
              "pipeline: {hmstitcher: {canvas-renderer: null}}",
              "",
              canonical,
              "",
              invalid_native},
             {"a value that is no scalar",
              &baseline_root,
              "",
              "stitching: {canvas_renderer: [native]}",
              "",
              canonical,
              "",
              invalid},
             {"a baseline without the key",
              &missing_baseline_root,
              "",
              "",
              "",
              canonical,
              "",
              "Effective baseline is missing supported key stitching.canvas_renderer"},
         }) {
      const std::string game = "canvas-renderer-" + std::to_string(renderer_case_index++);
      fs::create_directories(games / game / "_hockeymon");
      const fs::path config_path = games / game / "_hockeymon/config.yaml";
      if (*test.game)
        std::ofstream(config_path) << test.game << '\n';
      YAML::Node renderer_user = YAML::Clone(user_overlay);
      if (*test.user)
        renderer_user["stitching"]["canvas_renderer"] = YAML::Load(test.user)["stitching"]["canvas_renderer"];
      std::ofstream(user_config_path) << YAML::Dump(renderer_user) << '\n';
      hm::Configurator configurator(game, test.baseline->string(), hm::Configurator::kUseConfigFileGpu);
      bool loaded =
          configurator.configure().ok() && configurator.underlay_config("pipeline", mapping_structure_path.string());
      if (loaded && *test.cli)
        loaded = configurator.apply_config_item(test.cli_key, test.cli).ok();
      const auto status = loaded ? configurator.apply_supported_baseline_mappings()
                                 : absl::InternalError("renderer fixture did not load");
      const std::string label = std::string("canvas renderer: ") + test.name;
      if (!*test.expected) {
        if (!absl::IsInvalidArgument(status) || status.message().find(test.error) == std::string_view::npos)
          std::cerr << label << ": " << status << '\n';
        ok &= expect(
            absl::IsInvalidArgument(status) && status.message().find(test.error) != std::string_view::npos,
            "A canvas renderer that is neither native nor hugin, or a baseline without one, must fail under the "
            "name of the key that holds it");
        continue;
      }
      // Startup maps twice; the second pass must resolve the same renderer.
      const auto second = status.ok() ? configurator.apply_supported_baseline_mappings() : status;
      const YAML::Node mapped = configurator.config()["pipeline"]["hmstitcher"]["canvas-renderer"];
      if (!second.ok() || !mapped.IsScalar() || mapped.as<std::string>() != test.expected)
        std::cerr << label << ": " << second << " mapped=" << YAML::Dump(mapped) << '\n';
      ok &= expect(
          second.ok() && mapped.IsScalar() && mapped.as<std::string>() == test.expected,
          "The canvas renderer must resolve baseline, user, game and CLI in that order");
      const YAML::Node mapped_stitcher = configurator.config()["pipeline"]["hmstitcher"];
      const YAML::Node mapped_private = mapped_stitcher["private-properties"];
      ok &= expect(
          !mapped_stitcher["canvas_renderer"].IsDefined() &&
              (!mapped_private.IsMap() ||
               (!mapped_private["canvas-renderer"].IsDefined() && !mapped_private["canvas_renderer"].IsDefined())),
          "No other spelling of the canvas renderer may reach the bin builder, where it would outrank the layers");
      // Neither resolving it nor publishing the worker's effective choices may write the
      // renderer into the game or claim it: the saved calibration stays what it was.
      const std::string saved_before = *test.game ? std::string(test.game) + "\n" : std::string();
      const auto persisted = configurator.persist_effective_stitching_backend_choices();
      std::ifstream saved_stream(config_path);
      const std::string saved_after{std::istreambuf_iterator<char>(saved_stream), std::istreambuf_iterator<char>()};
      const YAML::Node saved_config = saved_after.empty() ? YAML::Node() : YAML::Load(saved_after);
      const YAML::Node saved_stitching = saved_config["stitching"];
      const bool game_declares = *test.game && YAML::Load(test.game)["stitching"]["canvas_renderer"].IsDefined();
      ok &= expect(
          persisted.ok() && (game_declares || !saved_stitching || !saved_stitching["canvas_renderer"]) &&
              saved_after.find("generated_canvas_renderer") == std::string::npos &&
              (!game_declares ||
               YAML::Dump(saved_stitching["canvas_renderer"]) ==
                   YAML::Dump(YAML::Load(saved_before)["stitching"]["canvas_renderer"])),
          "Resolving the canvas renderer must not write it to the game or change what the game declares");
    }
    std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';
  }

  // Effective leveling overrides every crop-rotation entry point, including
  // stale native overrides, without rewriting the user's saved angles.
  struct CropRotationCase {
    const char* backend;
    const char* rotation;
    const char* crop_rotation;
    bool suppressed;
    bool native_overrides;
  };
  int crop_rotation_case_index = 0;
  for (const auto& test : std::vector<CropRotationCase>{
           {"nona", "[0, -30, 0]", "17", true, false},
           {"nona", "[0, 0, 2]", "[17, 19]", true, false},
           {"nona", "null", "null", true, false}, // Inherit Vallco.
           {"nona", "[0, -30, 2]", "[17, 19]", true, true},
           {"nona", "[0, -30, 0]", "null", true, true},
           {"nona", "[0, 0, 0]", "17", false, false},
           {"nona", "[12, 0, 0]", "17", false, false},
           {"opencv-magsac", "[0, -30, 2]", "17", false, false},
           {"opencv-affine-ransac", "null", "17", false, false},
       }) {
    const std::string game = "leveled-crop-" + std::to_string(crop_rotation_case_index++);
    fs::create_directories(games / game);
    fs::create_directories(games / game / "_hockeymon");
    YAML::Node settings(YAML::NodeType::Map);
    settings["stitching"]["mapping_backend"] = test.backend;
    settings["stitching"]["run_autooptimizer"] = std::string(test.backend) == "nona";
    settings["stitching"]["rink_config"] = "vallco";
    settings["stitching"]["projection_framing"]["horizontal_fov"] = 120;
    settings["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Load(test.rotation);
    settings["rink"]["camera"]["fixed_edge_rotation_angle"] = YAML::Load(test.crop_rotation);
    if (test.native_overrides) {
      for (const char* stage : {"hmplaycropper", "ds-playtracker"}) {
        for (const char* key :
             {"fixed-edge-rotation-angle",
              "fixed-edge-rotation-angle-left",
              "fixed-edge-rotation-angle-right",
              "fixed_edge_rotation_angle",
              "fixed_edge_rotation_angle_left",
              "fixed_edge_rotation_angle_right"}) {
          settings["pipeline"][stage][key] = 31.0;
          settings["pipeline"][stage]["properties"][key] = 32.0;
          settings["pipeline"][stage]["private-properties"][key] = 33.0;
        }
      }
    }
    const fs::path path = games / game / "_hockeymon/config.yaml";
    const std::string saved = YAML::Dump(settings);
    std::ofstream(path) << saved;
    hm::Configurator configurator(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool loaded =
        configurator.configure().ok() && configurator.underlay_config("pipeline", mapping_structure_path.string());
    const auto status = loaded ? configurator.apply_supported_baseline_mappings()
                               : absl::InternalError("crop rotation fixture did not load");
    ok &= expect(status.ok(), "Leveled crop rotation configuration must map successfully");
    if (!status.ok()) {
      std::cerr << status << '\n';
      continue;
    }
    ok &= expect(configurator.apply_supported_baseline_mappings().ok(), "Repeated rotation mapping must succeed");
    for (const char* stage : {"hmplaycropper", "ds-playtracker"}) {
      const YAML::Node mapped = configurator.config()["pipeline"][stage];
      ok &= expect(
          mapped["fixed-edge-rotation-angle"].as<double>() == (test.suppressed ? 0.0 : 17.0),
          "Only effective NONA pitch/roll must suppress Program and tracker crop rotation");
      if (test.suppressed) {
        ok &= expect(
            mapped["fixed-edge-rotation-angle-left"].as<double>() == 0.0 &&
                mapped["fixed-edge-rotation-angle-right"].as<double>() == 0.0,
            "Both sides must be zero even for null canonical crop rotation");
        if (test.native_overrides) {
          bool native_bag_rotation_absent = true;
          for (const char* key :
               {"fixed-edge-rotation-angle",
                "fixed-edge-rotation-angle-left",
                "fixed-edge-rotation-angle-right",
                "fixed_edge_rotation_angle",
                "fixed_edge_rotation_angle_left",
                "fixed_edge_rotation_angle_right"}) {
            native_bag_rotation_absent &=
                !mapped["properties"][key].IsDefined() && !mapped["private-properties"][key].IsDefined();
          }
          ok &= expect(
              native_bag_rotation_absent && !mapped["fixed_edge_rotation_angle"].IsDefined() &&
                  !mapped["fixed_edge_rotation_angle_left"].IsDefined() &&
                  !mapped["fixed_edge_rotation_angle_right"].IsDefined(),
              "Native bags and legacy aliases must not reintroduce crop rotation");
          if (std::string(stage) == "ds-playtracker") {
            for (const char* key :
                 {"rink-camera-enable",
                  "rink-camera-anticipate",
                  "rink-camera-frame-goals",
                  "rink-camera-adaptive-zoom"}) {
              ok &= expect(
                  mapped["private-properties"][key].as<int>() ==
                      test_baseline["pipeline"][stage]["private-properties"][key].as<int>(),
                  "Crop rotation suppression must retain unrelated inherited framing controls");
            }
          }
        }
      }
    }
    ok &= expect(
        YAML::Dump(YAML::LoadFile(path.string())) == saved,
        "Effective crop suppression must not rewrite the saved preset");
    if (test.native_overrides) {
      ok &= expect(
          YAML::Dump(configurator.game_private_config()["pipeline"]) == YAML::Dump(settings["pipeline"]),
          "Effective crop suppression must not mutate the private YAML snapshot through shared nodes");
      ok &= expect(
          configurator.persist_effective_stitching_backend_choices().ok(),
          "Startup must persist the effective stitching choices successfully");
      const YAML::Node persisted = YAML::LoadFile(path.string());
      ok &= expect(
          YAML::Dump(persisted["pipeline"]) == YAML::Dump(settings["pipeline"]),
          "Startup persistence must retain every dormant native crop angle and property bag");
    }
  }

  const auto prepare_tone_routing = [&](const std::string& game, const char* high_bit_mode) {
    fs::create_directories(games / game);
    fs::create_directories(games / game / "_hockeymon");
    auto configurator =
        std::make_unique<hm::Configurator>(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    if (!configurator->configure().ok() ||
        !configurator->underlay_config("pipeline", mapping_structure_path.string()) ||
        !configurator->apply_supported_baseline_mappings().ok() ||
        !configurator->apply_config_item("pipeline.hmstitcher.properties.high-bit-depth", high_bit_mode).ok() ||
        !configurator->apply_config_item("hstream_ui.camera_controls.Bring_Up_Shadows", "35").ok() ||
        !configurator->apply_config_item("hstream_ui.camera_controls.Lift_Shadow_Black_Point", "1").ok() ||
        !configurator->apply_config_item("hstream_ui.camera_controls.Exposure_x100", "60").ok()) {
      return std::unique_ptr<hm::Configurator>();
    }
    return configurator;
  };
  auto high_bit_calibration = prepare_tone_routing("high-bit-calibration", "1");
  const absl::Status high_bit_calibration_status = high_bit_calibration
      ? hm::ConfiguratorTestAccess::configure_source_bit_depth(
            high_bit_calibration.get(), /*stitching_calibration_only=*/true)
      : absl::InternalError("high-bit calibration fixture did not load");
  auto low_bit_calibration = prepare_tone_routing("low-bit-calibration", "0");
  const absl::Status low_bit_calibration_status = low_bit_calibration
      ? hm::ConfiguratorTestAccess::configure_source_bit_depth(
            low_bit_calibration.get(), /*stitching_calibration_only=*/true)
      : absl::InternalError("low-bit calibration fixture did not load");
  auto conflicting_bit_calibration = prepare_tone_routing("conflicting-bit-calibration", "0");
  const absl::Status conflicting_legacy_mode_status = conflicting_bit_calibration
      ? conflicting_bit_calibration->apply_config_item("hstream_ui.camera_controls.Use_10_Bit_Grading", "1")
      : absl::InternalError("conflicting bit calibration fixture did not load");
  const absl::Status conflicting_bit_calibration_status =
      conflicting_bit_calibration && conflicting_legacy_mode_status.ok()
      ? hm::ConfiguratorTestAccess::configure_source_bit_depth(
            conflicting_bit_calibration.get(), /*stitching_calibration_only=*/true)
      : absl::InternalError("conflicting bit calibration fixture did not configure");
  if (high_bit_calibration && low_bit_calibration && conflicting_bit_calibration) {
    const YAML::Node high_pipeline = high_bit_calibration->config()["pipeline"];
    const YAML::Node low_pipeline = low_bit_calibration->config()["pipeline"];
    const YAML::Node conflicting_pipeline = conflicting_bit_calibration->config()["pipeline"];
    ok &= expect(
        high_bit_calibration_status.ok() && low_bit_calibration_status.ok() &&
            high_pipeline["hmstitcher"]["properties"]["high-bit-depth"].as<int>() == 1 &&
            high_pipeline["hmstitcher"]["properties"]["shadow-lift"].as<double>() == 35.0 &&
            high_pipeline["hmstitcher"]["properties"]["shadow-lift-black-point"].as<int>() == 1 &&
            high_pipeline["hmstitcher"]["properties"]["exposure"].as<double>() == 0.6 &&
            high_pipeline["hmplaycropper"]["properties"]["shadow-lift"].as<int>() == 0 &&
            low_pipeline["hmstitcher"]["properties"]["high-bit-depth"].as<int>() == 0 &&
            low_pipeline["hmstitcher"]["properties"]["shadow-lift"].as<int>() == 0 &&
            low_pipeline["hmstitcher"]["properties"]["shadow-lift-black-point"].as<int>() == 0 &&
            low_pipeline["hmstitcher"]["properties"]["exposure"].as<int>() == 0 &&
            low_pipeline["hmplaycropper"]["properties"]["shadow-lift"].as<int>() == 0 &&
            low_pipeline["hmplaycropper"]["properties"]["shadow-lift-black-point"].as<int>() == 0 &&
            low_pipeline["hmplaycropper"]["properties"]["exposure"].as<int>() == 0 &&
            conflicting_legacy_mode_status.ok() && conflicting_bit_calibration_status.ok() &&
            conflicting_pipeline["hmstitcher"]["properties"]["high-bit-depth"].as<int>() == 0,
        "Calibration tone controls must route through the high-bit stitcher and remain disabled in 8-bit mode");
  } else {
    ok = false;
  }

  // The scoreboard reader samples the saved corners in the panorama, which a high-bit stitcher has
  // toned. The stitcher is told those corners, to leave them ungraded, exactly when the launch
  // stitches in high bit depth, has a reading layout in use, has corners for the cropper to start
  // with and takes the board from the panorama and not from a camera of its own. A stage that only
  // stitches has no reader, and is told them as well: its panorama is the one the layout editor
  // shows. Nothing else sets the property: a value a configuration already holds is replaced where
  // all four hold and removed where one does not.
  {
    struct ScoreboardTone {
      const char* game;
      const char* high_bit;
      // The game's rink.scoreboard, and its pipeline.hmplaycropper where it has one.
      std::string scoreboard;
      const char* cropper;
      bool stitching_only;
      // The corners the stitcher is given, or null when it is given none.
      const char* expected;
      // The game's pipeline.hmstitcher where it has one, and what the refusal says where the
      // launch is refused.
      const char* stitcher = nullptr;
      const char* refused = nullptr;
    };
    const std::string corners = "perspective_polygon: [[100, 100], [300, 100], [300, 200], [100, 200]]";
    const std::string layout = "readings: {layout: city-national}";
    const char* const saved = "100,100,300,100,300,200,100,200";
    const ScoreboardTone scoreboard_tones[] = {
        {"scoreboard-tone", "1", corners + ", " + layout, nullptr, false, saved},
        {"scoreboard-tone-stitched-only", "1", corners + ", " + layout, nullptr, true, saved},
        {"scoreboard-tone-eight-bit", "0", corners + ", " + layout, nullptr, false, nullptr},
        {"scoreboard-tone-no-layout", "1", corners + ", readings: {layout: ~}", nullptr, false, nullptr},
        {"scoreboard-tone-no-corners", "1", layout, nullptr, false, nullptr},
        {"scoreboard-tone-corners-off",
         "1",
         "perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]], " + layout,
         nullptr,
         false,
         nullptr},
        {"scoreboard-tone-camera", "1", corners + ", " + layout + ", camera: {enabled: true}", nullptr, false, nullptr},
        // A private property of the cropper replaces the corners its section names, and is what
        // the cropper starts with.
        {"scoreboard-tone-private-corners",
         "1",
         corners + ", " + layout,
         "{private-properties: {scoreboard_perspective_polygon: '5,6,70,6,70,40,5,40'}}",
         false,
         "5,6,70,6,70,40,5,40"},
        {"scoreboard-tone-private-off",
         "1",
         corners + ", " + layout,
         "{private-properties: {scoreboard-perspective-polygon: '0,0,0,0,0,0,0,0'}}",
         false,
         nullptr},
        // The cropper's bin reads its section's key as numbers and takes fewer than eight. Text
        // that is not four corners must not reach the stitcher, which would refuse the launch.
        {"scoreboard-tone-short-corners", "1", layout, "{scoreboard-perspective-polygon: '1,2,3,4'}", false, nullptr},
        // A typed property of the cropper names its corners where nothing else does.
        {"scoreboard-tone-typed-corners",
         "1",
         layout,
         "{properties: {scoreboard-perspective-polygon: '5,6,70,6,70,40,5,40'}}",
         false,
         "5,6,70,6,70,40,5,40"},
        // The same corners under both spellings are those corners, however each is written.
        {"scoreboard-tone-typed-same",
         "1",
         corners + ", " + layout,
         "{properties: {scoreboard-perspective-polygon: '100.0,100,300,100,300,200,100,200'}}",
         false,
         "100.0,100,300,100,300,200,100,200"},
        // The element goes by whichever of its typed property and its private settings was set
        // last, and a recorded run sets the private ones again after the bin. Typed corners that
        // are not the private ones do not say what the cropper reads: the stitcher is given none.
        {"scoreboard-tone-typed-differs",
         "1",
         corners + ", " + layout,
         "{properties: {scoreboard-perspective-polygon: '5,6,70,6,70,40,5,40'}}",
         false,
         nullptr},
        {"scoreboard-tone-typed-off",
         "1",
         corners + ", " + layout,
         "{properties: {scoreboard-perspective-polygon: '0,0,0,0,0,0,0,0'}}",
         false,
         nullptr},
        {"scoreboard-tone-typed-over-private-off",
         "1",
         layout,
         "{private-properties: {scoreboard-perspective-polygon: '0,0,0,0,0,0,0,0'}, "
         "properties: {scoreboard-perspective-polygon: '5,6,70,6,70,40,5,40'}}",
         false,
         nullptr},
        // A stitcher that is switched off stitches nothing, whatever precision the launch asks for.
        {"scoreboard-tone-stitcher-off", "1", corners + ", " + layout, nullptr, false, nullptr, "{enable: 0}"},
        // The corners go into the stitcher's private properties, which have to be a map.
        {"scoreboard-tone-private-not-a-map",
         "1",
         corners + ", " + layout,
         nullptr,
         false,
         nullptr,
         "{private-properties: 5}",
         "pipeline.hmstitcher.private-properties must be a map"},
    };
    // Whether a launch's stitcher leaves the scoreboard untoned at all is the same three
    // conditions without the corners: the application asks it before it gives the stitcher
    // corners that are selected during the run. These launches fail one of the three.
    const std::set<std::string> toned_whole = {
        "scoreboard-tone-eight-bit",
        "scoreboard-tone-no-layout",
        "scoreboard-tone-camera",
        "scoreboard-tone-stitcher-off"};
    for (const ScoreboardTone& item : scoreboard_tones) {
      fs::create_directories(games / item.game / "_hockeymon");
      std::ofstream settings(games / item.game / "_hockeymon/config.yaml");
      settings << "rink: {scoreboard: {" << item.scoreboard << "}}\n";
      if (item.cropper || item.stitcher) {
        settings << "pipeline: {";
        if (item.cropper)
          settings << "hmplaycropper: " << item.cropper << (item.stitcher ? ", " : "");
        if (item.stitcher)
          settings << "hmstitcher: " << item.stitcher;
        settings << "}\n";
      }
      settings.close();
      hm::Configurator configurator(item.game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const char* const property = "pipeline.hmstitcher.private-properties.scoreboard-ungraded-polygon";
      // Every launch starts with a stale value, except the one whose private properties hold none.
      const bool loaded = configurator.configure().ok() &&
          configurator.underlay_config("pipeline", mapping_structure_path.string()) &&
          (item.refused || configurator.apply_config_item(property, "1,2,3,4,5,6,7,8").ok());
      const absl::Status mapped = loaded ? configurator.apply_supported_baseline_mappings()
                                         : absl::InternalError("scoreboard tone fixture did not load");
      const absl::Status routed = mapped.ok() &&
              configurator.apply_config_item("pipeline.hmstitcher.properties.high-bit-depth", item.high_bit).ok()
          ? hm::ConfiguratorTestAccess::configure_source_bit_depth(&configurator, item.stitching_only)
          : mapped;
      const std::optional<YAML::Node> given = hm::get_node(configurator.config(), property);
      const bool refused = item.refused && !routed.ok() && routed.message().find(item.refused) != std::string::npos;
      const bool given_as_expected = item.expected
          ? given.has_value() && given->IsScalar() && given->Scalar() == item.expected
          : !given.has_value() || !given->IsDefined();
      const bool untoned_as_expected =
          configurator.stitcher_leaves_scoreboard_untoned() == (toned_whole.count(item.game) == 0);
      const bool as_expected = item.refused ? refused : routed.ok() && given_as_expected && untoned_as_expected;
      if (!as_expected)
        std::cerr << item.game << ": status=" << routed << " stitcher corners="
                  << (given.has_value() && given->IsScalar() ? given->Scalar() : std::string("none"))
                  << " leaves the scoreboard untoned=" << configurator.stitcher_leaves_scoreboard_untoned() << '\n';
      ok &= expect(
          as_expected,
          "The stitcher must be given the cropper's scoreboard corners exactly when a high-bit stitch has a reading "
          "layout in use and takes the board from the panorama");
    }
    // The answer is each configuration's own. Asked again for an 8-bit stitch, a configurator that
    // answered for a high-bit one no longer says that its stitcher leaves the scoreboard untoned.
    {
      hm::Configurator configurator("scoreboard-tone", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto untoned = [&](const char* high_bit) {
        return configurator.apply_config_item("pipeline.hmstitcher.properties.high-bit-depth", high_bit).ok() &&
            hm::ConfiguratorTestAccess::configure_source_bit_depth(&configurator, false).ok() &&
            configurator.stitcher_leaves_scoreboard_untoned();
      };
      const bool loaded = configurator.configure().ok() &&
          configurator.underlay_config("pipeline", mapping_structure_path.string()) &&
          configurator.apply_supported_baseline_mappings().ok();
      ok &= expect(
          loaded && untoned("1") && !untoned("0") && untoned("1"),
          "Whether the stitcher leaves the scoreboard untoned must follow the configuration it was last asked for");
      const std::string icon =
          "iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAYAAAD0In-KAAAAEUlEQVR4nGP4z8Dwn-E_QwMAEHkDfiHA_Y0AAAAASUVORK5CYII";
      const bool changed = loaded && configurator.apply_config_item("rink.scoreboard.display", "both").ok() &&
          configurator.apply_config_item("rink.scoreboard.teams.home.name", "O'Brien & Sons (U18)-AAA").ok() &&
          configurator.apply_config_item("rink.scoreboard.teams.away.color", "#2ACfF0").ok() &&
          configurator.apply_config_item("rink.scoreboard.teams.away.icon", icon).ok() &&
          hm::ConfiguratorTestAccess::apply_scoreboard(&configurator).ok();
      const auto packed =
          hm::get_node(configurator.config(), "pipeline.hmplaycropper.private-properties.scoreboard-readings");
      const auto readings = hm::program::DecodeReadingProperty(packed && packed->IsScalar() ? packed->Scalar() : "");
      ok &= expect(
          changed && readings.ok() && readings->teams && readings->teams->home.name == "O'Brien & Sons (U18)-AAA" &&
              readings->teams->away.rgb == 0x2acff0 && readings->teams->away.icon &&
              readings->teams->away.icon->encoded == icon,
          "The cropper must receive the configured team labels and logos with its scoreboard layout");
    }
  }

  auto calibration_archive = prepare_tone_routing("calibration-archive-name", "0");
  if (calibration_archive) {
    YAML::Node archive_pipeline = calibration_archive->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    archive_pipeline["sink0"]["output-file"] = "tracking_output.mkv";
    const absl::Status archive_status =
        hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(calibration_archive.get());
    ok &= expect(
        archive_status.ok() && archive_pipeline["sink0"]["output-file"].as<std::string>() == "stitched_output.mkv",
        "Calibration encode sinks must use the stitched archive basename by default");
  } else {
    ok = false;
  }

  auto explicit_calibration_archive = prepare_tone_routing("explicit-calibration-archive-name", "0");
  if (explicit_calibration_archive &&
      explicit_calibration_archive->apply_config_item("pipeline.sink0.output-file", "tracking_output.mkv").ok()) {
    YAML::Node archive_pipeline = explicit_calibration_archive->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    const absl::Status archive_status =
        hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(explicit_calibration_archive.get());
    ok &= expect(
        archive_status.ok() && archive_pipeline["sink0"]["output-file"].as<std::string>() == "tracking_output.mkv",
        "Calibration archive naming must preserve an explicit output-file override");
  } else {
    ok = false;
  }

  auto explicit_canonical_calibration_archive =
      prepare_tone_routing("explicit-canonical-calibration-archive-name", "0");
  if (explicit_canonical_calibration_archive &&
      explicit_canonical_calibration_archive->apply_config_item("video_out.output_video_path", "tracking_output.mkv")
          .ok() &&
      explicit_canonical_calibration_archive->apply_config_item("video_out.bit_rate", "23000000").ok() &&
      explicit_canonical_calibration_archive->apply_supported_baseline_mappings().ok()) {
    YAML::Node archive_pipeline = explicit_canonical_calibration_archive->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    const absl::Status archive_status = hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(
        explicit_canonical_calibration_archive.get());
    ok &= expect(
        archive_status.ok() && archive_pipeline["sink0"]["output-file"].as<std::string>() == "tracking_output.mkv" &&
            archive_pipeline["sink0"]["bitrate"].as<int>() == 23000000,
        "Calibration archives must preserve explicit canonical output path and bitrate overrides");
  } else {
    ok = false;
  }

  auto automatic_calibration_archive = prepare_tone_routing("automatic-calibration-archive", "0");
  if (automatic_calibration_archive) {
    YAML::Node automatic_video_out = automatic_calibration_archive->config()["video_out"];
    automatic_video_out["bit_rate"] = YAML::Node(YAML::NodeType::Null);
    hm::ConfiguratorTestAccess::set_explicit_rank(automatic_calibration_archive.get(), "video_out.bit_rate", 3);
    YAML::Node archive_pipeline = automatic_calibration_archive->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    archive_pipeline["sink0"]["bitrate"] = 23000000;
    ok &= expect(
        hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(automatic_calibration_archive.get())
                .ok() &&
            hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(
                automatic_calibration_archive.get())
                .ok() &&
            !archive_pipeline["sink0"]["bitrate"].IsDefined(),
        "Explicit canonical null must restore automatic calibration bitrate and remain valid on repeated mapping");
  } else {
    ok = false;
  }

  auto calibration_archive_precedence = prepare_tone_routing("calibration-archive-precedence", "0");
  if (calibration_archive_precedence) {
    YAML::Node archive_pipeline = calibration_archive_precedence->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    archive_pipeline["sink1"]["enable"] = 0;
    archive_pipeline["sink1"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_FILE);
    const bool overrides_applied =
        calibration_archive_precedence->apply_config_item("pipeline.sink1.output-file", "legacy-program.mkv").ok() &&
        calibration_archive_precedence->apply_config_item("pipeline.sink1.bitrate", "17000000").ok() &&
        calibration_archive_precedence->apply_config_item("video_out.output_video_path", "canonical.mkv").ok() &&
        calibration_archive_precedence->apply_config_item("video_out.bit_rate", "23000000").ok() &&
        calibration_archive_precedence->apply_config_item("pipeline.sink0.output-file", "stitched-native.mkv").ok() &&
        calibration_archive_precedence->apply_config_item("pipeline.sink0.bitrate", "31000000").ok();
    const absl::Status archive_status = overrides_applied
        ? hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(calibration_archive_precedence.get())
        : absl::InternalError("calibration precedence overrides did not apply");
    ok &= expect(
        archive_status.ok() && archive_pipeline["sink0"]["output-file"].as<std::string>() == "stitched-native.mkv" &&
            archive_pipeline["sink0"]["bitrate"].as<int>() == 31000000,
        "An explicit stitched calibration sink must outrank canonical and legacy Program archive overrides");
  } else {
    ok = false;
  }

  auto calibration_archive_legacy = prepare_tone_routing("calibration-archive-legacy", "0");
  if (calibration_archive_legacy) {
    YAML::Node archive_pipeline = calibration_archive_legacy->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    archive_pipeline["sink1"]["enable"] = 0;
    archive_pipeline["sink1"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_FILE);
    const bool overrides_applied =
        calibration_archive_legacy->apply_config_item("pipeline.sink1.output-file", "legacy-program.mkv").ok() &&
        calibration_archive_legacy->apply_config_item("pipeline.sink1.bitrate", "17000000").ok();
    const absl::Status archive_status = overrides_applied
        ? hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(calibration_archive_legacy.get())
        : absl::InternalError("legacy calibration overrides did not apply");
    ok &= expect(
        archive_status.ok() && archive_pipeline["sink0"]["output-file"].as<std::string>() == "legacy-program.mkv" &&
            archive_pipeline["sink0"]["bitrate"].as<int>() == 17000000,
        "Legacy Program archive path and bitrate overrides must continue to control calibration archives");
  } else {
    ok = false;
  }

  for (bool canonical : {false, true}) {
    for (bool explicit_stitched : {false, true}) {
      auto job = prepare_tone_routing("stitched-job-output-independence", "0");
      if (!job) {
        ok = false;
        continue;
      }
      job->set_encode_job(true);
      YAML::Node pipeline = job->config()["pipeline"];
      pipeline["sink0"]["enable"] = 1;
      pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
      pipeline["sink0"]["output-file"] = "stitched.mkv";
      pipeline["sink1"]["enable"] = 0;
      pipeline["sink1"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_FILE);
      if (explicit_stitched) {
        pipeline["sink0"]["bitrate"] = 31000000;
        hm::ConfiguratorTestAccess::set_explicit_rank(job.get(), "pipeline.sink0.output-file", 1);
        hm::ConfiguratorTestAccess::set_explicit_rank(job.get(), "pipeline.sink0.bitrate", 1);
      } else {
        pipeline["sink0"].remove("bitrate");
      }
      const bool overrides_applied =
          job->apply_config_item(
                 canonical ? "video_out.output_video_path" : "pipeline.sink1.output-file", "program.mkv")
              .ok() &&
          job->apply_config_item(canonical ? "video_out.bit_rate" : "pipeline.sink1.bitrate", "17000000").ok() &&
          job->apply_supported_baseline_mappings().ok();
      const auto status = overrides_applied
          ? hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(job.get())
          : absl::InternalError("Program output overrides did not apply");
      ok &= expect(
          status.ok() && pipeline["sink0"]["output-file"].as<std::string>() == "stitched.mkv" &&
              (explicit_stitched ? pipeline["sink0"]["bitrate"].as<int>() == 31000000
                                 : !pipeline["sink0"]["bitrate"].IsDefined()),
          "Stitched jobs must retain their own path and bitrate even with higher-ranked Program output overrides");
    }
  }

  const auto test_calibration_layer_precedence = [&](const std::string& game,
                                                     int stitched_rank,
                                                     int canonical_rank,
                                                     int legacy_rank,
                                                     const char* expected_path,
                                                     int expected_bitrate) {
    auto configurator = prepare_tone_routing(game, "0");
    if (!configurator)
      return false;
    YAML::Node archive_pipeline = configurator->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    archive_pipeline["sink1"]["enable"] = 0;
    archive_pipeline["sink1"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_FILE);
    const bool overrides_applied =
        configurator->apply_config_item("pipeline.sink0.output-file", "stitched-layer.mkv").ok() &&
        configurator->apply_config_item("pipeline.sink0.bitrate", "11000000").ok() &&
        configurator->apply_config_item("video_out.output_video_path", "canonical-layer.mkv").ok() &&
        configurator->apply_config_item("video_out.bit_rate", "23000000").ok() &&
        configurator->apply_config_item("pipeline.sink1.output-file", "legacy-layer.mkv").ok() &&
        configurator->apply_config_item("pipeline.sink1.bitrate", "37000000").ok();
    for (const char* suffix : {"output-file", "bitrate"}) {
      hm::ConfiguratorTestAccess::set_explicit_rank(
          configurator.get(), "pipeline.sink0." + std::string(suffix), stitched_rank);
      hm::ConfiguratorTestAccess::set_explicit_rank(
          configurator.get(), "pipeline.sink1." + std::string(suffix), legacy_rank);
    }
    hm::ConfiguratorTestAccess::set_explicit_rank(configurator.get(), "video_out.output_video_path", canonical_rank);
    hm::ConfiguratorTestAccess::set_explicit_rank(configurator.get(), "video_out.bit_rate", canonical_rank);
    const absl::Status archive_status = overrides_applied
        ? hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(configurator.get())
        : absl::InternalError("layered calibration overrides did not apply");
    return archive_status.ok() && archive_pipeline["sink0"]["output-file"].as<std::string>() == expected_path &&
        archive_pipeline["sink0"]["bitrate"].as<int>() == expected_bitrate;
  };
  ok &= expect(
      test_calibration_layer_precedence(
          "calibration-canonical-layer-wins",
          /*stitched_rank=*/1,
          /*canonical_rank=*/3,
          /*legacy_rank=*/2,
          "canonical-layer.mkv",
          23000000) &&
          test_calibration_layer_precedence(
              "calibration-legacy-layer-wins",
              /*stitched_rank=*/1,
              /*canonical_rank=*/2,
              /*legacy_rank=*/3,
              "legacy-layer.mkv",
              37000000),
      "Calibration archive overrides must select the highest configuration layer before using field specificity "
      "as the equal-rank tie-breaker");

  auto calibration_archive_null = prepare_tone_routing("calibration-archive-null", "0");
  if (calibration_archive_null) {
    YAML::Node archive_pipeline = calibration_archive_null->config()["pipeline"];
    archive_pipeline["sink0"]["enable"] = 1;
    archive_pipeline["sink0"]["type"] = static_cast<int>(NV_DS_SINK_ENCODE_STITCHED_FILE);
    hm::ConfiguratorTestAccess::set_explicit_null_output_path(calibration_archive_null.get());
    const absl::Status archive_status =
        hm::ConfiguratorTestAccess::configure_stitching_calibration_archive_name(calibration_archive_null.get());
    ok &= expect(
        archive_status.ok() && archive_pipeline["sink0"]["output-file"].as<std::string>() == "stitched_output.mkv",
        "An explicit null canonical archive path must restore the calibration stitched basename");
  } else {
    ok = false;
  }

  const fs::path primary_draw_baseline_root = root / "primary-draw-baseline";
  fs::create_directories(primary_draw_baseline_root);
  YAML::Node primary_draw_baseline = YAML::Clone(test_baseline);
  primary_draw_baseline["plot"]["debug_play_tracker"] = true;
  std::ofstream(primary_draw_baseline_root / "baseline.yaml") << YAML::Dump(primary_draw_baseline) << '\n';
  fs::create_directories(games / "mapping-primary-app");
  hm::Configurator mapping_primary_app(
      "mapping-primary-app", primary_draw_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const fs::path primary_app_config =
      bundled_baseline.ok() ? bundled_baseline->root / "ds_hockey_app_config.yaml" : fs::path();
  const bool mapping_primary_loaded = bundled_baseline.ok() && fs::is_regular_file(primary_app_config) &&
      mapping_primary_app.configure().ok() &&
      mapping_primary_app.underlay_config("pipeline", primary_app_config.string());
  const absl::Status mapping_primary_status = mapping_primary_loaded
      ? mapping_primary_app.apply_supported_baseline_mappings()
      : absl::InternalError("primary app mapping fixture did not load");
  ok &= expect(
      mapping_primary_status.ok() &&
          mapping_primary_app.config()["pipeline"]["ds-playtracker"]["draw"].as<int>() == 1 &&
          mapping_primary_app.config()["pipeline"]["hmplaycropper"]["plot-play-tracking"].as<int>() == 1 &&
          mapping_primary_app.config()["pipeline"]["hmplaycropper"]["plot-player-tracking"].as<int>() == 1,
      "The primary app config must derive every native debug plot control from the canonical baseline");

  const fs::path structural_custom_path = root / "mapping-structural-custom.yaml";
  YAML::Node structural_custom = YAML::Clone(mapping_structure);
  structural_custom["application"]["video-converter"] = "dsxvideoconvert";
  structural_custom["hmstitcher"]["enable"] = 0;
  structural_custom["hmstitcher"]["use-cuda-pano-n"] = 1;
  structural_custom["hmstitcher"]["stitch-compute-precision"] = "fp16";
  structural_custom["hmstitcher"]["blend-mode"] = "alpha";
  structural_custom["hmstitcher"]["blend-feather-fraction"] = 0.2;
  structural_custom["hmstitcher"]["post_stitch_rotate_degrees"] = 37.0;
  structural_custom["hmplaycropper"]["no-crop"] = 1;
  structural_custom["hmplaycropper"]["plot-play-tracking"] = 1;
  structural_custom["hmplaycropper"]["plot-player-tracking"] = 1;
  structural_custom["ds-playtracker"]["draw"] = 1;
  structural_custom["ds-fieldmask"]["properties"]["raise-bbox-center-by-height-ratio"] = -0.25;
  structural_custom["ds-fieldmask"]["properties"]["lower-bbox-bottom-by-height-ratio"] = 0.35;
  structural_custom["hmplaycropper"]["fixed-edge-rotation-angle"] = 12.0;
  structural_custom["hmplaycropper"]["scoreboard-projected-width"] = "%77";
  structural_custom["sink0"]["bitrate"] = 999999;
  structural_custom["sink0"]["output-file"] = "structural.mkv";
  structural_custom["sink0"]["width"] = 999;
  structural_custom["sink6"]["interpolation-method"] = "cubic";
  std::ofstream(structural_custom_path) << YAML::Dump(structural_custom) << '\n';
  fs::create_directories(games / "mapping-structural");
  hm::Configurator mapping_structural(
      "mapping-structural", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_structural_loaded = mapping_structural.configure().ok() &&
      mapping_structural.underlay_config("pipeline", structural_custom_path.string());
  const absl::Status mapping_structural_status = mapping_structural_loaded
      ? mapping_structural.apply_supported_baseline_mappings()
      : absl::InternalError("mapping structural fixture did not load");
  const YAML::Node mapped_structural = mapping_structural.config()["pipeline"];
  ok &= expect(
      mapping_structural_status.ok() && mapped_structural["hmstitcher"]["enable"].as<int>() == 0 &&
          mapped_structural["application"]["video-converter"].as<std::string>() == "dsxvideoconvert" &&
          mapped_structural["hmstitcher"]["use-cuda-pano-n"].as<int>() == 1 &&
          mapped_structural["hmstitcher"]["stitch-compute-precision"].as<std::string>() == "fp16" &&
          mapped_structural["hmstitcher"]["blend-mode"].as<std::string>() == "alpha" &&
          mapped_structural["hmstitcher"]["blend-feather-fraction"].as<double>() == 0.2 &&
          mapped_structural["hmstitcher"]["post-stitch-rotate-degrees"].as<double>() == 37.0 &&
          mapped_structural["hmplaycropper"]["no-crop"].as<int>() == 1 &&
          mapped_structural["hmplaycropper"]["plot-play-tracking"].as<int>() == 1 &&
          mapped_structural["hmplaycropper"]["plot-player-tracking"].as<int>() == 1 &&
          mapped_structural["ds-playtracker"]["draw"].as<int>() == 1 &&
          mapped_structural["ds-fieldmask"]["properties"]["raise-bbox-center-by-height-ratio"].as<double>() == -0.25 &&
          mapped_structural["ds-fieldmask"]["properties"]["lower-bbox-bottom-by-height-ratio"].as<double>() == 0.35 &&
          mapped_structural["hmplaycropper"]["fixed-edge-rotation-angle"].as<double>() == 12.0 &&
          mapped_structural["hmplaycropper"]["scoreboard-projected-width"].as<std::string>() == "%77" &&
          mapped_structural["sink0"]["bitrate"].as<int>() == 999999 &&
          mapped_structural["sink0"]["output-file"].as<std::string>() == "structural.mkv" &&
          mapped_structural["sink0"]["width"].as<int>() == 999 &&
          mapped_structural["sink6"]["interpolation-method"].as<int>() == 2,
      "Bundled defaults must fill omissions without replacing custom structural native values");

  // A direct native override skips the canonical mapping's own validation. The plugin rejects a
  // bad value, but its SetProperty failure is not fatal on the construction path, so an
  // unvalidated multiblend would run and silently render Laplacian.
  const auto structural_blend_case = [&](const char* key, const YAML::Node& value, const char* name) {
    const fs::path path = root / (std::string("mapping-structural-") + name + ".yaml");
    YAML::Node structural = YAML::Clone(mapping_structure);
    structural["hmstitcher"][key] = value;
    std::ofstream(path) << YAML::Dump(structural) << '\n';
    const std::string game = std::string("mapping-structural-") + name;
    fs::create_directories(games / game);
    fs::create_directories(games / game / "_hockeymon");
    auto app = std::make_unique<hm::Configurator>(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    if (!app->configure().ok() || !app->underlay_config("pipeline", path.string()))
      return absl::InternalError("fixture did not load");
    return app->apply_supported_baseline_mappings();
  };
  ok &= expect(
      !structural_blend_case("blend-mode", YAML::Node("multiblend"), "multiblend").ok(),
      "A native blend-mode the live path cannot run must be rejected, not run as Laplacian");
  ok &= expect(
      !structural_blend_case("blend-feather-fraction", YAML::Node(5.0), "wide-feather").ok(),
      "A native blend-feather-fraction outside [0, 1] must be rejected");
  ok &= expect(
      structural_blend_case("blend-mode", YAML::Node("gpu-hard-seam"), "hard-seam").ok(),
      "A native blend-mode the live path can run must still be accepted");

  // Both native spellings present: the configurator promotes one, and the plugin's YAML parser
  // must land on the same one rather than on whichever its map iteration yields last.
  const fs::path both_spellings_path = root / "mapping-structural-blend-both.yaml";
  YAML::Node both_spellings = YAML::Clone(mapping_structure);
  both_spellings["hmstitcher"]["blend-mode"] = "laplacian";
  both_spellings["hmstitcher"]["blend_mode"] = "alpha";
  std::ofstream(both_spellings_path) << YAML::Dump(both_spellings) << '\n';
  fs::create_directories(games / "mapping-structural-blend-both");
  auto blend_both = std::make_unique<hm::Configurator>(
      "mapping-structural-blend-both", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool blend_both_loaded =
      blend_both->configure().ok() && blend_both->underlay_config("pipeline", both_spellings_path.string());
  const absl::Status blend_both_status =
      blend_both_loaded ? blend_both->apply_supported_baseline_mappings() : absl::InternalError("did not load");
  ok &= expect(
      blend_both_status.ok() &&
          blend_both->config()["pipeline"]["hmstitcher"]["blend-mode"].as<std::string>() == "laplacian",
      "With both native spellings present the dashed one must win, deterministically");

  const auto mapped_blend_case = [&](const char* game_yaml,
                                     const std::vector<std::pair<std::string, std::string>>& cli,
                                     const char* name,
                                     const fs::path& application = {},
                                     const char* overlay = nullptr) -> absl::StatusOr<YAML::Node> {
    const std::string game = std::string("blend-layers-") + name;
    fs::create_directories(games / game);
    fs::create_directories(games / game / "_hockeymon");
    std::ofstream(games / game / "_hockeymon/config.yaml") << game_yaml;
    hm::Configurator app(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    auto status = app.configure();
    if (!status.ok())
      return status;
    if (!app.underlay_config("pipeline", (application.empty() ? mapping_structure_path : application).string()))
      return absl::InternalError("Blend fixture did not load");
    if (overlay) {
      const auto path = games / game / "run-settings.yaml";
      std::ofstream(path) << overlay;
      status = app.apply_settings_overlay(path);
      if (!status.ok())
        return status;
    }
    for (const auto& [key, value] : cli) {
      status = app.apply_config_item(key, value);
      if (!status.ok())
        return status;
    }
    // Normalization must remain stable when startup applies mappings more than once.
    for (int pass = 0; pass < 2; ++pass) {
      status = app.apply_supported_baseline_mappings();
      if (!status.ok())
        return status;
    }
    return YAML::Clone(app.config()["pipeline"]["hmstitcher"]);
  };
  // stitching.use_cuda_pano_n reaches the stitcher as its use-cuda-pano-n property: the dashed
  // key holds the resolved value and every other spelling is dropped, so that the bin builder
  // serializes one.
  const char* const neutral_game = "stitching: {blend_mode: laplacian}";
  for (const char* alias : {"use-cuda-pano-n", "use_cuda_pano_n"}) {
    for (const bool enabled : {false, true}) {
      const std::string saved = std::string("pipeline: {hmstitcher: {private-properties: {") + alias + ": " +
          (enabled ? "1" : "0") + ", show: 0}}}";
      const auto inherited = mapped_blend_case(saved.c_str(), {}, "pano-n-inherit");
      const auto overridden = mapped_blend_case(
          saved.c_str(), {{"stitching.use_cuda_pano_n", enabled ? "false" : "true"}}, "pano-n-override");
      ok &= expect(
          inherited.ok() && (*inherited)["use-cuda-pano-n"].as<int>() == static_cast<int>(enabled) &&
              !(*inherited)["private-properties"][alias].IsDefined() && !(*inherited)["use_cuda_pano_n"].IsDefined() &&
              overridden.ok() && (*overridden)["use-cuda-pano-n"].as<int>() == static_cast<int>(!enabled) &&
              !(*overridden)["private-properties"][alias].IsDefined() &&
              (*overridden)["private-properties"]["show"].as<int>() == 0,
          "Private N-camera stitcher aliases must inherit, yield to CLI and remain retired across repeated mappings");
    }
    // The stitcher's own key outranks the canonical one of its layer, in either spelling.
    const std::string native = std::string("pipeline.hmstitcher.") + alias;
    const auto same_layer =
        mapped_blend_case(neutral_game, {{"stitching.use_cuda_pano_n", "false"}, {native, "1"}}, "pano-n-same-layer");
    const auto lower_layer = mapped_blend_case(
        (std::string("pipeline: {hmstitcher: {") + alias + ": 1}}").c_str(),
        {{"stitching.use_cuda_pano_n", "false"}},
        "pano-n-lower-layer");
    ok &= expect(
        same_layer.ok() && (*same_layer)["use-cuda-pano-n"].as<int>() == 1 && lower_layer.ok() &&
            (*lower_layer)["use-cuda-pano-n"].as<int>() == 0 && !(*lower_layer)["use_cuda_pano_n"].IsDefined(),
        "A native N-camera stitcher key must win within its layer and lose to a higher canonical one");
  }
  {
    const auto invalid =
        mapped_blend_case(neutral_game, {{"stitching.use_cuda_pano_n", "sometimes"}}, "pano-n-invalid");
    const auto game = mapped_blend_case("stitching: {use_cuda_pano_n: true}", {}, "pano-n-game");
    ok &= expect(
        !invalid.ok() &&
            invalid.status().message().find("stitching.use_cuda_pano_n is 'sometimes': it has to be true or false") !=
                std::string::npos &&
            game.ok() && (*game)["use-cuda-pano-n"].as<int>() == 1,
        "A value that is no boolean must fail by its key and value, and a saved game's choice must reach the stitcher");
  }
  const auto private_blend = mapped_blend_case(
      "stitching: {blend_mode: laplacian, blend_feather_fraction: 0.1}\n"
      "pipeline: {hmstitcher: {private-properties: {blend_mode: alpha, blend_feather_fraction: 0.2, show: 0}}}",
      {},
      "private");
  ok &= expect(
      private_blend.ok() && (*private_blend)["blend-mode"].as<std::string>() == "alpha" &&
          (*private_blend)["blend-feather-fraction"].as<double>() == 0.2 &&
          !(*private_blend)["private-properties"]["blend_mode"].IsDefined() &&
          !(*private_blend)["private-properties"]["blend_feather_fraction"].IsDefined() &&
          (*private_blend)["private-properties"]["show"].as<int>() == 0,
      "Private blend aliases must win over same-layer canonical values and preserve unrelated properties");
  const auto cli_blend = mapped_blend_case(
      "pipeline: {hmstitcher: {private-properties: {blend-mode: multiblend, blend-feather-fraction: 5}}}",
      {{"stitching.blend_mode", "alpha"}, {"stitching.blend_feather_fraction", "0"}},
      "cli");
  ok &= expect(
      cli_blend.ok() && (*cli_blend)["blend-mode"].as<std::string>() == "alpha" &&
          (*cli_blend)["blend-feather-fraction"].as<double>() == 0 &&
          !(*cli_blend)["private-properties"]["blend-mode"].IsDefined(),
      "CLI blend choices must replace even invalid lower-layer private values before validation and serialization");
  ok &= expect(
      !mapped_blend_case(
           "pipeline: {hmstitcher: {private-properties: {blend-mode: multiblend}}}", {}, "invalid-private")
              .ok() &&
          !mapped_blend_case(
               "pipeline: {hmstitcher: {private-properties: {blend-feather-fraction: .nan}}}", {}, "nan-private")
               .ok(),
      "Unsupported private blend modes and non-finite widths must fail configuration");
  const auto reset_structural_blend = mapped_blend_case(
      "{}",
      {},
      "reset-structural",
      structural_custom_path,
      "pipeline: {hmstitcher: {blend-mode: null, blend-feather-fraction: null}}");
  ok &= expect(
      reset_structural_blend.ok() && (*reset_structural_blend)["blend-mode"].as<std::string>() == "laplacian" &&
          (*reset_structural_blend)["blend-feather-fraction"].as<double>() == 0.05,
      "A run-only null must remove the custom application blend settings");
  const auto null_blend = mapped_blend_case(
      "stitching: {blend_mode: alpha, blend_feather_fraction: 0.3}\n"
      "pipeline: {hmstitcher: {blend-mode: null, blend-feather-fraction: null}}",
      {},
      "null");
  ok &= expect(
      null_blend.ok() && (*null_blend)["blend-mode"].as<std::string>() == "alpha" &&
          (*null_blend)["blend-feather-fraction"].as<double>() == 0.3,
      "Null native blend leaves must inherit the canonical game values");
  const auto inherit_blend =
      mapped_blend_case("stitching: {blend_mode: null, blend_feather_fraction: null}", {}, "inherit-baseline");
  ok &= expect(
      inherit_blend.ok() && (*inherit_blend)["blend-mode"].as<std::string>() == "laplacian" &&
          (*inherit_blend)["blend-feather-fraction"].as<double>() == 0.05,
      "Null game blend leaves must inherit the baseline values");
  for (const std::string native_prefix : {"pipeline.hmstitcher.", "pipeline.hmstitcher.private-properties."}) {
    const auto alias_blend = mapped_blend_case(
        "stitching: {blend_mode: laplacian, blend_feather_fraction: 0.05}",
        {{native_prefix + "blend_mode", "alpha"}, {native_prefix + "blend_feather_fraction", "0.2"}},
        native_prefix.c_str());
    ok &= expect(
        alias_blend.ok() && (*alias_blend)["blend-mode"].as<std::string>() == "alpha" &&
            (*alias_blend)["blend-feather-fraction"].as<double>() == 0.2,
        "CLI native aliases must retain their priority through repeated startup mappings");
  }

  const fs::path no_application_structure_path = root / "mapping-no-application-structure.yaml";
  YAML::Node no_application_structure = YAML::Clone(mapping_structure);
  no_application_structure.remove("application");
  std::ofstream(no_application_structure_path) << YAML::Dump(no_application_structure) << '\n';
  const fs::path runtime_video_converter_game_dir = games / "mapping-runtime-video-converter";
  fs::create_directories(runtime_video_converter_game_dir);
  fs::create_directories(runtime_video_converter_game_dir / "_hockeymon");
  YAML::Node runtime_video_converter_override(YAML::NodeType::Map);
  runtime_video_converter_override["runtime"]["video_converter"] = "dsxvideoconvert";
  std::ofstream(runtime_video_converter_game_dir / "_hockeymon/config.yaml")
      << YAML::Dump(runtime_video_converter_override) << '\n';
  hm::Configurator mapping_runtime_video_converter(
      "mapping-runtime-video-converter", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_runtime_video_converter_loaded = mapping_runtime_video_converter.configure().ok() &&
      mapping_runtime_video_converter.underlay_config("pipeline", no_application_structure_path.string());
  const absl::Status mapping_runtime_video_converter_status = mapping_runtime_video_converter_loaded
      ? mapping_runtime_video_converter.apply_supported_baseline_mappings()
      : absl::InternalError("mapping runtime video-converter fixture did not load");
  ok &= expect(
      mapping_runtime_video_converter_status.ok() &&
          mapping_runtime_video_converter.config()["pipeline"]["application"]["video-converter"].as<std::string>() ==
              "dsxvideoconvert",
      "Canonical runtime.video_converter must create application.video-converter when application is absent");

  const fs::path canonical_game_dir = games / "mapping-canonical";
  fs::create_directories(canonical_game_dir);
  fs::create_directories(canonical_game_dir / "_hockeymon");
  YAML::Node canonical_overrides(YAML::NodeType::Map);
  canonical_overrides["runtime"]["video_converter"] = "nvvideoconvert";
  canonical_overrides["stitching"]["enabled"] = false;
  canonical_overrides["stitching"]["use_cuda_pano_n"] = false;
  canonical_overrides["stitching"]["max_output_width"] = 4096;
  canonical_overrides["stitching"]["dtype"] = "float16";
  canonical_overrides["stitching"]["blend_mode"] = "alpha";
  canonical_overrides["stitching"]["blend_feather_fraction"] = 0.08;
  canonical_overrides["stitching"]["post_stitch_rotate_degrees"] = 15.0;
  canonical_overrides["apply_camera"]["crop_output_image"] = false;
  canonical_overrides["rink"]["camera"]["fixed_edge_rotation_angle"].push_back(21.0);
  canonical_overrides["rink"]["camera"]["fixed_edge_rotation_angle"].push_back(22.0);
  canonical_overrides["rink"]["scoreboard"]["projected_width"] = "%11";
  canonical_overrides["rink"]["scoreboard"]["projected_height"] = "%22";
  canonical_overrides["rink"]["scoreboard"]["flip_horizontal"] = true;
  canonical_overrides["rink"]["scoreboard"]["scoreboard_scale"] = 1.25;
  canonical_overrides["rink"]["scoreboard"]["position"] = "upper-center";
  for (const auto& point : std::vector<std::pair<int, int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}}) {
    YAML::Node coordinates(YAML::NodeType::Sequence);
    coordinates.push_back(point.first);
    coordinates.push_back(point.second);
    canonical_overrides["rink"]["scoreboard"]["perspective_polygon"].push_back(coordinates);
  }
  canonical_overrides["plot"]["plot_moving_boxes"] = true;
  canonical_overrides["plot"]["plot_individual_player_tracking"] = true;
  canonical_overrides["plot"]["debug_play_tracker"] = false;
  canonical_overrides["ice_boundaries"]["raise_bbox_center_by_height_ratio"] = -0.4;
  canonical_overrides["ice_boundaries"]["lower_bbox_bottom_by_height_ratio"] = 0.45;
  canonical_overrides["video_out"]["bit_rate"] = 123456;
  canonical_overrides["video_out"]["output_video_path"] = "/tmp/canonical.mkv";
  canonical_overrides["video_out"]["output_width"] = 1280;
  canonical_overrides["video_out"]["output_height"] = 720;
  canonical_overrides["video_out"]["program_4k_interpolation"] = "lanczos";
  std::ofstream(canonical_game_dir / "_hockeymon/config.yaml") << YAML::Dump(canonical_overrides) << '\n';
  hm::Configurator mapping_canonical("mapping-canonical", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_canonical_loaded = mapping_canonical.configure().ok() &&
      mapping_canonical.underlay_config("pipeline", structural_custom_path.string());
  const absl::Status mapping_canonical_status = mapping_canonical_loaded
      ? mapping_canonical.apply_supported_baseline_mappings()
      : absl::InternalError("mapping canonical fixture did not load");
  const YAML::Node mapped_canonical = mapping_canonical.config()["pipeline"];
  ok &= expect(
      mapping_canonical_status.ok() &&
          mapped_canonical["sink6"]["output-file"].as<std::string>() == "program_4k_output.mkv" &&
          mapped_canonical["sink6"]["bitrate"].as<int>() == 45000000 &&
          mapped_canonical["sink6"]["interpolation-method"].as<int>() == 4 &&
          !mapped_canonical["sink6"]["width"].IsDefined() && !mapped_canonical["sink6"]["height"].IsDefined(),
      "Only the Program 4K interpolation key may configure the independent 4K upload sink");
  ok &= expect(
      mapping_canonical_status.ok() && mapped_canonical["hmstitcher"]["enable"].as<int>() == 0 &&
          mapped_canonical["application"]["video-converter"].as<std::string>() == "nvvideoconvert" &&
          mapped_canonical["hmstitcher"]["use-cuda-pano-n"].as<int>() == 0 &&
          mapped_canonical["hmstitcher"]["properties"]["max-output-width"].as<int>() == 4096 &&
          mapped_canonical["hmstitcher"]["stitch-compute-precision"].as<std::string>() == "fp16" &&
          mapped_canonical["hmstitcher"]["blend-mode"].as<std::string>() == "alpha" &&
          mapped_canonical["hmstitcher"]["blend-feather-fraction"].as<double>() == 0.08 &&
          mapped_canonical["hmstitcher"]["post-stitch-rotate-degrees"].as<double>() == 15.0 &&
          mapped_canonical["hmplaycropper"]["no-crop"].as<int>() == 1 &&
          mapped_canonical["hmplaycropper"]["plot-play-tracking"].as<int>() == 1 &&
          mapped_canonical["hmplaycropper"]["plot-player-tracking"].as<int>() == 1 &&
          mapped_canonical["ds-playtracker"]["draw"].as<int>() == 1 &&
          mapped_canonical["ds-fieldmask"]["properties"]["raise-bbox-center-by-height-ratio"].as<double>() == -0.4 &&
          mapped_canonical["ds-fieldmask"]["properties"]["lower-bbox-bottom-by-height-ratio"].as<double>() == 0.45 &&
          !mapped_canonical["hmplaycropper"]["fixed-edge-rotation-angle"].IsDefined() &&
          mapped_canonical["hmplaycropper"]["fixed-edge-rotation-angle-left"].as<double>() == 21.0 &&
          mapped_canonical["hmplaycropper"]["fixed-edge-rotation-angle-right"].as<double>() == 22.0 &&
          mapped_canonical["ds-playtracker"]["fixed-edge-rotation-angle-left"].as<double>() == 21.0 &&
          mapped_canonical["ds-playtracker"]["fixed-edge-rotation-angle-right"].as<double>() == 22.0 &&
          mapped_canonical["hmplaycropper"]["scoreboard-projected-width"].as<std::string>() == "%11" &&
          mapped_canonical["hmplaycropper"]["scoreboard-projected-height"].as<std::string>() == "%22" &&
          mapped_canonical["hmplaycropper"]["private-properties"]["scoreboard-flip-horizontal"].as<int>() == 1 &&
          mapped_canonical["hmplaycropper"]["private-properties"]["scoreboard-flip-vertical"].as<int>() == 0 &&
          mapped_canonical["hmplaycropper"]["scoreboard-scale"].as<double>() == 1.25 &&
          mapped_canonical["hmplaycropper"]["scoreboard-position"].as<std::string>() == "upper-center" &&
          mapped_canonical["hmplaycropper"]["scoreboard-perspective-polygon"].as<std::string>() == "1,2,3,4,5,6,7,8" &&
          mapped_canonical["sink0"]["bitrate"].as<int>() == 123456 &&
          mapped_canonical["sink0"]["output-file"].as<std::string>() == "/tmp/canonical.mkv" &&
          mapped_canonical["sink0"]["width"].as<int>() == 1280 && mapped_canonical["sink0"]["height"].as<int>() == 720,
      "Explicit canonical game values must replace lower-ranked structural native values for every supported mapping");

  {
    auto config = YAML::Clone(mapping_canonical.config());
    const auto original_sources = YAML::Dump(config["game"]["videos"]);
    auto camera = config["rink"]["scoreboard"]["camera"];
    camera["enabled"] = true;
    camera["files"].push_back("scoreboard-only.mp4");
    camera["start_offset"] = "-00:00:05.1234";
    hm::ConfiguratorTestAccess::set_config(&mapping_canonical, config);
    const auto status = hm::ConfiguratorTestAccess::apply_scoreboard(&mapping_canonical);
    auto properties = mapping_canonical.config()["pipeline"]["hmplaycropper"]["private-properties"];
    gsize size = 0;
    auto* bytes = g_base64_decode(properties["scoreboard-camera"].as<std::string>().c_str(), &size);
    const auto decoded = YAML::Load(std::string(reinterpret_cast<char*>(bytes), size));
    g_free(bytes);
    ok &= expect(
        status.ok() && decoded["camera"]["files"][0].as<std::string>() == "scoreboard-only.mp4" &&
            decoded["camera"]["start_offset"].as<std::string>() == "-00:00:05.1234" &&
            YAML::Dump(mapping_canonical.config()["game"]["videos"]) == original_sources,
        "Independent scoreboard materialization must preserve exact offsets without adding stitching inputs");
    config = YAML::Clone(mapping_canonical.config());
    config["rink"]["scoreboard"]["camera"]["enabled"] = false;
    hm::ConfiguratorTestAccess::set_config(&mapping_canonical, config);
    ok &= expect(
        hm::ConfiguratorTestAccess::apply_scoreboard(&mapping_canonical).ok() &&
            !mapping_canonical.config()["pipeline"]["hmplaycropper"]["private-properties"]["scoreboard-camera"]
                 .IsDefined(),
        "Disabling an independent scoreboard must remove its materialized decoder configuration");
  }

  for (const char* alias : hm::scoreboard::kScalePaths) {
    const fs::path scale_game_dir = games / "mapping-scoreboard-scale";
    fs::create_directories(scale_game_dir / "_hockeymon");
    auto scale_game = YAML::Load("rink: {scoreboard: {scoreboard_scale: 1.2}}");
    hm::set_node_value(scale_game, alias, "1.7");
    std::ofstream(scale_game_dir / "_hockeymon/config.yaml") << YAML::Dump(scale_game) << '\n';
    for (const std::string draft : {"", "0.75", "reset"}) {
      hm::Configurator scale_config(
          "mapping-scoreboard-scale", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      bool loaded =
          scale_config.configure().ok() && scale_config.underlay_config("pipeline", structural_custom_path.string());
      if (draft == "reset") {
        const auto overlay = root / "scoreboard-scale-reset.yaml";
        std::ofstream(overlay) << "rink: {scoreboard: {scoreboard_scale: null}}\n";
        loaded &= scale_config.apply_settings_overlay(overlay).ok();
      } else if (!draft.empty()) {
        loaded &= scale_config.apply_config_item("rink.scoreboard.scoreboard_scale", draft).ok();
      }
      const auto status =
          loaded ? scale_config.apply_supported_baseline_mappings() : absl::InternalError("Scale fixture did not load");
      const auto cropper = scale_config.config()["pipeline"]["hmplaycropper"];
      const double expected = draft == "reset" ? 1.0 : draft.empty() ? 1.7 : 0.75;
      ok &= expect(
          status.ok() && cropper["scoreboard-scale"].as<double>() == expected,
          "Scale aliases, draft overrides and null resets must resolve before native materialization");
      for (const char* path : hm::scoreboard::kScalePaths) {
        if (std::string(path).find("pipeline.") == 0 && std::string(path) != "pipeline.hmplaycropper.scoreboard-scale")
          ok &= expect(!hm::get_node(scale_config.config(), path), "Native scale retained a competing alias");
      }
    }
  }

  const fs::path stale_runtime_polygon_dir = games / "mapping-stale-runtime-polygon";
  fs::create_directories(stale_runtime_polygon_dir);
  fs::create_directories(stale_runtime_polygon_dir / "_hockeymon");
  YAML::Node stale_runtime_polygon(YAML::NodeType::Map);
  stale_runtime_polygon["stitching"]["enabled"] = true;
  stale_runtime_polygon["stitching"]["post_stitch_rotate_degrees"] = 15.0;
  stale_runtime_polygon["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 0.0;
  for (const auto& point : std::vector<std::pair<int, int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}}) {
    YAML::Node coordinates(YAML::NodeType::Sequence);
    coordinates.push_back(point.first);
    coordinates.push_back(point.second);
    stale_runtime_polygon["rink"]["scoreboard"]["perspective_polygon"].push_back(coordinates);
  }
  std::ofstream(stale_runtime_polygon_dir / "_hockeymon/config.yaml") << YAML::Dump(stale_runtime_polygon) << '\n';
  const fs::path stale_runtime_structure_path = root / "mapping-stale-runtime-structure.yaml";
  YAML::Node stale_runtime_structure = YAML::Clone(structural_custom);
  stale_runtime_structure["application"]["complete-configuration"] = 1;
  std::ofstream(stale_runtime_structure_path) << YAML::Dump(stale_runtime_structure) << '\n';
  hm::Configurator stale_runtime_polygon_configurator(
      "mapping-stale-runtime-polygon", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool stale_runtime_polygon_loaded = stale_runtime_polygon_configurator.configure().ok() &&
      stale_runtime_polygon_configurator.underlay_config("pipeline", stale_runtime_structure_path.string());
  const absl::Status stale_runtime_polygon_status = stale_runtime_polygon_loaded
      ? stale_runtime_polygon_configurator.complete_configuration(
            /*force=*/false,
            /*clean_stitching_artifacts=*/false,
            /*clean_stitching_from_control_points=*/false,
            /*clean_expected_invalidation_id=*/{},
            /*show_render_sink=*/false,
            /*show_render_scale=*/-1.0,
            bundled_baseline.ok() ? bundled_baseline->root : fs::path())
      : absl::InternalError("stale runtime scoreboard fixture did not load");
  const YAML::Node stale_runtime_after = fs::is_regular_file(stale_runtime_polygon_dir / "_hockeymon/config.yaml")
      ? YAML::LoadFile((stale_runtime_polygon_dir / "_hockeymon/config.yaml").string())
      : YAML::Node();
  const auto stale_runtime_rotation_marker =
      hm::get_node(stale_runtime_after, "stitching.generated_field_mask_post_stitch_rotate_degrees");
  const auto stale_runtime_native_polygon = hm::get_node(
      stale_runtime_polygon_configurator.config(), "pipeline.hmplaycropper.scoreboard-perspective-polygon");
  const auto stale_runtime_persisted_polygon = hm::get_node(stale_runtime_after, "rink.scoreboard.perspective_polygon");
  const bool stale_runtime_polygon_cleared = stale_runtime_polygon_loaded &&
      !stale_runtime_native_polygon.has_value() && stale_runtime_persisted_polygon.has_value() &&
      stale_runtime_persisted_polygon->IsNull() && stale_runtime_rotation_marker.has_value() &&
      stale_runtime_rotation_marker->IsScalar() && stale_runtime_rotation_marker->as<double>() == 15.0;
  if (!stale_runtime_polygon_cleared) {
    std::cerr << "stale runtime polygon configuration status: " << stale_runtime_polygon_status << '\n'
              << "runtime config: " << YAML::Dump(stale_runtime_polygon_configurator.config()) << '\n'
              << "private config: " << YAML::Dump(stale_runtime_after) << '\n';
  }
  ok &= expect(
      stale_runtime_polygon_cleared,
      "Rotation invalidation must clear a canonical polygon already materialized into the active native pipeline");

  // Qt supplies an unsaved Rotation draft as a CLI option. It must invalidate
  // output-dependent geometry without turning the draft into a saved setting.
  const fs::path draft_rotation_dir = games / "mapping-draft-rotation";
  fs::create_directories(draft_rotation_dir);
  fs::create_directories(draft_rotation_dir / "_hockeymon");
  YAML::Node draft_rotation = YAML::Clone(stale_runtime_polygon);
  draft_rotation["stitching"]["post_stitch_rotate_degrees"] = YAML::Node(YAML::NodeType::Null);
  std::ofstream(draft_rotation_dir / "_hockeymon/config.yaml") << YAML::Dump(draft_rotation) << '\n';
  std::ofstream(draft_rotation_dir / "_hockeymon/rink_mask_0.png") << "stale output mask";
  std::ofstream(draft_rotation_dir / "_hockeymon/s.png") << "stale output still";
  hm::Configurator draft_rotation_configurator(
      "mapping-draft-rotation", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  absl::Status draft_rotation_status = draft_rotation_configurator.configure();
  if (draft_rotation_status.ok() &&
      !draft_rotation_configurator.underlay_config("pipeline", stale_runtime_structure_path.string()))
    draft_rotation_status = absl::InternalError("unsaved rotation fixture pipeline did not load");
  if (draft_rotation_status.ok())
    draft_rotation_status = draft_rotation_configurator.apply_config_item("stitching.post_stitch_rotate_degrees", "-1");
  if (draft_rotation_status.ok())
    draft_rotation_status = draft_rotation_configurator.apply_supported_baseline_mappings();
  const auto draft_polygon_before =
      hm::get_node(draft_rotation_configurator.config(), "pipeline.hmplaycropper.scoreboard-perspective-polygon");
  const bool draft_polygon_materialized = draft_polygon_before.has_value() && draft_polygon_before->IsScalar() &&
      draft_polygon_before->as<std::string>() == "1,2,3,4,5,6,7,8";
  // Exercise the startup invalidation operation itself. This fixture has no
  // videos or models and does not claim a complete_configuration startup pass.
  if (draft_rotation_status.ok())
    draft_rotation_status =
        hm::ConfiguratorTestAccess::invalidate_rotation_dependent_cache(&draft_rotation_configurator);
  const YAML::Node draft_rotation_after = YAML::LoadFile((draft_rotation_dir / "_hockeymon/config.yaml").string());
  const auto draft_effective_rotation =
      hm::configurator_internal::effective_stitch_output_rotation(draft_rotation_configurator.config());
  const auto draft_native_polygon =
      hm::get_node(draft_rotation_configurator.config(), "pipeline.hmplaycropper.scoreboard-perspective-polygon");
  const auto draft_native_rotation =
      hm::get_node(draft_rotation_configurator.config(), "pipeline.hmstitcher.post-stitch-rotate-degrees");
  const bool draft_output_invalidated = draft_rotation_status.ok() && draft_polygon_materialized &&
      draft_effective_rotation.ok() && *draft_effective_rotation == -1.0 && draft_native_rotation.has_value() &&
      draft_native_rotation->as<double>(0.0) == -1.0 &&
      draft_rotation_after["stitching"]["post_stitch_rotate_degrees"].IsNull() &&
      draft_rotation_after["stitching"]["generated_field_mask_post_stitch_rotate_degrees"].as<double>(0.0) == -1.0 &&
      draft_rotation_after["rink"]["scoreboard"]["perspective_polygon"].IsNull() && !draft_native_polygon.has_value() &&
      !fs::exists(draft_rotation_dir / "_hockeymon/rink_mask_0.png") &&
      !fs::exists(draft_rotation_dir / "_hockeymon/s.png");
  if (!draft_output_invalidated)
    std::cerr << "unsaved rotation configuration status: " << draft_rotation_status << '\n';
  ok &= expect(
      draft_output_invalidated,
      "An unsaved CLI rotation must drive native output and retire masks/scoreboard while retaining the saved null preference");

  {
    // The startup rule itself, a row for each decision. A saved mask belongs to the stitched output
    // rink.stitched_output_generation names, and the mask preflight compares that name with the launch's
    // output exactly. The record is only the launcher's note: a rotation during Play publishes a mask of
    // another output and writes none. So a named output of another rotation than the launch's is stale
    // whatever the record says, and the record's own comparison stays for everything else. The launch's
    // rotation is the configured one or the one the stitcher is given for it, the float at six digits. No
    // setting of the stitcher's own changes that: stitcher_launch_rotation_test holds what the stitcher is given.
    namespace st = hm::stitching;
    // The Hugin generation is stepped over by its length: the rotation is the field after it, not this one.
    const std::string hugin = "fixture-hugin\npost-stitch-rotate-degrees:91\n";
    const auto output_of = [&](double rotation) {
      const auto name = st::stitched_output_generation_id(hugin, rotation, 12050, 3258);
      return name.ok() ? *name : std::string();
    };
    const auto live_owner = st::current_live_stitched_output_owner_process();
    ok &= expect(live_owner.ok(), "The test process must have a live-output identity for the rotation rule");
    // What the rule does with the saved mask: keeps it, drops it by its record, or drops it by the saved
    // output's rotation, which is the drop it says the reason for.
    enum Verdict { kKept, kByRecord, kByOutput };
    const char* const musts[] = {
        "keep the saved mask",
        "drop the saved mask by its record and say no more",
        "drop the saved mask and say it is of another rotation",
    };
    // The stitcher's own group in the game's configuration: a rotation of 5 among its private or its typed
    // settings, and its own rotation key written null.
    const char* const kPrivate5 = "{private-properties: {post-stitch-rotate-degrees: 5}}";
    const char* const kTyped5 = "{properties: {post-stitch-rotate-degrees: 5}}";
    const char* const kNull = "{post_stitch_rotate_degrees: ~}";
    const char* const kBothNull = "{post-stitch-rotate-degrees: ~, post_stitch_rotate_degrees: ~}";
    struct Row {
      std::string name;
      const char* own; // the game's saved rotation, as YAML
      const char* record; // the launcher's record, or none
      std::string output; // the saved mask's output, or none
      const char* option; // a rotation given at launch, or none
      double launch; // the rotation the launch must resolve, and record where it drops the mask
      bool live; // a rotation is in progress in a running Play
      Verdict verdict;
      const char* group{nullptr}; // the game's own pipeline.hmstitcher, as YAML, or none
      // A rotation during Play retired the game's scoreboard corners: it holds no corners and the record of
      // that, which the publication of the turned output's mask leaves and the web's controls staging admits.
      bool retired{false};
    };
    std::vector<Row> rows = {
        // The record and the saved output are both of the launch's rotation.
        {"record-and-output-agree", "3", "3", output_of(3), nullptr, 3, false, kKept},
        // An unrotated game, which has no record, launched unrotated.
        {"unrotated-game", "~", nullptr, output_of(0), nullptr, 0, false, kKept},
        // A game that names no output yet is left to the record, which agrees.
        {"no-output-named", "3", "3", "", nullptr, 3, false, kKept},
        // So is a name that does not read as one.
        {"output-name-unread", "3", "3", output_of(5) + "damaged", nullptr, 3, false, kKept},
        // A rotation during Play left the mask of another output, and the record agrees with the launch.
        {"output-of-live-rotation", "3", "3", output_of(5), nullptr, 3, false, kByOutput},
        // A rotated output's mask without a record, in a game whose own rotation is none, launched unrotated.
        {"output-without-record", "~", nullptr, output_of(3), nullptr, 0, false, kByOutput},
        // A launch at the rotation an older record names, beside a mask of another output.
        {"output-beside-older-record", "3", "1.5", output_of(3), "1.5", 1.5, false, kByOutput},
        // An output turned by less than the record's tolerance is still another output.
        {"output-within-record-tolerance", "~", "0", output_of(5e-7), nullptr, 0, false, kByOutput},
        // So is one a single step of a double from the launch's: the comparison has no tolerance.
        {"output-one-step-from-launch", "3", "3", output_of(std::nextafter(3.0, 4.0)), nullptr, 3, false, kByOutput},
        // The stitcher is given the launch's rotation as a float: at 2.4999999 it makes the output of 2.5.
        {"launch-given-as-float", "2.4999999", "2.4999999", output_of(2.5), nullptr, 2.4999999, false, kKept},
        // And at six digits: at 12.345678 it makes the output of 12.3457.
        {"launch-given-at-six-digits", "12.345678", "12.345678", output_of(12.3457), nullptr, 12.345678, false, kKept},
        // The float comes first: 2.000005 is the float 2.00000501, so the output of 2.00001, where the six digits of
        // the number itself are 2.
        {"float-before-six-digits", "2.000005", "2.000005", output_of(2.00001), nullptr, 2.000005, false, kKept},
        // At such an angle an output of any other rotation is still stale.
        {"given-as-float-other-output", "2.4999999", "2.4999999", output_of(2.4), nullptr, 2.4999999, false, kByOutput},
        // An output named by the configured rotation itself, as the mask preflight names the launch's, stays.
        {"output-by-configured", "12.345678", "12.345678", output_of(12.345678), nullptr, 12.345678, false, kKept},
        // A rotation in progress owns its output: the launcher does not drop it for its rotation.
        {"live-rotation-in-progress", "3", "3", output_of(5), nullptr, 3, true, kKept},
        // The record's own comparison stays: a record of another rotation is stale beside an output that agrees.
        {"record-disagrees-output-agrees", "3", "1.5", output_of(3), nullptr, 3, false, kByRecord},
        // And it does not look for a rotation in progress: it drops that rotation's output with the saved one.
        {"record-disagrees-rotation-in-progress", "3", "1.5", output_of(5), nullptr, 3, true, kByRecord},
        // A rotation among the stitcher's own settings changes no decision: the stitcher is given the launch's
        // rotation after it, so each saved output is judged as it is without the setting.
        {"stitcher-setting-unrotated-launch", "~", nullptr, output_of(3), nullptr, 0, false, kByOutput, kPrivate5},
        {"stitcher-setting-rotated-launch", "3", "3", output_of(5), nullptr, 3, false, kByOutput, kTyped5},
        {"stitcher-setting-output-agrees", "3", "3", output_of(3), nullptr, 3, false, kKept, kPrivate5},
        {"stitcher-setting-names-the-output", "3", "3", output_of(5), nullptr, 3, false, kByOutput, kPrivate5},
        {"stitcher-setting-record-disagrees", "3", "1.5", output_of(3), nullptr, 3, false, kByRecord, kTyped5},
        // The stitcher's own rotation key, null, where it outranks the game's rotation. The launcher steps over
        // it to the game's rotation, and the mapping writes that rotation into the key: the application's parser
        // reads the stitcher's group alone and gave the stitcher none. So a saved output of the game's rotation
        // stays, and an unrotated one, which is what such a launch made before, is stale.
        {"null-stitcher-key", "3", "3", output_of(3), nullptr, 3, false, kKept, kNull},
        {"null-stitcher-key-both-spellings", "3", "3", output_of(3), nullptr, 3, false, kKept, kBothNull},
        {"null-stitcher-key-unrotated-output", "3", "3", output_of(0), nullptr, 3, false, kByOutput, kNull},
        // The game a web launch is staged from after a rotation during Play that retired the corners: its mask
        // is of the turned output, its own rotation is still none, and it holds the record of the retired
        // corners. A launch at the saved rotation, as from a page loaded again, drops the mask for its output
        // and the record with it, and the corners are asked for again.
        {"retired-corners-other-output", "~", nullptr, output_of(-3), nullptr, 0, false, kByOutput, nullptr, true},
        // Where the launch is of the mask's own output, nothing is dropped and the record stays with the game.
        {"retired-corners-own-output", "3", "3", output_of(3), nullptr, 3, false, kKept, nullptr, true},
    };
    for (const Row& row : rows) {
      const std::string game = "rotation-rule-" + row.name;
      const fs::path state = games / game / "_hockeymon";
      fs::create_directories(state);
      YAML::Node saved(YAML::NodeType::Map);
      saved["stitching"]["enabled"] = true;
      saved["stitching"]["post_stitch_rotate_degrees"] = YAML::Load(row.own);
      if (row.record)
        saved["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = YAML::Load(row.record);
      if (!row.output.empty())
        saved["rink"]["stitched_output_generation"] = row.output;
      saved["rink"]["scoreboard"]["perspective_polygon"] =
          row.retired ? YAML::Node(YAML::NodeType::Null) : YAML::Load("[[1, 2], [3, 4], [5, 6], [7, 8]]");
      if (row.retired)
        saved["rink"]["stitched_output_pending_scoreboard_polygon_invalidated"] = true;
      if (row.group)
        saved["pipeline"]["hmstitcher"] = YAML::Load(row.group);
      if (row.live && live_owner.ok()) {
        saved["rink"]["stitched_output_pending_generation"] = output_of(row.launch);
        saved["rink"]["stitched_output_pending_authorization_id"] = "rotation-rule";
        saved["rink"]["stitched_output_pending_owner_process"] = *live_owner;
      }
      std::ofstream(state / "config.yaml") << YAML::Dump(saved) << '\n';
      std::ofstream(state / "rink_mask_0.png") << "saved output mask";
      std::ofstream(state / "s.png") << "saved output still";
      const auto contents = [&] {
        std::ifstream file(state / "config.yaml", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
      };
      const auto native_polygon = [](const hm::Configurator& launch) {
        return hm::get_node(launch.config(), "pipeline.hmplaycropper.scoreboard-perspective-polygon").has_value();
      };
      hm::Configurator launch(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      absl::Status status = launch.configure();
      if (status.ok() && !launch.underlay_config("pipeline", stale_runtime_structure_path.string()))
        status = absl::InternalError("rotation rule fixture pipeline did not load");
      if (status.ok() && row.option)
        status = launch.apply_config_item("stitching.post_stitch_rotate_degrees", row.option);
      if (status.ok())
        status = launch.apply_supported_baseline_mappings();
      const auto rotation = hm::configurator_internal::effective_stitch_output_rotation(launch.config());
      const YAML::Node stitcher = launch.config()["pipeline"]["hmstitcher"];
      // A row's bag must have reached the launch with its rotation.
      const auto among_settings = [&] {
        for (const auto& bag : YAML::Load(row.group)) {
          if (bag.second.IsMap() && !stitcher[bag.first.Scalar()]["post-stitch-rotate-degrees"].IsDefined())
            return false;
        }
        return true;
      };
      // What the application's parser reads for the stitcher's rotation: the group's own key in either
      // spelling, stepping over a null, and no rotation without one (parse_hmstitcher_yaml). The bin is handed
      // that, so it has to be the rotation the launcher resolves.
      const auto parser_rotation = [&] {
        for (const char* key : {"post-stitch-rotate-degrees", "post_stitch_rotate_degrees"}) {
          if (stitcher[key].IsDefined() && !stitcher[key].IsNull())
            return stitcher[key].as<double>(-1000.0);
        }
        return 0.0;
      };
      // A game with corners gives them to the launch; one whose corners a rotation retired has none to give.
      const bool ready = status.ok() && rotation.ok() && *rotation == row.launch &&
          native_polygon(launch) == !row.retired && (row.live ? live_owner.ok() : true) &&
          (!row.group || among_settings()) && parser_rotation() == row.launch;
      const std::string before = contents();
      // The launcher says why it drops a mask its record did not find stale, on its standard output.
      std::ostringstream said;
      std::streambuf* const console = std::cout.rdbuf(said.rdbuf());
      if (status.ok())
        status = hm::ConfiguratorTestAccess::invalidate_rotation_dependent_cache(&launch);
      std::cout.rdbuf(console);
      const bool says = said.str().find(
                            "Dropping the saved rink mask: it is of another rotation of the stitched output than "
                            "this launch's\n") != std::string::npos;
      const std::string after_text = contents();
      const YAML::Node after = YAML::Load(after_text);
      const bool files = fs::exists(state / "rink_mask_0.png") && fs::exists(state / "s.png");
      const bool kept = after_text == before && files && native_polygon(launch) == !row.retired;
      const bool dropped = !after["rink"]["stitched_output_generation"] &&
          !after["rink"]["stitched_output_pending_generation"] &&
          !after["rink"]["stitched_output_pending_scoreboard_polygon_invalidated"] &&
          after["rink"]["scoreboard"]["perspective_polygon"].IsNull() && !native_polygon(launch) &&
          !fs::exists(state / "rink_mask_0.png") && !fs::exists(state / "s.png") &&
          after["stitching"]["generated_field_mask_post_stitch_rotate_degrees"].as<double>(-1000.0) == row.launch &&
          YAML::Dump(after["stitching"]["post_stitch_rotate_degrees"]) == YAML::Dump(YAML::Load(row.own));
      const bool decided = (row.verdict == kKept ? kept : dropped) && says == (row.verdict == kByOutput);
      if (!ready || !status.ok() || !decided)
        std::cerr << "rotation rule " << row.name << ": ready=" << ready << " status=" << status << " kept=" << kept
                  << " dropped=" << dropped << " says=" << says << "\nsaved game after:\n"
                  << after_text << '\n';
      const std::string verdict =
          std::string("The rotation rule must ") + musts[row.verdict] + " in the row " + row.name;
      ok &= expect(ready && status.ok() && decided, verdict.c_str());
    }
  }

  const fs::path canonical_null_game_dir = games / "mapping-canonical-null";
  fs::create_directories(canonical_null_game_dir);
  fs::create_directories(canonical_null_game_dir / "_hockeymon");
  YAML::Node native_width(YAML::NodeType::Map);
  native_width["hmstitcher"]["properties"]["max-output-width"] = 2048;
  native_width["hmstitcher"]["private-properties"]["max-output-width"] = 2048;
  native_width["hmstitcher"]["private-properties"]["max_output_width"] = 2048;
  native_width["hmstitcher"]["private-properties"]["stitch-max-output-width"] = 2048;
  native_width["hmstitcher"]["private-properties"]["stitch_max_output_width"] = 2048;
  std::ofstream(root / "mapping-native-width.yaml") << YAML::Dump(native_width) << '\n';
  YAML::Node canonical_null(YAML::NodeType::Map);
  canonical_null["stitching"]["max_output_width"] = YAML::Node(YAML::NodeType::Null);
  std::ofstream(canonical_null_game_dir / "_hockeymon/config.yaml") << YAML::Dump(canonical_null) << '\n';
  hm::Configurator mapping_canonical_null(
      "mapping-canonical-null", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_canonical_null_loaded = mapping_canonical_null.configure().ok() &&
      mapping_canonical_null.underlay_config("pipeline", (root / "mapping-native-width.yaml").string());
  const absl::Status mapping_canonical_null_status = mapping_canonical_null_loaded
      ? mapping_canonical_null.apply_supported_baseline_mappings()
      : absl::InternalError("mapping canonical-null fixture did not load");
  ok &= expect(
      mapping_canonical_null_status.ok() &&
          !mapping_canonical_null.config()["pipeline"]["hmstitcher"]["properties"]["max-output-width"].IsDefined() &&
          !mapping_canonical_null.config()["pipeline"]["hmstitcher"]["private-properties"]["max-output-width"]
               .IsDefined() &&
          !mapping_canonical_null.config()["pipeline"]["hmstitcher"]["private-properties"]["max_output_width"]
               .IsDefined() &&
          !mapping_canonical_null.config()["pipeline"]["hmstitcher"]["private-properties"]["stitch-max-output-width"]
               .IsDefined() &&
          !mapping_canonical_null.config()["pipeline"]["hmstitcher"]["private-properties"]["stitch_max_output_width"]
               .IsDefined(),
      "An explicit canonical null max stitched width must clear lower-ranked native caps");

  const fs::path private_only_width_game_dir = games / "mapping-private-only-width";
  fs::create_directories(private_only_width_game_dir);
  YAML::Node private_only_width(YAML::NodeType::Map);
  private_only_width["hmstitcher"]["private-properties"]["stitch_max_output_width"] = 1536;
  std::ofstream(root / "mapping-private-only-width.yaml") << YAML::Dump(private_only_width) << '\n';
  hm::Configurator mapping_private_only_width(
      "mapping-private-only-width", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_private_only_width_loaded = mapping_private_only_width.configure().ok() &&
      mapping_private_only_width.underlay_config("pipeline", (root / "mapping-private-only-width.yaml").string());
  const absl::Status mapping_private_only_width_status = mapping_private_only_width_loaded
      ? mapping_private_only_width.apply_supported_baseline_mappings()
      : absl::InternalError("mapping private-only-width fixture did not load");
  ok &= expect(
      mapping_private_only_width_status.ok() &&
          !mapping_private_only_width.config()["pipeline"]["hmstitcher"]["properties"]["max-output-width"]
               .IsDefined() &&
          mapping_private_only_width.config()["pipeline"]["hmstitcher"]["private-properties"]["stitch_max_output_width"]
                  .as<int>() == 1536,
      "Bundled baseline null max stitched width must not clear a private-only native cap");

  const fs::path private_width_public_null_game_dir = games / "mapping-private-width-public-null";
  fs::create_directories(private_width_public_null_game_dir);
  YAML::Node private_width_public_null(YAML::NodeType::Map);
  private_width_public_null["hmstitcher"]["properties"]["max-output-width"] = YAML::Node(YAML::NodeType::Null);
  private_width_public_null["hmstitcher"]["private-properties"]["stitch_max_output_width"] = 1536;
  const fs::path private_width_public_null_path = root / "mapping-private-width-public-null.yaml";
  std::ofstream(private_width_public_null_path) << YAML::Dump(private_width_public_null) << '\n';
  hm::Configurator mapping_private_width_public_null(
      "mapping-private-width-public-null", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_private_width_public_null_loaded = mapping_private_width_public_null.configure().ok() &&
      mapping_private_width_public_null.underlay_config("pipeline", private_width_public_null_path.string());
  const absl::Status mapping_private_width_public_null_status = mapping_private_width_public_null_loaded
      ? mapping_private_width_public_null.apply_supported_baseline_mappings()
      : absl::InternalError("mapping private-width/public-null fixture did not load");
  ok &= expect(
      mapping_private_width_public_null_status.ok() &&
          !mapping_private_width_public_null.config()["pipeline"]["hmstitcher"]["properties"]["max-output-width"]
               .IsDefined() &&
          mapping_private_width_public_null
                  .config()["pipeline"]["hmstitcher"]["private-properties"]["stitch_max_output_width"]
                  .as<int>() == 1536,
      "An unranked private max-width cap must remove a same-rank public null alias");

  const fs::path conflicting_private_width_game_dir = games / "mapping-conflicting-private-width";
  fs::create_directories(conflicting_private_width_game_dir);
  YAML::Node conflicting_private_width(YAML::NodeType::Map);
  conflicting_private_width["hmstitcher"]["private-properties"]["max-output-width"] = 1536;
  conflicting_private_width["hmstitcher"]["private-properties"]["stitch_max_output_width"] = 3072;
  const fs::path conflicting_private_width_path = root / "mapping-conflicting-private-width.yaml";
  std::ofstream(conflicting_private_width_path) << YAML::Dump(conflicting_private_width) << '\n';
  hm::Configurator mapping_conflicting_private_width(
      "mapping-conflicting-private-width", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_conflicting_private_width_loaded = mapping_conflicting_private_width.configure().ok() &&
      mapping_conflicting_private_width.underlay_config("pipeline", conflicting_private_width_path.string());
  const absl::Status mapping_conflicting_private_width_status = mapping_conflicting_private_width_loaded
      ? mapping_conflicting_private_width.apply_supported_baseline_mappings()
      : absl::InternalError("mapping conflicting-private-width fixture did not load");
  ok &= expect(
      mapping_conflicting_private_width_status.ok() &&
          mapping_conflicting_private_width.config()["pipeline"]["hmstitcher"]["private-properties"]["max-output-width"]
                  .as<int>() == 1536 &&
          !mapping_conflicting_private_width
               .config()["pipeline"]["hmstitcher"]["private-properties"]["stitch_max_output_width"]
               .IsDefined(),
      "Conflicting unranked private max-width aliases must normalize to the deterministic winner");

  const fs::path native_null_width_game_dir = games / "mapping-native-null-width";
  fs::create_directories(native_null_width_game_dir);
  YAML::Node native_null_width(YAML::NodeType::Map);
  native_null_width["hmstitcher"]["properties"]["max-output-width"] = YAML::Node(YAML::NodeType::Null);
  native_null_width["hmstitcher"]["private-properties"]["stitch_max_output_width"] = YAML::Node(YAML::NodeType::Null);
  const fs::path native_null_width_path = root / "mapping-native-null-width.yaml";
  std::ofstream(native_null_width_path) << YAML::Dump(native_null_width) << '\n';
  hm::Configurator mapping_native_null_width(
      "mapping-native-null-width", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_native_null_width_loaded = mapping_native_null_width.configure().ok() &&
      mapping_native_null_width.underlay_config("pipeline", native_null_width_path.string());
  const absl::Status mapping_native_null_width_status = mapping_native_null_width_loaded
      ? mapping_native_null_width.apply_supported_baseline_mappings()
      : absl::InternalError("mapping native-null-width fixture did not load");
  ok &= expect(
      mapping_native_null_width_status.ok() &&
          !mapping_native_null_width.config()["pipeline"]["hmstitcher"]["properties"]["max-output-width"].IsDefined() &&
          !mapping_native_null_width.config()["pipeline"]["hmstitcher"]["private-properties"]["stitch_max_output_width"]
               .IsDefined(),
      "Unranked null native max-width aliases must normalize to an absent GObject property");

  const fs::path ranked_width_game_dir = games / "mapping-ranked-max-width-alias";
  fs::create_directories(ranked_width_game_dir);
  fs::create_directories(ranked_width_game_dir / "_hockeymon");
  YAML::Node lower_ranked_canonical(YAML::NodeType::Map);
  lower_ranked_canonical["stitching"]["max_output_width"] = 1024;
  std::ofstream(ranked_width_game_dir / "_hockeymon/config.yaml") << YAML::Dump(lower_ranked_canonical) << '\n';
  hm::Configurator mapping_ranked_width(
      "mapping-ranked-max-width-alias", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_ranked_width_loaded = mapping_ranked_width.configure().ok() &&
      mapping_ranked_width.apply_config_item("pipeline.hmstitcher.properties.stitch_max_output_width", "3072").ok();
  const absl::Status mapping_ranked_width_status = mapping_ranked_width_loaded
      ? mapping_ranked_width.apply_supported_baseline_mappings()
      : absl::InternalError("mapping ranked-width fixture did not load");
  ok &= expect(
      mapping_ranked_width_status.ok() &&
          mapping_ranked_width.config()["pipeline"]["hmstitcher"]["properties"]["max-output-width"].as<int>() == 3072 &&
          !mapping_ranked_width.config()["pipeline"]["hmstitcher"]["properties"]["stitch_max_output_width"].IsDefined(),
      "A higher-ranked native max-width alias must beat a lower-ranked canonical value and normalize to max-output-width");

  const fs::path max_width_tie_game_dir = games / "mapping-max-width-tie";
  fs::create_directories(max_width_tie_game_dir);
  fs::create_directories(max_width_tie_game_dir / "_hockeymon");
  YAML::Node max_width_tie(YAML::NodeType::Map);
  max_width_tie["stitching"]["max_output_width"] = 4096;
  max_width_tie["pipeline"]["hmstitcher"]["properties"]["max-output-width"] = 2048;
  std::ofstream(max_width_tie_game_dir / "_hockeymon/config.yaml") << YAML::Dump(max_width_tie) << '\n';
  hm::Configurator mapping_max_width_tie(
      "mapping-max-width-tie", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status mapping_max_width_tie_status = mapping_max_width_tie.configure().ok()
      ? mapping_max_width_tie.apply_supported_baseline_mappings()
      : absl::InternalError("mapping max-width-tie fixture did not load");
  ok &= expect(
      mapping_max_width_tie_status.ok() &&
          mapping_max_width_tie.config()["pipeline"]["hmstitcher"]["properties"]["max-output-width"].as<int>() == 4096,
      "A same-ranked canonical max stitched width must match UI precedence and beat conflicting native aliases");

  const fs::path malformed_properties_game_dir = games / "mapping-malformed-properties";
  fs::create_directories(malformed_properties_game_dir);
  YAML::Node malformed_properties(YAML::NodeType::Map);
  malformed_properties["hmstitcher"]["properties"] = "not-a-map";
  std::ofstream(root / "mapping-malformed-properties.yaml") << YAML::Dump(malformed_properties) << '\n';
  hm::Configurator mapping_malformed_properties(
      "mapping-malformed-properties", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  // Baseline now owns native properties (high-bit-depth). Overlay the malformed
  // value so merging a valid higher layer cannot repair the fixture first.
  const bool mapping_malformed_properties_loaded = mapping_malformed_properties.configure().ok() &&
      mapping_malformed_properties.overlay_config("pipeline", (root / "mapping-malformed-properties.yaml").string());
  ok &= expect(
      mapping_malformed_properties_loaded &&
          mapping_malformed_properties.config()["pipeline"]["hmstitcher"]["properties"].IsScalar(),
      "Malformed-properties regression must reach validation with an invalid effective node");
  const absl::Status mapping_malformed_properties_status = mapping_malformed_properties_loaded
      ? mapping_malformed_properties.apply_supported_baseline_mappings()
      : absl::InternalError("mapping malformed-properties fixture did not load");
  ok &= expect(
      absl::IsInvalidArgument(mapping_malformed_properties_status),
      "A malformed native hmstitcher properties node must be rejected instead of replaced");

  const fs::path public_alias_game_dir = games / "mapping-public-max-width-alias";
  fs::create_directories(public_alias_game_dir);
  YAML::Node public_alias(YAML::NodeType::Map);
  public_alias["hmstitcher"]["properties"]["stitch_max_output_width"] = 3072;
  std::ofstream(root / "mapping-public-max-width-alias.yaml") << YAML::Dump(public_alias) << '\n';
  hm::Configurator mapping_public_alias(
      "mapping-public-max-width-alias", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_public_alias_loaded = mapping_public_alias.configure().ok() &&
      mapping_public_alias.underlay_config("pipeline", (root / "mapping-public-max-width-alias.yaml").string());
  const absl::Status mapping_public_alias_status = mapping_public_alias_loaded
      ? mapping_public_alias.apply_supported_baseline_mappings()
      : absl::InternalError("mapping public-alias fixture did not load");
  ok &= expect(
      mapping_public_alias_status.ok() &&
          mapping_public_alias.config()["pipeline"]["hmstitcher"]["properties"]["max-output-width"].as<int>() == 3072 &&
          !mapping_public_alias.config()["pipeline"]["hmstitcher"]["properties"]["stitch_max_output_width"].IsDefined(),
      "A public hmstitcher max-width alias must normalize to the typed GObject property");

  ok &= expect(
      mapping_canonical.apply_config_item("pipeline.hmstitcher.enable", "1").ok() &&
          mapping_canonical.apply_supported_baseline_mappings().ok() &&
          mapping_canonical.config()["pipeline"]["hmstitcher"]["enable"].as<int>() == 1 &&
          mapping_canonical.apply_config_item("stitching.enabled", "false").ok() &&
          mapping_canonical.apply_supported_baseline_mappings().ok() &&
          mapping_canonical.config()["pipeline"]["hmstitcher"]["enable"].as<int>() == 1,
      "A higher-ranked direct native value must win, and direct native must win a same-rank canonical tie");

  ok &= expect(
      mapping_canonical.apply_config_item("video_out.program_4k_interpolation", "cubic").ok() &&
          mapping_canonical.apply_config_item("pipeline.sink6.interpolation-method", "bilinear").ok() &&
          mapping_canonical.apply_supported_baseline_mappings().ok() &&
          mapping_canonical.config()["pipeline"]["sink6"]["interpolation-method"].as<int>() == 1,
      "A direct native Program 4K interpolation must win a same-rank canonical tie");

  fs::create_directories(games / "mapping-video-converter-cli");
  hm::Configurator mapping_video_converter_cli(
      "mapping-video-converter-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_video_converter_cli_loaded = mapping_video_converter_cli.configure().ok();
  const absl::Status video_converter_cli_canonical =
      mapping_video_converter_cli.apply_config_item("runtime.video_converter", "dsxvideoconvert");
  const absl::Status video_converter_cli_canonical_dashed =
      mapping_video_converter_cli.apply_config_item("runtime.video-converter", "dsxvideoconvert");
  const absl::Status video_converter_cli_native =
      mapping_video_converter_cli.apply_config_item("pipeline.application.video-converter", "dsxvideoconvert");
  const absl::Status video_converter_cli_native_underscored =
      mapping_video_converter_cli.apply_config_item("pipeline.application.video_converter", "dsxvideoconvert");
  ok &= expect(
      mapping_video_converter_cli_loaded && absl::IsInvalidArgument(video_converter_cli_canonical) &&
          absl::IsInvalidArgument(video_converter_cli_canonical_dashed) &&
          absl::IsInvalidArgument(video_converter_cli_native) &&
          absl::IsInvalidArgument(video_converter_cli_native_underscored),
      "Video converter selection must not be configurable through CLI-style options");

  const fs::path fixed_edge_same_rank_game_dir = games / "mapping-fixed-edge-same-rank";
  fs::create_directories(fixed_edge_same_rank_game_dir);
  fs::create_directories(fixed_edge_same_rank_game_dir / "_hockeymon");
  YAML::Node fixed_edge_same_rank(YAML::NodeType::Map);
  fixed_edge_same_rank["rink"]["camera"]["fixed_edge_rotation_angle"].push_back(21.0);
  fixed_edge_same_rank["rink"]["camera"]["fixed_edge_rotation_angle"].push_back(22.0);
  fixed_edge_same_rank["pipeline"]["hmplaycropper"]["fixed-edge-rotation-angle"] = 12.0;
  fixed_edge_same_rank["pipeline"]["ds-playtracker"]["fixed-edge-rotation-angle"] = 13.0;
  std::ofstream(fixed_edge_same_rank_game_dir / "_hockeymon/config.yaml") << YAML::Dump(fixed_edge_same_rank) << '\n';
  hm::Configurator mapping_fixed_edge_same_rank(
      "mapping-fixed-edge-same-rank", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_fixed_edge_same_rank_loaded = mapping_fixed_edge_same_rank.configure().ok() &&
      mapping_fixed_edge_same_rank.underlay_config("pipeline", mapping_structure_path.string());
  const absl::Status mapping_fixed_edge_same_rank_status = mapping_fixed_edge_same_rank_loaded
      ? mapping_fixed_edge_same_rank.apply_supported_baseline_mappings()
      : absl::InternalError("fixed-edge same-rank fixture did not load");
  const YAML::Node mapped_fixed_edge_same_rank = mapping_fixed_edge_same_rank.config()["pipeline"];
  ok &= expect(
      mapping_fixed_edge_same_rank_status.ok() &&
          mapped_fixed_edge_same_rank["hmplaycropper"]["fixed-edge-rotation-angle"].as<double>() == 12.0 &&
          !mapped_fixed_edge_same_rank["hmplaycropper"]["fixed-edge-rotation-angle-left"].IsDefined() &&
          !mapped_fixed_edge_same_rank["hmplaycropper"]["fixed-edge-rotation-angle-right"].IsDefined() &&
          mapped_fixed_edge_same_rank["ds-playtracker"]["fixed-edge-rotation-angle"].as<double>() == 13.0 &&
          !mapped_fixed_edge_same_rank["ds-playtracker"]["fixed-edge-rotation-angle-left"].IsDefined() &&
          !mapped_fixed_edge_same_rank["ds-playtracker"]["fixed-edge-rotation-angle-right"].IsDefined(),
      "A same-rank direct native fixed-edge angle must own both sides over a canonical array");

  user_overlay["rink"]["camera"]["fixed_edge_rotation_angle"].push_back(31.0);
  user_overlay["rink"]["camera"]["fixed_edge_rotation_angle"].push_back(32.0);
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';
  const fs::path fixed_edge_higher_native_game_dir = games / "mapping-fixed-edge-higher-native";
  fs::create_directories(fixed_edge_higher_native_game_dir);
  fs::create_directories(fixed_edge_higher_native_game_dir / "_hockeymon");
  YAML::Node fixed_edge_higher_native(YAML::NodeType::Map);
  fixed_edge_higher_native["pipeline"]["hmplaycropper"]["fixed-edge-rotation-angle"] = 14.0;
  fixed_edge_higher_native["pipeline"]["ds-playtracker"]["fixed-edge-rotation-angle"] = 15.0;
  std::ofstream(fixed_edge_higher_native_game_dir / "_hockeymon/config.yaml")
      << YAML::Dump(fixed_edge_higher_native) << '\n';
  hm::Configurator mapping_fixed_edge_higher_native(
      "mapping-fixed-edge-higher-native", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_fixed_edge_higher_native_loaded = mapping_fixed_edge_higher_native.configure().ok() &&
      mapping_fixed_edge_higher_native.underlay_config("pipeline", mapping_structure_path.string());
  const absl::Status mapping_fixed_edge_higher_native_status = mapping_fixed_edge_higher_native_loaded
      ? mapping_fixed_edge_higher_native.apply_supported_baseline_mappings()
      : absl::InternalError("fixed-edge higher-native fixture did not load");
  const YAML::Node mapped_fixed_edge_higher_native = mapping_fixed_edge_higher_native.config()["pipeline"];
  ok &= expect(
      mapping_fixed_edge_higher_native_status.ok() &&
          mapped_fixed_edge_higher_native["hmplaycropper"]["fixed-edge-rotation-angle"].as<double>() == 14.0 &&
          !mapped_fixed_edge_higher_native["hmplaycropper"]["fixed-edge-rotation-angle-left"].IsDefined() &&
          !mapped_fixed_edge_higher_native["hmplaycropper"]["fixed-edge-rotation-angle-right"].IsDefined() &&
          mapped_fixed_edge_higher_native["ds-playtracker"]["fixed-edge-rotation-angle"].as<double>() == 15.0 &&
          !mapped_fixed_edge_higher_native["ds-playtracker"]["fixed-edge-rotation-angle-left"].IsDefined() &&
          !mapped_fixed_edge_higher_native["ds-playtracker"]["fixed-edge-rotation-angle-right"].IsDefined(),
      "A higher-ranked direct native fixed-edge angle must own both sides over a lower canonical array");
  user_overlay["rink"]["camera"].remove("fixed_edge_rotation_angle");
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

  const fs::path native_game_dir = games / "mapping-native-precedence";
  fs::create_directories(native_game_dir);
  fs::create_directories(native_game_dir / "_hockeymon");
  YAML::Node native_game_override(YAML::NodeType::Map);
  native_game_override["pipeline"]["hmstitcher"]["enable"] = 1;
  std::ofstream(native_game_dir / "_hockeymon/config.yaml") << YAML::Dump(native_game_override) << '\n';
  hm::Configurator mapping_native_precedence(
      "mapping-native-precedence", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_native_precedence_loaded = mapping_native_precedence.configure().ok() &&
      mapping_native_precedence.underlay_config("pipeline", mapping_structure_path.string()) &&
      mapping_native_precedence.apply_config_item("stitching.enabled", "false").ok();
  const absl::Status mapping_native_precedence_status = mapping_native_precedence_loaded
      ? mapping_native_precedence.apply_supported_baseline_mappings()
      : absl::InternalError("mapping native precedence fixture did not load");
  ok &= expect(
      mapping_native_precedence_status.ok() &&
          mapping_native_precedence.config()["pipeline"]["hmstitcher"]["enable"].as<int>() == 0,
      "A higher-ranked canonical CLI value must replace a lower-ranked direct native game value");

  fs::create_directories(games / "mapping-plot-or");
  hm::Configurator mapping_plot_or("mapping-plot-or", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_plot_or_loaded = mapping_plot_or.configure().ok() &&
      mapping_plot_or.underlay_config("pipeline", mapping_structure_path.string()) &&
      mapping_plot_or.apply_config_item("plot.debug_play_tracker", "false").ok() &&
      mapping_plot_or.apply_config_item("plot.plot_moving_boxes", "true").ok() &&
      mapping_plot_or.apply_config_item("plot.plot_individual_player_tracking", "false").ok();
  const absl::Status mapping_plot_or_status = mapping_plot_or_loaded
      ? mapping_plot_or.apply_supported_baseline_mappings()
      : absl::InternalError("plot OR mapping fixture did not load");
  ok &= expect(
      mapping_plot_or_status.ok() && mapping_plot_or.config()["pipeline"]["ds-playtracker"]["draw"].as<int>() == 1 &&
          mapping_plot_or.config()["pipeline"]["hmplaycropper"]["plot-play-tracking"].as<int>() == 1 &&
          mapping_plot_or.config()["pipeline"]["hmplaycropper"]["plot-player-tracking"].as<int>() == 0,
      "Moving-box plotting must enable its native producer and consumer without enabling player tracking");

  fs::create_directories(games / "mapping-plot-native-precedence");
  hm::Configurator mapping_plot_native_precedence(
      "mapping-plot-native-precedence", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_plot_native_precedence_loaded = mapping_plot_native_precedence.configure().ok() &&
      mapping_plot_native_precedence.underlay_config("pipeline", mapping_structure_path.string()) &&
      mapping_plot_native_precedence.apply_config_item("plot.debug_play_tracker", "true").ok() &&
      mapping_plot_native_precedence.apply_config_item("pipeline.ds-playtracker.draw", "0").ok() &&
      mapping_plot_native_precedence.apply_config_item("pipeline.hmplaycropper.plot-play-tracking", "0").ok();
  const absl::Status mapping_plot_native_precedence_status = mapping_plot_native_precedence_loaded
      ? mapping_plot_native_precedence.apply_supported_baseline_mappings()
      : absl::InternalError("plot native-precedence fixture did not load");
  ok &= expect(
      mapping_plot_native_precedence_status.ok() &&
          mapping_plot_native_precedence.config()["pipeline"]["ds-playtracker"]["draw"].as<int>() == 0 &&
          mapping_plot_native_precedence.config()["pipeline"]["hmplaycropper"]["plot-play-tracking"].as<int>() == 0 &&
          mapping_plot_native_precedence.config()["pipeline"]["hmplaycropper"]["plot-player-tracking"].as<int>() == 1,
      "Direct native plot values must win same-rank ties while other derived debug properties remain enabled");

  const fs::path disabled_stitching_game_dir = games / "disabled-stitching";
  fs::create_directories(disabled_stitching_game_dir);
  fs::create_directories(disabled_stitching_game_dir / "_hockeymon");
  YAML::Node disabled_stitching_game(YAML::NodeType::Map);
  disabled_stitching_game["stitching"]["enabled"] = false;
  disabled_stitching_game["game"]["videos"]["left"].push_back("missing-left.mp4");
  disabled_stitching_game["game"]["videos"]["right"].push_back("missing-right.mp4");
  std::ofstream(disabled_stitching_game_dir / "_hockeymon/config.yaml") << YAML::Dump(disabled_stitching_game) << '\n';
  std::ofstream(disabled_stitching_game_dir / "_hockeymon/seam_file.png") << "must remain untouched\n";
  const fs::path disabled_stitching_pipeline_path = root / "disabled-stitching-pipeline.yaml";
  std::ofstream(disabled_stitching_pipeline_path) << "application:\n  complete-configuration: 1\n"
                                                  << "hmstitcher: {}\n"
                                                  << "hmplaycropper: {}\n"
                                                  << "streammux: {}\n"
                                                  << "source0:\n"
                                                  << "  enable: 1\n"
                                                  << "  type: 2\n"
                                                  << "  uri: file:///missing-runtime-sized-input.mp4\n"
                                                  << "  source-id: 0\n";
  hm::Configurator disabled_stitching(
      "disabled-stitching", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool disabled_stitching_loaded = disabled_stitching.configure().ok() &&
      disabled_stitching.underlay_config("pipeline", disabled_stitching_pipeline_path.string());
  const absl::Status disabled_stitching_status = disabled_stitching_loaded
      ? disabled_stitching.complete_configuration(
            /*force=*/true,
            /*clean_stitching_artifacts=*/false,
            /*clean_stitching_from_control_points=*/false,
            /*clean_expected_invalidation_id=*/{},
            /*show_render_sink=*/false,
            /*show_render_scale=*/-1.0,
            disabled_stitching_pipeline_path.parent_path())
      : absl::InternalError("disabled stitching fixture did not load");
  ok &= expect(
      disabled_stitching_status.ok() &&
          disabled_stitching.config()["pipeline"]["hmstitcher"]["enable"].as<int>() == 0 &&
          !disabled_stitching.config()["pipeline"]["hmplaycropper"]["output-width"].IsDefined() &&
          !disabled_stitching.config()["pipeline"]["hmplaycropper"]["output-height"].IsDefined() &&
          fs::is_regular_file(disabled_stitching_game_dir / "_hockeymon/seam_file.png"),
      "stitching.enabled=false must skip runtime discovery and preserve negotiated source dimensions");

  hm::Configurator disabled_stitching_clean(
      "disabled-stitching", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool disabled_stitching_clean_loaded = disabled_stitching_clean.configure().ok() &&
      disabled_stitching_clean.underlay_config("pipeline", disabled_stitching_pipeline_path.string());
  const absl::Status disabled_stitching_clean_status = disabled_stitching_clean_loaded
      ? disabled_stitching_clean.complete_configuration(
            /*force=*/true,
            /*clean_stitching_artifacts=*/true,
            /*clean_stitching_from_control_points=*/false,
            /*clean_expected_invalidation_id=*/{},
            /*show_render_sink=*/false,
            /*show_render_scale=*/-1.0,
            disabled_stitching_pipeline_path.parent_path())
      : absl::InternalError("disabled stitching clean fixture did not load");
  ok &= expect(
      !disabled_stitching_clean_status.ok() &&
          fs::is_regular_file(disabled_stitching_game_dir / "_hockeymon/seam_file.png"),
      "stitching.enabled=false must not own direct clean-only artifact cleanup");

  const fs::path canonical_clean_game_dir = games / "canonical-clean-stitching";
  fs::create_directories(canonical_clean_game_dir);
  fs::create_directories(canonical_clean_game_dir / "_hockeymon");
  std::ofstream(canonical_clean_game_dir / "_hockeymon/seam_file.png") << "must be cleaned\n";
  const fs::path canonical_clean_pipeline_path = root / "canonical-clean-stitching-pipeline.yaml";
  std::ofstream(canonical_clean_pipeline_path) << "application:\n  complete-configuration: 1\n"
                                               << "hmstitcher: {}\n";
  hm::Configurator canonical_clean_stitching(
      "canonical-clean-stitching", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool canonical_clean_stitching_loaded = canonical_clean_stitching.configure().ok() &&
      canonical_clean_stitching.underlay_config("pipeline", canonical_clean_pipeline_path.string());
  const absl::Status canonical_clean_stitching_status = canonical_clean_stitching_loaded
      ? canonical_clean_stitching.complete_configuration(
            /*force=*/true,
            /*clean_stitching_artifacts=*/true,
            /*clean_stitching_from_control_points=*/false,
            /*clean_expected_invalidation_id=*/{},
            /*show_render_sink=*/false,
            /*show_render_scale=*/-1.0,
            canonical_clean_pipeline_path.parent_path())
      : absl::InternalError("canonical clean stitching fixture did not load");
  ok &= expect(
      canonical_clean_stitching_status.code() == absl::StatusCode::kCancelled &&
          !fs::exists(canonical_clean_game_dir / "_hockeymon/seam_file.png"),
      "canonical stitching.enabled=true must own direct clean-only artifact cleanup");

  const fs::path selected_clean_game_dir = games / "selected-clean-stitching";
  fs::create_directories(selected_clean_game_dir);
  fs::create_directories(selected_clean_game_dir / "_hockeymon");
  auto selected_clean_fixture = player_selection_fixture(selected_clean_game_dir, 1, 3.0);
  if (!expect(selected_clean_fixture.ok(), "selected clean fixture must bind synchronized source identities"))
    return 1;
  const std::string clean_fingerprint =
      (*selected_clean_fixture)["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>();
  (*selected_clean_fixture)["stitching"]["calibration_frame_inputs_fingerprint"] = clean_fingerprint;
  std::ofstream(selected_clean_game_dir / "_hockeymon/config.yaml") << YAML::Dump(*selected_clean_fixture) << '\n';
  for (const char* artifact : {"left.png", "right.png", "seam_file.png"})
    std::ofstream(selected_clean_game_dir / artifact) << "selected clean fixture\n";
  hm::Configurator selected_clean_stitching(
      "selected-clean-stitching", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool selected_clean_loaded = selected_clean_stitching.configure().ok() &&
      selected_clean_stitching.underlay_config("pipeline", canonical_clean_pipeline_path.string());
  const absl::Status selected_clean_status = selected_clean_loaded
      ? selected_clean_stitching.complete_configuration(true, true, false, {}, false, -1.0, root)
      : absl::InternalError("selected clean fixture did not load");
  const YAML::Node selected_clean_saved = YAML::LoadFile((selected_clean_game_dir / "_hockeymon/config.yaml").string());
  ok &= expect(
      absl::IsCancelled(selected_clean_status) && !fs::exists(selected_clean_game_dir / "_hockeymon/seam_file.png") &&
          fs::exists(selected_clean_game_dir / "left.png") && fs::exists(selected_clean_game_dir / "right.png") &&
          selected_clean_saved["game"]["stitching"]["frame_offsets"]["left"].as<double>(-1) == 3.0 &&
          selected_clean_stitching.config()["game"]["stitching"]["frame_offsets"]["left"].as<double>(-1) == 3.0 &&
          selected_clean_saved["stitching"]["calibration_frame_inputs_fingerprint"].as<std::string>("") ==
              clean_fingerprint &&
          hm::stitching::validate_player_frame_selection_sources(selected_clean_saved).ok(),
      "Explicit clean must preserve selected inputs and synchronization in the saved and in-memory configuration");

  const fs::path zero_sample_span_game_dir = games / "zero-sample-span";
  fs::create_directories(zero_sample_span_game_dir);
  fs::create_directories(zero_sample_span_game_dir / "_hockeymon");
  YAML::Node zero_sample_span_game(YAML::NodeType::Map);
  zero_sample_span_game["stitching"]["stitch_frame_time"] = "00:00:00";
  std::ofstream(zero_sample_span_game_dir / "_hockeymon/config.yaml") << YAML::Dump(zero_sample_span_game) << '\n';
  const fs::path zero_sample_span_pipeline_path = root / "zero-sample-span-pipeline.yaml";
  std::ofstream(zero_sample_span_pipeline_path) << "application:\n"
                                                << "  complete-configuration: 1\n"
                                                << "hmstitcher:\n"
                                                << "  enable: 1\n"
                                                << "  one-pass-mode: 1\n"
                                                << "  calibration-sample-span-ns: 120000000000\n"
                                                << "  calibration_sample_span_ns: 120000000000\n"
                                                << "  private-properties:\n"
                                                << "    calibration-sample-span-ns: 120000000000\n"
                                                << "    calibration_sample_span_ns: 120000000000\n"
                                                << "hmplaycropper: {}\n"
                                                << "streammux: {}\n"
                                                << "source0:\n"
                                                << "  enable: 1\n"
                                                << "  type: 5\n"
                                                << "  source-id: 0\n"
                                                << "  camera-width: 1920\n"
                                                << "  camera-height: 1080\n"
                                                << "source1:\n"
                                                << "  enable: 1\n"
                                                << "  type: 5\n"
                                                << "  source-id: 1\n"
                                                << "  camera-width: 1920\n"
                                                << "  camera-height: 1080\n";
  hm::Configurator zero_sample_span("zero-sample-span", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool zero_sample_span_loaded = zero_sample_span.configure().ok() &&
      zero_sample_span.underlay_config("pipeline", zero_sample_span_pipeline_path.string());
  const absl::Status zero_sample_span_status = zero_sample_span_loaded
      ? zero_sample_span.complete_configuration(
            /*force=*/false,
            /*clean_stitching_artifacts=*/false,
            /*clean_stitching_from_control_points=*/false,
            /*clean_expected_invalidation_id=*/{},
            /*show_render_sink=*/false,
            /*show_render_scale=*/-1.0,
            zero_sample_span_pipeline_path.parent_path())
      : absl::InternalError("zero sample-span fixture did not load");
  const YAML::Node zero_sample_stitcher = zero_sample_span.config()["pipeline"]["hmstitcher"];
  ok &= expect(
      zero_sample_span_status.ok() && !zero_sample_stitcher["calibration-sample-span-ns"].IsDefined() &&
          !zero_sample_stitcher["calibration_sample_span_ns"].IsDefined() &&
          !zero_sample_stitcher["private-properties"]["calibration-sample-span-ns"].IsDefined() &&
          !zero_sample_stitcher["private-properties"]["calibration_sample_span_ns"].IsDefined(),
      "Zero stitch-frame calibration must remove all sample-span aliases so startup captures the first pairs");

  const fs::path clear_game_dir = games / "mapping-explicit-clear";
  fs::create_directories(clear_game_dir);
  fs::create_directories(clear_game_dir / "_hockeymon");
  YAML::Node explicit_clears(YAML::NodeType::Map);
  explicit_clears["video_out"]["bit_rate"] = YAML::Node(YAML::NodeType::Null);
  explicit_clears["video_out"]["output_video_path"] = YAML::Node(YAML::NodeType::Null);
  explicit_clears["video_out"]["output_width"] = "auto";
  explicit_clears["video_out"]["output_height"] = YAML::Node(YAML::NodeType::Null);
  explicit_clears["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  std::ofstream(clear_game_dir / "_hockeymon/config.yaml") << YAML::Dump(explicit_clears) << '\n';
  hm::Configurator mapping_explicit_clear(
      "mapping-explicit-clear", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const bool mapping_explicit_clear_loaded = mapping_explicit_clear.configure().ok() &&
      mapping_explicit_clear.underlay_config("pipeline", structural_custom_path.string());
  const absl::Status mapping_explicit_clear_status = mapping_explicit_clear_loaded
      ? mapping_explicit_clear.apply_supported_baseline_mappings()
      : absl::InternalError("mapping explicit clear fixture did not load");
  const YAML::Node mapped_clear = mapping_explicit_clear.config()["pipeline"];
  ok &= expect(
      mapping_explicit_clear_status.ok() && !mapped_clear["sink0"]["output-file"].IsDefined() &&
          !mapped_clear["sink0"]["bitrate"].IsDefined() && !mapped_clear["sink0"]["width"].IsDefined() &&
          !mapped_clear["sink0"]["height"].IsDefined() &&
          !mapped_clear["hmplaycropper"]["scoreboard-perspective-polygon"].IsDefined(),
      "Explicit canonical null/auto values must clear lower-ranked native output and scoreboard fields");

  const fs::path no_home_games = root / "no-home-games";
  const fs::path no_home_output = root / "no-home-output";
  fs::create_directories(no_home_games / "explicit-roots");
  fs::create_directories(no_home_games / "explicit-roots" / "_hockeymon");
  std::ofstream(no_home_games / "explicit-roots" / "_hockeymon/config.yaml")
      << "pipeline:\n  private-without-home: yes\n";
  ::unsetenv("HOME");
  ::setenv("HM_GAME_DIR", no_home_games.c_str(), 1);
  ::setenv("HM_OUTPUT_WORK_DIR", no_home_output.c_str(), 1);
  const auto no_home_overlay = hm::user_config::load_or_create();
  hm::Configurator no_home_configurator("explicit-roots", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto no_home_config = no_home_configurator.load_config();
  const auto no_home_game_root = no_home_overlay.ok() ? hm::user_config::game_root(*no_home_overlay)
                                                      : absl::StatusOr<fs::path>(no_home_overlay.status());
  const auto no_home_output_root = no_home_overlay.ok() ? hm::user_config::output_root(*no_home_overlay)
                                                        : absl::StatusOr<fs::path>(no_home_overlay.status());
  ok &= expect(
      no_home_overlay.ok() && no_home_overlay->IsMap() && no_home_overlay->size() == 0 && no_home_config.ok() &&
          (*no_home_config)["pipeline"]["baseline-only"].as<std::string>() == "yes" &&
          (*no_home_config)["pipeline"]["private-without-home"].as<std::string>() == "yes" && no_home_game_root.ok() &&
          *no_home_game_root == no_home_games && no_home_output_root.ok() && *no_home_output_root == no_home_output,
      "Explicit game/output roots must keep configuration usable when HOME is unset");
  ::setenv("HOME", test_home.c_str(), 1);
  ::unsetenv("HM_OUTPUT_WORK_DIR");
  ::setenv("HM_GAME_DIR", games.c_str(), 1);

  const fs::path layered_game = games / "layered";
  fs::create_directories(layered_game);
  fs::create_directories(layered_game / "_hockeymon");
  std::ofstream(layered_game / "_hockeymon/config.yaml") << "pipeline:\n  layered-value: private\n  private-only: yes\n"
                                                            "hstream_ui: {stitching_calibration: {frame_count: 4}}\n";
  hm::Configurator layered("layered", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto layered_config = layered.load_config();
  ok &= expect(
      layered_config.ok() && (*layered_config)["pipeline"]["layered-value"].as<std::string>() == "private" &&
          (*layered_config)["pipeline"]["baseline-only"].as<std::string>() == "yes" &&
          (*layered_config)["pipeline"]["user-only"].as<std::string>() == "yes" &&
          (*layered_config)["pipeline"]["private-only"].as<std::string>() == "yes" &&
          (*layered_config)["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:08" &&
          !hm::get_node(layered.game_private_config(), "stitching.stitch_frame_time").has_value() &&
          !fs::exists(layered_game / "_hockeymon/.hstream-stitch.lock"),
      "Config precedence must be baseline, then user overlay, then game-private YAML without artifact recovery for "
      "an ordinary config");
  const fs::path defaults_path = test_home / ".config/hstream-ui/defaults.yaml";
  fs::create_directories(defaults_path.parent_path());
  std::ofstream(defaults_path) << "pipeline: {layered-value: defaults, defaults-only: yes}\n"
                                  "stitching: {stitch_frame_time: '00:00:09', calibration_frame_count: 6}\n";
  hm::Configurator with_defaults("layered", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto default_config = with_defaults.load_config();
  ok &= expect(
      default_config.ok() && (*default_config)["pipeline"]["layered-value"].as<std::string>() == "private" &&
          (*default_config)["pipeline"]["defaults-only"].as<std::string>() == "yes" &&
          (*default_config)["stitching"]["calibration_frame_count"].as<int>() == 4 &&
          !hm::get_node(with_defaults.game_private_config(), "stitching.calibration_frame_count").has_value() &&
          (*default_config)["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:09",
      "UI defaults must overlay baseline below game-private configuration");
  YAML::Node frozen_user;
  frozen_user["schema"] = 1;
  frozen_user["source_path"] = defaults_path.string();
  frozen_user["values"] = hm::user_config::load_snapshot()->values;
  const fs::path frozen_user_path = root / "frozen-user.yaml";
  std::ofstream(frozen_user_path) << frozen_user;
  std::ofstream(defaults_path) << "stitching: {stitch_frame_time: '00:00:43'}\n";
  ::setenv("HSTREAM_USER_CONFIG_SNAPSHOT", frozen_user_path.c_str(), 1);
  hm::Configurator frozen_defaults("layered", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto frozen_config = frozen_defaults.load_config();
  ok &= expect(
      frozen_config.ok() && (*frozen_config)["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:09" &&
          (*frozen_config)["pipeline"]["defaults-only"].as<std::string>() == "yes",
      "NVIDIA CLI and exporter configuration must use frozen user tuning after live Defaults change");
  ::unsetenv("HSTREAM_USER_CONFIG_SNAPSHOT");
  std::ofstream(defaults_path) << "not: [valid\n";
  hm::Configurator invalid_defaults("layered", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  ok &= expect(!invalid_defaults.load_config().ok(), "Malformed defaults must fail instead of silently falling back");
  std::ofstream(defaults_path) << "{}\n";
  hm::Configurator reset_defaults("layered", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto reset_config = reset_defaults.load_config();
  ok &= expect(
      reset_config.ok() && (*reset_config)["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:07",
      "Empty defaults must restore baseline tuning, not legacy tuning");
  std::ofstream(defaults_path).close();
  hm::Configurator empty_defaults("layered", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  ok &= expect(empty_defaults.load_config().ok(), "An empty defaults file must be an empty overlay");
  fs::remove(defaults_path);
  ::unsetenv("HM_GAME_DIR");
  ok &= expect(
      hm::Configurator::get_game_dir("layered") == games / "layered",
      "The user overlay game-root must replace the HOME/Videos default when no environment override is present");

  const fs::path snapshot_root_a = root / "snapshot-root-a";
  const fs::path snapshot_root_b = root / "snapshot-root-b";
  fs::create_directories(snapshot_root_a / "snapshot-game");
  fs::create_directories(snapshot_root_a / "snapshot-game" / "_hockeymon");
  fs::create_directories(snapshot_root_b / "snapshot-game");
  fs::create_directories(snapshot_root_b / "snapshot-game" / "_hockeymon");
  std::ofstream(snapshot_root_a / "snapshot-game" / "_hockeymon/config.yaml") << "pipeline:\n  snapshot-origin: a\n";
  user_overlay[hm::user_config::kPathsKey][hm::user_config::kGameRootKey] = snapshot_root_a.string();
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';
  hm::Configurator snapshot_configurator("snapshot-game", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto snapshot_loaded = snapshot_configurator.load_config();
  user_overlay[hm::user_config::kPathsKey][hm::user_config::kGameRootKey] = snapshot_root_b.string();
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';
  YAML::Node snapshot_save(YAML::NodeType::Map);
  snapshot_save["pipeline"]["snapshot-save"] = true;
  const absl::Status snapshot_save_status = snapshot_configurator.save_private_config(snapshot_save);
  auto snapshot_a_config =
      hm::stitching::load_game_config_file(snapshot_root_a / "snapshot-game" / "_hockeymon/config.yaml");
  auto snapshot_b_config =
      hm::stitching::load_game_config_file(snapshot_root_b / "snapshot-game" / "_hockeymon/config.yaml");
  ok &= expect(
      snapshot_loaded.ok() && (*snapshot_loaded)["pipeline"]["snapshot-origin"].as<std::string>() == "a" &&
          snapshot_save_status.ok() && snapshot_a_config.ok() && snapshot_a_config->has_value() &&
          (**snapshot_a_config)["pipeline"]["snapshot-save"].as<bool>() && snapshot_b_config.ok() &&
          !snapshot_b_config->has_value(),
      "Each Configurator must use one game-root snapshot for private-config load, lock, merge, and save");

  user_overlay[hm::user_config::kPathsKey][hm::user_config::kGameRootKey] = games.string();
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';
  ::setenv("HM_GAME_DIR", games.c_str(), 1);

  const fs::path canvas_cache_game = games / "canvas-cache-save";
  fs::create_directories(canvas_cache_game);
  fs::create_directories(canvas_cache_game / "_hockeymon");
  std::ofstream(canvas_cache_game / "_hockeymon/config.yaml") << "generation: old\n";
  std::ofstream(canvas_cache_game / "_hockeymon/rink_mask_0.png") << "old-mask\n";
  std::ofstream(canvas_cache_game / "_hockeymon/s.png") << "old-stitched-snapshot\n";
  hm::Configurator canvas_cache_configurator(
      "canvas-cache-save", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto canvas_cache_loaded = canvas_cache_configurator.load_config();
  YAML::Node canvas_cache_desired(YAML::NodeType::Map);
  canvas_cache_desired["generation"] = "new";
  const absl::Status canvas_cache_saved = canvas_cache_loaded.ok()
      ? canvas_cache_configurator.save_private_config(
            canvas_cache_desired, /*expected_invalidation_id=*/{}, /*remove_canvas_artifacts=*/true)
      : canvas_cache_loaded.status();
  ok &= expect(
      canvas_cache_saved.ok() && !fs::exists(canvas_cache_game / "_hockeymon/rink_mask_0.png") &&
          !fs::exists(canvas_cache_game / "_hockeymon/s.png") &&
          YAML::LoadFile((canvas_cache_game / "_hockeymon/config.yaml").string())["generation"].as<std::string>() ==
              "new",
      "Configurator canvas invalidation must transactionally remove rink masks and the stitched snapshot");

  const fs::path tracker_base_path = root / "custom-playtracker.yaml";
  std::ofstream(tracker_base_path) << R"(play-tracker:
  preserve-custom-root: true
  no-wide-start: false
  live-boxes:
    - name: current_roi
    - name: current_roi_aspect
      sticky-translation-gaussian-mult: 9.5
)";
  const fs::path incomplete_pipeline = root / "incomplete-pipeline.yaml";
  std::ofstream(incomplete_pipeline) << "application:\n"
                                     << "  complete-configuration: 0\n"
                                     << "ds-playtracker:\n"
                                     << "  enable: 1\n"
                                     << "  config-file: " << tracker_base_path.string() << "\n";
  const fs::path incomplete_game_dir = games / "materialize-incomplete";
  fs::create_directories(incomplete_game_dir);
  fs::create_directories(incomplete_game_dir / "_hockeymon");
  const fs::path runtime_root = root / "runtime";
  fs::create_directories(runtime_root);
  ::setenv("XDG_RUNTIME_DIR", runtime_root.c_str(), 1);
  if (bundled_baseline.ok()) {
    const fs::path structural_tracker_dir = root / "structural-tracker-config";
    fs::create_directories(structural_tracker_dir);
    std::ofstream(structural_tracker_dir / "play_tracker_config.yaml") << R"(play-tracker:
  structural-owner: true
  live-boxes:
    - name: current_roi
    - name: current_roi_aspect
)";
    const fs::path collision_game_dir = games / "tracker-structural-path-collision";
    fs::create_directories(collision_game_dir);
    std::ofstream(collision_game_dir / "play_tracker_config.yaml") << "stale-game-owner: true\n";
    const fs::path structural_tracker_pipeline = structural_tracker_dir / "pipeline.yaml";
    std::ofstream(structural_tracker_pipeline) << "application:\n  complete-configuration: 0\n"
                                               << "ds-playtracker:\n"
                                               << "  enable: 1\n"
                                               << "  config-file: play_tracker_config.yaml\n";
    hm::Configurator structural_tracker(
        "tracker-structural-path-collision", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool structural_tracker_loaded = structural_tracker.configure().ok() &&
        structural_tracker.underlay_config("pipeline", structural_tracker_pipeline.string());
    const absl::Status structural_tracker_status = structural_tracker_loaded
        ? structural_tracker.complete_configuration(
              /*force=*/false,
              /*clean_stitching_artifacts=*/false,
              /*clean_stitching_from_control_points=*/false,
              /*clean_expected_invalidation_id=*/{},
              /*show_render_sink=*/false,
              /*show_render_scale=*/-1.0,
              structural_tracker_pipeline.parent_path())
        : absl::InternalError("structural tracker path fixture did not load");
    const fs::path structural_tracker_effective_path = structural_tracker_status.ok()
        ? fs::path(structural_tracker.config()["pipeline"]["ds-playtracker"]["config-file"].as<std::string>())
        : fs::path();
    const YAML::Node structural_tracker_effective =
        structural_tracker_status.ok() && fs::is_regular_file(structural_tracker_effective_path)
        ? YAML::LoadFile(structural_tracker_effective_path.string())
        : YAML::Node();
    ok &= expect(
        structural_tracker_status.ok() && structural_tracker_effective["play-tracker"]["structural-owner"].as<bool>(),
        "A structural relative tracker config must resolve beside its pipeline config before the game directory");

    const fs::path disabled_tracker_game_dir = games / "tracker-disabled";
    fs::create_directories(disabled_tracker_game_dir);
    fs::create_directories(disabled_tracker_game_dir / "_hockeymon");
    const fs::path disabled_tracker_pipeline = root / "disabled-tracker-pipeline.yaml";
    std::ofstream(disabled_tracker_pipeline) << "application:\n  complete-configuration: 0\n"
                                             << "ds-playtracker:\n"
                                             << "  enable: 0\n";
    hm::Configurator disabled_tracker(
        "tracker-disabled", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool disabled_tracker_loaded = disabled_tracker.configure().ok() &&
        disabled_tracker.underlay_config("pipeline", disabled_tracker_pipeline.string());
    const absl::Status disabled_tracker_status = disabled_tracker_loaded
        ? disabled_tracker.complete_configuration(
              /*force=*/false,
              /*clean_stitching_artifacts=*/false,
              /*clean_stitching_from_control_points=*/false,
              /*clean_expected_invalidation_id=*/{},
              /*show_render_sink=*/false,
              /*show_render_scale=*/-1.0,
              disabled_tracker_pipeline.parent_path())
        : absl::InternalError("disabled tracker fixture did not load");
    ok &= expect(
        disabled_tracker_status.ok() &&
            !disabled_tracker.config()["pipeline"]["ds-playtracker"]["config-file"].IsDefined() &&
            !fs::exists(disabled_tracker_game_dir / "_hockeymon/hstream-runtime"),
        "A disabled tracker must not require or materialize a runtime sidecar");

    for (int preparation : {0, 1, 2, 3}) {
      for (const char* enabled : {"0", "false", "1", "true", "invalid"}) {
        const fs::path enabled_framing = root / "rink-framing-enabled.yaml";
        std::ofstream(enabled_framing)
            << "ds-playtracker:\n  private-properties:\n    rink-camera-enable: " << enabled
            << "\n    rink-camera-anticipate: true\n    rink-camera-frame-goals: false\n    rink-camera-adaptive-zoom: 0\n";
        hm::Configurator framing(
            "materialize-incomplete", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
        const bool loaded = framing.configure().ok() &&
            framing.underlay_config("pipeline", incomplete_pipeline.string()) &&
            framing.overlay_config("pipeline", enabled_framing.string());
        if (preparation == 2)
          hm::pipeline_internal::configure_stitching_player_scan_pipeline(framing.config()["pipeline"]);
        if (preparation == 3)
          hm::pipeline_internal::suppress_rink_framing(framing.config()["pipeline"]);
        const auto status = loaded
            ? framing.complete_configuration(
                  false, false, false, {}, false, -1.0, incomplete_pipeline.parent_path(), preparation == 1)
            : absl::InternalError("framing fixture");
        const bool disabled = std::string(enabled) == "0" || std::string(enabled) == "false";
        const bool invalid = std::string(enabled) == "invalid";
        ok &= expect(
            preparation != 0 || disabled ? status.ok()
                                         : !status.ok() &&
                    status.message().find(invalid ? "Invalid boolean" : "Rink-aware framing cannot start") !=
                        std::string::npos,
            "Boolean and integer framing settings must fail early only for Program; preparation can repair maps");
      }
    }

    hm::Configurator incomplete_configurator(
        "materialize-incomplete", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool incomplete_loaded = incomplete_configurator.configure().ok() &&
        incomplete_configurator.underlay_config("pipeline", incomplete_pipeline.string());
    const absl::Status incomplete_status = incomplete_loaded
        ? incomplete_configurator.complete_configuration(
              /*force=*/false,
              /*clean_stitching_artifacts=*/false,
              /*clean_stitching_from_control_points=*/false,
              /*clean_expected_invalidation_id=*/{},
              /*show_render_sink=*/false,
              /*show_render_scale=*/-1.0,
              incomplete_pipeline.parent_path())
        : absl::InternalError("incomplete materialization fixture did not load");
    const fs::path incomplete_effective_path = incomplete_status.ok()
        ? fs::path(incomplete_configurator.config()["pipeline"]["ds-playtracker"]["config-file"].as<std::string>())
        : fs::path();
    YAML::Node incomplete_effective = incomplete_status.ok() && fs::is_regular_file(incomplete_effective_path)
        ? YAML::LoadFile(incomplete_effective_path.string())
        : YAML::Node();
    ok &= expect(
        incomplete_status.ok() &&
            incomplete_effective_path.parent_path() == incomplete_game_dir / "_hockeymon/hstream-runtime" &&
            incomplete_effective["play-tracker"]["preserve-custom-root"].as<bool>() &&
            !incomplete_effective["play-tracker"]["no-wide-start"].as<bool>() &&
            incomplete_effective["play-tracker"]["live-boxes"][1]["sticky-translation-gaussian-mult"].as<double>() ==
                9.5 &&
            incomplete_effective["play-tracker"]["live-boxes"][0]["time-to-dest-speed-limit-frames"].as<int>() == 12,
        "complete-configuration=false must still underlay every missing tracker field from bundled baseline");

    {
      const fs::path orientation_game = games / "orientation-runtime-config";
      fs::create_directories(orientation_game);
      fs::create_directories(orientation_game / "_hockeymon");
      fs::copy_file(tracker_base_path, orientation_game / "tracker.yaml");
      YAML::Node saved = YAML::Load(R"(pipeline:
  ds-playtracker:
    config-file: tracker.yaml
  hmplaycropper:
    show-scoreboard: 1
game:
  stitching:
    frame_offsets: {left: 7, right: 0}
)");
      std::ofstream(orientation_game / "_hockeymon/config.yaml") << saved << '\n';
      hm::Configurator orientation_config(
          "orientation-runtime-config", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
      const bool loaded = orientation_config.configure().ok() &&
          orientation_config.underlay_config("pipeline", incomplete_pipeline.string()) &&
          orientation_config.apply_config_item("pipeline.hmplaycropper.show-scoreboard", "0").ok();
      const auto materialized = loaded ? orientation_config.complete_configuration(
                                             false, false, false, {}, false, -1.0, incomplete_pipeline.parent_path())
                                       : absl::InternalError("orientation fixture did not load");
      const auto tracker_path = materialized.ok()
          ? fs::path(orientation_config.config()["pipeline"]["ds-playtracker"]["config-file"].as<std::string>())
          : fs::path();
      ok &= expect(
          materialized.ok() && tracker_path.is_absolute() && fs::is_regular_file(tracker_path),
          "Orientation fixture must start with a materialized tracker configuration");
      YAML::Node expected_runtime = YAML::Clone(orientation_config.config());
      YAML::Node expected_private = YAML::Clone(orientation_config.game_private_config());
      const auto documents_before = YAML::Dump(orientation_config.recording_configuration()["input-documents"]);
      // Simulate Orientation's saved result, including unrelated saved settings
      // that must not replace the materialized path or the command-line override.
      for (const char* side : {"left", "right"}) {
        const std::vector<std::string> chapters = {
            std::string(side) + "/chapter1.mp4", std::string(side) + "/chapter2.mp4"};
        saved["game"]["videos"][side] = chapters;
        expected_runtime["game"]["videos"][side] = chapters;
        expected_private["game"]["videos"][side] = chapters;
      }
      saved["game"]["stitching"]["frame_offsets"]["left"] = 99;
      std::ofstream(orientation_game / "_hockeymon/config.yaml") << saved << '\n';
      const auto imported =
          hm::ConfiguratorTestAccess::import_stitching_orientation(&orientation_config, orientation_game);
      ok &= expect(
          imported.ok() && YAML::Dump(orientation_config.config()) == YAML::Dump(expected_runtime) &&
              YAML::Dump(orientation_config.game_private_config()) == YAML::Dump(expected_private) &&
              YAML::Dump(orientation_config.recording_configuration()["input-documents"]) == documents_before &&
              orientation_config.config()["pipeline"]["hmplaycropper"]["show-scoreboard"].as<int>() == 0 &&
              orientation_config.config()["pipeline"]["ds-playtracker"]["config-file"].as<std::string>() ==
                  tracker_path.string(),
          "Orientation must import only camera playlists, preserving runtime paths, CLI overrides, offsets and "
          "provenance");

      for (const auto& invalid_right : {YAML::Load("[]"), YAML::Load("not-a-playlist")}) {
        saved["game"]["videos"]["left"] = std::vector<std::string>{"must-not-be-imported.mp4"};
        saved["game"]["videos"]["right"] = invalid_right;
        std::ofstream(orientation_game / "_hockeymon/config.yaml") << saved << '\n';
        const auto rejected =
            hm::ConfiguratorTestAccess::import_stitching_orientation(&orientation_config, orientation_game);
        ok &= expect(
            !rejected.ok() && YAML::Dump(orientation_config.config()) == YAML::Dump(expected_runtime) &&
                YAML::Dump(orientation_config.game_private_config()) == YAML::Dump(expected_private),
            "Invalid saved orientation must fail without partially replacing camera playlists");
      }
      fs::remove(orientation_game / "_hockeymon/config.yaml");
      ok &= expect(
          absl::IsNotFound(
              hm::ConfiguratorTestAccess::import_stitching_orientation(&orientation_config, orientation_game)),
          "A missing saved orientation must fail instead of using stale playlists");
    }

    {
      const auto manifest =
          hm::publication::CreateRun(incomplete_game_dir, root / "managed-tracker-work", "managed-tracker-test");
      hm::publication::BeginRun(manifest);
      const char* previous = std::getenv("HSTREAM_JOB_MANIFEST");
      const auto previous_manifest = previous ? std::make_optional<std::string>(previous) : std::nullopt;
      ::setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
      hm::Configurator managed_tracker(
          "materialize-incomplete", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
      const bool loaded = managed_tracker.configure().ok() &&
          managed_tracker.underlay_config("pipeline", incomplete_pipeline.string()) &&
          managed_tracker.apply_config_item("pipeline.sink4.enable", "1").ok() &&
          managed_tracker.apply_config_item("pipeline.sink4.type", std::to_string(NV_DS_SINK_WEBRTC)).ok() &&
          managed_tracker.apply_config_item("pipeline.ds-playtracker.show", "1").ok() &&
          managed_tracker.apply_config_item("pipeline.ds-playtracker.properties.plugin-private-config", "show=1")
              .ok() &&
          managed_tracker.apply_config_item("hstream_ui.job.capture_telemetry", "true").ok();
      const auto status = loaded ? managed_tracker.complete_configuration(
                                       false, false, false, {}, false, -1.0, incomplete_pipeline.parent_path())
                                 : absl::InternalError("managed tracker fixture did not load");
      const fs::path effective_path = status.ok()
          ? fs::path(managed_tracker.config()["pipeline"]["ds-playtracker"]["config-file"].as<std::string>())
          : fs::path();
      ok &= expect(
          status.ok() && fs::is_regular_file(effective_path) &&
              effective_path.parent_path() == manifest.parent_path() / "playtracker-runtime",
          "Managed tracker runtime configuration belongs to the private run workspace");
      const auto managed_pipeline = managed_tracker.config()["pipeline"];
      ok &= expect(
          status.ok() &&
              managed_pipeline["ds-playtracker"]["private-properties"]["telemetry-db-dir"].as<std::string>() ==
                  manifest.parent_path().string() &&
              managed_pipeline["ds-playtracker"]["private-properties"]["telemetry-game-id"].as<std::string>() ==
                  "materialize-incomplete" &&
              YAML::LoadFile(manifest.string())["telemetry_required"].as<bool>() &&
              managed_pipeline["sink4"]["enable"].as<int>() == 1 &&
              managed_pipeline["ds-playtracker"]["show"].as<int>() == 1 &&
              managed_pipeline["ds-playtracker"]["properties"]["plugin-private-config"].as<std::string>() ==
                  "show=1;telemetry-db-dir=" + manifest.parent_path().string() +
                      ";telemetry-game-id=materialize-incomplete",
          "Managed interactive archives must require run-local telemetry while retaining WebRTC and native previews");
      managed_tracker.apply_config_item("hstream_ui.job.capture_telemetry", "false").IgnoreError();
      const auto unchecked = managed_tracker.complete_configuration(
          false, false, false, {}, false, -1.0, incomplete_pipeline.parent_path());
      ok &= expect(
          unchecked.ok() &&
              managed_pipeline["ds-playtracker"]["private-properties"]["telemetry-db-dir"].as<std::string>().empty() &&
              !YAML::LoadFile(manifest.string())["telemetry_required"].as<bool>() &&
              managed_pipeline["sink4"]["enable"].as<int>() == 1,
          "Managed interactive archives must honor telemetry opt-out without disabling WebRTC");
      if (previous_manifest)
        ::setenv("HSTREAM_JOB_MANIFEST", previous_manifest->c_str(), 1);
      else
        ::unsetenv("HSTREAM_JOB_MANIFEST");
    }

    hm::Configurator raw_configurator("", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool raw_loaded =
        raw_configurator.configure().ok() && raw_configurator.underlay_config("pipeline", incomplete_pipeline.string());
    const absl::Status raw_status = raw_loaded ? raw_configurator.complete_configuration(
                                                     /*force=*/false,
                                                     /*clean_stitching_artifacts=*/false,
                                                     /*clean_stitching_from_control_points=*/false,
                                                     /*clean_expected_invalidation_id=*/{},
                                                     /*show_render_sink=*/false,
                                                     /*show_render_scale=*/-1.0,
                                                     incomplete_pipeline.parent_path())
                                               : absl::InternalError("raw materialization fixture did not load");
    const fs::path raw_effective_path = raw_status.ok()
        ? fs::path(raw_configurator.config()["pipeline"]["ds-playtracker"]["config-file"].as<std::string>())
        : fs::path();
    ok &= expect(
        raw_status.ok() && raw_effective_path.parent_path() == runtime_root / "hstream" &&
            fs::is_regular_file(raw_effective_path) && raw_effective_path.parent_path() != fs::current_path(),
        "No-game raw launches must materialize baseline-backed tracker config in a per-user runtime directory");

    user_overlay["rink"]["camera"]["sticky_translation_gaussian_mult"] = 6.5;
    std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';
    auto materialized_sticky_value = [&](const std::string& game_id,
                                         std::optional<double> game_canonical,
                                         std::optional<double> cli_canonical) -> absl::StatusOr<double> {
      const fs::path provenance_game_dir = games / game_id;
      fs::create_directories(provenance_game_dir);
      fs::create_directories(provenance_game_dir / "_hockeymon");
      YAML::Node game_config(YAML::NodeType::Map);
      game_config["pipeline"]["ds-playtracker"]["config-file"] = tracker_base_path.string();
      if (game_canonical.has_value())
        game_config["rink"]["camera"]["sticky_translation_gaussian_mult"] = *game_canonical;
      std::ofstream(provenance_game_dir / "_hockeymon/config.yaml") << YAML::Dump(game_config) << '\n';
      hm::Configurator provenance(game_id, bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
      if (!provenance.configure().ok() || !provenance.underlay_config("pipeline", incomplete_pipeline.string()))
        return absl::InternalError("Could not load tracker provenance fixture");
      if (cli_canonical.has_value()) {
        HM_RETURN_IF_ERROR(provenance.apply_config_item(
            "rink.camera.sticky_translation_gaussian_mult", std::to_string(*cli_canonical)));
      }
      HM_RETURN_IF_ERROR(provenance.complete_configuration(
          /*force=*/false,
          /*clean_stitching_artifacts=*/false,
          /*clean_stitching_from_control_points=*/false,
          /*clean_expected_invalidation_id=*/{},
          /*show_render_sink=*/false,
          /*show_render_scale=*/-1.0,
          incomplete_pipeline.parent_path()));
      const fs::path generated = provenance.config()["pipeline"]["ds-playtracker"]["config-file"].as<std::string>();
      try {
        return YAML::LoadFile(generated.string())["play-tracker"]["live-boxes"][1]["sticky-translation-gaussian-mult"]
            .as<double>();
      } catch (const std::exception& error) {
        return absl::InvalidArgumentError(std::string("Could not read materialized tracker fixture: ") + error.what());
      }
    };
    const auto user_canonical_game_native =
        materialized_sticky_value("tracker-user-vs-game-native", std::nullopt, std::nullopt);
    const auto game_canonical_game_native = materialized_sticky_value("tracker-game-tie", 7.5, std::nullopt);
    const auto cli_canonical_game_native = materialized_sticky_value("tracker-cli-vs-game-native", 7.5, 8.5);
    ok &= expect(
        user_canonical_game_native.ok() && *user_canonical_game_native == 9.5 && game_canonical_game_native.ok() &&
            *game_canonical_game_native == 9.5 && cli_canonical_game_native.ok() && *cli_canonical_game_native == 8.5,
        "Tracker materialization must honor layer rank and prefer direct native values on same-rank ties");
    user_overlay["rink"]["camera"].remove("sticky_translation_gaussian_mult");
    std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

    fs::last_write_time(incomplete_effective_path, fs::file_time_type::clock::now() - std::chrono::hours(48));
    const fs::path game_runtime_dir = incomplete_effective_path.parent_path();
    for (int index = 0; index < 12; ++index) {
      std::ostringstream stale_name;
      stale_name << "play_tracker_config-" << std::hex << (0x1000 + index) << ".yaml";
      const fs::path stale = game_runtime_dir / stale_name.str();
      std::ofstream(stale) << "stale: " << index << '\n';
      fs::last_write_time(
          stale, fs::file_time_type::clock::now() - std::chrono::hours(47) + std::chrono::minutes(index));
    }
    hm::Configurator retention_configurator(
        "materialize-incomplete", bundled_baseline->root.string(), hm::Configurator::kUseConfigFileGpu);
    const bool retention_loaded = retention_configurator.configure().ok() &&
        retention_configurator.underlay_config("pipeline", incomplete_pipeline.string()) &&
        retention_configurator.apply_config_item("rink.camera.sticky_translation_gaussian_mult", "6.0").ok();
    const absl::Status retention_status = retention_loaded
        ? retention_configurator.complete_configuration(
              /*force=*/false,
              /*clean_stitching_artifacts=*/false,
              /*clean_stitching_from_control_points=*/false,
              /*clean_expected_invalidation_id=*/{},
              /*show_render_sink=*/false,
              /*show_render_scale=*/-1.0,
              incomplete_pipeline.parent_path())
        : absl::InternalError("retention materialization fixture did not load");
    size_t retained_yaml_count = 0;
    for (const fs::directory_entry& entry : fs::directory_iterator(game_runtime_dir)) {
      if (entry.is_regular_file() && entry.path().filename().string().rfind("play_tracker_config-", 0) == 0 &&
          entry.path().extension() == ".yaml") {
        ++retained_yaml_count;
      }
    }
    ok &= expect(
        retention_status.ok() && fs::is_regular_file(incomplete_effective_path) && retained_yaml_count <= 9,
        "Tracker runtime retention must prune stale generations while preserving a file locked by an active run");
  } else {
    ok &= expect(false, bundled_baseline.status().ToString().c_str());
  }

  hm::Configurator configurator("first-save", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto loaded = configurator.load_config();
  ok &= expect(loaded.ok(), "Configurator must load when the private config is initially absent");

  {
    auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game_dir);
    ok &= expect(lock.ok(), "concurrent config creator must acquire the transaction lock");
    if (lock.ok()) {
      YAML::Node concurrent(YAML::NodeType::Map);
      concurrent["hstream_ui"]["keep"] = true;
      ok &= expect(
          hm::stitching::publish_game_config(game_dir, YAML::Dump(concurrent) + "\n").ok(),
          "concurrent config creation must publish");
    }
  }

  YAML::Node desired(YAML::NodeType::Map);
  desired["pipeline"]["generated"] = true;
  ok &= expect(
      configurator.save_private_config(desired).ok(), "Configurator first save after concurrent creation must publish");

  auto final_config = hm::stitching::load_game_config_file(game_dir / "_hockeymon/config.yaml");
  ok &= expect(
      final_config.ok() && final_config->has_value() && (**final_config)["pipeline"]["generated"].as<bool>() &&
          (**final_config)["hstream_ui"]["keep"].as<bool>(),
      "Configurator first save must retain keys created after its absent baseline");

  {
    const auto dir = games / "bound-reference" / "_hockeymon";
    fs::create_directories(dir);
    const auto path = dir / "config.yaml";
    const std::string owner = "reserved-by-amd";
    for (const std::string time : {"00:00:09", "-00:00:01.500"}) {
      YAML::Node compact;
      auto claim = compact["hstream_ui"]["stitching_calibration"];
      claim["status"] = "pending";
      claim["invalidation_id"] = owner;
      claim["backend_generation"]["invalidation_id"] = owner;
      claim["backend_generation"]["stitch_frame_time"] = time;
      std::ofstream(path) << compact << '\n';
      hm::Configurator resumed("bound-reference", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto loaded = resumed.configure();
      const auto reference = hm::get_node_value(resumed.config(), "stitching.stitch_frame_time", std::string());
      const auto matches = resumed.reconcile_stitch_frame_time_override(time, owner);
      const auto conflict = resumed.reconcile_stitch_frame_time_override("00:00:08", owner);
      ok &= expect(
          loaded.ok() && reference == time && matches.ok() && !*matches && absl::IsAborted(conflict.status()) &&
              YAML::Dump(YAML::LoadFile(path.string())) == YAML::Dump(compact),
          "NVIDIA must seek the reserved AMD reference across different Defaults and reject a guarded override");

      std::ofstream(dir / "seam_file.png") << "unmodified";
      const bool configured = resumed.underlay_config("pipeline", canonical_clean_pipeline_path.string()) &&
          resumed.apply_config_item("stitching.stitch_frame_time", "00:00:08").ok();
      const auto clean = resumed.complete_configuration(false, true, false, owner, false, -1.0, root);
      ok &= expect(
          configured && absl::IsAborted(clean) &&
              clean.message().find("reserved calibration reference") != std::string::npos &&
              fs::exists(dir / "seam_file.png") && YAML::Dump(YAML::LoadFile(path.string())) == YAML::Dump(compact),
          "A conflicting settings overlay must fail before NVIDIA invalidates the reserved game");

      // The ordinary unguarded CLI can deliberately request a new solve.
      const auto replaced = resumed.reconcile_stitch_frame_time_override("00:00:08");
      const auto latest = YAML::LoadFile(path.string());
      ok &= expect(
          replaced.ok() && *replaced && !hm::stitching::bound_stitch_frame_time(latest) &&
              latest["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() != owner,
          "Changing the reference without an owner must start a new solve even when it equals local Defaults");

      claim["status"] = "complete";
      std::ofstream(path) << compact << '\n';
      hm::Configurator finished("bound-reference", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto ready = finished.configure();
      const auto stale = finished.reconcile_stitch_frame_time_override("00:00:08", "superseded-owner");
      const bool intact = YAML::Dump(YAML::LoadFile(path.string())) == YAML::Dump(compact);
      const auto edited = finished.reconcile_stitch_frame_time_override("00:00:08", owner);
      const auto edited_state = YAML::LoadFile(path.string());
      const auto successor = edited_state["hstream_ui"]["stitching_calibration"];
      ok &= expect(
          ready.ok() && absl::IsAborted(stale.status()) && intact && edited.ok() && *edited &&
              successor["invalidation_id"].as<std::string>() != owner &&
              successor["status"].as<std::string>() == "pending" && !hm::stitching::bound_stitch_frame_time(edited_state),
          "Only the current completed owner may request a new capture with a different reference");
    }
  }

  {
    // A launch's reference edit and the standalone cleaner's are two functions. What the cleaner's
    // does for a cleanup must stay out of an ordinary launch of the same game.
    const auto dir = games / "ordinary-reference" / "_hockeymon";
    fs::create_directories(dir);
    const auto path = dir / "config.yaml";
    struct Outcome {
      bool ready;
      absl::StatusOr<bool> edit;
      YAML::Node saved, effective;
    };
    using Options = std::vector<std::pair<std::string, std::string>>;
    const auto reconcile = [&](const std::string& game,
                               bool clean_only,
                               const std::string& time,
                               const std::string& owner,
                               const Options& options) {
      std::ofstream(path) << game;
      hm::Configurator launch(
          "ordinary-reference", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, clean_only);
      bool ready = launch.configure().ok();
      for (const auto& [key, value] : options)
        ready = ready && launch.apply_config_item(key, value).ok();
      auto edit = clean_only ? launch.reconcile_clean_stitch_frame_time(time, owner)
                             : launch.reconcile_stitch_frame_time_override(time, owner);
      return Outcome{ready, std::move(edit), YAML::LoadFile(path.string()), YAML::Clone(launch.config())};
    };
    const auto unchanged = [](const Outcome& outcome, const std::string& game) {
      return YAML::Dump(outcome.saved) == YAML::Dump(YAML::Load(game));
    };
    const auto stamp = [](const std::string& fields) {
      return "hstream_ui: {stitching_calibration: {invalidation_id: solve, " + fields + "}}\n";
    };
    const Options active{{"pipeline.hmstitcher.enable", "1"}};
    // This test's user settings name 00:00:08, so that is the reference a game inherits.
    const std::string inherited = "00:00:08", other = "00:00:05", pending = "status: pending, stale_from: input, ";

    // An active stage with a pending solve that records no limit: the cleaner owns that solve and
    // refuses it, and a launch goes on to the checks it always made.
    const auto no_limit = stamp(pending + "frame_count: 3");
    const auto artifact_lock = dir / ".hstream-stitch.lock";
    auto ordinary = reconcile(no_limit, false, inherited, {}, active);
    const bool launch_left_artifacts_unlocked = !fs::exists(artifact_lock);
    auto cleanup = reconcile(no_limit, true, inherited, {}, active);
    ok &= expect(
        ordinary.ready && ordinary.edit.ok() && !*ordinary.edit && cleanup.ready && !cleanup.edit.ok() &&
            unchanged(cleanup, no_limit),
        "Only a cleanup compares the pending solve its stage resumes when the reference starts none");
    // The cleanup recovers and locks the artifacts it is about to delete before it reads the game.
    ok &= expect(
        launch_left_artifacts_unlocked && fs::exists(artifact_lock),
        "Only a cleanup takes the artifact lock where it reconciles the reference");

    // A completed calibration without a capture receipt, edited under its guard: a launch keeps
    // the ID it was given and a cleanup issues the next solve's.
    const auto completed = stamp("status: complete, control_points: 750, frame_count: 3");
    ordinary = reconcile(completed, false, other, "solve", {});
    cleanup = reconcile(completed, true, other, "solve", {});
    const auto owner_of = [](const Outcome& outcome) {
      return outcome.saved["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>();
    };
    ok &= expect(
        ordinary.ready && ordinary.edit.ok() && *ordinary.edit && owner_of(ordinary) == "solve" && cleanup.ready &&
            cleanup.edit.ok() && *cleanup.edit && !owner_of(cleanup).empty() && owner_of(cleanup) != "solve",
        "Only a cleanup replaces the ID of a completed calibration that it edits under its guard");

    // A reference edit that starts a solve stamps it. A cleanup compares that stamp with the worker
    // environment before it publishes; a launch publishes, and meets the environment where it
    // always did.
    {
      const char* const name = "HM_MAX_CONTROL_POINTS";
      const char* value = std::getenv(name);
      const std::optional<std::string> previous = value ? std::optional<std::string>(value) : std::nullopt;
      g_setenv(name, "640", TRUE);
      ordinary = reconcile(completed, false, other, {}, {});
      cleanup = reconcile(completed, true, other, {}, {});
      if (previous)
        g_setenv(name, previous->c_str(), TRUE);
      else
        g_unsetenv(name);
      ok &= expect(
          ordinary.ready && ordinary.edit.ok() && *ordinary.edit && cleanup.ready &&
              absl::IsInvalidArgument(cleanup.edit.status()) && unchanged(cleanup, completed),
          "Only a cleanup compares the stamp of the solve it starts with the worker environment before it publishes");
    }

    // A live output authorization stops a cleanup here. A launch meets it where it always did.
    const auto live_owner = hm::stitching::current_live_stitched_output_owner_process();
    ok &= expect(live_owner.ok(), "The test process must have a live-output identity");
    if (live_owner.ok()) {
      const auto live = stamp(pending + "control_points: 750, frame_count: 3") +
          "rink: {stitched_output_generation: g1, stitched_output_pending_generation: g2,"
          " stitched_output_pending_authorization_id: a1, stitched_output_pending_owner_process: '" +
          *live_owner + "'}\n";
      ordinary = reconcile(live, false, inherited, {}, {});
      cleanup = reconcile(live, true, inherited, {}, {});
      ok &= expect(
          ordinary.ready && ordinary.edit.ok() && !*ordinary.edit && unchanged(ordinary, live) && cleanup.ready &&
              absl::IsAborted(cleanup.edit.status()) && unchanged(cleanup, live),
          "Only a cleanup is stopped here by a live stitched-output authorization");
      // Nor is a launch stopped here when it changes the reference: it starts its solve, as before.
      ordinary = reconcile(live, false, other, {}, {});
      ok &= expect(
          ordinary.ready && ordinary.edit.ok() && *ordinary.edit &&
              ordinary.saved["stitching"]["stitch_frame_time"].as<std::string>("") == other,
          "A launch that changes the reference must not be stopped here by a live stitched-output authorization");
    }

    // A launch compares its guard on a reserved capture, or where its edit publishes. With nothing
    // to publish, a guard that names another generation does not stop it here; the cleaner's edit
    // compares its guard either way.
    const auto resumable = stamp(pending + "control_points: 750, frame_count: 3");
    ordinary = reconcile(resumable, false, inherited, "another-generation", {});
    cleanup = reconcile(resumable, true, inherited, "another-generation", {});
    ok &= expect(
        ordinary.ready && ordinary.edit.ok() && !*ordinary.edit && unchanged(ordinary, resumable) && cleanup.ready &&
            absl::IsAborted(cleanup.edit.status()) && unchanged(cleanup, resumable),
        "Only a cleanup compares its guard here when the reference has nothing to publish");
    ordinary = reconcile(resumable, false, other, "another-generation", {});
    if (std::string(ordinary.edit.status().message()).find("superseded before reconciliation") == std::string::npos)
      std::cerr << "launch that publishes under another generation's guard: " << ordinary.edit.status() << '\n';
    ok &= expect(
        ordinary.ready && absl::IsAborted(ordinary.edit.status()) &&
            std::string(ordinary.edit.status().message()).find("superseded before reconciliation") !=
                std::string::npos &&
            unchanged(ordinary, resumable),
        "A launch whose guard names another generation must be stopped where its reference edit publishes");

    // A reserved capture whose game saves the same reference in a short spelling. The shared check
    // takes that spelling and hands it to a launch as it is saved; the launch reads it with the
    // shared parser as well and keeps it. Master's parser throws on it.
    {
      const auto spelled = stamp(
                               pending +
                               "control_points: 750, frame_count: 3, backend_generation: {invalidation_id:"
                               " solve, stitch_frame_time: '00:00:05.250'}") +
          "stitching: {stitch_frame_time: '5.25'}\n";
      std::optional<Outcome> kept;
      try {
        kept = reconcile(spelled, false, "00:00:05.250", "solve", {});
      } catch (const std::exception& error) {
        std::cerr << "launch on a reserved capture with a short saved spelling threw: " << error.what() << '\n';
      }
      if (kept && !kept->edit.ok())
        std::cerr << "launch on a reserved capture with a short saved spelling: " << kept->edit.status() << '\n';
      ok &= expect(
          kept && kept->ready && kept->edit.ok() && !*kept->edit && unchanged(*kept, spelled) &&
              hm::get_node_value(kept->effective, "stitching.stitch_frame_time", std::string()) == "5.25",
          "A launch must read a reserved reference in the spelling its game saves, as the shared check does");
    }

    // The desktop already cleaned this pending solve, and the game keeps a redundant reference.
    // A launch drops the reference and resumes the solve; a cleanup has nothing left to do.
    const auto applied = stamp(pending + "control_points: 750, frame_count: 3, artifacts_invalidated: true") +
        "stitching: {stitch_frame_time: '" + inherited + "'}\n";
    ordinary = reconcile(applied, false, inherited, {}, active);
    cleanup = reconcile(applied, true, inherited, {}, active);
    ok &= expect(
        ordinary.ready && ordinary.edit.ok() && !*ordinary.edit && !ordinary.saved["stitching"]["stitch_frame_time"] &&
            cleanup.ready && absl::IsAborted(cleanup.edit.status()) && unchanged(cleanup, applied),
        "Only a cleanup refuses a redundant reference on a solve whose cleanup is already recorded");
  }

  {
    // A cleanup and a forced launch both cancel a pending view edit and take the saved stamp for
    // their own, so a count or a limit either named in the stamp's spelling goes with the old
    // stamp. The cleanup compared them before it wrote, and where master revalidates a pending
    // solve it reads the saved game and not its launch: it cleans, although its launch also names
    // a canonical limit the solve does not have. The forced launch stages its capture with the
    // game's count.
    const auto dir = games / "view-count" / "_hockeymon";
    fs::create_directories(dir);
    const auto path = dir / "config.yaml", seam = dir / "seam_file.png";
    const std::string viewed =
        "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: view, stale_from: canvas,"
        " control_points: 750, artifacts_invalidated: true, reframe: {desired_owner: view}}}\n"
        "stitching: {calibration_frame_count: 3}\n";
    struct Launched {
      bool ready;
      absl::Status status;
      YAML::Node stamp;
      // What the worker environment holds afterwards.
      std::string limit, count;
    };
    // A configuration that completes publishes the solve's sampling to the worker's environment.
    const char* const published[] = {"HM_MAX_CONTROL_POINTS", "HM_STITCH_CALIBRATION_FRAME_COUNT"};
    std::optional<std::string> previous[2];
    for (size_t i = 0; i < 2; ++i)
      if (const char* value = std::getenv(published[i]))
        previous[i] = value;
    using Options = std::vector<std::pair<std::string, std::string>>;
    const auto launch_with = [&](bool clean, const std::string& game, const Options& options) {
      for (const char* name : published)
        g_unsetenv(name);
      std::ofstream(path) << game;
      std::ofstream(seam) << "seam";
      hm::Configurator launch("view-count", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, clean);
      bool ready =
          launch.configure().ok() && launch.underlay_config("pipeline", canonical_clean_pipeline_path.string());
      for (const auto& [key, value] : options)
        ready = ready && launch.apply_config_item(key, value).ok();
      auto status =
          launch.complete_configuration(/*force=*/!clean, clean, false, clean ? "view" : "", false, -1.0, root);
      const char* limit = std::getenv(published[0]);
      const char* count = std::getenv(published[1]);
      return Launched{
          ready,
          std::move(status),
          YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"],
          limit ? limit : "",
          count ? count : ""};
    };
    // The limit is in the game's canonical key here, and the launch names it in the stamp's spelling.
    const std::string viewed_legacy =
        "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: view, stale_from: canvas,"
        " artifacts_invalidated: true, reframe: {desired_owner: view}}}\n"
        "stitching: {calibration_frame_count: 3, control_point_limit: 400}\n";
    const auto cleaned = launch_with(
        true,
        viewed_legacy,
        {{"hstream_ui.stitching_calibration.frame_count", "3"},
         {"hstream_ui.stitching_calibration.control_points", "400"},
         {"stitching.control_point_limit", "401"}});
    ok &= expect(
        cleaned.ready && absl::IsCancelled(cleaned.status) && !fs::exists(seam) && !cleaned.stamp["reframe"] &&
            cleaned.stamp["invalidation_id"].as<std::string>() == "view",
        "A cleanup that cancels a view edit must not compare its launch again, and clean");
    const auto forced = launch_with(false, viewed, {{"hstream_ui.stitching_calibration.frame_count", "8"}});
    for (size_t i = 0; i < 2; ++i) {
      if (previous[i])
        g_setenv(published[i], previous[i]->c_str(), TRUE);
      else
        g_unsetenv(published[i]);
    }
    ok &= expect(
        forced.ready && !forced.stamp["reframe"] && forced.stamp["invalidation_id"].as<std::string>() != "view" &&
            forced.stamp["frame_count"] && forced.stamp["frame_count"].as<int>() == 3,
        "A forced launch that cancels a view edit must take the saved stamp whole and stage the game's count");
    // A launch gives the solve's sampling to its workers through the environment.
    if (forced.limit != "750" || forced.count != "3")
      std::cerr << "worker environment after the launch: " << forced.limit << '/' << forced.count << '\n';
    ok &= expect(
        forced.limit == "750" && forced.count == "3",
        "A launch must publish a pending solve's sampling to the worker environment");

    // A launch that resumes a pending solve is compared with it where master compares it, from its
    // effective configuration: a limit it names in the stamp's spelling, or a canonical count,
    // that the saved solve does not have stops it there. Only a cleanup, which was compared
    // before it wrote, reads the saved game at that point. And only a cleanup takes a limit the
    // game keeps in its canonical key for a stamp's own: a launch still wants it in the stamp.
    struct Named {
      const char* solve;
      const char* game;
      const char* key;
      const char* value;
      const char* refusal;
    };
    const auto pending_solve = [](const std::string& solve) {
      return "hstream_ui: {stitching_calibration: {status: pending, invalidation_id: view, stale_from: input, " +
          solve + "}}\n";
    };
    for (const auto& [solve, game, key, value, refusal] :
         {Named{
              "control_points: 750, frame_count: 3",
              "",
              "hstream_ui.stitching_calibration.control_points",
              "751",
              "control-point limit changed before pipeline launch"},
          Named{
              "control_points: 750",
              "",
              "stitching.calibration_frame_count",
              "5",
              "frame count changed before pipeline launch"},
          Named{
              "frame_count: 3",
              "stitching: {control_point_limit: 640}\n",
              "hstream_ui.stitching_calibration.control_points",
              "640",
              "must persist a positive control_points value"}}) {
      for (const char* name : published)
        g_unsetenv(name);
      std::ofstream(path) << pending_solve(solve) << game;
      hm::Configurator launch("view-count", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const bool ready = launch.configure().ok() &&
          launch.underlay_config("pipeline", canonical_clean_pipeline_path.string()) &&
          launch.apply_config_item(key, value).ok();
      const auto status = launch.complete_configuration(false, false, false, "view", false, -1.0, root);
      if (status.ok() || std::string(status.message()).find(refusal) == std::string::npos)
        std::cerr << "launch that names " << key << ": " << status << '\n';
      ok &= expect(
          ready && !status.ok() && std::string(status.message()).find(refusal) != std::string::npos,
          "A launch must be compared with the pending solve it resumes from its effective configuration");
    }
    // A launch also compares the solve it resumes with what the worker environment names, each
    // value, as before.
    for (const auto& [name, value] :
         {std::pair{"HM_MAX_CONTROL_POINTS", "640"}, std::pair{"HM_STITCH_CALIBRATION_FRAME_COUNT", "5"}}) {
      for (const char* variable : published)
        g_unsetenv(variable);
      g_setenv(name, value, TRUE);
      std::ofstream(path) << pending_solve("control_points: 750, frame_count: 3");
      hm::Configurator launch("view-count", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const bool ready =
          launch.configure().ok() && launch.underlay_config("pipeline", canonical_clean_pipeline_path.string());
      const auto status = launch.complete_configuration(false, false, false, "view", false, -1.0, root);
      g_unsetenv(name);
      const std::string conflict = std::string(name) + "=" + value + " conflicts with pending stitching calibration";
      if (!absl::IsInvalidArgument(status) || std::string(status.message()).find(conflict) == std::string::npos)
        std::cerr << "launch under " << name << ": " << status << '\n';
      ok &= expect(
          ready && absl::IsInvalidArgument(status) && std::string(status.message()).find(conflict) != std::string::npos,
          "A launch must compare the worker environment with the pending solve it resumes");
    }
    // On a cleanup's side the same block still notices a solve that another writer changed after
    // the cleaner read the game, and leaves the artifacts. Unchanged, the cleanup goes on.
    for (const auto& [changed, refusal] :
         {std::pair{"control_points: 751, frame_count: 3", "control-point limit changed before pipeline launch"},
          std::pair{"control_points: 750, frame_count: 5", "frame count changed before pipeline launch"},
          std::pair{"control_points: 750, frame_count: 3", ""}}) {
      for (const char* name : published)
        g_unsetenv(name);
      std::ofstream(path) << pending_solve("control_points: 750, frame_count: 3");
      std::ofstream(seam) << "seam";
      hm::Configurator cleaner("view-count", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, true);
      const bool ready =
          cleaner.configure().ok() && cleaner.underlay_config("pipeline", canonical_clean_pipeline_path.string());
      std::ofstream(path) << pending_solve(changed);
      const auto status = cleaner.complete_configuration(false, true, false, "view", false, -1.0, root);
      const bool noticed = absl::IsAborted(status) &&
          std::string(status.message()).find(refusal) != std::string::npos && fs::exists(seam);
      ok &= expect(
          ready && (*refusal ? noticed : absl::IsCancelled(status) && !fs::exists(seam)),
          "A cleanup must notice a pending solve that changed after it read the game, and only that");
    }
    // The cleaner's own comparison of its launch with a pending solve only compares. What it does not
    // contradict it leaves out of the worker environment; a launch publishes it there.
    {
      for (const char* name : published)
        g_unsetenv(name);
      std::ofstream(path) << pending_solve("control_points: 750, frame_count: 3");
      hm::Configurator cleaner("view-count", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, true);
      const bool ready =
          cleaner.configure().ok() && cleaner.underlay_config("pipeline", canonical_clean_pipeline_path.string());
      const auto compared = cleaner.validate_clean_generation("view", /*edit_reference=*/false);
      const char* limit = std::getenv(published[0]);
      const char* count = std::getenv(published[1]);
      if (!compared.ok() || limit || count)
        std::cerr << "cleaner's comparison: " << compared << ", environment afterwards " << (limit ? limit : "unset")
                  << '/' << (count ? count : "unset") << '\n';
      ok &= expect(
          ready && compared.ok() && !limit && !count,
          "The cleaner's comparison with a pending solve must leave the worker environment as it found it");
    }
    for (size_t i = 0; i < 2; ++i) {
      if (previous[i])
        g_setenv(published[i], previous[i]->c_str(), TRUE);
      else
        g_unsetenv(published[i]);
    }
  }

  {
    // What a launch does to the saved game when it loads it, and a cleanup puts off: the repair of
    // a legacy-formatted frame selection and the retirement of an abandoned pending output. A
    // cleanup makes both in the document it publishes, so that one it refuses leaves the file as
    // it found it.
    namespace st = hm::stitching;
    const fs::path game = games / "legacy-selection", state = game / "_hockeymon";
    fs::create_directories(state);
    const auto fixture = player_selection_fixture(game);
    auto plan = fixture.ok() ? st::ParsePlayerFrameSelectionPlan((*fixture)["stitching"]["calibration_frame_selection"])
                             : absl::StatusOr<st::PlayerFrameSelectionPlan>(fixture.status());
    ok &= expect(plan.ok(), "legacy selection fixture must validate");
    if (plan.ok()) {
      plan->context["output_rotation_degrees"] = "0.000000";
      const auto fingerprint = st::PlayerFrameSelectionFingerprint(*plan);
      plan->fingerprint = fingerprint.ok() ? *fingerprint : std::string();
      YAML::Node saved = YAML::Clone(*fixture);
      saved["hstream_ui"]["stitching_calibration"] =
          YAML::Load("{status: pending, invalidation_id: capture, control_points: 750, frame_count: 1}");
      auto selection = st::PlayerFrameSelectionPlanYaml(*plan);
      // A legacy YAML round-trip reformatted this field.
      selection["context"]["output_rotation_degrees"] = "0.0";
      saved["stitching"]["calibration_frame_selection"] = selection;
      saved["rink"]["stitched_output_pending_generation"] = "abandoned";
      const std::string text = YAML::Dump(saved) + "\n";
      const auto image = game / "selected.png";
      const bool bundle = fingerprint.ok() &&
          cv::imwrite(image.string(), cv::Mat(4, 8, CV_8UC3, cv::Scalar::all(120))) &&
          st::PublishPlayerFrameInputs(game, *plan, {{image, image}}).ok();
      const auto loaded_as = [&](bool clean_only) {
        std::ofstream(state / "config.yaml") << text;
        hm::Configurator launch(
            "legacy-selection", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, clean_only);
        const auto loaded = launch.configure();
        if (!loaded.ok())
          std::cerr << "legacy selection load: " << loaded << '\n';
        const auto after = YAML::LoadFile((state / "config.yaml").string());
        const auto degrees = after["stitching"]["calibration_frame_selection"]["context"]["output_rotation_degrees"];
        // What the launch itself holds of the game after the load, beside what it left in the file.
        const auto held = hm::get_node(launch.game_private_config(), "rink.stitched_output_pending_generation");
        return std::tuple(
            loaded.ok(),
            degrees ? degrees.as<std::string>() : std::string(),
            static_cast<bool>(after["rink"]["stitched_output_pending_generation"]),
            held.has_value());
      };
      const auto [launch_loaded, launch_degrees, launch_pending, launch_holds] = loaded_as(false);
      const auto [cleanup_loaded, cleanup_degrees, cleanup_pending, cleanup_holds] = loaded_as(true);
      ok &= expect(
          bundle && launch_loaded && launch_degrees == "0.000000" && !launch_pending,
          "A launch must repair a legacy frame selection and retire an abandoned pending output when it loads");
      ok &= expect(
          !launch_holds,
          "A launch must read the game again after it retired an abandoned pending output: its own document still"
          " names the output");
      ok &= expect(
          cleanup_loaded && cleanup_degrees == "0.0" && cleanup_pending && cleanup_holds,
          "A cleanup must leave the saved game as it found it when it loads");
      // The same selection in a game that has lost the retained inputs cannot be repaired. A cleanup
      // without a reference refuses it in its first check. The configuration stage, which the
      // launcher reaches only past that check, would cancel a pending view edit before the shared
      // cleanup read the plan.
      {
        const fs::path unbundled = games / "legacy-selection-unbundled";
        fs::create_directories(unbundled / "_hockeymon");
        YAML::Node viewed = YAML::Clone(saved);
        viewed.remove("rink");
        viewed["hstream_ui"]["stitching_calibration"] = YAML::Load(
            "{status: pending, invalidation_id: view, stale_from: canvas, control_points: 750, frame_count: 1,"
            " artifacts_invalidated: true, reframe: {desired_owner: view, source_owner: capture}}");
        const std::string viewed_text = YAML::Dump(viewed) + "\n";
        const auto viewed_path = unbundled / "_hockeymon/config.yaml";
        std::ofstream(viewed_path) << viewed_text;
        hm::Configurator cleaner(
            "legacy-selection-unbundled", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, true);
        const bool ready =
            cleaner.configure().ok() && cleaner.underlay_config("pipeline", canonical_clean_pipeline_path.string());
        auto status = cleaner.validate_clean_generation({}, /*edit_reference=*/false);
        if (status.ok())
          status = cleaner.complete_configuration(false, true, false, {}, false, -1.0, root);
        std::ifstream after(viewed_path);
        const std::string after_text{std::istreambuf_iterator<char>(after), {}};
        if (!absl::IsInvalidArgument(status) || after_text != viewed_text)
          std::cerr << "cleanup of a selection without its inputs, on a view edit: " << status << '\n' << after_text;
        ok &= expect(
            ready && absl::IsInvalidArgument(status) &&
                std::string(status.message()).find("plan fingerprint does not match its contents") !=
                    std::string::npos &&
                after_text == viewed_text,
            "A cleanup must refuse a frame selection that it cannot repair before it cancels a pending view edit");
      }
    }
  }

  {
    // Settings that are no map. A cleanup's reference edit reads the file again under the game's
    // lock and refuses it there, with the file as it was.
    const auto dir = games / "sequence-settings" / "_hockeymon";
    fs::create_directories(dir);
    const auto path = dir / "config.yaml";
    const std::string sequence = "- a\n- b\n";
    std::ofstream(path) << sequence;
    hm::Configurator cleaner("sequence-settings", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, true);
    const auto loaded = cleaner.configure();
    // The launcher's order: the first check, then the edit.
    const auto checked = cleaner.validate_clean_generation({}, /*edit_reference=*/true);
    const auto edit =
        checked.ok() ? cleaner.reconcile_clean_stitch_frame_time("00:00:02", {}) : absl::StatusOr<bool>(checked);
    std::ifstream after(path);
    const std::string saved{std::istreambuf_iterator<char>(after), {}};
    if (!loaded.ok() || !absl::IsInvalidArgument(edit.status()) || saved != sequence)
      std::cerr << "cleanup's reference edit on settings that are a sequence: load " << loaded << ", first check "
                << checked << ", edit " << edit.status() << '\n'
                << saved;
    ok &= expect(
        loaded.ok() && checked.ok() && absl::IsInvalidArgument(edit.status()) &&
            edit.status().message() == "Game-private config.yaml must contain a YAML map" && saved == sequence,
        "A cleanup's reference edit must refuse settings that are no map and leave the file as it was");
    // A launch is told so when it loads the game, and so is one on a file with no document, which
    // a save can leave. Neither file is written.
    for (const std::string settings : {sequence, std::string()}) {
      std::ofstream(path) << settings;
      hm::Configurator launch("sequence-settings", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto launched = launch.configure();
      std::ifstream left(path);
      const std::string kept{std::istreambuf_iterator<char>(left), {}};
      if (!absl::IsInvalidArgument(launched) || kept != settings)
        std::cerr << "launch on settings of " << settings.size() << " bytes that are no map: " << launched << '\n'
                  << kept;
      ok &= expect(
          absl::IsInvalidArgument(launched) &&
              std::string(launched.message()).find("Game config must be a map") != std::string::npos &&
              kept == settings,
          "A launch must refuse settings that are no map when it loads the game, and leave the file as it was");
    }
  }

  {
    const auto dir = games / "playback-start-claim" / "_hockeymon";
    fs::create_directories(dir);
    const auto path = dir / "config.yaml";
    const std::string owner = "calibration-playback-start";
    YAML::Node compact;
    compact["stitching"]["stitch_frame_time"] = "00:00:00";
    compact["hstream_ui"]["stitching_calibration"]["invalidation_id"] = owner;
    compact["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    std::ofstream(path) << compact << '\n';

    hm::Configurator first("playback-start-claim", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const uint64_t start = 270ULL * GST_SECOND;
    ok &= expect(first.configure().ok() && first.persist_effective_stitching_backend_choices(owner, start).ok(),
                 "NVIDIA must reserve the playback start used by a zero calibration reference");
    const auto bound = YAML::LoadFile(path.string());
    const auto claim_start = hm::get_node(bound, "hstream_ui.stitching_calibration.backend_generation.playback_start_ns");
    ok &= expect(claim_start && claim_start->as<uint64_t>() == start, "The calibration claim lost its playback start");
    hm::Configurator retry("playback-start-claim", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        retry.configure().ok() && retry.persist_effective_stitching_backend_choices(owner, start).ok() &&
            absl::IsAborted(retry.persist_effective_stitching_backend_choices(owner, start + GST_SECOND)) &&
            YAML::Dump(YAML::LoadFile(path.string())) == YAML::Dump(bound),
        "A same-owner resume changed the physical frame at the zero reference");
  }

  const fs::path stitch_override_dir = games / "stitch-override";
  fs::create_directories(stitch_override_dir);
  fs::create_directories(stitch_override_dir / "_hockeymon");
  YAML::Node stitch_override_config(YAML::NodeType::Map);
  stitch_override_config["stitching"]["stitch_frame_time"] = "00:00:07";
  stitch_override_config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  stitch_override_config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "stitch-override-a";
  ok &= expect(
      hm::stitching::publish_game_config(stitch_override_dir, YAML::Dump(stitch_override_config) + "\n").ok(),
      "stitch-frame override fixture must publish");
  hm::Configurator stitch_override("stitch-override", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto stitch_override_loaded = stitch_override.load_config();
  const absl::Status zero_override_status = stitch_override.persist_stitch_frame_time_override({});
  auto after_zero_override = hm::stitching::load_game_config_file(stitch_override_dir / "_hockeymon/config.yaml");
  hm::Configurator stitch_override_reloaded(
      "stitch-override", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto stitch_override_reloaded_config = stitch_override_reloaded.load_config();
  const absl::Status fractional_override_status = stitch_override.persist_stitch_frame_time_override("00:00:00.500");
  auto after_fractional_override = hm::stitching::load_game_config_file(stitch_override_dir / "_hockeymon/config.yaml");
  ok &= expect(
      stitch_override_loaded.ok() && zero_override_status.ok() && after_zero_override.ok() &&
          after_zero_override->has_value() &&
          (**after_zero_override)["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:00" &&
          stitch_override_reloaded_config.ok() &&
          (*stitch_override_reloaded_config)["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:00" &&
          hm::get_node(stitch_override_reloaded.game_private_config(), "stitching.stitch_frame_time").has_value() &&
          (**after_zero_override)["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() ==
              "stitch-override-a" &&
          fractional_override_status.ok() && after_fractional_override.ok() && after_fractional_override->has_value() &&
          (**after_fractional_override)["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:00.500",
      "Runtime stitch-frame overrides must persist zero against a nonzero lower layer, persist nonzero, and preserve "
      "the "
      "pending generation owner");

  const fs::path backend_choices_baseline_root = root / "backend-choices-baseline";
  fs::create_directories(backend_choices_baseline_root);
  YAML::Node backend_choices_baseline =
      bundled_baseline.ok() ? YAML::Clone(bundled_baseline->values) : YAML::Node(YAML::NodeType::Map);
  backend_choices_baseline["stitching"]["control_point_matcher"] = "native-aliked-lightglue";
  backend_choices_baseline["stitching"]["mapping_backend"] = "magsac";
  backend_choices_baseline["stitching"]["run_autooptimizer"] = true;
  backend_choices_baseline["stitching"]["projection"] = "planar";
  std::ofstream(backend_choices_baseline_root / "baseline.yaml") << YAML::Dump(backend_choices_baseline) << '\n';
  const fs::path backend_choices_dir = games / "backend-choices";
  fs::create_directories(backend_choices_dir);
  fs::create_directories(backend_choices_dir / "_hockeymon");
  hm::Configurator backend_choices(
      "backend-choices", backend_choices_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_choices_configured = backend_choices.configure();
  const absl::Status backend_choices_persisted = backend_choices.persist_effective_stitching_backend_choices();
  auto backend_choices_private = hm::stitching::load_game_config_file(backend_choices_dir / "_hockeymon/config.yaml");
  ok &= expect(
      backend_choices_configured.ok() && backend_choices_persisted.ok() && backend_choices_private.ok() &&
          backend_choices_private->has_value() &&
          (**backend_choices_private)["stitching"]["control_point_matcher"].as<std::string>() ==
              "superpoint-lightglue" &&
          (**backend_choices_private)["stitching"]["mapping_backend"].as<std::string>() == "opencv-magsac" &&
          (**backend_choices_private)["stitching"]["projection"].as<std::string>() == "rectilinear" &&
          (**backend_choices_private)["stitching"]["run_autooptimizer"].as<bool>(),
      "Effective stitching algorithm/projection choices from lower config layers must be materialized into "
      "game-private config with canonical spellings");
  const fs::path backend_omitted_baseline_root = root / "backend-omitted-baseline";
  fs::create_directories(backend_omitted_baseline_root);
  YAML::Node backend_omitted_baseline =
      bundled_baseline.ok() ? YAML::Clone(bundled_baseline->values) : YAML::Node(YAML::NodeType::Map);
  backend_omitted_baseline["stitching"].remove("mapping_backend");
  backend_omitted_baseline["stitching"].remove("projection");
  backend_omitted_baseline["stitching"].remove("run_autooptimizer");
  std::ofstream(backend_omitted_baseline_root / "baseline.yaml") << YAML::Dump(backend_omitted_baseline) << '\n';
  const fs::path backend_omitted_dir = games / "backend-omitted";
  fs::create_directories(backend_omitted_dir);
  fs::create_directories(backend_omitted_dir / "_hockeymon");
  hm::Configurator backend_omitted(
      "backend-omitted", backend_omitted_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_omitted_configured = backend_omitted.configure();
  const absl::Status backend_omitted_persisted = backend_omitted.persist_effective_stitching_backend_choices();
  auto backend_omitted_private = hm::stitching::load_game_config_file(backend_omitted_dir / "_hockeymon/config.yaml");
  ok &= expect(
      backend_omitted_configured.ok() && backend_omitted_persisted.ok() && backend_omitted_private.ok() &&
          backend_omitted_private->has_value() &&
          (**backend_omitted_private)["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          (**backend_omitted_private)["stitching"]["projection"].as<std::string>() == "general-panini" &&
          (**backend_omitted_private)["stitching"]["run_autooptimizer"].as<bool>(),
      "Missing algorithm keys in an older baseline must materialize NONA and General Panini "
      "with automatic alignment enabled");
  backend_choices_baseline["stitching"]["mapping_backend"] = "affine-ransac";
  backend_choices_baseline["stitching"]["run_autooptimizer"] = false;
  std::ofstream(backend_choices_baseline_root / "baseline.yaml") << YAML::Dump(backend_choices_baseline) << '\n';
  hm::Configurator backend_choices_changed(
      "backend-choices", backend_choices_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_choices_changed_configured = backend_choices_changed.configure();
  const absl::Status backend_choices_changed_persisted =
      backend_choices_changed.persist_effective_stitching_backend_choices();
  auto backend_choices_changed_private =
      hm::stitching::load_game_config_file(backend_choices_dir / "_hockeymon/config.yaml");
  ok &= expect(
      backend_choices_changed_configured.ok() && backend_choices_changed_persisted.ok() &&
          backend_choices_changed_private.ok() && backend_choices_changed_private->has_value() &&
          (**backend_choices_changed_private)["stitching"]["mapping_backend"].as<std::string>() ==
              "opencv-affine-ransac" &&
          (**backend_choices_changed_private)["stitching"]["projection"].as<std::string>() == "rectilinear" &&
          !(**backend_choices_changed_private)["stitching"]["run_autooptimizer"].as<bool>(),
      "Generated game-private stitching algorithm/projection choices must not mask later lower-layer config changes");

  const fs::path incompatible_projection_root = root / "incompatible-projection-baseline";
  fs::create_directories(incompatible_projection_root);
  YAML::Node incompatible_projection_baseline = YAML::Clone(backend_choices_baseline);
  incompatible_projection_baseline["stitching"]["mapping_backend"] = "opencv-magsac";
  incompatible_projection_baseline["stitching"]["projection"] = "cylindrical";
  std::ofstream(incompatible_projection_root / "baseline.yaml") << YAML::Dump(incompatible_projection_baseline) << '\n';
  fs::create_directories(games / "incompatible-projection");
  hm::Configurator incompatible_projection(
      "incompatible-projection", incompatible_projection_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status incompatible_projection_configured = incompatible_projection.configure();
  const absl::Status incompatible_projection_status = incompatible_projection_configured.ok()
      ? incompatible_projection.persist_effective_stitching_backend_choices()
      : incompatible_projection_configured;
  ok &= expect(
      absl::IsInvalidArgument(incompatible_projection_status) &&
          std::string(incompatible_projection_status.message()).find("supports only rectilinear output") !=
              std::string::npos,
      "An explicitly incompatible YAML mapping backend/projection pair must fail configuration");

  const fs::path nona_projection_root = root / "nona-projection-baseline";
  fs::create_directories(nona_projection_root);
  YAML::Node nona_projection_baseline = YAML::Clone(backend_choices_baseline);
  nona_projection_baseline["stitching"]["mapping_backend"] = "nona";
  nona_projection_baseline["stitching"]["projection"] = "cylindrical";
  nona_projection_baseline["stitching"]["run_autooptimizer"] = true;
  std::ofstream(nona_projection_root / "baseline.yaml") << YAML::Dump(nona_projection_baseline) << '\n';
  fs::create_directories(games / "nona-projection");
  hm::Configurator nona_projection(
      "nona-projection", nona_projection_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status nona_projection_configured = nona_projection.configure();
  const absl::Status nona_projection_status = nona_projection_configured.ok()
      ? nona_projection.persist_effective_stitching_backend_choices()
      : nona_projection_configured;
  ok &= expect(nona_projection_status.ok(), "Nona must accept supported non-rectilinear YAML projections");
  const fs::path backend_cli_dir = games / "backend-cli";
  fs::create_directories(backend_cli_dir);
  fs::create_directories(backend_cli_dir / "_hockeymon");
  YAML::Node backend_cli_private(YAML::NodeType::Map);
  backend_cli_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  backend_cli_private["stitching"]["mapping_backend"] = "opencv-affine-ransac";
  backend_cli_private["stitching"]["run_autooptimizer"] = false;
  ok &= expect(
      hm::stitching::publish_game_config(backend_cli_dir, YAML::Dump(backend_cli_private) + "\n").ok(),
      "backend CLI fixture must publish");
  hm::Configurator backend_cli("backend-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_cli_configured = backend_cli.configure();
  const absl::Status backend_cli_option = backend_cli.apply_config_item("stitching.mapping_backend", "opencv-magsac");
  const absl::Status backend_cli_autooptimizer = backend_cli.apply_config_item("stitching.run_autooptimizer", "true");
  const absl::Status backend_cli_persisted = backend_cli.persist_effective_stitching_backend_choices();
  auto backend_cli_generated = hm::stitching::load_game_config_file(backend_cli_dir / "_hockeymon/config.yaml");
  hm::Configurator backend_cli_repeated("backend-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_cli_repeated_configured = backend_cli_repeated.configure();
  const absl::Status backend_cli_repeated_option =
      backend_cli_repeated.apply_config_item("stitching.mapping_backend", "opencv-magsac");
  const absl::Status backend_cli_repeated_autooptimizer =
      backend_cli_repeated.apply_config_item("stitching.run_autooptimizer", "true");
  const absl::Status backend_cli_repeated_persisted =
      backend_cli_repeated.persist_effective_stitching_backend_choices();
  auto backend_cli_repeated_generated =
      hm::stitching::load_game_config_file(backend_cli_dir / "_hockeymon/config.yaml");
  hm::Configurator backend_cli_reloaded("backend-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_cli_reconfigured = backend_cli_reloaded.configure();
  const absl::Status backend_cli_restored = backend_cli_reloaded.persist_effective_stitching_backend_choices();
  auto backend_cli_final = hm::stitching::load_game_config_file(backend_cli_dir / "_hockeymon/config.yaml");
  ok &= expect(
      backend_cli_configured.ok() && backend_cli_option.ok() && backend_cli_autooptimizer.ok() &&
          backend_cli_persisted.ok() && backend_cli_generated.ok() && backend_cli_generated->has_value() &&
          (**backend_cli_generated)["stitching"]["mapping_backend"].as<std::string>() == "opencv-magsac" &&
          (**backend_cli_generated)["stitching"]["projection"].as<std::string>() == "rectilinear" &&
          (**backend_cli_generated)["stitching"]["run_autooptimizer"].as<bool>() &&
          (**backend_cli_generated)["hstream_ui"]["generated_stitching_backend_choices"]["projection"]
                  .as<std::string>() == "rectilinear" &&
          (**backend_cli_generated)["hstream_ui"]["generated_stitching_backend_choices"]["previous_mapping_backend"]
                  .as<std::string>() == "opencv-affine-ransac" &&
          !(**backend_cli_generated)["hstream_ui"]["generated_stitching_backend_choices"]["previous_run_autooptimizer"]
               .as<bool>() &&
          backend_cli_repeated_configured.ok() && backend_cli_repeated_option.ok() &&
          backend_cli_repeated_autooptimizer.ok() && backend_cli_repeated_persisted.ok() &&
          backend_cli_repeated_generated.ok() && backend_cli_repeated_generated->has_value() &&
          (**backend_cli_repeated_generated)["hstream_ui"]["generated_stitching_backend_choices"]
                                            ["previous_mapping_backend"]
                                                .as<std::string>() == "opencv-affine-ransac" &&
          backend_cli_reconfigured.ok() && backend_cli_restored.ok() && backend_cli_final.ok() &&
          backend_cli_final->has_value() &&
          (**backend_cli_final)["stitching"]["mapping_backend"].as<std::string>() == "opencv-affine-ransac" &&
          !(**backend_cli_final)["stitching"]["run_autooptimizer"].as<bool>() &&
          !hm::get_node(**backend_cli_final, "hstream_ui.generated_stitching_backend_choices").has_value(),
      "CLI materialization must preserve and restore an existing explicit game-private stitching backend choice");

  for (const std::string override_value : {"null", "[0, 0, 0]", "[0, -23.8, 4.3]"}) {
    const std::string game =
        override_value == "null" ? "rink-inherited" : (override_value == "[0, 0, 0]" ? "rink-zero" : "rink-equal");
    const fs::path rink_dir = games / game;
    fs::create_directories(rink_dir);
    fs::create_directories(rink_dir / "_hockeymon");
    YAML::Node rink_private =
        YAML::Load("stitching: {rink_config: vallco, projection_framing: {rotation_degrees: " + override_value + "}}");
    ok &= expect(
        hm::stitching::publish_game_config(rink_dir, YAML::Dump(rink_private) + "\n").ok(),
        "rink persistence fixture must publish");
    for (int iteration = 0; iteration < 2; ++iteration) {
      hm::Configurator rink_configurator(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto configured = rink_configurator.configure();
      const auto persisted = rink_configurator.persist_effective_stitching_backend_choices();
      const auto loaded = hm::stitching::load_game_config_file(rink_dir / "_hockeymon/config.yaml");
      if (!configured.ok() || !persisted.ok())
        std::cerr << game << ": configure=" << configured << " persist=" << persisted << "\n";
      ok &= expect(
          configured.ok() && persisted.ok() && loaded.ok() && loaded->has_value(),
          "rink defaults and explicit rotations must survive repeated backend materialization");
      if (!loaded.ok() || !loaded->has_value())
        continue;
      const auto framing = hm::stitching::read_stitch_projection_framing(**loaded);
      const bool inherited = override_value == "null";
      ok &= expect(
          framing.ok() && framing->rotation_inherited == inherited &&
              framing->rotation_degrees[1] == (game == "rink-zero" ? 0 : -23.8),
          "backend persistence must retain rotation inheritance and explicit overrides, including zero");
    }
  }

  for (const std::string rink_id : {"vallco", "custom-rink"}) {
    const std::string game = "rink-overlay-" + rink_id;
    const fs::path rink_dir = games / game;
    fs::create_directories(rink_dir);
    fs::create_directories(rink_dir / "_hockeymon");
    YAML::Node fixture = YAML::Load("stitching: {rink_config: " + rink_id + "}");
    ok &= expect(
        hm::stitching::publish_game_config(rink_dir, YAML::Dump(fixture)).ok(), "custom rink fixture must publish");
    for (double pitch : {-40, -41}) {
      const fs::path overlay_path = root / (game + ".yaml");
      std::ofstream(overlay_path) << "stitching: {rink_configs: {" << rink_id
                                  << ": {display_name: Custom rink, rotation_degrees: [0, " << pitch << ", 0]}}}\n";
      hm::Configurator custom_rink(game, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto configured = custom_rink.configure();
      const bool overlaid = custom_rink.overlay_config("", overlay_path.string());
      const auto persisted = custom_rink.persist_effective_stitching_backend_choices();
      const auto loaded = hm::stitching::load_game_config_file(rink_dir / "_hockeymon/config.yaml");
      ok &= expect(
          configured.ok() && overlaid && persisted.ok() && loaded.ok() && loaded->has_value(),
          "built-in overrides and new profiles from config overlays must reach private workers");
      if (loaded.ok() && loaded->has_value()) {
        const auto framing = hm::stitching::read_stitch_projection_framing(**loaded);
        ok &= expect(
            framing.ok() && framing->rotation_inherited && framing->rotation_degrees[1] == pitch,
            "restarting with a changed overlay profile must refresh inherited worker rotation");
      }
    }
  }
  const fs::path generated_zero_dir = games / "rink-generated-zero";
  fs::create_directories(generated_zero_dir);
  fs::create_directories(generated_zero_dir / "_hockeymon");
  ok &= expect(
      hm::stitching::publish_game_config(generated_zero_dir, "stitching: {rink_config: vallco}\n").ok(),
      "generated zero fixture must publish");
  hm::Configurator generated_zero("rink-generated-zero", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto zero_configured = generated_zero.configure();
  const auto zero_persisted = generated_zero.persist_effective_stitching_backend_choices();
  YAML::Node zero_edited = YAML::LoadFile((generated_zero_dir / "_hockeymon/config.yaml").string());
  zero_edited["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Load("[0, 0, 0]");
  ok &= expect(
      hm::stitching::publish_game_config(generated_zero_dir, YAML::Dump(zero_edited)).ok(),
      "explicit zero edit must publish");
  hm::Configurator zero_reloaded("rink-generated-zero", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto zero_reconfigured = zero_reloaded.configure();
  const auto zero_repersisted = zero_reloaded.persist_effective_stitching_backend_choices();
  const auto zero_saved = hm::stitching::read_stitch_projection_framing(
      YAML::LoadFile((generated_zero_dir / "_hockeymon/config.yaml").string()));
  ok &= expect(
      zero_configured.ok() && zero_persisted.ok() && zero_reconfigured.ok() && zero_repersisted.ok() &&
          zero_saved.ok() && !zero_saved->rotation_inherited && zero_saved->rotation_degrees[1] == 0,
      "an explicit zero added to generated framing must survive restoration and subsequent persistence");

  const fs::path framing_cli_dir = games / "framing-cli";
  fs::create_directories(framing_cli_dir);
  fs::create_directories(framing_cli_dir / "_hockeymon");
  YAML::Node framing_cli_private(YAML::NodeType::Map);
  framing_cli_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  framing_cli_private["stitching"]["mapping_backend"] = "opencv-magsac";
  framing_cli_private["stitching"]["projection"] = "rectilinear";
  framing_cli_private["stitching"]["run_autooptimizer"] = false;
  framing_cli_private["stitching"]["projection_framing"] =
      YAML::Load("{auto_fov: true, horizontal_fov: 185, auto_canvas: false, auto_crop: true}");
  const absl::Status framing_cli_published =
      hm::stitching::publish_game_config(framing_cli_dir, YAML::Dump(framing_cli_private) + "\n");
  hm::Configurator framing_cli("framing-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status framing_cli_configured = framing_cli.configure();
  const std::vector<absl::Status> framing_cli_options = {
      framing_cli.apply_config_item("stitching.projection_framing.auto_fov", "false"),
      framing_cli.apply_config_item("stitching.projection_framing.horizontal_fov", "180"),
      framing_cli.apply_config_item("stitching.projection_framing.auto_canvas", "true"),
      framing_cli.apply_config_item("stitching.projection_framing.auto_crop", "false"),
  };
  const absl::Status framing_cli_persisted = framing_cli.persist_effective_stitching_backend_choices();
  auto framing_cli_generated = hm::stitching::load_game_config_file(framing_cli_dir / "_hockeymon/config.yaml");
  hm::Configurator framing_cli_reloaded("framing-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status framing_cli_reconfigured = framing_cli_reloaded.configure();
  const absl::Status framing_cli_restored = framing_cli_reloaded.persist_effective_stitching_backend_choices();
  auto framing_cli_final = hm::stitching::load_game_config_file(framing_cli_dir / "_hockeymon/config.yaml");
  const bool framing_options_ok = std::all_of(
      framing_cli_options.begin(), framing_cli_options.end(), [](const absl::Status& status) { return status.ok(); });
  ok &= expect(
      framing_cli_published.ok() && framing_cli_configured.ok() && framing_options_ok && framing_cli_persisted.ok() &&
          framing_cli_generated.ok() && framing_cli_generated->has_value() &&
          !(**framing_cli_generated)["stitching"]["projection_framing"]["auto_fov"].as<bool>() &&
          (**framing_cli_generated)["stitching"]["projection_framing"]["horizontal_fov"].as<double>() == 180.0 &&
          (**framing_cli_generated)["stitching"]["projection_framing"]["auto_canvas"].as<bool>() &&
          !(**framing_cli_generated)["stitching"]["projection_framing"]["auto_crop"].as<bool>() &&
          (**framing_cli_generated)["hstream_ui"]["generated_stitching_backend_choices"]["projection_framing"]
                                   ["horizontal_fov"]
                                       .as<double>() == 180.0 &&
          (**framing_cli_generated)["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_framing"]
                                   ["horizontal_fov"]
                                       .as<double>() == 185.0 &&
          framing_cli_reconfigured.ok() && framing_cli_restored.ok() && framing_cli_final.ok() &&
          framing_cli_final->has_value() &&
          (**framing_cli_final)["stitching"]["projection_framing"]["auto_fov"].as<bool>() &&
          (**framing_cli_final)["stitching"]["projection_framing"]["horizontal_fov"].as<double>() == 185.0 &&
          !(**framing_cli_final)["stitching"]["projection_framing"]["auto_canvas"].as<bool>() &&
          (**framing_cli_final)["stitching"]["projection_framing"]["auto_crop"].as<bool>() &&
          !hm::get_node(**framing_cli_final, "hstream_ui.generated_stitching_backend_choices").has_value(),
      "CLI projection-framing overrides must be tracked as one generated tuple and restore prior private values");

  const fs::path partial_framing_cli_dir = games / "partial-framing-cli";
  fs::create_directories(partial_framing_cli_dir);
  fs::create_directories(partial_framing_cli_dir / "_hockeymon");
  YAML::Node partial_framing_private(YAML::NodeType::Map);
  partial_framing_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  partial_framing_private["stitching"]["mapping_backend"] = "opencv-magsac";
  partial_framing_private["stitching"]["projection"] = "rectilinear";
  partial_framing_private["stitching"]["run_autooptimizer"] = false;
  partial_framing_private["stitching"]["projection_framing"]["auto_crop"] = true;
  const absl::Status partial_framing_published =
      hm::stitching::publish_game_config(partial_framing_cli_dir, YAML::Dump(partial_framing_private) + "\n");
  hm::Configurator partial_framing_cli(
      "partial-framing-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status partial_framing_configured = partial_framing_cli.configure();
  const absl::Status partial_framing_option =
      partial_framing_cli.apply_config_item("stitching.projection_framing.auto_crop", "false");
  const absl::Status partial_framing_persisted = partial_framing_cli.persist_effective_stitching_backend_choices();
  auto partial_framing_generated =
      hm::stitching::load_game_config_file(partial_framing_cli_dir / "_hockeymon/config.yaml");
  hm::Configurator partial_framing_reloaded(
      "partial-framing-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status partial_framing_reconfigured = partial_framing_reloaded.configure();
  const absl::Status partial_framing_restored = partial_framing_reloaded.persist_effective_stitching_backend_choices();
  auto partial_framing_final = hm::stitching::load_game_config_file(partial_framing_cli_dir / "_hockeymon/config.yaml");
  const auto partial_previous_framing = partial_framing_generated.ok() && partial_framing_generated->has_value()
      ? hm::get_node(
            **partial_framing_generated, "hstream_ui.generated_stitching_backend_choices.previous_projection_framing")
      : std::nullopt;
  const auto restored_partial_framing = partial_framing_final.ok() && partial_framing_final->has_value()
      ? hm::get_node(**partial_framing_final, "stitching.projection_framing")
      : std::nullopt;
  ok &= expect(
      partial_framing_published.ok() && partial_framing_configured.ok() && partial_framing_option.ok() &&
          partial_framing_persisted.ok() && partial_previous_framing.has_value() && partial_previous_framing->IsMap() &&
          partial_previous_framing->size() == 1 && (*partial_previous_framing)["auto_crop"].as<bool>() &&
          partial_framing_reconfigured.ok() && partial_framing_restored.ok() && restored_partial_framing.has_value() &&
          restored_partial_framing->IsMap() && restored_partial_framing->size() == 1 &&
          (*restored_partial_framing)["auto_crop"].as<bool>() &&
          !hm::get_node(**partial_framing_final, "hstream_ui.generated_stitching_backend_choices").has_value(),
      "Generated framing restoration must preserve a partial private map so omitted fields continue inheriting");

  // A claimed NONA worker reads the materialized private tuple directly. Keep
  // that tuple complete while retaining the original partial framing for reload.
  const fs::path partial_claim_dir = games / "partial-framing-claim";
  fs::create_directories(partial_claim_dir);
  YAML::Node partial_claim_private = YAML::Clone(partial_framing_private);
  partial_claim_private["stitching"]["mapping_backend"] = "nona";
  partial_claim_private["stitching"]["projection"] = "general-panini";
  partial_claim_private["stitching"]["run_autooptimizer"] = true;
  partial_claim_private["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  partial_claim_private["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "partial-framing-owner";
  const auto partial_claim_published =
      hm::stitching::publish_game_config(partial_claim_dir, YAML::Dump(partial_claim_private) + "\n");
  hm::Configurator partial_claim("partial-framing-claim", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto partial_claim_loaded = partial_claim.configure();
  const auto partial_claim_saved = partial_claim.persist_effective_stitching_backend_choices("partial-framing-owner");
  const auto partial_claim_repeated =
      partial_claim.persist_effective_stitching_backend_choices("partial-framing-owner");
  auto partial_claim_worker = hm::stitching::load_game_config_file(partial_claim_dir / "_hockeymon/config.yaml");
  const auto worker_framing = partial_claim_worker.ok() && partial_claim_worker->has_value()
      ? hm::get_node(**partial_claim_worker, "stitching.projection_framing")
      : std::nullopt;
  const auto claimed_framing = partial_claim_worker.ok() && partial_claim_worker->has_value()
      ? hm::get_node(**partial_claim_worker, "hstream_ui.stitching_calibration.backend_generation.projection_framing")
      : std::nullopt;
  hm::Configurator partial_claim_reload(
      "partial-framing-claim", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const auto partial_claim_reloaded = partial_claim_reload.configure();
  const auto partial_claim_restored = partial_claim_reload.persist_effective_stitching_backend_choices();
  auto partial_claim_final = hm::stitching::load_game_config_file(partial_claim_dir / "_hockeymon/config.yaml");
  const auto claim_restored_framing = partial_claim_final.ok() && partial_claim_final->has_value()
      ? hm::get_node(**partial_claim_final, "stitching.projection_framing")
      : std::nullopt;
  if (!partial_claim_saved.ok() || !partial_claim_repeated.ok())
    std::cerr << "Partial framing worker claim: " << partial_claim_saved << "; repeated: " << partial_claim_repeated
              << '\n';
  ok &= expect(
      partial_claim_published.ok() && partial_claim_loaded.ok() && partial_claim_saved.ok() &&
          partial_claim_repeated.ok() && worker_framing && claimed_framing &&
          (*worker_framing)["auto_fov"].as<bool>() &&
          (*worker_framing)["horizontal_fov"].as<double>() == (*claimed_framing)["horizontal_fov"].as<double>() &&
          partial_claim_reloaded.ok() && partial_claim_restored.ok() && claim_restored_framing &&
          claim_restored_framing->IsMap() && claim_restored_framing->size() == 1 &&
          (*claim_restored_framing)["auto_crop"].as<bool>(),
      "A claimed worker must receive effective framing while reload restores the original partial private intent");

  const fs::path malformed_backend_dir = games / "malformed-backend-cli";
  fs::create_directories(malformed_backend_dir);
  fs::create_directories(malformed_backend_dir / "_hockeymon");
  YAML::Node malformed_backend_private(YAML::NodeType::Map);
  malformed_backend_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  malformed_backend_private["stitching"]["mapping_backend"] = "opencv-affine-ransac";
  malformed_backend_private["stitching"]["run_autooptimizer"] = "invalid";
  malformed_backend_private["hstream_ui"]["generated_stitching_backend_choices"]["control_point_matcher"] =
      "superpoint-lightglue";
  malformed_backend_private["hstream_ui"]["generated_stitching_backend_choices"]["mapping_backend"] =
      "opencv-affine-ransac";
  malformed_backend_private["hstream_ui"]["generated_stitching_backend_choices"]["run_autooptimizer"] = "invalid";
  ok &= expect(
      hm::stitching::publish_game_config(malformed_backend_dir, YAML::Dump(malformed_backend_private) + "\n").ok(),
      "malformed private backend fixture must publish");
  hm::Configurator malformed_backend_cli(
      "malformed-backend-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status malformed_backend_configured = malformed_backend_cli.configure();
  const absl::Status malformed_backend_mapping =
      malformed_backend_cli.apply_config_item("stitching.mapping_backend", "opencv-magsac");
  const absl::Status malformed_backend_autooptimizer =
      malformed_backend_cli.apply_config_item("stitching.run_autooptimizer", "false");
  const absl::Status malformed_backend_repaired = malformed_backend_cli.persist_effective_stitching_backend_choices();
  auto malformed_backend_after_repair =
      hm::stitching::load_game_config_file(malformed_backend_dir / "_hockeymon/config.yaml");
  hm::Configurator malformed_backend_restarted(
      "malformed-backend-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status malformed_backend_reconfigured = malformed_backend_restarted.configure();
  const absl::Status malformed_backend_restored =
      malformed_backend_restarted.persist_effective_stitching_backend_choices();
  auto malformed_backend_final = hm::stitching::load_game_config_file(malformed_backend_dir / "_hockeymon/config.yaml");
  ok &= expect(
      malformed_backend_configured.ok() && malformed_backend_mapping.ok() && malformed_backend_autooptimizer.ok() &&
          malformed_backend_repaired.ok() && malformed_backend_after_repair.ok() &&
          malformed_backend_after_repair->has_value() &&
          !hm::get_node(
               **malformed_backend_after_repair,
               "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend")
               .has_value() &&
          malformed_backend_reconfigured.ok() && malformed_backend_restored.ok() && malformed_backend_final.ok() &&
          malformed_backend_final->has_value() &&
          (**malformed_backend_final)["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          (**malformed_backend_final)["stitching"]["run_autooptimizer"].as<bool>() &&
          !hm::get_node(
               **malformed_backend_final, "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend")
               .has_value(),
      "A valid CLI override must repair malformed private optimizer provenance across a restart without throwing");

  const fs::path legacy_backend_dir = games / "legacy-generated-backend";
  fs::create_directories(legacy_backend_dir);
  fs::create_directories(legacy_backend_dir / "_hockeymon");
  YAML::Node legacy_backend_private(YAML::NodeType::Map);
  legacy_backend_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  legacy_backend_private["stitching"]["mapping_backend"] = "opencv-magsac";
  legacy_backend_private["hstream_ui"]["generated_stitching_backend_choices"]["control_point_matcher"] =
      "superpoint-lightglue";
  legacy_backend_private["hstream_ui"]["generated_stitching_backend_choices"]["mapping_backend"] = "opencv-magsac";
  ok &= expect(
      hm::stitching::publish_game_config(legacy_backend_dir, YAML::Dump(legacy_backend_private) + "\n").ok(),
      "legacy generated-backend fixture must publish");
  hm::Configurator legacy_backend_migration(
      "legacy-generated-backend", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status legacy_backend_configured = legacy_backend_migration.configure();
  const absl::Status legacy_backend_mapping =
      legacy_backend_migration.apply_config_item("stitching.mapping_backend", "opencv-affine-ransac");
  const absl::Status legacy_backend_autooptimizer =
      legacy_backend_migration.apply_config_item("stitching.run_autooptimizer", "false");
  const absl::Status legacy_backend_migrated = legacy_backend_migration.persist_effective_stitching_backend_choices();
  auto legacy_backend_after_migration =
      hm::stitching::load_game_config_file(legacy_backend_dir / "_hockeymon/config.yaml");
  hm::Configurator legacy_backend_restarted(
      "legacy-generated-backend", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status legacy_backend_reconfigured = legacy_backend_restarted.configure();
  const absl::Status legacy_backend_restored = legacy_backend_restarted.persist_effective_stitching_backend_choices();
  auto legacy_backend_final = hm::stitching::load_game_config_file(legacy_backend_dir / "_hockeymon/config.yaml");
  ok &= expect(
      legacy_backend_configured.ok() && legacy_backend_mapping.ok() && legacy_backend_autooptimizer.ok() &&
          legacy_backend_migrated.ok() && legacy_backend_after_migration.ok() &&
          legacy_backend_after_migration->has_value() &&
          !hm::get_node(
               **legacy_backend_after_migration,
               "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend")
               .has_value() &&
          legacy_backend_reconfigured.ok() && legacy_backend_restored.ok() && legacy_backend_final.ok() &&
          legacy_backend_final->has_value() &&
          (**legacy_backend_final)["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          (**legacy_backend_final)["stitching"]["run_autooptimizer"].as<bool>() &&
          !hm::get_node(
               **legacy_backend_final, "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend")
               .has_value(),
      "Legacy two-field generated backend provenance must migrate across two launches without restoring MAGSAC as "
      "user intent");

  const fs::path backend_generation_dir = games / "backend-generation";
  fs::create_directories(backend_generation_dir);
  fs::create_directories(backend_generation_dir / "_hockeymon");
  YAML::Node backend_generation_private(YAML::NodeType::Map);
  backend_generation_private["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  backend_generation_private["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "shared-generation-a";
  ok &= expect(
      hm::stitching::publish_game_config(backend_generation_dir, YAML::Dump(backend_generation_private) + "\n").ok(),
      "shared backend-generation fixture must publish");
  hm::Configurator first_backend_generation(
      "backend-generation", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  hm::Configurator second_backend_generation(
      "backend-generation", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status first_generation_configured = first_backend_generation.configure();
  const absl::Status second_generation_configured = second_backend_generation.configure();
  const absl::Status first_generation_backend =
      first_backend_generation.apply_config_item("stitching.mapping_backend", "opencv-magsac");
  const absl::Status first_generation_autooptimizer =
      first_backend_generation.apply_config_item("stitching.run_autooptimizer", "false");
  const absl::Status second_generation_backend =
      second_backend_generation.apply_config_item("stitching.mapping_backend", "opencv-affine-ransac");
  const absl::Status second_generation_autooptimizer =
      second_backend_generation.apply_config_item("stitching.run_autooptimizer", "false");
  g_setenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME", "1", TRUE);
  const absl::Status first_generation_interrupted =
      first_backend_generation.persist_effective_stitching_backend_choices("shared-generation-a");
  g_unsetenv("HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME");
  auto backend_generation_after_interruption =
      hm::stitching::load_game_config_file(backend_generation_dir / "_hockeymon/config.yaml");
  const absl::Status first_generation_reserved =
      first_backend_generation.persist_effective_stitching_backend_choices("shared-generation-a");
  const absl::Status second_generation_rejected =
      second_backend_generation.persist_effective_stitching_backend_choices("shared-generation-a");
  auto backend_generation_final =
      hm::stitching::load_game_config_file(backend_generation_dir / "_hockeymon/config.yaml");
  ok &= expect(
      first_generation_configured.ok() && second_generation_configured.ok() && first_generation_backend.ok() &&
          first_generation_autooptimizer.ok() && second_generation_backend.ok() &&
          second_generation_autooptimizer.ok() && !first_generation_interrupted.ok() &&
          backend_generation_after_interruption.ok() && backend_generation_after_interruption->has_value() &&
          !hm::get_node(**backend_generation_after_interruption, "stitching.mapping_backend").has_value() &&
          !hm::get_node(**backend_generation_after_interruption, "hstream_ui.generated_stitching_backend_choices")
               .has_value() &&
          !hm::get_node(**backend_generation_after_interruption, "hstream_ui.stitching_calibration.backend_generation")
               .has_value() &&
          first_generation_reserved.ok() && absl::IsAborted(second_generation_rejected) &&
          backend_generation_final.ok() && backend_generation_final->has_value() &&
          (**backend_generation_final)["stitching"]["mapping_backend"].as<std::string>() == "opencv-magsac" &&
          (**backend_generation_final)["hstream_ui"]["generated_stitching_backend_choices"]["mapping_backend"]
                  .as<std::string>() == "opencv-magsac" &&
          (**backend_generation_final)["hstream_ui"]["stitching_calibration"]["backend_generation"]["mapping_backend"]
                  .as<std::string>() == "opencv-magsac",
      "Backend provenance, worker tuple, and generation claim must publish atomically, and preloaded configurators "
      "must not share one invalidation ID with different backend tuples");

  const fs::path selected_generation_dir = games / "selected-frame-generation";
  fs::create_directories(selected_generation_dir);
  fs::create_directories(selected_generation_dir / "_hockeymon");
  // The selected plan and its early worker reservation must share the same
  // frozen source optics that launch will use, before any metadata discovery.
  const auto selected_fixture = player_selection_fixture(selected_generation_dir, 1, 0.0, true);
  ok &= expect(selected_fixture.ok(), "selected-frame Configurator fixture must bind real local source paths");
  if (selected_fixture.ok()) {
    const fs::path input_override_dir = games / "selected-frame-input-overrides";
    fs::create_directories(input_override_dir);
    fs::create_directories(input_override_dir / "_hockeymon");
    YAML::Node promoted = YAML::Clone(*selected_fixture);
    promoted["stitching"]["calibration_frame_count"] = 1;
    promoted["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
    promoted["hstream_ui"]["stitching_calibration"]["control_points"] = 1500;
    promoted["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    promoted["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "promoted-selection";
    const auto reset_promoted = [&]() {
      return hm::stitching::publish_game_config(input_override_dir, YAML::Dump(promoted) + "\n").ok();
    };
    for (const bool changed : {false, true}) {
      ok &= expect(reset_promoted(), "selected reference-time fixture must publish");
      hm::Configurator overridden(
          "selected-frame-input-overrides", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto loaded = overridden.configure();
      const auto before_override = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
      const auto reconciled = overridden.reconcile_stitch_frame_time_override(changed ? "00:00:09" : "00:00:08");
      const auto saved = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
      const auto persisted = overridden.persist_stitch_frame_time_override(changed ? "00:00:09" : "00:00:08");
      const auto after_persist = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
      ok &= expect(
          loaded.ok() &&
              (changed ? absl::IsFailedPrecondition(reconciled.status()) : reconciled.ok() && !*reconciled) &&
              (changed ? absl::IsFailedPrecondition(persisted) : persisted.ok()) &&
              YAML::Dump(saved) == YAML::Dump(before_override) &&
              YAML::Dump(after_persist) == YAML::Dump(before_override) &&
              hm::get_node(overridden.config(), "stitching.calibration_frame_selection").has_value() &&
              overridden.config()["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:08",
          "Reference-time changes must fail without changing the saved player frames; unchanged overrides must "
          "preserve the plan's stored anchor even when inherited settings make it redundant");
    }
    {
      // A promoted selection whose plan is anchored at 8 s, on a game that saves or inherits another
      // reference. A cleanup holds its reference to the plan's own. A launch keeps the rule it had:
      // its reference may not move off the saved or inherited one, whatever the plan's is, and one
      // that does not move leaves the launch's configuration as it loaded it. (A reserved capture's
      // reference would come between the saved and the inherited one; this game reserves none.)
      // The launch compares the plan's reference later, where it binds its capture.
      const fs::path rule_dir = games / "selected-reference-rule";
      fs::create_directories(rule_dir / "_hockeymon");
      const auto rule_fixture = player_selection_fixture(rule_dir, 1, 0.0, true, false);
      ok &= expect(rule_fixture.ok(), "Selected reference fixture must bind its source pair");
      if (rule_fixture.ok()) {
        YAML::Node rule_saved = YAML::Clone(*rule_fixture);
        rule_saved["stitching"]["calibration_frame_count"] = 1;
        rule_saved["hstream_ui"]["stitching_calibration"] =
            YAML::Load("{frame_count: 1, control_points: 1500, status: complete, invalidation_id: promoted-selection}");
        struct Answer {
          bool loaded;
          absl::StatusOr<bool> edit;
          std::string effective;
          bool file_unchanged;
        };
        const auto rule_path = rule_dir / "_hockeymon/config.yaml";
        const auto answer = [&](bool clean_only, const char* time, const std::string& owner) {
          const bool published = hm::stitching::publish_game_config(rule_dir, YAML::Dump(rule_saved) + "\n").ok();
          const auto before = YAML::Dump(YAML::LoadFile(rule_path.string()));
          hm::Configurator launch(
              "selected-reference-rule", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, clean_only);
          const bool loaded = published && launch.configure().ok();
          auto edit = clean_only ? launch.reconcile_clean_stitch_frame_time(time, owner)
                                 : launch.reconcile_stitch_frame_time_override(time, owner);
          return Answer{
              loaded,
              std::move(edit),
              hm::get_node_value(launch.config(), "stitching.stitch_frame_time", std::string()),
              YAML::Dump(YAML::LoadFile(rule_path.string())) == before};
        };
        const auto refused = [](const Answer& given) {
          return given.loaded && absl::IsFailedPrecondition(given.edit.status()) && given.file_unchanged;
        };
        const auto kept = [](const Answer& given) {
          return given.loaded && given.edit.ok() && !*given.edit && given.file_unchanged;
        };
        // Nothing saved, and the user's settings say 00:00:00 for these four.
        std::string user_bytes;
        {
          std::ifstream user_file(user_config_path);
          user_bytes.assign(std::istreambuf_iterator<char>(user_file), {});
        }
        YAML::Node user_zero = YAML::Load(user_bytes);
        user_zero["stitching"]["stitch_frame_time"] = "00:00:00";
        std::ofstream(user_config_path) << YAML::Dump(user_zero) << '\n';
        const auto launch_plan = answer(false, "00:00:08", {}), launch_inherited = answer(false, "00:00:00", {});
        const auto cleanup_plan = answer(true, "00:00:08", {}), cleanup_inherited = answer(true, "00:00:00", {});
        // The same two launches under a guard that names another generation.
        const char* const stale = "another-generation";
        const auto stale_plan = answer(false, "00:00:08", stale), stale_inherited = answer(false, "00:00:00", stale);
        std::ofstream(user_config_path) << user_bytes;
        // A saved reference, in a spelling of its own.
        rule_saved["stitching"]["stitch_frame_time"] = "00:00:07.000";
        const auto launch_saved = answer(false, "00:00:07", {}), cleanup_saved = answer(true, "00:00:07", {});
        for (const auto* given : {&launch_plan, &launch_inherited, &launch_saved})
          if (!given->edit.ok() && !absl::IsFailedPrecondition(given->edit.status()))
            std::cerr << "selected reference, launch: " << given->edit.status() << '\n';
        ok &= expect(
            refused(launch_plan) && kept(launch_inherited) && launch_inherited.effective == "00:00:00" &&
                kept(launch_saved) && launch_saved.effective == "00:00:07.000",
            "A launch without a reserved capture must hold its reference to the saved or inherited one while a "
            "frame selection is promoted, and keep the form it loaded");
        ok &= expect(
            kept(cleanup_plan) && refused(cleanup_inherited) && refused(cleanup_saved),
            "A cleanup must hold its reference to the promoted frame selection's own");
        // A launch compares its guard on a reserved capture or where its edit publishes, and this
        // game has neither: the selection's rule answers both launches as it does without a guard.
        for (const auto* given : {&stale_plan, &stale_inherited})
          if (!given->edit.ok() && !absl::IsFailedPrecondition(given->edit.status()))
            std::cerr << "selected reference, launch under another generation's guard: " << given->edit.status()
                      << '\n';
        ok &= expect(
            refused(stale_plan) && kept(stale_inherited),
            "A launch on a promoted frame selection must meet the selection's rule before it compares its guard");
      }
    }
    // A cleanup is about to keep or replace the selected plan it loaded, so settings another
    // writer saved since then stop it here. A launch goes on to the checks it always made.
    for (const bool clean_only : {false, true}) {
      ok &= expect(reset_promoted(), "selected concurrent-change fixture must publish");
      hm::Configurator launch(
          "selected-frame-input-overrides", baseline_root.string(), hm::Configurator::kUseConfigFileGpu, clean_only);
      const auto loaded = launch.configure();
      auto rewritten = YAML::Clone(promoted);
      rewritten["hstream_ui"]["keep"] = true;
      const bool published = hm::stitching::publish_game_config(input_override_dir, YAML::Dump(rewritten) + "\n").ok();
      const auto reconciled = clean_only ? launch.reconcile_clean_stitch_frame_time("00:00:08", {})
                                         : launch.reconcile_stitch_frame_time_override("00:00:08");
      ok &= expect(
          loaded.ok() && published &&
              (clean_only ? absl::IsAborted(reconciled.status()) : reconciled.ok() && !*reconciled),
          "Only a cleanup is stopped here by settings saved after it loaded a selected plan");
    }
    // The loader restores a generated backend choice in its working copy alone. A cleanup compares
    // the file with the document as it was loaded, so it does not take such a game for a changed one.
    {
      auto marked = YAML::Clone(promoted);
      marked["hstream_ui"]["generated_control_point_selection"]["generated"] = "legacy";
      const bool written = hm::stitching::publish_game_config(input_override_dir, YAML::Dump(marked) + "\n").ok();
      hm::Configurator cleaner(
          "selected-frame-input-overrides",
          baseline_root.string(),
          hm::Configurator::kUseConfigFileGpu,
          /*clean_only=*/true);
      const auto loaded = cleaner.configure();
      const auto reconciled = cleaner.reconcile_clean_stitch_frame_time("00:00:08", {});
      if (!reconciled.ok())
        std::cerr << "selected plan in a game with a generated backend choice: " << reconciled.status() << '\n';
      ok &= expect(
          written && loaded.ok() && reconciled.ok() && !*reconciled,
          "A cleanup must not take a backend choice that the loader restored in its own copy for settings saved "
          "after it loaded a selected plan");
    }
    // An active stitcher's stage resumes the pending solve it finds, so its cleanup compares that
    // solve with the launch's whole configuration. It does so too where a promoted selection holds
    // the reference to the plan's own and the edit starts nothing. The solve's limit is the game's
    // canonical one here, and the user's Defaults name another under the stamp's key.
    {
      auto resumed = YAML::Clone(promoted);
      resumed["hstream_ui"]["stitching_calibration"] =
          YAML::Load("{status: pending, invalidation_id: promoted-selection, stale_from: input, frame_count: 1}");
      resumed["stitching"]["control_point_limit"] = 750;
      const bool written = hm::stitching::publish_game_config(input_override_dir, YAML::Dump(resumed) + "\n").ok();
      const fs::path active_pipeline_path = root / "active-clean-stitching-pipeline.yaml";
      std::ofstream(active_pipeline_path) << "application:\n  complete-configuration: 1\nhmstitcher: {enable: 1}\n";
      const auto answer = [&](const char* defaults) {
        if (*defaults)
          std::ofstream(defaults_path) << defaults;
        hm::Configurator cleaner(
            "selected-frame-input-overrides",
            baseline_root.string(),
            hm::Configurator::kUseConfigFileGpu,
            /*clean_only=*/true);
        const bool ready =
            cleaner.configure().ok() && cleaner.underlay_config("pipeline", active_pipeline_path.string());
        auto reconciled = cleaner.reconcile_clean_stitch_frame_time("00:00:08", {});
        fs::remove(defaults_path);
        return std::pair(ready, std::move(reconciled));
      };
      const auto contradicted = answer("hstream_ui: {stitching_calibration: {control_points: 400}}\n");
      const auto agreed = answer("");
      if (!absl::IsAborted(contradicted.second.status()) || !agreed.second.ok())
        std::cerr << "active stitcher at a selected plan's own reference: under the Defaults "
                  << contradicted.second.status() << ", without them " << agreed.second.status() << '\n';
      ok &= expect(
          written && contradicted.first && absl::IsAborted(contradicted.second.status()) &&
              std::string(contradicted.second.status().message()).find("control-point limit changed before cleanup") !=
                  std::string::npos,
          "An active stitcher's cleanup at a selected plan's own reference must compare the solve it resumes with "
          "the launch's whole configuration");
      ok &= expect(
          agreed.first && agreed.second.ok() && !*agreed.second,
          "An active stitcher's cleanup at a selected plan's own reference must go on when its launch names what "
          "the solve has");
    }
    // The same when the other writer released the plan the cleanup loaded, or promoted one after
    // the cleanup loaded the game without any: either side's plan makes the cleanup compare.
    for (const bool promoted_first : {true, false}) {
      auto released = YAML::Clone(promoted);
      released["stitching"].remove("calibration_frame_selection");
      const auto& as_loaded = promoted_first ? promoted : released;
      const auto& saved_since = promoted_first ? released : promoted;
      const bool written = hm::stitching::publish_game_config(input_override_dir, YAML::Dump(as_loaded) + "\n").ok();
      hm::Configurator cleaner(
          "selected-frame-input-overrides",
          baseline_root.string(),
          hm::Configurator::kUseConfigFileGpu,
          /*clean_only=*/true);
      const auto loaded = cleaner.configure();
      const bool published =
          hm::stitching::publish_game_config(input_override_dir, YAML::Dump(saved_since) + "\n").ok();
      const auto reconciled = cleaner.reconcile_clean_stitch_frame_time("00:00:08", {});
      if (!absl::IsAborted(reconciled.status()))
        std::cerr << "selection " << (promoted_first ? "released" : "promoted")
                  << " after the cleanup loaded: " << reconciled.status() << '\n';
      ok &= expect(
          written && loaded.ok() && published && absl::IsAborted(reconciled.status()),
          "A cleanup must be stopped by a frame selection that was released or promoted after it loaded the game");
    }
    const char* previous_environment_count = g_getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
    const std::optional<std::string> saved_environment_count =
        previous_environment_count ? std::optional<std::string>(previous_environment_count) : std::nullopt;
    g_unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
    {
      const auto dir = games / "reserved-selected-frames";
      fs::create_directories(dir / "_hockeymon");
      const auto path = dir / "_hockeymon/config.yaml";
      auto selected = player_selection_fixture(dir);
      if (!expect(selected.ok(), "Reserved player selection must bind its source pair"))
        return 1;
      auto state = (*selected)["hstream_ui"]["stitching_calibration"];
      state["invalidation_id"] = "current-owner";
      state["backend_generation"]["invalidation_id"] = "current-owner";
      state["backend_generation"]["stitch_frame_time"] = "00:00:08";
      for (const char* status : {"pending", "complete"}) {
        state["status"] = status;
        std::ofstream(path) << *selected << '\n';
        const auto before = YAML::Dump(YAML::LoadFile(path.string()));
        hm::Configurator resumed(
            "reserved-selected-frames", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
        const bool loaded =
            resumed.configure().ok() && resumed.apply_config_item("stitching.calibration_frame_count", "2").ok();
        const auto changed = resumed.reconcile_stitch_frame_time_override("00:00:09", "current-owner");
        if (!absl::IsAborted(changed.status()))
          std::cerr << "Guarded selected-frame override returned " << changed.status() << '\n';
        ok &= expect(
            loaded && absl::IsAborted(changed.status()) && YAML::Dump(YAML::LoadFile(path.string())) == before,
            "Ordinary configuration must retain a guarded capture's reserved frame plan");
      }
    }
    // A launch's reference edit stamps the solve it starts with the worker's frame count where the
    // game records none. A worker value that is no count is refused before that stamp is saved.
    {
      const auto dir = games / "worker-count-launch";
      fs::create_directories(dir / "_hockeymon");
      const auto path = dir / "_hockeymon/config.yaml";
      const std::string finished =
          "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: solve, control_points: 750}}\n";
      for (const char* value : {"65", "0", "abc", "99999999999999999999999", "+3"}) {
        std::ofstream(path) << finished;
        g_setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", value, TRUE);
        hm::Configurator launch("worker-count-launch", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
        const bool loaded = launch.configure().ok();
        const auto edit = launch.reconcile_stitch_frame_time_override("00:00:02");
        g_unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
        std::ifstream after(path);
        const std::string saved{std::istreambuf_iterator<char>(after), {}};
        if (!loaded || !absl::IsInvalidArgument(edit.status()) || saved != finished)
          std::cerr << "launch's reference edit under a worker frame count of " << value << ": loaded " << loaded
                    << ", " << edit.status() << '\n'
                    << saved;
        ok &= expect(
            loaded && absl::IsInvalidArgument(edit.status()) && saved == finished,
            "A launch's reference edit must refuse a worker frame count that is no count before it saves a stamp");
      }
    }
    const fs::path no_count_dir = games / "selected-frame-missing-count";
    fs::create_directories(no_count_dir);
    fs::create_directories(no_count_dir / "_hockeymon");
    const auto no_count_fixture = player_selection_fixture(no_count_dir, 4);
    ok &= expect(no_count_fixture.ok(), "selected-frame count fallback fixture must validate");
    if (no_count_fixture.ok()) {
      YAML::Node no_count_config = YAML::Clone(*no_count_fixture);
      no_count_config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
      const std::string no_count_contents = YAML::Dump(no_count_config);
      fs::remove(no_count_dir / "source-left.bin");
      fs::remove(no_count_dir / "source-right.bin");
      for (const char* path :
           {"stitching.calibration_frame_count",
            "hstream_ui.stitching_calibration.frame_count",
            "pipeline.hmstitcher.calibration_frame_count",
            "pipeline.hmstitcher.calibration-frame-count"}) {
        ok &= expect(
            hm::stitching::publish_game_config(no_count_dir, no_count_contents + "\n").ok(),
            "selected-frame count fallback fixture must publish");
        hm::Configurator same_count(
            "selected-frame-missing-count", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
        const auto loaded = same_count.configure();
        const auto before_override = YAML::LoadFile((no_count_dir / "_hockeymon/config.yaml").string());
        const auto applied = same_count.apply_config_item(path, "4");
        const auto reconciled = hm::ConfiguratorTestAccess::reconcile_selected_frame_count_override(&same_count);
        const auto saved = YAML::LoadFile((no_count_dir / "_hockeymon/config.yaml").string());
        const auto saved_fingerprint = hm::stitching::player_frame_selection_fingerprint(saved);
        const auto expected_fingerprint = hm::stitching::player_frame_selection_fingerprint(no_count_config);
        ok &= expect(
            loaded.ok() && applied.ok() && reconciled.ok() && YAML::Dump(saved) == YAML::Dump(before_override) &&
                saved_fingerprint.ok() && expected_fingerprint.ok() && *saved_fingerprint == *expected_fingerprint &&
                hm::get_node(same_count.config(), "stitching.calibration_frame_selection").has_value() &&
                same_count.config()["stitching"]["calibration_frame_count"].as<int>() == 4 &&
                same_count.config()["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 4 &&
                same_count.config()["pipeline"]["hmstitcher"]["calibration-frame-count"].as<int>() == 4 &&
                !hm::get_node(same_count.config(), "pipeline.hmstitcher.calibration_frame_count").has_value(),
            "An explicit count matching the plan must retain it and normalize runtime aliases without saved count "
            "bookkeeping or source media");
      }
    }
    for (const char* path : {"stitching.calibration_frame_count", "pipeline.hmstitcher.calibration-frame-count"}) {
      for (const bool changed : {false, true}) {
        ok &= expect(reset_promoted(), "selected frame-count fixture must publish");
        hm::Configurator overridden(
            "selected-frame-input-overrides", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
        const auto loaded = overridden.configure();
        const auto applied = overridden.apply_config_item(path, changed ? "4" : "1");
        const auto reconciled = hm::ConfiguratorTestAccess::reconcile_selected_frame_count_override(&overridden);
        const auto saved = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
        ok &= expect(
            loaded.ok() && applied.ok() && reconciled.ok() &&
                hm::get_node(saved, "stitching.calibration_frame_selection").has_value() == !changed &&
                hm::get_node(overridden.config(), "stitching.calibration_frame_selection").has_value() == !changed &&
                saved["stitching"]["calibration_frame_count"].as<int>() == (changed ? 4 : 1) &&
                saved["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == (changed ? 4 : 1) &&
                saved["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() ==
                    (changed ? "pending" : "complete") &&
                (!changed || saved["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>() == "input"),
            "Canonical/native CLI frame-count changes must atomically clear the plan and synchronize both saved counts");
      }
    }
    for (const char* path : {"stitching.calibration_frame_count", "pipeline.hmstitcher.calibration-frame-count"}) {
      for (const bool explicit_owner : {false, true}) {
        for (const bool changed_time : {false, true}) {
          ok &= expect(reset_promoted(), "combined selected-frame input fixture must publish");
          hm::Configurator combined(
              "selected-frame-input-overrides", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
          const auto loaded = combined.configure();
          const auto applied = combined.apply_config_item(path, "4");
          const auto mapped = combined.apply_supported_baseline_mappings();
          const std::string expected_owner = explicit_owner ? "promoted-selection" : "";
          const std::string requested_time = changed_time ? "00:00:09" : "00:00:08";
          // PipelineApp reconciles the reference time before complete_configuration().
          const auto reconciled = combined.reconcile_stitch_frame_time_override(requested_time, expected_owner);
          const auto saved = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
          // The unchanged time matches the user overlay, so reconciliation removes
          // its redundant game override while keeping the effective timestamp.
          const auto saved_time = hm::get_node(saved, "stitching.stitch_frame_time");
          const std::string owner = saved["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>();
          const auto repeated = combined.reconcile_stitch_frame_time_override(requested_time, expected_owner);
          const auto after_repeat = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
          ok &= expect(
              loaded.ok() && applied.ok() && mapped.ok() && reconciled.ok() && *reconciled == changed_time &&
                  repeated.ok() && !*repeated &&
                  !hm::get_node(saved, "stitching.calibration_frame_selection").has_value() &&
                  !hm::get_node(combined.config(), "stitching.calibration_frame_selection").has_value() &&
                  saved_time.has_value() == changed_time &&
                  (!saved_time || saved_time->as<std::string>() == requested_time) &&
                  combined.config()["stitching"]["stitch_frame_time"].as<std::string>() == requested_time &&
                  saved["stitching"]["calibration_frame_count"].as<int>() == 4 &&
                  saved["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 4 &&
                  combined.config()["stitching"]["calibration_frame_count"].as<int>() == 4 &&
                  combined.config()["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 4 &&
                  combined.config()["pipeline"]["hmstitcher"]["calibration-frame-count"].as<int>() == 4 &&
                  saved["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "pending" &&
                  saved["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>() == "input" &&
                  !owner.empty() && (explicit_owner ? owner == expected_owner : owner != "promoted-selection") &&
                  after_repeat["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() == owner,
              "Combined reference/count overrides must synchronize counts before clearing the plan and retain their "
              "generation owner on retry");
        }
      }
    }
    ok &= expect(reset_promoted(), "superseded combined input fixture must publish");
    hm::Configurator stale_combined(
        "selected-frame-input-overrides", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const auto stale_combined_loaded = stale_combined.configure();
    const auto stale_combined_applied = stale_combined.apply_config_item("stitching.calibration_frame_count", "4");
    const auto stale_combined_result =
        stale_combined.reconcile_stitch_frame_time_override("00:00:09", "superseded-selection");
    const auto stale_combined_saved = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
    ok &= expect(
        stale_combined_loaded.ok() && stale_combined_applied.ok() && absl::IsAborted(stale_combined_result.status()) &&
            stale_combined_saved["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:08" &&
            stale_combined_saved["stitching"]["calibration_frame_count"].as<int>() == 1 &&
            hm::get_node(stale_combined_saved, "stitching.calibration_frame_selection").has_value(),
        "A superseded owner must not publish either combined input override");
    for (const bool changed : {false, true}) {
      ok &= expect(reset_promoted(), "conflicting CLI alias fixture must publish");
      hm::Configurator aliases(
          "selected-frame-input-overrides", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      const auto loaded = aliases.configure();
      const auto canonical = aliases.apply_config_item("stitching.calibration_frame_count", "ignored-invalid-value");
      const auto native = aliases.apply_config_item("pipeline.hmstitcher.calibration-frame-count", changed ? "4" : "1");
      const auto reconciled = hm::ConfiguratorTestAccess::reconcile_selected_frame_count_override(&aliases);
      const auto saved = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
      ok &= expect(
          loaded.ok() && canonical.ok() && native.ok() && reconciled.ok() &&
              aliases.config()["stitching"]["calibration_frame_count"].as<int>() == (changed ? 4 : 1) &&
              aliases.config()["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == (changed ? 4 : 1) &&
              hm::get_node(saved, "stitching.calibration_frame_selection").has_value() == !changed,
          "A same-layer native count must win over the canonical alias, parsing only the winning value");
    }
    ok &= expect(reset_promoted(), "concurrent selected-frame override fixture must publish");
    hm::Configurator superseded(
        "selected-frame-input-overrides", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const auto superseded_loaded = superseded.configure();
    const auto superseded_applied = superseded.apply_config_item("stitching.calibration_frame_count", "4");
    YAML::Node replacement = YAML::Clone(promoted);
    replacement["stitching"].remove("calibration_frame_selection");
    ok &= expect(
        hm::stitching::publish_game_config(input_override_dir, YAML::Dump(replacement) + "\n").ok(),
        "concurrent plan replacement must publish");
    const auto superseded_status = hm::ConfiguratorTestAccess::reconcile_selected_frame_count_override(&superseded);
    const auto after_superseded = YAML::LoadFile((input_override_dir / "_hockeymon/config.yaml").string());
    ok &= expect(
        superseded_loaded.ok() && superseded_applied.ok() && absl::IsAborted(superseded_status) &&
            after_superseded["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 1,
        "A stale CLI count override must not overwrite a concurrently replaced selected plan");
    if (saved_environment_count)
      g_setenv("HM_STITCH_CALIBRATION_FRAME_COUNT", saved_environment_count->c_str(), TRUE);
    else
      g_unsetenv("HM_STITCH_CALIBRATION_FRAME_COUNT");

    const auto compact = player_selection_fixture(selected_generation_dir, 1, 0.0, true, false);
    if (!expect(compact.ok(), "Inherited frame selection must bind the original pair"))
      return 1;
    YAML::Node selected_private = YAML::Clone(*compact);
    const std::string generation = "selected-frame-generation-a";
    selected_private["pipeline"]["application"]["complete-configuration"] = 1;
    selected_private["pipeline"]["hmstitcher"]["enable"] = 1;
    selected_private["pipeline"]["hmplaycropper"]["enable"] = 0;
    selected_private["pipeline"]["ds-playtracker"]["enable"] = 0;
    selected_private["pipeline"]["vpplaytracker"]["enable"] = 0;
    selected_private["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    selected_private["hstream_ui"]["stitching_calibration"]["invalidation_id"] = generation;
    selected_private["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
    selected_private["hstream_ui"]["stitching_calibration"]["control_points"] = 1500;
    selected_private["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
    selected_private["stitching"]["calibration_frame_count"] = 1;
    // Stop after launch claim validation and before media decoding/model work.
    selected_private["stitching"]["sync_method"] = "invalid-after-generation-validation";
    const auto published =
        hm::stitching::publish_game_config(selected_generation_dir, YAML::Dump(selected_private) + "\n");
    hm::Configurator selected_generation(
        "selected-frame-generation", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const auto loaded = selected_generation.configure();
    const auto requested = selected_generation.apply_config_item("stitching.stitch_frame_time", "00:00:08");
    const auto persisted = selected_generation.persist_effective_stitching_backend_choices(generation, 5 * GST_SECOND);
    const auto persisted_again =
        selected_generation.persist_effective_stitching_backend_choices(generation, 9 * GST_SECOND);
    const auto after = hm::stitching::load_game_config_file(selected_generation_dir / "_hockeymon/config.yaml");
    const auto expected_fingerprint = hm::stitching::player_frame_selection_fingerprint(selected_private);
    const auto claimed = after.ok() && after->has_value()
        ? hm::get_node(
              **after, "hstream_ui.stitching_calibration.backend_generation.calibration_frame_selection_fingerprint")
        : std::optional<YAML::Node>();
    ok &= expect(
        published.ok() && loaded.ok() && requested.ok() && persisted.ok() && persisted_again.ok() && claimed &&
            expected_fingerprint.ok() && claimed->as<std::string>() == *expected_fingerprint &&
            hm::stitching::bound_stitch_frame_time(**after) == "00:00:08" &&
            !hm::get_node(**after, "stitching.stitch_frame_time") &&
            hm::stitching::validate_player_frame_selection_sources(**after).ok(),
        "Native reservation must bind the inherited scan reference and preserve the promoted frame fingerprint");
    std::map<std::string, std::optional<std::string>> saved_environment;
    for (const char* key : {"HM_MAX_CONTROL_POINTS", "HM_STITCH_CALIBRATION_FRAME_COUNT"}) {
      const char* value = g_getenv(key);
      saved_environment[key] = value ? std::optional<std::string>(value) : std::nullopt;
      g_unsetenv(key);
    }
    const auto launch = selected_generation.complete_configuration(false, false, false, {}, false, -1.0);
    for (const auto& [key, value] : saved_environment) {
      if (value)
        g_setenv(key.c_str(), value->c_str(), TRUE);
      else
        g_unsetenv(key.c_str());
    }
    if (hm::ConfiguratorTestAccess::active_stitching_generation(selected_generation) != generation)
      std::cerr << "Selected-frame launch stopped before validating its generation: " << launch << '\n';
    ok &= expect(
        absl::IsInvalidArgument(launch) &&
            hm::ConfiguratorTestAccess::active_stitching_generation(selected_generation) == generation,
        "launch-time backend validation must include the same selected plan fingerprint as worker publication");
  }

  const fs::path invalid_backend_dir = games / "invalid-backend-cli";
  fs::create_directories(invalid_backend_dir);
  fs::create_directories(invalid_backend_dir / "_hockeymon");
  std::ofstream(invalid_backend_dir / "_hockeymon/seam_file.png") << "preserved seam\n";
  std::ofstream(invalid_backend_dir / "_hockeymon/mapping_0000.tif") << "preserved mapping\n";
  YAML::Node invalid_backend_private(YAML::NodeType::Map);
  invalid_backend_private["pipeline"]["application"]["complete-configuration"] = 1;
  invalid_backend_private["pipeline"]["hmstitcher"]["enable"] = 1;
  invalid_backend_private["stitching"]["mapping_backend"] = "opencv-magsac";
  invalid_backend_private["stitching"]["run_autooptimizer"] = false;
  invalid_backend_private["hstream_ui"]["stitching_calibration"]["control_points"] = 1500;
  invalid_backend_private["hstream_ui"]["stitching_calibration"]["frame_count"] = 1;
  invalid_backend_private["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  invalid_backend_private["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
  invalid_backend_private["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = false;
  invalid_backend_private["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "invalid-backend-a";
  ok &= expect(
      hm::stitching::publish_game_config(invalid_backend_dir, YAML::Dump(invalid_backend_private) + "\n").ok(),
      "invalid backend CLI fixture must publish");
  std::ifstream invalid_backend_before_stream(invalid_backend_dir / "_hockeymon/config.yaml", std::ios::binary);
  const std::string invalid_backend_before{
      std::istreambuf_iterator<char>(invalid_backend_before_stream), std::istreambuf_iterator<char>()};
  hm::Configurator invalid_backend_cli(
      "invalid-backend-cli", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status invalid_backend_configured = invalid_backend_cli.configure();
  const absl::Status invalid_backend_option =
      invalid_backend_cli.apply_config_item("stitching.mapping_backend", "nona");
  const absl::Status invalid_backend_autooptimizer =
      invalid_backend_cli.apply_config_item("stitching.run_autooptimizer", "false");
  const absl::Status invalid_backend_status = invalid_backend_cli.complete_configuration(
      /*force=*/false,
      /*clean_stitching_artifacts=*/false,
      /*clean_stitching_from_control_points=*/false,
      /*clean_expected_invalidation_id=*/{},
      /*show_render_sink=*/false,
      /*show_render_scale=*/-1.0);
  std::ifstream invalid_backend_after_stream(invalid_backend_dir / "_hockeymon/config.yaml", std::ios::binary);
  const std::string invalid_backend_after{
      std::istreambuf_iterator<char>(invalid_backend_after_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      invalid_backend_configured.ok() && invalid_backend_option.ok() && invalid_backend_autooptimizer.ok() &&
          absl::IsInvalidArgument(invalid_backend_status) &&
          std::string(invalid_backend_status.message()).find("requires stitching.run_autooptimizer=true") !=
              std::string::npos &&
          invalid_backend_after == invalid_backend_before &&
          fs::is_regular_file(invalid_backend_dir / "_hockeymon/seam_file.png") &&
          fs::is_regular_file(invalid_backend_dir / "_hockeymon/mapping_0000.tif"),
      "A direct NONA-without-autooptimizer override must fail before changing private config or cleaning artifacts");

  const fs::path backend_partial_baseline_root = root / "backend-partial-baseline";
  fs::create_directories(backend_partial_baseline_root);
  YAML::Node backend_partial_baseline = YAML::Clone(test_baseline);
  backend_partial_baseline["stitching"]["mapping_backend"] = "opencv-magsac";
  backend_partial_baseline["stitching"]["projection"] = "general-panini";
  backend_partial_baseline["stitching"]["run_autooptimizer"] = true;
  backend_partial_baseline["stitching"]["projection_parameters"]["general-panini"] = YAML::Load("[100, 0, 0]");
  std::ofstream(backend_partial_baseline_root / "baseline.yaml") << YAML::Dump(backend_partial_baseline) << '\n';
  const fs::path backend_partial_dir = games / "backend-partial";
  fs::create_directories(backend_partial_dir);
  fs::create_directories(backend_partial_dir / "_hockeymon");
  YAML::Node backend_partial_private(YAML::NodeType::Map);
  backend_partial_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  backend_partial_private["stitching"]["mapping_backend"] = "nona";
  ok &= expect(
      hm::stitching::publish_game_config(backend_partial_dir, YAML::Dump(backend_partial_private) + "\n").ok(),
      "backend partial fixture must publish");
  hm::Configurator backend_partial(
      "backend-partial", backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_partial_configured = backend_partial.configure();
  const absl::Status backend_partial_option =
      backend_partial.apply_config_item("stitching.mapping_backend", "opencv-magsac");
  const absl::Status backend_partial_persisted = backend_partial.persist_effective_stitching_backend_choices();
  hm::Configurator backend_partial_reloaded(
      "backend-partial", backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_partial_reconfigured = backend_partial_reloaded.configure();
  const absl::Status backend_partial_restored = backend_partial_reloaded.persist_effective_stitching_backend_choices();
  auto backend_partial_final = hm::stitching::load_game_config_file(backend_partial_dir / "_hockeymon/config.yaml");
  ok &= expect(
      backend_partial_configured.ok() && backend_partial_option.ok() && backend_partial_persisted.ok() &&
          backend_partial_reconfigured.ok() && backend_partial_restored.ok() && backend_partial_final.ok() &&
          backend_partial_final->has_value() &&
          (**backend_partial_final)["stitching"]["control_point_matcher"].as<std::string>() == "superpoint-lightglue" &&
          (**backend_partial_final)["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          (**backend_partial_final)["stitching"]["projection"].as<std::string>() == "general-panini" &&
          (**backend_partial_final)["stitching"]["run_autooptimizer"].as<bool>() &&
          (**backend_partial_final)["hstream_ui"]["generated_stitching_backend_choices"]
                                   ["previous_control_point_matcher"]
                                       .as<std::string>() == "superpoint-lightglue" &&
          (**backend_partial_final)["hstream_ui"]["generated_stitching_backend_choices"]["previous_mapping_backend"]
                  .as<std::string>() == "nona" &&
          !hm::get_node(**backend_partial_final, "hstream_ui.generated_stitching_backend_choices.previous_projection")
               .has_value() &&
          !hm::get_node(
               **backend_partial_final, "hstream_ui.generated_stitching_backend_choices.previous_run_autooptimizer")
               .has_value(),
      "Restoring a partial private backend choice must keep the complete effective worker tuple materialized and its "
      "provenance intact");
  backend_partial_baseline["stitching"]["projection_parameters"]["general-panini"][0] = 120;
  std::ofstream(backend_partial_baseline_root / "baseline.yaml") << YAML::Dump(backend_partial_baseline) << '\n';
  hm::Configurator backend_partial_parameter_changed(
      "backend-partial", backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_partial_parameter_configured = backend_partial_parameter_changed.configure();
  const absl::Status backend_partial_parameter_persisted =
      backend_partial_parameter_changed.persist_effective_stitching_backend_choices();
  auto backend_partial_parameter_final =
      hm::stitching::load_game_config_file(backend_partial_dir / "_hockeymon/config.yaml");
  ok &= expect(
      backend_partial_parameter_configured.ok() && backend_partial_parameter_persisted.ok() &&
          backend_partial_parameter_final.ok() && backend_partial_parameter_final->has_value() &&
          (**backend_partial_parameter_final)["stitching"]["projection_parameters"]["general-panini"][0].as<double>() ==
              120.0 &&
          (**backend_partial_parameter_final)["hstream_ui"]["generated_stitching_backend_choices"]
                                             ["projection_parameters"][0]
                                                 .as<double>() == 120.0,
      "Generated projection-parameter provenance must continue inheriting lower-layer General Panini changes");
  backend_partial_baseline["stitching"]["projection"] = "cylindrical";
  std::ofstream(backend_partial_baseline_root / "baseline.yaml") << YAML::Dump(backend_partial_baseline) << '\n';
  hm::Configurator backend_partial_changed(
      "backend-partial", backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status backend_partial_changed_configured = backend_partial_changed.configure();
  const absl::Status backend_partial_changed_persisted =
      backend_partial_changed.persist_effective_stitching_backend_choices();
  auto backend_partial_changed_final =
      hm::stitching::load_game_config_file(backend_partial_dir / "_hockeymon/config.yaml");
  ok &= expect(
      backend_partial_changed_configured.ok() && backend_partial_changed_persisted.ok() &&
          backend_partial_changed_final.ok() && backend_partial_changed_final->has_value() &&
          (**backend_partial_changed_final)["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          (**backend_partial_changed_final)["stitching"]["projection"].as<std::string>() == "cylindrical" &&
          (**backend_partial_changed_final)["hstream_ui"]["generated_stitching_backend_choices"]["projection"]
                  .as<std::string>() == "cylindrical",
      "Restored partial private choices must continue inheriting later lower-layer projection changes");

  backend_partial_baseline["stitching"]["projection"] = "general-panini";
  std::ofstream(backend_partial_baseline_root / "baseline.yaml") << YAML::Dump(backend_partial_baseline) << '\n';
  const fs::path inherited_parameter_dir = games / "inherited-projection-private-parameters";
  fs::create_directories(inherited_parameter_dir);
  fs::create_directories(inherited_parameter_dir / "_hockeymon");
  YAML::Node inherited_parameter_private(YAML::NodeType::Map);
  inherited_parameter_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  inherited_parameter_private["stitching"]["mapping_backend"] = "nona";
  inherited_parameter_private["stitching"]["projection"] = "general_panini";
  inherited_parameter_private["stitching"]["projection_parameters"]["general-panini"] = YAML::Load("[110, 5, -5]");
  inherited_parameter_private["stitching"]["projection_parameters"]["triplane"] = YAML::Load("[80]");
  ok &= expect(
      hm::stitching::publish_game_config(inherited_parameter_dir, YAML::Dump(inherited_parameter_private) + "\n").ok(),
      "inherited projection parameter fixture must publish");
  hm::Configurator inherited_parameter_first(
      "inherited-projection-private-parameters",
      backend_partial_baseline_root.string(),
      hm::Configurator::kUseConfigFileGpu);
  const absl::Status inherited_parameter_first_configured = inherited_parameter_first.configure();
  const absl::Status inherited_parameter_projection_overridden =
      inherited_parameter_first.apply_config_item("stitching.projection", "triplane");
  const absl::Status inherited_parameter_first_persisted =
      inherited_parameter_first.persist_effective_stitching_backend_choices();
  auto inherited_parameter_generated =
      hm::stitching::load_game_config_file(inherited_parameter_dir / "_hockeymon/config.yaml");
  const bool inherited_inactive_parameters_captured = inherited_parameter_generated.ok() &&
      inherited_parameter_generated->has_value() &&
      (**inherited_parameter_generated)["hstream_ui"]["generated_stitching_backend_choices"]
                                       ["previous_generated_projection_parameters"][0]
                                           .as<double>() == 80.0;
  absl::Status inherited_parameter_generated_published = absl::UnknownError("generated fixture was not loaded");
  if (inherited_parameter_generated.ok() && inherited_parameter_generated->has_value()) {
    YAML::Node& generated = **inherited_parameter_generated;
    generated["stitching"]["projection"] = "triplane";
    generated["stitching"]["projection_parameters"]["triplane"] = YAML::Load("[60]");
    generated["stitching"]["projection_parameters"]["general-panini"] = YAML::Load("[115, 5, -5]");
    YAML::Node generated_choices = generated["hstream_ui"]["generated_stitching_backend_choices"];
    generated_choices["projection"] = "triplane";
    generated_choices["projection_parameters"] = YAML::Load("[60]");
    inherited_parameter_generated_published =
        hm::stitching::publish_game_config(inherited_parameter_dir, YAML::Dump(generated) + "\n");
  }
  hm::Configurator inherited_parameter_reloaded(
      "inherited-projection-private-parameters",
      backend_partial_baseline_root.string(),
      hm::Configurator::kUseConfigFileGpu);
  const absl::Status inherited_parameter_reconfigured = inherited_parameter_reloaded.configure();
  const absl::Status inherited_parameter_restored =
      inherited_parameter_reloaded.persist_effective_stitching_backend_choices();
  auto inherited_parameter_final =
      hm::stitching::load_game_config_file(inherited_parameter_dir / "_hockeymon/config.yaml");
  hm::Configurator inherited_parameter_roundtrip(
      "inherited-projection-private-parameters",
      backend_partial_baseline_root.string(),
      hm::Configurator::kUseConfigFileGpu);
  const absl::Status inherited_parameter_roundtrip_configured = inherited_parameter_roundtrip.configure();
  const absl::Status inherited_parameter_roundtrip_persisted =
      inherited_parameter_roundtrip.persist_effective_stitching_backend_choices();
  auto inherited_parameter_after_roundtrip =
      hm::stitching::load_game_config_file(inherited_parameter_dir / "_hockeymon/config.yaml");
  ok &= expect(
      inherited_parameter_first_configured.ok() && inherited_parameter_projection_overridden.ok() &&
          inherited_parameter_first_persisted.ok() && inherited_inactive_parameters_captured &&
          inherited_parameter_generated_published.ok() && inherited_parameter_reconfigured.ok() &&
          inherited_parameter_restored.ok() && inherited_parameter_final.ok() &&
          inherited_parameter_final->has_value() &&
          (**inherited_parameter_final)["stitching"]["projection_parameters"]["general-panini"][0].as<double>() ==
              115.0 &&
          (**inherited_parameter_final)["stitching"]["projection_parameters"]["triplane"][0].as<double>() == 80.0 &&
          (**inherited_parameter_final)["hstream_ui"]["generated_stitching_backend_choices"]["projection_parameters"][0]
                  .as<double>() == 115.0 &&
          (**inherited_parameter_final)["hstream_ui"]["generated_stitching_backend_choices"]
                                       ["previous_projection_parameters"][0]
                                           .as<double>() == 115.0 &&
          (**inherited_parameter_final)["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection"]
                  .as<std::string>() == "general_panini" &&
          inherited_parameter_roundtrip_configured.ok() && inherited_parameter_roundtrip_persisted.ok() &&
          inherited_parameter_after_roundtrip.ok() && inherited_parameter_after_roundtrip->has_value() &&
          (**inherited_parameter_after_roundtrip)["stitching"]["projection_parameters"]["general-panini"][0]
                  .as<double>() == 115.0 &&
          !hm::get_node(**inherited_parameter_final, "stitching.projection_parameters.general_panini").has_value(),
      "Private active and inactive parameters under canonical keys for an aliased projection scalar must survive "
      "cross-projection generated-choice normalization and reload");

  const fs::path generated_alias_dir = games / "generated-projection-alias";
  fs::create_directories(generated_alias_dir);
  fs::create_directories(generated_alias_dir / "_hockeymon");
  YAML::Node generated_alias_private(YAML::NodeType::Map);
  generated_alias_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  generated_alias_private["stitching"]["mapping_backend"] = "nona";
  generated_alias_private["stitching"]["projection"] = "general_panini";
  generated_alias_private["stitching"]["run_autooptimizer"] = true;
  generated_alias_private["stitching"]["projection_parameters"]["general-panini"] = YAML::Load("[110, 5, -5]");
  generated_alias_private["stitching"]["projection_parameters"]["triplane"] = YAML::Load("[80]");
  YAML::Node generated_alias_choices = generated_alias_private["hstream_ui"]["generated_stitching_backend_choices"];
  generated_alias_choices["control_point_matcher"] = "superpoint-lightglue";
  generated_alias_choices["mapping_backend"] = "nona";
  generated_alias_choices["projection"] = "general-panini";
  generated_alias_choices["run_autooptimizer"] = true;
  generated_alias_choices["projection_parameters"] = YAML::Load("[110, 5, -5]");
  generated_alias_choices["previous_control_point_matcher"] = "superpoint-lightglue";
  generated_alias_choices["previous_mapping_backend"] = "nona";
  generated_alias_choices["previous_projection"] = "triplane";
  generated_alias_choices["previous_run_autooptimizer"] = true;
  generated_alias_choices["previous_projection_parameters"] = YAML::Load("[80]");
  const absl::Status generated_alias_published =
      hm::stitching::publish_game_config(generated_alias_dir, YAML::Dump(generated_alias_private) + "\n");
  hm::Configurator generated_alias_configurator(
      "generated-projection-alias", backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status generated_alias_configured = generated_alias_configurator.configure();
  const absl::Status generated_alias_persisted =
      generated_alias_configurator.persist_effective_stitching_backend_choices();
  auto generated_alias_final = hm::stitching::load_game_config_file(generated_alias_dir / "_hockeymon/config.yaml");
  ok &= expect(
      generated_alias_published.ok() && generated_alias_configured.ok() && generated_alias_persisted.ok() &&
          generated_alias_final.ok() && generated_alias_final->has_value() &&
          (**generated_alias_final)["stitching"]["projection"].as<std::string>() == "triplane" &&
          (**generated_alias_final)["stitching"]["projection_parameters"]["triplane"][0].as<double>() == 80.0 &&
          !hm::get_node(**generated_alias_final, "hstream_ui.generated_stitching_backend_choices").has_value(),
      "Generated projection provenance must match canonical aliases and restore the prior projection tuple");

  const fs::path generated_backend_alias_dir = games / "generated-backend-alias";
  fs::create_directories(generated_backend_alias_dir);
  fs::create_directories(generated_backend_alias_dir / "_hockeymon");
  YAML::Node generated_backend_alias_private(YAML::NodeType::Map);
  generated_backend_alias_private["stitching"]["control_point_matcher"] = "native-aliked-lightglue";
  generated_backend_alias_private["stitching"]["mapping_backend"] = "MAGSAC++";
  generated_backend_alias_private["stitching"]["projection"] = "rectilinear";
  generated_backend_alias_private["stitching"]["run_autooptimizer"] = false;
  generated_backend_alias_private["stitching"]["projection_parameters"]["general-panini"] = YAML::Load("[111, 1, -1]");
  YAML::Node generated_backend_alias_choices =
      generated_backend_alias_private["hstream_ui"]["generated_stitching_backend_choices"];
  generated_backend_alias_choices["control_point_matcher"] = "superpoint-lightglue";
  generated_backend_alias_choices["mapping_backend"] = "opencv-magsac";
  generated_backend_alias_choices["projection"] = "rectilinear";
  generated_backend_alias_choices["run_autooptimizer"] = false;
  generated_backend_alias_choices["previous_control_point_matcher"] = "superpoint";
  generated_backend_alias_choices["previous_mapping_backend"] = "nona";
  generated_backend_alias_choices["previous_projection"] = "general-panini";
  generated_backend_alias_choices["previous_run_autooptimizer"] = true;
  generated_backend_alias_choices["previous_projection_parameters"] = YAML::Load("[111, 1, -1]");
  const absl::Status generated_backend_alias_published = hm::stitching::publish_game_config(
      generated_backend_alias_dir, YAML::Dump(generated_backend_alias_private) + "\n");
  hm::Configurator generated_backend_alias_configurator(
      "generated-backend-alias", backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status generated_backend_alias_configured = generated_backend_alias_configurator.configure();
  const absl::Status generated_backend_alias_persisted =
      generated_backend_alias_configurator.persist_effective_stitching_backend_choices();
  auto generated_backend_alias_final =
      hm::stitching::load_game_config_file(generated_backend_alias_dir / "_hockeymon/config.yaml");
  ok &= expect(
      generated_backend_alias_published.ok() && generated_backend_alias_configured.ok() &&
          generated_backend_alias_persisted.ok() && generated_backend_alias_final.ok() &&
          generated_backend_alias_final->has_value() &&
          (**generated_backend_alias_final)["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          (**generated_backend_alias_final)["stitching"]["projection"].as<std::string>() == "general-panini" &&
          (**generated_backend_alias_final)["stitching"]["projection_parameters"]["general-panini"][0].as<double>() ==
              111.0 &&
          !hm::get_node(**generated_backend_alias_final, "hstream_ui.generated_stitching_backend_choices").has_value(),
      "Generated matcher and mapping provenance must compare accepted aliases canonically before restoring the prior "
      "tuple");

  auto invalid_previous_choice_is_retained = [&](const std::string& game_name, const std::string& metadata_key) {
    const fs::path game_dir = games / game_name;
    fs::create_directories(game_dir);
    fs::create_directories(game_dir / "_hockeymon");
    YAML::Node private_config = YAML::Clone(generated_alias_private);
    YAML::Node choices = private_config["hstream_ui"]["generated_stitching_backend_choices"];
    choices[metadata_key] = "invalid-previous-choice";
    if (metadata_key == "previous_projection")
      choices.remove("previous_projection_parameters");
    const absl::Status published = hm::stitching::publish_game_config(game_dir, YAML::Dump(private_config) + "\n");
    hm::Configurator configurator(
        game_name, backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const absl::Status configured = configurator.configure();
    const absl::Status persisted = configurator.persist_effective_stitching_backend_choices();
    auto final_config = hm::stitching::load_game_config_file(game_dir / "_hockeymon/config.yaml");
    if (!published.ok() || !configured.ok() || !persisted.ok() || !final_config.ok() || !final_config->has_value()) {
      return false;
    }
    const YAML::Node& final = **final_config;
    const auto retained_marker = hm::get_node(final, "hstream_ui.generated_stitching_backend_choices." + metadata_key);
    return final["stitching"]["control_point_matcher"].as<std::string>() == "superpoint-lightglue" &&
        final["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
        final["stitching"]["projection"].as<std::string>() == "general_panini" &&
        final["stitching"]["projection_parameters"]["general-panini"][0].as<double>() == 110.0 &&
        retained_marker.has_value() && retained_marker->IsScalar() &&
        retained_marker->as<std::string>() == "invalid-previous-choice";
  };
  ok &= expect(
      invalid_previous_choice_is_retained("invalid-previous-control-point-matcher", "previous_control_point_matcher") &&
          invalid_previous_choice_is_retained("invalid-previous-mapping-backend", "previous_mapping_backend") &&
          invalid_previous_choice_is_retained("invalid-previous-projection", "previous_projection") &&
          invalid_previous_choice_is_retained("invalid-previous-projection-framing", "previous_projection_framing"),
      "Any present invalid previous algorithm choice must distrust the complete generated marker without partially "
      "restoring its other fields");

  auto invalid_previous_tuple_is_retained = [&](const std::string& game_name, bool malformed_autooptimizer) {
    const fs::path game_dir = games / game_name;
    fs::create_directories(game_dir);
    fs::create_directories(game_dir / "_hockeymon");
    YAML::Node private_config = YAML::Clone(generated_alias_private);
    YAML::Node choices = private_config["hstream_ui"]["generated_stitching_backend_choices"];
    if (malformed_autooptimizer) {
      choices["previous_run_autooptimizer"] = "invalid";
    } else {
      choices["previous_mapping_backend"] = "opencv-magsac";
      choices["previous_projection"] = "general-panini";
      choices["previous_run_autooptimizer"] = false;
      choices.remove("previous_projection_parameters");
    }
    const std::string expected_marker = YAML::Dump(choices);
    const absl::Status published = hm::stitching::publish_game_config(game_dir, YAML::Dump(private_config) + "\n");
    hm::Configurator configurator(
        game_name, backend_partial_baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    const absl::Status configured = configurator.configure();
    const absl::Status persisted = configurator.persist_effective_stitching_backend_choices();
    auto final_config = hm::stitching::load_game_config_file(game_dir / "_hockeymon/config.yaml");
    if (!published.ok() || !configured.ok() || !persisted.ok() || !final_config.ok() || !final_config->has_value()) {
      return false;
    }
    const YAML::Node& final = **final_config;
    const auto retained_marker = hm::get_node(final, "hstream_ui.generated_stitching_backend_choices");
    return final["stitching"]["control_point_matcher"].as<std::string>() == "superpoint-lightglue" &&
        final["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
        final["stitching"]["projection"].as<std::string>() == "general_panini" &&
        final["stitching"]["run_autooptimizer"].as<bool>() &&
        final["stitching"]["projection_parameters"]["general-panini"][0].as<double>() == 110.0 &&
        retained_marker.has_value() && YAML::Dump(*retained_marker) == expected_marker;
  };
  ok &= expect(
      invalid_previous_tuple_is_retained("incompatible-previous-tuple", false) &&
          invalid_previous_tuple_is_retained("malformed-previous-autooptimizer", true),
      "Malformed or backend-incompatible previous optimizer metadata must retain the complete generated marker and "
      "current worker tuple");

  const fs::path generated_alias_roundtrip_dir = games / "generated-projection-alias-roundtrip";
  fs::create_directories(generated_alias_roundtrip_dir);
  fs::create_directories(generated_alias_roundtrip_dir / "_hockeymon");
  const absl::Status generated_alias_roundtrip_published =
      hm::stitching::publish_game_config(generated_alias_roundtrip_dir, YAML::Dump(generated_alias_private) + "\n");
  hm::Configurator generated_alias_roundtrip_override(
      "generated-projection-alias-roundtrip",
      backend_partial_baseline_root.string(),
      hm::Configurator::kUseConfigFileGpu);
  const absl::Status generated_alias_roundtrip_configured = generated_alias_roundtrip_override.configure();
  const absl::Status generated_alias_roundtrip_option =
      generated_alias_roundtrip_override.apply_config_item("stitching.projection", "general-panini");
  const absl::Status generated_alias_roundtrip_persisted =
      generated_alias_roundtrip_override.persist_effective_stitching_backend_choices();
  auto generated_alias_roundtrip_intermediate =
      hm::stitching::load_game_config_file(generated_alias_roundtrip_dir / "_hockeymon/config.yaml");
  const bool generated_alias_previous_tuple_retained = generated_alias_roundtrip_intermediate.ok() &&
      generated_alias_roundtrip_intermediate->has_value() &&
      (**generated_alias_roundtrip_intermediate)["hstream_ui"]["generated_stitching_backend_choices"]
                                                ["previous_projection"]
                                                    .as<std::string>() == "triplane" &&
      (**generated_alias_roundtrip_intermediate)["hstream_ui"]["generated_stitching_backend_choices"]
                                                ["previous_projection_parameters"][0]
                                                    .as<double>() == 80.0;
  hm::Configurator generated_alias_roundtrip_reloaded(
      "generated-projection-alias-roundtrip",
      backend_partial_baseline_root.string(),
      hm::Configurator::kUseConfigFileGpu);
  const absl::Status generated_alias_roundtrip_reconfigured = generated_alias_roundtrip_reloaded.configure();
  const absl::Status generated_alias_roundtrip_restored =
      generated_alias_roundtrip_reloaded.persist_effective_stitching_backend_choices();
  auto generated_alias_roundtrip_final =
      hm::stitching::load_game_config_file(generated_alias_roundtrip_dir / "_hockeymon/config.yaml");
  ok &= expect(
      generated_alias_roundtrip_published.ok() && generated_alias_roundtrip_configured.ok() &&
          generated_alias_roundtrip_option.ok() && generated_alias_roundtrip_persisted.ok() &&
          generated_alias_previous_tuple_retained && generated_alias_roundtrip_reconfigured.ok() &&
          generated_alias_roundtrip_restored.ok() && generated_alias_roundtrip_final.ok() &&
          generated_alias_roundtrip_final->has_value() &&
          (**generated_alias_roundtrip_final)["stitching"]["projection"].as<std::string>() == "triplane" &&
          (**generated_alias_roundtrip_final)["stitching"]["projection_parameters"]["triplane"][0].as<double>() ==
              80.0 &&
          !hm::get_node(**generated_alias_roundtrip_final, "hstream_ui.generated_stitching_backend_choices")
               .has_value(),
      "Canonical generated aliases must retain the original previous tuple through another override, persist, and "
      "reload cycle");

  const fs::path malformed_displaced_parameters_dir = games / "malformed-displaced-projection-parameters";
  fs::create_directories(malformed_displaced_parameters_dir);
  fs::create_directories(malformed_displaced_parameters_dir / "_hockeymon");
  YAML::Node malformed_displaced_parameters_private = YAML::Clone(generated_alias_private);
  malformed_displaced_parameters_private["stitching"]["projection"] = "general-panini";
  YAML::Node malformed_choices =
      malformed_displaced_parameters_private["hstream_ui"]["generated_stitching_backend_choices"];
  malformed_choices["previous_generated_projection_parameters"] = "invalid";
  const absl::Status malformed_displaced_parameters_published = hm::stitching::publish_game_config(
      malformed_displaced_parameters_dir, YAML::Dump(malformed_displaced_parameters_private) + "\n");
  hm::Configurator malformed_displaced_parameters_configurator(
      "malformed-displaced-projection-parameters",
      backend_partial_baseline_root.string(),
      hm::Configurator::kUseConfigFileGpu);
  const absl::Status malformed_displaced_parameters_configured =
      malformed_displaced_parameters_configurator.configure();
  const absl::Status malformed_displaced_parameters_persisted =
      malformed_displaced_parameters_configurator.persist_effective_stitching_backend_choices();
  auto malformed_displaced_parameters_final =
      hm::stitching::load_game_config_file(malformed_displaced_parameters_dir / "_hockeymon/config.yaml");
  ok &= expect(
      malformed_displaced_parameters_published.ok() && malformed_displaced_parameters_configured.ok() &&
          malformed_displaced_parameters_persisted.ok() && malformed_displaced_parameters_final.ok() &&
          malformed_displaced_parameters_final->has_value() &&
          (**malformed_displaced_parameters_final)["stitching"]["projection"].as<std::string>() == "general-panini" &&
          (**malformed_displaced_parameters_final)["stitching"]["projection_parameters"]["general-panini"][0]
                  .as<double>() == 110.0 &&
          (**malformed_displaced_parameters_final)["hstream_ui"]["generated_stitching_backend_choices"]
                                                  ["previous_generated_projection_parameters"]
                                                      .as<std::string>() == "invalid",
      "Malformed displaced-parameter provenance must be treated as untrusted current user intent");

  const fs::path legacy_opencv_dir = games / "legacy-opencv-no-projection";
  fs::create_directories(legacy_opencv_dir);
  fs::create_directories(legacy_opencv_dir / "_hockeymon");
  YAML::Node legacy_opencv_private(YAML::NodeType::Map);
  legacy_opencv_private["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  legacy_opencv_private["stitching"]["mapping_backend"] = "opencv-affine-ransac";
  ok &= expect(
      hm::stitching::publish_game_config(legacy_opencv_dir, YAML::Dump(legacy_opencv_private) + "\n").ok(),
      "legacy OpenCV projection migration fixture must publish");
  hm::Configurator legacy_opencv_first(
      "legacy-opencv-no-projection", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status legacy_opencv_first_configured = legacy_opencv_first.configure();
  const absl::Status legacy_opencv_first_persisted = legacy_opencv_first.persist_effective_stitching_backend_choices();
  auto legacy_opencv_after_first = hm::stitching::load_game_config_file(legacy_opencv_dir / "_hockeymon/config.yaml");
  hm::Configurator legacy_opencv_second(
      "legacy-opencv-no-projection", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status legacy_opencv_second_configured = legacy_opencv_second.configure();
  const absl::Status legacy_opencv_second_persisted =
      legacy_opencv_second.persist_effective_stitching_backend_choices();
  auto legacy_opencv_after_second = hm::stitching::load_game_config_file(legacy_opencv_dir / "_hockeymon/config.yaml");
  hm::Configurator legacy_opencv_third(
      "legacy-opencv-no-projection", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  const absl::Status legacy_opencv_third_configured = legacy_opencv_third.configure();
  const absl::Status legacy_opencv_third_persisted = legacy_opencv_third.persist_effective_stitching_backend_choices();
  auto legacy_opencv_after_third = hm::stitching::load_game_config_file(legacy_opencv_dir / "_hockeymon/config.yaml");
  ok &= expect(
      legacy_opencv_first_configured.ok() && legacy_opencv_first_persisted.ok() && legacy_opencv_after_first.ok() &&
          legacy_opencv_after_first->has_value() &&
          (**legacy_opencv_after_first)["stitching"]["projection"].as<std::string>() == "rectilinear" &&
          legacy_opencv_second_configured.ok() && legacy_opencv_second_persisted.ok() &&
          legacy_opencv_after_second.ok() && legacy_opencv_after_second->has_value() &&
          (**legacy_opencv_after_second)["stitching"]["mapping_backend"].as<std::string>() == "opencv-affine-ransac" &&
          (**legacy_opencv_after_second)["stitching"]["projection"].as<std::string>() == "rectilinear" &&
          hm::get_node(**legacy_opencv_after_second, "hstream_ui.generated_stitching_backend_choices").has_value() &&
          legacy_opencv_third_configured.ok() && legacy_opencv_third_persisted.ok() && legacy_opencv_after_third.ok() &&
          legacy_opencv_after_third->has_value() &&
          (**legacy_opencv_after_third)["stitching"]["mapping_backend"].as<std::string>() == "opencv-affine-ransac" &&
          (**legacy_opencv_after_third)["stitching"]["projection"].as<std::string>() == "rectilinear" &&
          hm::get_node(**legacy_opencv_after_third, "hstream_ui.generated_stitching_backend_choices").has_value(),
      "Legacy OpenCV configs without projection must keep a stable rectilinear worker tuple and provenance for "
      "inherited choices");

  YAML::Node source_uri_spellings(YAML::NodeType::Map);
  source_uri_spellings["source0"]["enable"] = 1;
  source_uri_spellings["source0"]["type"] = static_cast<int>(NV_DS_SOURCE_URI_MULTIPLE);
  source_uri_spellings["source0"]["uri_list"].push_back("file:///camera/chapter-1.mp4");
  source_uri_spellings["source0"]["uri_list"].push_back("file:///camera/chapter-highest-bitrate.mp4");
  source_uri_spellings["source0"]["uri"] = "file:///camera/chapter-1.mp4";
  source_uri_spellings["source1"]["enable"] = 0;
  source_uri_spellings["source1"]["type"] = static_cast<int>(NV_DS_SOURCE_URI_MULTIPLE);
  source_uri_spellings["source1"]["uri-list"].push_back("file:///disabled.mp4");
  source_uri_spellings["source2"]["enable"] = 1;
  source_uri_spellings["source2"]["type"] = static_cast<int>(NV_DS_SOURCE_URI);
  source_uri_spellings["source2"]["uri"] = "https://example.test/live.m3u8";
  source_uri_spellings["source3"]["enable"] = 1;
  source_uri_spellings["source3"]["type"] = static_cast<int>(NV_DS_SOURCE_CAMERA_V4L2);
  source_uri_spellings["source4"]["enable"] = 1;
  source_uri_spellings["source4"]["type"] = static_cast<int>(NV_DS_SOURCE_AUDIO_URI);
  source_uri_spellings["source4"]["uri"] = "file:///audio-only.wav";
  source_uri_spellings["source5"]["enable"] = 1;
  source_uri_spellings["source5"]["type"] = static_cast<int>(NV_DS_SOURCE_RTSP);
  const auto source_paths = hm::configurator_internal::enabled_source_video_paths(source_uri_spellings);
  ok &= expect(
      source_paths ==
          std::vector<std::optional<std::string>>{
              "/camera/chapter-1.mp4",
              "/camera/chapter-highest-bitrate.mp4",
              "/camera/chapter-1.mp4",
              std::nullopt,
              std::nullopt,
              std::nullopt},
      "Precision discovery must inspect every local chapter, conservatively count remote/camera sources, and skip "
      "audio-only sources");

  YAML::Node explicit_roles(YAML::NodeType::Map);
  explicit_roles["hstream_ui"]["video_roles"]["left"].push_back(".hstream-ui/left/GX010001.MP4");
  explicit_roles["hstream_ui"]["video_roles"]["right"].push_back(".hstream-ui/right/GX010002.MP4");
  auto selected = hm::configurator_internal::select_explicit_stitching_videos(explicit_roles, /*force=*/true);
  ok &= expect(
      selected.ui_roles_are_authoritative && selected.left_is_explicit && selected.right_is_explicit &&
          selected.left == std::vector<std::string>{".hstream-ui/left/GX010001.MP4"} &&
          selected.right == std::vector<std::string>{".hstream-ui/right/GX010002.MP4"},
      "Forced configuration must reconstruct missing runtime video lists from explicit UI roles");

  explicit_roles["game"]["videos"]["left"].push_back("cam2/GX010002.MP4");
  explicit_roles["game"]["videos"]["right"].push_back("cam1/GX010001.MP4");
  selected = hm::configurator_internal::select_explicit_stitching_videos(explicit_roles, /*force=*/true);
  ok &= expect(
      selected.left == std::vector<std::string>{".hstream-ui/left/GX010001.MP4"} &&
          selected.right == std::vector<std::string>{".hstream-ui/right/GX010002.MP4"},
      "Forced configuration must prefer explicit UI roles over mismatched derived runtime lists");

  YAML::Node out_of_order_left(YAML::NodeType::Sequence);
  out_of_order_left.push_back(".hstream-ui/left/GX020001.MP4");
  out_of_order_left.push_back(".hstream-ui/left/GX010001.MP4");
  explicit_roles["hstream_ui"]["video_roles"]["left"] = out_of_order_left;
  explicit_roles["hstream_ui"]["video_roles"]["right"].push_back(".hstream-ui/right/GX020002.MP4");
  selected = hm::configurator_internal::select_explicit_stitching_videos(explicit_roles, /*force=*/true);
  ok &= expect(
      selected.error.empty() &&
          selected.left == std::vector<std::string>{".hstream-ui/left/GX010001.MP4", ".hstream-ui/left/GX020001.MP4"} &&
          selected.right ==
              std::vector<std::string>{".hstream-ui/right/GX010002.MP4", ".hstream-ui/right/GX020002.MP4"},
      "Explicit UI Left/Right roles must be paired and sorted by chapter");

  explicit_roles["hstream_ui"]["video_roles"]["right"][1] = ".hstream-ui/right/GX030002.MP4";
  selected = hm::configurator_internal::select_explicit_stitching_videos(explicit_roles, /*force=*/true);
  ok &= expect(
      selected.error.empty() &&
          selected.left == std::vector<std::string>{".hstream-ui/left/GX010001.MP4", ".hstream-ui/left/GX020001.MP4"} &&
          selected.right ==
              std::vector<std::string>{".hstream-ui/right/GX010002.MP4", ".hstream-ui/right/GX030002.MP4"},
      "Explicit camera playlists must not be paired by physical chapter number");

  explicit_roles["hstream_ui"]["video_roles"]["right"].push_back(".hstream-ui/right/GX020002.MP4");
  selected = hm::configurator_internal::select_explicit_stitching_videos(explicit_roles, /*force=*/true);
  ok &= expect(
      selected.error.empty() && selected.left.size() == 2 && selected.right.size() == 3 &&
          selected.right[1] == ".hstream-ui/right/GX020002.MP4" &&
          selected.right[2] == ".hstream-ui/right/GX030002.MP4",
      "Explicit camera playlists with different physical chapter counts must be retained independently");

  YAML::Node auto_game = YAML::Load(
      "game: {videos: {left: [GX010101.MP4], right: [GX010102.MP4]}}");
  const auto generated_roles = hm::configurator_internal::select_explicit_stitching_videos(auto_game, false);
  const hm::stitching::VideosDict root_recordings{{"101", {{1, "GX010101.MP4"}}}, {"102", {{1, "GX010102.MP4"}}}};
  ok &= expect(
      !hm::configurator_internal::refresh_generated_camera_roles(auto_game, generated_roles, root_recordings),
      "Root vendor recordings can reuse a current orientation");
  auto_game["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
  ok &= expect(
      hm::configurator_internal::refresh_generated_camera_roles(auto_game, generated_roles, root_recordings),
      "A saved camera flip must rerun orientation for root vendor recordings");
  auto_game["hstream_ui"]["video_roles"] = YAML::Clone(auto_game["game"]["videos"]);
  ok &= expect(
      !hm::configurator_internal::refresh_generated_camera_roles(
          auto_game, hm::configurator_internal::select_explicit_stitching_videos(auto_game, false), root_recordings),
      "Explicit sides must survive an orientation change on root vendor recordings");

  {
    // Generated roles and the offsets saved with them stay valid while the
    // record of what they were inferred from still describes the game's sources.
    namespace st = hm::stitching;
    namespace internal = hm::configurator_internal;
    const fs::path game = fs::temp_directory_path() / ("hstream-source-identity-" + std::to_string(getpid()));
    fs::remove_all(game);
    const std::vector<std::string> left{"GX010101.MP4", "GX020101.MP4"}, right{"GX010102.MP4", "GX020102.MP4"};
    for (const auto* playlist : {&left, &right})
      for (const auto& chapter : *playlist) {
        fs::create_directories(game);
        std::ofstream(game / chapter) << "recording " << chapter;
      }
    const std::string model = "ice-rink-model-0123.onnx";
    const st::VideosDict cameras{
        {"101", {{1, "GX010101.MP4"}, {2, "GX020101.MP4"}}}, {"102", {{1, "GX010102.MP4"}, {2, "GX020102.MP4"}}}};
    YAML::Node saved(YAML::NodeType::Map);
    saved["game"]["videos"]["left"] = left;
    saved["game"]["videos"]["right"] = right;
    // As the configurator saves them: text with six decimals.
    saved["game"]["stitching"]["frame_offsets"]["left"] = "31.253457";
    saved["game"]["stitching"]["frame_offsets"]["right"] = "0.000000";
    const std::array<double, 2> offsets{31.253457, 0};
    saved["stitching"]["sync_method"] = "audio";
    saved["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
    const auto roles = [&](const YAML::Node& config) {
      return internal::select_explicit_stitching_videos(config, false);
    };
    const auto current = [&](const YAML::Node& config, const st::VideosDict& discovered, const std::string& name) {
      return internal::saved_camera_roles_are_current(config, roles(config), discovered, game, name);
    };
    // What gather_stitching_videos decides: drop the saved roles and offsets, and infer again?
    const auto reinfers = [&](const YAML::Node& config, const st::VideosDict& discovered) {
      return internal::generated_camera_roles_expired(config, roles(config), discovered, game, model);
    };

    ok &= expect(
        !current(saved, cameras, model) && reinfers(saved, cameras),
        "A game without a source identity must infer its roles again at a stale input, as before");

    const auto record = st::CurrentSourceIdentity(game, left, right, {}, {}, "audio", model, offsets);
    ok &= expect(record.ok(), "The fixture's source identity must be readable");
    if (record.ok())
      saved["game"]["stitching"]["source_identity"] = st::WriteSourceIdentity(*record);
    ok &= expect(
        current(saved, cameras, model) && !reinfers(saved, cameras),
        "Unchanged sources must keep their generated roles at a stale input");
    ok &= expect(
        internal::generated_camera_roles_expired(saved, roles(saved), cameras, game, ""),
        "A start that cannot name the rink model has no record: its roles expire as before");
    {
      auto complete = YAML::Clone(saved);
      complete["hstream_ui"]["stitching_calibration"].remove("stale_from");
      ok &= expect(!reinfers(complete, cameras), "Unchanged sources keep their roles when nothing is stale");
      // Roles that do not expire never consult the record, whatever it says.
      complete["game"]["stitching"]["source_identity"]["version"] = 0;
      ok &= expect(!reinfers(complete, cameras), "Roles that do not expire are kept without a record");
    }
    {
      // The record vouches for the offsets it holds and for no others.
      auto edited = YAML::Clone(saved);
      edited["game"]["stitching"]["frame_offsets"]["left"] = "30.000000";
      ok &= expect(
          !current(edited, cameras, model) && reinfers(edited, cameras),
          "Offsets another writer saved are not the recorded ones: the start must infer and synchronize again");
      auto rewritten = YAML::Clone(saved);
      rewritten["game"]["stitching"]["frame_offsets"]["left"] = 31.253457;
      rewritten["game"]["stitching"]["frame_offsets"]["right"] = 0;
      ok &=
          expect(current(rewritten, cameras, model), "The recorded offsets in another notation are the recorded ones");
      auto unreadable = YAML::Clone(saved);
      unreadable["game"]["stitching"]["frame_offsets"]["right"] = "soon";
      ok &=
          expect(!current(unreadable, cameras, model), "Saved offsets that are not numbers are not the recorded ones");
      // A cleanup that removed the offsets left none to differ. The roles are
      // kept, and gather_stitching_videos synchronizes for want of offsets.
      auto cleaned = YAML::Clone(saved);
      cleaned["game"]["stitching"].remove("frame_offsets");
      ok &= expect(
          current(cleaned, cameras, model) && !reinfers(cleaned, cameras),
          "A game whose offsets a cleanup removed must keep its roles");
      auto half = YAML::Clone(saved);
      half["game"]["stitching"]["frame_offsets"].remove("right");
      ok &= expect(current(half, cameras, model), "A game with one offset synchronizes again and keeps its roles");
      auto null_offset = YAML::Clone(saved);
      null_offset["game"]["stitching"]["frame_offsets"]["left"] = YAML::Node(YAML::NodeType::Null);
      ok &= expect(current(null_offset, cameras, model), "A null offset is a missing one");
    }

    // One changed input at a time; each is undone and the record must hold again.
    {
      const fs::path chapter = game / "GX020102.MP4";
      const auto recorded_time = fs::last_write_time(chapter);
      // Other bytes under the recorded modification time: only the size differs.
      std::ofstream(chapter) << "recording GX020102.MP4, replaced by a longer file";
      fs::last_write_time(chapter, recorded_time);
      ok &= expect(
          !current(saved, cameras, model) && reinfers(saved, cameras), "A chapter of another size must re-infer");
      // The recorded bytes, written later: only the modification time differs.
      std::ofstream(chapter) << "recording GX020102.MP4";
      fs::last_write_time(chapter, recorded_time + std::chrono::hours(2));
      ok &= expect(
          !current(saved, cameras, model) && reinfers(saved, cameras),
          "A chapter with another modification time must re-infer");
      fs::last_write_time(chapter, recorded_time);
      ok &= expect(
          current(saved, cameras, model), "The recorded size and modification time are the recorded chapter again");
    }
    {
      auto trimmed = YAML::Clone(saved);
      trimmed["stitching"]["input_start_times"]["GX010102.MP4"] = 5;
      ok &= expect(
          !current(trimmed, cameras, model) && reinfers(trimmed, cameras), "A changed source start must re-infer");
    }
    {
      auto flipped = YAML::Clone(saved);
      st::StitchCameraOptics optics;
      optics.horizontal_fov = 100;
      optics.vertical_fov = 60;
      optics.flip.horizontal = true;
      flipped["stitching"]["input_cameras"] = st::WriteStitchInputCameras({{"GX010101.MP4", optics}});
      const auto flips = st::ReadCameraFrameFlips(flipped["stitching"]["input_cameras"]);
      ok &= expect(
          flips.ok() && flips->count("GX010101.MP4") && flips->at("GX010101.MP4").horizontal,
          "The flip fixture must be a readable camera prescription");
      ok &= expect(!current(flipped, cameras, model) && reinfers(flipped, cameras), "A changed flip must re-infer");
    }
    {
      auto method = YAML::Clone(saved);
      method["stitching"]["sync_method"] = "imu";
      ok &= expect(
          !current(method, cameras, model) && reinfers(method, cameras),
          "Another synchronization method must not keep offsets made by the first");
      auto unset = YAML::Clone(saved);
      unset["stitching"].remove("sync_method");
      ok &= expect(!current(unset, cameras, model), "A configuration without a synchronization method has no record");
    }
    ok &= expect(
        !current(saved, cameras, "ice-rink-model-4567.onnx") && !current(saved, cameras, ""),
        "Another rink model, or none, must re-infer");
    {
      auto grown = cameras;
      grown["102"][3] = "GX030102.MP4";
      std::ofstream(game / "GX030102.MP4") << "a third chapter";
      ok &= expect(
          !current(saved, grown, model) && reinfers(saved, grown), "A camera with another chapter must re-infer");
      auto third = cameras;
      third["103"] = {{1, "GX010103.MP4"}};
      ok &= expect(!current(saved, third, model), "A third camera is another set of sources");
      fs::remove(game / "GX030102.MP4");
    }
    {
      auto exchanged = YAML::Clone(saved);
      exchanged["game"]["videos"]["left"] = right;
      exchanged["game"]["videos"]["right"] = left;
      ok &= expect(!current(exchanged, cameras, model), "Roles another writer exchanged are not the recorded ones");
      auto authoritative = YAML::Clone(saved);
      authoritative["hstream_ui"]["video_roles"] = YAML::Clone(saved["game"]["videos"]);
      ok &= expect(!current(authoritative, cameras, model), "Roles the operator chose are never inferred");
      const st::VideosDict named{{"left", cameras.at("101")}, {"right", cameras.at("102")}};
      ok &= expect(!current(saved, named, model), "Recordings that name their side are never inferred");
    }
    {
      // A camN layout infers its roles on every start without a record.
      const fs::path cam_game = game / "cam-layout";
      const std::vector<std::string> cam_left{"cam2/GX010002.MP4"}, cam_right{"cam1/GX010001.MP4"};
      for (const auto& chapter : {cam_left[0], cam_right[0]}) {
        fs::create_directories((cam_game / chapter).parent_path());
        std::ofstream(cam_game / chapter) << "recording " << chapter;
      }
      const st::VideosDict cam_cameras{{"cam1", {{1, "cam1/GX010001.MP4"}}}, {"cam2", {{1, "cam2/GX010002.MP4"}}}};
      YAML::Node cam(YAML::NodeType::Map);
      cam["game"]["videos"]["left"] = cam_left;
      cam["game"]["videos"]["right"] = cam_right;
      cam["stitching"]["sync_method"] = "audio";
      const auto cam_roles = internal::select_explicit_stitching_videos(cam, false);
      ok &= expect(
          internal::refresh_generated_camera_roles(cam, cam_roles, cam_cameras) &&
              internal::generated_camera_roles_expired(cam, cam_roles, cam_cameras, cam_game, model),
          "A camN layout without a record must infer its roles on every start, as before");
      const auto cam_record = st::CurrentSourceIdentity(cam_game, cam_left, cam_right, {}, {}, "audio", model, {});
      ok &= expect(cam_record.ok(), "The camN fixture's source identity must be readable");
      if (cam_record.ok())
        cam["game"]["stitching"]["source_identity"] = st::WriteSourceIdentity(*cam_record);
      ok &= expect(
          internal::saved_camera_roles_are_current(cam, cam_roles, cam_cameras, cam_game, model) &&
              !internal::generated_camera_roles_expired(cam, cam_roles, cam_cameras, cam_game, model),
          "A camN layout whose sources are unchanged must keep its roles");
    }
    fs::remove_all(game);
  }

  YAML::Node saved_uneven_playlists(YAML::NodeType::Map);
  saved_uneven_playlists["game"]["videos"]["left"] = selected.left;
  saved_uneven_playlists["game"]["videos"]["right"] = selected.right;
  const auto saved_selection =
      hm::configurator_internal::select_explicit_stitching_videos(saved_uneven_playlists, /*force=*/false);
  ok &= expect(
      saved_selection.error.empty() && saved_selection.left.size() == 2 && saved_selection.right.size() == 3,
      "A subsequent run must accept independently persisted camera playlists");

  YAML::Node independent_name_schemes(YAML::NodeType::Map);
  independent_name_schemes["hstream_ui"]["video_roles"]["left"] = out_of_order_left;
  independent_name_schemes["hstream_ui"]["video_roles"]["right"].push_back("right-camera.mov");
  independent_name_schemes["hstream_ui"]["video_roles"]["right"].push_back("right-camera-alt.mov");
  const auto independently_named =
      hm::configurator_internal::select_explicit_stitching_videos(independent_name_schemes, /*force=*/true);
  ok &= expect(
      independently_named.error.empty() &&
          independently_named.left ==
              std::vector<std::string>{".hstream-ui/left/GX010001.MP4", ".hstream-ui/left/GX020001.MP4"} &&
          independently_named.right == std::vector<std::string>{"right-camera.mov", "right-camera-alt.mov"},
      "Each explicit camera playlist must use its own valid naming and ordering scheme");

  YAML::Node one_sided_out_of_order(YAML::NodeType::Map);
  one_sided_out_of_order["hstream_ui"]["video_roles"]["left"] = out_of_order_left;
  const auto normalized_one_sided =
      hm::configurator_internal::select_explicit_stitching_videos(one_sided_out_of_order, /*force=*/true);
  ok &= expect(
      normalized_one_sided.error.empty() && normalized_one_sided.left_is_explicit &&
          !normalized_one_sided.right_is_explicit &&
          normalized_one_sided.left ==
              std::vector<std::string>{".hstream-ui/left/GX010001.MP4", ".hstream-ui/left/GX020001.MP4"},
      "A one-sided explicit playlist must be normalized before the unambiguous single-file Auto mode uses it");

  YAML::Node restarted_recordings(YAML::NodeType::Map);
  restarted_recordings["hstream_ui"]["video_roles"]["left"].push_back("GX010002.MP4");
  restarted_recordings["hstream_ui"]["video_roles"]["left"].push_back("GX020001.MP4");
  restarted_recordings["hstream_ui"]["video_roles"]["right"].push_back("VID_20260815_101500_001.MP4");
  restarted_recordings["hstream_ui"]["video_roles"]["right"].push_back("VID_20260815_101000_002.MP4");
  const auto normalized_restarts =
      hm::configurator_internal::select_explicit_stitching_videos(restarted_recordings, /*force=*/true);
  ok &= expect(
      normalized_restarts.error.empty() &&
          normalized_restarts.left == std::vector<std::string>{"GX020001.MP4", "GX010002.MP4"} &&
          normalized_restarts.right ==
              std::vector<std::string>{"VID_20260815_101000_002.MP4", "VID_20260815_101500_001.MP4"},
      "Explicit GoPro and Insta360 playlists must sort by recording ID before physical chapter number");

  YAML::Node duplicate_arbitrary(YAML::NodeType::Map);
  duplicate_arbitrary["hstream_ui"]["video_roles"]["left"].push_back("left-camera.mov");
  duplicate_arbitrary["hstream_ui"]["video_roles"]["left"].push_back("left-camera.mov");
  const auto rejected_duplicate =
      hm::configurator_internal::select_explicit_stitching_videos(duplicate_arbitrary, /*force=*/true);
  ok &= expect(
      !rejected_duplicate.error.empty(), "An exact duplicate path must never replay the same arbitrary-named file");

  YAML::Node numbered_parts(YAML::NodeType::Map);
  numbered_parts["hstream_ui"]["video_roles"]["left"].push_back("left-12.mkv");
  numbered_parts["hstream_ui"]["video_roles"]["left"].push_back("left-2.mkv");
  const auto normalized_parts =
      hm::configurator_internal::select_explicit_stitching_videos(numbered_parts, /*force=*/true);
  ok &= expect(
      normalized_parts.error.empty() && normalized_parts.left == std::vector<std::string>{"left-2.mkv", "left-12.mkv"},
      "Explicit left/right part playlists must support Auto formats and sort multi-digit parts numerically");

  YAML::Node heterogeneous_camera(YAML::NodeType::Map);
  heterogeneous_camera["hstream_ui"]["video_roles"]["left"].push_back("VID_20260815_101000_001.MP4");
  heterogeneous_camera["hstream_ui"]["video_roles"]["left"].push_back("GX010007.MP4");
  heterogeneous_camera["hstream_ui"]["video_roles"]["left"].push_back("left-camera.mov");
  const auto preserved_heterogeneous =
      hm::configurator_internal::select_explicit_stitching_videos(heterogeneous_camera, /*force=*/true);
  ok &= expect(
      preserved_heterogeneous.error.empty() &&
          preserved_heterogeneous.left ==
              std::vector<std::string>{"VID_20260815_101000_001.MP4", "GX010007.MP4", "left-camera.mov"},
      "A heterogeneous explicit camera playlist must preserve the user's total recording order");

  YAML::Node duplicate_persisted(YAML::NodeType::Map);
  duplicate_persisted["game"]["videos"]["left"].push_back("cam1/GX010001.MP4");
  duplicate_persisted["game"]["videos"]["left"].push_back("cam1/GX010001.MP4");
  duplicate_persisted["game"]["videos"]["right"].push_back("cam2/GX010002.MP4");
  const auto rejected_persisted =
      hm::configurator_internal::select_explicit_stitching_videos(duplicate_persisted, /*force=*/false);
  ok &= expect(
      !rejected_persisted.error.empty(), "A persisted camera playlist must never replay an exact duplicate path");

  ok &= expect(
      !hm::configurator_internal::validate_mixed_explicit_auto_playlists(
           /*left_is_explicit=*/true,
           /*right_is_explicit=*/false,
           /*auto_left_chapters=*/0,
           /*auto_right_chapters=*/3)
              .ok() &&
          !hm::configurator_internal::validate_mixed_explicit_auto_playlists(
               /*left_is_explicit=*/false,
               /*right_is_explicit=*/true,
               /*auto_left_chapters=*/2,
               /*auto_right_chapters=*/0)
               .ok(),
      "Mixed Explicit/Auto selection must reject an ambiguous multi-file Auto camera timeline");
  ok &= expect(
      hm::configurator_internal::validate_mixed_explicit_auto_playlists(
          /*left_is_explicit=*/true,
          /*right_is_explicit=*/false,
          /*auto_left_chapters=*/0,
          /*auto_right_chapters=*/1)
              .ok() &&
          hm::configurator_internal::validate_mixed_explicit_auto_playlists(
              /*left_is_explicit=*/true,
              /*right_is_explicit=*/true,
              /*auto_left_chapters=*/4,
              /*auto_right_chapters=*/6)
              .ok(),
      "A single-file Auto side and two independently explicit playlists are unambiguous");

  const auto is_cleanup_directory_name = [](const std::string& name) {
    return name.rfind("hstream-cleanup-v2-", 0) == 0 || name.rfind(".hstream-cleanup-v2-", 0) == 0;
  };
  const fs::path custom_archive_dir = root / "configured-output" / "custom-archive-game";
  const fs::path custom_archive = custom_archive_dir / "operator-selected-name.mkv";
  const fs::path custom_recovery = custom_archive_dir / "operator-selected-name-finalization-failed-1.mkv";
  fs::create_directories(custom_archive_dir);
  std::ofstream(custom_archive, std::ios::binary) << "completed data from an interrupted custom archive";
  const auto recovered_custom_archive = hm::configurator_internal::preserve_existing_archive_work_file(custom_archive);
  std::ifstream recovered_input(custom_recovery, std::ios::binary);
  const std::string recovered_content{
      std::istreambuf_iterator<char>(recovered_input), std::istreambuf_iterator<char>()};
  ok &= expect(
      recovered_custom_archive.ok() && recovered_custom_archive->has_value() &&
          recovered_custom_archive->value() == custom_recovery && !fs::exists(custom_archive) &&
          recovered_content == "completed data from an interrupted custom archive",
      "Backend output configuration must durably preserve a nonempty custom work path before sink construction");

  const auto first_unique_work =
      hm::configurator_internal::reserve_unique_archive_work_file(custom_archive, "1234-review-run-a");
  const auto duplicate_unique_work =
      hm::configurator_internal::reserve_unique_archive_work_file(custom_archive, "1234-review-run-a");
  const auto second_unique_work =
      hm::configurator_internal::reserve_unique_archive_work_file(custom_archive, "5678-review-run-b");
  ok &= expect(
      first_unique_work.ok() && second_unique_work.ok() && *first_unique_work != *second_unique_work &&
          fs::is_regular_file(*first_unique_work) && fs::is_regular_file(*second_unique_work) &&
          duplicate_unique_work.status().code() == absl::StatusCode::kAlreadyExists,
      "Concurrent UI archive runs must reserve different work paths and never share or overwrite one another");

  const auto failed_unique_reservation = hm::configurator_internal::reserve_unique_archive_work_file(
      root / "missing-archive-parent" / "archive.mkv", "9999-no-parent");
  ok &= expect(
      !failed_unique_reservation.ok() && failed_unique_reservation.status().code() == absl::StatusCode::kInternal &&
          failed_unique_reservation.status().message().find("No such file or directory") != std::string::npos,
      "Unique work reservation must preserve non-collision errno diagnostics");

  std::map<std::string, std::string> claimed_archive_paths;
  const auto first_archive_claim =
      hm::configurator_internal::claim_unique_archive_output_path(claimed_archive_paths, custom_archive, "sink0");
  const auto duplicate_archive_claim = hm::configurator_internal::claim_unique_archive_output_path(
      claimed_archive_paths, custom_archive_dir / "." / custom_archive.filename(), "sink1");
  ok &= expect(
      first_archive_claim.ok() && duplicate_archive_claim.code() == absl::StatusCode::kInvalidArgument &&
          duplicate_archive_claim.message().find("sink0") != std::string::npos &&
          duplicate_archive_claim.message().find("sink1") != std::string::npos,
      "Two enabled encode sinks must never be allowed to write the same normalized archive output");

  const fs::path stale_run = custom_archive_dir / "operator-selected-name.hstream-run-99999999-88888888-dead.mkv";
  const fs::path stale_run_log = stale_run.string() + ".log";
  const fs::path stale_versioned_run = custom_archive_dir /
      ("operator-selected-name.hstream-run-v2-99999998-" + std::to_string(::getpid()) +
       "-01234567-89ab-cdef-0123-456789abcdef.mkv");
  const fs::path stale_pre_version_run = custom_archive_dir /
      ("operator-selected-name.hstream-run-99999997-" + std::to_string(::getpid()) +
       "-fedcba98-7654-3210-fedc-ba9876543210.mkv");
  const fs::path dead_versioned_run = custom_archive_dir /
      "operator-selected-name.hstream-run-v2-99999996-99999995-abcdef01-2345-6789-abcd-ef0123456789.mkv";
  const fs::path dead_pre_version_run = custom_archive_dir /
      "operator-selected-name.hstream-run-99999994-99999993-10fedcba-9876-5432-10fe-dcba98765432.mkv";
  const fs::path live_run = custom_archive_dir /
      ("operator-selected-name.hstream-run-" + std::to_string(::getpid()) + "-" + std::to_string(::getpid()) +
       "-live.mkv");
  const fs::path legacy_live_ui_run = custom_archive_dir /
      ("operator-selected-name.hstream-run-" + std::to_string(::getpid()) +
       "-00112233-4455-6677-8899-aabbccddeeff.mkv");
  std::ofstream(stale_run, std::ios::binary) << "stale unique run data";
  std::ofstream(stale_run_log, std::ios::binary) << "stale unique run log";
  std::ofstream(stale_versioned_run, std::ios::binary) << "stale versioned run with live UI parent";
  std::ofstream(stale_pre_version_run, std::ios::binary) << "stale pre-version run with live UI parent";
  std::ofstream(dead_versioned_run, std::ios::binary) << "stale versioned run with dead backend and UI";
  std::ofstream(dead_pre_version_run, std::ios::binary) << "stale pre-version run with dead backend and UI";
  std::ofstream(live_run, std::ios::binary) << "live unique run data";
  std::ofstream(legacy_live_ui_run, std::ios::binary) << "legacy work owned by live UI";
  const auto stale_recoveries = hm::configurator_internal::recover_stale_archive_work_files(custom_archive);
  bool stale_log_recovered_with_video = false;
  if (stale_recoveries.ok()) {
    for (const fs::path& recovery : *stale_recoveries) {
      std::ifstream recovered_log(recovery.string() + ".log", std::ios::binary);
      const std::string recovered_log_content{
          std::istreambuf_iterator<char>(recovered_log), std::istreambuf_iterator<char>()};
      stale_log_recovered_with_video =
          stale_log_recovered_with_video || recovered_log_content == "stale unique run log";
    }
  }
  ok &= expect(
      stale_recoveries.ok() && stale_recoveries->size() == 3 && !fs::exists(stale_run) && !fs::exists(stale_run_log) &&
          stale_log_recovered_with_video && fs::is_regular_file(stale_versioned_run) &&
          fs::is_regular_file(stale_pre_version_run) && !fs::exists(dead_versioned_run) &&
          !fs::exists(dead_pre_version_run) &&
          std::all_of(
              stale_recoveries->begin(),
              stale_recoveries->end(),
              [](const fs::path& path) {
                return fs::is_regular_file(path) && !fs::exists(path.string() + ".hstream-pin") &&
                    !fs::exists(path.string() + ".log.hstream-pin");
              }) &&
          fs::is_regular_file(live_run) && fs::is_regular_file(legacy_live_ui_run),
      "Restart recovery must pair each stale job log with its recovered video while retaining work whose owner is alive");
  const auto repeated_stale_recoveries = hm::configurator_internal::recover_stale_archive_work_files(custom_archive);
  ok &= expect(
      repeated_stale_recoveries.ok() && repeated_stale_recoveries->empty() && stale_recoveries.ok() &&
          fs::is_regular_file(stale_recoveries->front()),
      "Restart recovery must leave an already-recovered unique run at its stable recovery path");

  const fs::path provisional_log_dir = root / "archive-provisional-log";
  fs::create_directories(provisional_log_dir);
  const fs::path provisional_configured = provisional_log_dir / "provisional.mkv";
  const std::string provisional_run_id = "88888888-00112233-4455-6677-8899-aabbccddeeff";
  const fs::path provisional_source =
      provisional_log_dir / ("provisional.hstream-run-v3-99999999-" + provisional_run_id + ".mkv");
  const fs::path provisional_log =
      provisional_log_dir / ("provisional.hstream-run-ui-" + provisional_run_id + ".mkv.log");
  const fs::path provisional_resolved_log = provisional_source.string() + ".log";
  const fs::path provisional_recovery = provisional_log_dir / "provisional-finalization-failed-1.mkv";
  std::ofstream(provisional_source, std::ios::binary) << "video before UI path resolution";
  std::ofstream(provisional_log, std::ios::binary) << "provisional UI log";
  std::ofstream(provisional_resolved_log, std::ios::binary) << "foreign resolved log";
  fs::create_hard_link(provisional_source, provisional_source.string() + ".hstream-pin");
  fs::create_hard_link(provisional_log, provisional_log.string() + ".hstream-pin");
  const auto provisional_recoveries =
      hm::configurator_internal::recover_stale_archive_work_files(provisional_configured);
  std::ifstream provisional_recovered_log(provisional_recovery.string() + ".log", std::ios::binary);
  const std::string provisional_recovered_log_content{
      std::istreambuf_iterator<char>(provisional_recovered_log), std::istreambuf_iterator<char>()};
  std::ifstream provisional_foreign_log_stream(provisional_resolved_log, std::ios::binary);
  const std::string provisional_foreign_log_content{
      std::istreambuf_iterator<char>(provisional_foreign_log_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      provisional_recoveries.ok() && provisional_recoveries->size() == 1 &&
          provisional_recoveries->front() == provisional_recovery && !fs::exists(provisional_source) &&
          !fs::exists(provisional_log) && !fs::exists(provisional_source.string() + ".hstream-pin") &&
          !fs::exists(provisional_log.string() + ".hstream-pin") && fs::is_regular_file(provisional_recovery) &&
          !fs::exists(provisional_recovery.string() + ".hstream-pin") &&
          !fs::exists(provisional_recovery.string() + ".log.hstream-pin") &&
          provisional_recovered_log_content == "provisional UI log" &&
          provisional_foreign_log_content == "foreign resolved log",
      "Stale recovery must prefer the guarded provisional UI log and leave a foreign resolved sidecar untouched");

  const fs::path dual_guarded_dir = root / "archive-dual-guarded-log";
  fs::create_directories(dual_guarded_dir);
  const fs::path dual_guarded_configured = dual_guarded_dir / "dual.mkv";
  const std::string dual_guarded_run_id = "77777777-00112233-4455-6677-8899-aabbccddeeff";
  const fs::path dual_guarded_source =
      dual_guarded_dir / ("dual.hstream-run-v3-99999999-" + dual_guarded_run_id + ".mkv");
  const fs::path dual_guarded_resolved_log = dual_guarded_source.string() + ".log";
  const fs::path dual_guarded_provisional_log =
      dual_guarded_dir / ("dual.hstream-run-ui-" + dual_guarded_run_id + ".mkv.log");
  std::ofstream(dual_guarded_source, std::ios::binary) << "dual guarded video";
  std::ofstream(dual_guarded_resolved_log, std::ios::binary) << "newer resolved log";
  std::ofstream(dual_guarded_provisional_log, std::ios::binary) << "older provisional log";
  fs::create_hard_link(dual_guarded_source, dual_guarded_source.string() + ".hstream-pin");
  fs::create_hard_link(dual_guarded_resolved_log, dual_guarded_resolved_log.string() + ".hstream-pin");
  fs::create_hard_link(dual_guarded_provisional_log, dual_guarded_provisional_log.string() + ".hstream-pin");
  const auto dual_guarded_recovery =
      hm::configurator_internal::recover_stale_archive_work_files(dual_guarded_configured);
  ok &= expect(
      !dual_guarded_recovery.ok() && dual_guarded_recovery.status().code() == absl::StatusCode::kFailedPrecondition &&
          fs::is_regular_file(dual_guarded_source) && fs::is_regular_file(dual_guarded_resolved_log) &&
          fs::is_regular_file(dual_guarded_provisional_log),
      "Stale recovery must reject distinct guarded provisional and resolved logs instead of pairing stale contents");

  const fs::path log_collision_dir = root / "archive-log-collision";
  fs::create_directories(log_collision_dir);
  const fs::path log_collision_archive = log_collision_dir / "collision.mkv";
  const fs::path log_collision_stale = log_collision_dir / "collision.hstream-run-99999999-dead.mkv";
  const fs::path occupied_video = log_collision_dir / "collision-finalization-failed-1.mkv";
  const fs::path occupied_log = log_collision_dir / "collision-finalization-failed-1.mkv.log";
  const fs::path expected_collision_recovery = log_collision_dir / "collision-finalization-failed-2.mkv";
  std::ofstream(log_collision_stale, std::ios::binary) << "legacy work without a log";
  std::ofstream(occupied_log, std::ios::binary) << "unrelated existing log";
  const auto collision_recoveries = hm::configurator_internal::recover_stale_archive_work_files(log_collision_archive);
  std::ifstream occupied_log_stream(occupied_log, std::ios::binary);
  const std::string occupied_log_content{
      std::istreambuf_iterator<char>(occupied_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream collision_recovery_stream(expected_collision_recovery, std::ios::binary);
  const std::string collision_recovery_content{
      std::istreambuf_iterator<char>(collision_recovery_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      collision_recoveries.ok() && collision_recoveries->size() == 1 &&
          collision_recoveries->front() == expected_collision_recovery && !fs::exists(log_collision_stale) &&
          !fs::exists(occupied_video) && collision_recovery_content == "legacy work without a log" &&
          !fs::exists(expected_collision_recovery.string() + ".log") &&
          occupied_log_content == "unrelated existing log",
      "Recovery of a video without a log must skip basenames occupied by unrelated log sidecars");

  const fs::path orphan_guard_dir = root / "archive-orphan-guard-collision";
  fs::create_directories(orphan_guard_dir);
  const fs::path orphan_guard_archive = orphan_guard_dir / "orphan.mkv";
  const fs::path orphan_guard_stale = orphan_guard_dir / "orphan.hstream-run-99999999-dead.mkv";
  const fs::path orphan_guard_stale_log = orphan_guard_stale.string() + ".log";
  const fs::path orphan_guard_occupied = orphan_guard_dir / "orphan-finalization-failed-1.mkv";
  const fs::path orphan_guard_occupied_log = orphan_guard_occupied.string() + ".log";
  const fs::path orphan_guard_expected = orphan_guard_dir / "orphan-finalization-failed-2.mkv";
  const fs::path orphan_guard_expected_log = orphan_guard_expected.string() + ".log";
  const fs::path orphan_guard_backing = orphan_guard_dir / "prior-video-backing";
  const fs::path orphan_log_guard_backing = orphan_guard_dir / "prior-log-backing";
  std::ofstream(orphan_guard_stale, std::ios::binary) << "new stale video";
  std::ofstream(orphan_guard_stale_log, std::ios::binary) << "new stale log";
  std::ofstream(orphan_guard_backing, std::ios::binary) << "prior guarded video";
  std::ofstream(orphan_log_guard_backing, std::ios::binary) << "prior guarded log";
  fs::create_hard_link(orphan_guard_backing, orphan_guard_occupied.string() + ".hstream-pin");
  fs::create_hard_link(orphan_log_guard_backing, orphan_guard_occupied_log.string() + ".hstream-pin");
  const auto orphan_guard_recoveries =
      hm::configurator_internal::recover_stale_archive_work_files(orphan_guard_archive);
  std::ifstream orphan_guard_recovery_stream(orphan_guard_occupied, std::ios::binary);
  const std::string orphan_guard_recovery_content{
      std::istreambuf_iterator<char>(orphan_guard_recovery_stream), std::istreambuf_iterator<char>()};
  std::ifstream orphan_guard_recovery_log_stream(orphan_guard_occupied_log, std::ios::binary);
  const std::string orphan_guard_recovery_log_content{
      std::istreambuf_iterator<char>(orphan_guard_recovery_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream prior_guard_recovery_stream(orphan_guard_expected, std::ios::binary);
  const std::string prior_guard_recovery_content{
      std::istreambuf_iterator<char>(prior_guard_recovery_stream), std::istreambuf_iterator<char>()};
  std::ifstream prior_guard_recovery_log_stream(orphan_guard_expected_log, std::ios::binary);
  const std::string prior_guard_recovery_log_content{
      std::istreambuf_iterator<char>(prior_guard_recovery_log_stream), std::istreambuf_iterator<char>()};
  const bool orphan_guard_recovery_ok = orphan_guard_recoveries.ok() && orphan_guard_recoveries->size() == 2 &&
      orphan_guard_recoveries->at(0) == orphan_guard_occupied &&
      orphan_guard_recoveries->at(1) == orphan_guard_expected &&
      orphan_guard_recovery_content == "prior guarded video" &&
      orphan_guard_recovery_log_content == "prior guarded log" && prior_guard_recovery_content == "new stale video" &&
      prior_guard_recovery_log_content == "new stale log" && !fs::exists(orphan_guard_stale) &&
      !fs::exists(orphan_guard_stale_log) && !fs::exists(orphan_guard_occupied.string() + ".hstream-pin") &&
      !fs::exists(orphan_guard_occupied_log.string() + ".hstream-pin");
  if (!orphan_guard_recovery_ok) {
    std::cerr << "orphan guard recovery status=" << orphan_guard_recoveries.status()
              << " size=" << (orphan_guard_recoveries.ok() ? orphan_guard_recoveries->size() : 0)
              << " new-video=" << orphan_guard_recovery_content << " new-log=" << orphan_guard_recovery_log_content
              << " prior-video=" << prior_guard_recovery_content << " prior-log=" << prior_guard_recovery_log_content
              << '\n';
  }
  ok &= expect(
      orphan_guard_recovery_ok,
      "Recovery must reconcile an older guard-only transaction before preserving a new stale archive");

  const auto interrupted_recovery_is_reconciled =
      [&](const std::string& name, bool has_log, bool destination_log_exists, bool destination_video_exists) {
        const fs::path interrupted_dir = root / ("archive-interrupted-" + name);
        fs::create_directories(interrupted_dir);
        const fs::path configured = interrupted_dir / (name + ".mkv");
        const fs::path source = interrupted_dir / (name + ".hstream-run-99999999-dead.mkv");
        const fs::path source_log = source.string() + ".log";
        const fs::path destination = interrupted_dir / (name + "-finalization-failed-1.mkv");
        const fs::path destination_log = destination.string() + ".log";
        std::ofstream(source, std::ios::binary) << name << " video";
        if (has_log)
          std::ofstream(source_log, std::ios::binary) << name << " log";
        if (destination_log_exists)
          fs::create_hard_link(has_log ? source_log : source, destination_log);
        if (destination_video_exists)
          fs::create_hard_link(source, destination);

        const auto recoveries = hm::configurator_internal::recover_stale_archive_work_files(configured);
        std::ifstream recovered_video_stream(destination, std::ios::binary);
        const std::string recovered_video{
            std::istreambuf_iterator<char>(recovered_video_stream), std::istreambuf_iterator<char>()};
        std::ifstream recovered_log_stream(destination_log, std::ios::binary);
        const std::string recovered_log{
            std::istreambuf_iterator<char>(recovered_log_stream), std::istreambuf_iterator<char>()};
        return recoveries.ok() && recoveries->size() == 1 && recoveries->front() == destination &&
            recovered_video == name + " video" && !fs::exists(source) && !fs::exists(source_log) &&
            (has_log ? recovered_log == name + " log" : !fs::exists(destination_log));
      };
  ok &= expect(
      interrupted_recovery_is_reconciled("sidecar-log-linked", true, true, false) &&
          interrupted_recovery_is_reconciled("sidecar-pair-linked", true, true, true) &&
          interrupted_recovery_is_reconciled("no-log-marker-linked", false, true, false) &&
          interrupted_recovery_is_reconciled("no-log-pair-linked", false, true, true) &&
          interrupted_recovery_is_reconciled("no-log-video-linked", false, false, true),
      "Restart recovery must reconcile every interrupted hard-link publication boundary without splitting artifacts");

  const fs::path guarded_reconcile_dir = root / "archive-guarded-reconcile";
  fs::create_directories(guarded_reconcile_dir);
  const fs::path guarded_reconcile_configured = guarded_reconcile_dir / "guarded.mkv";
  // A legacy unnumbered interrupted recovery remains discoverable, while a
  // new rescue of its guarded content receives a positive version.
  const fs::path guarded_reconcile_recovery = guarded_reconcile_dir / "guarded-finalization-failed.mkv";
  const fs::path guarded_reconcile_log = guarded_reconcile_recovery.string() + ".log";
  const fs::path guarded_reconcile_expected = guarded_reconcile_dir / "guarded-finalization-failed-1.mkv";
  const fs::path guarded_reconcile_expected_log = guarded_reconcile_expected.string() + ".log";
  const fs::path guarded_video_backing = guarded_reconcile_dir / "trusted-video-backing";
  const fs::path guarded_log_backing = guarded_reconcile_dir / "trusted-log-backing";
  std::ofstream(guarded_video_backing, std::ios::binary) << "trusted guarded video";
  std::ofstream(guarded_log_backing, std::ios::binary) << "trusted guarded log";
  std::ofstream(guarded_reconcile_recovery, std::ios::binary) << "foreign visible recovery";
  fs::create_hard_link(guarded_log_backing, guarded_reconcile_log);
  fs::create_hard_link(guarded_video_backing, guarded_reconcile_recovery.string() + ".hstream-pin");
  fs::create_hard_link(guarded_log_backing, guarded_reconcile_log.string() + ".hstream-pin");
  const auto guarded_reconciled =
      hm::configurator_internal::recover_stale_archive_work_files(guarded_reconcile_configured);
  std::ifstream guarded_reconciled_video_stream(guarded_reconcile_expected, std::ios::binary);
  const std::string guarded_reconciled_video{
      std::istreambuf_iterator<char>(guarded_reconciled_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream guarded_reconciled_log_stream(guarded_reconcile_expected_log, std::ios::binary);
  const std::string guarded_reconciled_log{
      std::istreambuf_iterator<char>(guarded_reconciled_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream guarded_foreign_stream(guarded_reconcile_recovery, std::ios::binary);
  const std::string guarded_foreign{
      std::istreambuf_iterator<char>(guarded_foreign_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      guarded_reconciled.ok() && guarded_reconciled->size() == 1 &&
          guarded_reconciled->front() == guarded_reconcile_expected &&
          guarded_reconciled_video == "trusted guarded video" && guarded_reconciled_log == "trusted guarded log" &&
          guarded_foreign == "foreign visible recovery" &&
          !fs::exists(guarded_reconcile_expected.string() + ".hstream-pin") &&
          !fs::exists(guarded_reconcile_expected_log.string() + ".hstream-pin"),
      "Restart reconciliation must rescue trusted guarded identities instead of reporting a replaced visible pair");

  const fs::path unguarded_reconcile_dir = root / "archive-unguarded-reconcile";
  fs::create_directories(unguarded_reconcile_dir);
  const fs::path unguarded_reconcile_configured = unguarded_reconcile_dir / "unguarded.mkv";
  const fs::path unguarded_reconcile_recovery = unguarded_reconcile_dir / "unguarded-finalization-failed-1.mkv";
  std::ofstream(unguarded_reconcile_recovery, std::ios::binary) << "unguarded foreign recovery";
  const auto unguarded_reconciled =
      hm::configurator_internal::recover_stale_archive_work_files(unguarded_reconcile_configured);
  ok &= expect(
      unguarded_reconciled.ok() && unguarded_reconciled->empty() && fs::is_regular_file(unguarded_reconcile_recovery),
      "Restart reconciliation must not report an unguarded recovery artifact as an interrupted committed transaction");

  const auto interrupted_collision_is_reconciled =
      [&](const std::string& name, bool has_log, bool destination_video_is_foreign) {
        const fs::path interrupted_dir = root / ("archive-interrupted-collision-" + name);
        fs::create_directories(interrupted_dir);
        const fs::path configured = interrupted_dir / (name + ".mkv");
        const fs::path source = interrupted_dir / (name + ".hstream-run-99999999-dead.mkv");
        const fs::path source_log = source.string() + ".log";
        const fs::path collided_destination = interrupted_dir / (name + "-finalization-failed-1.mkv");
        const fs::path collided_log = collided_destination.string() + ".log";
        const fs::path expected_destination = interrupted_dir / (name + "-finalization-failed-2.mkv");
        const fs::path expected_log = expected_destination.string() + ".log";
        std::ofstream(source, std::ios::binary) << name << " video";
        if (has_log)
          std::ofstream(source_log, std::ios::binary) << name << " log";
        if (destination_video_is_foreign) {
          std::ofstream(collided_destination, std::ios::binary) << "foreign video";
          fs::create_hard_link(has_log ? source_log : source, collided_log);
        } else {
          fs::create_hard_link(source, collided_destination);
          std::ofstream(collided_log, std::ios::binary) << "foreign log";
        }

        const auto recoveries = hm::configurator_internal::recover_stale_archive_work_files(configured);
        std::ifstream collided_video_stream(collided_destination, std::ios::binary);
        const std::string collided_video{
            std::istreambuf_iterator<char>(collided_video_stream), std::istreambuf_iterator<char>()};
        std::ifstream collided_log_stream(collided_log, std::ios::binary);
        const std::string collided_log_content{
            std::istreambuf_iterator<char>(collided_log_stream), std::istreambuf_iterator<char>()};
        std::ifstream recovered_video_stream(expected_destination, std::ios::binary);
        const std::string recovered_video{
            std::istreambuf_iterator<char>(recovered_video_stream), std::istreambuf_iterator<char>()};
        std::ifstream recovered_log_stream(expected_log, std::ios::binary);
        const std::string recovered_log{
            std::istreambuf_iterator<char>(recovered_log_stream), std::istreambuf_iterator<char>()};
        const bool collided_pair_cleaned = destination_video_is_foreign
            ? collided_video == "foreign video" && !fs::exists(collided_log)
            : !fs::exists(collided_destination) && collided_log_content == "foreign log";
        return recoveries.ok() && recoveries->size() == 1 && recoveries->front() == expected_destination &&
            collided_pair_cleaned && !fs::exists(source) && !fs::exists(source_log) &&
            recovered_video == name + " video" &&
            (has_log ? recovered_log == name + " log" : !fs::exists(expected_log));
      };
  ok &= expect(
      interrupted_collision_is_reconciled("log-with-foreign-video", true, true) &&
          interrupted_collision_is_reconciled("video-with-foreign-log", true, false) &&
          interrupted_collision_is_reconciled("marker-with-foreign-video", false, true) &&
          interrupted_collision_is_reconciled("video-with-foreign-sidecar", false, false),
      "Restart recovery must remove only its owned half of an interrupted collision before retrying another suffix");

  const fs::path replaced_publication_dir = root / "archive-replaced-publication";
  fs::create_directories(replaced_publication_dir);
  const fs::path replaced_publication_source = replaced_publication_dir / "replaced.mkv";
  const fs::path replaced_publication_source_log = replaced_publication_source.string() + ".log";
  const fs::path replaced_publication_destination = replaced_publication_dir / "replaced-finalization-failed-1.mkv";
  const fs::path replaced_publication_destination_log = replaced_publication_destination.string() + ".log";
  std::ofstream(replaced_publication_source, std::ios::binary) << "trusted source video";
  std::ofstream(replaced_publication_source_log, std::ios::binary) << "trusted source log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RECOVERY", "1", TRUE);
  const auto replaced_publication =
      hm::configurator_internal::preserve_existing_archive_work_file(replaced_publication_source);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RECOVERY");
  std::ifstream replaced_publication_stream(replaced_publication_destination, std::ios::binary);
  const std::string replaced_publication_content{
      std::istreambuf_iterator<char>(replaced_publication_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !replaced_publication.ok() && fs::is_regular_file(replaced_publication_source) &&
          fs::is_regular_file(replaced_publication_source_log) &&
          replaced_publication_content == "injected foreign archive recovery" &&
          !fs::exists(replaced_publication_destination_log),
      "A replaced published destination must retain both trusted sources and clean only the owned partial sidecar");

  const fs::path replaced_marker_dir = root / "archive-replaced-marker";
  fs::create_directories(replaced_marker_dir);
  const fs::path replaced_marker_source = replaced_marker_dir / "marker.mkv";
  const fs::path replaced_marker_destination = replaced_marker_dir / "marker-finalization-failed-1.mkv";
  const fs::path replaced_marker_sidecar = replaced_marker_destination.string() + ".log";
  std::ofstream(replaced_marker_source, std::ios::binary) << "trusted video without a log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RECOVERY_MARKER", "1", TRUE);
  const auto replaced_marker = hm::configurator_internal::preserve_existing_archive_work_file(replaced_marker_source);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RECOVERY_MARKER");
  std::ifstream replaced_marker_source_stream(replaced_marker_source, std::ios::binary);
  const std::string replaced_marker_source_content{
      std::istreambuf_iterator<char>(replaced_marker_source_stream), std::istreambuf_iterator<char>()};
  std::ifstream replaced_marker_stream(replaced_marker_sidecar, std::ios::binary);
  const std::string replaced_marker_content{
      std::istreambuf_iterator<char>(replaced_marker_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !replaced_marker.ok() && replaced_marker_source_content == "trusted video without a log" &&
          !fs::exists(replaced_marker_destination) &&
          replaced_marker_content == "injected foreign archive recovery marker",
      "No-log recovery must keep its reservation through video publication and retain the source if that marker is replaced");

  const fs::path post_quarantine_dir = root / "archive-post-quarantine-replacement";
  fs::create_directories(post_quarantine_dir);
  const fs::path post_quarantine_source = post_quarantine_dir / "post-quarantine.mkv";
  const fs::path post_quarantine_log = post_quarantine_source.string() + ".log";
  const fs::path post_quarantine_destination = post_quarantine_dir / "post-quarantine-finalization-failed-1.mkv";
  const fs::path post_quarantine_destination_log = post_quarantine_destination.string() + ".log";
  std::ofstream(post_quarantine_source, std::ios::binary) << "trusted post-quarantine video";
  std::ofstream(post_quarantine_log, std::ios::binary) << "trusted post-quarantine log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_AFTER_QUARANTINE", "1", TRUE);
  const auto post_quarantine = hm::configurator_internal::preserve_existing_archive_work_file(post_quarantine_source);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_AFTER_QUARANTINE");
  std::ifstream post_quarantine_source_stream(post_quarantine_source, std::ios::binary);
  const std::string post_quarantine_source_content{
      std::istreambuf_iterator<char>(post_quarantine_source_stream), std::istreambuf_iterator<char>()};
  std::ifstream post_quarantine_destination_stream(post_quarantine_destination, std::ios::binary);
  const std::string post_quarantine_destination_content{
      std::istreambuf_iterator<char>(post_quarantine_destination_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !post_quarantine.ok() && post_quarantine_source_content == "trusted post-quarantine video" &&
          fs::is_regular_file(post_quarantine_log) &&
          post_quarantine_destination_content == "injected foreign archive after quarantine" &&
          !fs::exists(post_quarantine_destination_log),
      "Protected cleanup must restore its pinned source and retire its partial sidecar if publication is replaced after quarantine unlink");

  const fs::path early_quarantine_dir = root / "archive-early-quarantine-rollback";
  fs::create_directories(early_quarantine_dir);
  const fs::path early_quarantine_source = early_quarantine_dir / "early-quarantine.mkv";
  const fs::path early_quarantine_recovery = early_quarantine_dir / "early-quarantine-finalization-failed-1.mkv";
  const fs::path early_quarantine_guard = early_quarantine_source.string() + ".hstream-pin";
  std::ofstream(early_quarantine_source, std::ios::binary) << "trusted early-quarantine video";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLICATION_AND_SOURCE_DURING_QUARANTINE", "1", TRUE);
  const auto early_quarantine = hm::configurator_internal::preserve_existing_archive_work_file(early_quarantine_source);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLICATION_AND_SOURCE_DURING_QUARANTINE");
  std::ifstream early_quarantine_source_stream(early_quarantine_source, std::ios::binary);
  const std::string early_quarantine_source_content{
      std::istreambuf_iterator<char>(early_quarantine_source_stream), std::istreambuf_iterator<char>()};
  std::ifstream early_quarantine_recovery_stream(early_quarantine_recovery, std::ios::binary);
  const std::string early_quarantine_recovery_content{
      std::istreambuf_iterator<char>(early_quarantine_recovery_stream), std::istreambuf_iterator<char>()};
  std::ifstream early_quarantine_guard_stream(early_quarantine_guard, std::ios::binary);
  const std::string early_quarantine_guard_content{
      std::istreambuf_iterator<char>(early_quarantine_guard_stream), std::istreambuf_iterator<char>()};
  bool early_quarantine_hidden_entry = false;
  for (const auto& entry : fs::directory_iterator(early_quarantine_dir)) {
    if (entry.is_directory() && is_cleanup_directory_name(entry.path().filename().string()))
      early_quarantine_hidden_entry = true;
  }
  ok &= expect(
      !early_quarantine.ok() && early_quarantine_source_content == "injected foreign source during quarantine" &&
          early_quarantine_recovery_content == "injected foreign publication during quarantine" &&
          early_quarantine_guard_content == "trusted early-quarantine video" && !early_quarantine_hidden_entry,
      "Early quarantine rollback must retain the pinned inode at a durable guard when both original and published names are replaced");

  const fs::path interrupted_quarantine_dir = root / "archive-interrupted-quarantine";
  fs::create_directories(interrupted_quarantine_dir);
  const fs::path interrupted_quarantine_configured = interrupted_quarantine_dir / "interrupted-quarantine.mkv";
  const fs::path interrupted_quarantine_source =
      interrupted_quarantine_dir / "interrupted-quarantine.hstream-run-99999999-dead.mkv";
  const fs::path interrupted_quarantine_source_log = interrupted_quarantine_source.string() + ".log";
  const fs::path interrupted_quarantine_recovery =
      interrupted_quarantine_dir / "interrupted-quarantine-finalization-failed-1.mkv";
  const fs::path unrelated_cleanup_lookalike = interrupted_quarantine_dir / "notes.hstream-cleanup-pin";
  const fs::path unrelated_cleanup_directory =
      interrupted_quarantine_dir / ".hstream-cleanup-v2-dddddddd-eeee-4fff-8aaa-bbbbbbbbbbbb";
  const fs::path unrelated_cleanup_guard = unrelated_cleanup_directory / "guard";
  const fs::path unrelated_cleanup_fallback = unrelated_cleanup_directory / "fallback";
  const fs::path unrelated_cleanup_sibling_owner = unrelated_cleanup_directory.string() + ".hstream-owner";
  std::ofstream(interrupted_quarantine_source, std::ios::binary) << "trusted interrupted-quarantine video";
  std::ofstream(interrupted_quarantine_source_log, std::ios::binary) << "trusted interrupted-quarantine log";
  std::ofstream(unrelated_cleanup_lookalike, std::ios::binary) << "unrelated cleanup-looking notes";
  fs::create_directories(unrelated_cleanup_directory);
  std::ofstream(unrelated_cleanup_guard, std::ios::binary) << "unrelated exact cleanup guard";
  fs::create_hard_link(unrelated_cleanup_guard, unrelated_cleanup_fallback);
  std::ofstream(unrelated_cleanup_sibling_owner, std::ios::binary) << "hstream-cleanup-v2\ndW5yZWxhdGVkLm1rdg==";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE", "1", TRUE);
  const auto interrupted_quarantine_first =
      hm::configurator_internal::recover_stale_archive_work_files(interrupted_quarantine_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE");
  const auto interrupted_quarantine_restart =
      hm::configurator_internal::recover_stale_archive_work_files(interrupted_quarantine_configured);
  std::ifstream interrupted_quarantine_video_stream(interrupted_quarantine_recovery, std::ios::binary);
  const std::string interrupted_quarantine_video{
      std::istreambuf_iterator<char>(interrupted_quarantine_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream interrupted_quarantine_log_stream(interrupted_quarantine_recovery.string() + ".log", std::ios::binary);
  const std::string interrupted_quarantine_log{
      std::istreambuf_iterator<char>(interrupted_quarantine_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream unrelated_cleanup_lookalike_stream(unrelated_cleanup_lookalike, std::ios::binary);
  const std::string unrelated_cleanup_lookalike_content{
      std::istreambuf_iterator<char>(unrelated_cleanup_lookalike_stream), std::istreambuf_iterator<char>()};
  bool interrupted_quarantine_cleanup_remains = false;
  for (const auto& entry : fs::directory_iterator(interrupted_quarantine_dir)) {
    if (entry.is_directory() && entry.path() != unrelated_cleanup_directory &&
        is_cleanup_directory_name(entry.path().filename().string()))
      interrupted_quarantine_cleanup_remains = true;
  }
  ok &= expect(
      !interrupted_quarantine_first.ok() && interrupted_quarantine_restart.ok() &&
          interrupted_quarantine_restart->size() == 1 &&
          interrupted_quarantine_restart->front() == interrupted_quarantine_recovery &&
          interrupted_quarantine_video == "trusted interrupted-quarantine video" &&
          interrupted_quarantine_log == "trusted interrupted-quarantine log" &&
          !interrupted_quarantine_cleanup_remains &&
          !fs::exists(interrupted_quarantine_source.string() + ".hstream-cleanup-pin") &&
          unrelated_cleanup_lookalike_content == "unrelated cleanup-looking notes" &&
          fs::is_directory(unrelated_cleanup_directory) && fs::exists(unrelated_cleanup_guard) &&
          fs::exists(unrelated_cleanup_fallback) && fs::exists(unrelated_cleanup_sibling_owner) &&
          !fs::exists(interrupted_quarantine_dir / "notes"),
      "Restart must reconcile a crash after quarantine without claiming unrelated cleanup-looking user entries");

  const fs::path live_cleanup_dir = root / "archive-live-cleanup-lock";
  fs::create_directories(live_cleanup_dir);
  const fs::path live_cleanup_configured = live_cleanup_dir / "live-cleanup.mkv";
  const fs::path live_cleanup_source = live_cleanup_dir / "live-cleanup.hstream-run-99999999-dead.mkv";
  const fs::path live_cleanup_fallback = live_cleanup_source.string() + ".hstream-cleanup-pin";
  const fs::path live_cleanup_transaction =
      live_cleanup_dir / ".hstream-cleanup-v2-aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
  const fs::path live_cleanup_owner = live_cleanup_transaction / "owner";
  std::ofstream(live_cleanup_source, std::ios::binary) << "trusted live cleanup video";
  fs::create_hard_link(live_cleanup_source, live_cleanup_fallback);
  fs::create_directories(live_cleanup_transaction);
  fs::rename(live_cleanup_source, live_cleanup_transaction / "entry");
  const std::string live_cleanup_target_name = live_cleanup_source.filename().string();
  gchar* live_cleanup_encoded_target = g_base64_encode(
      reinterpret_cast<const guchar*>(live_cleanup_target_name.data()), live_cleanup_target_name.size());
  std::ofstream(live_cleanup_owner, std::ios::binary) << "hstream-cleanup-v2\n" << live_cleanup_encoded_target;
  g_free(live_cleanup_encoded_target);
  const int live_cleanup_fd = ::open(live_cleanup_transaction.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  const bool live_cleanup_locked = live_cleanup_fd >= 0 && ::flock(live_cleanup_fd, LOCK_EX | LOCK_NB) == 0;
  const auto live_cleanup_skipped =
      hm::configurator_internal::recover_stale_archive_work_files(live_cleanup_configured);
  const bool live_cleanup_unchanged = live_cleanup_skipped.ok() && live_cleanup_skipped->empty() &&
      fs::exists(live_cleanup_transaction / "entry") && fs::exists(live_cleanup_fallback) &&
      fs::exists(live_cleanup_owner);
  if (live_cleanup_fd >= 0)
    ::close(live_cleanup_fd);
  const auto live_cleanup_resumed =
      hm::configurator_internal::recover_stale_archive_work_files(live_cleanup_configured);
  std::ifstream live_cleanup_recovery_stream(
      live_cleanup_dir / "live-cleanup-finalization-failed-1.mkv", std::ios::binary);
  const std::string live_cleanup_recovery_content{
      std::istreambuf_iterator<char>(live_cleanup_recovery_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      live_cleanup_locked && live_cleanup_unchanged && live_cleanup_resumed.ok() && live_cleanup_resumed->size() == 1 &&
          live_cleanup_recovery_content == "trusted live cleanup video" && !fs::exists(live_cleanup_transaction) &&
          !fs::exists(live_cleanup_owner) && !fs::exists(live_cleanup_fallback),
      "Cleanup reconciliation must skip a live locked transaction and resume it only after ownership is released");

  const fs::path scoped_cleanup_dir = root / "archive-scoped-cleanup-owner";
  fs::create_directories(scoped_cleanup_dir);
  const fs::path scoped_cleanup_configured = scoped_cleanup_dir / "scoped-cleanup.mkv";
  const fs::path scoped_cleanup_target = scoped_cleanup_dir / "scoped-cleanup.hstream-run-99999999-dead.mkv";
  const fs::path scoped_cleanup_unrelated = scoped_cleanup_dir / "unrelated-hardlink.mkv";
  const fs::path scoped_cleanup_transaction =
      scoped_cleanup_dir / ".hstream-cleanup-v2-bbbbbbbb-cccc-4ddd-8eee-ffffffffffff";
  fs::create_directories(scoped_cleanup_transaction);
  const fs::path scoped_cleanup_entry = scoped_cleanup_transaction / "entry";
  const fs::path scoped_cleanup_owner = scoped_cleanup_transaction / "owner";
  std::ofstream(scoped_cleanup_entry, std::ios::binary) << "trusted scoped cleanup inode";
  fs::create_hard_link(scoped_cleanup_entry, scoped_cleanup_unrelated);
  const std::string scoped_cleanup_target_name = scoped_cleanup_target.filename().string();
  gchar* scoped_cleanup_encoded_target = g_base64_encode(
      reinterpret_cast<const guchar*>(scoped_cleanup_target_name.data()), scoped_cleanup_target_name.size());
  std::ofstream(scoped_cleanup_owner, std::ios::binary) << "hstream-cleanup-v2\n" << scoped_cleanup_encoded_target;
  g_free(scoped_cleanup_encoded_target);
  const auto scoped_cleanup_recovery =
      hm::configurator_internal::recover_stale_archive_work_files(scoped_cleanup_configured);
  std::ifstream scoped_cleanup_unrelated_stream(scoped_cleanup_unrelated, std::ios::binary);
  const std::string scoped_cleanup_unrelated_content{
      std::istreambuf_iterator<char>(scoped_cleanup_unrelated_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !scoped_cleanup_recovery.ok() && !fs::exists(scoped_cleanup_target) &&
          !fs::exists(scoped_cleanup_target.string() + ".hstream-cleanup-pin") && fs::exists(scoped_cleanup_entry) &&
          fs::exists(scoped_cleanup_owner) && scoped_cleanup_unrelated_content == "trusted scoped cleanup inode",
      "Cleanup reconciliation must retain private evidence instead of claiming a hardlink outside its owner target");

  const fs::path fallback_retirement_dir = root / "archive-fallback-retirement-interruption";
  fs::create_directories(fallback_retirement_dir);
  const fs::path fallback_retirement_configured = fallback_retirement_dir / "fallback-retirement.mkv";
  const fs::path fallback_retirement_source =
      fallback_retirement_dir / "fallback-retirement.hstream-run-99999999-dead.mkv";
  const fs::path fallback_retirement_recovery =
      fallback_retirement_dir / "fallback-retirement-finalization-failed-1.mkv";
  std::ofstream(fallback_retirement_source, std::ios::binary) << "trusted fallback-retirement video";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_QUARANTINE", "1", TRUE);
  const auto fallback_retirement_first =
      hm::configurator_internal::recover_stale_archive_work_files(fallback_retirement_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_QUARANTINE");
  const auto fallback_retirement_restart =
      hm::configurator_internal::recover_stale_archive_work_files(fallback_retirement_configured);
  std::ifstream fallback_retirement_recovery_stream(fallback_retirement_recovery, std::ios::binary);
  const std::string fallback_retirement_recovery_content{
      std::istreambuf_iterator<char>(fallback_retirement_recovery_stream), std::istreambuf_iterator<char>()};
  bool fallback_retirement_cleanup_remains = false;
  for (const fs::path& entry : fs::directory_iterator(fallback_retirement_dir)) {
    if (is_cleanup_directory_name(entry.filename().string()))
      fallback_retirement_cleanup_remains = true;
  }
  ok &= expect(
      !fallback_retirement_first.ok() && fallback_retirement_restart.ok() && fallback_retirement_restart->size() == 1 &&
          fallback_retirement_recovery_content == "trusted fallback-retirement video" &&
          !fallback_retirement_cleanup_remains,
      "Restart must finish a committed deletion interrupted after cleanup fallback quarantine");

  const fs::path committed_retirement_dir = root / "archive-committed-retirement-interruption";
  fs::create_directories(committed_retirement_dir);
  const fs::path committed_retirement_target = committed_retirement_dir / "committed-retirement.mkv";
  std::ofstream(committed_retirement_target, std::ios::binary) << "trusted committed-retirement video";
  struct stat committed_retirement_stat{};
  const bool committed_retirement_stat_ok =
      ::lstat(committed_retirement_target.c_str(), &committed_retirement_stat) == 0;
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_RETIREMENT", "1", TRUE);
  const absl::Status committed_retirement_first = committed_retirement_stat_ok
      ? hm::configurator_internal::remove_archive_entry_if_owned_for_test(
            committed_retirement_target,
            static_cast<uintmax_t>(committed_retirement_stat.st_dev),
            static_cast<uintmax_t>(committed_retirement_stat.st_ino))
      : absl::InternalError("committed-retirement fixture identity is unavailable");
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_RETIREMENT");
  fs::path committed_retirement_transaction;
  for (const fs::path& entry : fs::directory_iterator(committed_retirement_dir)) {
    if (fs::is_directory(entry) && is_cleanup_directory_name(entry.filename().string()))
      committed_retirement_transaction = entry;
  }
  const bool committed_retirement_authenticated = !committed_retirement_transaction.empty() &&
      fs::exists(committed_retirement_transaction / "owner") &&
      fs::exists(committed_retirement_transaction / "committed") &&
      fs::exists(committed_retirement_transaction / "guard") &&
      !fs::exists(committed_retirement_transaction / "fallback") &&
      !fs::exists(committed_retirement_transaction / "entry");
  const auto committed_retirement_restart =
      hm::configurator_internal::recover_stale_archive_work_files(committed_retirement_dir / "configured.mkv");
  ok &= expect(
      !committed_retirement_first.ok() && committed_retirement_authenticated && committed_retirement_restart.ok() &&
          committed_retirement_restart->empty() && !fs::exists(committed_retirement_target) &&
          !fs::exists(committed_retirement_transaction),
      "A durable commit record must finish deletion after interruption between fallback and guard retirement");

  const fs::path pending_commit_dir = root / "archive-pending-commit-publication";
  fs::create_directories(pending_commit_dir);
  const fs::path pending_commit_target = pending_commit_dir / "pending-commit.mkv";
  std::ofstream(pending_commit_target, std::ios::binary) << "trusted pending-commit video";
  struct stat pending_commit_stat{};
  const bool pending_commit_stat_ok = ::lstat(pending_commit_target.c_str(), &pending_commit_stat) == 0;
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_BEFORE_CLEANUP_COMMIT_PUBLISH", "1", TRUE);
  const absl::Status pending_commit_first = pending_commit_stat_ok
      ? hm::configurator_internal::remove_archive_entry_if_owned_for_test(
            pending_commit_target,
            static_cast<uintmax_t>(pending_commit_stat.st_dev),
            static_cast<uintmax_t>(pending_commit_stat.st_ino))
      : absl::InternalError("pending-commit fixture identity is unavailable");
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_BEFORE_CLEANUP_COMMIT_PUBLISH");
  fs::path pending_commit_transaction;
  for (const fs::path& entry : fs::directory_iterator(pending_commit_dir)) {
    if (fs::is_directory(entry) && is_cleanup_directory_name(entry.filename().string()))
      pending_commit_transaction = entry;
  }
  const bool pending_commit_unpublished = !pending_commit_transaction.empty() &&
      fs::exists(pending_commit_transaction / "owner") &&
      fs::exists(pending_commit_transaction / "committed.pending") &&
      !fs::exists(pending_commit_transaction / "committed") && fs::exists(pending_commit_transaction / "guard") &&
      fs::exists(pending_commit_transaction / "fallback") && !fs::exists(pending_commit_target);
  const auto pending_commit_restart =
      hm::configurator_internal::recover_stale_archive_work_files(pending_commit_dir / "configured.mkv");
  std::ifstream pending_commit_restored_stream(pending_commit_target, std::ios::binary);
  const std::string pending_commit_restored{
      std::istreambuf_iterator<char>(pending_commit_restored_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !pending_commit_first.ok() && pending_commit_unpublished && pending_commit_restart.ok() &&
          pending_commit_restart->empty() && pending_commit_restored == "trusted pending-commit video" &&
          !fs::exists(pending_commit_transaction),
      "An interruption before atomic commit publication must leave no visible commit and roll deletion back on restart");

  const fs::path foreign_fallback_dir = root / "archive-foreign-private-fallback";
  fs::create_directories(foreign_fallback_dir);
  const fs::path foreign_fallback_target = foreign_fallback_dir / "foreign-fallback-target.mkv";
  const fs::path foreign_fallback_transaction =
      foreign_fallback_dir / ".hstream-cleanup-v2-12345678-90ab-4cde-8fab-1234567890ab";
  const fs::path foreign_fallback_guard = foreign_fallback_transaction / "guard";
  const fs::path foreign_fallback_private = foreign_fallback_transaction / "fallback";
  const fs::path foreign_fallback_owner = foreign_fallback_transaction / "owner";
  fs::create_directories(foreign_fallback_transaction);
  std::ofstream(foreign_fallback_guard, std::ios::binary) << "trusted private cleanup guard";
  std::ofstream(foreign_fallback_private, std::ios::binary) << "foreign private cleanup fallback";
  const std::string foreign_fallback_target_name = foreign_fallback_target.filename().string();
  gchar* foreign_fallback_encoded_target = g_base64_encode(
      reinterpret_cast<const guchar*>(foreign_fallback_target_name.data()), foreign_fallback_target_name.size());
  std::ofstream(foreign_fallback_owner, std::ios::binary) << "hstream-cleanup-v2\n" << foreign_fallback_encoded_target;
  g_free(foreign_fallback_encoded_target);
  const auto foreign_fallback_recovery =
      hm::configurator_internal::recover_stale_archive_work_files(foreign_fallback_dir / "configured.mkv");
  std::ifstream foreign_fallback_guard_stream(foreign_fallback_guard, std::ios::binary);
  const std::string foreign_fallback_guard_content{
      std::istreambuf_iterator<char>(foreign_fallback_guard_stream), std::istreambuf_iterator<char>()};
  std::ifstream foreign_fallback_private_stream(foreign_fallback_private, std::ios::binary);
  const std::string foreign_fallback_private_content{
      std::istreambuf_iterator<char>(foreign_fallback_private_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !foreign_fallback_recovery.ok() && !fs::exists(foreign_fallback_target) && fs::exists(foreign_fallback_owner) &&
          foreign_fallback_guard_content == "trusted private cleanup guard" &&
          foreign_fallback_private_content == "foreign private cleanup fallback",
      "An uncommitted foreign private fallback must never authorize deletion of the trusted guard");

  const fs::path failed_private_unlink_dir = root / "archive-failed-private-unlink";
  fs::create_directories(failed_private_unlink_dir);
  const fs::path failed_private_unlink_target = failed_private_unlink_dir / "failed-private-unlink.mkv";
  std::ofstream(failed_private_unlink_target, std::ios::binary) << "trusted failed-private-unlink video";
  struct stat failed_private_unlink_stat{};
  const bool failed_private_unlink_stat_ok =
      ::lstat(failed_private_unlink_target.c_str(), &failed_private_unlink_stat) == 0;
  g_setenv(
      "HSTREAM_CONFIGURATOR_TEST_ARCHIVE_PRIVATE_ENTRY_UNLINK_FAILURE", failed_private_unlink_target.c_str(), TRUE);
  const absl::Status failed_private_unlink = failed_private_unlink_stat_ok
      ? hm::configurator_internal::remove_archive_entry_if_owned_for_test(
            failed_private_unlink_target,
            static_cast<uintmax_t>(failed_private_unlink_stat.st_dev),
            static_cast<uintmax_t>(failed_private_unlink_stat.st_ino))
      : absl::InternalError("failed-private-unlink fixture identity is unavailable");
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_ARCHIVE_PRIVATE_ENTRY_UNLINK_FAILURE");
  fs::path failed_private_unlink_transaction;
  for (const fs::path& entry : fs::directory_iterator(failed_private_unlink_dir)) {
    if (fs::is_directory(entry) && is_cleanup_directory_name(entry.filename().string()))
      failed_private_unlink_transaction = entry;
  }
  const bool failed_private_unlink_authenticated = !failed_private_unlink_transaction.empty() &&
      fs::exists(failed_private_unlink_transaction / "owner") &&
      fs::exists(failed_private_unlink_transaction / "entry") &&
      fs::exists(failed_private_unlink_transaction / "guard");
  const auto failed_private_unlink_restart =
      hm::configurator_internal::recover_stale_archive_work_files(failed_private_unlink_dir / "configured.mkv");
  std::ifstream failed_private_unlink_restored_stream(failed_private_unlink_target, std::ios::binary);
  const std::string failed_private_unlink_restored{
      std::istreambuf_iterator<char>(failed_private_unlink_restored_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !failed_private_unlink.ok() && failed_private_unlink_authenticated && failed_private_unlink_restart.ok() &&
          failed_private_unlink_restart->empty() &&
          failed_private_unlink_restored == "trusted failed-private-unlink video" &&
          !fs::exists(failed_private_unlink_transaction),
      "A failed private unlink must retain authenticated transaction ownership until restart rollback succeeds");

  const fs::path concurrent_cleanup_dir = root / "archive-concurrent-cleanup";
  fs::create_directories(concurrent_cleanup_dir);
  const fs::path concurrent_cleanup_target = concurrent_cleanup_dir / "concurrent-cleanup.mkv";
  std::ofstream(concurrent_cleanup_target, std::ios::binary) << "trusted concurrent-cleanup video";
  struct stat concurrent_cleanup_stat{};
  const bool concurrent_cleanup_stat_ok = ::lstat(concurrent_cleanup_target.c_str(), &concurrent_cleanup_stat) == 0;
  std::atomic<bool> concurrent_cleanup_start{false};
  absl::Status concurrent_cleanup_first = absl::UnknownError("first concurrent remover did not run");
  absl::Status concurrent_cleanup_second = absl::UnknownError("second concurrent remover did not run");
  g_setenv("HSTREAM_CONFIGURATOR_TEST_DELAY_BEFORE_CLEANUP_SERIALIZATION", concurrent_cleanup_target.c_str(), TRUE);
  const auto concurrent_cleanup_remove = [&](absl::Status* result) {
    while (!concurrent_cleanup_start.load(std::memory_order_acquire))
      std::this_thread::yield();
    *result = hm::configurator_internal::remove_archive_entry_if_owned_for_test(
        concurrent_cleanup_target,
        static_cast<uintmax_t>(concurrent_cleanup_stat.st_dev),
        static_cast<uintmax_t>(concurrent_cleanup_stat.st_ino));
  };
  std::thread concurrent_cleanup_thread_one(concurrent_cleanup_remove, &concurrent_cleanup_first);
  std::thread concurrent_cleanup_thread_two(concurrent_cleanup_remove, &concurrent_cleanup_second);
  concurrent_cleanup_start.store(true, std::memory_order_release);
  concurrent_cleanup_thread_one.join();
  concurrent_cleanup_thread_two.join();
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_DELAY_BEFORE_CLEANUP_SERIALIZATION");
  bool concurrent_cleanup_artifacts_remain = false;
  for (const fs::path& entry : fs::directory_iterator(concurrent_cleanup_dir)) {
    const std::string name = entry.filename().string();
    concurrent_cleanup_artifacts_remain |=
        is_cleanup_directory_name(name) || absl::EndsWith(name, ".hstream-cleanup-pin");
  }
  ok &= expect(
      concurrent_cleanup_stat_ok && concurrent_cleanup_first.ok() && concurrent_cleanup_second.ok() &&
          !fs::exists(concurrent_cleanup_target) && !concurrent_cleanup_artifacts_remain,
      "Concurrent removers must serialize before sharing or retiring a deterministic cleanup fallback");

  const fs::path interrupted_concurrent_dir = root / "archive-interrupted-concurrent-cleanup";
  fs::create_directories(interrupted_concurrent_dir);
  const fs::path interrupted_concurrent_target = interrupted_concurrent_dir / "interrupted-concurrent-cleanup.mkv";
  std::ofstream(interrupted_concurrent_target, std::ios::binary) << "trusted interrupted concurrent-cleanup video";
  struct stat interrupted_concurrent_stat{};
  const bool interrupted_concurrent_stat_ok =
      ::lstat(interrupted_concurrent_target.c_str(), &interrupted_concurrent_stat) == 0;
  std::atomic<bool> interrupted_concurrent_start{false};
  absl::Status interrupted_concurrent_first = absl::OkStatus();
  absl::Status interrupted_concurrent_second = absl::OkStatus();
  g_setenv("HSTREAM_CONFIGURATOR_TEST_DELAY_BEFORE_CLEANUP_SERIALIZATION", interrupted_concurrent_target.c_str(), TRUE);
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE", interrupted_concurrent_target.c_str(), TRUE);
  const auto interrupted_concurrent_remove = [&](absl::Status* result) {
    while (!interrupted_concurrent_start.load(std::memory_order_acquire))
      std::this_thread::yield();
    *result = hm::configurator_internal::remove_archive_entry_if_owned_for_test(
        interrupted_concurrent_target,
        static_cast<uintmax_t>(interrupted_concurrent_stat.st_dev),
        static_cast<uintmax_t>(interrupted_concurrent_stat.st_ino));
  };
  std::thread interrupted_concurrent_thread_one(interrupted_concurrent_remove, &interrupted_concurrent_first);
  std::thread interrupted_concurrent_thread_two(interrupted_concurrent_remove, &interrupted_concurrent_second);
  interrupted_concurrent_start.store(true, std::memory_order_release);
  interrupted_concurrent_thread_one.join();
  interrupted_concurrent_thread_two.join();
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_DELAY_BEFORE_CLEANUP_SERIALIZATION");
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE");
  fs::path interrupted_concurrent_transaction;
  for (const fs::path& entry : fs::directory_iterator(interrupted_concurrent_dir)) {
    if (fs::is_directory(entry) && is_cleanup_directory_name(entry.filename().string()))
      interrupted_concurrent_transaction = entry;
  }
  const auto interrupted_concurrent_restart =
      hm::configurator_internal::recover_stale_archive_work_files(interrupted_concurrent_dir / "configured.mkv");
  std::ifstream interrupted_concurrent_restored_stream(interrupted_concurrent_target, std::ios::binary);
  const std::string interrupted_concurrent_restored{
      std::istreambuf_iterator<char>(interrupted_concurrent_restored_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      interrupted_concurrent_stat_ok && !interrupted_concurrent_first.ok() && !interrupted_concurrent_second.ok() &&
          !interrupted_concurrent_transaction.empty() && interrupted_concurrent_restart.ok() &&
          interrupted_concurrent_restart->empty() &&
          interrupted_concurrent_restored == "trusted interrupted concurrent-cleanup video" &&
          !fs::exists(interrupted_concurrent_transaction),
      "A second remover must not report success while an interrupted concurrent transaction can restore the target");

  const fs::path log_quarantine_dir = root / "archive-log-quarantine-interruption";
  fs::create_directories(log_quarantine_dir);
  const fs::path log_quarantine_configured = log_quarantine_dir / "log-quarantine.mkv";
  const fs::path log_quarantine_source = log_quarantine_dir / "log-quarantine.hstream-run-99999999-dead.mkv";
  const fs::path log_quarantine_source_log = log_quarantine_source.string() + ".log";
  const fs::path log_quarantine_recovery = log_quarantine_dir / "log-quarantine-finalization-failed-1.mkv";
  std::ofstream(log_quarantine_source, std::ios::binary) << "trusted log-quarantine video";
  std::ofstream(log_quarantine_source_log, std::ios::binary) << "trusted log-quarantine log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE", log_quarantine_source_log.c_str(), TRUE);
  const auto log_quarantine_first =
      hm::configurator_internal::recover_stale_archive_work_files(log_quarantine_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE");
  const auto log_quarantine_restart =
      hm::configurator_internal::recover_stale_archive_work_files(log_quarantine_configured);
  std::ifstream log_quarantine_recovery_stream(log_quarantine_recovery, std::ios::binary);
  const std::string log_quarantine_recovery_content{
      std::istreambuf_iterator<char>(log_quarantine_recovery_stream), std::istreambuf_iterator<char>()};
  std::ifstream log_quarantine_recovery_log_stream(log_quarantine_recovery.string() + ".log", std::ios::binary);
  const std::string log_quarantine_recovery_log_content{
      std::istreambuf_iterator<char>(log_quarantine_recovery_log_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !log_quarantine_first.ok() && log_quarantine_restart.ok() && log_quarantine_restart->size() == 1 &&
          log_quarantine_recovery_content == "trusted log-quarantine video" &&
          log_quarantine_recovery_log_content == "trusted log-quarantine log",
      "Restart after log-sidecar quarantine must preserve authoritative video/log guards and finish recovery");

  const fs::path reconciliation_race_dir = root / "archive-cleanup-reconciliation-race";
  fs::create_directories(reconciliation_race_dir);
  const fs::path reconciliation_race_configured = reconciliation_race_dir / "reconcile-race.mkv";
  const fs::path reconciliation_race_source = reconciliation_race_dir / "reconcile-race.hstream-run-99999999-dead.mkv";
  std::ofstream(reconciliation_race_source, std::ios::binary) << "trusted reconciliation-race video";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE", "1", TRUE);
  const auto reconciliation_race_first =
      hm::configurator_internal::recover_stale_archive_work_files(reconciliation_race_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE");
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLIC_DURING_CLEANUP_RECONCILIATION", "1", TRUE);
  const auto reconciliation_race_restart =
      hm::configurator_internal::recover_stale_archive_work_files(reconciliation_race_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLIC_DURING_CLEANUP_RECONCILIATION");
  bool reconciliation_race_rescued = false;
  bool reconciliation_race_foreign_retained = false;
  bool reconciliation_race_private_links_retired = false;
  fs::path reconciliation_race_foreign_path;
  for (const fs::path& entry : fs::directory_iterator(reconciliation_race_dir)) {
    if (fs::is_directory(entry) && is_cleanup_directory_name(entry.filename().string())) {
      reconciliation_race_private_links_retired = fs::exists(entry / "owner") && !fs::exists(entry / "entry") &&
          !fs::exists(entry / "guard") && !fs::exists(entry / "fallback");
      continue;
    }
    if (!fs::is_regular_file(entry))
      continue;
    std::ifstream entry_stream(entry, std::ios::binary);
    const std::string content{std::istreambuf_iterator<char>(entry_stream), std::istreambuf_iterator<char>()};
    reconciliation_race_rescued |= entry.filename().string().find(".hstream-reconcile-") != std::string::npos &&
        content == "trusted reconciliation-race video";
    if (content == "foreign public cleanup identity") {
      reconciliation_race_foreign_retained = true;
      reconciliation_race_foreign_path = entry;
    }
  }
  ok &= expect(
      !reconciliation_race_first.ok() && !reconciliation_race_restart.ok() && reconciliation_race_rescued &&
          reconciliation_race_foreign_retained && reconciliation_race_private_links_retired,
      "Cleanup reconciliation must retain a dedicated trusted guard through private-link retirement if the public path is replaced");
  const bool reconciliation_race_foreign_removed =
      !reconciliation_race_foreign_path.empty() && fs::remove(reconciliation_race_foreign_path);
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_QUARANTINE", "1", TRUE);
  const auto reconciliation_guard_retirement_interrupted =
      hm::configurator_internal::recover_stale_archive_work_files(reconciliation_race_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_QUARANTINE");
  bool reconciliation_guard_nested_transaction = false;
  bool reconciliation_outer_owner_only = false;
  bool reconciliation_guard_public_fallback = false;
  for (const fs::path& entry : fs::directory_iterator(reconciliation_race_dir)) {
    const std::string name = entry.filename().string();
    if (fs::is_directory(entry) && is_cleanup_directory_name(name)) {
      if (fs::exists(entry / "owner") && !fs::exists(entry / "entry") && !fs::exists(entry / "guard") &&
          !fs::exists(entry / "fallback")) {
        reconciliation_outer_owner_only = true;
      } else {
        reconciliation_guard_nested_transaction = true;
      }
    }
    reconciliation_guard_public_fallback |= fs::is_regular_file(entry) && name.find(".hstream-reconcile-") == 0 &&
        absl::EndsWith(name, ".hstream-cleanup-pin");
  }
  const auto reconciliation_race_resumed =
      hm::configurator_internal::recover_stale_archive_work_files(reconciliation_race_configured);
  bool reconciliation_race_artifacts_remain = false;
  for (const fs::path& entry : fs::directory_iterator(reconciliation_race_dir)) {
    const std::string name = entry.filename().string();
    reconciliation_race_artifacts_remain |=
        is_cleanup_directory_name(name) || name.find(".hstream-reconcile-") != std::string::npos;
  }
  std::ifstream reconciliation_race_recovery_stream(
      reconciliation_race_dir / "reconcile-race-finalization-failed-1.mkv", std::ios::binary);
  const std::string reconciliation_race_recovery_content{
      std::istreambuf_iterator<char>(reconciliation_race_recovery_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      reconciliation_race_foreign_removed && !reconciliation_guard_retirement_interrupted.ok() &&
          reconciliation_guard_nested_transaction && reconciliation_outer_owner_only &&
          !reconciliation_guard_public_fallback && reconciliation_race_resumed.ok() &&
          reconciliation_race_resumed->size() == 1 &&
          reconciliation_race_recovery_content == "trusted reconciliation-race video" &&
          !reconciliation_race_artifacts_remain,
      "Stable cleanup passes must resolve nested guard retirement before retiring its owner-only transaction");

  const fs::path deep_cleanup_chain_dir = root / "archive-deep-cleanup-chain";
  fs::create_directories(deep_cleanup_chain_dir);
  const std::array<std::string, 6> deep_cleanup_ids = {
      "00000000-0000-4000-8000-000000000010",
      "00000000-0000-4000-8000-000000000020",
      "00000000-0000-4000-8000-000000000030",
      "00000000-0000-4000-8000-000000000040",
      "00000000-0000-4000-8000-000000000050",
      "00000000-0000-4000-8000-000000000060",
  };
  bool deep_cleanup_chain_setup = true;
  for (size_t index = 0; index < deep_cleanup_ids.size(); ++index) {
    const fs::path transaction = deep_cleanup_chain_dir / (".hstream-cleanup-v2-" + deep_cleanup_ids[index]);
    fs::create_directories(transaction);
    const std::string target_name = index == 0
        ? "deep-cleanup-root.mkv"
        : ".hstream-reconcile-" + deep_cleanup_ids[index - 1] + "-target-ffffffff-ffff-4fff-8fff-ffffffffffff";
    gchar* encoded_target =
        g_base64_encode(reinterpret_cast<const guchar*>(target_name.data()), static_cast<gsize>(target_name.size()));
    std::ofstream owner_stream(transaction / "owner", std::ios::binary);
    owner_stream << "hstream-cleanup-v2\n" << encoded_target;
    owner_stream.close();
    deep_cleanup_chain_setup &= owner_stream.good();
    g_free(encoded_target);
  }
  const auto deep_cleanup_chain_recovery =
      hm::configurator_internal::recover_stale_archive_work_files(deep_cleanup_chain_dir / "configured.mkv");
  const bool deep_cleanup_chain_retired =
      std::none_of(fs::directory_iterator(deep_cleanup_chain_dir), fs::directory_iterator(), [&](const auto& entry) {
        return is_cleanup_directory_name(entry.path().filename().string());
      });
  ok &= expect(
      deep_cleanup_chain_setup && deep_cleanup_chain_recovery.ok() && deep_cleanup_chain_recovery->empty() &&
          deep_cleanup_chain_retired,
      "Cleanup reconciliation must reach a fixed point beyond the former five-pass dependency limit");

  const fs::path blocked_cleanup_chain_dir = root / "archive-blocked-cleanup-chain";
  const std::string blocked_outer_id = "00000000-0000-4000-8000-000000000070";
  const std::string blocked_nested_id = "00000000-0000-4000-8000-000000000080";
  const fs::path blocked_outer = blocked_cleanup_chain_dir / (".hstream-cleanup-v2-" + blocked_outer_id);
  const fs::path blocked_nested = blocked_cleanup_chain_dir / (".hstream-cleanup-v2-" + blocked_nested_id);
  fs::create_directories(blocked_outer);
  fs::create_directories(blocked_nested);
  const std::string blocked_nested_target =
      ".hstream-reconcile-" + blocked_outer_id + "-target-ffffffff-ffff-4fff-8fff-ffffffffffff";
  gchar* blocked_outer_target = g_base64_encode(
      reinterpret_cast<const guchar*>("blocked-cleanup-root.mkv"), std::strlen("blocked-cleanup-root.mkv"));
  gchar* blocked_nested_target_encoded = g_base64_encode(
      reinterpret_cast<const guchar*>(blocked_nested_target.data()), static_cast<gsize>(blocked_nested_target.size()));
  std::ofstream(blocked_outer / "owner", std::ios::binary) << "hstream-cleanup-v2\n" << blocked_outer_target;
  std::ofstream(blocked_nested / "owner", std::ios::binary) << "hstream-cleanup-v2\n" << blocked_nested_target_encoded;
  g_free(blocked_outer_target);
  g_free(blocked_nested_target_encoded);
  const int blocked_nested_fd = ::open(blocked_nested.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  const bool blocked_cleanup_chain_locked =
      blocked_nested_fd >= 0 && ::flock(blocked_nested_fd, LOCK_EX | LOCK_NB) == 0;
  const auto blocked_cleanup_chain_recovery =
      hm::configurator_internal::recover_stale_archive_work_files(blocked_cleanup_chain_dir / "configured.mkv");
  const bool blocked_cleanup_chain_retained = fs::exists(blocked_outer) && fs::exists(blocked_nested);
  if (blocked_nested_fd >= 0)
    ::close(blocked_nested_fd);
  const auto blocked_cleanup_chain_resumed =
      hm::configurator_internal::recover_stale_archive_work_files(blocked_cleanup_chain_dir / "configured.mkv");
  ok &= expect(
      blocked_cleanup_chain_locked && !blocked_cleanup_chain_recovery.ok() && blocked_cleanup_chain_retained &&
          blocked_cleanup_chain_resumed.ok() && blocked_cleanup_chain_resumed->empty() && !fs::exists(blocked_outer) &&
          !fs::exists(blocked_nested),
      "Cleanup reconciliation must fail closed at a blocked fixed point and resume after the blocker releases");

  const fs::path fallback_restore_race_dir = root / "archive-cleanup-fallback-restore-race";
  fs::create_directories(fallback_restore_race_dir);
  const fs::path fallback_restore_race_configured = fallback_restore_race_dir / "restore-race.mkv";
  const fs::path fallback_restore_race_source =
      fallback_restore_race_dir / "restore-race.hstream-run-99999999-dead.mkv";
  const fs::path fallback_restore_race_public = fallback_restore_race_source.string() + ".hstream-cleanup-pin";
  std::ofstream(fallback_restore_race_public, std::ios::binary) << "trusted cleanup fallback restore inode";
  const auto fallback_restore_race =
      hm::configurator_internal::recover_stale_archive_work_files(fallback_restore_race_configured);
  std::ifstream fallback_restore_race_public_stream(fallback_restore_race_public, std::ios::binary);
  const std::string fallback_restore_race_public_content{
      std::istreambuf_iterator<char>(fallback_restore_race_public_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      fallback_restore_race.ok() && fallback_restore_race->empty() && !fs::exists(fallback_restore_race_source) &&
          fallback_restore_race_public_content == "trusted cleanup fallback restore inode",
      "Recovery must not claim a cleanup-suffix lookalike without an authenticated cleanup owner record");

  const fs::path source_link_race_dir = root / "archive-source-link-race";
  fs::create_directories(source_link_race_dir);
  const fs::path source_link_race_source = source_link_race_dir / "source-link-race.mkv";
  const fs::path source_link_race_recovery = source_link_race_dir / "source-link-race-finalization-failed-1.mkv";
  std::ofstream(source_link_race_source, std::ios::binary) << "trusted source pinned before recovery link";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_SOURCE_BEFORE_LINK", "1", TRUE);
  const auto source_link_race = hm::configurator_internal::preserve_existing_archive_work_file(source_link_race_source);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_SOURCE_BEFORE_LINK");
  std::ifstream source_link_race_source_stream(source_link_race_source, std::ios::binary);
  const std::string source_link_race_source_content{
      std::istreambuf_iterator<char>(source_link_race_source_stream), std::istreambuf_iterator<char>()};
  std::ifstream source_link_race_recovery_stream(source_link_race_recovery, std::ios::binary);
  const std::string source_link_race_recovery_content{
      std::istreambuf_iterator<char>(source_link_race_recovery_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !source_link_race.ok() && source_link_race_source_content == "injected foreign archive source before link" &&
          source_link_race_recovery_content == "trusted source pinned before recovery link" &&
          fs::equivalent(source_link_race_recovery, source_link_race_recovery.string() + ".log") &&
          fs::equivalent(source_link_race_recovery, source_link_race_recovery.string() + ".hstream-pin") &&
          fs::equivalent(source_link_race_recovery, source_link_race_source.string() + ".hstream-pin"),
      "Recovery publication must retain the pinned inode, no-log marker and restart guards while leaving a "
      "replacement source pathname untouched");

  const auto interrupted_after_source_cleanup_is_reconciled =
      [&](const std::string& name, bool has_log, bool remove_visible_video) {
        const fs::path interrupted_dir = root / ("archive-post-source-cleanup-" + name);
        fs::create_directories(interrupted_dir);
        const fs::path configured = interrupted_dir / (name + ".mkv");
        const fs::path source = interrupted_dir / (name + ".hstream-run-99999999-dead.mkv");
        const fs::path source_log = source.string() + ".log";
        const fs::path recovery = interrupted_dir / (name + "-finalization-failed-1.mkv");
        const fs::path recovery_log = recovery.string() + ".log";
        std::ofstream(source, std::ios::binary) << name << " trusted video";
        if (has_log)
          std::ofstream(source_log, std::ios::binary) << name << " trusted log";
        g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP", "1", TRUE);
        const auto interrupted = hm::configurator_internal::recover_stale_archive_work_files(configured);
        g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP");
        if (remove_visible_video)
          fs::remove(recovery);
        const auto resumed = hm::configurator_internal::recover_stale_archive_work_files(configured);
        const fs::path expected_recovery =
            remove_visible_video && !has_log ? interrupted_dir / (name + "-finalization-failed-2.mkv") : recovery;
        const fs::path expected_recovery_log = expected_recovery.string() + ".log";
        std::ifstream recovery_log_stream(expected_recovery_log, std::ios::binary);
        const std::string recovery_log_content{
            std::istreambuf_iterator<char>(recovery_log_stream), std::istreambuf_iterator<char>()};
        const bool result = !interrupted.ok() && resumed.ok() && resumed->size() == 1 &&
            resumed->front() == expected_recovery && fs::is_regular_file(expected_recovery) && !fs::exists(source) &&
            !fs::exists(source_log) &&
            (has_log ? recovery_log_content == name + " trusted log"
                     : !fs::exists(expected_recovery_log) && (!remove_visible_video || !fs::exists(recovery_log)));
        if (!result) {
          std::cerr << "source-cleanup reconciliation " << name << " interrupted=" << interrupted.status()
                    << " resumed=" << resumed.status() << " size=" << (resumed.ok() ? resumed->size() : 0)
                    << " expected=" << expected_recovery << " log=" << recovery_log_content << '\n';
        }
        return result;
      };
  ok &= expect(
      interrupted_after_source_cleanup_is_reconciled("with-log", true, false) &&
          interrupted_after_source_cleanup_is_reconciled("without-log", false, false) &&
          interrupted_after_source_cleanup_is_reconciled("guard-only-with-log", true, true) &&
          interrupted_after_source_cleanup_is_reconciled("guard-only-without-log", false, true),
      "Restart recovery must finish source-cleanup interruptions, including when only recovery guards remain");

  const fs::path replaced_recovery_guard_dir = root / "archive-replaced-recovery-video-guard";
  fs::create_directories(replaced_recovery_guard_dir);
  const fs::path replaced_recovery_guard_configured = replaced_recovery_guard_dir / "replaced-guard.mkv";
  const fs::path replaced_recovery_guard_source =
      replaced_recovery_guard_dir / "replaced-guard.hstream-run-99999999-dead.mkv";
  const fs::path replaced_recovery_guard_source_log = replaced_recovery_guard_source.string() + ".log";
  const fs::path replaced_recovery_guard_recovery =
      replaced_recovery_guard_dir / "replaced-guard-finalization-failed-1.mkv";
  const fs::path replaced_recovery_guard_recovery_log = replaced_recovery_guard_recovery.string() + ".log";
  const fs::path replaced_recovery_guard_path = replaced_recovery_guard_recovery.string() + ".hstream-pin";
  std::ofstream(replaced_recovery_guard_source, std::ios::binary) << "trusted replaced-guard video";
  std::ofstream(replaced_recovery_guard_source_log, std::ios::binary) << "trusted replaced-guard log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP", "1", TRUE);
  const auto replaced_recovery_guard_interrupted =
      hm::configurator_internal::recover_stale_archive_work_files(replaced_recovery_guard_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP");
  fs::remove(replaced_recovery_guard_path);
  std::ofstream(replaced_recovery_guard_path, std::ios::binary) << "foreign replaced recovery video guard";
  const auto replaced_recovery_guard_restart =
      hm::configurator_internal::recover_stale_archive_work_files(replaced_recovery_guard_configured);
  std::ifstream replaced_recovery_guard_video_stream(replaced_recovery_guard_recovery, std::ios::binary);
  const std::string replaced_recovery_guard_video{
      std::istreambuf_iterator<char>(replaced_recovery_guard_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream replaced_recovery_guard_log_stream(replaced_recovery_guard_recovery_log, std::ios::binary);
  const std::string replaced_recovery_guard_log{
      std::istreambuf_iterator<char>(replaced_recovery_guard_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream replaced_recovery_guard_foreign_stream(replaced_recovery_guard_path, std::ios::binary);
  const std::string replaced_recovery_guard_foreign{
      std::istreambuf_iterator<char>(replaced_recovery_guard_foreign_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !replaced_recovery_guard_interrupted.ok() && !replaced_recovery_guard_restart.ok() &&
          replaced_recovery_guard_video == "trusted replaced-guard video" &&
          replaced_recovery_guard_log == "trusted replaced-guard log" &&
          replaced_recovery_guard_foreign == "foreign replaced recovery video guard" &&
          fs::exists(replaced_recovery_guard_source.string() + ".hstream-pin") &&
          fs::exists(replaced_recovery_guard_source_log.string() + ".hstream-pin") &&
          !fs::exists(replaced_recovery_guard_dir / "replaced-guard-finalization-failed-2.mkv"),
      "Restart must reject a replaced recovery video guard instead of pairing it with the trusted source log");

  const fs::path replaced_recovery_log_guard_dir = root / "archive-replaced-recovery-log-guard";
  fs::create_directories(replaced_recovery_log_guard_dir);
  const fs::path replaced_recovery_log_guard_configured = replaced_recovery_log_guard_dir / "replaced-log-guard.mkv";
  const fs::path replaced_recovery_log_guard_source =
      replaced_recovery_log_guard_dir / "replaced-log-guard.hstream-run-99999999-dead.mkv";
  const fs::path replaced_recovery_log_guard_source_log = replaced_recovery_log_guard_source.string() + ".log";
  const fs::path replaced_recovery_log_guard_recovery =
      replaced_recovery_log_guard_dir / "replaced-log-guard-finalization-failed-1.mkv";
  const fs::path replaced_recovery_log_guard_recovery_log = replaced_recovery_log_guard_recovery.string() + ".log";
  const fs::path replaced_recovery_log_guard_path = replaced_recovery_log_guard_recovery_log.string() + ".hstream-pin";
  std::ofstream(replaced_recovery_log_guard_source, std::ios::binary) << "trusted replaced-log-guard video";
  std::ofstream(replaced_recovery_log_guard_source_log, std::ios::binary) << "trusted replaced-log-guard log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP", "1", TRUE);
  const auto replaced_recovery_log_guard_interrupted =
      hm::configurator_internal::recover_stale_archive_work_files(replaced_recovery_log_guard_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP");
  fs::remove(replaced_recovery_log_guard_path);
  std::ofstream(replaced_recovery_log_guard_path, std::ios::binary) << "foreign replaced recovery log guard";
  const auto replaced_recovery_log_guard_restart =
      hm::configurator_internal::recover_stale_archive_work_files(replaced_recovery_log_guard_configured);
  std::ifstream replaced_recovery_log_guard_video_stream(replaced_recovery_log_guard_recovery, std::ios::binary);
  const std::string replaced_recovery_log_guard_video{
      std::istreambuf_iterator<char>(replaced_recovery_log_guard_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream replaced_recovery_log_guard_log_stream(replaced_recovery_log_guard_recovery_log, std::ios::binary);
  const std::string replaced_recovery_log_guard_log{
      std::istreambuf_iterator<char>(replaced_recovery_log_guard_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream replaced_recovery_log_guard_foreign_stream(replaced_recovery_log_guard_path, std::ios::binary);
  const std::string replaced_recovery_log_guard_foreign{
      std::istreambuf_iterator<char>(replaced_recovery_log_guard_foreign_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !replaced_recovery_log_guard_interrupted.ok() && !replaced_recovery_log_guard_restart.ok() &&
          replaced_recovery_log_guard_video == "trusted replaced-log-guard video" &&
          replaced_recovery_log_guard_log == "trusted replaced-log-guard log" &&
          replaced_recovery_log_guard_foreign == "foreign replaced recovery log guard" &&
          fs::exists(replaced_recovery_log_guard_source.string() + ".hstream-pin") &&
          fs::exists(replaced_recovery_log_guard_source_log.string() + ".hstream-pin") &&
          !fs::exists(replaced_recovery_log_guard_dir / "replaced-log-guard-finalization-failed-2.mkv"),
      "Restart must reject a replaced recovery log guard instead of pairing it with the trusted source video");

  const fs::path ui_guard_boundary_dir = root / "archive-ui-guard-retirement-boundary";
  fs::create_directories(ui_guard_boundary_dir);
  const fs::path ui_guard_boundary_configured = ui_guard_boundary_dir / "ui-boundary.mkv";
  const fs::path ui_guard_boundary_source = ui_guard_boundary_dir / "ui-boundary.hstream-run-99999999-dead.mkv";
  const fs::path ui_guard_boundary_source_log = ui_guard_boundary_source.string() + ".log";
  const fs::path ui_guard_boundary_recovery = ui_guard_boundary_dir / "ui-boundary-finalization-failed-1.mkv";
  const fs::path ui_guard_boundary_recovery_log = ui_guard_boundary_recovery.string() + ".log";
  const fs::path ui_guard_boundary_video_backing = ui_guard_boundary_dir / "ui-boundary-video-backing";
  const fs::path ui_guard_boundary_log_backing = ui_guard_boundary_dir / "ui-boundary-log-backing";
  std::ofstream(ui_guard_boundary_video_backing, std::ios::binary) << "trusted UI-boundary video";
  std::ofstream(ui_guard_boundary_log_backing, std::ios::binary) << "trusted UI-boundary log";
  fs::create_hard_link(ui_guard_boundary_video_backing, ui_guard_boundary_recovery);
  fs::create_hard_link(ui_guard_boundary_log_backing, ui_guard_boundary_recovery_log);
  fs::create_hard_link(ui_guard_boundary_video_backing, ui_guard_boundary_recovery.string() + ".hstream-pin");
  fs::create_hard_link(ui_guard_boundary_log_backing, ui_guard_boundary_recovery_log.string() + ".hstream-pin");
  fs::create_hard_link(ui_guard_boundary_log_backing, ui_guard_boundary_source_log.string() + ".hstream-pin");
  const auto ui_guard_boundary_restart =
      hm::configurator_internal::recover_stale_archive_work_files(ui_guard_boundary_configured);
  ok &= expect(
      ui_guard_boundary_restart.ok() && ui_guard_boundary_restart->size() == 1 &&
          ui_guard_boundary_restart->front() == ui_guard_boundary_recovery &&
          !fs::exists(ui_guard_boundary_source.string() + ".hstream-pin") &&
          !fs::exists(ui_guard_boundary_source_log.string() + ".hstream-pin") &&
          !fs::exists(ui_guard_boundary_recovery.string() + ".hstream-pin") &&
          !fs::exists(ui_guard_boundary_recovery_log.string() + ".hstream-pin"),
      "Restart must finish the UI boundary after its source video guard retires before its source log guard");

  const auto late_interrupted_recovery_is_reconciled =
      [&](const std::string& name, bool has_log, const char* interruption_env, bool expect_reported = true) {
        const fs::path interrupted_dir = root / ("archive-late-interruption-" + name);
        fs::create_directories(interrupted_dir);
        const fs::path configured = interrupted_dir / (name + ".mkv");
        const fs::path source = interrupted_dir / (name + ".hstream-run-99999999-dead.mkv");
        const fs::path source_log = source.string() + ".log";
        const fs::path recovery = interrupted_dir / (name + "-finalization-failed-1.mkv");
        const fs::path recovery_log = recovery.string() + ".log";
        std::ofstream(source, std::ios::binary) << name << " late video";
        if (has_log)
          std::ofstream(source_log, std::ios::binary) << name << " late log";
        g_setenv(interruption_env, "1", TRUE);
        const auto interrupted = hm::configurator_internal::recover_stale_archive_work_files(configured);
        g_unsetenv(interruption_env);
        if (!expect_reported) {
          fs::remove(recovery);
          std::ofstream(recovery, std::ios::binary) << name << " foreign video after commit point";
        }
        const auto resumed = hm::configurator_internal::recover_stale_archive_work_files(configured);
        std::ifstream recovery_video_stream(recovery, std::ios::binary);
        const std::string recovery_video{
            std::istreambuf_iterator<char>(recovery_video_stream), std::istreambuf_iterator<char>()};
        std::ifstream recovery_log_stream(recovery_log, std::ios::binary);
        const std::string recovery_log_content{
            std::istreambuf_iterator<char>(recovery_log_stream), std::istreambuf_iterator<char>()};
        return !interrupted.ok() && resumed.ok() &&
            (expect_reported ? resumed->size() == 1 && resumed->front() == recovery : resumed->empty()) &&
            recovery_video == name + (expect_reported ? " late video" : " foreign video after commit point") &&
            !fs::exists(source) && !fs::exists(source_log) && !fs::exists(recovery.string() + ".hstream-pin") &&
            !fs::exists(recovery_log.string() + ".hstream-pin") &&
            (has_log ? recovery_log_content == name + " late log" : !fs::exists(recovery_log));
      };
  ok &= expect(
      late_interrupted_recovery_is_reconciled(
          "after-log-cleanup", true, "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_LOG_CLEANUP") &&
          late_interrupted_recovery_is_reconciled(
              "after-marker-cleanup", false, "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_LOG_CLEANUP") &&
          late_interrupted_recovery_is_reconciled(
              "during-guard-retirement",
              true,
              "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_DURING_ARCHIVE_GUARD_RETIREMENT",
              false) &&
          late_interrupted_recovery_is_reconciled(
              "between-guard-pairs",
              true,
              "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_RECOVERY_GUARD_RETIREMENT"),
      "Restart recovery must finish transactions interrupted after sidecar cleanup and during guard retirement");

  const fs::path between_guards_dir = root / "archive-between-guards";
  fs::create_directories(between_guards_dir);
  const fs::path between_guards_configured = between_guards_dir / "between.mkv";
  const fs::path between_guards_source = between_guards_dir / "between.hstream-run-99999999-dead.mkv";
  const fs::path between_guards_source_log = between_guards_source.string() + ".log";
  const fs::path between_guards_foreign_log = between_guards_dir / "between-finalization-failed-1.mkv.log";
  const fs::path between_guards_rescued = between_guards_dir / "between-finalization-failed-2.mkv";
  std::ofstream(between_guards_source, std::ios::binary) << "trusted between-guards video";
  std::ofstream(between_guards_source_log, std::ios::binary) << "trusted between-guards log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_LOG_BETWEEN_GUARDS", "1", TRUE);
  const auto between_guards_interrupted =
      hm::configurator_internal::recover_stale_archive_work_files(between_guards_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_LOG_BETWEEN_GUARDS");
  const auto between_guards_recovered =
      hm::configurator_internal::recover_stale_archive_work_files(between_guards_configured);
  std::ifstream between_guards_video_stream(between_guards_rescued, std::ios::binary);
  const std::string between_guards_video{
      std::istreambuf_iterator<char>(between_guards_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream between_guards_log_stream(between_guards_rescued.string() + ".log", std::ios::binary);
  const std::string between_guards_log{
      std::istreambuf_iterator<char>(between_guards_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream between_guards_foreign_log_stream(between_guards_foreign_log, std::ios::binary);
  const std::string between_guards_foreign_log_content{
      std::istreambuf_iterator<char>(between_guards_foreign_log_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !between_guards_interrupted.ok() && between_guards_recovered.ok() && between_guards_recovered->size() == 1 &&
          between_guards_recovered->front() == between_guards_rescued &&
          between_guards_video == "trusted between-guards video" &&
          between_guards_log == "trusted between-guards log" &&
          between_guards_foreign_log_content == "injected foreign archive log between guard retirements",
      "Recovery guard retirement must rescue both trusted identities if the visible log is replaced between removals");

  const fs::path source_guard_restart_dir = root / "archive-source-guard-restart";
  fs::create_directories(source_guard_restart_dir);
  const fs::path source_guard_restart_configured = source_guard_restart_dir / "source-guard.mkv";
  const fs::path source_guard_restart_source = source_guard_restart_dir / "source-guard.hstream-run-99999999-dead.mkv";
  const fs::path source_guard_restart_source_log = source_guard_restart_source.string() + ".log";
  const fs::path source_guard_restart_recovery = source_guard_restart_dir / "source-guard-finalization-failed-1.mkv";
  const fs::path source_guard_restart_foreign_log = source_guard_restart_recovery.string() + ".log";
  const fs::path source_guard_restart_rescue = source_guard_restart_dir / "source-guard-finalization-failed-2.mkv";
  std::ofstream(source_guard_restart_source, std::ios::binary) << "trusted source-guard restart video";
  std::ofstream(source_guard_restart_source_log, std::ios::binary) << "trusted source-guard restart log";
  g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_RECOVERY_GUARD_RETIREMENT", "1", TRUE);
  const auto source_guard_restart_interrupted =
      hm::configurator_internal::recover_stale_archive_work_files(source_guard_restart_configured);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_RECOVERY_GUARD_RETIREMENT");
  fs::remove(source_guard_restart_recovery);
  fs::remove(source_guard_restart_foreign_log);
  std::ofstream(source_guard_restart_foreign_log, std::ios::binary) << "foreign log after recovery guards retired";
  const auto source_guard_restart_recovered =
      hm::configurator_internal::recover_stale_archive_work_files(source_guard_restart_configured);
  std::ifstream source_guard_restart_video_stream(source_guard_restart_rescue, std::ios::binary);
  const std::string source_guard_restart_video{
      std::istreambuf_iterator<char>(source_guard_restart_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream source_guard_restart_log_stream(source_guard_restart_rescue.string() + ".log", std::ios::binary);
  const std::string source_guard_restart_log{
      std::istreambuf_iterator<char>(source_guard_restart_log_stream), std::istreambuf_iterator<char>()};
  std::ifstream source_guard_restart_foreign_stream(source_guard_restart_foreign_log, std::ios::binary);
  const std::string source_guard_restart_foreign{
      std::istreambuf_iterator<char>(source_guard_restart_foreign_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      !source_guard_restart_interrupted.ok() && source_guard_restart_recovered.ok() &&
          source_guard_restart_recovered->size() == 1 &&
          source_guard_restart_recovered->front() == source_guard_restart_rescue &&
          source_guard_restart_video == "trusted source-guard restart video" &&
          source_guard_restart_log == "trusted source-guard restart log" &&
          source_guard_restart_foreign == "foreign log after recovery guards retired",
      "Restart must restore an absent source from its guards and rescue a recovery pair whose visible names vanished");

  const fs::path missing_log_guard_dir = root / "archive-missing-recovery-log-guard";
  fs::create_directories(missing_log_guard_dir);
  const fs::path missing_log_guard_configured = missing_log_guard_dir / "missing-log-guard.mkv";
  const fs::path missing_log_guard_source = missing_log_guard_dir / "missing-log-guard.hstream-run-99999999-dead.mkv";
  const fs::path missing_log_guard_source_log = missing_log_guard_source.string() + ".log";
  const fs::path missing_log_guard_recovery = missing_log_guard_dir / "missing-log-guard-finalization-failed-1.mkv";
  const fs::path missing_log_guard_recovery_log = missing_log_guard_recovery.string() + ".log";
  const fs::path missing_log_guard_video_backing = missing_log_guard_dir / "video-backing";
  const fs::path missing_log_guard_log_backing = missing_log_guard_dir / "log-backing";
  std::ofstream(missing_log_guard_video_backing, std::ios::binary) << "missing-log-guard trusted video";
  std::ofstream(missing_log_guard_log_backing, std::ios::binary) << "missing-log-guard trusted log";
  fs::create_hard_link(missing_log_guard_video_backing, missing_log_guard_recovery);
  fs::create_hard_link(missing_log_guard_log_backing, missing_log_guard_recovery_log);
  fs::create_hard_link(missing_log_guard_video_backing, missing_log_guard_recovery.string() + ".hstream-pin");
  fs::create_hard_link(missing_log_guard_video_backing, missing_log_guard_source.string() + ".hstream-pin");
  fs::create_hard_link(missing_log_guard_log_backing, missing_log_guard_source_log.string() + ".hstream-pin");
  const auto missing_log_guard_recovered =
      hm::configurator_internal::recover_stale_archive_work_files(missing_log_guard_configured);
  std::ifstream missing_log_guard_video_stream(missing_log_guard_recovery, std::ios::binary);
  const std::string missing_log_guard_video{
      std::istreambuf_iterator<char>(missing_log_guard_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream missing_log_guard_log_stream(missing_log_guard_recovery_log, std::ios::binary);
  const std::string missing_log_guard_log{
      std::istreambuf_iterator<char>(missing_log_guard_log_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      missing_log_guard_recovered.ok() && missing_log_guard_recovered->size() == 1 &&
          missing_log_guard_recovered->front() == missing_log_guard_recovery &&
          missing_log_guard_video == "missing-log-guard trusted video" &&
          missing_log_guard_log == "missing-log-guard trusted log" &&
          !fs::exists(missing_log_guard_recovery.string() + ".hstream-pin") &&
          !fs::exists(missing_log_guard_recovery_log.string() + ".hstream-pin") &&
          !fs::exists(missing_log_guard_source.string() + ".hstream-pin") &&
          !fs::exists(missing_log_guard_source_log.string() + ".hstream-pin") &&
          !fs::exists(missing_log_guard_dir / "missing-log-guard-finalization-failed-2.mkv"),
      "Restart must reconstruct a missing recovery log guard from the surviving source guard without splitting the pair");

  const fs::path guard_only_log_dir = root / "archive-guard-only-log";
  fs::create_directories(guard_only_log_dir);
  const std::string guard_only_owner = std::to_string(::getpid()) + "-11223344-5566-7788-99aa-bbccddeeff00";
  const fs::path guard_only_configured = guard_only_log_dir / "guard-only-log.mkv";
  const fs::path guard_only_source =
      guard_only_log_dir / ("guard-only-log.hstream-run-v3-99999990-" + guard_only_owner + ".mkv");
  const fs::path guard_only_provisional_log =
      guard_only_log_dir / ("guard-only-log.hstream-run-ui-" + guard_only_owner + ".mkv.log");
  const fs::path guard_only_log_backing = guard_only_log_dir / "guard-only-log-backing";
  const fs::path guard_only_recovery = guard_only_log_dir / "guard-only-log-finalization-failed-1.mkv";
  std::ofstream(guard_only_source, std::ios::binary) << "guard-only log video";
  std::ofstream(guard_only_log_backing, std::ios::binary) << "guard-only trusted UI log";
  fs::create_hard_link(guard_only_log_backing, guard_only_provisional_log.string() + ".hstream-pin");
  const auto guard_only_log_recovered =
      hm::configurator_internal::recover_stale_archive_work_files(guard_only_configured);
  std::ifstream guard_only_recovery_log_stream(guard_only_recovery.string() + ".log", std::ios::binary);
  const std::string guard_only_recovery_log{
      std::istreambuf_iterator<char>(guard_only_recovery_log_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      guard_only_log_recovered.ok() && guard_only_log_recovered->size() == 1 &&
          guard_only_log_recovered->front() == guard_only_recovery &&
          guard_only_recovery_log == "guard-only trusted UI log" && !fs::exists(guard_only_source) &&
          !fs::exists(guard_only_provisional_log) && !fs::exists(guard_only_provisional_log.string() + ".hstream-pin"),
      "Recovery must republish and pair a UI log whose durable guard is its only surviving conventional name");

  const fs::path reconstructed_collision_dir = root / "archive-reconstructed-guard-collision";
  fs::create_directories(reconstructed_collision_dir);
  const fs::path reconstructed_configured = reconstructed_collision_dir / "reconstructed.mkv";
  const fs::path reconstructed_source = reconstructed_collision_dir / "reconstructed.hstream-run-99999999-dead.mkv";
  const fs::path reconstructed_source_log = reconstructed_source.string() + ".log";
  const fs::path reconstructed_recovery = reconstructed_collision_dir / "reconstructed-finalization-failed-1.mkv";
  const fs::path reconstructed_recovery_log = reconstructed_recovery.string() + ".log";
  const fs::path reconstructed_expected = reconstructed_collision_dir / "reconstructed-finalization-failed-2.mkv";
  std::ofstream(reconstructed_source, std::ios::binary) << "reconstructed trusted video";
  std::ofstream(reconstructed_source_log, std::ios::binary) << "reconstructed trusted log";
  fs::create_hard_link(reconstructed_source, reconstructed_source.string() + ".hstream-pin");
  fs::create_hard_link(reconstructed_source_log, reconstructed_source_log.string() + ".hstream-pin");
  fs::create_hard_link(reconstructed_source, reconstructed_recovery);
  std::ofstream(reconstructed_recovery_log, std::ios::binary) << "foreign reconstructed collision log";
  const auto reconstructed_recovered =
      hm::configurator_internal::recover_stale_archive_work_files(reconstructed_configured);
  const auto reconstructed_second_pass =
      hm::configurator_internal::recover_stale_archive_work_files(reconstructed_configured);
  std::ifstream reconstructed_video_stream(reconstructed_expected, std::ios::binary);
  const std::string reconstructed_video{
      std::istreambuf_iterator<char>(reconstructed_video_stream), std::istreambuf_iterator<char>()};
  std::ifstream reconstructed_log_stream(reconstructed_expected.string() + ".log", std::ios::binary);
  const std::string reconstructed_log{
      std::istreambuf_iterator<char>(reconstructed_log_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      reconstructed_recovered.ok() && reconstructed_recovered->size() == 1 &&
          reconstructed_recovered->front() == reconstructed_expected && reconstructed_second_pass.ok() &&
          reconstructed_second_pass->empty() && reconstructed_video == "reconstructed trusted video" &&
          reconstructed_log == "reconstructed trusted log" &&
          !fs::exists(reconstructed_recovery.string() + ".hstream-pin") &&
          !fs::exists(reconstructed_recovery_log.string() + ".hstream-pin"),
      "Collision handling must retire reconstructed guards while the durable source pair moves to one new recovery");

  const auto partial_rescue_is_resumed = [&](const std::string& name,
                                             const char* interruption_env,
                                             bool remove_superseded_log = false) {
    const fs::path interrupted_dir = root / ("archive-partial-rescue-" + name);
    fs::create_directories(interrupted_dir);
    const fs::path configured = interrupted_dir / (name + ".mkv");
    const fs::path source = interrupted_dir / (name + ".hstream-run-99999999-dead.mkv");
    const fs::path source_log = source.string() + ".log";
    const fs::path recovery = interrupted_dir / (name + "-finalization-failed-1.mkv");
    const fs::path rescued = interrupted_dir / (name + "-finalization-failed-2.mkv");
    std::ofstream(source, std::ios::binary) << name << " partial rescue video";
    std::ofstream(source_log, std::ios::binary) << name << " partial rescue log";
    g_setenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP", "1", TRUE);
    const auto source_cleanup_interrupted = hm::configurator_internal::recover_stale_archive_work_files(configured);
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP");
    fs::remove(recovery);
    std::ofstream(recovery, std::ios::binary) << name << " foreign recovery video";
    g_setenv(interruption_env, "1", TRUE);
    const auto rescue_interrupted = hm::configurator_internal::recover_stale_archive_work_files(configured);
    g_unsetenv(interruption_env);
    if (remove_superseded_log)
      fs::remove(recovery.string() + ".log");
    const auto resumed = hm::configurator_internal::recover_stale_archive_work_files(configured);
    const auto settled = hm::configurator_internal::recover_stale_archive_work_files(configured);
    std::ifstream rescued_video_stream(rescued, std::ios::binary);
    const std::string rescued_video{
        std::istreambuf_iterator<char>(rescued_video_stream), std::istreambuf_iterator<char>()};
    std::ifstream rescued_log_stream(rescued.string() + ".log", std::ios::binary);
    const std::string rescued_log{std::istreambuf_iterator<char>(rescued_log_stream), std::istreambuf_iterator<char>()};
    const bool result = !source_cleanup_interrupted.ok() && !rescue_interrupted.ok() && resumed.ok() &&
        resumed->size() == 1 && resumed->front() == rescued && settled.ok() && settled->empty() &&
        rescued_video == name + " partial rescue video" && rescued_log == name + " partial rescue log" &&
        !fs::exists(rescued.string() + ".hstream-pin") && !fs::exists(rescued.string() + ".log.hstream-pin") &&
        !fs::exists(recovery.string() + ".log") && !fs::exists(recovery.string() + ".log.hstream-pin");
    if (!result) {
      std::cerr << "partial rescue " << name << " source-interrupt=" << source_cleanup_interrupted.status()
                << " rescue-interrupt=" << rescue_interrupted.status() << " resumed=" << resumed.status()
                << " resumed-size=" << (resumed.ok() ? resumed->size() : 0) << " settled=" << settled.status()
                << " settled-size=" << (settled.ok() ? settled->size() : 0) << " video=" << rescued_video
                << " log=" << rescued_log << '\n';
    }
    return result;
  };
  ok &= expect(
      partial_rescue_is_resumed("after-log-guard", "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_LOG_GUARD") &&
          partial_rescue_is_resumed(
              "after-video-guard", "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_VIDEO_GUARD") &&
          partial_rescue_is_resumed("after-log-link", "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_LOG_LINK") &&
          partial_rescue_is_resumed(
              "after-video-link", "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_VIDEO_LINK") &&
          partial_rescue_is_resumed(
              "between-old-guards", "HSTREAM_CONFIGURATOR_TEST_INTERRUPT_BETWEEN_SUPERSEDED_GUARD_REMOVALS", true),
      "Restart must resume rescue publication after every link and after loss of a superseded visible pathname");

  const fs::path finalizer_archive = custom_archive_dir / "finalizer-ownership.mkv";
  const fs::path finalizer_work = custom_archive_dir /
      ("finalizer-ownership.hstream-run-v3-99999996-" + std::to_string(::getpid()) +
       "-11223344-5566-7788-99aa-bbccddeeff00.mkv");
  std::ofstream(finalizer_work, std::ios::binary) << "work file being consumed by the UI finalizer";
  const auto finalizer_lock = hm::configurator_internal::acquire_archive_work_owner_lock(finalizer_work);
  pid_t recovery_probe = -1;
  if (finalizer_lock.ok())
    recovery_probe = ::fork();
  if (recovery_probe == 0) {
    ::close(*finalizer_lock);
    const auto during_finalization = hm::configurator_internal::recover_stale_archive_work_files(finalizer_archive);
    _exit(during_finalization.ok() && during_finalization->empty() && fs::is_regular_file(finalizer_work) ? 0 : 1);
  }
  int recovery_probe_status = -1;
  const bool recovery_probe_passed = recovery_probe > 0 && ::waitpid(recovery_probe, &recovery_probe_status, 0) > 0 &&
      WIFEXITED(recovery_probe_status) && WEXITSTATUS(recovery_probe_status) == 0;
  if (finalizer_lock.ok())
    ::close(*finalizer_lock);
  const auto before_ui_relinquishes = hm::configurator_internal::recover_stale_archive_work_files(finalizer_archive);
  const bool preserved_before_relinquish = fs::is_regular_file(finalizer_work);
  fs::remove(hm::configurator_internal::archive_work_owner_lock_path(finalizer_work));
  const auto after_finalization = hm::configurator_internal::recover_stale_archive_work_files(finalizer_archive);
  ok &= expect(
      finalizer_lock.ok() && recovery_probe_passed && before_ui_relinquishes.ok() && before_ui_relinquishes->empty() &&
          preserved_before_relinquish && after_finalization.ok() && after_finalization->size() == 1 &&
          !fs::exists(finalizer_work) && fs::is_regular_file(after_finalization->front()) &&
          !fs::exists(hm::configurator_internal::archive_work_owner_lock_path(finalizer_work)),
      "A second backend must preserve work during backend-to-UI ownership transfer and finalization, then recover it after explicit relinquishment");

  const fs::path failed_start_archive = custom_archive_dir / "failed-start.mkv";
  const fs::path failed_start_work = custom_archive_dir /
      ("failed-start.hstream-run-v3-99999995-" + std::to_string(::getpid()) +
       "-22334455-6677-8899-aabb-ccddeeff0011.mkv");
  std::ofstream(failed_start_work, std::ios::binary);
  const auto failed_start_lock = hm::configurator_internal::acquire_archive_work_owner_lock(failed_start_work);
  if (failed_start_lock.ok())
    ::close(*failed_start_lock);
  const fs::path failed_start_lock_path = hm::configurator_internal::archive_work_owner_lock_path(failed_start_work);
  const bool failed_start_relinquished = fs::remove(failed_start_lock_path);
  const auto failed_start_cleanup = hm::configurator_internal::recover_stale_archive_work_files(failed_start_archive);
  std::ofstream(failed_start_work, std::ios::binary);
  const auto repeated_failed_start_lock = hm::configurator_internal::acquire_archive_work_owner_lock(failed_start_work);
  if (repeated_failed_start_lock.ok())
    ::close(*repeated_failed_start_lock);
  const bool repeated_failed_start_relinquished = fs::remove(failed_start_lock_path);
  const auto repeated_failed_start_cleanup =
      hm::configurator_internal::recover_stale_archive_work_files(failed_start_archive);
  ok &= expect(
      failed_start_lock.ok() && failed_start_relinquished && failed_start_cleanup.ok() &&
          failed_start_cleanup->empty() && repeated_failed_start_lock.ok() && repeated_failed_start_relinquished &&
          repeated_failed_start_cleanup.ok() && repeated_failed_start_cleanup->empty() &&
          !fs::exists(failed_start_work) && !fs::exists(failed_start_lock_path),
      "Repeated failed starts must durably clean each relinquished zero-byte v3 reservation and ownership sidecar");

  const fs::path replaced_lock_archive = custom_archive_dir / "replaced-lock.mkv";
  const fs::path replaced_lock_work =
      custom_archive_dir / "replaced-lock.hstream-run-v3-99999992-99999991-33445566-7788-99aa-bbcc-ddeeff001122.mkv";
  std::ofstream(replaced_lock_work, std::ios::binary);
  const auto replaced_lock = hm::configurator_internal::acquire_archive_work_owner_lock(replaced_lock_work);
  if (replaced_lock.ok())
    ::close(*replaced_lock);
  const fs::path replaced_lock_path = hm::configurator_internal::archive_work_owner_lock_path(replaced_lock_work);
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_OWNER_LOCK", "1", TRUE);
  const auto replaced_lock_cleanup = hm::configurator_internal::recover_stale_archive_work_files(replaced_lock_archive);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_OWNER_LOCK");
  std::ifstream replaced_lock_stream(replaced_lock_path, std::ios::binary);
  const std::string replaced_lock_content{
      std::istreambuf_iterator<char>(replaced_lock_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      replaced_lock.ok() && !replaced_lock_cleanup.ok() && !fs::exists(replaced_lock_work) &&
          replaced_lock_content == "injected foreign archive owner lock",
      "Stale recovery must never delete a replacement ownership-lock entry after acquiring the original inode");

  const fs::path replaced_reservation_archive = custom_archive_dir / "replaced-reservation.mkv";
  const fs::path replaced_reservation_work = custom_archive_dir /
      "replaced-reservation.hstream-run-v3-99999990-99999989-44556677-8899-aabb-ccdd-eeff00112233.mkv";
  std::ofstream(replaced_reservation_work, std::ios::binary);
  const auto replaced_reservation_lock =
      hm::configurator_internal::acquire_archive_work_owner_lock(replaced_reservation_work);
  if (replaced_reservation_lock.ok())
    ::close(*replaced_reservation_lock);
  const fs::path replaced_reservation_lock_path =
      hm::configurator_internal::archive_work_owner_lock_path(replaced_reservation_work);
  g_setenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RESERVATION_BEFORE_CLEANUP", "1", TRUE);
  const auto replaced_reservation_cleanup =
      hm::configurator_internal::recover_stale_archive_work_files(replaced_reservation_archive);
  g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RESERVATION_BEFORE_CLEANUP");
  std::ifstream replaced_reservation_stream(replaced_reservation_work, std::ios::binary);
  const std::string replaced_reservation_content{
      std::istreambuf_iterator<char>(replaced_reservation_stream), std::istreambuf_iterator<char>()};
  ok &= expect(
      replaced_reservation_lock.ok() && !replaced_reservation_cleanup.ok() &&
          replaced_reservation_content == "injected foreign archive reservation" &&
          fs::is_regular_file(replaced_reservation_lock_path),
      "A replaced zero-byte reservation must retain its ownership sidecar when identity-checked cleanup fails");

  const auto first_archive_lock = hm::configurator_internal::acquire_archive_output_lock(custom_archive);
  const auto conflicting_archive_lock = hm::configurator_internal::acquire_archive_output_lock(custom_archive);
  ok &= expect(
      first_archive_lock.ok() && !conflicting_archive_lock.ok() &&
          conflicting_archive_lock.status().code() == absl::StatusCode::kAlreadyExists,
      "A second backend must fail cleanly instead of renaming or sharing a live direct-CLI archive");
  if (first_archive_lock.ok())
    ::close(*first_archive_lock);
  const auto reacquired_archive_lock = hm::configurator_internal::acquire_archive_output_lock(custom_archive);
  ok &= expect(
      reacquired_archive_lock.ok(), "Archive ownership lock must become available after the prior backend exits");
  if (reacquired_archive_lock.ok())
    ::close(*reacquired_archive_lock);

  const fs::path superseded_force_dir = games / "superseded-force";
  fs::create_directories(superseded_force_dir);
  fs::create_directories(superseded_force_dir / "_hockeymon");
  std::ofstream(superseded_force_dir / "_hockeymon/seam_file.png") << "newer generation\n";
  YAML::Node stale_force_config(YAML::NodeType::Map);
  stale_force_config["pipeline"]["application"]["complete-configuration"] = "1";
  stale_force_config["pipeline"]["hmstitcher"]["enable"] = "1";
  stale_force_config["hstream_ui"]["stitching_calibration"]["control_points"] = 1500;
  stale_force_config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  stale_force_config["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
  stale_force_config["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  stale_force_config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "stale-force";
  ok &= expect(
      hm::stitching::publish_game_config(superseded_force_dir, YAML::Dump(stale_force_config) + "\n").ok(),
      "stale forced configuration fixture must publish");
  hm::Configurator forced_configurator("superseded-force", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  ok &= expect(forced_configurator.configure().ok(), "forced configurator must load its stale snapshot");
  auto initially_current =
      hm::stitching::is_stitching_invalidation_cleanup_applied(superseded_force_dir.string(), "stale-force");
  ok &= expect(
      initially_current.ok() && initially_current.value(),
      "forced invalidation must initially pass the pre-clean revalidation");
  YAML::Node stale_offset_save = YAML::Clone(stale_force_config);
  stale_offset_save["game"]["stitching"]["frame_offsets"]["left"] = "9";
  stale_offset_save["game"]["stitching"]["frame_offsets"]["right"] = "0";
  stale_force_config["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = false;
  stale_force_config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "newer-force";
  ok &= expect(
      hm::stitching::publish_game_config(superseded_force_dir, YAML::Dump(stale_force_config) + "\n").ok(),
      "newer forced invalidation fixture must publish");
  const absl::Status stale_save_status =
      forced_configurator.save_private_config(stale_offset_save, /*expected_invalidation_id=*/"stale-force");
  auto after_stale_save = hm::stitching::load_game_config_file(superseded_force_dir / "_hockeymon/config.yaml");
  ok &= expect(
      stale_save_status.code() == absl::StatusCode::kAborted && after_stale_save.ok() &&
          after_stale_save->has_value() && !(**after_stale_save)["game"]["stitching"]["frame_offsets"] &&
          (**after_stale_save)["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() ==
              "newer-force",
      "A superseded forced save must not republish stale frame offsets after initial revalidation");
  const absl::Status non_forced_status = forced_configurator.complete_configuration(
      /*force=*/false,
      /*clean_stitching_artifacts=*/false,
      /*clean_stitching_from_control_points=*/false,
      /*clean_expected_invalidation_id=*/"stale-force");
  ok &= expect(
      non_forced_status.code() == absl::StatusCode::kAborted &&
          fs::exists(superseded_force_dir / "_hockeymon/seam_file.png"),
      "A non-forced input-stale run must abort before using a superseding artifact generation");
  const absl::Status forced_status = forced_configurator.complete_configuration(
      /*force=*/true,
      /*clean_stitching_artifacts=*/false,
      /*clean_stitching_from_control_points=*/false,
      /*clean_expected_invalidation_id=*/"stale-force");
  ok &= expect(
      forced_status.code() == absl::StatusCode::kAborted &&
          fs::exists(superseded_force_dir / "_hockeymon/seam_file.png"),
      "Forced configuration must abort before using or deleting a superseding artifact generation");

  // A persisted native width is the old view, not a new CLI geometry edit.
  // OpenCV makes a false reframe immediately observable without native tools.
  for (int width_case = 0; width_case < 11; ++width_case) {
    const std::string name = "saved-native-width-" + std::to_string(width_case);
    const fs::path directory = games / name;
    fs::create_directories(directory);
    fs::create_directories(directory / "_hockeymon");
    YAML::Node saved;
    saved["pipeline"]["application"]["complete-configuration"] = 1;
    saved["pipeline"]["hmstitcher"]["enable"] = 1;
    saved["pipeline"]["hmstitcher"]["one-pass-mode"] = 1;
    saved["pipeline"]["hmstitcher"][width_case == 1 ? "private-properties" : "properties"]
         [width_case == 1 ? "stitch_max_output_width" : "max-output-width"] = 4096;
    saved["stitching"]["control_point_matcher"] = "akaze-hamming";
    saved["stitching"]["mapping_backend"] = "opencv-magsac";
    saved["stitching"]["projection"] = "rectilinear";
    saved["stitching"]["run_autooptimizer"] = false;
    saved["stitching"]["control_point_execution_provider"] = "cpu";
    saved["stitching"]["control_point_resolution"] = "native";
    if (width_case != 10)
      saved["stitching"]["control_point_selection"] =
          YAML::Clone(test_baseline["stitching"]["control_point_selection"]);
    const auto saved_camera = hm::stitching::read_stitch_camera_selection(test_baseline);
    if (!saved_camera.ok())
      return 1;
    hm::stitching::write_stitch_camera_selection(saved, *saved_camera);
    auto state = saved["hstream_ui"]["stitching_calibration"];
    state["status"] = "complete";
    state["control_points"] = 1500;
    state["frame_count"] = 4;
    state["invalidation_id"] = name;
    YAML::Node width_user = YAML::Clone(user_overlay);
    if (width_case == 2) {
      saved["stitching"]["max_output_width"] = YAML::Node(YAML::NodeType::Null);
      width_user["pipeline"]["hmstitcher"]["properties"]["max-output-width"] = 3072;
    } else if (width_case == 3) {
      width_user["stitching"]["max_output_width"] = 3072;
    } else if (width_case == 4) {
      saved["stitching"]["max_output_width"] = 2048;
    }
    const fs::path structural_path = directory / "pipeline.yaml";
    if (width_case >= 7) {
      YAML::Node structural = YAML::Clone(saved["pipeline"]);
      if (width_case == 7) {
        saved["stitching"]["max_output_width"] = 4096;
        structural["hmstitcher"].remove("properties");
      }
      std::ofstream(structural_path) << YAML::Dump(structural) << '\n';
      saved["pipeline"].remove("hmstitcher");
    }
    std::ofstream(user_config_path) << YAML::Dump(width_user) << '\n';
    const std::string contents = YAML::Dump(saved) + "\n";
    std::ofstream(directory / "_hockeymon/config.yaml") << contents;
    hm::Configurator width_config(name, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(width_config.configure().ok(), "Saved native-width fixture must load");
    if (width_case >= 7)
      ok &= expect(width_config.underlay_config("pipeline", structural_path.string()), "Structural stitcher must load");
    if (width_case == 5 || width_case == 6 || width_case >= 9)
      ok &= expect(
          width_config.apply_config_item("stitching.max_output_width", width_case == 5 ? "4096" : "3072").ok(),
          "CLI width override fixture must apply");
    const auto result = width_config.complete_configuration(false, false, false, name);
    std::ifstream after_input(directory / "_hockeymon/config.yaml");
    const std::string after_contents{std::istreambuf_iterator<char>(after_input), std::istreambuf_iterator<char>()};
    const auto after = YAML::Load(after_contents);
    const auto after_state = after["hstream_ui"]["stitching_calibration"];
    if (width_case == 6 || width_case == 9) {
      if (result.message().find("Reframing requires an optimized NONA") == std::string::npos ||
          after_contents != contents)
        std::cerr << name << ": " << result << " (config bytes unchanged=" << (after_contents == contents) << ")\n";
      ok &= expect(
          !result.ok() && result.message().find("Reframing requires an optimized NONA") != std::string::npos &&
              after_contents == contents,
          "A genuinely changed CLI width must still reject unsupported reframe without modifying the solve");
    } else {
      const bool ordinary = after_state["backend_generation"].IsDefined() &&
          after_state["backend_generation"].IsMap() && !after_state["reframe"] &&
          result.message().find("Reframing requires") == std::string::npos;
      if (!ordinary)
        std::cerr << name << ": " << result << "\n";
      ok &= expect(
          ordinary, "Unchanged saved native width must proceed through ordinary startup with normal layer precedence");
    }
  }
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

  // Missing/changed video metadata must resolve before a simultaneous geometry
  // edit compares against the accepted solver. OpenCV exposes a stale comparison
  // as an erroneous attempt to reframe, without requiring GPU or NONA tools.
  for (int lens_case = 0; lens_case < 7; ++lens_case) {
    const std::string name = "auto-lens-launch-" + std::to_string(lens_case);
    const fs::path directory = games / name;
    fs::create_directories(directory);
    fs::create_directories(directory / "_hockeymon");
    YAML::Node saved;
    saved["pipeline"]["application"]["complete-configuration"] = 1;
    saved["pipeline"]["hmstitcher"]["enable"] = 1;
    saved["pipeline"]["hmstitcher"]["one-pass-mode"] = 1;
    saved["stitching"]["control_point_matcher"] = "akaze-hamming";
    saved["stitching"]["mapping_backend"] = "opencv-magsac";
    saved["stitching"]["projection"] = "rectilinear";
    saved["stitching"]["run_autooptimizer"] = false;
    saved["stitching"]["max_output_width"] = 4096;
    hm::stitching::StitchCameraSelection old_camera{"auto", 117.25, 90};
    if (lens_case == 1)
      old_camera.configuration = "gopro-mission-1";
    hm::stitching::write_stitch_camera_selection(saved, old_camera);
    saved["stitching"].remove("camera_automation"); // Pre-independent-policy recordings.
    if (lens_case == 6)
      saved["stitching"]["camera_config"] = YAML::Node(YAML::NodeType::Null);
    saved["stitching"]["auto_input_lens_frozen"] = lens_case != 0;
    auto state = saved["hstream_ui"]["stitching_calibration"];
    state["status"] = "complete";
    state["control_points"] = 1500;
    state["frame_count"] = 4;
    state["invalidation_id"] = name;
    std::ofstream(directory / "_hockeymon/config.yaml") << YAML::Dump(saved) << '\n';
    hm::Configurator lens_config(name, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(lens_config.configure().ok(), "Auto launch fixture must load");
    if (lens_case == 0)
      ok &= expect(
          lens_config.apply_config_item("stitching.max_output_width", "3072").ok(),
          "Simultaneous view edit must apply");
    if (lens_case == 1 || lens_case == 2 || lens_case == 4 || lens_case == 5)
      ok &=
          expect(lens_config.apply_config_item("stitching.camera_config", "auto").ok(), "Explicit CLI Auto must apply");
    if (lens_case == 4)
      ok &= expect(
          lens_config.apply_config_item("stitching.auto_input_lens_frozen", "true").ok(),
          "Explicit snapshot replay must apply");
    if (lens_case == 5)
      ok &= expect(
          lens_config.apply_config_item("stitching.camera_fov.horizontal_fov", "119").ok(),
          "Explicit CLI optics must retain manual intent");
    const auto result = lens_config.complete_configuration(false, false, false, name);
    const auto after = YAML::LoadFile((directory / "_hockeymon/config.yaml").string());
    const auto camera = hm::stitching::read_stitch_camera_selection(after);
    const bool refresh = lens_case < 3;
    const double expected_hfov = refresh ? 108 : lens_case == 5 ? 119 : 117.25;
    const bool persisted = camera.ok() && camera->horizontal_fov == expected_hfov &&
        camera->configuration == (lens_case >= 5 ? "manual" : "auto") &&
        after["stitching"]["auto_input_lens_frozen"].as<bool>() == !refresh &&
        !after["hstream_ui"]["stitching_calibration"]["reframe"] &&
        result.message().find("Reframing requires") == std::string::npos;
    if (!persisted)
      std::cerr << name << ": " << result << "\n" << YAML::Dump(after) << '\n';
    ok &= expect(
        persisted, "Auto must resolve before reframing, honor CLI refresh, and retain explicit frozen/manual optics");
  }

  // A higher-layer choice for one component must not release the other
  // component's inherited legacy manual intent.
  for (int policy_case = 0; policy_case < 3; ++policy_case) {
    const std::string name = "independent-camera-policy-" + std::to_string(policy_case);
    const auto directory = games / name;
    fs::create_directories(directory);
    fs::create_directories(directory / "_hockeymon");
    auto legacy_user = YAML::Clone(user_overlay);
    legacy_user["stitching"]["camera_fov"]["horizontal_fov"] = 117;
    std::ofstream(user_config_path) << YAML::Dump(legacy_user) << '\n';
    YAML::Node saved;
    saved["pipeline"]["application"]["complete-configuration"] = 1;
    saved["pipeline"]["hmstitcher"]["enable"] = 1;
    saved["pipeline"]["hmstitcher"]["one-pass-mode"] = 1;
    saved["stitching"]["mapping_backend"] = "opencv-magsac";
    saved["stitching"]["projection"] = "rectilinear";
    saved["stitching"]["run_autooptimizer"] = false;
    if (policy_case == 2)
      saved["stitching"]["camera_config"] = "auto";
    else
      saved["stitching"]["camera_automation"][policy_case == 0 ? "fov" : "lens"] = true;
    std::ofstream(directory / "_hockeymon/config.yaml") << YAML::Dump(saved) << '\n';
    hm::Configurator policy_config(name, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(policy_config.configure().ok(), "Layered optics policies must load");
    (void)policy_config.complete_configuration(false, false, false, name);
    const auto camera = hm::stitching::read_stitch_camera_selection(policy_config.config());
    ok &= expect(
        camera.ok() && camera->automatic_fov() == (policy_case != 1) && camera->automatic_lens() == (policy_case != 0),
        "Partial policies preserve the other legacy manual component; an explicit Auto selector releases both");
  }
  std::ofstream(user_config_path) << YAML::Dump(user_overlay) << '\n';

  const fs::path runtime_claim_dir = games / "runtime-claim";
  {
    const fs::path reframe_dir = games / "protected-reframe";
    fs::create_directories(reframe_dir);
    fs::create_directories(reframe_dir / "_hockeymon");
    YAML::Node protected_config = YAML::Clone(stale_force_config);
    auto calibration = protected_config["hstream_ui"]["stitching_calibration"];
    calibration["invalidation_id"] = "protected-view";
    calibration["frame_count"] = 4;
    calibration["stale_from"] = "canvas";
    calibration["artifacts_invalidated"] = false;
    calibration["reframe"] = "malformed-but-must-preserve-the-alignment";
    protected_config["stitching"].remove("control_point_selection");
    auto inherited_view = YAML::Clone(protected_config);
    inherited_view["stitching"].remove("stitch_frame_time");
    auto view_state = inherited_view["hstream_ui"]["stitching_calibration"];
    view_state.remove("backend_generation");
    view_state["reframe"] = YAML::Load(
        "{desired_owner: protected-view, source_owner: original-solve, "
        "source_backend_generation: {invalidation_id: original-solve, stitch_frame_time: '-00:00:01'}}");
    ok &= expect(
        hm::stitching::publish_game_config(reframe_dir, YAML::Dump(inherited_view) + "\n").ok(),
        "Save pending view with an inherited source reference");
    hm::Configurator inherited("protected-reframe", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        inherited.configure().ok() && inherited.config()["stitching"]["stitch_frame_time"].as<std::string>() == "-00:00:01",
        "The CLI must restore the source solve's reference before running a pending view edit");
    const std::string saved = YAML::Dump(protected_config) + "\n";
    ok &= expect(hm::stitching::publish_game_config(reframe_dir, saved).ok(), "pending view fixture must publish");
    std::ofstream(reframe_dir / "_hockeymon/autooptimiser_out.pto") << "saved accepted alignment\n";
    hm::Configurator protected_view("protected-reframe", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(protected_view.configure().ok(), "pending view must load without triggering cleanup");
    ok &= expect(
        protected_view.config()["stitching"]["control_point_selection"].as<std::string>() == "legacy",
        "CLI startup must freeze an old pending request before merging the new default");
    ok &= expect(
        protected_view.apply_config_item("stitching.control_point_selection", "quality-coverage").ok() &&
            protected_view.config()["stitching"]["control_point_selection"].as<std::string>() == "quality-coverage",
        "An explicit CLI mode change must override the inherited pending request");
    ok &= expect(
        protected_view.apply_config_item("stitching.control_point_selection", "legacy").ok(),
        "Restore the recorded request for the malformed-intent cleanup check");
    const auto launch = protected_view.complete_configuration(false, false, false, "protected-view");
    std::ifstream after_file(reframe_dir / "_hockeymon/config.yaml");
    const std::string after((std::istreambuf_iterator<char>(after_file)), std::istreambuf_iterator<char>());
    ok &= expect(
        !launch.ok() && after == saved && fs::exists(reframe_dir / "_hockeymon/autooptimiser_out.pto"),
        "invalid reframe must fail before pending-generation auto-clean or settings publication");
    ok &= expect(
        !hm::stitching::clean_stitching_artifacts(reframe_dir.string(), "protected-view").ok() &&
            fs::exists(reframe_dir / "_hockeymon/autooptimiser_out.pto"),
        "native cleanup cannot remove the source of a pending view request");
    const auto explicitly_cleaned = protected_view.complete_configuration(false, true, false, "protected-view");
    const auto cleaned = YAML::LoadFile((reframe_dir / "_hockeymon/config.yaml").string());
    ok &= expect(
        absl::IsCancelled(explicitly_cleaned) && !fs::exists(reframe_dir / "_hockeymon/autooptimiser_out.pto") &&
            !cleaned["hstream_ui"]["stitching_calibration"]["reframe"].IsDefined(),
        "explicit CLI Clean must clear pending intent before intentionally deleting its source");
  }
  fs::create_directories(runtime_claim_dir);
  fs::create_directories(runtime_claim_dir / "_hockeymon");
  YAML::Node runtime_claim_config(YAML::NodeType::Map);
  runtime_claim_config["pipeline"]["application"]["complete-configuration"] = "1";
  runtime_claim_config["pipeline"]["hmstitcher"]["enable"] = "1";
  runtime_claim_config["pipeline"]["hmstitcher"]["one-pass-mode"] = "1";
  runtime_claim_config["stitching"]["mapping_backend"] = "nona";
  runtime_claim_config["stitching"]["projection"] = "general-panini";
  runtime_claim_config["stitching"]["run_autooptimizer"] = true;
  runtime_claim_config["stitching"]["projection_parameters"]["general-panini"] = YAML::Load("[120, 15, -20]");
  runtime_claim_config["hstream_ui"]["stitching_calibration"]["control_points"] = 1500;
  runtime_claim_config["hstream_ui"]["stitching_calibration"]["frame_count"] = 4;
  runtime_claim_config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  runtime_claim_config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "runtime-claim-a";
  ok &= expect(
      hm::stitching::publish_game_config(runtime_claim_dir, YAML::Dump(runtime_claim_config) + "\n").ok(),
      "runtime-discovered calibration fixture must publish");
  hm::Configurator runtime_claim_configurator(
      "runtime-claim", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  hm::Configurator runtime_claim_peer("runtime-claim", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  ok &= expect(
      runtime_claim_configurator.configure().ok() && runtime_claim_peer.configure().ok(),
      "runtime-discovered calibration contexts must load the same completed owner");
  const absl::Status runtime_claim_status = runtime_claim_configurator.complete_configuration(
      /*force=*/false,
      /*clean_stitching_artifacts=*/false,
      /*clean_stitching_from_control_points=*/false,
      /*clean_expected_invalidation_id=*/"runtime-claim-a");
  const absl::Status runtime_peer_claim_status = runtime_claim_peer.complete_configuration(
      /*force=*/false,
      /*clean_stitching_artifacts=*/false,
      /*clean_stitching_from_control_points=*/false,
      /*clean_expected_invalidation_id=*/"runtime-claim-a");
  const YAML::Node claimed_runtime_config = YAML::LoadFile((runtime_claim_dir / "_hockeymon/config.yaml").string());
  const YAML::Node claimed_runtime_calibration = claimed_runtime_config["hstream_ui"]["stitching_calibration"];
  ok &= expect(
      runtime_claim_status.code() != absl::StatusCode::kAborted &&
          runtime_claim_configurator.stitching_calibration_required() &&
          runtime_claim_configurator.active_stitching_invalidation_id() == "runtime-claim-a" &&
          runtime_peer_claim_status.code() != absl::StatusCode::kAborted &&
          runtime_claim_peer.active_stitching_invalidation_id() == "runtime-claim-a" &&
          claimed_runtime_calibration["status"].as<std::string>() == "pending" &&
          claimed_runtime_calibration["stale_from"].as<std::string>() == "input" &&
          claimed_runtime_calibration["artifacts_invalidated"].as<bool>() &&
          claimed_runtime_calibration["backend_generation"]["projection_parameters"][0].as<double>() == 120.0 &&
          claimed_runtime_calibration["backend_generation"]["projection_parameters"][1].as<double>() == 15.0 &&
          claimed_runtime_calibration["backend_generation"]["projection_parameters"][2].as<double>() == -20.0 &&
          claimed_runtime_calibration["invalidation_id"].as<std::string>() == "runtime-claim-a",
      "runtime-discovered missing mappings with custom projection parameters must share the reserved owner before "
      "Hugin publication can begin");

  for (const bool separate : {false, true}) {
    const std::string name = separate ? "first-negative-configure-only" : "first-negative-one-pass";
    const fs::path game = games / name;
    fs::create_directories(game / "_hockeymon");
    auto first = YAML::Clone(runtime_claim_config);
    first.remove("hstream_ui");
    first["pipeline"]["hmstitcher"]["one-pass-mode"] = int(!separate);
    first["pipeline"]["hmstitcher"]["configure-only"] = int(separate);
    first["stitching"]["rink_mask_frame_time"] = "auto";
    ok &= expect(hm::stitching::publish_game_config(game, YAML::Dump(first) + "\n").ok(), "Stage first signed solve");
    hm::Configurator launch(name, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        launch.configure().ok() && launch.apply_config_item("stitching.stitch_frame_time", "-00:00:01").ok(),
        "Resolve signed first-run reference above the private game");
    const auto status = launch.complete_configuration(false, false, false, {}, false, -1.0, {}, false, 5 * GST_SECOND);
    const auto saved = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
    const auto owner = launch.active_stitching_invalidation_id();
    const auto reference = hm::stitching::saved_stitch_frame_time(saved);
    if (owner.empty() || !reference)
      std::cerr << name << " could not reserve the first reference: " << status << '\n';
    ok &= expect(
        !absl::IsAborted(status) && launch.stitching_matcher_model_required() && launch.uses_calibration_position() &&
            !owner.empty() && reference == "-00:00:01" && !hm::get_node(saved, "stitching.stitch_frame_time") &&
            hm::stitching::validate_stitching_capture_reference(saved, owner, -GST_SECOND, 5 * GST_SECOND).ok() &&
            absl::IsAborted(
                hm::stitching::validate_stitching_capture_reference(saved, owner, -GST_SECOND, 10 * GST_SECOND)),
        "A first multi-pair solve must bind the inherited signed reference and its actual Playback start");
  }

  {
    const fs::path game = games / "unowned-reference-conflict";
    fs::create_directories(game / "_hockeymon");
    auto config = YAML::Clone(runtime_claim_config);
    config.remove("hstream_ui");
    config["stitching"]["stitch_frame_time"] = "-00:00:02";
    ok &= expect(hm::stitching::publish_game_config(game, YAML::Dump(config) + "\n").ok(), "Stage saved reference");
    hm::Configurator launch(game.filename().string(), baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        launch.configure().ok() && launch.apply_config_item("stitching.stitch_frame_time", "-00:00:01").ok(),
        "Load conflicting launch-only reference");
    const auto status = launch.complete_configuration(false, false, false, {}, false, -1.0, {}, false, 5 * GST_SECOND);
    ok &= expect(
        absl::IsFailedPrecondition(status) && status.message().find("--stitch-frame-time") != std::string::npos,
        "An unowned solve cannot use its private reference after seeking to a different launch time");
  }

  // Ordinary Play discovers lost maps only after inspecting the completed alignment.
  // Its first capture and an already-loaded peer must use the same physical pair.
  {
    const fs::path game = games / "reopened-capture";
    const fs::path path = game / "_hockeymon/config.yaml";
    fs::create_directories(path.parent_path());
    auto legacy = YAML::Clone(runtime_claim_config);
    legacy["stitching"]["stitch_frame_time"] = "00:00:00";
    ok &= expect(hm::stitching::publish_game_config(game, YAML::Dump(legacy) + "\n").ok(), "Publish completed solve");
    hm::Configurator first("reopened-capture", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    hm::Configurator peer("reopened-capture", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(first.configure().ok() && peer.configure().ok(), "Load both completed contexts");
    const auto play = [&](hm::Configurator& launch, unsigned start, bool force = false) {
      return launch.complete_configuration(force, false, false, {}, false, -1.0, {}, false, start * GST_SECOND);
    };
    const auto first_status = play(first, 5);
    const auto claimed = YAML::LoadFile(path.string());
    const auto state = claimed["hstream_ui"]["stitching_calibration"];
    const auto start = hm::get_node(state, "backend_generation.playback_start_ns");
    ok &= expect(
        !absl::IsAborted(first_status) && first.stitching_calibration_required() && start &&
            start->as<uint64_t>() == 5 * GST_SECOND && state["status"].as<std::string>() == "pending" &&
            hm::stitching::bound_stitch_frame_time(claimed) == "00:00:00",
        "Reopening a legacy completion must reserve its actual capture before decoding");
    ok &= expect(absl::IsAborted(play(peer, 30)), "A preloaded peer must preserve the reopened capture");

    auto complete = YAML::Clone(claimed);
    complete["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    ok &= expect(hm::stitching::publish_game_config(game, YAML::Dump(complete) + "\n").ok(), "Restore completion");
    hm::Configurator retry("reopened-capture", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        retry.configure().ok() && absl::IsAborted(play(retry, 30)) &&
            YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() ==
                "complete",
        "A recovered input solve must reject a different start before changing completion");
    auto pending_mask = YAML::Clone(complete);
    auto mask_state = pending_mask["hstream_ui"]["stitching_calibration"];
    mask_state["status"] = "pending";
    mask_state["stale_from"] = "rink-mask";
    ok &= expect(hm::stitching::publish_game_config(game, YAML::Dump(pending_mask) + "\n").ok(), "Stage mask recovery");
    hm::Configurator mask("reopened-capture", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(
        mask.configure().ok() && absl::IsAborted(play(mask, 30)),
        "A pending mask whose maps disappeared cannot change the alignment's capture");

    auto two_stage = YAML::Clone(legacy);
    two_stage["pipeline"]["hmstitcher"]["one-pass-mode"] = 0;
    two_stage["pipeline"]["hmstitcher"]["configure-only"] = 1;
    two_stage["stitching"]["stitch_frame_time"] = "00:00:07";
    two_stage["stitching"]["rink_mask_frame_time"] = "auto";
    ok &= expect(hm::stitching::publish_game_config(game, YAML::Dump(two_stage) + "\n").ok(), "Stage configure-only");
    hm::Configurator separate("reopened-capture", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(separate.configure().ok(), "Load configure-only stage");
    const auto separate_status = play(separate, 30);
    ok &= expect(
        !absl::IsAborted(separate_status) && separate.uses_calibration_position() &&
            !separate.stitching_calibration_required() &&
            hm::stitching::bound_stitch_frame_time(YAML::LoadFile(path.string())) == "00:00:07",
        "The dedicated configuration stage must seek its reference without requesting a playback restart");
    auto failed = YAML::Clone(complete);
    auto failed_state = failed["hstream_ui"]["stitching_calibration"];
    failed_state["status"] = "failed";
    failed_state.remove("control_points");
    failed_state.remove("frame_count");
    failed["stitching"]["control_point_limit"] = 1500;
    failed["stitching"]["calibration_frame_count"] = 4;
    ok &=
        expect(hm::stitching::publish_game_config(game, YAML::Dump(failed) + "\n").ok(), "Stage a failed legacy solve");
    hm::Configurator forced("reopened-capture", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
    ok &= expect(forced.configure().ok(), "Load forced capture");
    const auto forced_status = play(forced, 30, true);
    const auto replacement = YAML::LoadFile(path.string())["hstream_ui"]["stitching_calibration"];
    const auto fresh_start = hm::get_node(replacement, "backend_generation.playback_start_ns");
    ok &= expect(
        !absl::IsAborted(forced_status) &&
            forced.active_stitching_invalidation_id() == replacement["invalidation_id"].as<std::string>() &&
            fresh_start && fresh_start->as<uint64_t>() == 30 * GST_SECOND &&
            replacement["invalidation_id"].as<std::string>() != state["invalidation_id"].as<std::string>(),
        "A standalone force at a new start must own a new capture");
  }

  const fs::path superseded_complete_dir = games / "superseded-complete";
  fs::create_directories(superseded_complete_dir);
  YAML::Node reserved_complete_config(YAML::NodeType::Map);
  reserved_complete_config["pipeline"]["application"]["complete-configuration"] = "1";
  reserved_complete_config["pipeline"]["hmstitcher"]["enable"] = "1";
  reserved_complete_config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  reserved_complete_config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "reserved-complete-a";
  ok &= expect(
      hm::stitching::publish_game_config(superseded_complete_dir, YAML::Dump(reserved_complete_config) + "\n").ok(),
      "reserved complete owner fixture must publish");
  hm::Configurator complete_configurator(
      "superseded-complete", baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
  ok &= expect(complete_configurator.configure().ok(), "reserved complete configurator must load its owner snapshot");
  reserved_complete_config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  reserved_complete_config["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
  reserved_complete_config["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = false;
  reserved_complete_config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "reserved-complete-b";
  ok &= expect(
      hm::stitching::publish_game_config(superseded_complete_dir, YAML::Dump(reserved_complete_config) + "\n").ok(),
      "newer owner must supersede a reserved complete run after load_config");
  const absl::Status superseded_complete_status = complete_configurator.complete_configuration(
      /*force=*/false,
      /*clean_stitching_artifacts=*/false,
      /*clean_stitching_from_control_points=*/false,
      /*clean_expected_invalidation_id=*/"reserved-complete-a");
  ok &= expect(
      superseded_complete_status.code() == absl::StatusCode::kAborted,
      "A reserved complete owner superseded after load_config must abort at the final launch boundary");

  fs::remove_all(root);
  if (original_home.empty())
    ::unsetenv("HOME");
  else
    ::setenv("HOME", original_home.c_str(), 1);
  if (original_game_root.empty())
    ::unsetenv("HM_GAME_DIR");
  else
    ::setenv("HM_GAME_DIR", original_game_root.c_str(), 1);
  if (original_output_root.empty())
    ::unsetenv("HM_OUTPUT_WORK_DIR");
  else
    ::setenv("HM_OUTPUT_WORK_DIR", original_output_root.c_str(), 1);
  if (original_xdg_runtime_dir.empty())
    ::unsetenv("XDG_RUNTIME_DIR");
  else
    ::setenv("XDG_RUNTIME_DIR", original_xdg_runtime_dir.c_str(), 1);
  return ok ? 0 : 1;
}
