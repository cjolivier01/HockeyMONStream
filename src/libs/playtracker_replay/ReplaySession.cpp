#include "hstream/src/libs/playtracker_replay/ReplaySession.h"

#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"
#include "hockeymon/csrc/play_tracker/PlayerSizeFilter.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "hstream/src/libs/program/ProgramTrackerEdgeAngles.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "yaml-cpp/yaml.h"

namespace hm::playtracker_replay {
namespace {
namespace fs = std::filesystem;
using Tracker = DsPlayTrackerCtx::PlayTracker;
using Snapshot = hm::play_tracker::PlayTrackerSnapshot;
constexpr size_t kMaxLine = 32 * 1024 * 1024;
constexpr size_t kMaxArtifact = kMaxRecordingArtifactBytes;
constexpr size_t kMaxRows = 10000000;
constexpr size_t kMaxRangeSamples = 18000;
constexpr size_t kMaxRangeTracks = 1000000;

struct ReplayError : std::runtime_error {
  using std::runtime_error::runtime_error;
};
void require(bool condition, const std::string& message) {
  if (!condition)
    throw ReplayError(message);
}
void check_cancel(const std::atomic<bool>* cancelled) {
  if (cancelled && cancelled->load(std::memory_order_relaxed))
    throw ReplayError("Replay cancelled");
}

// getline's allocation is unbounded on malformed input. This reader caps each
// physical line before appending and checks cancellation within long records.
class Lines {
 public:
  Lines(const std::string& path, const std::atomic<bool>* cancelled)
      : input_(path), path_(path), cancelled_(cancelled) {
    require(input_.is_open(), "Cannot open recording artifact: " + path);
  }
  bool next(std::string* output) {
    output->clear();
    check_cancel(cancelled_);
    char c;
    while (input_.get(c)) {
      if (c == '\n')
        break;
      require(output->size() < kMaxLine, "Recording line exceeds 32 MiB: " + path_);
      output->push_back(c);
      if (output->size() % 65536 == 0)
        check_cancel(cancelled_);
    }
    require(!input_.bad(), "Cannot read recording artifact: " + path_);
    if (output->empty() && input_.eof())
      return false;
    if (!output->empty() && output->back() == '\r')
      output->pop_back();
    require(++rows_ <= kMaxRows, "Recording exceeds replay row limit");
    return true;
  }

 private:
  std::ifstream input_;
  std::string path_;
  const std::atomic<bool>* cancelled_;
  size_t rows_{0};
};
std::string read_artifact(const std::string& path) {
  require(fs::is_regular_file(path), "Missing original recording artifact: " + path);
  require(fs::file_size(path) <= kMaxArtifact, "Recording artifact exceeds 16 MiB: " + path);
  std::ifstream input(path, std::ios::binary);
  require(input.is_open(), "Cannot open recording artifact: " + path);
  const size_t capacity = static_cast<size_t>(fs::file_size(path)) + 1;
  std::string contents(std::min(capacity, kMaxArtifact + 1), '\0');
  input.read(contents.data(), contents.size());
  const size_t count = static_cast<size_t>(input.gcount());
  require(!input.bad() && count < contents.size(), "Recording artifact changed or exceeded its size limit: " + path);
  contents.resize(count);
  return contents;
}
std::string artifact_path(const fs::path& directory, const YAML::Node& filename) {
  require(filename && filename.IsScalar(), "Recording manifest is missing a required artifact filename");
  const fs::path name(filename.as<std::string>());
  require(
      !name.empty() && name == name.filename() && name != "." && name != "..",
      "Recording artifact must be a filename in the manifest directory");
  return (directory / name).string();
}
uint64_t u64(const std::string& value) {
  require(!value.empty() && value.front() != '-', "Missing/negative recording sample or timestamp");
  size_t end = 0;
  const uint64_t result = std::stoull(value, &end);
  require(end == value.size(), "Invalid integer in recording");
  return result;
}
float finite_float(const std::string& value) {
  size_t end = 0;
  const float result = std::stof(value, &end);
  require(end == value.size() && std::isfinite(result), "Invalid non-finite recording coordinate");
  return result;
}
std::vector<std::string> csv(const std::string& line) {
  std::vector<std::string> fields;
  std::string value;
  bool quoted = false;
  for (size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (c == '"') {
      if (quoted && i + 1 < line.size() && line[i + 1] == '"') {
        value += '"';
        ++i;
      } else {
        quoted = !quoted;
      }
    } else if (c == ',' && !quoted) {
      require(fields.size() < 32, "Recording CSV has excessive columns");
      fields.push_back(std::move(value));
      value.clear();
    } else {
      value += c;
    }
  }
  require(!quoted, "Unclosed quote in recording CSV");
  fields.push_back(std::move(value));
  return fields;
}
void validate_box(const hm::BBox& b) {
  require(
      std::isfinite(b.left) && std::isfinite(b.top) && std::isfinite(b.right) && std::isfinite(b.bottom) &&
          b.right > b.left && b.bottom > b.top,
      "Recording contains a non-finite or empty rectangle");
}
// A recorded play target, the policy's fast box, may have no width or no height: where a step of its resize would
// take one edge past the other the engine leaves the box on that edge (`LivingBox::next_position`), empty on an
// axis whose minimum size is zero, and it is recorded so.
void validate_play_target(const hm::BBox& b) {
  require(
      std::isfinite(b.left) && std::isfinite(b.top) && std::isfinite(b.right) && std::isfinite(b.bottom) &&
          b.right >= b.left && b.bottom >= b.top,
      "Recording contains a non-finite or reversed play target");
}
hm::BBox tlwh(const std::vector<std::string>& row, size_t offset) {
  const float x = finite_float(row.at(offset)), y = finite_float(row.at(offset + 1));
  const hm::BBox box(x, y, x + finite_float(row.at(offset + 2)), y + finite_float(row.at(offset + 3)));
  validate_box(box);
  return box;
}
hm::BBox box_node(const YAML::Node& node, size_t offset = 0) {
  require(node.IsSequence() && node.size() == offset + 4, "Invalid replay TLBR rectangle");
  hm::BBox box(
      node[offset].as<float>(),
      node[offset + 1].as<float>(),
      node[offset + 2].as<float>(),
      node[offset + 3].as<float>());
  validate_box(box);
  return box;
}
bool same_box(const hm::BBox& a, const hm::BBox& b, double tolerance = 0) {
  return std::abs(double(a.left) - b.left) <= tolerance && std::abs(double(a.top) - b.top) <= tolerance &&
      std::abs(double(a.right) - b.right) <= tolerance && std::abs(double(a.bottom) - b.bottom) <= tolerance;
}

class SparseCsv {
 public:
  SparseCsv(const std::string& path, const std::atomic<bool>* cancelled, size_t columns)
      : lines_(path, cancelled), columns_(columns) {
    advance();
  }
  std::vector<std::vector<std::string>> take(uint64_t sample) {
    require(next_.empty() || u64(next_[0]) >= sample, "CSV row has no matching frame-index sample");
    std::vector<std::vector<std::string>> result;
    while (!next_.empty() && u64(next_[0]) == sample) {
      require(result.size() < 4096, "Recording frame exceeds 4096 tracks");
      result.push_back(std::move(next_));
      advance();
    }
    return result;
  }

