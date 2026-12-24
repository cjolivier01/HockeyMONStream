#include "hstream/src/libs/scoreboard/ScoreboardMapFrame.h"

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/StereoFramePlan.h"
#include "hstream/src/libs/media/VideoStill.h"
#include "hstream/src/libs/scoreboard/LayoutRecording.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RemapTiff.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hm::scoreboard {
namespace fs = std::filesystem;
namespace {
using Cancel = std::function<bool()>;
using Project = stitching::HuginProject;

struct Camera {
  std::vector<std::string> names, files;
  double frame_offset;
};

absl::StatusOr<std::array<Camera, 2>> Cameras(
    const fs::path& game,
    const YAML::Node& config,
    const LayoutFrameSources* authorized) {
  std::array<Camera, 2> result;
  try {
    auto offsets = get_node(config, "game.stitching.frame_offsets");
    if (!offsets || !offsets->IsMap())
      offsets = get_node(config, "stitching.frame_offsets");
    for (int i = 0; i < 2; ++i) {
      const std::string role = i ? "right" : "left";
      const auto list = config["game"]["videos"][role];
      if (!list.IsSequence() || !list.size())
        return absl::FailedPreconditionError(
            "Select the left and right game recordings to generate a scoreboard frame.");
      auto& camera = result[i];
      camera.names = list.as<std::vector<std::string>>();
      if (authorized) {
        const auto pins = authorized->find(role);
        if (pins == authorized->end() || pins->second.size() != camera.names.size())
          return absl::FailedPreconditionError("The selected recording chapters changed. Select the game again.");
        camera.files = pins->second;
      } else {
        for (const auto& file : camera.names)
          camera.files.push_back((game / file).string());
      }
      for (const auto& file : camera.files) {
        std::error_code error;
        if (!fs::is_regular_file(file, error) || fs::file_size(file, error) == 0 || error)
          return absl::FailedPreconditionError(
              "Restore the " + role + " game recording to generate a scoreboard frame.");
      }
      if (!offsets || !offsets->IsMap() || !(*offsets)[role].IsScalar())
        return absl::FailedPreconditionError("Run stitching calibration to synchronize the two cameras.");
      camera.frame_offset = (*offsets)[role].as<double>();
      if (!std::isfinite(camera.frame_offset) || camera.frame_offset < 0)
        return absl::FailedPreconditionError("Run stitching calibration to update the camera offsets.");
    }
  } catch (const YAML::Exception&) {
    return absl::FailedPreconditionError("Select both game recordings and run stitching calibration.");
  }
  return result;
}

struct CameraMap {
  cv::Rect placed; // Relative to the requested rectangle.
  cv::Size source;
  cv::Mat x, y;
  int valid = 0;
  bool display_oriented = false;
};

absl::StatusOr<std::array<CameraMap, 2>> ReadMaps(
    const fs::path& game,
    const std::string& generation,
    cv::Rect area,
    const Cancel& cancel) {
  auto lock = stitching::try_lock_canvas_constraint_snapshot(game);
  if (!lock.ok())
    return lock.status();
  if (!*lock)
    return absl::UnavailableError("Wait for stitching calibration to finish.");
  std::string current;
  HM_ASSIGN_OR_RETURN(current, stitching::inspect_stitch_artifact_generation_id_locked(game, cancel));
  if (current != generation)
    return absl::AbortedError("Stitching calibration changed. Reopen the scoreboard layouts.");
  std::optional<Project::CanvasProvenance> provenance;
  HM_ASSIGN_OR_RETURN(provenance, Project::ReadCanvasProvenanceLocked(game));
  if (!provenance || !provenance->source_sizes)
    return absl::FailedPreconditionError("Run stitching calibration to record the source camera dimensions.");
  auto dir = game_storage::StateDirectory(game);
  std::array<stitching::RemapPlacement, 2> placements;
  for (int i = 0; i < 2; ++i) {
    HM_ASSIGN_OR_RETURN(
        placements[i], stitching::ReadRemapPlacement(dir / (i ? "mapping_0001.tif" : "mapping_0000.tif")));
  }
  cv::Size canvas;
  HM_ASSIGN_OR_RETURN(canvas, stitching::NormalizeRemapPlacements(&placements));
  if (area.empty() || (area & cv::Rect({}, canvas)) != area)
    return absl::InvalidArgumentError("The scoreboard rectangle is outside the calibrated stitching maps.");
  std::array<CameraMap, 2> maps;
  for (int i = 0; i < 2; ++i) {
    auto& map = maps[i];
    map.display_oriented = provenance->display_oriented;
    const auto& dims = provenance->source_sizes->at(i);
    map.source = {dims[0], dims[1]};
    const auto& p = placements[i];
    const cv::Point origin(static_cast<int>(p.position.x), static_cast<int>(p.position.y));
    const cv::Rect part = area & cv::Rect(origin, p.size);
    if (part.empty())
      continue;
    map.placed = part - area.tl();
    const std::string prefix = i ? "mapping_0001_" : "mapping_0000_";
    auto load = [&](const char* suffix, cv::Mat& plane) {
      const auto rect = part - origin;
      plane.create(rect.size(), CV_16UC1);
      return stitching::VisitRemapTiff(
          dir / (prefix + suffix),
          p.size,
          rect,
          [&](const uint16_t* row, int n, int x, int y) {
            std::memcpy(plane.ptr<uint16_t>(y - rect.y) + x - rect.x, row, n * sizeof(*row));
          },
          cancel);
    };
    HM_RETURN_IF_ERROR(load("x.tif", map.x));
    HM_RETURN_IF_ERROR(load("y.tif", map.y));
    for (int y = 0; y < map.y.rows; ++y) {
      const auto* xs = map.x.ptr<uint16_t>(y);
      const auto* ys = map.y.ptr<uint16_t>(y);
      for (int x = 0; x < map.x.cols; ++x)
        map.valid +=
            xs[x] < map.source.width && ys[x] < map.source.height && xs[x] != UINT16_MAX && ys[x] != UINT16_MAX;
    }
  }
  return maps;
}

struct Source {
  LayoutRecording recording;
  std::vector<LayoutFileSnapshot> earlier_chapters;
  media::Mp4VideoTrack track;
  int64_t time;
};

// Apply the same start-frame rounding as Program, including mixed-rate inputs.
// Locate the chosen native frame on its own ordered chapter timeline.
absl::StatusOr<std::array<Source, 2>> AlignedPair(
    const std::array<Camera, 2>& cameras,
    int64_t start_ns,
    int64_t timeout,
    const Cancel& cancel) {
  if (start_ns < 0)
    return absl::InvalidArgumentError("Playback start must be nonnegative");
  std::array<Source, 2> pair;
  for (size_t i = 0; i < pair.size(); ++i) {
    HM_ASSIGN_OR_RETURN(pair[i].recording, LayoutRecording::Open(cameras[i].files.front()));
    HM_ASSIGN_OR_RETURN(pair[i].track, media::ReadMp4VideoTrack(pair[i].recording.url(), timeout, cancel));
  }
  const auto& left = pair[0].track;
  const auto& right = pair[1].track;
  media::StereoFrameRates rates;
  HM_ASSIGN_OR_RETURN(rates, media::ResolveStereoFrameRates(left.fps_n, left.fps_d, right.fps_n, right.fps_d));
  std::array<uint64_t, 2> indices;
  if (rates.step[0] == rates.step[1]) {
    media::StereoFramePlan plan;
    HM_ASSIGN_OR_RETURN(
        plan,
        media::PlanStereoFrames(
            double(start_ns) / 1000000000, cameras[0].frame_offset, cameras[1].frame_offset, rates.fps_n, rates.fps_d));
    indices = {plan.left_frame, plan.right_frame};
  } else {
    // Program keeps the first native frame of each group after trimming and
    // seeks to the first delivered pair at or after the selected start.
    const int64_t denominator = int64_t(rates.fps_d) * 1000000000;
    const __int128 delivered = (static_cast<__int128>(start_ns) * rates.fps_n + denominator - 1) / denominator;
    for (size_t i = 0; i < indices.size(); ++i) {
      if (cameras[i].frame_offset >= double(INT64_MAX))
        return absl::OutOfRangeError("Camera frame offset exceeds the recording timeline");
      const __int128 frame = static_cast<int64_t>(cameras[i].frame_offset) + delivered * rates.step[i];
      if (frame > INT64_MAX)
        return absl::OutOfRangeError("Playback start exceeds the recording timeline");
      indices[i] = static_cast<uint64_t>(frame);
    }
  }
  for (size_t i = 0; i < pair.size(); ++i) {
    auto& source = pair[i];
    const int fps_n = source.track.fps_n, fps_d = source.track.fps_d;
    for (size_t chapter = 0;;) {
      if (!source.track.constant_rate || int64_t(source.track.fps_n) * fps_d != int64_t(fps_n) * source.track.fps_d)
        return absl::FailedPreconditionError(
            "The game recording changed frame rate. Check the selected camera chapters.");
      if (indices[i] < source.track.frames)
        break;
      indices[i] -= source.track.frames;
      if (++chapter == cameras[i].files.size())
        return absl::OutOfRangeError("Playback start plus the camera synchronization offset exceeds the recording.");
      source.earlier_chapters.push_back(source.recording.snapshot);
      HM_ASSIGN_OR_RETURN(source.recording, LayoutRecording::Open(cameras[i].files[chapter]));
      HM_ASSIGN_OR_RETURN(source.track, media::ReadMp4VideoTrack(source.recording.url(), timeout, cancel));
    }
    const __int128 ns = static_cast<__int128>(indices[i]) * fps_d * 1000000000 / fps_n;
    if (ns > INT64_MAX)
      return absl::OutOfRangeError("Camera frame offset exceeds the recording clock");
    source.time = static_cast<int64_t>(ns);
  }
  return pair;
}

absl::Status CheckMappedTrack(
    const media::Mp4VideoTrack& track,
    cv::Size calibrated,
    bool display_oriented,
    int64_t max_pixels) {
  if (!display_oriented && track.display.nvFlipMethod() != 0)
    return absl::FailedPreconditionError(
        "Camera display orientation changed. Restart stitching calibration from input.");
  if (track.width < 2 || track.height < 2 || track.displayWidth() != calibrated.width ||
      track.displayHeight() != calibrated.height)
    return absl::FailedPreconditionError("The recording dimensions changed. Select the calibrated game recordings.");
  if (int64_t(track.width) * track.height > max_pixels)
    return absl::ResourceExhaustedError("Choose game recordings within the scoreboard camera preview pixel limit.");
  return absl::OkStatus();
}

absl::Status FillView(
    const CameraMap& map,
    const Source& src,
    media::FrameFlip correction,
    cv::Mat& result,
    cv::Mat& filled,
    int64_t max_pixels,
    int64_t timeout,
    const Cancel& cancel) {
  const auto display = src.track.display.corrected(correction);
  cv::Mat coordinates(map.placed.size(), CV_32SC2, cv::Scalar(-1, -1));
  int left = src.track.width, top = src.track.height, right = -1, bottom = -1;
  for (int y = 0; y < map.y.rows; ++y) {
    if (cancel && cancel())
      return absl::CancelledError("Scoreboard frame generation cancelled");
    auto* coords = coordinates.ptr<cv::Vec2i>(y);
    const auto* occupied = filled.ptr<uint8_t>(y + map.placed.y) + map.placed.x;
    for (int x = 0; x < map.x.cols; ++x) {
      int u = map.x.at<uint16_t>(y, x), v = map.y.at<uint16_t>(y, x);
      if (occupied[x] || u == UINT16_MAX || v == UINT16_MAX || u >= map.source.width || v >= map.source.height)
        continue;
      if (display.flip.horizontal)
        u = map.source.width - 1 - u;
      if (display.flip.vertical)
        v = map.source.height - 1 - v;
      if (display.transpose)
        std::swap(u, v);
      coords[x] = {u, v};
      left = std::min(left, u);
      top = std::min(top, v);
      right = std::max(right, u);
      bottom = std::max(bottom, v);
    }
  }
  if (right < left)
    return absl::OkStatus();
  // The decoder crops subsampled chroma on even origins. Include the
  // neighboring sample for a one-pixel strip at the source edge.
  left = std::min(left, src.track.width - 2) & ~1;
  top = std::min(top, src.track.height - 2) & ~1;
  right = std::max(right, left + 1);
  bottom = std::max(bottom, top + 1);
  const media::VideoStillRegion crop{left, top, right - left + 1, bottom - top + 1};
  media::VideoStill still;
  // A selected region is produced at native resolution by ReadVideoStill.
  HM_ASSIGN_OR_RETURN(
      still, media::ReadVideoStill(src.recording.url(), false, src.time, 2, max_pixels, timeout, cancel, crop));
  if (still.source_width != src.track.width || still.source_height != src.track.height || still.width != crop.width ||
      still.height != crop.height)
    return absl::FailedPreconditionError("The selected recording changed while reading the scoreboard.");
  const cv::Mat samples(still.height, still.width, CV_8UC4, still.rgba.data());
  for (int y = 0; y < coordinates.rows; ++y) {
    const auto* coords = coordinates.ptr<cv::Vec2i>(y);
    auto* out = result.ptr<cv::Vec4b>(map.placed.y + y) + map.placed.x;
    auto* occupied = filled.ptr<uint8_t>(map.placed.y + y) + map.placed.x;
    for (int x = 0; x < coordinates.cols; ++x) {
      if (coords[x][0] < 0)
        continue;
      out[x] = samples.at<cv::Vec4b>(coords[x][1] - top, coords[x][0] - left);
      occupied[x] = 255;
    }
  }
  return absl::OkStatus();
}
absl::Status VerifyPair(const std::array<Source, 2>& pair) {
  for (const auto& source : pair) {
    HM_RETURN_IF_ERROR(source.recording.Verify());
    for (const auto& chapter : source.earlier_chapters)
      HM_RETURN_IF_ERROR(chapter.Verify());
  }
  return absl::OkStatus();
}
} // namespace

