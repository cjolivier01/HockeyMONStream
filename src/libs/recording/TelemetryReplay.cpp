#include "hstream/src/libs/recording/TelemetryReplay.h"

#include <sys/stat.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <regex>
#include <sstream>
#include <stdexcept>

#include "hstream/src/libs/media/StereoFramePlan.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/recording/PublishedRecordings.h"

namespace hm::recording {
namespace {
void Require(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error("Telemetry replay: " + message);
}
YAML::Node At(const YAML::Node& node, const std::string& path) {
  YAML::Node value = node;
  std::istringstream parts(path);
  std::string part;
  while (std::getline(parts, part, '.')) {
    if (!value.IsMap())
      return YAML::Node(YAML::NodeType::Undefined);
    const auto child = static_cast<const YAML::Node&>(value)[part];
    if (!child.IsDefined())
      return YAML::Node(YAML::NodeType::Undefined);
    value.reset(child);
  }
  return value;
}
void Same(const YAML::Node& recorded, const YAML::Node& current, const std::string& path, bool required = false) {
  const auto before = At(recorded, path), after = At(current, path);
  Require(
      !required || (before.IsDefined() && !before.IsNull() && after.IsDefined() && !after.IsNull()),
      "missing recorded/current " + path);
  Require(YAML::Dump(before) == YAML::Dump(after), "recorded " + path + " differs from this run");
}
uint64_t Origin(const YAML::Node& archive) {
  if (const auto origin = At(archive, "launch.start-time-ns"); origin.IsDefined())
    return origin.as<uint64_t>();
  if (const auto origin = At(archive, "launch.first-sample-time-ns"); origin.IsDefined())
    return origin.as<uint64_t>();
  // Legacy UI archives carry both a saved playback start and the exact command.
  // Only an explicitly recorded zero start is unambiguous without a time parser.
  const auto start = At(archive, "game-at-launch.hstream_ui.playback_start_time");
  const auto args = At(archive, "game-at-launch.hstream_ui.job.arguments");
  if (start.IsScalar() && args.IsSequence()) {
    const auto text = start.as<std::string>();
    if (text == "0" || text == "00:00:00" || text == "00:00")
      for (const auto& arg : args)
        if (arg.as<std::string>() == "--start-time=" + text)
          return 0;
  }
  throw std::runtime_error("Telemetry replay: recording has no unambiguous playback origin; capture a new recording");
}
std::string ArchivedFile(const YAML::Node& archive, const std::string& path) {
  for (const auto& file : archive["referenced-files"])
    if (file["path"].as<std::string>("") == path && file["status"].as<std::string>("") == "captured")
      return file["contents"].as<std::string>();
  std::string result;
  for (const auto& file : archive["referenced-files"])
    if (file["status"].as<std::string>("") == "captured" &&
        std::filesystem::path(file["path"].as<std::string>("")).filename() == std::filesystem::path(path).filename()) {
      Require(result.empty(), "ambiguous archived configuration: " + path);
      result = file["contents"].as<std::string>();
    }
  return result;
}
uint64_t FrameAtOrAfter(uint64_t ns, int n, int d) {
  const auto numerator = static_cast<unsigned __int128>(ns) * n;
  const uint64_t denominator = uint64_t(d) * 1000000000;
  const auto frame = (numerator + denominator - 1) / denominator;
  Require(frame <= uint64_t(INT64_MAX), "source clock exceeds supported range");
  return static_cast<uint64_t>(frame);
}
YAML::Node SourceIdentity(const std::filesystem::path& file) {
  struct stat st{};
  Require(::stat(file.c_str(), &st) == 0 && S_ISREG(st.st_mode), "camera recording is unavailable: " + file.string());
  YAML::Node result;
  result["path"] = std::filesystem::canonical(file).string();
  result["size"] = st.st_size;
  result["mtime_ns"] = int64_t(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
  result["ctime_ns"] = int64_t(st.st_ctim.tv_sec) * 1000000000 + st.st_ctim.tv_nsec;
  return result;
}
} // namespace

absl::StatusOr<YAML::Node> SnapshotReplaySources(const YAML::Node& config, const std::filesystem::path& game) {
  try {
    YAML::Node result(YAML::NodeType::Map);
    for (const auto* role : {"left", "right"}) {
      const auto videos = At(config, std::string("game.videos.") + role);
      Require(videos.IsSequence() && videos.size(), "missing resolved camera playlist");
      for (const auto& video : videos)
        result[role].push_back(SourceIdentity(game / video.as<std::string>()));
    }
    return result;
  } catch (const std::exception& error) {
    return absl::FailedPreconditionError(error.what());
  }
}

absl::StatusOr<ReplaySelection> ReadReplaySelection(const YAML::Node& config) {
  try {
    const auto node = config["telemetry"]["reuse"];
    const auto mode = node["mode"].as<std::string>();
    Require(mode == "off" || mode == "detections" || mode == "tracks", "unknown reuse mode: " + mode);
    ReplaySelection result{
        mode == "off"              ? ReplayMode::kOff
            : mode == "detections" ? ReplayMode::kDetections
                                   : ReplayMode::kTracks,
        node["database"].as<std::string>(),
        node["run_id"].as<std::string>()};
    // A saved Latest preset defers both fields until Program opens replay.
    // Calibration also reads the preset, but never needs to select a recording.
    Require(
        result.mode == ReplayMode::kOff || !result.database.empty() || result.run_id.empty(),
        "select a historical database");
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

struct TelemetryReplay::Impl {
  explicit Impl(const ReplayRequest& request)
      : request(request), db((request.game / request.selection.database).string()) {}
  ReplayRequest request;
  Database db;
  std::mutex mutex;
  std::string run, mask, generation;
  int component = 0;
  std::vector<std::string> labels;
  YAML::Node detector_config;
  uint64_t detector_origin = 0, detector_phase = 0;
  uint64_t origin = 0, first_pts = 0, last_pts = 0, count = 0, interval = 0, offset = 0;
  uint32_t width = 0, height = 0;
  int fps_n = 0, fps_d = 0;
  std::optional<uint64_t> end_pts;
  int source_n[2]{}, source_d[2]{};
  double left_offset_frames = 0;
  std::unique_ptr<Statement> frame, detections, tracks;
  std::optional<std::pair<uint64_t, ReplaySample>> cached;
  // The planned Program frame of each recorded frame, by its number. Empty until PlanCamera.
  std::vector<std::optional<ReplayCamera>> plan;

  uint64_t FrameAt(uint64_t ns, int n, int d) const {
    if (int64_t(source_n[0]) * source_d[1] != int64_t(source_n[1]) * source_d[0]) {
      // Mixed-rate pairing starts its rational clock at the first native frame
      // after trim, then advances by an integer stride on each camera.
      return FrameAtOrAfter(ns, n, d);
    }
    // Equal-rate pairing retains fractional synchronization. Use the exact
    // source planner: rounding the synchronized timestamp alone can select the
    // adjacent frame at a sub-frame seek or clip boundary.
    const auto plan = hm::media::PlanStereoFrames(double(ns) / 1000000000, left_offset_frames, 0, n, d);
    Require(plan.ok(), plan.status().ToString());
    return plan->left_frame;
  }

  void Open(bool latest) {
    db.Validate();
    db.Exec("BEGIN");
    Statement runs(
        db.get(),
        "SELECT run_id,sample_count,strftime('%s',started_utc),producer,game_id FROM runs "
        "WHERE completed=1 AND (?='' OR run_id=?)");
    // Latest still has to be a singleton in the transaction that reads the frames.
    runs.Bind(1, latest ? std::string() : request.selection.run_id);
    runs.Bind(2, request.selection.run_id);
    Require(runs.Next(), "database has no completed matching run");
    run = runs.Text(0);
    if (latest)
      Require(run == request.selection.run_id && runs.Text(4) == request.game_id, "the latest recording changed");
    count = runs.Int(1);
    const auto seconds = runs.Int(2);
    const auto started_ns = seconds > 0 && seconds <= INT64_MAX / 1000000000 ? seconds * 1000000000 : 0;
    Require(runs.Text(3) == "hstream", "recording was not captured by the native pipeline");
    Require(count > 0 && !runs.Next(), "select exactly one nonempty completed run");
    Statement config(
        db.get(),
        "SELECT artifact_contents FROM config_events WHERE run_id=? AND kind='run-configuration' AND length(artifact_contents)<=16777216 ORDER BY event_id");
    config.Bind(1, run);
    Require(config.Next(), "recording has no archived launch configuration");
    const auto archive = YAML::Load(config.Text(0));
    Require(!config.Next(), "recording has ambiguous launch configurations");
    const auto recorded = archive["resolved"];
    const auto sources = SnapshotReplaySources(request.configuration, request.game);
    Require(sources.ok(), sources.status().ToString());
    if (archive["source-files"].IsDefined()) {
      Require(YAML::Dump(archive["source-files"]) == YAML::Dump(*sources), "camera recordings changed since capture");
    } else {
      // Older telemetry has no file pins. Accept it only while the original
      // paths still resolve to these exact files and neither was changed after
      // capture. A relocated or touched legacy input needs a new recording.
      const auto original =
          At(recorded, "pipeline.ds-playtracker.private-properties.rink-camera-game-directory").as<std::string>("");
      Require(!original.empty() && started_ns > 0, "recording lacks camera-file provenance; capture new telemetry");
      const auto prior = SnapshotReplaySources(recorded, original);
      Require(
          prior.ok() && YAML::Dump(*prior) == YAML::Dump(*sources),
          "original camera recordings are unavailable or replaced");
      for (const auto& camera : *sources)
        for (const auto& file : camera.second)
          Require(
              file["mtime_ns"].as<int64_t>() < started_ns && file["ctime_ns"].as<int64_t>() < started_ns,
              "legacy camera files changed after capture; capture new telemetry");
      for (const auto* role : {"left", "right"})
        for (const auto& video : recorded["game"]["videos"][role]) {
          auto path = (std::filesystem::path(original) / video.as<std::string>()).lexically_normal();
          while (!path.empty() && path != path.root_path()) {
            struct stat st{};
            Require(::lstat(path.c_str(), &st) == 0, "original recording path is unavailable");
            if (S_ISLNK(st.st_mode))
              Require(st.st_ctim.tv_sec < seconds, "legacy camera link changed after capture; capture new telemetry");
            path = path.parent_path();
          }
        }
    }
    origin = Origin(archive);
    detector_origin = At(archive, "launch.detector-origin-time-ns").as<uint64_t>(origin);
    generation = At(recorded, "rink.stitched_output_generation").as<std::string>("");
    Require(!generation.empty(), "recording has no stitching generation");
    for (const auto* key :
         {"rink.stitched_output_generation",
          "pipeline.hmstitcher.left-frame-offset-ns",
          "pipeline.hmstitcher.right-frame-offset-ns"})
      Same(recorded, request.configuration, key, true);
    for (const auto* key :
         {"stitching.input_start_times", "stitching.input_cameras", "stitching.post_stitch_rotate_degrees"})
      Same(recorded, request.configuration, key);
    for (int camera = 0; camera < 2; ++camera) {
      const auto path = "pipeline.source" + std::to_string(camera);
      source_n[camera] = At(recorded, path + ".camera-fps-n").as<int>(0);
      source_d[camera] = At(recorded, path + ".camera-fps-d").as<int>(0);
    }
    const auto left_ns = At(recorded, "pipeline.hmstitcher.left-frame-offset-ns").as<uint64_t>();
    auto offset = At(recorded, "game.stitching.frame_offsets.left");
    if (!offset.IsDefined() || offset.IsNull())
      offset = At(recorded, "stitching.frame_offsets.left");
    Require(
        !left_ns || (offset.IsScalar() && source_n[0] > 0 && source_d[0] > 0 && source_n[1] > 0 && source_d[1] > 0),
        "recording lacks the source clock needed for fractional synchronization");
    if (offset.IsScalar())
      left_offset_frames = offset.as<double>();
    if (request.selection.mode == ReplayMode::kTracks)
      Same(recorded, request.configuration, "ice_boundaries", true);
    // The selected class vocabulary must retain its recorded meaning even though
    // the model itself is not loaded. Text configuration is archived separately.
    const auto detector_path = At(recorded, "pipeline.primary-gie.config-file").as<std::string>();
    auto detector_text = ArchivedFile(archive, detector_path);
    Require(
        !detector_text.empty() || archive["observation-detector"].IsMap(),
        "recording lacks the detector's archived class configuration");
    const auto detector = archive["observation-detector"].IsDefined() ? YAML::Clone(archive["observation-detector"])
                                                                      : YAML::Load(detector_text);
    detector_config = YAML::Clone(detector);
    component = detector["property"]["gie-unique-id"].as<int>();
    Require(component > 0, "invalid archived detector component ID");
    const auto detector_interval = At(recorded, "pipeline.primary-gie.interval");
    interval = detector_interval.IsDefined() ? detector_interval.as<uint64_t>()
                                             : detector["property"]["interval"].as<uint64_t>(0);
    Require(interval < UINT32_MAX, "invalid detector interval");
    const auto label_path = detector["property"]["labelfile-path"].as<std::string>("");
    const auto label_text = label_path.empty() ? std::string() : ArchivedFile(archive, label_path);
    std::istringstream label_lines(label_text);
    std::string label;
    while (std::getline(label_lines, label)) {
      if (!label.empty() && label.back() == '\r')
        label.pop_back();
      labels.push_back(label);
    }
    if (archive["observation-labels"].IsDefined())
      labels = archive["observation-labels"].as<std::vector<std::string>>();
    if (labels.empty()) {
      // Native PersonRoles defines class zero as a player independently of its
      // label. Older captures also archived explicit nonzero goalie/referee
      // roles, before label files were included in the archive.
      const auto classes = detector["property"]["num-detected-classes"].as<int>();
      Require(classes > 0 && classes <= 10000, "invalid archived detector class count");
      labels.resize(classes);
      labels[0] = "person";
      const auto roles = detector["person-roles"];
      if (roles.IsDefined() && roles.IsMap()) {
        const auto goalie = roles["goalie"].as<int>(), referee = roles["referee"].as<int>();
        Require(
            goalie > 0 && referee > 0 && goalie != referee && goalie < classes && referee < classes,
            "invalid archived person roles");
        labels[goalie] = "goalie";
        labels[referee] = "official";
      }
      // Some historical single-class models declared the whole COCO class
      // count. Unused classes need no invented labels; an observed class whose
      // meaning was not archived is rejected when its metadata is read.
    }

    Statement geometry(
        db.get(),
        "SELECT DISTINCT g.width,g.height,g.mask_sha256,g.coordinate_space,g.geometry_id FROM frames f JOIN geometries g USING(run_id,geometry_id) WHERE f.run_id=?");
    geometry.Bind(1, run);
    Require(geometry.Next(), "recording has no geometry");
    width = geometry.Int(0);
    height = geometry.Int(1);
    mask = geometry.Text(2);
    Require(
        geometry.Text(3) == "original_stitched_pixels" && !geometry.Next(), "recording crosses stitching geometries");
    Require(
        request.selection.mode != ReplayMode::kTracks || !mask.empty(), "recorded tracks have no rink-mask provenance");
    Statement frames(
        db.get(),
        "SELECT source_frame,pts_ns,seek_epoch,reset_epoch,source_id FROM frames WHERE run_id=? ORDER BY sample_id");
    frames.Bind(1, run);
    uint64_t seen = 0, previous = 0;
    int64_t seek = 0, reset = 0, source = 0;
    while (frames.Next()) {
      Require(!frames.IsNull(1) && frames.Int(1) >= 0, "recording has an untimed frame");
      Require(frames.Int(0) == static_cast<int64_t>(seen), "recording has missing frames or an unknown detector phase");
      const auto pts = static_cast<uint64_t>(frames.Int(1));
      if (!seen) {
        first_pts = pts;
        seek = frames.Int(2);
        reset = frames.Int(3);
        source = frames.Int(4);
      } else {
        Require(
            pts > previous && seek == frames.Int(2) && reset == frames.Int(3) && source == frames.Int(4),
            "recording crosses a seek, source or reset boundary");
      }
      previous = pts;
      ++seen;
    }
    last_pts = previous;
    Require(seen == count, "recording sample count is incomplete");
    frame = std::make_unique<Statement>(
        db.get(),
        "SELECT sample_id,source_frame,detection_count,track_count,pts_ns FROM frames WHERE run_id=? AND pts_ns BETWEEN ? AND ? ORDER BY pts_ns");
    detections = std::make_unique<Statement>(
        db.get(),
        "SELECT left,top,width,height,score,class_id,ordinal FROM detections WHERE run_id=? AND sample_id=? ORDER BY ordinal");
    tracks = std::make_unique<Statement>(
        db.get(),
        "SELECT left,top,width,height,score,class_id,ordinal,tracking_id FROM tracks WHERE run_id=? AND sample_id=? ORDER BY ordinal");
  }
  std::vector<ReplayObject> Objects(Statement& query, uint64_t sample, uint64_t count, bool tracked) {
    Require(count <= 100000, "unbounded object count");
    query.Reset();
    query.Bind(1, run);
    query.Bind(2, sample);
    std::vector<ReplayObject> result;
    while (query.Next()) {
      Require(
          result.size() < count && query.Int(6) == static_cast<int64_t>(result.size()),
          "object ordinals/counts disagree");
      ReplayObject box{
          float(query.Real(0)),
          float(query.Real(1)),
          float(query.Real(2)),
          float(query.Real(3)),
          float(query.Real(4)),
          int(query.Int(5)),
          0};
      Require(
          std::isfinite(box.left) && std::isfinite(box.top) && std::isfinite(box.width) && std::isfinite(box.height) &&
              std::isfinite(box.score) && box.width > 0 && box.height > 0 && box.class_id >= 0 &&
              size_t(box.class_id) < labels.size(),
          "invalid recorded object");
      Require(!labels[box.class_id].empty(), "recording lacks archived labels for an observed non-person class");
      if (tracked) {
        const auto id = query.Text(7);
        Require(!id.empty() && id.find_first_not_of("0123456789") == std::string::npos, "invalid recorded track ID");
        size_t end = 0;
        box.id = std::stoull(id, &end);
        Require(end == id.size() && box.id != UINT64_MAX, "invalid recorded track ID");
      }
      result.push_back(box);
    }
    Require(result.size() == count, "recording is missing object rows");
    return result;
  }
};

TelemetryReplay::TelemetryReplay(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
TelemetryReplay::~TelemetryReplay() = default;
absl::Status TelemetryReplay::LimitEnd(uint64_t end) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (impl_->fps_n || end <= impl_->request.start_ns)
    return absl::FailedPreconditionError("Telemetry replay: invalid or already active source range");
  impl_->request.end_ns = std::min(end, impl_->request.end_ns.value_or(end));
  return absl::OkStatus();
}
absl::StatusOr<std::shared_ptr<TelemetryReplay>> TelemetryReplay::Open(const ReplayRequest& request) {
  try {
    Require(request.selection.mode != ReplayMode::kOff, "no replay mode selected");
    ReplayRequest resolved = request;
    const bool latest = request.selection.database.empty();
    if (latest) {
      Require(request.selection.run_id.empty(), "select a historical database");
      const auto row = LatestUnplanned(DiscoverPublishedRecordings(request.game, request.game_id));
      Require(row.has_value(), "no unplanned single-run recording is available");
      static const std::regex uuid(
          R"([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})");
      Require(
          row->run_id.size() == 36 && std::regex_match(row->run_id, uuid) &&
              row->run_id != "00000000-0000-0000-0000-000000000000",
          "the latest recording has an invalid run UUID");
      resolved.selection.database = row->database_path;
      resolved.selection.run_id = row->run_id;
    }
    auto impl = std::make_unique<Impl>(resolved);
    impl->Open(latest);
    return std::shared_ptr<TelemetryReplay>(new TelemetryReplay(std::move(impl)));
  } catch (const std::exception& error) {
    return absl::FailedPreconditionError(error.what());
  }
}
absl::Status TelemetryReplay::ConfigureClock(int n, int d, uint32_t width, uint32_t height) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  try {
    auto& p = *impl_;
    Require(n > 0 && d > 0 && width == p.width && height == p.height, "current frame rate/canvas is incompatible");
    if (p.source_n[0] > 0 && p.source_d[0] > 0 && p.source_n[1] > 0 && p.source_d[1] > 0) {
      const int slower = int64_t(p.source_n[0]) * p.source_d[1] <= int64_t(p.source_n[1]) * p.source_d[0] ? 0 : 1;
      Require(
          int64_t(p.source_n[slower]) * d == int64_t(n) * p.source_d[slower], "recorded source rate is incompatible");
    }
    const auto before = p.FrameAt(p.origin, n, d), after = p.FrameAt(p.request.start_ns, n, d);
    const auto detector_start = p.FrameAt(p.detector_origin, n, d);
    Require(before >= detector_start, "detector origin follows the recording");
    p.detector_phase = (before - detector_start) % (p.interval + 1);
    Require(after >= before, "requested playback starts before the recording");
    p.offset = after - before;
    Require(p.offset < p.count, "requested playback starts after the recording");
    if (p.request.end_ns) {
      const auto end_frame = p.FrameAt(*p.request.end_ns, n, d);
      Require(end_frame > after && end_frame <= before + p.count, "recording does not cover the requested end");
      p.end_pts = static_cast<uint64_t>((static_cast<unsigned __int128>(end_frame - after) * d * 1000000000) / n);
    }
    const long double span = static_cast<long double>(p.count - 1) * d * 1000000000 / n;
    Require(
        std::abs(static_cast<long double>(p.last_pts - p.first_pts) - span) <= 2,
        "recording cadence differs from this run");
    p.fps_n = n;
    p.fps_d = d;
    p.cached.reset();
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return absl::FailedPreconditionError(error.what());
  }
}
std::optional<uint64_t> TelemetryReplay::end_pts_ns() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->end_pts;
}
std::optional<uint64_t> TelemetryReplay::end_time_ns() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->request.end_ns;
}
absl::StatusOr<ReplaySample> TelemetryReplay::Read(uint64_t pts_ns) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  try {
    auto& p = *impl_;
    Require(p.fps_n > 0, "frame clock has not been configured");
    if (p.cached && p.cached->first == pts_ns)
      return p.cached->second;
    const long double index = static_cast<long double>(pts_ns) * p.fps_n / (p.fps_d * 1000000000.0L);
    Require(
        index <= INT64_MAX && std::abs(index - std::round(index)) * p.fps_d * 1000000000.0L / p.fps_n <= 2,
        "current frame is off the recorded clock");
    const uint64_t number = p.offset + static_cast<uint64_t>(std::llround(index));
    Require(number < p.count, "recording does not cover this frame; stop or select a longer recording");
    const uint64_t target =
        p.first_pts + static_cast<uint64_t>((static_cast<unsigned __int128>(number) * p.fps_d * 1000000000) / p.fps_n);
    auto& q = *p.frame;
    q.Reset();
    q.Bind(1, p.run);
    q.Bind(2, target > 2 ? target - 2 : 0);
    q.Bind(3, target + 2);
    Require(q.Next() && q.Int(1) == static_cast<int64_t>(number), "missing or misaligned recorded frame");
    ReplaySample sample{static_cast<uint64_t>(q.Int(0)), (number + p.detector_phase) % (p.interval + 1) == 0, {}, {}};
    const auto detections = q.Int(2), tracks = q.Int(3);
    Require(detections >= 0 && tracks >= 0 && !q.Next(), "ambiguous recorded frame");
    sample.detections = p.Objects(*p.detections, sample.sample_id, detections, false);
    if (p.request.selection.mode == ReplayMode::kTracks)
      sample.tracks = p.Objects(*p.tracks, sample.sample_id, tracks, true);
    Require(sample.inferred || sample.detections.empty(), "detector interval disagrees with recorded observations");
    if (!p.plan.empty())
      sample.camera = p.plan.at(number);
    p.cached = std::make_pair(pts_ns, sample);
    return sample;
  } catch (const std::exception& error) {
    return absl::DataLossError(error.what());
  }
}
absl::Status TelemetryReplay::PlanCamera(const tracking::LookAheadSettings& settings) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  try {
    auto& p = *impl_;
    Statement arena_rows(
        p.db.get(), "SELECT DISTINCT arena_left,arena_top,arena_right,arena_bottom FROM replay_frames WHERE run_id=?");
    arena_rows.Bind(1, p.run);
    Require(arena_rows.Next(), "recording has no camera arena; capture new telemetry");
    const tracking::CameraBox arena{arena_rows.Real(0), arena_rows.Real(1), arena_rows.Real(2), arena_rows.Real(3)};
    Require(
        !arena_rows.Next() && arena.width() > 0 && arena.height() > 0, "recording's camera arena changes or is empty");

    struct Frame {
      double time_s = 0;
      bool active = false;
      std::optional<tracking::CameraBox> target;
      double width = 0, height = 0; // Of the recorded Program frame; 0 without one.
    };
    std::vector<Frame> frames(p.count);
    Statement rows(
        p.db.get(),
        "SELECT f.source_frame,f.pts_ns,f.track_count,c.role,c.left,c.top,c.width,c.height FROM frames f "
        "JOIN cameras c ON c.run_id=f.run_id AND c.sample_id=f.sample_id "
        "WHERE f.run_id=? AND c.role IN ('fast','program') ORDER BY f.sample_id");
    rows.Bind(1, p.run);
    while (rows.Next()) {
      // Open found every frame of the run, numbered from nothing: a row's frame is one of them.
      auto& frame = frames.at(static_cast<size_t>(rows.Int(0)));
      frame.time_s = static_cast<double>(static_cast<uint64_t>(rows.Int(1)) - p.first_pts) / 1e9;
      frame.active = rows.Int(2) >= settings.active_play_tracks;
      const double left = rows.Real(4), top = rows.Real(5), width = rows.Real(6), height = rows.Real(7);
      const bool target = rows.Text(3) == "fast";
      // A play target may have no width or no height. The policy's fast box shrinks at its own speed, and where a
      // step would take one edge past the other the engine leaves it on that edge until it grows again
      // (`LivingBox::next_position`): with no width in a Program run, whose settings give the fast box's height
      // a floor and its width none. The planner frames such a box as it frames a narrow one. A Program frame
      // needs both: the plan keeps its shape and its width.
      Require(
          std::isfinite(left) && std::isfinite(top) && std::isfinite(width) && std::isfinite(height) &&
              (target ? width >= 0 && height >= 0 : width > 0 && height > 0),
          "recording has an invalid camera box");
      if (target) {
        frame.target = tracking::CameraBox{left, top, left + width, top + height};
      } else {
        frame.width = width;
        frame.height = height;
      }
    }
    // The recorded camera's shape and average zoom.
    double aspect = 0, narrowest = 0, sum = 0, sum_active = 0;
    uint64_t count = 0, count_active = 0;
    for (const auto& frame : frames) {
      if (!frame.target || !(frame.width > 0))
        continue;
      const double shape = frame.width / frame.height;
      if (!count)
        aspect = shape;
      Require(std::abs(shape / aspect - 1) < 1e-3, "recorded Program frame changes shape");
      narrowest = count ? std::min(narrowest, frame.width) : frame.width;
      sum += std::log(frame.width);
      ++count;
      if (frame.active) {
        sum_active += std::log(frame.width);
        ++count_active;
      }
    }
    Require(count > 0, "recording has no camera rows to plan from");
    const bool measure_active = count_active > 0;
    const double recorded =
        std::exp(measure_active ? sum_active / static_cast<double>(count_active) : sum / static_cast<double>(count));

    // Each stretch of frames that have a play target is planned by itself, and all share one scale: the one at
    // which the frames that count, over every stretch, average the recorded camera's width.
    std::vector<size_t> first_frames;
    std::vector<tracking::LookAheadStretch> stretches;
    for (size_t i = 0; i < frames.size();) {
      if (!frames[i].target) {
        ++i;
        continue;
      }
      first_frames.push_back(i);
      tracking::LookAheadStretch stretch;
      for (; i < frames.size() && frames[i].target; ++i) {
        stretch.input.time_s.push_back(frames[i].time_s);
        stretch.input.target.push_back(*frames[i].target);
        stretch.counted.push_back(frames[i].width > 0 && (!measure_active || frames[i].active));
      }
      stretch.input.arena = arena;
      stretch.input.aspect = aspect;
      // A floor for the frame's width, not a width the plan has to reach.
      stretch.input.min_width = settings.zoom * narrowest;
      stretches.push_back(std::move(stretch));
    }
    const double scale = tracking::CalibrateLookAheadScale(stretches, settings, settings.zoom * recorded);
    std::vector<std::optional<ReplayCamera>> plan(p.count);
    for (size_t index = 0; index < stretches.size(); ++index) {
      auto& input = stretches[index].input;
      input.scale = scale;
      const auto boxes = tracking::PlanLookAhead(input, settings);
      Require(boxes.size() == input.target.size(), "camera plan failed");
      for (size_t i = 0; i < boxes.size(); ++i)
        plan[first_frames[index] + i] = ReplayCamera{
            static_cast<float>(boxes[i].left),
            static_cast<float>(boxes[i].top),
            static_cast<float>(boxes[i].width()),
            static_cast<float>(boxes[i].height())};
    }
    p.plan = std::move(plan);
    p.cached.reset();
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return absl::DataLossError(error.what());
  }
}
bool TelemetryReplay::camera_planned() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return !impl_->plan.empty();
}
std::vector<std::optional<ReplayCamera>> TelemetryReplay::camera_plan() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->plan;
}
const std::string& TelemetryReplay::run_id() const {
  return impl_->run;
}
const std::string& TelemetryReplay::mask_sha256() const {
  return impl_->mask;
}
const std::string& TelemetryReplay::output_generation() const {
  return impl_->generation;
}
int TelemetryReplay::component_id() const {
  return impl_->component;
}
uint64_t TelemetryReplay::detector_origin_ns() const {
  return impl_->detector_origin;
}
uint64_t TelemetryReplay::detector_interval() const {
  return impl_->interval;
}
YAML::Node TelemetryReplay::detector_configuration() const {
  return YAML::Clone(impl_->detector_config);
}
const std::vector<std::string>& TelemetryReplay::labels() const {
  return impl_->labels;
}
ReplayMode TelemetryReplay::mode() const {
  return impl_->request.selection.mode;
}
} // namespace hm::recording
