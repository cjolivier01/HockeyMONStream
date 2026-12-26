#include "src/apps/hstream-ui/CameraExperimentSource.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>
#include <iostream>
#include <stdexcept>

int main() {
  try {
    // A reason is the status's sentence without its code; a status without one is still a reason.
    const std::string sentence = CameraExperimentRinkMapReason(absl::FailedPreconditionError("Save a reviewed map"));
    const std::string code_alone = CameraExperimentRinkMapReason(absl::Status(absl::StatusCode::kNotFound, ""));
    if (sentence != "Save a reviewed map" || code_alone != "NOT_FOUND")
      throw std::runtime_error("A rink map reason must be the status's sentence, or its code when it has none");
    hm::playtracker_replay::StitchingMedia media;
    auto resolve = [&](const std::string& yaml, bool automatic = false) {
      const auto result = ResolveExperimentStitchingSettings(YAML::Load(yaml), automatic, &media);
      if (!result.ok())
        throw std::runtime_error(result.ToString());
    };
    resolve("{}");
    if (media.blend_mode != "laplacian" || media.blend_feather_fraction != 0.05)
      throw std::runtime_error("Missing blend settings must use the production defaults");
    resolve("stitching: {blend_mode: alpha, blend_feather_fraction: 0}");
    if (media.blend_mode != "alpha" || media.blend_feather_fraction != 0)
      throw std::runtime_error("Camera experiments must retain an explicit zero feather width");
    resolve(
        "stitching: {blend_mode: laplacian, blend_feather_fraction: 0.1}\n"
        "pipeline: {hmstitcher: {blend_mode: hard-seam, blend_feather_fraction: 0.2}}");
    if (media.blend_mode != "gpu-hard-seam" || media.blend_feather_fraction != 0.2)
      throw std::runtime_error("Native blend aliases must override canonical values in the same layer");
    const auto layered = ResolveExperimentStitchingSettings(
        YAML::Load("stitching: {blend_mode: alpha}"),
        false,
        &media,
        YAML::Load("stitching: {blend_mode: laplacian, blend_feather_fraction: 0.05}"),
        YAML::Load("pipeline: {hmstitcher: {blend-mode: hard-seam, blend-feather-fraction: 0.25}}"));
    if (!layered.ok() || media.blend_mode != "alpha" || media.blend_feather_fraction != 0.25)
      throw std::runtime_error("Camera experiments must resolve baseline, user and game blend layers");
    for (const char* invalid :
         {"stitching: {blend_mode: multiblend}",
          "pipeline: {hmstitcher: {blend-mode: invalid}}",
          "stitching: {blend_feather_fraction: .nan}",
          "stitching: {blend_feather_fraction: 1.1}"}) {
      if (ResolveExperimentStitchingSettings(YAML::Load(invalid), false, &media).ok())
        throw std::runtime_error("Invalid experiment blend settings must fail before constructing the graph");
    }
    resolve("stitching: {post_stitch_rotate_degrees: null}");
    if (media.rotation != 0)
      return 1;
    resolve(
        "pipeline: {hmstitcher: {post-stitch-rotate-degrees: null, post_stitch_rotate_degrees: null}}\n"
        "stitching: {post_stitch_rotate_degrees: 2.5}");
    if (media.rotation != 2.5)
      return 2;
    resolve(
        "pipeline: {hmstitcher: {post-stitch-rotate-degrees: 4.5, post_stitch_rotate_degrees: invalid}}\n"
        "stitching: {post_stitch_rotate_degrees: invalid}");
    if (media.rotation != 4.5)
      return 3;
    const auto segment_rotation = ResolveExperimentStitchingSettings(
        YAML::Load("stitching: {post_stitch_rotate_degrees: 5}"),
        false,
        &media,
        YAML::Node(),
        YAML::Node(),
        false,
        30.0);
    if (!segment_rotation.ok() || media.rotation != 30)
      throw std::runtime_error("The selected direct geometry did not override launch-time rotation");
    for (bool automatic : {false, true}) {
      resolve("pipeline: {hmstitcher: {properties: {high-bit-depth: auto}}}", automatic);
      if (media.high_bit_depth != automatic)
        return 4;
      resolve("pipeline: {hmstitcher: {properties: {high-bit-depth: null}}}", automatic);
      if (media.high_bit_depth != automatic)
        return 5;
      for (const char* on : {"1", "true", "TRUE"}) {
        resolve(std::string("pipeline: {hmstitcher: {properties: {high-bit-depth: ") + on + "}}}", automatic);
        if (!media.high_bit_depth)
          return 6;
      }
      for (const char* off : {"0", "false", "FALSE"}) {
        resolve(std::string("pipeline: {hmstitcher: {properties: {high-bit-depth: ") + off + "}}}", automatic);
        if (media.high_bit_depth)
          return 7;
      }
    }
    resolve("hstream_ui: {camera_controls: {Use_10_Bit_Grading: 1}}");
    if (!media.high_bit_depth)
      return 8;
    resolve(
        "pipeline: {hmstitcher: {properties: {high-bit-depth: false, exposure: 0.1}}, "
        "hmplaycropper: {properties: {exposure: 0.8, shadow-lift: 50, shadow-lift-black-point: 1}}}");
    if (media.exposure != 0.8 || media.shadow_lift != 50 || !media.shadow_lift_black_point)
      return 11;
    resolve(
        "pipeline: {hmstitcher: {properties: {high-bit-depth: true, exposure: 0.6}}, "
        "hmplaycropper: {properties: {exposure: 0.8, shadow-lift: 50, shadow-lift-black-point: true}}}");
    if (media.exposure != 0.6 || media.shadow_lift != 50 || !media.shadow_lift_black_point)
      return 12;
    resolve(
        "hstream_ui: {camera_controls: {Exposure_x100: 34, Bring_Up_Shadows: 60, Lift_Shadow_Black_Point: false}}\n"
        "pipeline: {hmstitcher: {properties: {exposure: 0.9, shadow-lift-black-point: 1}}}");
    if (media.exposure != 0.34 || media.shadow_lift != 60 || media.shadow_lift_black_point)
      return 13;
    const auto resolved_tone = ResolveExperimentStitchingSettings(
        YAML::Load(
            "video_out: {tone: {exposure: 0.2, shadow_lift_percent: 80, lift_shadow_black_point: false}}\n"
            "hstream_ui: {camera_controls: {Exposure_x100: 30, Bring_Up_Shadows: 70, Lift_Shadow_Black_Point: false}}\n"
            "pipeline: {hmstitcher: {properties: {high-bit-depth: false, exposure: 0, shadow-lift: 0, shadow-lift-black-point: 0}}, "
            "hmplaycropper: {properties: {exposure: 0.75, shadow-lift: 12, shadow-lift-black-point: 1}}}"),
        false,
        &media,
        YAML::Node(),
        YAML::Node(),
        true);
    if (!resolved_tone.ok() || media.exposure != 0.75 || media.shadow_lift != 12 || !media.shadow_lift_black_point)
      throw std::runtime_error("Archived launch inputs overrode the resolved active native tone values");
    if (ResolveExperimentStitchingSettings(
            YAML::Load("pipeline: {hmstitcher: {properties: {high-bit-depth: invalid}}}"), false, &media)
            .ok())
      return 9;

    const YAML::Node launch_config = YAML::Load(
        "game:\n"
        "  videos: {left: [stale-left.mp4], right: [stale-right.mp4]}\n"
        "  stitching: {frame_offsets: {left: 2.5, right: 0}}\n"
        "pipeline:\n"
        "  source0: {uri-list: [file:///recorded/left-1.mp4, file:///recorded/left-2.mp4]}\n"
        "  source1: {uri-list: [file:///recorded/right-1.mp4]}\n");
    const auto left = ExperimentLaunchCameraFiles(launch_config, launch_config["game"], 0);
    const auto right = ExperimentLaunchCameraFiles(launch_config, launch_config["game"], 1);
    if (left != std::vector<std::string>{"/recorded/left-1.mp4", "/recorded/left-2.mp4"} ||
        right != std::vector<std::string>{"/recorded/right-1.mp4"})
      throw std::runtime_error("Historical replay did not use the actual launch chapter URIs");
    if (ExperimentLaunchCameraFiles(YAML::Load("{}"), launch_config["game"], 0) !=
        std::vector<std::string>{"stale-left.mp4"})
      throw std::runtime_error("An older recording without launch URIs lost its saved playlist fallback");
    if (ExperimentLaunchCameraFiles(YAML::Load("pipeline: {source0: {uri: other}}"), launch_config["game"], 0) !=
        std::vector<std::string>{"stale-left.mp4"})
      throw std::runtime_error("A source without launch URIs lost its saved playlist fallback");
    const YAML::Node staged_game =
        YAML::Load("videos: {left: [inputs/admitted-left.mp4]}\nstitching: {frame_offsets: {left: 99}}");
    if (ExperimentLaunchCameraFiles(launch_config, staged_game, 0, true) !=
        std::vector<std::string>{"inputs/admitted-left.mp4"})
      throw std::runtime_error("Staged replay bypassed its admitted camera playlist aliases");
    if (ExperimentCameraOffsetNs(launch_config, 0, 50, true) != 50000000)
      throw std::runtime_error("Staged replay replaced the archived synchronization offset");
    if (ExperimentCameraOffsetNs(
            YAML::Load(
                "game: {stitching: {frame_offsets: {left: 99}}}\n"
                "pipeline: {hmstitcher: {left-frame-offset-ns: 123}}"),
            0,
            50,
            true) != 123)
      throw std::runtime_error("The archived native nanosecond offset did not take precedence");
    if (ExperimentCameraOffsetNs(
            YAML::Load(
                "game: {stitching: {frame_offsets: {left: 99}}}\n"
                "stitching: {frame_offsets: {right: 4}}\n"
                "pipeline: {hmstitcher: {properties: {high-bit-depth: auto}}}"),
            1,
            50,
            true) != 80000000)
      throw std::runtime_error("Missing nested/native offset keys did not reach the top-level frame offset");
    const YAML::Node conflicting_offsets = YAML::Load(
        "game: {stitching: {frame_offsets: {left: 99}}}\n"
        "stitching: {frame_offsets: {left: 4}}");
    if (ExperimentCameraOffsetNs(conflicting_offsets, 0, 50, true, true) != 80000000)
      throw std::runtime_error("Direct HockeyMON normalization did not preserve its top-level offset");
    if (ExperimentCameraOffsetNs(conflicting_offsets, 0, 50, true) != 1980000000)
      throw std::runtime_error("The native envelope fallback changed its nested offset precedence");
    bool rejected_uri = false;
    try {
      ExperimentLaunchCameraFiles(
          YAML::Load("pipeline: {source0: {uri-list: [https://example.com/video]}}"), launch_config["game"], 0);
    } catch (const std::invalid_argument&) {
      rejected_uri = true;
    }
    if (!rejected_uri)
      throw std::runtime_error("A non-local recorded camera URI was accepted");
    rejected_uri = false;
    try {
      ExperimentLaunchCameraFiles(
          YAML::Load("pipeline: {source0: {uri-list: [file://example.com/share/video.mp4]}}"),
          launch_config["game"],
          0);
    } catch (const std::invalid_argument&) {
      rejected_uri = true;
    }
    if (!rejected_uri)
      throw std::runtime_error("A non-local file URI authority was accepted");
    QTemporaryDir uri_directory;
    if (!uri_directory.isValid())
      return 18;
    auto touch = [&](const QString& name) {
      const QString path = uri_directory.filePath(name);
      QFile file(path);
      if (!file.open(QIODevice::WriteOnly))
        throw std::runtime_error("Could not create URI fixture");
      file.write("video");
      return path;
    };
    auto launch_uri = [&](const QString& uri) {
      YAML::Node document;
      document["pipeline"]["source0"]["uri-list"].push_back(uri.toStdString());
      return ExperimentLaunchCameraFiles(document, YAML::Node(), 0);
    };
    const QString literal_percent = touch("literal%20name.mp4"), decoded_space = touch("space name.mp4");
    if (launch_uri("file://" + literal_percent) != std::vector<std::string>{literal_percent.toStdString()})
      throw std::runtime_error("A raw native percent escape was decoded");
    QString encoded_space_uri = "file://" + decoded_space;
    encoded_space_uri.replace(' ', "%20");
    if (launch_uri(encoded_space_uri) != std::vector<std::string>{decoded_space.toStdString()})
      throw std::runtime_error("An encoded space was not decoded");
    const QString literal_space = touch("literal name.mp4");
    QString both_space_uri = "file://" + literal_space;
    both_space_uri.replace(' ', "%20");
    if (launch_uri(both_space_uri) != std::vector<std::string>{literal_percent.toStdString()})
      throw std::runtime_error("A raw native path lost to an encoded fallback");
    const QString raw_hash = touch("hash#name.mp4"), raw_question = touch("question?name.mp4"),
                  raw_invalid = touch("bad%zzname.mp4");
    for (const QString& path : {raw_hash, raw_question, raw_invalid})
      if (launch_uri("file://" + path) != std::vector<std::string>{path.toStdString()})
        throw std::runtime_error("A raw native special character was truncated or rejected");
    QString encoded_hash = "file://" + raw_hash, encoded_question = "file://" + raw_question;
    encoded_hash.replace('#', "%23");
    encoded_question.replace('?', "%3F");
    if (launch_uri(encoded_hash) != std::vector<std::string>{raw_hash.toStdString()} ||
        launch_uri(encoded_question) != std::vector<std::string>{raw_question.toStdString()})
      throw std::runtime_error("An encoded hash or question mark was not decoded");
    const QString truncated_hash = touch("truncated-hash"), truncated_question = touch("truncated-question");
    const QString missing_hash = truncated_hash + "#chapter.mp4",
                  missing_question = truncated_question + "?chapter.mp4";
    for (const QString& path : {missing_hash, missing_question})
      if (launch_uri("file://" + path) != std::vector<std::string>{path.toStdString()})
        throw std::runtime_error("A missing raw path selected a fragment/query-truncated file");
    rejected_uri = false;
    try {
      launch_uri("file://localhost" + missing_hash);
    } catch (const std::invalid_argument&) {
      rejected_uri = true;
    }
    if (!rejected_uri)
      throw std::runtime_error("A localhost URI selected a fragment-truncated file");
    const QString semicolon = touch("semi;name.mp4");
    if (launch_uri("file://" + semicolon) != std::vector<std::string>{semicolon.toStdString()})
      throw std::runtime_error("An escaped semicolon was not decoded to its literal chapter");
    QString encoded_semicolon = "file://" + semicolon;
    encoded_semicolon.replace(';', "%3B");
    if (ExperimentCameraUri(semicolon.toStdString()) != encoded_semicolon.toStdString())
      throw std::runtime_error("An escaped semicolon was not preserved through playlist encoding");
    const QString localhost = touch("localhost.mp4");
    if (launch_uri("file://localhost" + localhost) != std::vector<std::string>{localhost.toStdString()})
      throw std::runtime_error("A localhost launch URI was not resolved");
    const QString previous_directory = QDir::currentPath();
    if (!QDir::setCurrent(uri_directory.path()))
      throw std::runtime_error("Could not enter URI fixture directory");
    QFile authority_path("localhost" + localhost);
    if (!QDir().mkpath(QFileInfo(authority_path).path()))
      throw std::runtime_error("Could not create authority-prefixed fixture directory");
    if (!authority_path.open(QIODevice::WriteOnly))
      throw std::runtime_error("Could not create authority-prefixed raw fixture");
    authority_path.write("unrelated");
    authority_path.close();
    QDir::setCurrent(previous_directory);
    if (launch_uri("file://localhost" + localhost) != std::vector<std::string>{localhost.toStdString()})
      throw std::runtime_error("A localhost authority-prefixed raw path replaced the decoded file");
    if (!QFile::remove(localhost) ||
        launch_uri("file://localhost" + localhost) != std::vector<std::string>{localhost.toStdString()})
      throw std::runtime_error("A missing localhost target fell back to an authority-prefixed raw path");

    auto generation = hm::stitching::stitched_output_generation_id("historical-hugin\n", 2.5, 4000, 2000);
    if (!generation.ok())
      throw std::runtime_error(generation.status().ToString());
    auto rotation = hm::stitching::stitched_output_generation_rotation(*generation, "historical-hugin\n");
    if (!rotation.ok() || *rotation != 2.5 ||
        hm::stitching::stitched_output_generation_rotation(*generation, "different-hugin\n").ok())
      throw std::runtime_error("The selected generation did not retain and validate its exact rotation");
    if (!ValidateExperimentStitchingGeneration(*generation, "historical-hugin\n", 2.5, 4000, 2000).ok())
      throw std::runtime_error("The exact historical stitching generation was rejected");
    auto legacy_generation = hm::stitching::stitched_output_generation_id("historical-hugin\n", 2.5);
    if (!legacy_generation.ok() ||
        !ValidateExperimentStitchingGeneration(*legacy_generation, "historical-hugin\n", 2.5, 4000, 2000).ok())
      throw std::runtime_error("A legacy historical stitching generation was rejected");
    if (ValidateExperimentStitchingGeneration(*generation, "different-hugin\n", 2.5, 4000, 2000).ok() ||
        ValidateExperimentStitchingGeneration(*generation, "historical-hugin\n", 0, 4000, 2000).ok() ||
        ValidateExperimentStitchingGeneration("", "historical-hugin\n", 2.5, 4000, 2000).ok())
      throw std::runtime_error("A mismatched historical stitching generation was accepted");

    QTemporaryDir directory;
    if (!directory.isValid())
      return 16;
    const QString path = directory.filePath("game_telemetry-1.db");
    QFile empty(path);
    if (!empty.open(QIODevice::WriteOnly))
      return 17;
    empty.close();
    hm::recording::Database db(path.toStdString(), true);
    db.Exec(hm::recording::Schema());
    hm::recording::Statement run(
        db.get(),
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "VALUES('run-one','game','now','hstream','{}','{}',1)");
    run.Execute();
    const std::string launch = "schema: hstream-run-configuration-v1\nresolved: {game: {videos: {}}}\n";
    hm::recording::Statement event(
        db.get(),
        "INSERT INTO config_events(run_id,event_id,sample_boundary,kind,key,value,artifact_name,artifact_contents) "
        "VALUES('run-one',1,1,'run-configuration','startup','hstream-run-configuration-v1','run-config.yaml',?)");
    event.Bind(1, launch);
    event.Execute();
    hm::recording::Statement direct_run(
        db.get(),
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "VALUES('run-direct','game','now','hm','{}','{}',1)");
    direct_run.Execute();
    const std::string direct_launch =
        "source_video_paths: [actual-left.mp4, actual-right.mp4]\n"
        "stitching: {frame_offsets: {left: 2.5, right: 0}, post_stitch_rotate_degrees: 5}\n"
        "rink: {camera: {fixed_edge_rotation_angle: [12.5, 35]}}\n"
        "game: {videos: {left: [direct-left.mp4], right: [direct-right.mp4]}}\n";
    hm::recording::Statement direct_event(
        db.get(),
        "INSERT INTO config_events(run_id,event_id,sample_boundary,kind,key,value,artifact_name,artifact_contents) "
        "VALUES('run-direct',1,1,'run-configuration','startup','','run-config.yaml',?)");
    direct_event.Bind(1, direct_launch);
    direct_event.Execute();
    hm::recording::Statement direct_geometry(
        db.get(),
        "INSERT INTO geometries(run_id,geometry_id,width,height,coordinate_space,revision,mask_to_tracking) "
        "VALUES('run-direct',1,640,360,'original_stitched_pixels',?,'[[1,0,0],[0,1,0]]')");
    direct_geometry.Bind(1, std::string(64, 'a'));
    direct_geometry.Execute();
    hm::recording::Statement later_geometry(
        db.get(),
        "INSERT INTO geometries(run_id,geometry_id,width,height,coordinate_space,revision,mask_to_tracking) "
        "VALUES('run-direct',2,640,360,'original_stitched_pixels',?,'[[1,0,0],[0,1,0]]')");
    later_geometry.Bind(
        1, "{\"stitching\":{\"post_stitch_rotate_degrees\":30,\"stitched_geometry_revision\":\"later\"}}");
    later_geometry.Execute();
    hm::recording::Statement direct_frames(
        db.get(),
        "INSERT INTO frames(run_id,sample_id,source_id,source_frame,decoded_source_id,decoded_sequence,pts_ns,ntp_ns,"
        "seek_epoch,reset_epoch,geometry_id,detection_count,track_count) VALUES "
        "('run-direct',1,0,0,NULL,NULL,0,NULL,0,0,1,0,0),"
        "('run-direct',2,0,1,NULL,NULL,1000000000,NULL,0,0,1,0,0),"
        "('run-direct',5,0,4,NULL,NULL,4000000000,NULL,0,0,2,0,0),"
        "('run-direct',6,0,5,NULL,NULL,5000000000,NULL,0,0,2,0,0)");
    direct_frames.Execute();
    hm::recording::Statement direct_cameras(
        db.get(),
        "INSERT INTO cameras(run_id,sample_id,role,left,top,width,height) VALUES "
        "('run-direct',1,'fast',5,10,50,25),('run-direct',1,'program',10,20,100,50)");
    direct_cameras.Execute();
    hm::recording::Statement direct_tracks(
        db.get(),
        "INSERT INTO tracks(run_id,sample_id,ordinal,tracking_id,left,top,width,height,score,class_id,attributes_json) "
        "VALUES('run-direct',1,0,'17',1,2,30,40,0.9,0,'{}')");
    direct_tracks.Execute();
    hm::playtracker_replay::PrepareOptions recording;
    recording.manifest_path = path.toStdString();
    recording.run_id = "run-one";
    const auto archived = CameraExperimentRecordingRunConfiguration(recording);
    bool native_format = false;
    if (!archived || *archived != launch || !ExperimentLaunchConfiguration(*archived, &native_format)["game"].IsMap() ||
        !native_format)
      throw std::runtime_error("The selected run's launch configuration was not retained");
    recording.run_id = "run-direct";
    const auto direct = CameraExperimentRecordingRunConfiguration(recording);
    bool direct_format = true;
    if (!direct)
      throw std::runtime_error("The direct HockeyMON launch event is missing");
    const auto direct_resolved = ExperimentLaunchConfiguration(*direct, &direct_format);
    if (direct_format ||
        ExperimentDirectHockeyMonCameraFiles(direct_resolved, direct_resolved["game"], 0, "") !=
            std::vector<std::string>{"actual-left.mp4"} ||
        ExperimentDirectHockeyMonCameraFiles(direct_resolved, direct_resolved["game"], 1, "") !=
            std::vector<std::string>{"actual-right.mp4"} ||
        ExperimentCameraOffsetNs(direct_resolved, 0, 50, true) != 50000000)
      throw std::runtime_error("A direct HockeyMON launch configuration was rejected");
    const YAML::Node partitioned = YAML::Load(
        "source_video_paths: [left-1.mp4, left-2.mp4, right-1.mp4]\n"
        "game: {videos: {left: [left-1.mp4, left-2.mp4], right: [right-1.mp4]}}");
    if (ExperimentDirectHockeyMonCameraFiles(partitioned, partitioned["game"], 0, "") !=
            std::vector<std::string>{"left-1.mp4", "left-2.mp4"} ||
        ExperimentDirectHockeyMonCameraFiles(partitioned, partitioned["game"], 1, "") !=
            std::vector<std::string>{"right-1.mp4"})
      throw std::runtime_error("A matching direct chapter partition was rejected");
    bool ambiguous_partition = false;
    try {
      ExperimentDirectHockeyMonCameraFiles(
          partitioned, YAML::Load("videos: {left: [stale-left.mp4], right: [stale-right.mp4]}"), 0, "");
    } catch (const std::invalid_argument&) {
      ambiguous_partition = true;
    }
    if (!ambiguous_partition)
      throw std::runtime_error("A stale direct chapter partition was accepted");
    if (ExperimentStitchingGenerationRequired(direct_format, true, true, ""))
      throw std::runtime_error("Direct HockeyMON replay lost its selected-game calibration fallback");
    recording.recompute = false;
    recording.prepare_overlays = true;
    recording.start_seconds = 0;
    recording.duration_seconds = 0.5;
    const auto direct_session = hm::playtracker_replay::ReplaySession::Prepare(recording);
    if (!direct_session.ok())
      throw std::runtime_error(direct_session.status().ToString());
    const auto& direct_frame = (*direct_session)->original().front();
    if ((*direct_session)->original().size() != 1 || !direct_frame.follower || direct_frame.follower->left != 10 ||
        direct_frame.follower->top != 20 || direct_frame.follower->right != 110 ||
        direct_frame.follower->bottom != 70 || !direct_frame.overlays ||
        direct_frame.overlays->player_rects.size() != 1)
      throw std::runtime_error("Recorded-only replay did not use archived camera and track rows");
    // The tracks table stores left/top/width/height; the overlay carries
    // left/top/right/bottom. A row of 1,2,30,40 is the only thing holding
    // that conversion, and getting it wrong misplaces and resizes every
    // recorded player box without failing anything else.
    const auto& player = direct_frame.overlays->player_rects.front().rect;
    if (player.left != 1.0F || player.top != 2.0F || player.width != 30.0F || player.height != 40.0F)
      throw std::runtime_error("Recorded-only replay mis-converted an archived track rectangle");
    if (direct_frame.edge_rotation_left != 12.5F || direct_frame.edge_rotation_right != 35.0F)
      throw std::runtime_error("Recorded-only replay lost its archived fixed-edge camera rotation");
    const std::string native_fallback_launch =
        "schema: hstream-run-configuration-v1\n"
        "resolved:\n"
        "  game: {videos: {left: [direct-left.mp4], right: [direct-right.mp4]}}\n"
        "  stitching: {mapping_backend: nona}\n"
        "  rink: {camera: {fixed_edge_rotation_angle: null}}\n"
        "  pipeline: {ds-playtracker: {fixed-edge-rotation-angle-left: 17, fixed-edge-rotation-angle-right: 29}}\n"
        "input-layers: {baseline: {rink: {camera: {fixed_edge_rotation_angle: [8, 12]}}}}\n"
        "launch: {stage-index: 0, gpu-override: 0, ui-preview: false, start-time-ns: 0}\n";
    hm::recording::Statement native_fallback_event(
        db.get(),
        "UPDATE config_events SET artifact_contents=? WHERE run_id='run-direct' AND kind='run-configuration'");
    native_fallback_event.Bind(1, native_fallback_launch);
    native_fallback_event.Execute();
    const auto native_fallback_session = hm::playtracker_replay::ReplaySession::Prepare(recording);
    if (!native_fallback_session.ok())
      throw std::runtime_error("Native override fallback: " + native_fallback_session.status().ToString());
    const auto& native_fallback_frame = (*native_fallback_session)->original().front();
    if (native_fallback_frame.edge_rotation_left != 17.0F || native_fallback_frame.edge_rotation_right != 29.0F)
      throw std::runtime_error("Recorded-only replay lost the resolved native fixed-edge angles");
    YAML::Node inherited_launch = YAML::Load(native_fallback_launch);
    inherited_launch["resolved"]["pipeline"].remove("ds-playtracker");
    hm::recording::Statement inherited_event(
        db.get(),
        "UPDATE config_events SET artifact_contents=? WHERE run_id='run-direct' AND kind='run-configuration'");
    inherited_event.Bind(1, YAML::Dump(inherited_launch));
    inherited_event.Execute();
    const auto inherited_session = hm::playtracker_replay::ReplaySession::Prepare(recording);
    if (!inherited_session.ok())
      throw std::runtime_error("Baseline inherited fallback: " + inherited_session.status().ToString());
    const auto& inherited_frame = (*inherited_session)->original().front();
    if (inherited_frame.edge_rotation_left != 8.0F || inherited_frame.edge_rotation_right != 12.0F)
      throw std::runtime_error("Recorded-only replay lost baseline inherited fixed-edge angles");
    // Shaped like the archive program/ProgramRunConfiguration writes: the
    // same schema, layers named defaults/user/game/launch, and angles that
    // resolve on their own. Built from the inherited envelope instead, whose
    // only angle is a null the renamed baseline no longer supplies, both
    // checks below would hold because nothing resolved rather than because
    // the envelope was recognised as AMD.
    YAML::Node amd_launch = YAML::Load(native_fallback_launch);
    amd_launch["resolved"]["rink"]["camera"]["fixed_edge_rotation_angle"] = 10;
    amd_launch["input-layers"]["defaults"] = amd_launch["input-layers"]["baseline"];
    amd_launch["input-layers"].remove("baseline");
    bool rejected_amd = false;
    try {
      ExperimentLaunchConfiguration(YAML::Dump(amd_launch));
    } catch (const std::invalid_argument&) {
      rejected_amd = true;
    }
    if (!rejected_amd)
      throw std::runtime_error("An AMD launch envelope was accepted as a materialized NVIDIA envelope");
    hm::recording::Statement amd_event(
        db.get(),
        "UPDATE config_events SET artifact_contents=? WHERE run_id='run-direct' AND kind='run-configuration'");
    amd_event.Bind(1, YAML::Dump(amd_launch));
    amd_event.Execute();
    if (hm::playtracker_replay::ReplaySession::Prepare(recording).ok())
      throw std::runtime_error("Recorded-only replay accepted an AMD launch envelope");
    hm::recording::Statement direct_restore_event(
        db.get(),
        "UPDATE config_events SET artifact_contents=? WHERE run_id='run-direct' AND kind='run-configuration'");
    direct_restore_event.Bind(1, direct_launch);
    direct_restore_event.Execute();
    db.Exec(
        "INSERT INTO frames(run_id,sample_id,source_id,source_frame,decoded_source_id,decoded_sequence,pts_ns,ntp_ns,"
        "seek_epoch,reset_epoch,geometry_id,detection_count,track_count) VALUES "
        "('run-direct',3,0,2,NULL,NULL,2000000000,NULL,0,0,1,0,0),"
        "('run-direct',4,0,3,NULL,NULL,3000000000,NULL,0,0,1,0,0)");
    db.Exec(
        "INSERT INTO config_events(run_id,event_id,sample_boundary,kind,key,value,artifact_name,artifact_contents) VALUES "
        "('run-direct',100,2,'property','fixed-edge-rotation-angle-left','41','',''),"
        "('run-direct',101,3,'camera-policy','snapshot',"
        "'{\"camera\":{\"fixed_edge_rotation_angle\":[22,28]}}','','')");
    recording.duration_seconds = 2.5;
    const auto changed_angles_session = hm::playtracker_replay::ReplaySession::Prepare(recording);
    if (!changed_angles_session.ok())
      throw std::runtime_error(changed_angles_session.status().ToString());
    const auto& changed_angles = (*changed_angles_session)->original();
    if (changed_angles.size() != 3 || changed_angles[0].edge_rotation_left != 12.5F ||
        changed_angles[0].edge_rotation_right != 35.0F || changed_angles[1].edge_rotation_left != 41.0F ||
        changed_angles[1].edge_rotation_right != 35.0F || changed_angles[2].edge_rotation_left != 22.0F ||
        changed_angles[2].edge_rotation_right != 28.0F)
      throw std::runtime_error("Recorded-only replay did not apply archived angle events at their frame boundaries");
    recording.start_seconds = 4;
    recording.duration_seconds = 0.5;
    const auto rotated_session = hm::playtracker_replay::ReplaySession::Prepare(recording);
    if (!rotated_session.ok())
      throw std::runtime_error(rotated_session.status().ToString());
    if (!(*rotated_session)->post_stitch_rotation() || *(*rotated_session)->post_stitch_rotation() != 30)
      throw std::runtime_error("The selected direct geometry lost its archived post-stitch rotation");
    recording.start_seconds = 0;
    recording.duration_seconds = 2.5;
    YAML::Node leveled_launch = YAML::Load(direct_launch);
    leveled_launch["stitching"]["mapping_backend"] = "nona";
    leveled_launch["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Load("[0, -5, 2]");
    for (const std::string& mode : {std::string("nona"), std::string("null"), std::string("omitted")}) {
      YAML::Node candidate = YAML::Clone(leveled_launch);
      if (mode == "null")
        candidate["stitching"]["mapping_backend"] = YAML::Node(YAML::NodeType::Null);
      else if (mode == "omitted")
        candidate["stitching"].remove("mapping_backend");
      hm::recording::Statement leveled_event(
          db.get(),
          "UPDATE config_events SET artifact_contents=? WHERE run_id='run-direct' AND kind='run-configuration'");
      leveled_event.Bind(1, YAML::Dump(candidate));
      leveled_event.Execute();
      const auto leveled_session = hm::playtracker_replay::ReplaySession::Prepare(recording);
      if (!leveled_session.ok())
        throw std::runtime_error(leveled_session.status().ToString());
      for (const auto& frame : (*leveled_session)->original())
        if (frame.edge_rotation_left != 0.0F || frame.edge_rotation_right != 0.0F)
          throw std::runtime_error("Recorded-only replay applied fixed-edge correction after NONA leveling");
    }
    if (!(*direct_session)->output_generation().empty() ||
        ExperimentStitchingGenerationRequired(direct_format, true, true, (*direct_session)->output_generation()))
      throw std::runtime_error("A direct HockeyMON geometry revision was treated as a native output generation");
    if (!ExperimentStitchingGenerationRequired(native_format, true, true, "") ||
        !ExperimentStitchingGenerationRequired(false, true, false, "") ||
        ExperimentStitchingGenerationRequired(false, false, false, ""))
      throw std::runtime_error("Native or legacy launch generation policy changed");
    for (const std::string& invalid :
         {std::string("schema: hstream-run-configuration-v1\nresolved: []\n"),
          std::string("schema: hstream-run-configuration-v2\nresolved: {game: {}}\n"),
          std::string("resolved: {game: {}}\n")}) {
      bool rejected = false;
      try {
        ExperimentLaunchConfiguration(invalid);
      } catch (const std::invalid_argument&) {
        rejected = true;
      }
      if (!rejected)
        throw std::runtime_error("A malformed or unsupported launch configuration was accepted");
    }
    hm::recording::Statement effective_fallback(
        db.get(), "UPDATE runs SET effective_config=? WHERE run_id='run-direct'");
    effective_fallback.Bind(1, direct_launch);
    effective_fallback.Execute();
    hm::recording::Statement oversized_event(
        db.get(),
        "UPDATE config_events SET artifact_contents=? WHERE run_id='run-direct' AND kind='run-configuration'");
    oversized_event.Bind(1, std::string(16 * 1024 * 1024 + 1, 'x'));
    oversized_event.Execute();
    bool rejected_oversized_launch = false;
    try {
      CameraExperimentRecordingRunConfiguration(recording);
    } catch (const std::invalid_argument&) {
      rejected_oversized_launch = true;
    }
    if (!rejected_oversized_launch)
      throw std::runtime_error("An oversized launch event silently fell back to current configuration");
    if (hm::playtracker_replay::ReplaySession::Prepare(recording).ok())
      throw std::runtime_error("Recorded-only replay used effective config after an oversized launch event");
    std::string multibyte_padding = "\xC3\xA9";
    for (int i = 0; i < 23; ++i)
      multibyte_padding += multibyte_padding;
    const std::string multibyte_launch = direct_launch + "#" + multibyte_padding;
    oversized_event.Bind(1, multibyte_launch);
    oversized_event.Execute();
    rejected_oversized_launch = false;
    try {
      CameraExperimentRecordingRunConfiguration(recording);
    } catch (const std::invalid_argument&) {
      rejected_oversized_launch = true;
    }
    if (!rejected_oversized_launch)
      throw std::runtime_error("A multibyte launch event bypassed the byte-size limit");
    if (hm::playtracker_replay::ReplaySession::Prepare(recording).ok())
      throw std::runtime_error("Recorded-only replay accepted a multibyte oversized launch event");
    effective_fallback.Bind(1, "{}");
    effective_fallback.Execute();
    db.Exec("DELETE FROM config_events WHERE run_id='run-direct'");
    if (hm::playtracker_replay::ReplaySession::Prepare(recording).ok())
      throw std::runtime_error("Recorded-only replay accepted missing fixed-edge rotation provenance");
    recording.run_id = "run-two";
    if (CameraExperimentRecordingRunConfiguration(recording))
      throw std::runtime_error("Launch configuration leaked across native run IDs");
    recording.manifest_path = directory.filePath("hstream_telemetry.json").toStdString();
    if (CameraExperimentRecordingRunConfiguration(recording))
      throw std::runtime_error("A legacy manifest produced a SQLite launch configuration");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 10;
  }
}
