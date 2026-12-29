#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/PacedPlaybackConfig.h"
#include "hstream/src/libs/common/RuntimeControlConfig.h"
// Thin headless owners of the same native libraries used by the desktop dialogs.
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/VideoStill.h"
#include "hstream/src/libs/playtracker_replay/ReplaySession.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/scoreboard/CameraConfig.h"
#include "hstream/src/libs/scoreboard/LayoutFrame.h"
#include "hstream/src/libs/stitching/AutoInputLens.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/hstream-ui/CalibrationImage.h"
#include "src/apps/hstream-ui/CameraControlSpecs.h"
#include "src/apps/hstream-ui/CameraExperimentWebPreview.h"
#include "src/apps/hstream-ui/DetectorOptions.h"
#include "src/apps/hstream-ui/ExperimentTaskRuntime.h"
#include "src/apps/hstream-ui/HighlightEvents.h"
#include "src/apps/hstream-ui/HighlightPlan.h"
#include "src/apps/hstream-ui/HighlightReelPipeline.h"
#include "src/apps/hstream-ui/HighlightScene.h"
#include "src/apps/hstream-ui/HighlightTracking.h"
#include "src/apps/hstream-ui/HighlightWebPreview.h"
#include "src/apps/hstream-ui/HighlightsEncodeSettings.h"
#include "src/apps/hstream-ui/ProjectionCropDialog.h"
#include "src/apps/hstream-ui/RuntimeOptions.h"
#include "src/apps/hstream-ui/SourceCameraPlayer.h"
#include "src/apps/hstream-ui/SourceCameraTrack.h"
#include "src/apps/hstream-ui/StitchingExperimentBackend.h"
#include "src/apps/hstream-ui/WebCalibrationControls.h"
#include "src/apps/hstream-ui/WebCalibrationFailure.h"
#include "src/apps/hstream-ui/WebCameraExperiment.h"
#include "src/apps/hstream-ui/WebExperimentFrames.h"
#include "src/apps/hstream-ui/WebJobSpec.h"
#include "src/apps/hstream-ui/WebRinkEditor.h"
#include "src/apps/hstream-ui/WebRinkMap.h"
#include "src/apps/hstream-ui/WebSavedCalibration.h"
#include "src/apps/hstream-ui/WebScoreboardPreview.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QTemporaryDir>
#include <QtGui/QGuiApplication>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
namespace {
using hm::experiment::camera_json;
using hm::experiment::filtering_json;
using hm::experiment::merge_settings;
using hm::experiment::settings;
using hm::experiment::settings_json;
using hm::experiment::workspace;
using hm::experiment::workspace_json;
using hm::web::Artifact;
using hm::web::Contained;
using hm::web::Number;
using hm::web::ReadObject;
using hm::web::Relative;
using hm::web::Request;
using hm::web::RequiredString;
using hm::web::WriteObject;
using hm::web::WriteRecord;
volatile std::sig_atomic_t interrupted = 0;
unsigned preview_port = 0; // Assigned only by the supervisor's command line.
void cancel(int) {
  interrupted = 1;
}
void require(bool condition, const std::string& error) {
  if (!condition)
    throw std::runtime_error(error);
}
void check(const absl::Status& status) {
  require(status.ok(), status.ToString());
}
template <typename T>
T take(absl::StatusOr<T> value) {
  check(value.status());
  return std::move(*value);
}
qint64 integer(const QJsonObject& value, const QString& key, qint64 lower, qint64 upper, qint64 fallback) {
  const double result = Number(value, key, double(lower), double(upper), double(fallback));
  require(std::floor(result) == result, "Expected integer field " + key.toStdString());
  return qint64(result);
}
QString qs(const fs::path& path) {
  return QString::fromStdString(path.string());
}
QString text(const std::string& value) {
  return QString::fromStdString(value);
}
QString fingerprint(const QJsonObject& payload) {
  const auto result = RequiredString(payload, "fingerprint", 64);
  require(result.size() == 64 && result.toLatin1().toHex().size() == 128, "Invalid calibration fingerprint");
  for (const auto c : result)
    require((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'), "Invalid calibration fingerprint");
  return result;
}

hm::ui::ArchiveMediaInfo probe(const fs::path& archive, bool metadata_only = false) {
  QProcess process;
  QStringList arguments{"-v", "error"};
  if (metadata_only)
    arguments << "-protocol_whitelist" << "file" << "-f" << "mov" << "-enable_drefs" << "0"
              << "-use_absolute_path" << "0";
  arguments << "-show_streams" << "-show_format" << "-of" << "json" << qs(archive);
  process.start("ffprobe", arguments);
  require(process.waitForStarted(5000), "Could not start archive inspection");
  QByteArray output, errors;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (process.state() != QProcess::NotRunning) {
    process.waitForReadyRead(50);
    output += process.readAllStandardOutput();
    errors += process.readAllStandardError();
    if (interrupted || output.size() + errors.size() > 1024 * 1024 || std::chrono::steady_clock::now() > deadline) {
      process.kill();
      process.waitForFinished(5000);
      throw std::runtime_error("Archive inspection cancelled or exceeded its limits");
    }
  }
  output += process.readAllStandardOutput();
  errors += process.readAllStandardError();
  require(output.size() + errors.size() <= 1024 * 1024, "Archive inspection exceeded its output limit");
  require(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, "Archive inspection failed");
  hm::ui::ArchiveMediaInfo media;
  QString error;
  if (!hm::ui::ParseArchiveMediaInfo(output, &media, &error))
    throw std::runtime_error(error.toStdString());
  return media;
}

// Keep one checked descriptor alive for the whole decoder/capture lifetime.
// No archive copy, symlink or hardlink is retained by the private run.
class PinnedArchive {
 public:
  PinnedArchive(const Request& request, const QString& key, bool portable = false) {
    const auto source = request.runtime.value(key).toObject();
    const auto name = RequiredString(source, "path", 4096);
    const fs::path original(name.toStdString());
    require(
        original.is_absolute() && original.lexically_normal() == original && request.authorized_media.size() == 1 &&
            request.authorized_media.at(0).isString() && request.authorized_media.at(0).toString() == name,
        "Highlights require exactly their frozen authorized archive");
    expected_ = source.value("identity").toObject();
    require(expected_.size() == (portable ? 4 : 5), "Archive identity is incomplete");
    int descriptor = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(descriptor >= 0, "Cannot open the archive filesystem root");
    require(pinned_.open(descriptor, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle), "Cannot own archive root");
    for (auto component = original.begin(); component != original.end(); ++component) {
      if (*component == original.root_directory())
        continue;
      require(*component != "." && *component != "..", "Invalid archive path");
      const bool last = std::next(component) == original.end();
      descriptor = ::openat(
          pinned_.handle(), component->c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (last ? O_NONBLOCK : O_DIRECTORY));
      require(descriptor >= 0, "Cannot open the frozen archive without following links");
      pinned_.close();
      require(pinned_.open(descriptor, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle), "Cannot own archive input");
    }
    if (portable) {
      const auto actual = Identity();
      auto portable_actual = actual;
      portable_actual.remove("dev");
      require(expected_ == portable_actual, "Immutable camera source changed before processing");
      // Admission owns immutable upload UUID paths on the shared storage namespace.
      // Bind the exact opened descriptor locally; device numbers differ across mounts.
      expected_ = actual;
    }
    Verify();
    path_ = fs::path("/proc") / std::to_string(::getpid()) / "fd" / std::to_string(pinned_.handle());
  }
  QJsonObject Identity() const {
    struct stat info{};
    require(::fstat(pinned_.handle(), &info) == 0 && S_ISREG(info.st_mode), "Archive is not a regular file");
    const QJsonObject actual{
        {"dev", QString::number(info.st_dev)},
        {"ino", QString::number(info.st_ino)},
        {"size", QString::number(info.st_size)},
        {"mtime_ns", QString::number(qint64(info.st_mtim.tv_sec) * 1000000000 + info.st_mtim.tv_nsec)},
        {"ctime_ns", QString::number(qint64(info.st_ctim.tv_sec) * 1000000000 + info.st_ctim.tv_nsec)}};
    return actual;
  }
  void Verify() const {
    require(Identity() == expected_, "Archive identity changed before or during processing");
  }
  const fs::path& path() const {
    return path_;
  }

 private:
  QFile pinned_;
  QJsonObject expected_;
  fs::path path_;
};

hm::ui::ArchiveMediaInfo card_archive(const Request& request) {
  const PinnedArchive pinned(request, "archive_probe");
  const auto media = probe(pinned.path(), true);
  pinned.Verify();
  return media;
}

hm::ui::HighlightPlan load_plan(const Request& request, const PinnedArchive* archive = nullptr) {
  require(request.payload.value("plan").isObject(), "Expected a native highlight plan");
  auto json = request.payload.value("plan").toObject();
  // The worker resolves artifact IDs. No saved desktop absolute paths can leak
  // into this run's media/assets, including recorded annotation bindings.
  json.insert("archive_path", request.payload.value("archive_path").toString());
  const auto path = request.root / "highlight-plan.json";
  WriteObject(path, json);
  hm::ui::HighlightPlan plan;
  QString error;
  if (!hm::ui::LoadHighlightPlan(qs(path), &plan, &error))
    throw std::runtime_error(error.toStdString());
  if (!plan.archive_path.isEmpty()) {
    require(!archive || plan.archive_path == "inputs/archive.mp4", "Unexpected frozen archive marker");
    plan.archive_path = qs(archive ? archive->path() : Contained(request.root, plan.archive_path));
  } else {
    require(!archive, "A frozen archive requires an explicit plan binding");
  }
  for (auto& item : plan.intervals) {
    for (auto* logo : {&item.card.logo_a, &item.card.logo_b})
      if (!logo->isEmpty())
        *logo = qs(Contained(request.root, *logo));
    for (auto& annotation : item.annotations) {
      if (!annotation.database.isEmpty())
        annotation.database = qs(Contained(request.root, annotation.database));
      if (!annotation.archive_path.isEmpty()) {
        require(!archive || annotation.archive_path == "inputs/archive.mp4", "Unexpected tracked archive marker");
        annotation.archive_path = qs(archive ? archive->path() : Contained(request.root, annotation.archive_path));
      }
    }
  }
  return plan;
}

QJsonObject highlights(const Request& request, QJsonArray& artifacts) {
  if (request.operation == "highlight-scoreboard-goals") {
    // The desktop's clips for the goals of a run's scoreboard timeline, for the browser's Highlights to merge.
    // The service stages the run's published timeline inside the request's own workspace and names the archive
    // the clips are for; the game's saved scoreboard gives the team names. It reads that file and no video.
    for (const auto& key : request.payload.keys())
      require(
          key == "timeline" || key == "game_id" || key == "start_time_ms" || key == "earliest_ms",
          "Unknown scoreboard goals field");
    const auto integer = [&](const char* key) {
      const auto value = request.payload.value(key);
      const double number = value.toDouble(-1);
      require(
          value.isDouble() && number >= 0 && number <= 9007199254740991.0 && number == std::floor(number),
          std::string(key) + " must be a nonnegative whole number of milliseconds");
      return static_cast<qint64>(number);
    };
    hm::ui::ArchiveEntry archive;
    archive.game_id = RequiredString(request.payload, "game_id", 255);
    // An archive whose start the service does not know takes the timeline its number names.
    archive.start_time_known = request.payload.contains("start_time_ms");
    if (archive.start_time_known)
      archive.start_time_ms = integer("start_time_ms");
    const auto timeline = Contained(request.root, RequiredString(request.payload, "timeline"));
    const auto goals = hm::ui::LoadScoreboardGoalClips(qs(timeline), qs(request.game), archive, integer("earliest_ms"));
    require(goals.error.isEmpty(), goals.error.toStdString());
    QJsonArray clips;
    for (const auto& clip : goals.clips)
      clips.append(
          QJsonObject{
              {"event_id", clip.event_id},
              {"label", clip.label},
              {"event_mode", clip.event_mode},
              {"event_ms", clip.event_ms},
              {"duration_ms", clip.duration_ms},
              {"start_ms", clip.start_ms},
              {"end_ms", clip.end_ms}});
    return {{"clips", clips}};
  }
  if (request.operation == "highlight-archive-info") {
    require(request.payload.isEmpty(), "Archive inspection accepts only its frozen probe");
    const auto media = card_archive(request);
    require(
        std::isfinite(media.duration_seconds) && media.duration_seconds >= 0 &&
            media.duration_seconds < 9007199254740.0 && std::isfinite(media.frame_rate) && media.frame_rate >= 0 &&
            media.frame_rate <= 1000000 && !media.video_codec.isEmpty() && media.video_codec.size() <= 128,
        "Archive information exceeds its metadata bounds");
    return {
        {"width", media.width},
        {"height", media.height},
        {"video_codec", media.video_codec},
        {"has_audio", media.has_audio},
        {"frame_rate", media.frame_rate},
        {"duration_ms", static_cast<qint64>(std::llround(media.duration_seconds * 1000.0))}};
  }
  std::optional<PinnedArchive> archive;
  if (request.runtime.contains("archive_input"))
    archive.emplace(request, "archive_input");
  auto plan = load_plan(request, archive ? &*archive : nullptr);
  if (request.operation == "highlight-card-preview") {
    require(
        plan.intervals.size() == 1 && plan.intervals.front().is_card && !request.payload.contains("selected_indices"),
        "Card preview requires exactly one authored card");
    require(plan.archive_path.isEmpty(), "Card preview accepts only its frozen archive probe");
    QSize output_size;
    if (request.runtime.contains("archive_probe")) {
      const auto media = card_archive(request);
      output_size = QSize(media.width, media.height);
    }
    QImage image;
    QString error;
    require(!interrupted, "cancelled");
    if (!hm::ui::RasterHighlightCard(plan.intervals.front().card, qs(request.root), &image, &error, output_size))
      throw std::runtime_error(error.toStdString());
    // Without an archive, use the same intrinsic card canvas as the Qt editor.
    if (!output_size.isValid())
      output_size = image.size();
    require(!interrupted, "cancelled");
    const auto path = request.root / "highlight-card.png";
    require(!fs::exists(path), "Refusing to replace an existing card preview");
    QSaveFile output(qs(path));
    require(output.open(QIODevice::WriteOnly), "Cannot create the card preview");
    require(
        image.save(&output, "PNG") && output.flush() && ::fsync(output.handle()) == 0 && output.commit(),
        "Cannot publish the card preview");
    artifacts.append(Artifact(request, path, "image"));
    return {
        {"preview", "highlight-card.png"},
        {"width", image.width()},
        {"height", image.height()},
        {"source_width", output_size.width()},
        {"source_height", output_size.height()}};
  }
  QVector<hm::ui::HighlightInterval> selected;
  if (request.payload.contains("selected_indices")) {
    require(request.payload.value("selected_indices").isArray(), "Expected selected item indices");
    std::set<int> seen;
    for (const auto item : request.payload.value("selected_indices").toArray()) {
      require(item.isDouble() && item.toDouble() == item.toInt(-1), "Invalid selected item");
      const int index = item.toInt(-1);
      require(
          index >= 0 && index < plan.intervals.size() && seen.insert(index).second,
          "Invalid or duplicate selected item");
      selected.push_back(plan.intervals[index]);
    }
  } else {
    selected = plan.intervals;
  }
  qint64 duration = 0;
  for (const auto& item : selected)
    duration += hm::ui::HighlightItemDuration(item);
  const qint64 limit = request.operation == "highlight-preview" ? 30000 : 86400000;
  require(duration > 0 && duration <= limit, "Reel duration exceeds this operation's limit");
  hm::ui::HighlightReelPipeline::Request job;
  job.prefer_h264 = true;
  job.archive_path = plan.archive_path;
  job.asset_root = qs(request.root);
  const bool live = request.operation == "highlight-live-preview";
  if (request.payload.contains("inspect_game_ms")) {
    require(live, "Authored frame inspection requires live preview");
    job.inspect_game_ms = integer(request.payload, "inspect_game_ms", 0, 86400000, -1);
  }
  if (!job.archive_path.isEmpty())
    job.media = probe(job.archive_path.toStdString(), archive.has_value());
  else {
    job.media.width = 1920;
    job.media.height = 1080;
    job.media.frame_rate = 30;
  }
  if (live) {
    require(request.payload.value("loop").isBool(), "Live highlight preview requires an explicit loop choice");
    require(preview_port, "Live highlight preview requires a supervisor-assigned signaling port");
    auto config = std::make_shared<hm::ui::HighlightWebPreviewConfig>();
    config->options = take(hm::preview::ReadWebPreviewOptions(take(hm::baseline_config::load()).values));
    config->run = request.run_id;
    config->port = preview_port;
    config->stun_server = config->options.stun_server;
    job.web_preview = config;
    job.loop = request.payload.value("loop").toBool();
    const auto& o = config->options;
    const QJsonObject descriptor{
        {"version", 1},
        {"run", text(request.run_id)},
        {"stage", 0},
        {"topology", "1"},
        {"operation", "1"},
        {"channel", "program"},
        {"channels", QJsonArray{"program"}},
        {"width", int(o.width)},
        {"height", int(o.height)},
        {"seek", false},
        {"receiptLimits",
         QJsonObject{{"maxFrames", int(o.browser_max_frames)}, {"maxAgeMs", int(o.browser_max_age_ms)}}}};
    QJsonObject session{
        {"version", 1},
        {"kind", "session"},
        {"run", text(request.run_id)},
        {"stage", 0},
        {"generation", 1},
        {"presentation", descriptor}};
    if (job.inspect_game_ms >= 0) {
      const auto size = hm::ui::HighlightReelPipeline::PreviewSize(job.media, o.width, o.height);
      session.insert(
          "inspection",
          QJsonObject{{"game_ms", job.inspect_game_ms}, {"width", size.width()}, {"height", size.height()}});
    }
    WriteRecord("HSTREAM_HIGHLIGHT_PREVIEW", session);
  } else {
    require(!preview_port, "A signaling port is only valid for live highlight or camera preview");
    job.output_path = qs(request.root / "highlights.mp4");
    require(!fs::exists(job.output_path.toStdString()), "Refusing to replace an existing reel output");
  }
  job.items = selected;
  job.archive_offset_ms = integer(request.payload, "archive_offset_ms", 0, 86400000, 0);
  hm::ui::HighlightReelPipeline pipeline;
  QString error;
  if (!pipeline.Start(std::move(job), &error))
    throw std::runtime_error(error.toStdString());
  while (true) {
    if (interrupted)
      pipeline.Cancel();
    const auto status = pipeline.Poll();
    if (archive)
      archive->Verify();
    if (live) {
      // The reel's threads open the preview's encoder once and a decoder twice
      // for every clip, on a streaming thread and on its worker, and the SDK
      // says so on stdout each time, at every pass of a loop: the state is
      // written with the stream locked.
      WriteRecord(
          "HSTREAM_HIGHLIGHT_PREVIEW",
          QJsonObject{
              {"version", 1},
              {"kind", "state"},
              {"run", text(request.run_id)},
              {"stage", 0},
              {"generation", 1},
              {"position_ms", status.position_ms},
              {"duration_ms", duration},
              {"item", status.item},
              {"waiting", status.waiting_for_browser},
              {"finished", status.finished},
              {"presented", QString::number(status.presented_frames)}});
    }
    if (status.finished) {
      require(!status.cancelled && !interrupted, "cancelled");
      require(status.error.isEmpty(), status.error.toStdString());
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if (!live)
    artifacts.append(Artifact(request, request.root / "highlights.mp4", "video"));
  return {{"duration_ms", duration}, {"items", selected.size()}};
}

hm::stitching::CalibrationMatchSet matches(const Request& request, bool edit) {
  auto payload = request.payload;
  if (!edit && payload.value("fingerprint").toString().isEmpty()) {
    const auto config = YAML::LoadFile((request.game / "_hockeymon/config.yaml").string());
    const auto snapshot = config["hstream_ui"]["stitching_calibration"]["match_snapshot"].as<std::string>("");
    require(
        !snapshot.empty(),
        "This calibration has no editable control-point snapshot. Run stitching preparation again with match inspection enabled.");
    payload.insert("fingerprint", text(snapshot));
  }
  auto saved = take(hm::stitching::LoadCalibrationMatches(request.game, fingerprint(payload).toStdString()));
  for (const auto& frame : saved.frames)
    for (const auto& image : frame.images)
      Relative(request, image);
  if (!edit)
    return saved;
  require(request.payload.value("frames").isArray(), "Expected edited match frames");
  std::set<int> seen;
  for (const auto raw : request.payload.value("frames").toArray()) {
    require(raw.isObject(), "Expected edited frame object");
    const auto frame = raw.toObject();
    const int index = integer(frame, "index", 0, saved.frames.size() - 1, -1);
    require(index >= 0 && seen.insert(index).second, "Invalid or duplicated frame index");
    require(frame.value("matches").isArray(), "Expected point correspondences");
    const auto points = frame.value("matches").toArray();
    require(std::size_t(points.size()) <= hm::stitching::kMaximumEditableMatchesPerPair, "Too many control points");
    auto& destination = saved.frames[index];
    destination.matches.clear();
    for (const auto raw_point : points) {
      require(raw_point.isObject(), "Expected point correspondence object");
      const auto point = raw_point.toObject();
      hm::stitching::FeatureMatch pair;
      int camera = 0;
      for (const auto key : {"left", "right"}) {
        require(point.value(key).isArray(), "Expected original-camera pixel coordinates");
        const auto xy = point.value(key).toArray();
        require(xy.size() == 2 && xy[0].isDouble() && xy[1].isDouble(), "Expected two pixel coordinates");
        const double x = xy[0].toDouble(), y = xy[1].toDouble();
        require(
            std::isfinite(x) && std::isfinite(y) && x >= 0 && y >= 0 && x < destination.sizes[camera].width &&
                y < destination.sizes[camera].height,
            "Point is outside original camera image");
        (camera++ ? pair.right : pair.left) = cv::Point2f(x, y);
      }
      pair.score = Number(point, "score", 0, 1, 1);
      pair.left_index = integer(point, "left_index", -1, std::numeric_limits<int>::max(), -1);
      pair.right_index = integer(point, "right_index", -1, std::numeric_limits<int>::max(), -1);
      destination.matches.push_back(pair);
    }
  }
  return saved;
}
QJsonObject matches_result(
    const Request& request,
    const hm::stitching::CalibrationMatchSet& saved,
    QJsonArray& artifacts) {
  QJsonArray frames;
  for (std::size_t index = 0; index < saved.frames.size(); ++index) {
    const auto& frame = saved.frames[index];
    QJsonArray points, images, sizes, source_seconds, source_identity, source_names;
    for (int camera = 0; camera < 2; ++camera) {
      images.append(text(Relative(request, frame.images[camera])));
      sizes.append(QJsonArray{frame.sizes[camera].width, frame.sizes[camera].height});
      artifacts.append(Artifact(request, frame.images[camera], "image"));
      source_seconds.append(frame.source_seconds[camera]);
      source_names.append(text(fs::path(frame.source_paths[camera]).filename().string()));
      source_identity.append(
          QString::fromLatin1(
              QCryptographicHash::hash(
                  QByteArray::fromStdString(frame.source_paths[camera]), QCryptographicHash::Sha256)
                  .toHex()));
    }
    for (const auto& pair : frame.matches)
      points.append(
          QJsonObject{
              {"left", QJsonArray{pair.left.x, pair.left.y}},
              {"right", QJsonArray{pair.right.x, pair.right.y}},
              {"score", pair.score},
              {"left_index", pair.left_index},
              {"right_index", pair.right_index}});
    frames.append(
        QJsonObject{
            {"index", int(index)},
            {"images", images},
            {"sizes", sizes},
            {"matches", points},
            {"source_seconds", source_seconds},
            {"source_identity", source_identity},
            {"source_names", source_names}});
  }
  return {
      {"fingerprint", text(saved.fingerprint)},
      {"input_fingerprint", text(saved.input_fingerprint)},
      {"manual", saved.manual},
      {"frames", frames}};
}

QJsonObject editable_matches_result(const Request& request, const Request& source, QJsonArray& artifacts) {
  const auto saved = matches(source, false);
  const auto automatic = saved.manual
      ? take(hm::stitching::LoadCalibrationMatches(source.game, saved.automatic_fingerprint, false))
      : saved;
  bool compatible = !saved.frames.empty() && saved.frames.size() == automatic.frames.size() &&
      saved.input_fingerprint == automatic.input_fingerprint;
  for (size_t i = 0; compatible && i < saved.frames.size(); ++i)
    compatible = saved.frames[i].sizes == automatic.frames[i].sizes &&
        saved.frames[i].source_paths == automatic.frames[i].source_paths &&
        saved.frames[i].source_seconds == automatic.frames[i].source_seconds &&
        (!saved.input_fingerprint.empty() || saved.frames[i].images == automatic.frames[i].images);
  auto result = matches_result(request, saved, artifacts);
  result.insert("match_editor_version", 1);
  result.insert("automatic", matches_result(request, automatic, artifacts));
  result.insert("automatic_compatible", compatible);
  result.insert(
      "editor_limits",
      QJsonObject{
          {"maximum_matches_per_pair", int(hm::stitching::kMaximumEditableMatchesPerPair)},
          // Retain the numeric contract for older editors. Any representable file size is supported.
          {"maximum_image_bytes", std::numeric_limits<qint64>::max()},
          {"maximum_image_pixels", qint64(hm::stitching::kMaximumEditableImagePixels)},
          {"maximum_image_dimension", hm::stitching::kMaximumEditableImageDimension}});
  return result;
}

QJsonObject read_camera_optics(const Request& request) {
  require(request.payload.size() == 1 && request.payload.value("camera").isObject(), "Expected camera optics controls");
  const auto camera = request.payload.value("camera").toObject();
  const std::set<QString> allowed{
      "camera_config", "camera_fov", "input_lens", "camera_automation", "input_cameras", "input_start_times"};
  for (auto item = camera.begin(); item != camera.end(); ++item)
    require(allowed.count(item.key()), "Unsupported camera optics control");
  auto config = YAML::Clone(take(hm::baseline_config::load()).values);
  YAML::Node controls;
  controls["stitching"] = YAML::Load(QJsonDocument(camera).toJson().toStdString());
  merge_settings(config, controls);
  const auto current_selection = take(hm::stitching::read_stitch_camera_selection(config));
  std::unique_ptr<hm::stitching::GameConfigTransactionLock> snapshot;
  YAML::Node saved_orientation;
  if (request.runtime.value("saved_orientation").toBool() || request.runtime.value("saved_optics").toBool()) {
    snapshot = take(hm::stitching::GameConfigTransactionLock::TryAcquireSnapshot(request.game));
    const auto path = Contained(request.game, "_hockeymon/config.yaml");
    require(fs::file_size(path) <= 4 * 1024 * 1024, "Saved optics config exceeds its input limit");
    saved_orientation = YAML::LoadFile(path.string())["game"]["videos"];
  }
  if (request.runtime.value("saved_optics").toBool()) {
    const auto path = Contained(request.game, "_hockeymon/config.yaml");
    require(fs::file_size(path) <= 4 * 1024 * 1024, "Saved optics config exceeds its input limit");
    const auto saved = YAML::LoadFile(path.string())["stitching"];
    require(saved && saved.IsMap() && saved["auto_input_lens_frozen"].as<bool>(false), "Saved optics are not frozen");
    for (const auto& key : allowed)
      if (const auto value = saved[key.toStdString()]; value)
        config["stitching"][key.toStdString()] = YAML::Clone(value);
    auto saved_selection = take(hm::stitching::read_stitch_camera_selection(config));
    require(saved_selection.same_automation(current_selection), "Saved optics policy changed");
    saved_selection = hm::stitching::merge_stitch_camera_snapshot(saved_selection, current_selection);
    hm::stitching::write_stitch_camera_selection(config, saved_selection);
    config["stitching"]["auto_input_lens_frozen"] = true;
  }
  const auto selection = take(hm::stitching::read_stitch_camera_selection(config));
  require(request.runtime.value("optics_media").isArray(), "Expected private optics media");
  const auto media = request.runtime.value("optics_media").toArray();
  require(media.size() <= 10000 && media.size() == request.authorized_media.size(), "Invalid optics media count");
  // The metadata reader follows only these private aliases to descriptor-pinned
  // originals. It never decodes frames, copies video, or trusts a saved path.
  QTemporaryDir temporary(qs(request.root / ".optics-inputs-XXXXXX"));
  require(temporary.isValid(), "Cannot create private optics input aliases");
  const fs::path game(temporary.path().toStdString());
  std::vector<std::unique_ptr<PinnedArchive>> pinned;
  std::set<QString> originals, aliases;
  QJsonObject source_timing;
  const auto timing_timeout_ms = config["hstream_ui"]["runtime_controls"]["stop_timeout_ms"].as<int64_t>();
  require(
      timing_timeout_ms > 0 && timing_timeout_ms <= std::numeric_limits<int>::max(), "Invalid camera metadata timeout");
  const auto timing_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timing_timeout_ms);
  config["hstream_ui"]["video_roles"] = YAML::Node(YAML::NodeType::Map);
  config["game"].remove("videos");
  for (const auto& entry : media) {
    require(!interrupted && entry.isObject(), "Optics metadata read cancelled or invalid");
    const auto source = entry.toObject();
    require(source.size() == 4, "Invalid private optics source");
    const auto original = RequiredString(source, "path", 4096);
    const auto relative = RequiredString(source, "relative", 1024);
    const auto role = RequiredString(source, "role", 16);
    require(
        (role == "auto" || role == "left" || role == "right" || role == "center") &&
            originals.insert(original).second && aliases.insert(relative).second &&
            request.authorized_media.contains(original),
        "Invalid authorized optics source");
    Request input = request;
    input.authorized_media = QJsonArray{original};
    input.runtime =
        QJsonObject{{"optics_source", QJsonObject{{"path", original}, {"identity", source.value("identity")}}}};
    auto owner = std::make_unique<PinnedArchive>(input, "optics_source");
    const auto destination = Contained(game, relative, false);
    require(
        destination != game && !fs::exists(destination) && !fs::is_symlink(destination), "Overlapping optics alias");
    fs::create_directories(destination.parent_path());
    fs::create_symlink(owner->path(), destination);
    const auto remaining_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(timing_deadline - std::chrono::steady_clock::now())
            .count();
    const auto track = hm::ui::ReadSourceCameraTrack(qs(destination), remaining_ms, [] { return interrupted != 0; });
    if (track.ok()) {
      source_timing.insert(
          relative,
          QJsonObject{
              {"start_ns", QString::number(track->start_ns)}, {"duration_ns", QString::number(track->duration_ns)}});
    } else {
      // Timing is advisory to optics. Retain the per-file failure without
      // exposing private paths or inventing a whole-container video duration.
      source_timing.insert(relative, QJsonObject{{"error", "This recording's video timeline could not be read."}});
    }
    if (role != "auto")
      config["hstream_ui"]["video_roles"][role.toStdString()].push_back(destination.string());
    pinned.push_back(std::move(owner));
  }
  auto resolved = hm::stitching::ReadAutoInputLensForGame(game, config, selection, true);
  if (saved_orientation && saved_orientation.IsMap())
    for (const char* role : {"left", "right"}) {
      const auto chapters = saved_orientation[role];
      if (!chapters || !chapters.IsSequence() || chapters.size() == 0 || !chapters[0].IsScalar())
        continue;
      const auto source = chapters[0].as<std::string>();
      // Only workspace-relative, admitted source identities may name a side.
      if (aliases.count(text(source)) && resolved.source_metadata.count(source))
        resolved.source_metadata[source].role = role;
    }
  for (const auto& input : pinned)
    input->Verify();
  require(!interrupted, "Optics metadata read cancelled");
  QJsonObject source_metadata;
  for (const auto& [source, value] : resolved.source_metadata) {
    QJsonObject details{
        {"role", text(value.role)},
        {"message", text(value.message)},
        {"fov_message", text(value.fov_message)},
        {"lens_message", text(value.lens_message)},
        {"recording_message", text(value.recording_message)},
        {"mismatch", value.mismatch},
        {"recording_metadata_found", value.recording_metadata_found},
        {"horizontal_fov_from_mp4", value.horizontal_fov_from_mp4},
        {"vertical_fov_from_mp4", value.vertical_fov_from_mp4},
        {"lens_from_mp4", value.lens_from_mp4}};
    if (value.recording_size)
      details.insert("recording_size", QJsonArray{(*value.recording_size)[0], (*value.recording_size)[1]});
    source_metadata.insert(text(source), details);
  }
  return {
      {"version", 1},
      {"source_metadata", source_metadata},
      {"source_timing", source_timing},
      {"panorama", resolved.panorama},
      {"camera_details", text(resolved.camera_details)},
      {"camera", camera_json(resolved.camera)},
      {"message", text(resolved.message)},
      {"fov_message", text(resolved.fov_message)},
      {"lens_message", text(resolved.lens_message)},
      {"recording_message", text(resolved.recording_message)},
      {"recording_metadata_found", resolved.recording_metadata_found},
      {"horizontal_fov_from_mp4", resolved.horizontal_fov_from_mp4},
      {"vertical_fov_from_mp4", resolved.vertical_fov_from_mp4},
      {"lens_from_mp4", resolved.lens_from_mp4},
      {"detected", resolved.detected},
      {"mismatch", resolved.mismatch}};
}

void run_process(
    const QString& program,
    const QStringList& arguments,
    const QString& directory,
    const QProcessEnvironment& environment) {
  QProcess process;
  process.setWorkingDirectory(directory);
  process.setProcessEnvironment(environment);
  hm::experiment::forward_job_output(process);
  process.start(program, arguments);
  require(process.waitForStarted(5000), "Could not start native experiment process");
  auto stopped_at = std::chrono::steady_clock::time_point::max();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::hours(6);
  while (process.state() != QProcess::NotRunning) {
    process.waitForFinished(100);
    const auto now = std::chrono::steady_clock::now();
    if ((interrupted || now > deadline) && stopped_at == std::chrono::steady_clock::time_point::max()) {
      process.terminate();
      stopped_at = now;
    }
    if (stopped_at != std::chrono::steady_clock::time_point::max() && now - stopped_at > std::chrono::seconds(5)) {
      process.kill();
      process.waitForFinished(5000);
      throw std::runtime_error("Native experiment cancelled or exceeded its limit");
    }
  }
  require(!interrupted, "cancelled");
  require(
      process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
      "Native experiment process failed; inspect the run log");
}

void run_experiment(const Request& request, const StitchingExperimentWorkspace& saved, bool complete = true) {
  hm::experiment::run_experiment(request, saved, run_process, complete);
}

QJsonObject experiments(const Request& request, QJsonArray& artifacts) {
  if (request.operation == "experiment-create" || request.operation == "experiment-edit" ||
      request.operation == "experiment-prepare-edit" || request.operation == "experiment-save-matches" ||
      request.operation == "experiment-recover") {
    fs::create_directories(request.root / "experiments");
    const int sequence = integer(request.payload, "sequence", 1, 1024, 1);
    StitchingExperimentWorkspace created;
    if (request.operation == "experiment-create" || request.operation == "experiment-recover") {
      std::vector<fs::path> authorized_media;
      require(request.authorized_media.size() <= 10000, "Too many authorized media inputs");
      for (const auto& value : request.authorized_media) {
        require(value.isString() && !value.toString().contains(QChar(0)), "Invalid authorized media path");
        authorized_media.emplace_back(value.toString().toStdString());
      }
      fs::path source_game = request.game;
      if (request.operation == "experiment-create" && request.payload.contains("source_workspace")) {
        auto source = request;
        source.payload["workspace"] = request.payload.value("source_workspace");
        source_game = workspace(source).game_directory;
      }
      auto candidate_settings = settings(
          request.payload.value("settings").toObject(),
          YAML::LoadFile((source_game / "_hockeymon/config.yaml").string()));
      if (!candidate_settings.player_scan_playback_start)
        candidate_settings.player_scan_playback_start =
            hm::config::PlaybackStartTime(take(hm::baseline_config::load()).values);
      created = take(CreateStagedStitchingExperimentWorkspace(
          source_game,
          request.root / "experiments",
          candidate_settings,
          sequence,
          authorized_media,
          !request.payload.value("settings").toObject().value("camera").toObject().isEmpty()));
    } else if (request.operation == "experiment-prepare-edit") {
      created = take(CreateStitchingExperimentEditableCopy(workspace(request), request.root / "experiments", sequence));
    } else {
      const auto saved = workspace(request);
      auto source = request;
      source.game = saved.game_directory;
      created = take(CreateEditedStitchingExperimentWorkspace(
          saved,
          request.root / "experiments",
          fingerprint(request.payload).toStdString(),
          matches(source, true),
          sequence));
    }
    if (request.operation == "experiment-create" || request.operation == "experiment-edit") {
      const auto selection =
          take(ReusableStitchingExperimentSelectionFingerprint(created.game_directory, created.settings));
      return {
          {"workspace", workspace_json(request, created)},
          {"state", "queued"},
          {"selection_available", !selection.empty()},
          {"materialized", hm::experiment::materialized(created)},
          {"selection_fingerprint", text(selection)}};
    }
    const bool recovering = request.operation == "experiment-recover";
    bool complete = false;
    try {
      run_experiment(request, created, !recovering);
      complete = !recovering;
    } catch (const std::exception&) {
      // Recovery prepares immutable original images even when automatic
      // matching cannot solve them. It never advertises a solved calibration.
      // Cancellation and ordinary Save & recalibrate failures remain failures.
      if (interrupted || (!recovering && request.operation != "experiment-prepare-edit"))
        throw;
    }
    auto source = request;
    source.game = created.game_directory;
    source.payload.remove("fingerprint");
    auto result = editable_matches_result(request, source, artifacts);
    result.insert("workspace", workspace_json(request, created));
    result.insert("state", complete ? "complete" : "editable");
    result.insert("calibration_complete", complete);
    const auto selection =
        take(ReusableStitchingExperimentSelectionFingerprint(created.game_directory, created.settings));
    result.insert("selection_available", !selection.empty());
    result.insert("selection_fingerprint", text(selection));
    return result;
  }
  const auto saved = workspace(request);
  if (request.operation == "experiment-scan" || request.operation == "experiment-reuse-selection") {
    auto companion_request = request;
    const bool scan = request.operation == "experiment-scan";
    const auto key = scan ? "baseline_workspace" : "selection_workspace";
    require(request.payload.value(key).isObject(), "Expected the owned frame-selection dependency");
    companion_request.payload.insert("workspace", request.payload.value(key));
    const auto companion = workspace(companion_request);
    if (scan) {
      const auto selected = hm::web::ScanExperimentFrames(request, companion, saved, run_process);
      return {
          {"workspace", workspace_json(request, saved)},
          {"state", selected.available ? "queued" : "unavailable"},
          {"selection_available", selected.available},
          {"selection_diagnostic", text(selected.diagnostic)}};
    }
    check(ReuseStitchingExperimentPlayerSelection(companion, saved));
    return {{"workspace", workspace_json(request, saved)}, {"state", "queued"}, {"selection_available", true}};
  }
  if (request.operation == "experiment-materialize") {
    hm::experiment::run_experiment(request, saved, run_process, false, true);
    const auto selection = take(ReusableStitchingExperimentSelectionFingerprint(saved.game_directory, saved.settings));
    return {
        {"workspace", workspace_json(request, saved)},
        {"state", "frozen"},
        {"materialized", true},
        {"inputs_available", true},
        {"selection_fingerprint", text(selection)}};
  }
  if (request.operation == "experiment-run") {
    run_experiment(request, saved);
    return {{"workspace", workspace_json(request, saved)}, {"state", "complete"}};
  }
  if (request.operation == "experiment-complete") {
    check(CompleteStitchingExperimentWorkspace(saved, request.payload.value("require_ice_mask").toBool(false)));
    return {{"workspace", workspace_json(request, saved)}, {"state", "complete"}};
  }
  if (request.operation == "experiment-promote") {
    std::optional<StitchingExperimentBlend> blend;
    if (request.payload.contains("blend")) {
      require(request.payload.value("blend").isObject(), "Experiment blend must be an object");
      const auto object = request.payload.value("blend").toObject();
      const auto mode = RequiredString(object, "mode");
      require(mode == "laplacian" || mode == "alpha" || mode == "gpu-hard-seam", "Invalid experiment blend mode");
      blend = StitchingExperimentBlend{mode.toStdString(), std::nullopt};
      if (object.contains("feather_fraction"))
        blend->feather_fraction = Number(object, "feather_fraction", 0, 1, 0);
    }
    // The game is a document the service staged for this job: it gets no record of calibration
    // inputs here, and the service compares the candidate with its project itself.
    check(PromoteStitchingExperiment(saved, request.game, blend, false));
    return {
        {"workspace", workspace_json(request, saved)},
        {"promoted", true},
        {"setup_preview", hm::web::ExportSavedCalibrationPreview(request, artifacts, [] { return interrupted != 0; })}};
  }
  const auto inspected = InspectStitchingExperimentFrames(saved);
  // A saved main calibration can outlive its captured-frame diagnostics, for
  // example after an alignment-preserving crop. Qt still permits playback of
  // that calibration and disables its frame inspector. Preserve that state
  // instead of rejecting the entire main workspace catalog entry.
  if (!inspected.ok() && !absl::IsNotFound(inspected.status()))
    check(inspected.status());
  StitchingExperimentFrameInspection inspection;
  if (inspected.ok()) {
    inspection = *inspected;
  } else {
    inspection.expected_pair_count = saved.settings.frame_count;
    inspection.source_validation = std::string(inspected.status().message());
  }
  QString editable_snapshot;
  const auto config = YAML::LoadFile((saved.game_directory / "_hockeymon/config.yaml").string());
  const auto snapshot = config["hstream_ui"]["stitching_calibration"]["match_snapshot"].as<std::string>("");
  if (!snapshot.empty()) {
    const auto editable = hm::stitching::LoadCalibrationMatches(saved.game_directory, snapshot);
    if (editable.ok())
      editable_snapshot = text(snapshot);
  }
  QJsonArray frames;
  for (const auto& frame : inspection.frames) {
    QJsonArray thumbnails, matches, sources, coverage, bands;
    for (const auto& path : frame.thumbnails) {
      if (!path.empty() && fs::exists(path)) {
        thumbnails.append(text(Relative(request, path)));
        artifacts.append(Artifact(request, path, "image"));
      } else {
        thumbnails.append(QJsonValue::Null);
      }
    }
    for (const auto& path : frame.match_images) {
      if (!path.empty() && fs::exists(path)) {
        matches.append(text(Relative(request, path)));
        artifacts.append(Artifact(request, path, "image"));
      } else {
        matches.append(QJsonValue::Null);
      }
    }
    for (size_t camera = 0; camera < frame.camera_paths.size(); ++camera)
      sources.append(
          QJsonObject{
              {"available", !frame.camera_paths[camera].empty()},
              // Browser users see the original media filename, never a worker path.
              {"name", text(fs::path(frame.camera_paths[camera]).filename().string())},
              {"source_seconds", frame.source_seconds[camera]},
              {"source_pts_ns", QString::number(frame.source_pts_ns[camera])},
              {"decoded_sequence", QString::number(frame.decoded_sequences[camera])}});
    for (const auto cell : frame.coverage)
      coverage.append(int(cell));
    for (const auto count : frame.size_band_counts)
      bands.append(int(count));
    frames.append(
        QJsonObject{
            {"timeline_ns", QString::number(frame.timeline_ns)},
            {"thumbnails", thumbnails},
            {"match_images", matches},
            {"sources", sources},
            {"coverage", coverage},
            {"size_band_counts", bands},
            {"eligible_people", int(frame.eligible_people)},
            {"quality", frame.quality}});
  }
  QJsonArray colors;
  for (const auto* color : kStitchingExperimentCoverageColors)
    colors.append(color);
  return {
      {"inspection_version", 1},
      {"inspection_available", inspected.ok()},
      {"workspace", workspace_json(request, saved)},
      {"editable", !editable_snapshot.isEmpty()},
      {"editable_snapshot", editable_snapshot},
      {"calibration_complete",
       config["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") == "complete"},
      {"fingerprint", text(inspection.fingerprint)},
      {"player_selected", inspection.player_selected},
      {"expected_pair_count", int(inspection.expected_pair_count)},
      {"anchor_ns", QString::number(inspection.anchor_ns)},
      {"coverage_grid",
       QJsonObject{
           {"columns", int(kStitchingExperimentCoverageColumns)},
           {"rows", int(kStitchingExperimentCoverageRows)},
           {"colors", colors}}},
      {"source_validation", text(inspection.source_validation)},
      {"frames", frames}};
}

QJsonObject tracks(const Request& request, QJsonArray& artifacts) {
  const auto database = qs(Contained(request.root, RequiredString(request.payload, "database")));
  QString error;
  if (request.operation == "track-runs") {
    QStringList games;
    if (!request.payload.value("game").toString().isEmpty()) {
      games.append(RequiredString(request.payload, "game", 255));
    } else {
      hm::recording::Database db(database.toStdString());
      db.Validate();
      hm::recording::Statement query(db.get(), "SELECT DISTINCT game_id FROM runs ORDER BY game_id LIMIT 1025");
      while (query.Next())
        games.append(text(query.Text(0)));
      require(games.size() <= 1024, "Telemetry database exceeds its game count bound");
    }
    QJsonArray result;
    for (const auto& game : games) {
      const auto runs = hm::ui::HighlightTrackingRuns(database, game, &error);
      require(error.isEmpty(), error.toStdString());
      for (const auto& run : runs) {
        require(result.size() < 10000, "Telemetry database exceeds its run count bound");
        result.append(run);
      }
    }
    return {{"runs", result}};
  }
  const auto route = RequiredString(request.payload, "route", 32);
  require(route == "program" || route == "stitched" || route == "program-full", "Unsupported archive geometry route");
  const auto run_id = RequiredString(request.payload, "run_id", 128);
  const auto offset = integer(request.payload, "pts_offset_ms", -86400000, 86400000, 0);
  if (request.operation == "track-choices") {
    QVector<hm::ui::HighlightTrackChoice> choices;
    if (!hm::ui::HighlightTrackingChoices(
            database, run_id, route, integer(request.payload, "game_ms", 0, 86400000, 0), offset, &choices, &error))
      throw std::runtime_error(error.toStdString());
    QJsonArray result;
    for (const auto& choice : choices)
      result.append(
          QJsonObject{
              {"id", choice.id},
              {"geometry", choice.geometry},
              {"seek", choice.seek},
              {"reset", choice.reset},
              {"source", choice.source},
              {"box", QJsonArray{choice.box.x(), choice.box.y(), choice.box.width(), choice.box.height()}}});
    return {{"choices", result}};
  }
  std::optional<PinnedArchive> archive_input;
  if (request.runtime.contains("archive_input"))
    archive_input.emplace(request, "archive_input");
  auto plan = load_plan(request, archive_input ? &*archive_input : nullptr);
  const int item = integer(request.payload, "item_index", 0, plan.intervals.size() - 1, -1);
  require(item >= 0, "Select a reel item");
  const int cue = integer(request.payload, "cue_index", 0, plan.intervals[item].annotations.size() - 1, -1);
  require(cue >= 0, "Select an annotation");
  auto& annotation = plan.intervals[item].annotations[cue];
  const auto selection = request.payload.value("choice").toObject();
  hm::ui::HighlightTrackChoice choice;
  choice.id = RequiredString(selection, "id", 128);
  choice.geometry = integer(selection, "geometry", 0, 9007199254740991LL, 0);
  choice.seek = integer(selection, "seek", 0, 9007199254740991LL, 0);
  choice.reset = integer(selection, "reset", 0, 9007199254740991LL, 0);
  choice.source = integer(selection, "source", 0, 9007199254740991LL, 0);
  annotation.database = database;
  annotation.run_id = run_id;
  annotation.telemetry_offset_ms = offset;
  annotation.archive_path = plan.archive_path;
  annotation.archive_origin_ms = integer(request.payload, "archive_offset_ms", 0, 86400000, 0);
  const QFileInfo archive(plan.archive_path);
  require(archive.isFile(), "The bound archive is missing");
  annotation.archive_size = archive.size();
  annotation.archive_mtime_ms = archive.lastModified().toMSecsSinceEpoch();
  if (!hm::ui::CaptureHighlightTrack(&annotation, choice, route, &error))
    throw std::runtime_error(error.toStdString());
  if (archive_input)
    archive_input->Verify();
  // Return portable run-relative markers rather than exposing pinned descriptors.
  plan.archive_path = archive_input ? "inputs/archive.mp4" : text(Relative(request, plan.archive_path.toStdString()));
  for (auto& interval : plan.intervals) {
    for (auto* logo : {&interval.card.logo_a, &interval.card.logo_b})
      if (!logo->isEmpty())
        *logo = text(Relative(request, logo->toStdString()));
    for (auto& mark : interval.annotations) {
      if (!mark.database.isEmpty())
        mark.database = text(Relative(request, mark.database.toStdString()));
      if (!mark.archive_path.isEmpty())
        mark.archive_path =
            archive_input ? "inputs/archive.mp4" : text(Relative(request, mark.archive_path.toStdString()));
    }
  }
  const auto path = request.root / "tracked-plan.json";
  if (!hm::ui::SaveHighlightPlan(qs(path), plan, &error))
    throw std::runtime_error(error.toStdString());
  artifacts.append(Artifact(request, path, "metadata"));
  return {{"plan", ReadObject(path)}};
}

QJsonArray trajectory(const std::vector<hm::playtracker_replay::Frame>& frames) {
  require(frames.size() <= 50000, "Replay exceeds its sample bound");
  QJsonArray result;
  for (const auto& frame : frames) {
    const auto box = [](const auto& value) -> QJsonValue {
      return value ? QJsonValue(QJsonArray{value->left, value->top, value->right, value->bottom}) : QJsonValue();
    };
    result.append(
        QJsonObject{
            {"sample_id", QString::number(frame.sample_id)},
            {"pts_ns", QString::number(frame.pts_ns)},
            {"fast", box(frame.fast)},
            {"follower", box(frame.follower)},
            {"left_rotation", frame.edge_rotation_left},
            {"right_rotation", frame.edge_rotation_right}});
  }
  return result;
}
QJsonObject replay(const Request& request) {
  hm::playtracker_replay::PrepareOptions options;
  options.manifest_path = Contained(request.root, RequiredString(request.payload, "database")).string();
  options.run_id = RequiredString(request.payload, "run_id", 128).toStdString();
  options.start_seconds = Number(request.payload, "start_seconds", 0, 86400, 0);
  options.duration_seconds = Number(request.payload, "duration_seconds", 0.001, 120, 10);
  auto session = take(hm::playtracker_replay::ReplaySession::Prepare(options));
  YAML::Node config;
  auto tracker = config["play-tracker"];
  tracker["live-boxes"].push_back(YAML::Node(YAML::NodeType::Map));
  tracker["hstream-apply-to-fast-box"] = request.payload.value("apply_to_fast_box").toBool(false);
  tracker["hstream-apply-to-follower-box"] = request.payload.value("apply_to_follower_box").toBool(true);
  tracker["hstream-runtime-tuning"] = YAML::Node(YAML::NodeType::Map);
  const auto tuning = request.payload.value("tuning").toObject();
  auto specs = tracking_control_specs([](const char*) { return 0; });
  const auto motion = motion_control_specs([](const char*) { return 0; });
  specs.insert(specs.end(), motion.begin(), motion.end());
  std::set<std::string> allowed;
  for (const auto& spec : specs) {
    if (!spec.runtime_key)
      continue;
    allowed.insert(spec.runtime_key);
    if (!tuning.contains(spec.runtime_key))
      continue;
    if (std::string(spec.runtime_key) == "cancel-stop-on-opposite-dir") {
      require(tuning.value(spec.runtime_key).isBool(), "Expected boolean camera tuning field");
      tracker["hstream-runtime-tuning"][spec.runtime_key] = tuning.value(spec.runtime_key).toBool();
    } else {
      const double value =
          Number(tuning, spec.runtime_key, double(spec.minimum) / spec.divisor, double(spec.maximum) / spec.divisor, 0);
      require(spec.divisor != 1 || std::floor(value) == value, "Expected integer camera tuning field");
      tracker["hstream-runtime-tuning"][spec.runtime_key] = value;
    }
  }
  for (const auto* key :
       {"ignore-largest-bbox-count",
        "ignore-oversized-bboxes",
        "oversized-bbox-percent",
        "ignore-referees",
        "ignore-goalies"}) {
    allowed.insert(key);
    if (!tuning.contains(key))
      continue;
    if (std::string(key) == "ignore-oversized-bboxes" || std::string(key) == "ignore-referees" ||
        std::string(key) == "ignore-goalies") {
      require(tuning.value(key).isBool(), "Expected boolean detection tuning field");
      tracker["hstream-runtime-tuning"][key] = tuning.value(key).toBool();
    } else if (std::string(key) == "ignore-largest-bbox-count") {
      tracker["hstream-runtime-tuning"][key] = int(integer(tuning, key, 0, 2147483647, 0));
    } else {
      tracker["hstream-runtime-tuning"][key] = Number(tuning, key, 0, 1000000, 0);
    }
  }
  for (auto it = tuning.begin(); it != tuning.end(); ++it)
    require(allowed.count(it.key().toStdString()), "Unsupported native camera tuning field");
  const auto parameters = take(DsPlayTrackerLoadRuntimeTuningContents(YAML::Dump(config)));
  const auto trial = take(session->RunTrial("Web experiment", parameters));
  return {
      {"canvas", QJsonArray{int(session->width()), int(session->height())}},
      {"provenance", text(session->provenance())},
      {"end_pts_ns", QString::number(session->end_pts_ns())},
      {"original", trajectory(session->original())},
      {"baseline", trajectory(session->baseline())},
      {"trial", trajectory(trial.frames)}};
}

void retain_calibration_artifacts(const Request& request, QJsonArray& artifacts) {
  if (request.operation == "rink-map-check")
    return;
  if (request.operation != "calibration-complete" && request.operation != "calibration-clean" &&
      request.operation != "calibration-controls-stage" && request.operation.rfind("matches-", 0) != 0 &&
      request.operation.rfind("experiment-", 0) != 0 && request.operation.rfind("rink-map-", 0) != 0 &&
      request.operation.rfind("calibration-view-", 0) != 0)
    return;
  std::size_t count = 0;
  for (const auto& directory : {request.game, request.root / "experiments"}) {
    if (!fs::exists(directory))
      continue;
    for (fs::recursive_directory_iterator iterator(directory), end; iterator != end; ++iterator) {
      const auto& path = iterator->path();
      if (iterator->is_symlink()) {
        iterator.disable_recursion_pending();
        continue;
      }
      const auto name = path.filename().string();
      if (request.operation != "calibration-clean" && iterator->is_directory() && name.size() > 3 &&
          name.rfind("cam", 0) == 0 &&
          std::all_of(name.begin() + 3, name.end(), [](unsigned char c) { return std::isdigit(c); })) {
        iterator.disable_recursion_pending();
        continue;
      }
      if (!iterator->is_regular_file() || iterator->file_size() == 0 || path.extension() == ".mp4" ||
          path.extension() == ".MP4" || name == ".lock" || name == "manifest.json" || name == ".manifest.lock" ||
          name.back() == '~')
        continue;
      require(++count <= 10000, "Calibration output exceeds its file count bound");
      const auto extension = path.extension().string();
      const QString kind = extension == ".png" || extension == ".jpg" || extension == ".tif" ? "image" : "metadata";
      artifacts.append(Artifact(request, path, kind));
    }
  }
}

QJsonObject detector_state(const YAML::Node& game, bool hockeymon) {
  const auto baseline = take(hm::baseline_config::load());
  const auto user = take(hm::user_config::load_snapshot());
  auto defaults = hm::config::MergeNodes(YAML::Clone(baseline.values), user.values, false);
  const auto models = hm::ui::ReadDetectorModels(defaults);
  const auto selected = hm::ui::ReadDetectorSelection(
      hm::config::MergeNodes(defaults, game, false),
      models,
      [&](const QString& name) { return QString::fromStdString((baseline.root / name.toStdString()).string()); },
      hockeymon);
  QJsonArray choices;
  for (const auto& model : models)
    choices.append(QJsonObject{{"id", model.id}, {"label", model.label}});
  const bool known_prepared =
      std::any_of(models.begin(), models.end(), [&](const auto& model) { return model.id == selected.prepared_model; });
  return {
      {"version", 1},
      {"models", choices},
      {"model", selected.model},
      {"precision", selected.precision},
      {"prepared_model", known_prepared ? selected.prepared_model : QString()},
      {"prepared", !selected.prepared_engine.isEmpty()}};
}

QJsonObject source_camera_preview(const Request& request) {
  require(
      preview_port && request.payload.size() == 2 && request.payload.contains("position_ms") &&
          request.payload.value("playing").isBool(),
      "Source camera preview requires an assigned port and initial playback state");
  const auto initial = integer(request.payload, "position_ms", 0, 86400000, 0);
  const auto sources = request.runtime.value("source_camera_inputs").toArray();
  require(!sources.isEmpty() && sources.size() <= 128, "Source camera requires a bounded chapter playlist");
  const auto baseline = take(hm::baseline_config::load()).values;
  const auto timeout = baseline["hstream_ui"]["runtime_controls"]["stop_timeout_ms"].as<qint64>();
  const auto state_interval = baseline["workflow"]["poll_interval_ms"].as<int>();
  require(state_interval > 0, "Source camera requires a positive state interval");
  require(timeout > 0, "Source camera requires a positive operation timeout");
  std::vector<std::unique_ptr<PinnedArchive>> owners;
  QStringList files;
  const auto directory = request.root / "source-camera-inputs";
  require(fs::create_directory(directory), "Source camera input directory already exists");
  for (int i = 0; i < sources.size(); ++i) {
    require(sources[i].isObject(), "Invalid source camera chapter");
    const auto source = sources[i].toObject();
    require(source.size() == 3, "Invalid source camera chapter fields");
    const auto path = RequiredString(source, "path", 4096);
    const auto extension = RequiredString(source, "extension", 8);
    require(
        extension == ".mp4" || extension == ".m4v" || extension == ".mkv" || extension == ".avi",
        "Unsupported source camera container");
    require(request.authorized_media.contains(path), "Source camera chapter is not authorized");
    auto input = request;
    input.authorized_media = QJsonArray{path};
    input.runtime = {{"source_camera", QJsonObject{{"path", path}, {"identity", source.value("identity")}}}};
    auto owner = std::make_unique<PinnedArchive>(input, "source_camera", true);
    const auto alias = directory / (std::to_string(i) + extension.toStdString());
    fs::create_symlink(owner->path(), alias);
    files.push_back(qs(alias));
    owners.push_back(std::move(owner));
  }
  hm::ui::HighlightWebPreviewConfig config;
  config.options = take(hm::preview::ReadWebPreviewOptions(baseline));
  config.run = request.run_id;
  config.port = preview_port;
  config.stun_server = config.options.stun_server;
  config.source_audio = take(hm::gst::ReadPacedPlaybackSettings(baseline));
  std::string error;
  auto output = MakeCameraExperimentWebPreviewOutput(config, &error);
  require(bool(output), error);
  hm::ui::SourceCameraPlayer player;
  QString message;
  require(player.Open(files, 0, timeout, &message, output), message.toStdString());
  player.Seek(initial);
  if (request.payload.value("playing").toBool())
    player.Play();
  const auto publish = [&](QJsonObject event) {
    event.insert("version", 1);
    event.insert("run", text(request.run_id));
    event.insert("stage", 0);
    event.insert("generation", 1);
    // The player opens its decoder inside calls this thread makes, so the SDK's
    // line stands between two events. An event is framed as the authored
    // preview's for another reason: one that starts no line of its own can
    // begin inside a diagnostic that another thread is writing, the
    // supervisor passes it over, and a lost acknowledgment is a command that
    // times out.
    WriteRecord("HSTREAM_SOURCE_CAMERA", event);
  };
  const auto& o = config.options;
  publish(
      {{"kind", "session"},
       {"presentation",
        QJsonObject{
            {"version", 1},
            {"run", text(request.run_id)},
            {"stage", 0},
            {"topology", "1"},
            {"operation", QString::number(output->PresentationOperation())},
            {"channel", "program"},
            {"channels", QJsonArray{"program"}},
            {"width", int(o.width)},
            {"height", int(o.height)},
            {"seek", true},
            {"receiptLimits",
             QJsonObject{{"maxFrames", int(o.browser_max_frames)}, {"maxAgeMs", int(o.browser_max_age_ms)}}}}}});
  std::string incoming;
  qint64 last_request = 0, pending = 0;
  auto deadline = std::chrono::steady_clock::now();
  auto next_state = deadline;
  while (!interrupted) {
    const auto state = player.Poll();
    require(state.error.isEmpty(), state.error.toStdString());
    const auto now = std::chrono::steady_clock::now();
    const bool acknowledge = pending && !state.seeking && state.ready;
    if (acknowledge)
      next_state = now;
    require(!pending || now < deadline, "Source camera command timed out");
    if (now >= next_state) {
      publish(
          {{"kind", "state"},
           {"position_ms", state.position_ms},
           {"duration_ms", state.duration_ms},
           {"playing", state.playing},
           {"seeking", state.seeking},
           {"ready", state.ready},
           {"operation", QString::number(output->PresentationOperation())}});
      next_state = now + std::chrono::milliseconds(state_interval);
    }
    if (acknowledge) {
      publish({{"kind", "ack"}, {"request", pending}, {"status", "ok"}});
      pending = 0;
    }
    pollfd descriptor{STDIN_FILENO, POLLIN, 0};
    const auto available = ::poll(&descriptor, 1, 10);
    require(available >= 0 || errno == EINTR, "Source camera command channel failed");
    if (available <= 0)
      continue;
    if (descriptor.revents & (POLLHUP | POLLERR | POLLNVAL))
      break;
    if (!(descriptor.revents & POLLIN))
      continue;
    char buffer[4096];
    const auto count = ::read(STDIN_FILENO, buffer, sizeof(buffer));
    if (count <= 0)
      break;
    incoming.append(buffer, count);
    require(incoming.size() <= 8192, "Source camera command exceeds its bound");
    while (true) {
      const auto newline = incoming.find('\n');
      if (newline == std::string::npos)
        break;
      const auto row = incoming.substr(0, newline);
      incoming.erase(0, newline + 1);
      QJsonParseError parsed;
      const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(row), &parsed);
      require(parsed.error == QJsonParseError::NoError && document.isObject(), "Invalid source camera command");
      const auto command = document.object();
      require(
          command.value("run").toString() == text(request.run_id) && command.value("generation").toInt() == 1,
          "Source camera command belongs to another run");
      require(command.contains("request"), "Source camera request sequence is missing");
      const auto sequence = integer(command, "request", 1, 2147483647, 0);
      require(sequence > last_request && !pending, "Source camera command ordering changed");
      const auto action = RequiredString(command, "action", 16);
      require(command.size() == (action == "seek" ? 5 : 4), "Unexpected source camera command fields");
      if (action == "play")
        player.Play();
      else if (action == "pause")
        player.Pause();
      else if (action == "seek") {
        require(command.contains("position_ms"), "Source camera seek position is missing");
        player.Seek(integer(command, "position_ms", 0, state.duration_ms - 1, -1));
      } else
        throw std::runtime_error("Unsupported source camera command");
      pending = last_request = sequence;
      deadline = now + std::chrono::milliseconds(timeout);
    }
  }
  player.Close();
  output.reset();
  for (const auto& owner : owners)
    owner->Verify();
  fs::remove_all(directory);
  return {{"closed", true}};
}

QJsonObject run_saved_calibration(const Request& request, QJsonArray& artifacts) {
  const bool still = request.operation == "calibration-still-read";
  std::vector<std::unique_ptr<PinnedArchive>> pins;
  YAML::Node pinned_config;
  std::optional<hm::stitching::StitchSourceSizes> recorded_sizes;
  bool compatible = true;
  bool check_orientation = false;
  if (request.runtime.contains("calibration_geometry")) {
    const auto version = integer(request.runtime, "calibration_geometry_version", 1, 2, 1);
    const auto entries = request.runtime.value("calibration_geometry").toArray();
    require(
        (version == 2 || entries.size() <= 2) && (!still || entries.size() == request.authorized_media.size()),
        "Invalid saved preview camera count");
    std::set<QString> roles, paths;
    hm::stitching::StitchSourceSizes calibrated{};
    int size_count = 0;
    check_orientation = version == 2;
    for (const auto& value : entries) {
      const auto entry = value.toObject();
      const auto original = RequiredString(entry, "path", 4096);
      const auto role = RequiredString(entry, "role", 8);
      const bool first = roles.insert(role).second;
      require(
          (role == "left" || role == "right") && (version == 2 || first) && paths.insert(original).second &&
              request.authorized_media.contains(original),
          "Invalid saved preview camera binding");
      Request source = request;
      source.authorized_media = QJsonArray{original};
      source.runtime = QJsonObject{{"camera", QJsonObject{{"path", original}, {"identity", entry.value("identity")}}}};
      auto pinned = std::make_unique<PinnedArchive>(source, "camera", version == 2);
      pinned_config["game"]["videos"][role.toStdString()].push_back(pinned->path().string());
      if (version == 1 || entry.contains("size")) {
        const auto size = entry.value("size").toArray();
        require(
            first && size.size() == 2 && size[0].toInt() > 0 && size[1].toInt() > 0, "Invalid saved camera dimensions");
        auto& expected = calibrated[role == "left" ? 0 : 1];
        expected = {size[0].toInt(), size[1].toInt()};
        ++size_count;
        if (version == 1) {
          const auto dimensions = hm::stitching::ReadRecordingSize(pinned->path());
          compatible &= dimensions.ok() && *dimensions == expected;
        }
      }
      pinned->Verify();
      pins.push_back(std::move(pinned));
    }
    compatible &= roles.size() == 2 && (size_count == 0 || size_count == 2);
    if (size_count == 2)
      recorded_sizes = calibrated;
  }
  const auto geometry_matches = [&](const YAML::Node& saved) {
    if (!compatible || !check_orientation)
      return compatible;
    if (saved.IsMap() && saved["stitching"])
      pinned_config["stitching"] = saved["stitching"];
    return hm::stitching::HuginProject::CheckSavedRecordingGeometry(request.game, pinned_config, recorded_sizes).ok();
  };
  const auto cancelled = [] { return interrupted != 0; };
  QJsonObject result;
  if (still) {
    result = hm::web::ReadSavedCalibrationStill(request, artifacts, cancelled, geometry_matches);
  } else {
    if (check_orientation && compatible) {
      const auto saved = hm::stitching::read_bounded_regular_file_no_follow(
          request.game / "_hockeymon/config.yaml", 4 * 1024 * 1024, "saved calibration settings");
      compatible = saved.ok() && geometry_matches(YAML::Load(*saved));
    }
    require(compatible, "The saved calibration uses different camera dimensions or display orientation");
    result = hm::web::RunSavedCalibration(request, artifacts, cancelled);
  }
  for (const auto& pin : pins)
    pin->Verify();
  return result;
}

std::vector<std::unique_ptr<PinnedArchive>> pin_scoreboard_media(const Request& request) {
  std::vector<std::unique_ptr<PinnedArchive>> pins;
  const auto media = request.runtime.value("scoreboard_media").toArray();
  require(
      !media.isEmpty() && media.size() <= 128 && media.size() == request.authorized_media.size(),
      "Incomplete scoreboard preview media");
  QSet<QString> admitted;
  for (const auto& item : media) {
    require(item.isObject(), "Invalid scoreboard preview media");
    const auto value = item.toObject();
    const auto path = RequiredString(value, "path", 4096);
    require(request.authorized_media.contains(path), "Scoreboard source was not admitted");
    require(!admitted.contains(path), "Duplicate scoreboard preview source");
    admitted.insert(path);
    Request bound = request;
    bound.authorized_media = QJsonArray{path};
    bound.runtime = QJsonObject{{"scoreboard_source", value}};
    auto pin = std::make_unique<PinnedArchive>(bound, "scoreboard_source");
    pins.push_back(std::move(pin));
  }
  return pins;
}

void publish_scoreboard_image(
    const Request& request,
    const hm::media::VideoStill& still,
    const char* name,
    QJsonArray& artifacts) {
  require(!interrupted, "Scoreboard preview cancelled");
  const auto path = request.root / name;
  require(!fs::exists(path) && !fs::is_symlink(path), "Scoreboard preview already exists");
  QImage image(still.rgba.data(), still.width, still.height, still.width * 4, QImage::Format_RGBA8888);
  QSaveFile output(qs(path));
  require(output.open(QIODevice::WriteOnly), "Cannot create scoreboard preview");
  require(
      image.save(&output, "PNG") && output.flush() && ::fsync(output.handle()) == 0 && output.commit(),
      "Cannot publish scoreboard preview");
  artifacts.append(Artifact(request, path, "image"));
}

QJsonObject scoreboard_camera_preview(const Request& request, QJsonArray& artifacts) {
  require(
      request.payload.size() == 2 && request.payload.contains("uri") && request.payload.contains("preview_time"),
      "Invalid scoreboard camera preview request");
  const auto baseline = take(hm::baseline_config::load()).values["rink"]["scoreboard"]["camera"];
  const auto seek =
      take(hm::scoreboard::ParseCameraStartOffset(RequiredString(request.payload, "preview_time").toStdString()));
  require(seek >= 0, "Preview time must be nonnegative");
  const auto timeout_ms = baseline["operation_timeout_ms"].as<int64_t>();
  require(timeout_ms > 0 && timeout_ms <= INT64_MAX / 1000000, "Invalid scoreboard preview timeout");
  const auto timeout = timeout_ms * 1000000;
  const bool live = !request.payload.value("uri").isNull();
  std::vector<std::unique_ptr<PinnedArchive>> pins;
  std::string source;
  int64_t local = seek;
  if (live) {
    require(request.authorized_media.isEmpty(), "Live preview cannot contain recorded sources");
    source = RequiredString(request.payload, "uri", 4096).toStdString();
    local = 0;
  } else {
    pins = pin_scoreboard_media(request);
    for (const auto& pin : pins) {
      const auto track = take(hm::media::ReadMp4VideoTrack(pin->path(), timeout, [] { return interrupted != 0; }));
      if (local < track.duration_ns) {
        source = pin->path().string();
        break;
      }
      local -= track.duration_ns;
    }
    require(!source.empty(), "Preview time exceeds the scoreboard recording");
  }
  const auto still = take(
      hm::media::ReadVideoStill(
          source,
          live,
          local,
          baseline["preview_max_dimension"].as<int>(),
          baseline["preview_max_source_pixels"].as<int64_t>(),
          timeout,
          [] { return interrupted != 0; }));
  for (const auto& pin : pins)
    pin->Verify();
  publish_scoreboard_image(request, still, "scoreboard-camera.png", artifacts);
  return {
      {"version", 1},
      {"preview", "scoreboard-camera.png"},
      {"width", still.width},
      {"height", still.height},
      {"source_width", still.source_width},
      {"source_height", still.source_height},
      {"time_ns", QString::number(still.time_ns)}};
}

QJsonObject scoreboard_layout_frame(const Request& request, QJsonArray& artifacts) {
  auto payload = request.payload;
  std::optional<int64_t> playback_start;
  if (payload.contains("playback_start_ns")) {
    require(!payload.contains("uri"), "Independent scoreboard time must come from the camera request");
    const auto text = RequiredString(payload, "playback_start_ns", 19).toStdString();
    int64_t start = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), start);
    require(parsed.ec == std::errc() && parsed.ptr == text.data() + text.size() && start >= 0,
            "Invalid scoreboard playback start");
    playback_start = start;
    payload.remove("playback_start_ns");
  }
  require(
      payload.value("flip_horizontal").isBool() && payload.value("flip_vertical").isBool(),
      "Missing scoreboard orientation");
  auto board = take(hm::baseline_config::load()).values["rink"]["scoreboard"];
  board["flip_horizontal"] = payload.value("flip_horizontal").toBool();
  board["flip_vertical"] = payload.value("flip_vertical").toBool();
  auto camera = board["camera"];
  const bool independent = payload.contains("uri");
  camera["enabled"] = independent;
  int64_t time = 0;
  std::vector<std::unique_ptr<PinnedArchive>> pins;
  hm::scoreboard::LayoutFrameProgramInputs program_inputs;
  if (independent) {
    require(
        payload.size() == 6 && payload.value("source_dimensions").isArray() && payload.value("polygon").isArray(),
        "Invalid scoreboard layout camera request");
    time = take(hm::scoreboard::ParseCameraStartOffset(RequiredString(payload, "preview_time").toStdString()));
    require(time >= 0, "Preview time must be nonnegative");
    camera["source_dimensions"] =
        YAML::Load(QJsonDocument(payload.value("source_dimensions").toArray()).toJson().toStdString());
    camera["polygon"] = YAML::Load(QJsonDocument(payload.value("polygon").toArray()).toJson().toStdString());
    camera["files"] = YAML::Node(YAML::NodeType::Sequence);
    if (payload.value("uri").isNull()) {
      require(request.runtime.size() == 1 && request.runtime.contains("scoreboard_media"), "Missing scoreboard media");
      pins = pin_scoreboard_media(request);
      for (const auto& pin : pins)
        camera["files"].push_back(pin->path().string());
      camera["uri"] = YAML::Node(YAML::NodeType::Null);
    } else {
      const bool no_media = request.runtime.isEmpty() ||
          (request.runtime.size() == 1 && request.runtime.value("scoreboard_media").isArray() &&
           request.runtime.value("scoreboard_media").toArray().isEmpty());
      require(request.authorized_media.isEmpty() && no_media, "Live scoreboard cannot use recordings");
      camera["uri"] = RequiredString(payload, "uri", 4096).toStdString();
      time = 0;
    }
  } else {
    if (payload.contains("program_uri")) {
      const auto dimensions = payload.value("program_dimensions").toArray();
      require(payload.size() == (payload.contains("program_dimensions") ? 4 : 3), "Invalid single Program input");
      if (payload.contains("program_dimensions") && !payload.value("program_dimensions").isNull()) {
        require(dimensions.size() == 2, "Invalid single Program canvas size");
        program_inputs.single_width = dimensions.at(0).toInt();
        program_inputs.single_height = dimensions.at(1).toInt();
        require(
            program_inputs.single_width >= 2 && program_inputs.single_height >= 2,
            "Invalid single Program canvas size");
      }
      auto& single = program_inputs.sources["single"];
      if (payload.value("program_uri").isNull()) {
        require(
            request.runtime.size() == 1 && request.runtime.contains("scoreboard_media"),
            "Missing single Program recording");
        pins = pin_scoreboard_media(request);
        for (const auto& pin : pins)
          single.push_back(pin->path().string());
      } else {
        require(
            request.runtime.isEmpty() && request.authorized_media.isEmpty(), "Live Program cannot use recording paths");
        const auto uri = RequiredString(payload, "program_uri", 4096);
        require(uri.startsWith("rtsp://") || uri.startsWith("rtsps://"), "Program preview requires RTSP");
        single.push_back(uri.toStdString());
      }
    } else if (request.runtime.contains("program_media")) {
      const auto groups = request.runtime.value("program_media").toObject();
      require(payload.size() == 2 && request.runtime.size() == 1 && groups.size() == 2, "Invalid paired Program input");
      QJsonArray all;
      for (const auto* name : {"left", "right"}) {
        const auto group = groups.value(name).toArray();
        require(!group.isEmpty(), "Missing paired Program source");
        for (const auto& item : group)
          all.append(item);
      }
      Request flattened = request;
      flattened.runtime = QJsonObject{{"scoreboard_media", all}};
      pins = pin_scoreboard_media(flattened);
      size_t index = 0;
      for (const auto* name : {"left", "right"}) {
        auto& sources = program_inputs.sources[name];
        for (int i = 0; i < groups.value(name).toArray().size(); ++i)
          sources.push_back(pins.at(index++)->path().string());
      }
    } else {
      require(
          payload.size() == 2 && request.authorized_media.isEmpty() && request.runtime.isEmpty(),
          "Unexpected stitched scoreboard input");
    }
    const auto state = Contained(request.game, "_hockeymon");
    require(state == request.game / "_hockeymon" && fs::is_directory(state), "Missing private staged scoreboard state");
    for (const auto& entry : fs::directory_iterator(state))
      require(!entry.is_symlink(), "Staged scoreboard calibration contains a symbolic link");
    require(fs::is_regular_file(state / "config.yaml"), "Missing staged scoreboard configuration");
  }
  hm::scoreboard::LayoutFrameOrigin origin;
  auto still = take(hm::scoreboard::ReadLayoutFrame(
      request.game, board, time, [] { return interrupted != 0; }, &program_inputs, playback_start, &origin));
  QString source;
  switch (origin) {
    case hm::scoreboard::LayoutFrameOrigin::kRinkMask: source = "rink-mask"; break;
    case hm::scoreboard::LayoutFrameOrigin::kPlaybackStart: source = "playback-start"; break;
    case hm::scoreboard::LayoutFrameOrigin::kLive: source = "live"; break;
    case hm::scoreboard::LayoutFrameOrigin::kScoreboardCamera: source = "camera"; break;
  }
  for (const auto& pin : pins)
    pin->Verify();
  constexpr char name[] = "scoreboard-layout-frame.png";
  publish_scoreboard_image(request, still, name, artifacts);
  return {
      {"version", 1},
      {"preview", name},
      {"source", source},
      {"width", still.width},
      {"height", still.height},
      {"time_ns", QString::number(still.time_ns)}};
}

QJsonObject execute(const Request& request, QJsonArray& artifacts) {
  if (request.operation == "source-camera-preview")
    return source_camera_preview(request);
  if (request.operation == "scoreboard-layout-frame")
    return scoreboard_layout_frame(request, artifacts);
  if (request.operation == "scoreboard-camera-preview")
    return scoreboard_camera_preview(request, artifacts);
  if (request.operation == "calibration-failure-diagnose")
    return hm::web::DiagnoseCalibrationFailure(request, [] { return interrupted != 0; });
  if (request.operation == "detector-controls-read") {
    require(request.payload.size() == 1 && request.payload.value("backend").isString(), "Expected detector backend");
    const auto backend = request.payload.value("backend").toString();
    require(backend == "native" || backend == "hockeymon", "Unsupported detector backend");
    const auto bytes = take(
        hm::stitching::read_bounded_regular_file_no_follow(
            request.game / "_hockeymon/config.yaml", 4 * 1024 * 1024, "detector config"));
    const auto config = YAML::Load(bytes);
    require(config.IsMap(), "Detector configuration must be a map");
    return detector_state(config, backend == "hockeymon");
  }
  if (request.operation == "camera-optics-read")
    return read_camera_optics(request);
  if (request.operation == "calibration-still-read" || request.operation.rfind("calibration-view-", 0) == 0)
    return run_saved_calibration(request, artifacts);
  if (request.operation == "calibration-controls-stage")
    return hm::web::RunCalibrationControlsStage(request, [] { return interrupted != 0; });
  if (request.operation == "camera-experiment")
    return hm::web::RunCameraExperiment(request, artifacts, preview_port, [] { return interrupted != 0; });
  if (request.operation == "calibration-clean")
    return hm::web::RunSavedCalibration(request, artifacts, [] { return interrupted != 0; });
  if (request.operation.rfind("rink-map-", 0) == 0)
    return hm::web::RunRinkMap(request, artifacts, [] { return interrupted != 0; });
  if (request.operation == "calibration-complete") {
    const auto owner = RequiredString(request.payload, "invalidation_id").toStdString();
    require(!owner.empty(), "Calibration completion requires an invalidation owner");
    require(
        !request.payload.contains("require_ice_mask") || request.payload.value("require_ice_mask").isBool(),
        "Expected boolean require_ice_mask");
    StitchingExperimentWorkspace saved;
    saved.root = request.root;
    saved.game_directory = request.game;
    saved.invalidation_id = owner;
    check(CompleteStitchingExperimentWorkspace(saved, request.payload.value("require_ice_mask").toBool(false)));
    // A single bounded proxy of an existing calibration artifact, never a
    // readback from the steady-state GPU video pipeline.
    const auto preview = hm::web::ExportSavedCalibrationPreview(request, artifacts, [] { return interrupted != 0; });
    return {{"state", "complete"}, {"invalidation_id", text(owner)}, {"preview", preview}};
  }
  if (request.operation.rfind("highlight-", 0) == 0)
    return highlights(request, artifacts);
  if (request.operation.rfind("experiment-", 0) == 0)
    return experiments(request, artifacts);
  if (request.operation.rfind("track-", 0) == 0)
    return tracks(request, artifacts);
  if (request.operation == "camera-replay")
    return replay(request);
  auto source = request;
  if (request.payload.contains("workspace"))
    source.game = workspace(request).game_directory;
  if (request.operation == "matches-read") {
    auto result = editable_matches_result(request, source, artifacts);
    result.insert("workspace", workspace_json(request, workspace(source)));
    const auto config = YAML::LoadFile((source.game / "_hockeymon/config.yaml").string());
    result.insert(
        "calibration_complete",
        config["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") == "complete");
    return result;
  }
  auto saved = matches(source, true);
  if (request.operation == "matches-publish") {
    saved.automatic_fingerprint = saved.manual ? saved.automatic_fingerprint : saved.fingerprint;
    saved.fingerprint.clear();
    saved.manual = true;
    saved.fingerprint = take(hm::stitching::PublishCalibrationMatches(source.game, saved));
  }
  auto result = matches_result(request, saved, artifacts);
  if (request.payload.contains("workspace"))
    result.insert("workspace", request.payload.value("workspace"));
  return result;
}
} // namespace