 private:
  void advance() {
    std::string line;
    if (!lines_.next(&line)) {
      next_.clear();
      return;
    }
    next_ = csv(line);
    require(next_.size() == columns_, "Incorrect recording CSV column count");
    const auto sample = u64(next_[0]);
    require(sample > 0 && sample >= previous_, "CSV sample IDs must be monotonically ordered");
    previous_ = sample;
  }
  Lines lines_;
  size_t columns_;
  uint64_t previous_{0};
  std::vector<std::string> next_;
};
struct RoleTrack {
  size_t id;
  hm::BBox box;
  bool referee;
  bool exact_box;
};
struct PersonRoles {
  int referee{-1}, goalie{-1};
};
PersonRoles archived_person_roles(const YAML::Node& archive) {
  if (!archive.IsMap())
    return {};
  YAML::Node roles;
  const auto tracker = archive["play-tracker"];
  if (tracker && tracker.IsMap() && tracker["person-roles"])
    roles.reset(tracker["person-roles"]);
  if (archive["schema"] && archive["schema"].as<std::string>() == "hstream-run-configuration-v1") {
    YAML::Node detector = archive;
    for (const auto* key : {"resolved", "pipeline", "primary-gie", "config-file"}) {
      if (!detector.IsMap() || !detector[key])
        return {};
      detector.reset(detector[key]);
    }
    if (detector && detector.IsScalar()) {
      const fs::path requested(detector.as<std::string>());
      bool found = false;
      for (const auto& file : archive["referenced-files"]) {
        const fs::path captured(file["path"].as<std::string>());
        if (requested.is_absolute() ? captured != requested : captured.filename() != requested.filename())
          continue;
        require(!found, "Ambiguous archived detector configuration for person roles");
        found = true;
        if (file["status"].as<std::string>() == "captured") {
          const auto inference = YAML::Load(file["contents"].as<std::string>());
          if (inference["person-roles"])
            roles.reset(inference["person-roles"]);
        }
      }
    }
  }
  PersonRoles result;
  if (roles && roles.IsMap()) {
    result.referee = roles["referee"].as<int>();
    result.goalie = roles["goalie"].as<int>();
    require(
        result.referee > 0 && result.goalie > 0 && result.referee != result.goalie,
        "Invalid archived detector person roles");
  } else if (const auto detector = archive["detector"]; detector && detector.IsMap() && detector["role_labels"]) {
    // HockeyMON archives the model's labels directly in its game config.
    // Profiles without a referee or goalie class store null for that role.
    const auto labels = detector["role_labels"];
    require(labels.IsMap(), "Invalid archived Python detector role labels");
    const auto label = [&](const char* name) {
      const auto value = labels[name];
      if (!value || value.IsNull())
        return -1;
      const int id = value.as<int>();
      require(id > 0, "Invalid archived Python detector role label");
      return id;
    };
    result.referee = label("referee");
    result.goalie = label("goalie");
    require(
        result.referee < 0 || result.goalie < 0 || result.referee != result.goalie,
        "Duplicate archived Python detector role labels");
  }
  return result;
}
struct Sample {
  Frame original;
  uint64_t source{0}, seek{0}, reset{0};
  uint32_t width{0}, height{0};
  hm::BBox arena;
  bool stepped{true};
  bool has_received_tracks{false};
  std::vector<size_t> ids;
  std::vector<hm::BBox> boxes;
  // Camera-only Python recordings have exact ranking inputs but no raw classes.
  std::optional<std::vector<std::pair<size_t, hm::BBox>>> ranking_tracks;
  std::string checkpoint, base_checkpoint;
  // Pre-policy observations retain people excluded from the historical input.
  // Only role tracks need a second box; ordinary skaters keep exact replay data.
  std::vector<RoleTrack> roles, excluded_roles;
  bool role_identity_complete{false};
  std::vector<size_t> observed_ids;
};
void observe_role(
    Sample* sample,
    const PersonRoles& roles,
    size_t id,
    const hm::BBox& box,
    int class_id,
    bool exact_box = false) {
  sample->observed_ids.push_back(id);
  if (class_id == roles.referee || class_id == roles.goalie) {
    validate_box(box);
    require(
        std::none_of(sample->roles.begin(), sample->roles.end(), [id](const auto& track) { return track.id == id; }),
        "Duplicate recorded person-role track");
    sample->roles.push_back({id, box, class_id == roles.referee, exact_box});
  } else if (class_id != 0) {
    sample->role_identity_complete = false;
  }
}
Sample role_filtered(const Sample& sample, const DsPlayTrackerRuntimeTuning& tuning) {
  Sample result = sample;
  if (!tuning.ignore_referees && !tuning.ignore_goalies)
    return result;
  require(
      sample.role_identity_complete,
      "This recording lacks archived detector roles or original tracks; uncheck the referee and goalie overrides.");
  for (const auto& role : sample.roles) {
    const auto excluded = role.referee ? tuning.ignore_referees : tuning.ignore_goalies;
    if (!excluded)
      continue; // Unchecked overrides retain this recording's own filtering.
    const auto found = std::find(result.ids.begin(), result.ids.end(), role.id);
    if (*excluded) {
      if (found != result.ids.end()) {
        const auto index = found - result.ids.begin();
        result.ids.erase(found);
        result.boxes.erase(result.boxes.begin() + index);
      }
      result.excluded_roles.push_back(role);
    } else if (found == result.ids.end()) {
      result.ids.push_back(role.id);
      result.boxes.push_back(role.box);
    }
  }
  if (!sample.roles.empty()) {
    std::map<size_t, hm::BBox> included;
    for (size_t i = 0; i < result.ids.size(); ++i)
      require(included.emplace(result.ids[i], result.boxes[i]).second, "Duplicate replay person identity");
    result.ids.clear();
    result.boxes.clear();
    for (const auto id : sample.observed_ids) {
      const auto found = included.find(id);
      if (found != included.end()) {
        result.ids.push_back(id);
        result.boxes.push_back(found->second);
        included.erase(found);
      }
    }
    require(included.empty(), "Recorded role observations do not cover the historical policy inputs");
  }
  return result;
}
// Exact inputs retain the eligible boxes; original telemetry retains excluded
// roles and input order. Recombine only for ranking, never for camera subjects.
int largest_count_for_sample(
    const Sample& sample,
    const hm::play_tracker::PlayTrackerConfig& config,
    bool require_exact_roles = false) {
  const int count = config.ignore_largest_bbox ? config.ignore_largest_bbox_count : 0;
  if (!count)
    return count;
  if (sample.ranking_tracks) {
    std::map<size_t, hm::BBox> included;
    for (size_t i = 0; i < sample.ids.size(); ++i)
      require(included.emplace(sample.ids[i], sample.boxes[i]).second, "Duplicate replay person identity");
    std::vector<hm::BBox> boxes;
    std::vector<bool> keep;
    for (const auto& [id, box] : *sample.ranking_tracks) {
      boxes.push_back(box);
      const auto found = included.find(id);
      keep.push_back(found != included.end());
      if (found != included.end()) {
        require(same_box(box, found->second), "Ranking geometry differs from exact policy inputs");
        included.erase(found);
      }
    }
    require(included.empty(), "Ranking inputs do not cover camera subjects");
    return hm::play_tracker::largest_count_after_role_filter(boxes, keep, count);
  }
  require(
      sample.role_identity_complete,
      "Largest-person ranking requires original role observations or exact pre-role camera inputs");
  if (sample.roles.empty())
    return count;
  std::map<size_t, hm::BBox> boxes;
  for (size_t i = 0; i < sample.ids.size(); ++i)
    require(boxes.emplace(sample.ids[i], sample.boxes[i]).second, "Duplicate replay person identity");
  std::set<size_t> included(sample.ids.begin(), sample.ids.end());
  for (const auto& role : sample.roles) {
    require(
        !require_exact_roles || included.count(role.id) || role.exact_box,
        "Recording lacks exact pre-role camera boxes required by its checkpoint");
    boxes.emplace(role.id, role.box);
  }
  std::vector<hm::BBox> ordered;
  std::vector<bool> keep;
  for (const auto id : sample.observed_ids) {
    const auto found = boxes.find(id);
    if (found != boxes.end()) {
      ordered.push_back(found->second);
      keep.push_back(included.count(id));
      boxes.erase(found);
    }
  }
  require(boxes.empty(), "Original observations do not cover camera subjects");
  return hm::play_tracker::largest_count_after_role_filter(ordered, keep, count);
}
struct StartingState {
  Snapshot snapshot;
  hm::play_tracker::PlayTrackerConfig base;
  bool has_received_tracks{false};
  Frame previous;
};
Tracker restore(const StartingState& state) {
  Tracker tracker;
  tracker.play_tracker = hm::play_tracker::PlayTracker::from_snapshot(state.snapshot);
  tracker.base_play_tracker_config = state.base;
  tracker.play_tracker_config = state.snapshot.config;
  tracker.play_tracker_config.living_boxes.clear();
  for (const auto& box : state.snapshot.living_boxes)
    tracker.play_tracker_config.living_boxes.push_back(box.config);
  if (state.snapshot.detector.overshoot_stop_delay_override)
    tracker.play_tracker_config.play_detector.overshoot_stop_delay_count =
        *state.snapshot.detector.overshoot_stop_delay_override;
  if (state.snapshot.detector.overshoot_scale_override)
    tracker.play_tracker_config.play_detector.overshoot_scale_speed_ratio =
        *state.snapshot.detector.overshoot_scale_override;
  tracker.has_received_tracks = state.has_received_tracks;
  tracker.largest_before_roles = state.snapshot.implementation == hm::play_tracker::kPlayTrackerSnapshotImplementation;
  return tracker;
}
// A recorded checkpoint holds the camera the replay already has; the parity
// check after each step shows it. What the boxes did on the frames before it is
// still what the drawing needs, so the history stays with the replay.
void restore_at_checkpoint(std::optional<Tracker>* reference, const StartingState& state) {
  auto history = *reference ? std::move((*reference)->overlay_history) : gst_hm_playtracker::overlay::MotionHistory{};
  *reference = restore(state);
  (*reference)->overlay_history = std::move(history);
}
StartingState capture(const Tracker& tracker, const Frame& previous) {
  return {tracker.play_tracker->snapshot(), tracker.base_play_tracker_config, tracker.has_received_tracks, previous};
}
class OverlayBuilder {
 public:
  OverlayBuilder() : batch_(nvds_create_batch_meta(1), nvds_destroy_batch_meta) {
    require(bool(batch_), "Could not allocate replay drawing metadata");
  }
  std::shared_ptr<const hm::preview_overlay::OverlaySnapshot> Build(
      const Tracker* tracker,
      const Sample& sample,
      const hm::play_tracker::PlayTrackerResults& output) {
    auto* frame = nvds_acquire_frame_meta_from_pool(batch_.get());
    require(frame != nullptr, "Could not allocate replay drawing frame");
    nvds_add_frame_meta_to_batch(batch_.get(), frame);
    frame->source_frame_width = sample.width;
    frame->source_frame_height = sample.height;
    frame->frame_num = sample.original.sample_id;
    frame->buf_pts = sample.original.pts_ns;
    for (size_t i = 0; i < sample.ids.size() + sample.excluded_roles.size(); ++i) {
      auto* object = nvds_acquire_obj_meta_from_pool(batch_.get());
      require(object != nullptr, "Could not allocate recorded player drawing");
      object->class_id = 0;
      const bool excluded_role = i >= sample.ids.size();
      object->object_id = excluded_role ? sample.excluded_roles[i - sample.ids.size()].id : sample.ids[i];
      const auto& box = excluded_role ? sample.excluded_roles[i - sample.ids.size()].box : sample.boxes[i];
      const auto role = std::find_if(
          sample.roles.begin(), sample.roles.end(), [&](const auto& value) { return value.id == object->object_id; });
      if (role != sample.roles.end())
        g_strlcpy(object->obj_label, role->referee ? "referee" : "goalie", sizeof(object->obj_label));
      object->rect_params = {};
      object->rect_params.left = box.left;
      object->rect_params.top = box.top;
      object->rect_params.width = box.width();
      object->rect_params.height = box.height();
      object->rect_params.border_width = 2;
      const auto matches = [&](const auto& track) { return track.tracking_id == object->object_id; };
      hm::preview_overlay::set_player_ignored(
          *object,
          excluded_role ||
              std::any_of(
                  output.size_ignored_tracking_boxes.begin(), output.size_ignored_tracking_boxes.end(), matches) ||
              (output.leftmost_tracking_bbox && matches(*output.leftmost_tracking_bbox)) ||
              (output.rightmost_tracking_bbox && matches(*output.rightmost_tracking_bbox)));
      nvds_add_obj_meta_to_frame(frame, object, nullptr);
    }
    require(colors_.Apply(frame), "Could not color recorded players");
    if (tracker) {
      // Only dimensions are used by shared drawing; this is not a video surface.
      NvBufSurfaceParams dimensions{};
      dimensions.width = sample.width;
      dimensions.height = sample.height;
      GstDsPlayTrackerFrame drawing;
      drawing.frame_meta = frame;
      drawing.input_surf_params = &dimensions;
      drawing.play_tracker_results = output;
      const auto status = DsPlayTrackerDrawCpuToDisplayMeta(*tracker, sample.arena, drawing);
      require(status.ok(), status.ToString());
    }
    require(hm::preview_overlay::add_overlay_snapshot_meta(frame), "Could not capture replay drawing");
    auto result =
        std::make_shared<hm::preview_overlay::OverlaySnapshot>(*hm::preview_overlay::find_overlay_snapshot_meta(frame));
    bytes_ += sizeof(*result) + result->player_rects.size() * sizeof(hm::preview_overlay::PlayerRect) +
        result->play_rects.size() * sizeof(NvOSD_RectParams) + result->play_lines.size() * sizeof(NvOSD_LineParams) +
        result->play_arrows.size() * sizeof(NvOSD_ArrowParams) +
        result->play_circles.size() * sizeof(NvOSD_CircleParams);
    require(bytes_ <= 128ULL * 1024 * 1024, "Replay drawings exceed 128 MiB; select a shorter passage");
    nvds_remove_frame_meta_from_batch(batch_.get(), frame);
    return result;
  }

