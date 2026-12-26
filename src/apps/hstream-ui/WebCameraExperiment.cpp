#include "src/apps/hstream-ui/WebCameraExperiment.h"

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/RuntimeConsole.h"
#include "src/apps/hstream-ui/ArchiveCatalog.h"
#include "src/apps/hstream-ui/CameraControlSpecs.h"
#include "src/apps/hstream-ui/CameraExperimentPreviewWorker.h"
#include "src/apps/hstream-ui/CameraExperimentSource.h"
#include "src/apps/hstream-ui/CameraExperimentWebPreview.h"

#include <poll.h>
#include <unistd.h>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonParseError>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <exception>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>

namespace hm::web {
namespace {
namespace replay = hm::playtracker_replay;

void require(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
template <typename T>
T take(absl::StatusOr<T> value) {
  require(value.ok(), value.status().ToString());
  return std::move(*value);
}
bool boolean(const QJsonObject& value, const char* key) {
  require(value.value(key).isBool(), std::string("Expected boolean camera field ") + key);
  return value.value(key).toBool();
}
// The one place the shipped trajectory default is read on this side. Qt reads
// the same key, so the two cannot drift, and neither carries a literal.
QString BaselineTrajectoryMode() {
  const auto baseline = take(hm::baseline_config::load());
  const auto preferences = baseline.values["camera_experiments"];
  require(preferences && preferences.IsMap(), "Missing required camera_experiments baseline preferences");
  const auto mode = preferences["trajectory_mode"];
  require(mode && mode.IsScalar(), "Missing required camera_experiments.trajectory_mode baseline preference");
  return QString::fromStdString(mode.as<std::string>());
}
double number(const QJsonObject& value, const char* key, double minimum, double maximum) {
  require(value.contains(key), std::string("Missing camera field ") + key);
  return Number(value, key, minimum, maximum, minimum);
}
std::size_t index(const QJsonObject& value, const char* key, std::size_t maximum) {
  const auto parsed = number(value, key, 0, maximum);
  require(std::floor(parsed) == parsed, std::string("Expected integer camera field ") + key);
  return static_cast<std::size_t>(parsed);
}
QString save_token(const QJsonObject& command) {
  const auto token = RequiredString(command, "save_token", 32);
  require(token.size() == 32, "Invalid camera Save token");
  for (const auto c : token)
    require((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'), "Invalid camera Save token");
  return token;
}
void command_fields(const QJsonObject& command, const QString& action) {
  std::set<QString> allowed{"generation", "request", "run", "action"};
  const auto add = [&](std::initializer_list<const char*> keys) {
    for (const auto* key : keys)
      allowed.insert(key);
  };
  if (action == "seek")
    add({"frame"});
  else if (action == "view")
    add({"view"});
  else if (action == "save")
    add({"save_token", "view"});
  else if (action == "source-confirm")
    add({"confirmed"});
  else if (action == "loop")
    add({"loop"});
  else if (action == "realtime")
    add({"realtime"});
  else if (action == "preview")
    add({"stitched"});
  else if (action == "overlays")
    add({"players", "play", "rink"});
  else if (action == "play")
    add({"expected_request"});
  else if (action == "trial" || action == "tune")
    add(
        {"name",
         "tuning",
         "apply_to_fast_box",
         "apply_to_follower_box",
         "rink_aware",
         "anticipate",
         "frame_goals",
         "adaptive_zoom"});
  else
    require(action == "pause" || action == "stop" || action == "close", "Unsupported camera experiment command");
  require(
      std::size_t(command.size()) == allowed.size() ||
          (action == "play" && std::size_t(command.size()) + 1 == allowed.size()),
      "Camera command has missing or unsupported fields");
  for (auto field = command.begin(); field != command.end(); ++field)
    require(allowed.count(field.key()), "Unsupported native camera command field");
}
DsPlayTrackerRuntimeTuning tuning(const QJsonObject& payload) {
  require(payload.value("tuning").isObject(), "Expected camera tuning overrides");
  YAML::Node config;
  auto tracker = config["play-tracker"];
  tracker["live-boxes"].push_back(YAML::Node(YAML::NodeType::Map));
  tracker["hstream-apply-to-fast-box"] = boolean(payload, "apply_to_fast_box");
  tracker["hstream-apply-to-follower-box"] = boolean(payload, "apply_to_follower_box");
  auto values = tracker["hstream-runtime-tuning"] = YAML::Node(YAML::NodeType::Map);
  auto specs = tracking_control_specs([](const char*) { return 0; });
  const auto motion = motion_control_specs([](const char*) { return 0; });
  specs.insert(specs.end(), motion.begin(), motion.end());
  const auto overrides = payload.value("tuning").toObject();
  std::set<QString> allowed;
  for (const auto& spec : specs) {
    if (!spec.runtime_key)
      continue;
    allowed.insert(spec.runtime_key);
    if (!overrides.contains(spec.runtime_key))
      continue;
    if (std::string(spec.runtime_key) == "cancel-stop-on-opposite-dir")
      values[spec.runtime_key] = boolean(overrides, spec.runtime_key);
    else {
      const auto parsed =
          number(overrides, spec.runtime_key, double(spec.minimum) / spec.divisor, double(spec.maximum) / spec.divisor);
      require(spec.divisor != 1 || std::floor(parsed) == parsed, "Expected integer camera tuning value");
      values[spec.runtime_key] = parsed;
    }
  }
  for (const auto* key :
       {"ignore-largest-bbox-count",
        "ignore-oversized-bboxes",
        "oversized-bbox-percent",
        "ignore-referees",
        "ignore-goalies"}) {
    allowed.insert(key);
    if (!overrides.contains(key))
      continue;
    if (std::string(key) == "ignore-oversized-bboxes" || std::string(key) == "ignore-referees" ||
        std::string(key) == "ignore-goalies")
      values[key] = boolean(overrides, key);
    else if (std::string(key) == "ignore-largest-bbox-count")
      values[key] = static_cast<int>(index(overrides, key, std::numeric_limits<int>::max()));
    else
      values[key] = number(overrides, key, 0, std::numeric_limits<double>::max());
  }
  for (auto it = overrides.begin(); it != overrides.end(); ++it)
    require(allowed.count(it.key()), "Unsupported native camera tuning field");
  return take(DsPlayTrackerLoadRuntimeTuningContents(YAML::Dump(config)));
}
QJsonValue box(const std::optional<hm::BBox>& value) {
  return value ? QJsonValue(QJsonArray{value->left, value->top, value->right, value->bottom}) : QJsonValue();
}
QJsonObject frame_fields(const replay::Frame& frame) {
  return {
      {"sample", QString::number(frame.sample_id)},
      {"pts", QString::number(frame.pts_ns)},
      {"fast", box(frame.fast)},
      {"follower", box(frame.follower)},
      {"cluster", box(frame.tracking.cluster)},
      {"breakaway_target", box(frame.tracking.breakaway_target)},
      {"breakaway_edge", frame.tracking.breakaway_edge ? QJsonValue(frame.tracking.breakaway_edge->x) : QJsonValue()},
      {"player_width", frame.overlays ? QJsonValue(frame.overlays->coordinate_width) : QJsonValue()},
      {"rink_camera",
       frame.rink_camera ? QJsonValue(
                               QJsonObject{
                                   {"active", frame.rink_camera->active},
                                   {"speed_mps", frame.rink_camera->speed_mps},
                                   {"lead_pixels", frame.rink_camera->lead_pixels},
                                   {"zoom_ratio", frame.rink_camera->zoom_ratio},
                                   {"goal", frame.rink_camera->goal}})
                         : QJsonValue()}};
}

// Players may dominate a single admitted frame. Fragment their exact point list
// too, rather than imposing a transport-only limit on that frame's track count.
void write_trajectory(
    const std::filesystem::path& root,
    const std::string& run,
    std::size_t view,
    const std::vector<replay::Frame>& frames,
    std::vector<std::filesystem::path>& created,
    const QJsonObject& workflow) {
  Request request;
  request.root = root;
  request.workflow = workflow;
  QJsonArray chunks, items;
  std::size_t bytes = 0;
  int first = 0, last = 0;
  const auto write = [&](const std::string& name, const QJsonObject& document) {
    const auto path = root / name;
    require(
        !std::filesystem::exists(std::filesystem::symlink_status(path)),
        "Camera publication would replace an immutable file");
    created.push_back(path);
    require(
        std::size_t(QJsonDocument(document).toJson(QJsonDocument::Compact).size()) <= kCameraChunkBytes,
        "Camera page exceeds its size bound");
    WriteObject(path, document);
    return Artifact(request, path, "metadata");
  };
  const auto flush = [&] {
    if (items.isEmpty())
      return;
    const int chunk = chunks.size();
    const auto receipt = write(
        "camera-view-" + std::to_string(view) + "-chunk-" + std::to_string(chunk) + ".json",
        {{"version", 3},
         {"run", QString::fromStdString(run)},
         {"view", int(view)},
         {"chunk", chunk},
         {"items", items}});
    chunks.append(QJsonObject{{"first", first}, {"last", last}, {"artifact", receipt}});
    items = {};
    bytes = 0;
  };
  const auto append = [&](int index, QJsonObject item) {
    const auto size = std::size_t(QJsonDocument(item).toJson(QJsonDocument::Compact).size());
    // Reserve ample space for the envelope and commas; verify exact bytes above.
    if (items.size() >= kCameraChunkItems || bytes + size + 4096 > kCameraChunkBytes)
      flush();
    if (items.isEmpty())
      first = index;
    last = index;
    items.append(item);
    bytes += size + 1;
  };
  for (std::size_t index = 0; index < frames.size(); ++index) {
    const auto& frame = frames[index];
    const auto count = frame.overlays ? frame.overlays->player_rects.size() : 0;
    std::size_t offset = 0;
    do {
      const auto end = std::min(count, offset + std::size_t(kCameraChunkItems));
      QJsonArray players;
      for (auto point = offset; point < end; ++point) {
        const auto& player = frame.overlays->player_rects[point];
        players.append(QJsonArray{player.rect.left + player.rect.width / 2.0, player.ignored});
      }
      QJsonObject item{{"frame", int(index)}, {"offset", int(offset)}, {"last", end == count}, {"players", players}};
      if (offset == 0)
        item.insert("value", frame_fields(frame));
      append(int(index), item);
      offset = end;
    } while (offset < count);
  }
  flush();
  write(
      "camera-view-" + std::to_string(view) + ".json",
      {{"version", 3},
       {"run", QString::fromStdString(run)},
       {"view", int(view)},
       {"frame_count", int(frames.size())},
       {"chunks", chunks}});
}
void PublishEvent(const Request& request, QJsonObject value) {
  value.insert("version", 1);
  value.insert("run", QString::fromStdString(request.run_id));
  value.insert("stage", 0);
  value.insert("generation", 1);
  // GPU diagnostics share the supervisor log, including partial stderr lines.
  const QByteArray line = "HSTREAM_CAMERA_EXPERIMENT " + QJsonDocument(value).toJson(QJsonDocument::Compact);
  hm::WriteRuntimeRecord(line.constData());
  require(!std::ferror(stdout), "Could not publish camera experiment event");
}

class Commands {
 public:
  std::optional<QJsonObject> Read(bool cancellation_only = false) {
    ReadAvailable();
    const auto selected = cancellation_only
        ? std::find_if(
              ready_.begin(),
              ready_.end(),
              [](const auto& command) { return command.value("action") == "cancel-save"; })
        : ready_.begin();
    if (selected == ready_.end())
      return std::nullopt;
    auto result = std::move(*selected);
    ready_.erase(selected);
    return result;
  }
  bool closed() const {
    return closed_;
  }

 private:
  void ReadAvailable() {
    if (closed_)
      return;
    pollfd descriptor{STDIN_FILENO, POLLIN, 0};
    if (::poll(&descriptor, 1, 0) <= 0)
      return;
    char bytes[8192];
    const auto count = ::read(STDIN_FILENO, bytes, sizeof(bytes));
    if (count == 0) {
      closed_ = true;
      return;
    }
    require(count > 0, "Could not read camera commands");
    pending_.append(bytes, count);
    require(pending_.size() <= 16384, "Camera command exceeds its byte limit");
    int boundary = 0;
    while ((boundary = pending_.indexOf('\n')) >= 0) {
      const auto line = pending_.left(boundary);
      pending_.remove(0, boundary + 1);
      if (line.trimmed().isEmpty())
        continue;
      QJsonParseError error;
      const auto document = QJsonDocument::fromJson(line, &error);
      require(error.error == QJsonParseError::NoError && document.isObject(), "Invalid camera command JSON");
      ready_.push_back(document.object());
      require(ready_.size() <= 32, "Camera command batch exceeds its limit");
    }
  }
  QByteArray pending_;
  std::deque<QJsonObject> ready_;
  bool closed_{false};
};
} // namespace

void ValidateLegacyCameraFiles(const std::filesystem::path& manifest) {
  require(
      !std::filesystem::is_symlink(manifest) && std::filesystem::is_regular_file(manifest),
      "Legacy camera manifest must be a regular staged file");
  for (const auto& entry : std::filesystem::directory_iterator(manifest.parent_path()))
    require(
        !entry.is_symlink() && entry.is_regular_file(),
        "Legacy camera companions must be regular files in the staged recording directory");
}

void PublishCameraExperimentCatalog(
    const std::filesystem::path& root,
    const std::string& run,
    QJsonObject metadata,
    const std::vector<CameraExperimentCatalogView>& views,
    std::size_t& published_views,
    std::uint64_t& revision,
    const QJsonObject& workflow) {
  require(!views.empty() && views.size() <= std::numeric_limits<int>::max(), "Invalid camera view count");
  require(published_views <= views.size(), "Camera history cannot remove published views");
  const auto frame_count = views.front().frames ? views.front().frames->size() : 0;
  require(frame_count > 0 && frame_count <= 50000, "Invalid camera trajectory size");
  std::vector<std::filesystem::path> created;
  try {
    Request request;
    request.root = root;
    request.workflow = workflow;
    for (std::size_t view = published_views; view < views.size(); ++view) {
      const auto& item = views[view];
      require(item.frames && item.frames->size() == frame_count, "Camera comparisons must share the recorded range");
      write_trajectory(root, run, view, *item.frames, created, workflow);
    }
    // Full history pages never change. An appended partial page gets a new end
    // count in its name, so readers of the previous head keep their exact page.
    for (std::size_t start = (published_views / kCameraHistoryPageViews) * kCameraHistoryPageViews;
         start < views.size();
         start += kCameraHistoryPageViews) {
      const auto end = std::min(views.size(), start + kCameraHistoryPageViews);
      const auto path = root / ("camera-history-" + std::to_string(start) + "-" + std::to_string(end) + ".json");
      if (end <= published_views)
        continue;
      QJsonArray descriptors;
      for (auto view = start; view < end; ++view) {
        const auto manifest = root / ("camera-view-" + std::to_string(view) + ".json");
        descriptors.append(
            QJsonObject{
                {"name", QString::fromStdString(views[view].name)},
                {"frame_count", int(frame_count)},
                {"artifact", Artifact(request, manifest, "metadata")}});
      }
      require(
          !std::filesystem::exists(std::filesystem::symlink_status(path)),
          "Camera publication would replace an immutable history page");
      created.push_back(path);
      QJsonObject page{
          {"version", 3},
          {"run", QString::fromStdString(run)},
          {"start", int(start)},
          {"end", int(end)},
          {"views", descriptors}};
      if (start > 0)
        page.insert(
            "previous",
            Artifact(
                request,
                root /
                    ("camera-history-" + std::to_string(start - kCameraHistoryPageViews) + "-" + std::to_string(start) +
                     ".json"),
                "metadata"));
      require(
          std::size_t(QJsonDocument(page).toJson(QJsonDocument::Compact).size()) <= kCameraChunkBytes,
          "Camera history page exceeds its size bound");
      WriteObject(path, page);
    }
    metadata.insert("version", 3);
    metadata.insert("run", QString::fromStdString(run));
    metadata.insert("revision", QString::number(revision + 1));
    metadata.insert("view_count", int(views.size()));
    metadata.insert("frame_count", int(frame_count));
    metadata.insert("history_page_size", int(kCameraHistoryPageViews));
    const auto tail = ((views.size() - 1) / kCameraHistoryPageViews) * kCameraHistoryPageViews;
    metadata.insert(
        "history",
        Artifact(
            request,
            root / ("camera-history-" + std::to_string(tail) + "-" + std::to_string(views.size()) + ".json"),
            "metadata"));
    WriteObject(root / "camera-experiment-catalog.json", metadata);
  } catch (...) {
    for (const auto& path : created) {
      std::error_code ignored;
      std::filesystem::remove(path, ignored);
    }
    throw;
  }
  published_views = views.size();
  ++revision;
}

void CommitCameraExperimentTrials(
    std::vector<replay::TrialResult>& trials,
    std::vector<replay::TrialResult> additions,
    const std::function<void()>& publish) {
  const auto previous_count = trials.size();
  try {
    for (auto& result : additions)
      trials.push_back(std::move(result));
    publish();
  } catch (...) {
    trials.resize(previous_count);
    throw;
  }
}

QJsonObject RunCameraExperiment(
    const Request& request,
    QJsonArray& artifacts,
    unsigned preview_port,
    const std::function<bool()>& interrupted) {
  require(preview_port >= 1024 && preview_port <= 65535, "Camera experiments require a supervised signaling port");
  replay::PrepareOptions options;
  // A web that predates this field still submits camera experiments, and
  // native merges first, so a missing key cannot be refused. It is resolved
  // from camera_experiments.trajectory_mode in the shipped baseline, which
  // is where Qt reads the same default, rather than from a literal here.
  const QString trajectory_mode = request.payload.contains("trajectory_mode")
      ? RequiredString(request.payload, "trajectory_mode", 32)
      : BaselineTrajectoryMode();
  require(trajectory_mode == "current" || trajectory_mode == "recorded", "Unsupported camera trajectory mode");
  options.manifest_path = Contained(request.root, RequiredString(request.payload, "database")).string();
  const auto extension = std::filesystem::path(options.manifest_path).extension();
  options.recompute = trajectory_mode == "current" || (extension != ".db" && extension != ".sqlite");
  if (extension != ".db" && extension != ".sqlite")
    ValidateLegacyCameraFiles(options.manifest_path);
  options.run_id = RequiredString(request.payload, "run_id", 128).toStdString();
  if (request.payload.contains("legacy_arena")) {
    const auto arena = request.payload.value("legacy_arena").toArray();
    require(arena.size() == 4, "Historical arena must contain left, top, right, bottom");
    double coordinates[4];
    for (int axis = 0; axis < 4; ++axis) {
      require(arena[axis].isDouble(), "Historical arena coordinates must be numeric");
      coordinates[axis] = arena[axis].toDouble();
      require(std::isfinite(coordinates[axis]), "Historical arena coordinates must be finite");
    }
    options.legacy_arena = hm::BBox(coordinates[0], coordinates[1], coordinates[2], coordinates[3]);
  }
  if (request.payload.contains("legacy_config_path"))
    options.legacy_config_path =
        Contained(request.root, RequiredString(request.payload, "legacy_config_path")).string();
  options.start_seconds = number(request.payload, "start_seconds", 0, 1e8);
  options.duration_seconds = number(request.payload, "duration_seconds", .1, 120);
  const auto playback_start = number(request.payload, "playback_start_seconds", 0, 1e8);
  const auto recorded_origin =
      CameraExperimentRecordingSourceOrigin(options).value_or(std::llround(playback_start * 1000));
  options.start_seconds += playback_start - recorded_origin / 1000.0;
  require(options.start_seconds >= 0, "Playback start plus Start offset precedes the selected recording");
  options.prepare_overlays = true;
  std::atomic<bool> cancelled{false};
  auto preparation =
      std::async(std::launch::async, [&] { return replay::ReplaySession::Prepare(options, &cancelled); });
  while (preparation.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready)
    if (interrupted())
      cancelled = true;
  auto session = take(preparation.get());
  require(!interrupted(), "cancelled");
  replay::MediaBinding media;
  const auto source = RequiredString(request.payload, "media_kind", 32);
  if (source == "original-cameras") {
    media.stitching = take(PrepareExperimentSources(
        request.game.string(),
        session->width(),
        session->height(),
        options,
        true,
        session->output_generation(),
        session->post_stitch_rotation()));
    media.path = (request.game / "_hockeymon/config.yaml").string();
    media.width = session->width();
    media.height = session->height();
  } else {
    require(source == "panorama", "Unsupported camera video source kind");
    const auto path = request.payload.value("archive_path");
    require(path.isString(), "Camera panorama path must be a string");
    if (!path.toString().isEmpty()) {
      media.path = Contained(request.root, path.toString()).string();
      media.width = index(request.payload, "media_width", 65536);
      media.height = index(request.payload, "media_height", 65536);
      require(media.width && media.height, "Camera panorama dimensions are missing");
    } else {
      require(
          !request.payload.contains("media_width") && !request.payload.contains("media_height"),
          "Camera dimensions require a panorama");
    }
    // The worker freezes ffprobe-verified dimensions alongside the immutable
    // media reference. Open validates their relation to the recorded canvas.
  }
  media.telemetry_origin_pts_ns = session->original().front().pts_ns;
  auto video_origin_ms = std::llround(number(request.payload, "video_origin_seconds", 0, 1e8) * 1000);
  hm::ui::ArchiveEntry archive;
  if (!media.path.empty() && !media.stitching &&
      hm::ui::LoadArchiveSidecar(QString::fromStdString(media.path), &archive) && archive.start_time_known)
    video_origin_ms -= archive.start_time_ms;
  require(video_origin_ms >= 0, "Playback start plus Video start offset precedes the selected archive");
  media.video_origin_pts_ns = video_origin_ms * GST_MSECOND;
  bool confirmed = boolean(request.payload, "source_confirmed");
  bool loop = boolean(request.payload, "loop"), realtime = boolean(request.payload, "realtime");
  bool players = boolean(request.payload, "players"), play_overlay = boolean(request.payload, "play"),
       rink = boolean(request.payload, "rink");
  play_overlay = play_overlay && options.recompute;
  std::shared_ptr<const hm::gpu_preview::RinkMaskImage> mask;
  std::shared_ptr<const hm::stitching::PlaybackRinkMap> rink_map;
  std::string rink_reason = "Select Original cameras to bind a reviewed rink map to this recording.";
  if (media.stitching) {
    // A reason is the status's sentence alone, as the desktop dialog shows it: no status code before it.
    const auto loaded = hm::stitching::LoadPlaybackRinkMap(request.game.string(), interrupted);
    if (loaded.ok()) {
      const auto rotation = session->RinkCameraRotation(**loaded);
      if (rotation.ok() && std::abs(*rotation - media.stitching->rotation) < 1e-8) {
        rink_map = *loaded;
        rink_reason.clear();
      } else
        rink_reason = rotation.ok() ? "The selected cameras use a different rotation from this recording."
                                    : CameraExperimentRinkMapReason(rotation.status());
    } else
      rink_reason = CameraExperimentRinkMapReason(loaded.status());
  }
  if (!session->rink_mask_png().empty()) {
    const auto& png = session->rink_mask_png();
    hm::gpu_preview::RinkMaskLoadOptions bounds;
    bounds.downsample_to_texture_budget = true;
    bounds.maximum_source_dimension =
        std::max(hm::gpu_preview::kMaximumRinkMaskDimension, std::max(session->width(), session->height()));
    bounds.maximum_source_pixels = hm::gpu_preview::kMaximumPreviewRinkMaskSourcePixels;
    bounds.maximum_resource_bytes = hm::gpu_preview::kMaximumPreviewRinkMaskResourceBytes;
    auto decoded = hm::gpu_preview::decode_rink_mask_png({png.begin(), png.end()}, {}, bounds);
    if (decoded && hm::gpu_preview::rink_mask_dimensions_match(decoded.image, session->width(), session->height()))
      mask = std::make_shared<const hm::gpu_preview::RinkMaskImage>(std::move(decoded.image));
  }
  hm::ui::HighlightWebPreviewConfig config;
  config.options = take(hm::preview::ReadWebPreviewOptions(take(hm::baseline_config::load()).values));
  config.run = request.run_id;
  config.port = preview_port;
  config.stun_server = config.options.stun_server;
  std::string error;
  // Qt prepares and inspects trajectories before Play, even with video selected.
  // Allocate the encoder and signaling listener only when playback first opens.
  std::shared_ptr<CameraExperimentPreviewOutput> output;
  std::size_t inspected_frame = 0;
  bool stitched = false;
  CameraExperimentPreviewWorker preview;
  std::vector<replay::TrialResult> trials;
  std::map<std::size_t, QJsonObject> saved_trials;
  // A producer that names the trajectory mode is new enough to adopt
  // whatever first view this reports, and expects a current session to open
  // on the recomputed baseline as the Qt dialog does. One that does not fences
  // its deferred Play on the first view being 0, which is what master always
  // reported, so reporting 1 there would cancel its Play with nothing shown.
  const bool versioned_producer = request.payload.contains("trajectory_mode");
  std::size_t view = options.recompute && versioned_producer ? 1 : 0, published_views = 0;
  bool preview_open = false, finished = false;
  std::uint64_t last_request = 0, catalog_revision = 0;
  const auto selected_frames = [&]() -> std::shared_ptr<const std::vector<replay::Frame>> {
    if (view == 0)
      return {session, &session->original()};
    if (view == 1) {
      require(options.recompute, "This recorded-only session has no recomputed baseline");
      return {session, &session->baseline()};
    }
    require(options.recompute, "Recorded-only sessions have no replay trials");
    return std::make_shared<const std::vector<replay::Frame>>(trials.at(view - 2).frames);
  };
  const auto publish_catalog = [&] {
    std::vector<CameraExperimentCatalogView> views{{kCameraExperimentRecordedView, &session->original()}};
    if (options.recompute)
      views.push_back({kCameraExperimentBaselineView, &session->baseline()});
    for (const auto& trial : trials)
      views.push_back({trial.name, &trial.frames});
    PublishCameraExperimentCatalog(
        request.root,
        request.run_id,
        {{"canvas", QJsonArray{int(session->width()), int(session->height())}},
         {"provenance", QString::fromStdString(session->provenance())},
         {"mask_available", bool(mask)},
         {"source_confirmed", confirmed},
         {"media_available", !media.path.empty()},
         {"replay_enabled", options.recompute},
         {"trajectory_mode", trajectory_mode},
         {"recording_version", request.payload.value("recording_version")},
         {"video_origin_pts_ns", QString::number(media.video_origin_pts_ns)},
         {"rink_available", bool(rink_map)},
         {"rink_reason", QString::fromStdString(rink_reason)}},
        views,
        published_views,
        catalog_revision,
        request.workflow);
    PublishEvent(request, {{"kind", "catalog"}, {"revision", QString::number(catalog_revision)}});
  };
  const auto seek = [&](std::size_t frame, bool playing, bool replace) {
    const auto selected = selected_frames();
    require(frame < selected->size(), "Camera frame lies outside the selected range");
    inspected_frame = frame;
    if (!preview_open && !playing)
      return;
    require(confirmed, "Playback needs source confirmation. Confirm the uncropped panorama or original cameras.");
    require(!media.path.empty(), "Select the original game directory or panorama, then prepare the recording again.");
    if (!output) {
      output = MakeCameraExperimentWebPreviewOutput(config, &error);
      require(bool(output), error);
    }
    const bool open = !preview_open;
    preview_open = true;
    preview.Submit([=](CameraExperimentPreview& target, std::string* failure) {
      if (open && !target.Open(media, session->width(), session->height(), 0, 0, 0, failure, mask, output, stitched))
        return false;
      target.SetLoop(loop);
      target.SetRealtime(realtime);
      target.SetOverlays(players, play_overlay, rink);
      if (open || replace)
        return target.SetTrajectory(selected, session->end_pts_ns(), failure, playing, frame);
      return target.Seek(frame, playing, failure);
    });
  };
  const auto& o = config.options;
  const QJsonObject presentation{
      {"version", 1},
      {"run", QString::fromStdString(request.run_id)},
      {"stage", 0},
      {"topology", "1"},
      {"operation", "1"},
      {"channel", "program"},
      {"channels", QJsonArray{"program"}},
      {"width", int(o.width)},
      {"height", int(o.height)},
      {"seek", true},
      {"receiptLimits",
       QJsonObject{{"maxFrames", int(o.browser_max_frames)}, {"maxAgeMs", int(o.browser_max_age_ms)}}}};
  PublishEvent(request, {{"kind", "session"}, {"presentation", presentation}});
  publish_catalog();
  Commands commands;
  auto last_state = std::chrono::steady_clock::time_point{};
  const auto publish_state = [&] {
    const auto state = preview.Poll();
    PublishEvent(
        request,
        {{"kind", "state"},
         {"busy", state.busy},
         {"seeking", state.seeking},
         {"playing", state.playing},
         {"open", state.open},
         {"frame", state.frame ? QJsonValue(int(*state.frame)) : QJsonValue(int(inspected_frame))},
         {"view", int(view)},
         {"stitched", stitched},
         {"operation", QString::number(output ? output->PresentationOperation() : 0)},
         {"error", QString::fromStdString(state.error)},
         {"loop", loop},
         {"realtime", realtime},
         {"players", players},
         {"play", play_overlay},
         {"rink", rink}});
    last_state = std::chrono::steady_clock::now();
  };
  struct SaveOperation {
    std::size_t view;
    std::atomic<bool> cancelled{false};
    QJsonObject outcome;
    explicit SaveOperation(std::size_t selected) : view(selected) {}
  };
  // The supervisor durably retains these outcomes and early-cancel tombstones.
  // Native also fences token replay for this exact session; never evict an old
  // binding while a delayed command could still reuse it.
  constexpr std::size_t kMaximumSaveOperations = 256;
  std::map<QString, std::unique_ptr<SaveOperation>> save_operations;
  QString active_save;
  std::exception_ptr command_failure;
  const auto cancel_save = [&](const QJsonObject& command) {
    QJsonObject reply{{"kind", "save-cancel"}, {"save_token", command.value("save_token")}, {"status", "rejected"}};
    try {
      require(command.size() == 4 && command.contains("action"), "Invalid camera Save cancellation fields");
      require(
          RequiredString(command, "run", 64).toStdString() == request.run_id && index(command, "generation", 1) == 1,
          "Camera Save cancellation belongs to another session");
      const auto token = save_token(command);
      const auto found = save_operations.find(token);
      require(found != save_operations.end(), "Unknown camera Save operation");
      require(token == active_save || !found->second->outcome.isEmpty(), "Camera Save operation is unavailable");
      if (token == active_save)
        found->second->cancelled = true;
      // This only acknowledges the request. The original Save ACK owns its
      // terminal outcome, including a commit that raced the last cancel check.
      reply.insert("status", "ok");
    } catch (const std::exception& failure) {
      reply.insert("error", QString::fromUtf8(failure.what()));
    }
    PublishEvent(request, reply);
  };
  const auto drain_save_cancellations = [&] {
    while (auto command = commands.Read(true))
      cancel_save(*command);
  };
  const auto save_trial = [&](const QJsonObject& command, const CameraExperimentPreviewWorker::Status& state) {
    const auto token = save_token(command);
    const auto selected = index(command, "view", std::numeric_limits<int>::max() - 1);
    auto found = save_operations.find(token);
    if (found != save_operations.end()) {
      require(found->second->view == selected, "Camera Save token cannot select another trial");
      require(!found->second->outcome.isEmpty(), "Camera Save operation is still running");
      return found->second->outcome;
    }
    require(save_operations.size() < kMaximumSaveOperations, "Camera Save operation limit reached; reopen the dialog");
    auto& operation = *save_operations.emplace(token, std::make_unique<SaveOperation>(selected)).first->second;
    QJsonObject outcome{{"save_token", token}, {"status", "rejected"}};
    try {
      require(!state.busy && !state.seeking, "Wait for the current camera preview operation");
      require(
          !state.playing && confirmed && view >= 2, "Pause, confirm the source and select a trial before saving it");
      require(selected == view, "The selected camera trial changed before Save");
      const auto path = request.root / ("camera-trial-" + std::to_string(selected - 1) + ".yaml");
      active_save = token;
      if (!saved_trials.count(selected)) {
        require(!std::filesystem::exists(std::filesystem::symlink_status(path)), "The trial output already exists");
        // A cancellation may already share the read that supplied Save. Drain
        // it before starting work, preserving queued ordinary commands.
        try {
          drain_save_cancellations();
        } catch (...) {
          command_failure = std::current_exception();
          throw;
        }
        if (interrupted() || commands.closed())
          operation.cancelled = true;
        auto save = std::async(std::launch::async, [&operation, selected, &session, &trials, &media, path] {
          return session->SaveTrial(path.string(), trials.at(selected - 2), media, &operation.cancelled);
        });
        try {
          while (save.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready) {
            drain_save_cancellations();
            if (interrupted() || commands.closed())
              operation.cancelled = true;
            if (std::chrono::steady_clock::now() - last_state >= std::chrono::milliseconds(100))
              publish_state();
          }
        } catch (...) {
          operation.cancelled = true;
          save.wait();
          command_failure = std::current_exception();
        }
        // Even a broken command channel cannot erase an already committed
        // file. Publish the retired worker's result before failing the session.
        const auto saved = save.get();
        if (absl::IsCancelled(saved)) {
          outcome.insert("cancelled", true);
          outcome.insert("status", "ok");
        } else {
          require(saved.ok(), saved.ToString());
          saved_trials.emplace(selected, Artifact(request, path, "metadata"));
          artifacts.append(saved_trials.at(selected));
        }
      }
      if (saved_trials.count(selected)) {
        outcome.insert("saved", QString::fromStdString(path.filename().string()));
        outcome.insert("artifact", saved_trials.at(selected));
        outcome.insert("status", "ok");
      }
    } catch (const std::exception& failure) {
      outcome.insert("error", QString::fromUtf8(failure.what()));
    }
    active_save.clear();
    operation.outcome = outcome;
    return outcome;
  };
  while (!finished && !interrupted()) {
    for (auto next = commands.Read(); next && !finished && !interrupted(); next = commands.Read()) {
      const auto& command = *next;
      if (command.value("action") == "cancel-save") {
        cancel_save(command);
        continue;
      }
      QJsonObject reply{{"kind", "ack"}, {"request", command.value("request")}, {"status", "rejected"}};
      if (command.value("action") == "save")
        reply.insert("save_token", command.value("save_token"));
      try {
        const auto request_id = index(command, "request", 9007199254740991ULL);
        require(request_id > last_request, "Stale camera command sequence");
        require(
            RequiredString(command, "run", 64).toStdString() == request.run_id && index(command, "generation", 1) == 1,
            "Camera command belongs to another session");
        const auto previous_request = last_request;
        last_request = request_id;
        const auto action = RequiredString(command, "action", 32);
        command_fields(command, action);
        const auto state = preview.Poll();
        if (action == "save") {
          const auto outcome = save_trial(command, state);
          for (auto field = outcome.begin(); field != outcome.end(); ++field)
            reply.insert(field.key(), field.value());
          publish_state();
          PublishEvent(request, reply);
          if (command_failure)
            break;
          continue;
        } else if (action == "close")
          finished = true;
        else if (action == "stop") {
          inspected_frame = state.frame.value_or(inspected_frame);
          preview.Close();
          preview_open = false;
        } else if (action == "pause") {
          if (output)
            preview.Submit([](auto& target, auto*) {
              target.Pause();
              return true;
            });
        } else {
          require(!state.busy && !state.seeking, "Wait for the current camera preview operation");
          if (action == "play") {
            if (command.contains("expected_request"))
              require(
                  index(command, "expected_request", 9007199254740991ULL) == previous_request,
                  "Camera state changed before deferred Play");
            if (preview_open && output && state.open) {
              preview.Submit([=](auto& target, auto* failure) {
                target.SetRealtime(realtime);
                return target.Resume(failure);
              });
            } else {
              preview_open = false;
              seek(state.frame.value_or(inspected_frame), true, false);
            }
          } else if (action == "seek") {
            require(!state.playing, "Pause the preview before stepping or seeking");
            seek(index(command, "frame", selected_frames()->size() - 1), false, false);
          } else if (action == "view") {
            const auto frame = preview_open && !state.playing ? state.frame.value_or(inspected_frame) : 0;
            view = index(command, "view", trials.size() + (options.recompute ? 1 : 0));
            seek(std::min(frame, selected_frames()->size() - 1), false, true);
          } else if (action == "preview") {
            stitched = boolean(command, "stitched");
            if (preview_open)
              preview.Submit([=](auto& target, auto* failure) { return target.SetStitched(stitched, failure); });
          } else if (action == "overlays") {
            require(
                options.recompute || !boolean(command, "play"),
                "Recorded-only sessions have no recomputed Play-tracking overlay");
            require(
                !boolean(command, "rink") || bool(mask),
                "The selected recording has no compatible historical rink mask");
            players = boolean(command, "players");
            play_overlay = boolean(command, "play");
            rink = boolean(command, "rink");
            if (output)
              preview.Submit([=](auto& target, auto*) {
                target.SetOverlays(players, play_overlay, rink);
                return true;
              });
          } else if (action == "source-confirm") {
            require(!state.playing, "Pause the preview before changing source confirmation");
            confirmed = boolean(command, "confirmed");
            if (!confirmed) {
              inspected_frame = state.frame.value_or(inspected_frame);
              preview.Close();
              preview_open = false;
            }
            publish_catalog();
          } else if (action == "loop") {
            loop = boolean(command, "loop");
            if (output)
              preview.Submit([=](auto& target, auto*) {
                target.SetLoop(loop);
                return true;
              });
          } else if (action == "realtime") {
            require(!state.playing, "Pause the preview before changing playback pacing");
            realtime = boolean(command, "realtime");
            if (output)
              preview.Submit([=](auto& target, auto*) {
                target.SetRealtime(realtime);
                return true;
              });
          } else if (action == "trial" || action == "tune") {
            require(options.recompute, "Recorded-only sessions cannot create replay trials");
            require(confirmed, "Confirm the video source before applying a trial");
            require(
                trials.size() + (boolean(command, "rink_aware") ? 2 : 1) <= std::numeric_limits<int>::max() - 2,
                "Camera experiment history exceeds its trial limit");
            const auto parameters = tuning(command);
            const auto name = RequiredString(command, "name", 100).toStdString();
            std::optional<replay::RinkCameraSetup> rink_setup;
            if (boolean(command, "rink_aware")) {
              require(bool(rink_map), "Prepare original cameras with a matching reviewed rink map first.");
              rink_setup = replay::RinkCameraSetup{
                  rink_map,
                  {boolean(command, "anticipate"), boolean(command, "frame_goals"), boolean(command, "adaptive_zoom")}};
            }
            auto trial = std::async(std::launch::async, [&]() -> absl::StatusOr<std::vector<replay::TrialResult>> {
              std::vector<replay::TrialResult> calculated;
              if (rink_setup) {
                auto native = session->RunTrial(name + " · native", parameters, &cancelled);
                if (!native.ok())
                  return native.status();
                calculated.push_back(std::move(*native));
              }
              auto result = session->RunTrial(
                  rink_setup ? name + " · rink-aware" : name,
                  parameters,
                  &cancelled,
                  rink_setup ? &*rink_setup : nullptr);
              if (!result.ok())
                return result.status();
              calculated.push_back(std::move(*result));
              return calculated;
            });
            while (trial.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready)
              if (interrupted())
                cancelled = true;
            CommitCameraExperimentTrials(trials, take(trial.get()), publish_catalog);
            view = trials.size() + 1;
            if (action == "tune") {
              const auto latest = preview.Poll();
              inspected_frame = latest.frame.value_or(inspected_frame);
              if (preview_open) {
                const auto frames = selected_frames();
                preview.Submit(
                    [frames](auto& target, auto* failure) { return target.UpdateTrajectory(frames, failure); });
              }
            } else {
              seek(0, !media.path.empty(), true);
            }
          } else
            throw std::runtime_error("Unsupported camera experiment command");
        }
        reply.insert("status", "ok");
      } catch (const std::exception& failure) {
        reply.insert("error", QString::fromUtf8(failure.what()));
      }
      // The browser ACK must include a current worker snapshot. In particular,
      // Stop must expose its closing/closed state before a later Play is admitted.
      publish_state();
      PublishEvent(request, reply);
    }
    if (command_failure)
      std::rethrow_exception(command_failure);
    require(!commands.closed(), "Camera experiment command owner disconnected");
    if (std::chrono::steady_clock::now() - last_state >= std::chrono::milliseconds(100))
      publish_state();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  preview.Close();
  while (preview.Poll().busy)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  require(!interrupted(), "cancelled");
  return {{"trials", int(trials.size())}, {"closed", true}};
}
} // namespace hm::web