absl::Status CheckMappedLayoutSources(
    const fs::path& game,
    const stitching::ScoreboardSelector::CanvasInspection& canvas,
    int64_t max_pixels,
    int64_t timeout,
    const Cancel& cancel,
    const LayoutFrameSources* authorized,
    int64_t playback_start_ns) {
  if (!canvas.source_sizes)
    return absl::FailedPreconditionError("Run stitching calibration to record the source camera dimensions.");
  std::array<Camera, 2> cameras;
  HM_ASSIGN_OR_RETURN(cameras, Cameras(game, canvas.config, authorized));
  auto pair = AlignedPair(cameras, playback_start_ns, timeout, cancel);
  if (!pair.ok()) {
    if (absl::IsCancelled(pair.status()))
      return pair.status();
    return absl::Status(
        pair.status().code(),
        "Check the selected game recordings and their synchronization offsets. " +
            std::string(pair.status().message()));
  }
  for (size_t i = 0; i < pair->size(); ++i) {
    const auto& size = canvas.source_sizes->at(i);
    HM_RETURN_IF_ERROR(CheckMappedTrack(pair->at(i).track, {size[0], size[1]}, canvas.display_oriented, max_pixels));
  }
  return VerifyPair(*pair);
}

absl::StatusOr<cv::Mat> ReadMappedLayoutCrop(
    const fs::path& game,
    const std::string& generation,
    const cv::Rect& region,
    const YAML::Node& config,
    int64_t max_pixels,
    int64_t timeout,
    const Cancel& cancel,
    const LayoutFrameSources* authorized,
    int64_t playback_start_ns) {
  if (region.empty() || int64_t(region.width) * region.height > max_pixels)
    return absl::ResourceExhaustedError("The scoreboard region exceeds the preview limit.");
  std::array<Camera, 2> cameras;
  HM_ASSIGN_OR_RETURN(cameras, Cameras(game, config, authorized));
  std::array<CameraMap, 2> maps;
  HM_ASSIGN_OR_RETURN(maps, ReadMaps(game, generation, region, cancel));
  // Keep a board that fits in one camera in one exposure. Use the second
  // synchronized view only for pixels outside the first camera's coverage.
  const int first = maps[1].valid > maps[0].valid ? 1 : 0;
  if (!maps[first].valid)
    return absl::FailedPreconditionError("The scoreboard is outside both calibrated camera views.");
  stitching::CameraFrameFlips flips;
  const auto stitching = config["stitching"];
  HM_ASSIGN_OR_RETURN(
      flips,
      stitching::ReadCameraFrameFlips(stitching && stitching.IsMap() ? stitching["input_cameras"] : YAML::Node()));
  cv::Mat result(region.size(), CV_8UC4, cv::Scalar(0, 0, 0, 255)), filled(region.size(), CV_8UC1, cv::Scalar(0));
  std::array<Source, 2> pair;
  HM_ASSIGN_OR_RETURN(pair, AlignedPair(cameras, playback_start_ns, timeout, cancel));
  for (size_t i = 0; i < pair.size(); ++i)
    HM_RETURN_IF_ERROR(CheckMappedTrack(pair[i].track, maps[i].source, maps[i].display_oriented, max_pixels));
  for (int i : {first, 1 - first}) {
    if (!maps[i].valid || cv::countNonZero(filled(maps[i].placed)) == maps[i].placed.area())
      continue;
    media::FrameFlip correction;
    HM_ASSIGN_OR_RETURN(correction, stitching::SourceFrameFlip(flips, game, cameras[i].names));
    HM_RETURN_IF_ERROR(FillView(maps[i], pair[i], correction, result, filled, max_pixels, timeout, cancel));
  }
  HM_RETURN_IF_ERROR(VerifyPair(pair));
  return result;
}
} // namespace hm::scoreboard