 private:
  std::unique_ptr<NvDsBatchMeta, decltype(&nvds_destroy_batch_meta)> batch_;
  hm::preview_overlay::TrackColorState colors_;
  size_t bytes_{0};
};

// A degenerate union box means the policy had nothing to frame this step.
std::optional<hm::BBox> framed(const hm::BBox& box) {
  if (!(box.right > box.left) || !(box.bottom > box.top))
    return std::nullopt;
  return box;
}

// `recorded` marks the replay of the recording itself, whose drawing shows the
// crop the recording published when rink-aware framing had replaced it.
Frame step(
    Tracker* tracker,
    const Sample& sample,
    const Frame& previous,
    OverlayBuilder* drawing = nullptr,
    RinkCameraGuide* guide = nullptr,
    bool recorded = false) {
  Frame result = sample.original;
  result.native_follower.reset();
  result.fast = previous.fast;
  result.follower = previous.follower;
  result.tracking = previous.tracking;
  result.rink_camera = previous.rink_camera;
  hm::play_tracker::PlayTrackerResults output;
  if (sample.stepped) {
    const auto count = recorded && !tracker->largest_before_roles
        ? std::nullopt
        : std::optional<int>(largest_count_for_sample(sample, tracker->play_tracker_config, recorded));
    output = DsPlayTrackerStepCpu(tracker, sample.ids, sample.boxes, count);
    result.fast.reset();
    result.follower.reset();
    if (!output.tracking_boxes.empty()) {
      result.fast = output.tracking_boxes.front();
      result.follower = output.tracking_boxes.back();
    }
    result.tracking = {};
    result.tracking.cluster = framed(output.final_cluster_box);
    if (output.play_detection) {
      result.tracking.breakaway_edge = output.play_detection->breakaway_edge_center;
      result.tracking.breakaway_target = output.play_detection->breakaway_target_bbox;
    }
    if (guide && result.follower) {
      std::array<RinkCameraGuide::Track, 256> tracks;
      const size_t count = std::min(sample.ids.size(), tracks.size());
      for (size_t i = 0; i < count; ++i) {
        const auto matches = [&](const auto& track) { return track.tracking_id == sample.ids[i]; };
        tracks[i] = {
            sample.ids[i],
            sample.boxes[i],
            std::any_of(
                output.size_ignored_tracking_boxes.begin(), output.size_ignored_tracking_boxes.end(), matches) ||
                (output.leftmost_tracking_bbox && matches(*output.leftmost_tracking_bbox)) ||
                (output.rightmost_tracking_bbox && matches(*output.rightmost_tracking_bbox))};
      }
      result.rink_camera.emplace();
      result.follower = guide->Step(
          sample.original.pts_ns,
          *result.follower,
          sample.arena,
          result.tracking.cluster,
          tracks.data(),
          count,
          &*result.rink_camera);
    }
  }
  if (drawing) {
    // As in live playback, the drawing gets the crop in place of the camera's
    // own box where rink-aware framing replaced it, and shows both.
    std::optional<hm::BBox> crop;
    if (guide)
      crop = result.follower;
    else if (recorded && sample.original.native_follower)
      crop = sample.original.follower;
    if (crop && !output.tracking_boxes.empty())
      output.tracking_boxes.back() = *crop;
    result.overlays = drawing->Build(tracker, sample, output);
  }
  return result;
}
void parity(const Frame& expected, const Frame& actual, double tolerance) {
  const auto close = [tolerance](const auto& a, const auto& b) {
    return a.has_value() == b.has_value() && (!a || same_box(*a, *b, tolerance));
  };
  require(
      close(expected.fast, actual.fast) &&
          close(expected.native_follower ? expected.native_follower : expected.follower, actual.follower),
      "Historical state could not be verified at sample " + std::to_string(expected.sample_id) +
          ". Both camera trajectories must agree within " + std::to_string(tolerance) +
          " pixels. Use the original arena/configuration and a compatible native implementation, or a new replay capture.");
}

YAML::Node tuning_node(const DsPlayTrackerRuntimeTuning& tuning) {
  YAML::Node document;
  auto p = document["play-tracker"];
  p["hstream-apply-to-fast-box"] = tuning.apply_to_fast_box;
  p["hstream-apply-to-follower-box"] = tuning.apply_to_follower_box;
  p["live-boxes"].push_back(YAML::Node(YAML::NodeType::Map));
  p["live-boxes"].push_back(YAML::Node(YAML::NodeType::Map));
  auto t = p["hstream-runtime-tuning"];
#define TUNING_FIELD(field, key) \
  if (tuning.field)              \
  t[key] = *tuning.field
  TUNING_FIELD(stop_on_dir_change_delay, "stop-translation-on-dir-change-delay");
  TUNING_FIELD(cancel_on_opposite, "cancel-stop-on-opposite-dir");
  TUNING_FIELD(cancel_hysteresis_frames, "cancel-stop-hysteresis-frames");
  TUNING_FIELD(stop_delay_cooldown_frames, "stop-delay-cooldown-frames");
  TUNING_FIELD(post_nonstop_stop_delay_count, "post-nonstop-stop-delay-count");
  TUNING_FIELD(time_to_dest_speed_limit_frames, "time-to-dest-speed-limit-frames");
  TUNING_FIELD(overshoot_stop_delay_count, "overshoot-stop-delay-count");
  TUNING_FIELD(overshoot_scale_speed_ratio, "overshoot-scale-speed-ratio");
  TUNING_FIELD(min_considered_group_velocity, "min-considered-group-velocity");
  TUNING_FIELD(group_ratio_threshold, "group-ratio-threshold");
  TUNING_FIELD(breakaway_edge_bias, "breakaway-edge-bias");
  TUNING_FIELD(group_velocity_speed_ratio, "group-velocity-speed-ratio");
  TUNING_FIELD(scale_speed_constraints, "scale-speed-constraints");
  TUNING_FIELD(nonstop_delay_count, "nonstop-delay-count");
  TUNING_FIELD(max_speed_x, "max-speed-x");
  TUNING_FIELD(max_speed_y, "max-speed-y");
  TUNING_FIELD(max_accel_x, "max-accel-x");
  TUNING_FIELD(max_accel_y, "max-accel-y");
  TUNING_FIELD(zoom_in_aggressiveness, "zoom-in-aggressiveness");
  TUNING_FIELD(scale_dest_width, "scale-dest-width");
  TUNING_FIELD(scale_dest_height, "scale-dest-height");
  TUNING_FIELD(ignore_largest_bbox_count, "ignore-largest-bbox-count");
  TUNING_FIELD(ignore_oversized_bboxes, "ignore-oversized-bboxes");
  TUNING_FIELD(ignore_referees, "ignore-referees");
  TUNING_FIELD(ignore_goalies, "ignore-goalies");
  TUNING_FIELD(oversized_bbox_percent, "oversized-bbox-percent");
  TUNING_FIELD(arena_angle_from_vertical, "arena-angle-from-vertical");
  TUNING_FIELD(dynamic_acceleration_scaling, "dynamic-acceleration-scaling");
#undef TUNING_FIELD
  // Preserve an empty override map, which is a valid recomputed baseline.
  if (!p["hstream-runtime-tuning"])
    p["hstream-runtime-tuning"] = YAML::Node(YAML::NodeType::Map);
  return document;
}
void validate_tuning(const DsPlayTrackerRuntimeTuning& tuning) {
  // The live parser owns the zoom and breakaway detection bounds.
  const auto parsed = DsPlayTrackerLoadRuntimeTuningContents(YAML::Dump(tuning_node(tuning)));
  require(parsed.ok(), parsed.status().ToString());
  for (const auto value :
       {tuning.stop_on_dir_change_delay,
        tuning.cancel_hysteresis_frames,
        tuning.stop_delay_cooldown_frames,
        tuning.post_nonstop_stop_delay_count,
        tuning.time_to_dest_speed_limit_frames,
        tuning.overshoot_stop_delay_count})
    require(!value || *value >= 0, "Trial braking counts must be nonnegative");
  for (const auto value :
       {tuning.max_speed_x,
        tuning.max_speed_y,
        tuning.max_accel_x,
        tuning.max_accel_y,
        tuning.overshoot_scale_speed_ratio,
        tuning.dynamic_acceleration_scaling})
    require(!value || *value >= 0, "Trial speed, acceleration, and scaling must be nonnegative");
}
struct Event {
  uint64_t boundary;
  std::string kind, key, value, artifact;
};
std::vector<Event> events(const std::string& path, const std::atomic<bool>* cancelled) {
  Lines lines(path, cancelled);
  std::string line;
  require(lines.next(&line) && line == "Event,SampleBoundary,Kind,Key,Value,Artifact", "Invalid config-events header");
  std::vector<Event> result;
  uint64_t boundary = 0;
  size_t total_bytes = 0;
  while (lines.next(&line)) {
    total_bytes += line.size();
    require(total_bytes <= kMaxArtifact, "Configuration-event history exceeds 16 MiB");
    bool quoted = false;
    size_t scanned = 0;
    for (;;) {
      for (; scanned < line.size(); ++scanned) {
        if (line[scanned] == '"') {
          if (quoted && scanned + 1 < line.size() && line[scanned + 1] == '"')
            ++scanned;
          else
            quoted = !quoted;
        }
      }
      if (!quoted)
        break;
      std::string continuation;
      require(lines.next(&continuation), "Truncated quoted configuration event");
      total_bytes += continuation.size() + 1;
      require(total_bytes <= kMaxArtifact, "Configuration-event history exceeds 16 MiB");
      line += '\n';
      line += continuation;
    }
    auto row = csv(line);
    require(row.size() == 6 && result.size() < 10000, "Invalid/excessive configuration events");
    const uint64_t current = u64(row[1]);
    require(current >= boundary, "Configuration events are out of order");
    boundary = current;
    result.push_back({current, row[2], row[3], row[4], row[5]});
  }
  return result;
}

std::pair<float, float> angle_values(const YAML::Node& value) {
  require(value && !value.IsNull(), "Archived fixed-edge camera rotation is missing");
  auto degrees = [](const YAML::Node& angle) {
    require(angle.IsScalar(), "Archived fixed-edge camera rotation must be numeric or [left, right]");
    const float result = angle.as<float>();
    require(std::isfinite(result), "Archived fixed-edge camera rotation must be finite");
    return result;
  };
  if (value.IsScalar()) {
    const float angle = degrees(value);
    return {angle, angle};
  }
  require(
      value.IsSequence() && value.size() == 2, "Archived fixed-edge camera rotation must be numeric or [left, right]");
  return {degrees(value[0]), degrees(value[1])};
}

struct ArchivedEdgeAngles {
  std::pair<float, float> values;
  bool suppress_rotation{false};
};

ArchivedEdgeAngles archived_edge_angles(
    hm::recording::Database& db,
    const std::string& run,
    const std::string& effective_config) {
  std::string contents = effective_config;
  hm::recording::Statement config(
      db.get(),
      "SELECT artifact_contents,octet_length(artifact_contents) FROM config_events "
      "WHERE run_id=? AND kind='run-configuration' ORDER BY event_id LIMIT 1");
  config.Bind(1, run);
  if (config.Next()) {
    require(!config.IsNull(0) && !config.IsNull(1), "Recorded-only replay requires an archived launch configuration");
    require(config.Int(1) <= int64_t(kMaxArtifact), "Archived launch configuration exceeds 16 MiB");
    contents = config.Text(0);
  }
  require(!contents.empty(), "Recorded-only replay requires archived fixed-edge camera rotation");
  const YAML::Node document = YAML::Load(contents);
  const std::string schema = document["schema"].as<std::string>("");
  const YAML::Node resolved = document["resolved"];
  if (!schema.empty()) {
    require(
        schema == "hstream-run-configuration-v1" && resolved && resolved.IsMap(),
        "The selected recording has an unsupported launch configuration");
    const YAML::Node layers = document["input-layers"];
    const YAML::Node defaults = layers ? layers["defaults"] : YAML::Node();
    require(!defaults || !defaults.IsMap(), "AMD launch recordings are not supported by Camera Experiments replay");
    hm::config::ProgramConfiguration launch;
    launch.values = resolved;
    YAML::Node baseline = YAML::Clone(resolved);
    if (layers && layers.IsMap()) {
      if (layers["baseline"] && layers["baseline"].IsMap())
        baseline = layers["baseline"];
    }
    // The envelope already contains the final typed/private native values. No
    // input-layer ranks are needed to read that materialized configuration.
    // Null canonical angles inherit from the archived baseline, not from a
    // second interpretation of the resolved null.
    auto angles = hm::program::ResolveProgramTrackerEdgeAngles(launch, baseline);
    require(angles.ok(), "Invalid archived fixed-edge camera rotation: " + angles.status().ToString());
    return {*angles, false};
  }
  require(
      document.IsMap() && document["game"] && document["game"].IsMap(),
      "The selected recording has an unsupported launch configuration");
  const YAML::Node stitching_config = document["stitching"];
  const YAML::Node mapping = stitching_config ? stitching_config["mapping_backend"] : YAML::Node();
  require(!mapping || mapping.IsNull() || mapping.IsScalar(), "Direct mapping backend must be a string or null");
  auto backend = stitching::MappingBackend::kNona;
  if (mapping && !mapping.IsNull()) {
    const auto parsed = stitching::ParseMappingBackend(mapping.as<std::string>());
    require(parsed.ok(), parsed.status().ToString());
    backend = *parsed;
  }
  if (backend == stitching::MappingBackend::kNona) {
    const auto framing = stitching::read_stitch_projection_framing(document);
    require(framing.ok(), framing.status().ToString());
    if (framing->has_leveling_rotation())
      return {{0.0F, 0.0F}, true};
  }
  const YAML::Node value = document["rink"]["camera"]["fixed_edge_rotation_angle"];
  return {angle_values(value), false};
}
} // namespace

absl::Status ValidatePanoramaGeometry(uint32_t width, uint32_t height, uint32_t canvas_width, uint32_t canvas_height) {
  if (!width || !height || !canvas_width || !canvas_height)
    return absl::InvalidArgumentError("Panorama and recorded canvas dimensions must be positive");
  const uint64_t width_product = uint64_t(width) * canvas_height;
  const uint64_t height_product = uint64_t(height) * canvas_width;
  // Fit the smaller scale. Compare the remaining axis's error in pixels
  // exactly, including the two-pixel boundary on CPUs with a fused multiply-add.
  if (width_product >= height_product ? width_product - height_product <= uint64_t{2} * canvas_height
                                      : height_product - width_product <= uint64_t{2} * canvas_width)
    return absl::OkStatus();
  // EncoderDimensions independently rounds each scaled dimension down to an
  // even value. A shared scale must lie in both [output/input, (output+2)/input)
  // intervals. Anchoring to the smaller axis ratio instead would magnify that
  // axis's rounding on wide or tall canvases. Cross-products keep the open
  // upper boundaries exact; promoting before +2 also covers uint32 dimensions.
  const uint64_t width_upper = (uint64_t(height) + 2) * canvas_width;
  const uint64_t height_upper = (uint64_t(width) + 2) * canvas_height;
  const bool even = ((width | height) & 1U) == 0;
  bool encoder_aligned = even && width_product < width_upper && height_product < height_upper;
  if (!encoder_aligned && even && width_product <= width_upper && height_product <= height_upper) {
    // Native double multiplication can land just below an exact even boundary:
    // 8415x1122 at a 7680 width limit produces 7680x1022, not 7680x1024.
    // At touching intervals, require an actual common floating-point scale to
    // reproduce both dimensions, rather than accepting every closed endpoint.
    // Half a product ULP divided by its input is at most one scale ULP, so the
    // nearest boundary scale and its adjacent doubles cover these roundings.
    const auto matches = [&](double candidate) {
      return std::floor(canvas_width * candidate / 2) * 2 == width &&
          std::floor(canvas_height * candidate / 2) * 2 == height;
    };
    const double boundary = std::max(double(width) / canvas_width, double(height) / canvas_height);
    encoder_aligned = matches(boundary) || matches(std::nextafter(boundary, 0.0)) ||
        matches(std::nextafter(boundary, std::numeric_limits<double>::infinity()));
  }
  if (!encoder_aligned)
    return absl::InvalidArgumentError("Select the corresponding uncropped panorama with the same aspect ratio");
  return absl::OkStatus();
}

struct ReplaySession::Impl {
  PrepareOptions options;
  std::string provenance;
  std::string manifest_contents;
  std::vector<std::string> configuration_artifacts;
  StartingState start;
  std::vector<Sample> samples;
  std::vector<Frame> original, baseline;
  std::string rink_mask_png;
  std::string rink_mask_unavailable_reason{"This recording has no archived rink mask."};
  std::string output_generation;
  std::optional<double> post_stitch_rotation;
  uint32_t width{0}, height{0};
  uint64_t end_pts_ns{0};
};
ReplaySession::ReplaySession(std::shared_ptr<const Impl> impl) : impl_(std::move(impl)) {}

std::string ReplaySession::starting_checkpoint() const {
  return impl_->options.recompute ? hm::play_tracker::serialize_snapshot(impl_->start.snapshot) : std::string();
}

absl::StatusOr<std::shared_ptr<ReplaySession>> ReplaySession::PrepareDatabase(
    const PrepareOptions& options,
    const std::atomic<bool>* cancelled) {
  using hm::recording::Database;
  using hm::recording::Statement;
  try {
    check_cancel(cancelled);
    require(
        std::isfinite(options.start_seconds) && options.start_seconds >= 0 && options.start_seconds < 1e8 &&
            std::isfinite(options.duration_seconds) && options.duration_seconds > 0 && options.duration_seconds <= 120,
        "Select a finite range of at most 120 seconds");
    Database db(options.manifest_path);
    db.Validate();
    // A stable read transaction also protects against concurrent database merges.
    db.Exec("BEGIN");
    sqlite3_progress_handler(
        db.get(),
        1000,
        [](void* context) {
          const auto* flag = static_cast<const std::atomic<bool>*>(context);
          return flag && flag->load(std::memory_order_relaxed) ? 1 : 0;
        },
        const_cast<std::atomic<bool>*>(cancelled));
    Statement runs(
        db.get(),
        "SELECT run_id,game_id,source_config,effective_config,octet_length(effective_config) FROM runs WHERE "
        "completed=1 AND (?='' OR run_id=?) ORDER BY run_id");
    runs.Bind(1, options.run_id);
    runs.Bind(2, options.run_id);
    require(runs.Next(), "No completed recording matches the selected GUID");
    // archived_edge_angles parses this as the fallback launch document, so it
    // takes the same ceiling as the config event that usually supplies one.
    require(runs.IsNull(4) || runs.Int(4) <= int64_t(kMaxArtifact), "Recorded run configuration exceeds 16 MiB");
    const std::string run = runs.Text(0), game = runs.Text(1), source = runs.Text(2), effective = runs.Text(3);
    YAML::Node role_archive = YAML::Load(effective);
    Statement role_config(
        db.get(),
        "SELECT artifact_contents,octet_length(artifact_contents) FROM config_events "
        "WHERE run_id=? AND kind='run-configuration' ORDER BY event_id LIMIT 1");
    role_config.Bind(1, run);
    if (role_config.Next()) {
      require(
          !role_config.IsNull(1) && role_config.Int(1) <= int64_t(kMaxArtifact),
          "Archived detector configuration exceeds 16 MiB");
      role_archive = YAML::Load(role_config.Text(0));
    }
    const auto person_roles = archived_person_roles(role_archive);
    require(!runs.Next(), "This database contains multiple recordings; select a recording GUID");
    auto impl = std::make_shared<Impl>();
    impl->options = options;
    impl->options.run_id = run;
    impl->options.manifest_path = fs::absolute(options.manifest_path).string();
    YAML::Node identity;
    identity["schema"] = "hockey-telemetry-db-v1";
    identity["run_id"] = run;
    identity["game_id"] = game;
    identity["source_config"] = source;
    identity["effective_config"] = effective;
    impl->manifest_contents = YAML::Dump(identity);
    impl->provenance = "SQLite recording " + run +
        (options.recompute ? "; restored indexed native checkpoint and exact ordered inputs"
                           : "; recorded camera trajectory without native policy replay");
    Statement first(db.get(), "SELECT pts_ns FROM frames WHERE run_id=? ORDER BY sample_id LIMIT 1");
    first.Bind(1, run);
    require(first.Next() && !first.IsNull(0) && first.Int(0) >= 0, "Recording has no initial timestamp");
    const uint64_t origin = first.Int(0);
    require(
        origin < uint64_t(std::numeric_limits<int64_t>::max()) - uint64_t((options.start_seconds + 121) * 1e9),
        "Recording timestamp overflows range");
    const uint64_t in = origin + uint64_t(options.start_seconds * 1e9),
                   out = in + uint64_t(options.duration_seconds * 1e9);
    Statement selected(
        db.get(),
        "SELECT sample_id,source_id,seek_epoch,reset_epoch,geometry_id FROM frames WHERE run_id=? AND pts_ns>=? AND pts_ns<? ORDER BY sample_id LIMIT 1");
    selected.Bind(1, run);
    selected.Bind(2, in);
    selected.Bind(3, out);
    require(selected.Next(), "Selected range contains no recorded frames");
    const uint64_t start = selected.Int(0), source_id = selected.Int(1), seek = selected.Int(2),
                   reset = selected.Int(3), geometry = selected.Int(4);
    Statement identity_geometry(
        db.get(), "SELECT revision,coordinate_space FROM geometries WHERE run_id=? AND geometry_id=?");
    identity_geometry.Bind(1, run);
    identity_geometry.Bind(2, geometry);
    if (identity_geometry.Next() && identity_geometry.Text(1) == "original_stitched_pixels") {
      // FieldMaskPayload records the output identity followed by ':' and the
      // publication authorization. The identity itself ends with a newline.
      const auto revision = identity_geometry.Text(0);
      const auto suffix = revision.find("\n:");
      if (suffix != std::string::npos)
        impl->output_generation = revision.substr(0, suffix + 1);
      const auto json = revision.find_first_not_of(" \t\r\n");
      if (impl->output_generation.empty() && json != std::string::npos && revision[json] == '{') {
        const YAML::Node document = YAML::Load(revision);
        const YAML::Node rotation = document["stitching"]["post_stitch_rotate_degrees"];
        if (rotation && !rotation.IsNull()) {
          impl->post_stitch_rotation = rotation.as<double>();
          require(std::isfinite(*impl->post_stitch_rotation), "Archived stitching rotation is invalid");
        }
      }
    }
    uint64_t warmup = start;
    if (options.recompute) {
      Statement checkpoint(
          db.get(),
          "SELECT c.sample_id FROM checkpoints c JOIN frames f USING(run_id,sample_id) WHERE c.run_id=? AND c.sample_id<=? AND f.source_id=? AND f.seek_epoch=? AND f.reset_epoch=? AND f.geometry_id=? ORDER BY c.sample_id DESC LIMIT 1");
      checkpoint.Bind(1, run);
      checkpoint.Bind(2, start);
      checkpoint.Bind(3, source_id);
      checkpoint.Bind(4, seek);
      checkpoint.Bind(5, reset);
      checkpoint.Bind(6, geometry);
      require(checkpoint.Next(), "A native checkpoint is required before the selected sample in this segment");
      warmup = checkpoint.Int(0);
    }
    if (options.prepare_overlays) {
      Statement mask(
          db.get(),
          "SELECT mask_codec,CASE WHEN length(mask)<=8388608 THEN mask END,mask_sha256,mask_to_tracking,coordinate_space "
          "FROM geometries WHERE run_id=? AND geometry_id=?");
      mask.Bind(1, run);
      mask.Bind(2, geometry);
      if (mask.Next() && !mask.IsNull(0)) {
        try {
          require(mask.Text(0) == "png" && !mask.IsNull(1), "Archived rink mask is unsupported or exceeds 8 MiB.");
          require(mask.Text(4) == "original_stitched_pixels", "Archived rink mask has unsupported coordinates.");
          const auto matrix = YAML::Load(mask.Text(3));
          require(matrix.IsSequence() && matrix.size() == 2, "Archived rink mask has no canvas transform.");
          for (size_t row = 0; row < 2; ++row) {
            require(matrix[row].IsSequence() && matrix[row].size() == 3, "Invalid archived mask transform.");
            for (size_t col = 0; col < 3; ++col)
              require(
                  matrix[row][col].as<double>() == (row == col ? 1.0 : 0.0),
                  "Archived rink mask is not in the recorded canvas coordinates.");
          }
          auto bytes = mask.Bytes(1);
          gchar* digest = g_compute_checksum_for_data(
              G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(bytes.data()), bytes.size());
          const bool matches = digest && mask.Text(2) == digest;
          g_free(digest);
          require(matches, "Archived rink mask checksum differs from its recording.");
          impl->rink_mask_png = std::move(bytes);
          impl->rink_mask_unavailable_reason.clear();
        } catch (const std::exception& error) {
          impl->rink_mask_unavailable_reason = error.what();
        }
      }
    }
    auto camera = [&](uint64_t sample, Frame& result) {
      Statement q(
          db.get(), "SELECT role,left,top,width,height FROM cameras WHERE run_id=? AND sample_id=? ORDER BY role");
      q.Bind(1, run);
      q.Bind(2, sample);
      while (q.Next()) {
        hm::BBox box(q.Real(1), q.Real(2), q.Real(1) + q.Real(3), q.Real(2) + q.Real(4));
        if (q.Text(0) == "fast") {
          validate_play_target(box);
          result.fast = box;
          continue;
        }
        validate_box(box);
        if (q.Text(0) == "program")
          result.follower = box;
        else if (q.Text(0) == "program-native")
          result.native_follower = box;
      }
      require(result.fast.has_value() == result.follower.has_value(), "Recording has unmatched camera outputs");
      require(!result.native_follower || result.follower, "Recording has an orphan native Program camera");
    };
    Frame previous_reference, previous_baseline;
    std::unique_ptr<OverlayBuilder> original_drawing, baseline_drawing;
    if (options.prepare_overlays) {
      original_drawing = std::make_unique<OverlayBuilder>();
      if (options.recompute)
        baseline_drawing = std::make_unique<OverlayBuilder>();
    }
    if (options.recompute) {
      Statement previous(
          db.get(),
          "SELECT sample_id,pts_ns FROM frames WHERE run_id=? AND sample_id<? AND source_id=? AND seek_epoch=? AND reset_epoch=? AND geometry_id=? ORDER BY sample_id DESC LIMIT 1");
      previous.Bind(1, run);
      previous.Bind(2, warmup);
      previous.Bind(3, source_id);
      previous.Bind(4, seek);
      previous.Bind(5, reset);
      previous.Bind(6, geometry);
      if (previous.Next()) {
        previous_reference.sample_id = previous.Int(0);
        previous_reference.pts_ns = previous.Int(1);
        camera(previous.Int(0), previous_reference);
        if (previous_reference.native_follower)
          previous_reference.follower = previous_reference.native_follower;
      }
    }
    Statement rows(
        db.get(),
        "SELECT f.sample_id,f.pts_ns,f.source_id,f.seek_epoch,f.reset_epoch,f.geometry_id,g.width,g.height,r.arena_left,r.arena_top,r.arena_right,r.arena_bottom,r.stepped,r.has_received_tracks,r.edge_rotation_left,r.edge_rotation_right,c.state,c.base_state,c.schema_version FROM frames f JOIN geometries g USING(run_id,geometry_id) LEFT JOIN replay_frames r USING(run_id,sample_id) LEFT JOIN checkpoints c USING(run_id,sample_id) WHERE f.run_id=? AND f.sample_id>=? ORDER BY f.sample_id");
    rows.Bind(1, run);
    rows.Bind(2, warmup);
    Statement ranking_events(
        db.get(),
        "SELECT key,value,octet_length(value) FROM config_events "
        "WHERE run_id=? AND sample_boundary=? AND kind='native-ranking'");
    Statement angle_events(
        db.get(),
        "SELECT sample_boundary,kind,key,value FROM config_events WHERE run_id=? AND "
        "(kind='camera-policy' OR (kind='property' AND key IN "
        "('fixed-edge-rotation-angle','fixed-edge-rotation-angle-left','fixed-edge-rotation-angle-right'))) "
        // By boundary first. A recorder writes these in order, so event_id
        // alone agrees for anything it produced, but a merged or hand-made
        // file can carry an earlier boundary later and would then apply it
        // after the samples it belongs to instead of to them.
        "ORDER BY sample_boundary,event_id");
    angle_events.Bind(1, run);
    struct AngleEvent {
      uint64_t boundary;
      std::string kind, key, value;
    };
    std::optional<AngleEvent> pending_angle_event;
    std::optional<Tracker> reference, baseline;
    std::optional<Sample> previous_sample;
    std::optional<ArchivedEdgeAngles> recorded_angles;
    auto apply_recorded_angle_events = [&](uint64_t sample_id) {
      for (;;) {
        if (!pending_angle_event && angle_events.Next()) {
          const auto boundary = angle_events.Int(0);
          require(boundary >= 0, "Negative fixed-edge event boundary");
          pending_angle_event =
              AngleEvent{uint64_t(boundary), angle_events.Text(1), angle_events.Text(2), angle_events.Text(3)};
        }
        if (!pending_angle_event || pending_angle_event->boundary > sample_id)
          return;
        if (pending_angle_event->kind == "property") {
          const float angle = finite_float(pending_angle_event->value);
          if (pending_angle_event->key != "fixed-edge-rotation-angle-right")
            recorded_angles->values.first = angle;
          if (pending_angle_event->key != "fixed-edge-rotation-angle-left")
            recorded_angles->values.second = angle;
        } else {
          const YAML::Node policy = YAML::Load(pending_angle_event->value);
          const YAML::Node camera = policy["camera"];
          const YAML::Node value = camera ? camera["fixed_edge_rotation_angle"] : YAML::Node();
          if (value && !value.IsNull())
            recorded_angles->values = angle_values(value);
        }
        pending_angle_event.reset();
      }
    };
    size_t retained_tracks = 0;
    bool reached_out = false;
    while (rows.Next()) {
      check_cancel(cancelled);
      Sample sample;
      require(!rows.IsNull(1) && rows.Int(1) >= 0, "Missing or negative recording timestamp");
      sample.original.sample_id = rows.Int(0);
      sample.original.pts_ns = rows.Int(1);
      sample.source = rows.Int(2);
      sample.seek = rows.Int(3);
      sample.reset = rows.Int(4);
      // Check the excluded boundary too: a timestamp jump is not evidence that the requested passage exists.
      require(
          sample.source == source_id && sample.seek == seek && sample.reset == reset &&
              uint64_t(rows.Int(5)) == geometry,
          "Selected range crosses a source, seek, reset or geometry boundary");
      if (previous_sample)
        require(sample.original.pts_ns > previous_sample->original.pts_ns, "Nonmonotonic recording timeline");
      if (!impl->original.empty() && sample.original.pts_ns >= out) {
        impl->end_pts_ns = sample.original.pts_ns;
        reached_out = true;
        break;
      }
      const bool native_replay = !rows.IsNull(8);
      require(native_replay || !options.recompute, "Missing exact native replay inputs");
      sample.width = rows.Int(6);
      sample.height = rows.Int(7);
      require(
          sample.width && sample.height && sample.width <= 32768 && sample.height <= 32768, "Invalid recording canvas");
      if (native_replay) {
        sample.arena = hm::BBox(rows.Real(8), rows.Real(9), rows.Real(10), rows.Real(11));
        sample.stepped = rows.Int(12);
        sample.has_received_tracks = rows.Int(13);
        sample.original.edge_rotation_left = rows.Real(14);
        sample.original.edge_rotation_right = rows.Real(15);
      } else {
        // Ordinary HockeyMON archives camera/track observations without native
        // checkpoints. Recorded-only replay uses those rows directly.
        sample.arena = hm::BBox(0, 0, sample.width, sample.height);
        sample.stepped = false;
        sample.has_received_tracks = false;
        if (!recorded_angles)
          recorded_angles = archived_edge_angles(db, run, effective);
        apply_recorded_angle_events(sample.original.sample_id);
        sample.original.edge_rotation_left = recorded_angles->suppress_rotation ? 0.0F : recorded_angles->values.first;
        sample.original.edge_rotation_right =
            recorded_angles->suppress_rotation ? 0.0F : recorded_angles->values.second;
      }
      validate_box(sample.arena);
      require(
          sample.arena.left >= 0 && sample.arena.top >= 0 && sample.arena.right <= sample.width &&
              sample.arena.bottom <= sample.height,
          "Historical arena lies outside canvas");
      if (previous_sample)
        require(same_box(sample.arena, previous_sample->arena), "Selected range crosses an arena boundary");
      require(
          std::isfinite(sample.original.edge_rotation_left) && std::isfinite(sample.original.edge_rotation_right),
          "Invalid camera rotation");
      camera(sample.original.sample_id, sample.original);
      Statement tracks(
          db.get(),
          native_replay
              ? "SELECT tracking_id,left,top,right,bottom FROM replay_tracks WHERE run_id=? AND sample_id=? ORDER BY ordinal"
              : "SELECT tracking_id,left,top,width,height FROM tracks WHERE run_id=? AND sample_id=? ORDER BY ordinal");
      tracks.Bind(1, run);
      tracks.Bind(2, sample.original.sample_id);
      while (tracks.Next()) {
        require(sample.ids.size() < 4096, "Excessive tracks in recording frame");
        sample.ids.push_back(u64(tracks.Text(0)));
        hm::BBox box = native_replay
            ? hm::BBox(tracks.Real(1), tracks.Real(2), tracks.Real(3), tracks.Real(4))
            : hm::BBox(
                  tracks.Real(1), tracks.Real(2), tracks.Real(1) + tracks.Real(3), tracks.Real(2) + tracks.Real(4));
        validate_box(box);
        sample.boxes.push_back(box);
      }
      Statement observations(
          db.get(),
          "SELECT tracking_id,left,top,width,height,class_id,attributes_json FROM tracks "
          "WHERE run_id=? AND sample_id=? ORDER BY ordinal");
      observations.Bind(1, run);
      observations.Bind(2, sample.original.sample_id);
      sample.role_identity_complete = true;
      size_t observed = 0;
      while (observations.Next()) {
        require(++observed <= 4096, "Excessive original tracks in recording frame");
        const auto attributes = YAML::Load(observations.Text(6));
        require(attributes.IsMap(), "Invalid recorded track attributes");
        const auto exact_box = attributes["camera_box_tlbr"];
        observe_role(
            &sample,
            person_roles,
            u64(observations.Text(0)),
            exact_box ? box_node(exact_box)
                      : hm::BBox(
                            observations.Real(1),
                            observations.Real(2),
                            observations.Real(1) + observations.Real(3),
                            observations.Real(2) + observations.Real(4)),
            observations.Int(5),
            bool(exact_box));
      }
      if (!sample.ids.empty() && !observed)
        sample.role_identity_complete = false;
      ranking_events.Reset();
      ranking_events.Bind(1, run);
      ranking_events.Bind(2, sample.original.sample_id);
      if (ranking_events.Next()) {
        require(
            ranking_events.Text(0) == "tlbr-v1" && !ranking_events.IsNull(2) &&
                ranking_events.Int(2) <= int64_t(kMaxArtifact),
            "Invalid or excessive native ranking metadata");
        const auto inputs = YAML::Load(ranking_events.Text(1));
        require(inputs.IsSequence() && inputs.size() <= 4096, "Invalid native ranking inputs");
        sample.ranking_tracks.emplace();
        std::set<size_t> unique;
        for (const auto input : inputs) {
          require(input.IsSequence() && input.size() == 5, "Invalid native ranking input");
          const auto id = input[0].as<uint64_t>();
          require(unique.insert(id).second, "Duplicate native ranking identity");
          sample.ranking_tracks->emplace_back(id, box_node(input, 1));
        }
        require(!ranking_events.Next(), "Duplicate native ranking event for a frame");
      }
      if (options.recompute && !rows.IsNull(16)) {
        require(rows.Int(18) == 1, "Unsupported native checkpoint schema");
        StartingState state;
        state.snapshot = hm::play_tracker::deserialize_snapshot(rows.Text(16));
        state.base = hm::play_tracker::deserialize_snapshot(rows.Text(17)).config;
        state.has_received_tracks = sample.has_received_tracks;
        require(state.base.living_boxes.size() == state.snapshot.living_boxes.size(), "Checkpoint topology differs");
        for (size_t i = 0; i < state.base.living_boxes.size(); ++i) {
          const auto& box = state.base.living_boxes[i];
          const auto& live = state.snapshot.living_boxes[i];
          require(
              box.arena_box && live.config.arena_box && same_box(*box.arena_box, sample.arena) &&
                  same_box(*live.config.arena_box, sample.arena) && box.name == live.config.name,
              "Checkpoint arena or box order differs");
        }
        restore_at_checkpoint(&reference, state);
      }
      if (options.recompute) {
        require(reference.has_value(), "Missing initialization checkpoint");
        require(
            reference->has_received_tracks == sample.has_received_tracks,
            "Native wrapper state differs from recorded history");
        if (!baseline && sample.original.sample_id >= start) {
          impl->start = capture(*reference, previous_reference);
          baseline = restore(impl->start);
          previous_baseline = previous_reference;
        }
        previous_reference =
            step(&*reference, sample, previous_reference, baseline ? original_drawing.get() : nullptr, nullptr, true);
        sample.original.overlays = previous_reference.overlays;
        sample.original.tracking = previous_reference.tracking;
        parity(sample.original, previous_reference, 0.02);
      } else if (original_drawing) {
        const hm::play_tracker::PlayTrackerResults output;
        sample.original.overlays = original_drawing->Build(nullptr, sample, output);
      }
      if (baseline) {
        previous_baseline = step(&*baseline, sample, previous_baseline, baseline_drawing.get());
        previous_baseline.edge_rotation_left =
            impl->original.empty() ? sample.original.edge_rotation_left : impl->original.front().edge_rotation_left;
        previous_baseline.edge_rotation_right =
            impl->original.empty() ? sample.original.edge_rotation_right : impl->original.front().edge_rotation_right;
      }
      if (!options.recompute || baseline) {
        impl->width = sample.width;
        impl->height = sample.height;
        retained_tracks += std::max(sample.ids.size(), sample.observed_ids.size()) +
            (sample.ranking_tracks ? sample.ranking_tracks->size() : 0);
        require(
            impl->samples.size() < kMaxRangeSamples && retained_tracks <= kMaxRangeTracks,
            "Selected range exceeds replay storage limit");
        impl->samples.push_back(sample);
        impl->original.push_back(sample.original);
        if (baseline)
          impl->baseline.push_back(previous_baseline);
      }
      previous_sample = std::move(sample);
    }
    require(reached_out && !impl->samples.empty(), "Selected out point extends beyond this recording segment");
    return std::shared_ptr<ReplaySession>(new ReplaySession(std::move(impl)));
  } catch (const std::exception& e) {
    if (cancelled && cancelled->load())
      return absl::CancelledError("Replay cancelled");
    return absl::InvalidArgumentError(e.what());
  }
}

absl::StatusOr<std::shared_ptr<ReplaySession>> ReplaySession::Prepare(
    const PrepareOptions& options,
    const std::atomic<bool>* cancelled) {
  if (hm::recording::IsSqliteRecordingPath(options.manifest_path))
    return PrepareDatabase(options, cancelled);
  try {
    check_cancel(cancelled);
    require(
        std::isfinite(options.start_seconds) && options.start_seconds >= 0 && std::isfinite(options.duration_seconds) &&
            options.duration_seconds > 0 && options.duration_seconds <= 120 && options.start_seconds < 1e8,
        "Select a finite range from 0 to 120 seconds with a nonnegative start");
    require(
        std::isfinite(options.legacy_tolerance_pixels) && options.legacy_tolerance_pixels >= 0 &&
            options.legacy_tolerance_pixels <= 1,
        "Legacy trajectory tolerance must be between 0 and 1 pixel");
    auto impl = std::make_shared<Impl>();
    impl->options = options;
    impl->options.manifest_path = fs::absolute(options.manifest_path).string();
    impl->manifest_contents = read_artifact(options.manifest_path);
    const auto manifest = YAML::Load(impl->manifest_contents);
    require(
        manifest["schema"].as<std::string>() == "hstream-playtracker-telemetry-v1",
        "Unsupported telemetry manifest schema");
    require(
        manifest["completed"].as<bool>() && manifest["writer_drained"].as<bool>() &&
            !manifest["writer_failed"].as<bool>() && manifest["publication_state"].as<std::string>() == "committed",
        "Experiments require a completed, durably committed telemetry recording");
    const fs::path directory = fs::absolute(options.manifest_path).parent_path();
    const auto sidecars = manifest["sidecars"];
    const bool exact = static_cast<bool>(sidecars["replay"]);
    Lines index(artifact_path(directory, sidecars["frame_index"]), cancelled);
    SparseCsv fast(artifact_path(directory, manifest["hm_compatibility"]["camera_fast_csv"]["file"]), cancelled, 5);
    SparseCsv follower(artifact_path(directory, manifest["hm_compatibility"]["camera_csv"]["file"]), cancelled, 5);
    std::unique_ptr<Lines> replay;
    std::unique_ptr<SparseCsv> tracks;
    const auto history_events = events(artifact_path(directory, sidecars["config_events"]), cancelled);
    for (const auto& event : history_events) {
      if (!event.artifact.empty())
        impl->configuration_artifacts.push_back(artifact_path(directory, YAML::Node(event.artifact)));
    }
    if (!options.legacy_config_path.empty())
      impl->configuration_artifacts.push_back(fs::absolute(options.legacy_config_path).string());
    PersonRoles person_roles;
    if (manifest["config_provenance"] && manifest["config_provenance"]["effective_artifact"])
      person_roles = archived_person_roles(
          YAML::Load(read_artifact(artifact_path(directory, manifest["config_provenance"]["effective_artifact"]))));
    for (const auto& event : history_events)
      if (event.kind == "run-configuration") {
        person_roles =
            archived_person_roles(YAML::Load(read_artifact(artifact_path(directory, YAML::Node(event.artifact)))));
        break;
      }
    SparseCsv role_observations(
        artifact_path(directory, manifest["hm_compatibility"]["tracking_csv"]["file"]), cancelled, 13);
    size_t event_index = 0;
    YAML::Node legacy_yaml;
    hm::BBox legacy_arena;
    std::vector<DsPlayTrackerRuntimeTuning> accumulated;
    float left_angle = 0, right_angle = 0, acceleration_scaling = 0;
    if (exact) {
      replay = std::make_unique<Lines>(artifact_path(directory, sidecars["replay"]), cancelled);
      impl->provenance = "Restored native checkpoint and exact recorded policy inputs";
    } else {
      require(
          options.legacy_arena.has_value(),
          "Legacy CSVs do not contain the historical arena. Supply the original arena rectangle explicitly.");
      legacy_arena = *options.legacy_arena;
      validate_box(legacy_arena);
      const std::string config_path = options.legacy_config_path.empty()
          ? artifact_path(directory, manifest["config_provenance"]["effective_artifact"])
          : options.legacy_config_path;
      legacy_yaml = YAML::Load(read_artifact(config_path))["play-tracker"];
      require(legacy_yaml && legacy_yaml.IsMap(), "Original effective configuration is missing play-tracker");
      tracks = std::make_unique<SparseCsv>(
          artifact_path(directory, manifest["hm_compatibility"]["tracking_csv"]["file"]), cancelled, 13);
      require(
          !history_events.empty() && history_events.front().boundary == 1 &&
              history_events.front().kind == "base-config",
          "Legacy history must contain the original initialization event at sample 1");
      impl->provenance = "Legacy CSV history reconstructed and verified against both recorded camera trajectories (" +
          std::to_string(options.legacy_tolerance_pixels) + " px tolerance); explicit historical arena";
      const auto boxes = legacy_yaml["live-boxes"];
      if (boxes && boxes.IsSequence() && boxes.size()) {
        const auto last = boxes[boxes.size() - 1];
        if (last["arena-angle-from-vertical"])
          left_angle = right_angle = last["arena-angle-from-vertical"].as<float>();
        if (last["dynamic-acceleration-scaling"])
          acceleration_scaling = last["dynamic-acceleration-scaling"].as<float>();
      }
    }
    std::string line;
    require(
        index.next(&line) &&
            line ==
                "Sample,SourceID,SourceFrame,DecodedSourceID,DecodedSequence,PTS_NS,NTP_NS,SeekEpoch,Width,Height,DetectionCount,TrackCount,HasCamera",
        "Invalid frame-index header");
    std::optional<Tracker> reference;
    std::optional<Tracker> baseline;
    Frame previous_reference, previous_baseline;
    std::unique_ptr<OverlayBuilder> original_drawing, baseline_drawing;
    if (options.prepare_overlays) {
      original_drawing = std::make_unique<OverlayBuilder>();
      baseline_drawing = std::make_unique<OverlayBuilder>();
    }
    std::optional<Sample> previous_sample;
    uint64_t origin = 0, in = 0, out = 0;
    bool started = false, reached_out = false;
    size_t retained_tracks = 0;
    while (index.next(&line)) {
      check_cancel(cancelled);
      const auto row = csv(line);
      require(row.size() == 13, "Invalid frame-index column count");
      Sample sample;
      sample.original.sample_id = u64(row[0]);
      sample.source = u64(row[1]);
      sample.original.pts_ns = u64(row[5]);
      sample.seek = u64(row[7]);
      const auto width = u64(row[8]), height = u64(row[9]), track_count = u64(row[11]);
      require(
          width > 0 && width <= 32768 && height > 0 && height <= 32768 && track_count <= 4096,
          "Invalid canvas size or excessive track count in recording");
      sample.width = width;
      sample.height = height;
      require(
          sample.original.sample_id > 0 &&
              (!previous_sample || sample.original.sample_id > previous_sample->original.sample_id),
          "Frame-index sample IDs must be strictly increasing");
      if (!previous_sample) {
        origin = sample.original.pts_ns;
        require(
            origin < std::numeric_limits<uint64_t>::max() - uint64_t((options.start_seconds + 121) * 1e9),
            "Recording timestamp overflows range");
        in = origin + uint64_t(options.start_seconds * 1e9);
        out = in + uint64_t(options.duration_seconds * 1e9);
      }
      const auto fast_rows = fast.take(sample.original.sample_id);
      const auto follower_rows = follower.take(sample.original.sample_id);
      require(
          fast_rows.size() <= 1 && follower_rows.size() <= 1 && fast_rows.size() == follower_rows.size(),
          "Camera recording requires matching, unique fast and follower rows");
      require((u64(row[12]) != 0) == !follower_rows.empty(), "Camera availability disagrees with frame index");
      if (!fast_rows.empty()) {
        sample.original.fast = tlwh(fast_rows.front(), 1);
        sample.original.follower = tlwh(follower_rows.front(), 1);
      }
      std::optional<std::map<size_t, hm::BBox>> ranking_boxes;
      if (exact) {
        require(replay->next(&line), "Replay sidecar ends before frame index");
        const auto record = YAML::Load(line);
        require(
            record["schema"].as<int>() == 1 && record["sample_id"].as<uint64_t>() == sample.original.sample_id &&
                record["source_id"].as<uint64_t>() == sample.source &&
                record["pts_ns"].as<uint64_t>() == sample.original.pts_ns &&
                record["seek_epoch"].as<uint64_t>() == sample.seek && record["width"].as<uint32_t>() == sample.width &&
                record["height"].as<uint32_t>() == sample.height,
            "Replay sidecar identity does not match frame index");
        sample.reset = record["reset_epoch"].as<uint64_t>();
        sample.arena = box_node(record["arena"]);
        sample.stepped = record["stepped"].as<bool>();
        sample.has_received_tracks = record["has_received_tracks"].as<bool>();
        const auto inputs = record["tracks"];
        require(
            inputs.IsSequence() && inputs.size() <= 4096 && (!sample.stepped || inputs.size() <= track_count),
            "Replay policy input count disagrees with frame index");
        for (const auto input : inputs) {
          require(input.IsSequence() && input.size() == 5, "Invalid replay policy input");
          sample.ids.push_back(input[0].as<uint64_t>());
          sample.boxes.push_back(box_node(input, 1));
        }
        if (const auto ranking = record["ranking_tracks"]) {
          require(ranking.IsSequence() && ranking.size() <= track_count, "Invalid replay ranking inputs");
          ranking_boxes.emplace();
          for (const auto input : ranking) {
            require(input.IsSequence() && input.size() == 5, "Invalid replay ranking input");
            require(
                ranking_boxes->emplace(input[0].as<uint64_t>(), box_node(input, 1)).second,
                "Duplicate replay ranking identity");
          }
        }
        if (record["checkpoint"]) {
          sample.checkpoint = record["checkpoint"].as<std::string>();
          sample.base_checkpoint = record["base_checkpoint"].as<std::string>();
          require(!sample.checkpoint.empty() && !sample.base_checkpoint.empty(), "Empty native replay checkpoint");
        }
        if (record["edge_rotation_left"])
          sample.original.edge_rotation_left = record["edge_rotation_left"].as<float>();
        if (record["edge_rotation_right"])
          sample.original.edge_rotation_right = record["edge_rotation_right"].as<float>();
        require(
            std::isfinite(sample.original.edge_rotation_left) && std::isfinite(sample.original.edge_rotation_right),
            "Non-finite replay edge rotation");
      } else {
        sample.arena = legacy_arena;
        const auto track_rows = tracks->take(sample.original.sample_id);
        require(track_rows.size() == track_count, "Tracking CSV count disagrees with frame index");
        for (const auto& tracked : track_rows) {
          sample.ids.push_back(u64(tracked[1]));
          sample.boxes.push_back(tlwh(tracked, 2));
        }
        sample.reset = previous_sample ? previous_sample->reset : 0;
      }
      sample.role_identity_complete = true;
      const auto observations = role_observations.take(sample.original.sample_id);
      require(observations.size() == track_count, "Original tracking count disagrees with frame index");
      for (const auto& row : observations) {
        const auto class_id = u64(row[7]);
        require(class_id <= std::numeric_limits<int>::max(), "Invalid recorded person class");
        const auto id = u64(row[1]);
        auto box = tlwh(row, 2);
        bool exact_box = false;
        if (ranking_boxes) {
          const auto found = ranking_boxes->find(id);
          if (found != ranking_boxes->end()) {
            box = found->second;
            exact_box = true;
            ranking_boxes->erase(found);
          }
        }
        observe_role(&sample, person_roles, id, box, static_cast<int>(class_id), exact_box);
      }
      require(!ranking_boxes || ranking_boxes->empty(), "Ranking input missing from original observations");
      if (!sample.ids.empty() && observations.empty())
        sample.role_identity_complete = false;
      require(
          sample.arena.left >= 0 && sample.arena.top >= 0 && sample.arena.right <= sample.width &&
              sample.arena.bottom <= sample.height,
          "Historical arena lies outside the recorded canvas");
      bool boundary = previous_sample &&
          (sample.source != previous_sample->source || sample.seek != previous_sample->seek ||
           sample.reset != previous_sample->reset || sample.width != previous_sample->width ||
           sample.height != previous_sample->height || !same_box(sample.arena, previous_sample->arena));
      if (!exact) {
        while (event_index < history_events.size() &&
               history_events[event_index].boundary <= sample.original.sample_id) {
          const auto& event = history_events[event_index++];
          if (event.kind == "seek") {
            boundary = previous_sample.has_value();
            reference.reset();
          } else if (event.kind == "base-config") {
            if (event.boundary != 1) {
              legacy_yaml =
                  YAML::Load(read_artifact(artifact_path(directory, YAML::Node(event.artifact))))["play-tracker"];
              for (auto box : legacy_yaml["live-boxes"])
                box["arena-angle-from-vertical"] = 0.5f * (left_angle + right_angle);
              const auto live_boxes = legacy_yaml["live-boxes"];
              require(live_boxes.IsSequence() && live_boxes.size(), "Reloaded config has no live boxes");
              legacy_yaml["live-boxes"][live_boxes.size() - 1]["dynamic-acceleration-scaling"] = acceleration_scaling;
              ++sample.reset;
              boundary = previous_sample.has_value();
              reference.reset();
            }
          } else {
            DsPlayTrackerRuntimeTuning tuning;
            if (event.kind == "runtime-tuning") {
              const auto parsed = DsPlayTrackerLoadRuntimeTuningContents(
                  read_artifact(artifact_path(directory, YAML::Node(event.artifact))));
              require(parsed.ok(), parsed.status().ToString());
              tuning = *parsed;
            } else if (event.kind == "property") {
              tuning.update_motion_tuning = false;
              if (event.key == "dynamic-acceleration-scaling") {
                acceleration_scaling = finite_float(event.value);
                tuning.dynamic_acceleration_scaling = acceleration_scaling;
              } else {
                const float angle = finite_float(event.value);
                require(
                    event.key == "fixed-edge-rotation-angle" || event.key == "fixed-edge-rotation-angle-left" ||
                        event.key == "fixed-edge-rotation-angle-right",
                    "Unsupported historical runtime property: " + event.key);
                if (event.key != "fixed-edge-rotation-angle-right")
                  left_angle = angle;
                if (event.key != "fixed-edge-rotation-angle-left")
                  right_angle = angle;
                tuning.apply_to_fast_box = true;
                tuning.arena_angle_from_vertical = 0.5f * (left_angle + right_angle);
              }
            } else {
              throw ReplayError("Unsupported historical configuration event: " + event.kind);
            }
            validate_tuning(tuning);
            accumulated.push_back(tuning);
            if (reference) {
              const auto status = DsPlayTrackerApplyCpuRuntimeTuning(&*reference, tuning);
              require(status.ok(), status.ToString());
            }
          }
        }
        sample.original.edge_rotation_left = left_angle;
        sample.original.edge_rotation_right = right_angle;
      }
      // Out is an actual sample boundary, and is excluded from every trajectory.
      if (started && sample.original.pts_ns >= out) {
        impl->end_pts_ns = sample.original.pts_ns;
        reached_out = true;
        break;
      }
      if (started && (boundary || sample.original.pts_ns <= previous_sample->original.pts_ns))
        throw ReplayError("Selected range crosses a source, seek, reset, geometry, or nonmonotonic timeline boundary");
      if (boundary) {
        reference.reset();
        previous_reference = {};
      }
      if (exact && !sample.checkpoint.empty()) {
        StartingState state;
        state.snapshot = hm::play_tracker::deserialize_snapshot(sample.checkpoint);
        const auto base_snapshot = hm::play_tracker::deserialize_snapshot(sample.base_checkpoint);
        state.base = base_snapshot.config;
        state.has_received_tracks = sample.has_received_tracks;
        require(
            state.base.living_boxes.size() == state.snapshot.living_boxes.size(),
            "Checkpoint base live-box topology differs");
        for (size_t i = 0; i < state.base.living_boxes.size(); ++i) {
          const auto& box = state.base.living_boxes[i];
          require(
              box.arena_box && same_box(*box.arena_box, sample.arena) &&
                  box.name == state.snapshot.living_boxes[i].config.name,
              "Checkpoint base arena or live-box order differs from effective state");
        }
        for (const auto& box : state.snapshot.living_boxes)
          require(
              box.config.arena_box && same_box(*box.config.arena_box, sample.arena),
              "Checkpoint arena differs from replay sample");
        restore_at_checkpoint(&reference, state);
      }
      if (!reference && exact)
        throw ReplayError("A native checkpoint is required at the recording/segment initialization boundary");
      if (!reference) {
        auto created = DsPlayTrackerCreateCpuTracker(sample.arena, legacy_yaml);
        require(created.ok(), created.status().ToString());
        reference = std::move(*created);
        reference->largest_before_roles = false;
        for (const auto& tuning : accumulated) {
          const auto status = DsPlayTrackerApplyCpuRuntimeTuning(&*reference, tuning);
          require(status.ok(), status.ToString());
        }
      }
      if (exact)
        require(
            sample.has_received_tracks == reference->has_received_tracks,
            "Replay wrapper state disagrees with the preceding native history");
      if (!started && sample.original.pts_ns >= in) {
        impl->start = capture(*reference, previous_reference);
        baseline = restore(impl->start);
        previous_baseline = previous_reference;
        impl->width = sample.width;
        impl->height = sample.height;
        started = true;
      }
      previous_reference =
          step(&*reference, sample, previous_reference, baseline ? original_drawing.get() : nullptr, nullptr, true);
      sample.original.overlays = previous_reference.overlays;
      sample.original.tracking = previous_reference.tracking;
      parity(sample.original, previous_reference, exact ? 0.02 : options.legacy_tolerance_pixels);
      if (started) {
        retained_tracks += std::max(sample.ids.size(), sample.observed_ids.size());
        require(
            impl->samples.size() < kMaxRangeSamples && retained_tracks <= kMaxRangeTracks,
            "Selected range exceeds bounded replay sample/track storage; select a shorter range");
        previous_baseline = step(&*baseline, sample, previous_baseline, baseline_drawing.get());
        // A trial freezes camera geometry at its fork, just like its policy.
        previous_baseline.edge_rotation_left =
            impl->original.empty() ? sample.original.edge_rotation_left : impl->original.front().edge_rotation_left;
        previous_baseline.edge_rotation_right =
            impl->original.empty() ? sample.original.edge_rotation_right : impl->original.front().edge_rotation_right;
        impl->original.push_back(sample.original);
        impl->baseline.push_back(previous_baseline);
        sample.checkpoint.clear();
        sample.base_checkpoint.clear();
        impl->samples.push_back(sample);
      }
      previous_sample = std::move(sample);
    }
    require(started && !impl->samples.empty(), "Selected in point is outside the recording");
    require(reached_out, "Selected out point extends beyond the recording; choose a shorter range");
    check_cancel(cancelled);
    return std::shared_ptr<ReplaySession>(new ReplaySession(std::move(impl)));
  } catch (const std::exception& error) {
    if (cancelled && cancelled->load(std::memory_order_relaxed))
      return absl::CancelledError("Replay cancelled");
    return absl::InvalidArgumentError(error.what());
  }
}

absl::StatusOr<TrialResult> ReplaySession::RunTrial(
    std::string name,
    const DsPlayTrackerRuntimeTuning& tuning,
    const std::atomic<bool>* cancelled,
    const RinkCameraSetup* rink_camera) const {
  try {
    check_cancel(cancelled);
    require(impl_->options.recompute, "This session contains only the recorded camera trajectory");
    validate_tuning(tuning);
    Tracker tracker = restore(impl_->start);
    const auto status = DsPlayTrackerApplyCpuRuntimeTuning(&tracker, tuning);
    require(status.ok(), status.ToString());
    hm::play_tracker::validate_snapshot(tracker.play_tracker->snapshot());
    TrialResult result{std::move(name), tuning, {}};
    std::unique_ptr<RinkCameraGuide> guide;
    if (rink_camera) {
      require(bool(rink_camera->map), "Rink-aware framing needs a reviewed map");
      const auto rotation = RinkCameraRotation(*rink_camera->map);
      require(rotation.ok(), rotation.status().ToString());
      guide = std::make_unique<RinkCameraGuide>(*rink_camera, *rotation, impl_->width, impl_->height);
      result.rink_camera = *rink_camera;
    }
    Frame previous = impl_->start.previous;
    std::unique_ptr<OverlayBuilder> drawing;
    if (impl_->options.prepare_overlays)
      drawing = std::make_unique<OverlayBuilder>();
    for (const auto& sample : impl_->samples) {
      check_cancel(cancelled);
      auto input = role_filtered(sample, tuning);
      if (tuning.ignore_referees || tuning.ignore_goalies)
        input.stepped = tracker.has_received_tracks || !input.ids.empty();
      previous = step(&tracker, input, previous, drawing.get(), guide.get());
      previous.edge_rotation_left = impl_->original.front().edge_rotation_left;
      previous.edge_rotation_right = impl_->original.front().edge_rotation_right;
      result.frames.push_back(previous);
    }
    return result;
  } catch (const std::exception& error) {
    if (cancelled && cancelled->load(std::memory_order_relaxed))
      return absl::CancelledError("Replay cancelled");
    return absl::InvalidArgumentError(error.what());
  }
}

absl::StatusOr<double> ReplaySession::RinkCameraRotation(const stitching::PlaybackRinkMap& map) const {
  const auto rotation = map.OutputRotation(impl_->output_generation, impl_->width, impl_->height);
  if (!rotation || map.fit.state != stitching::RinkMapState::kReady)
    return absl::FailedPreconditionError(
        "Rink-aware framing requires a reviewed map matching this recording's calibration and canvas");
  return *rotation;
}

const std::vector<Frame>& ReplaySession::original() const {
  return impl_->original;
}
const std::vector<Frame>& ReplaySession::baseline() const {
  return impl_->baseline;
}
uint32_t ReplaySession::width() const {
  return impl_->width;
}
uint32_t ReplaySession::height() const {
  return impl_->height;
}
uint64_t ReplaySession::end_pts_ns() const {
  return impl_->end_pts_ns;
}
const std::string& ReplaySession::provenance() const {
  return impl_->provenance;
}
const std::string& ReplaySession::rink_mask_png() const {
  return impl_->rink_mask_png;
}
const std::string& ReplaySession::rink_mask_unavailable_reason() const {
  return impl_->rink_mask_unavailable_reason;
}
const std::string& ReplaySession::output_generation() const {
  return impl_->output_generation;
}
const std::optional<double>& ReplaySession::post_stitch_rotation() const {
  return impl_->post_stitch_rotation;
}
const std::string& ReplaySession::manifest_path() const {
  return impl_->options.manifest_path;
}

absl::Status ReplaySession::SaveTrial(
    const std::string& path,
    const TrialResult& trial,
    const MediaBinding& media,
    const std::atomic<bool>* cancelled) const {
  try {
    check_cancel(cancelled);
    require(impl_->options.recompute, "Recorded-only sessions cannot save native replay trials");
    require(
        trial.frames.size() == impl_->samples.size() && !trial.frames.empty(), "Trial does not belong to this range");
    const bool has_media = !media.path.empty();
    if (has_media) {
      const auto geometry = ValidatePanoramaGeometry(media.width, media.height, impl_->width, impl_->height);
      require(geometry.ok(), geometry.ToString());
      require(fs::is_regular_file(media.path), "Bound source file is missing");
    } else {
      require(!media.width && !media.height && !media.stitching, "Media geometry requires a bound source file");
    }
    const auto recording = YAML::Load(impl_->manifest_contents);
    const fs::path directory = fs::path(impl_->options.manifest_path).parent_path();
    const auto protects = [&path](const std::string& artifact) {
      return fs::exists(path) && fs::exists(artifact) && fs::equivalent(path, artifact);
    };
    require(
        !protects(media.path) && !protects(impl_->options.manifest_path),
        "A trial descriptor cannot replace its source media or recording manifest");
    if (media.stitching) {
      require(
          media.width == impl_->width && media.height == impl_->height,
          "Original-camera stitching must use the recorded canvas dimensions");
      require(!media.stitching->artifact_revision.empty(), "Prepare the original-camera stitching maps before saving");
      for (const auto& artifact : media.stitching->artifact_paths)
        require(!protects(artifact), "A trial descriptor cannot replace an original stitching artifact");
      for (const auto& camera : media.stitching->cameras) {
        require(!camera.files.empty(), "Original camera playlist is empty");
        for (const auto& file : camera.files) {
          require(fs::is_regular_file(file), "Original camera chapter is missing: " + file);
          require(!protects(file), "A trial descriptor cannot replace an original camera chapter");
        }
      }
    }
    for (const auto& artifact : recording["sidecars"])
      require(
          !protects(artifact_path(directory, artifact.second)), "A trial descriptor cannot replace recording sidecars");
    for (const auto& artifact : recording["hm_compatibility"]) {
      if (artifact.second.IsMap() && artifact.second["file"])
        require(
            !protects(artifact_path(directory, artifact.second["file"])),
            "A trial descriptor cannot replace training CSVs");
    }
    for (const char* key : {"source_artifact", "effective_artifact"}) {
      if (recording["config_provenance"] && recording["config_provenance"][key])
        require(
            !protects(artifact_path(directory, recording["config_provenance"][key])),
            "A trial descriptor cannot replace original configuration artifacts");
    }
    for (const auto& artifact : impl_->configuration_artifacts)
      require(!protects(artifact), "A trial descriptor cannot replace historical or supplied configuration artifacts");
    YAML::Node document;
    document["schema"] = "hstream-camera-experiment-v1";
    document["name"] = trial.name;
    document["manifest"] = impl_->options.manifest_path;
    document["run_id"] = impl_->options.run_id;
    document["manifest_contents"] = impl_->manifest_contents;
    document["provenance"] = impl_->provenance;
    document["first_sample"] = impl_->original.front().sample_id;
    document["in_pts_ns"] = impl_->original.front().pts_ns;
    document["out_pts_ns"] = impl_->end_pts_ns;
    document["source_id"] = impl_->samples.front().source;
    document["seek_epoch"] = impl_->samples.front().seek;
    document["reset_epoch"] = impl_->samples.front().reset;
    for (const float coordinate :
         {impl_->samples.front().arena.left,
          impl_->samples.front().arena.top,
          impl_->samples.front().arena.right,
          impl_->samples.front().arena.bottom})
      document["arena"].push_back(coordinate);
    document["start_checkpoint"] = hm::play_tracker::serialize_snapshot(impl_->start.snapshot);
    document["start_has_received_tracks"] = impl_->start.has_received_tracks;
    hm::play_tracker::PlayTracker base(impl_->samples.front().arena, impl_->start.base);
    document["base_checkpoint"] = hm::play_tracker::serialize_snapshot(base.snapshot());
    document["tuning"] = tuning_node(trial.tuning);
    document["update_motion_tuning"] = trial.tuning.update_motion_tuning;
    if (trial.rink_camera) {
      require(bool(trial.rink_camera->map), "Rink trial has no map snapshot");
      const auto rotation = RinkCameraRotation(*trial.rink_camera->map);
      require(rotation.ok(), rotation.status().ToString());
      auto guide = document["rink_camera"];
      guide["version"] = 1;
      guide["anticipate"] = trial.rink_camera->settings.anticipate;
      guide["frame_goals"] = trial.rink_camera->settings.frame_goals;
      guide["adaptive_zoom"] = trial.rink_camera->settings.adaptive_zoom;
      guide["output_generation"] = impl_->output_generation;
      guide["rotation_degrees"] = *rotation;
      guide["reviewed_map"] = trial.rink_camera->map->source_document;
      guide["scope"] = "Experimental replay framing adjustment; native tracking inputs and state unchanged";
    }
    auto binding = document["media"];
    if (has_media) {
      binding["path"] = fs::absolute(media.path).string();
      binding["size_bytes"] = fs::file_size(media.path);
      binding["modified_ticks"] = fs::last_write_time(media.path).time_since_epoch().count();
      binding["width"] = media.width;
      binding["height"] = media.height;
      binding["video_origin_pts_ns"] = media.video_origin_pts_ns;
      binding["identity"] =
          "Manually bound sources, stitching geometry and time; content identity requires operator verification";
    }
    binding["canvas_width"] = impl_->width;
    binding["canvas_height"] = impl_->height;
    binding["telemetry_origin_pts_ns"] = media.telemetry_origin_pts_ns;
    binding["kind"] = has_media ? (media.stitching ? "original-cameras" : "panorama") : "none";
    if (media.stitching) {
      auto stitching = binding["stitching"];
      stitching["directory"] = media.stitching->directory;
      stitching["artifact_revision"] = media.stitching->artifact_revision;
      for (const auto& artifact : media.stitching->artifact_paths)
        stitching["artifact_paths"].push_back(artifact);
      stitching["config_contents"] = media.stitching->config_contents;
      stitching["post_stitch_rotate_degrees"] = media.stitching->rotation;
      stitching["high_bit_depth"] = media.stitching->high_bit_depth;
      stitching["exposure"] = media.stitching->exposure;
      stitching["shadow_lift"] = media.stitching->shadow_lift;
      stitching["shadow_lift_black_point"] = media.stitching->shadow_lift_black_point;
      stitching["blend_mode"] = media.stitching->blend_mode;
      stitching["blend_feather_fraction"] = media.stitching->blend_feather_fraction;
      stitching["max_output_width"] = media.stitching->max_output_width;
      for (const auto& source : media.stitching->cameras) {
        YAML::Node camera;
        camera["offset_ns"] = source.offset_ns;
        for (const auto& file : source.files) {
          YAML::Node chapter;
          chapter["path"] = fs::absolute(file).string();
          chapter["size_bytes"] = fs::file_size(file);
          chapter["modified_ticks"] = fs::last_write_time(file).time_since_epoch().count();
          camera["chapters"].push_back(chapter);
        }
        stitching["cameras"].push_back(camera);
      }
    }
    auto trial_tracker = restore(impl_->start);
    const auto tuning_status = DsPlayTrackerApplyCpuRuntimeTuning(&trial_tracker, trial.tuning);
    require(tuning_status.ok(), tuning_status.ToString());
    bool observed = impl_->start.has_received_tracks;
    for (size_t i = 0; i < trial.frames.size(); ++i) {
      check_cancel(cancelled);
      const auto& frame = trial.frames[i];
      auto sample = role_filtered(impl_->samples[i], trial.tuning);
      if (trial.tuning.ignore_referees || trial.tuning.ignore_goalies) {
        observed = observed || !sample.ids.empty();
        sample.stepped = observed;
      }
      require(
          frame.sample_id == sample.original.sample_id && frame.pts_ns == sample.original.pts_ns,
          "Trial frame identity differs from prepared session");
      YAML::Node row;
      row["sample_id"] = frame.sample_id;
      row["pts_ns"] = frame.pts_ns;
      row["stepped"] = sample.stepped;
      row["largest_bbox_count"] = largest_count_for_sample(sample, trial_tracker.play_tracker_config);
      for (size_t j = 0; j < sample.ids.size(); ++j) {
        YAML::Node track;
        track.push_back(uint64_t(sample.ids[j]));
        for (const float coordinate :
             {sample.boxes[j].left, sample.boxes[j].top, sample.boxes[j].right, sample.boxes[j].bottom})
          track.push_back(coordinate);
        row["tracks"].push_back(track);
      }
      for (const auto& pair : {std::make_pair("fast", frame.fast), std::make_pair("follower", frame.follower)}) {
        if (pair.second) {
          for (const float coordinate : {pair.second->left, pair.second->top, pair.second->right, pair.second->bottom})
            row[pair.first].push_back(coordinate);
        }
      }
      row["edge_rotation_left"] = frame.edge_rotation_left;
      row["edge_rotation_right"] = frame.edge_rotation_right;
      if (frame.rink_camera) {
        auto guide = row["rink_camera"];
        guide["active"] = frame.rink_camera->active;
        guide["located_players"] = frame.rink_camera->located;
        guide["speed_mps"] = frame.rink_camera->speed_mps;
        guide["lead_pixels"] = frame.rink_camera->lead_pixels;
        guide["zoom_ratio"] = frame.rink_camera->zoom_ratio;
        guide["goal"] = frame.rink_camera->goal;
      }
      document["frames"].push_back(row);
    }
    YAML::Emitter emitter;
    emitter.SetFloatPrecision(std::numeric_limits<float>::max_digits10);
    emitter.SetDoublePrecision(std::numeric_limits<double>::max_digits10);
    check_cancel(cancelled);
    emitter << document;
    check_cancel(cancelled);
    require(emitter.good(), "Could not serialize trial descriptor");
    struct Temporary {
      std::string path;
      int fd{-1};
      ~Temporary() {
        if (fd >= 0)
          ::close(fd);
        if (!path.empty())
          ::unlink(path.c_str());
      }
    } temporary{path + ".tmp-XXXXXX"};
    temporary.fd = ::mkstemp(temporary.path.data());
    require(temporary.fd >= 0, "Could not create trial descriptor: " + path);
    const std::string contents = std::string(emitter.c_str()) + '\n';
    size_t written = 0;
    while (written < contents.size()) {
      check_cancel(cancelled);
      const ssize_t count = ::write(temporary.fd, contents.data() + written, contents.size() - written);
      if (count < 0 && errno == EINTR)
        continue;
      require(count > 0, "Could not write trial descriptor: " + path);
      written += count;
    }
    require(::fsync(temporary.fd) == 0, "Could not synchronize trial descriptor: " + path);
    check_cancel(cancelled);
    require(::rename(temporary.path.c_str(), path.c_str()) == 0, "Could not commit trial descriptor: " + path);
    temporary.path.clear();
    return absl::OkStatus();
  } catch (const std::exception& error) {
    if (cancelled && cancelled->load(std::memory_order_relaxed))
      return absl::CancelledError(error.what());
    return absl::InvalidArgumentError(error.what());
  }
}
} // namespace hm::playtracker_replay