int main(int argc, char** argv) {
  if ((argc == 5 || argc == 6) && std::string(argv[1]) == "--panorama-crop-preview") {
    const auto estimate = readProjectionCropPreview(argv[2], argv[3], argv[4]);
    if (!estimate.ok()) {
      std::cerr << estimate.status() << '\n';
      return 1;
    }
    QJsonArray crop;
    if (argc == 6 && !estimate->rink_mask.isNull()) {
      QSaveFile mask(QString::fromLocal8Bit(argv[5]));
      if (mask.open(QIODevice::WriteOnly) && estimate->rink_mask.save(&mask, "PNG"))
        mask.commit();
    }
    for (double edge : estimate->crop)
      crop.append(edge);
    std::cout << QJsonDocument(crop).toJson(QJsonDocument::Compact).constData() << '\n';
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--scoreboard-preview") {
    try {
      const auto result = hm::web::ScoreboardPreview(ReadObject(argv[2], 65536));
      std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
      return 0;
    } catch (const std::exception& error) {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }

  if (argc == 2 && std::string(argv[1]) == "--detector-defaults") {
    try {
      const YAML::Node empty(YAML::NodeType::Map);
      const QJsonObject result{
          {"version", 1}, {"native", detector_state(empty, false)}, {"hockeymon", detector_state(empty, true)}};
      std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
      return 0;
    } catch (const std::exception& error) {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }

  if (argc == 2 && std::string(argv[1]) == "--runtime-defaults") {
    try {
      const auto baseline = take(hm::baseline_config::load());
      const auto user = take(hm::user_config::load_snapshot());
      const auto configured = baseline.values["runtime"]["gpu_memory_profile"];
      if (!configured.IsScalar())
        throw std::runtime_error("Bundled baseline requires runtime.gpu_memory_profile");
      auto effective = hm::config::MergeNodes(YAML::Clone(baseline.values), user.values, false);
      const auto structural_path = baseline.root / "ds_hockey_app_config.yaml";
      if (fs::is_regular_file(structural_path)) {
        const auto structural = YAML::LoadFile(structural_path.string());
        const YAML::Node canonical = effective["pipeline"];
        effective["pipeline"] =
            canonical.IsMap() ? hm::config::MergeNodes(structural, canonical, false) : YAML::Clone(structural);
      }
      const auto requested = hm::ui_internal::configured_gpu_memory_profile(baseline.values, user.values);
      const auto gpu = hm::ui_internal::configured_pipeline_gpu(effective);
      if (!gpu)
        throw std::runtime_error("The configured GPU ordinal is unavailable");
      const auto resolved = take(hm::ui_internal::resolve_gpu_memory_profile(requested, gpu));
      const QJsonObject result{{"version", 1}, {"requested", requested}, {"resolved", resolved}, {"gpu", int(*gpu)}};
      std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
      return 0;
    } catch (const std::exception& error) {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }

  if (argc == 3 && std::string(argv[1]) == "--rink-editor") {
    try {
      const auto result = hm::web::RinkEditor(ReadObject(argv[2]));
      std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
      return 0;
    } catch (const std::exception& error) {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }
  if (argc == 2 && std::string(argv[1]) == "--capabilities") {
    // Readiness probes need neither a display server nor a request workspace.
    std::cout << QJsonDocument(hm::web::Capabilities()).toJson(QJsonDocument::Compact).constData() << '\n';
    return 0;
  }
  if ((argc != 3 && argc != 4) || std::string(argv[1]) != "--request") {
    std::cerr
        << "usage: hstream-web-job --request JOB_ROOT/operation-request.json | --capabilities | --runtime-defaults\n";
    return 64;
  }
  if (argc == 4) {
    const std::string argument(argv[3]), prefix("--preview-port=");
    if (argument.rfind(prefix, 0) != 0)
      return 64;
    const auto digits = argument.substr(prefix.size());
    const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), preview_port);
    if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || preview_port < 1024 ||
        preview_port > 65535)
      return 64;
  }
  std::optional<Request> request;
  bool previous_receipt = false;
  std::signal(SIGTERM, cancel);
  std::signal(SIGINT, cancel);
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication application(argc, argv);
  try {
    request = hm::web::LoadRequest(argv[2]);
    require(
        !preview_port || request->operation == "highlight-live-preview" || request->operation == "camera-experiment" ||
            request->operation == "source-camera-preview",
        "Signaling is only available for live highlight or camera preview");
    const auto hash = QCryptographicHash::hash(
                          QJsonDocument(ReadObject(argv[2])).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256)
                          .toHex();
    const auto receipt = request->root / "operation-result.json";
    previous_receipt = fs::exists(receipt);
    if (previous_receipt) {
      const auto previous = ReadObject(receipt, hm::web::kMaximumResultBytes);
      require(
          previous.value("request_sha256").toString() == QString::fromLatin1(hash),
          "A different operation already used this run");
      require(
          previous.value("state").toString() == "complete", "This operation already stopped; queue a new run to retry");
      return 0;
    }
    QJsonArray artifacts;
    const auto result = execute(*request, artifacts);
    if (fs::is_directory(request->game / "_hockeymon")) {
      const auto inventory = hm::game_storage::RefreshManifest(request->game, request->operation);
      require(inventory.ok(), inventory.ToString());
    }
    retain_calibration_artifacts(*request, artifacts);
    require(!interrupted, "cancelled");
    const auto data = request->root / "operation-data.json";
    WriteObject(data, result);
    artifacts.append(Artifact(*request, data, "metadata"));
    // Some native inspection bundles reference the same immutable image twice.
    // Deduplicate receipt membership; files are never double-published.
    QJsonArray unique;
    std::set<QString> paths;
    for (const auto artifact : artifacts)
      if (paths.insert(artifact.toObject().value("path").toString()).second)
        unique.append(artifact);
    QJsonObject completed{
        {"schema", request->workflow.isEmpty() ? 1 : 2},
        {"state", "complete"},
        {"runner_succeeded", true},
        {"run_id", text(request->run_id)},
        {"operation", text(request->operation)},
        {"request_sha256", QString::fromLatin1(hash)},
        {"artifacts", unique},
        {"result", result}};
    if (!request->workflow.isEmpty())
      completed.insert("workflow", request->workflow);
    WriteObject(receipt, completed);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    if (request && !previous_receipt) {
      try {
        QJsonObject failed{
            {"schema", request->workflow.isEmpty() ? 1 : 2},
            {"state", interrupted ? "cancelled" : "failed"},
            {"runner_succeeded", false},
            {"run_id", text(request->run_id)},
            {"operation", text(request->operation)},
            {"error", QString::fromUtf8(error.what()).left(4000)},
            {"artifacts", QJsonArray{}}};
        if (!request->workflow.isEmpty())
          failed.insert("workflow", request->workflow);
        WriteObject(request->root / "operation-result.json", failed);
      } catch (const std::exception& receipt_error) {
        std::cerr << "Could not persist failure receipt: " << receipt_error.what() << '\n';
      }
    }
    return interrupted ? 130 : 1;
  }
}
