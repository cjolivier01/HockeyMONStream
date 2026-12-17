#include "hstream/src/libs/stitching/Orientation.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/Synchronization.h"

#include "hstream/src/libs/common/RunAhead.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/OrientationInternal.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <opencv2/core/version.hpp>
#include <opencv2/videoio.hpp>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

// Whether OpenCV can be told how many threads FFmpeg's decoder gets
// (cv::CAP_PROP_N_THREADS). It can from 4.7. An older one, Ubuntu 24.04's 4.6
// among them, gives every decoder a thread for each processor, however many
// the host has.
#define HM_OPENCV_SETS_DECODER_THREADS (CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 7))

namespace hm {
namespace stitching {

// For convenience.
namespace fs = std::filesystem;

namespace {

// How configure_game_orientation reads the frames of a pair of cameras ahead
// of the session: each on a thread of its own, or, where this is true, one
// after the other on one thread. It is true where the decoder's thread count
// cannot be set. Each decoder thread holds a frame, so two decoders with a
// thread for each processor would hold twice what the frames ever held at
// once when they were read one after the other, before they were read ahead.
constexpr bool kPairFramesInTurn = !HM_OPENCV_SETS_DECODER_THREADS;

} // namespace

absl::StatusOr<cv::Mat> orientation_internal::read_orientation_frame(
    const std::string& file,
    double start_seconds,
    media::DisplayTransform display) {
  // One frame is returned, while the rink model's session is being created.
  // Left to itself OpenCV gives FFmpeg's decoder a thread for each processor,
  // sixteen at most from 4.7 and as many as there are before, each on a frame
  // of its own. Where the frame is the file's first, they decode that many
  // frames to return it, and one thread returns it sooner. A camera start is
  // reached by decoding forward from a keyframe before it, dozens of frames
  // in these recordings: there one thread is the slowest choice, and sixteen
  // are slower than a few beside the other camera's read and the session. Six
  // is what serves both hosts it was measured on: on eight cores a start with
  // six is within 0.3 s of one with four, either way, and on the Jetson's
  // twelve the frame comes seconds sooner (docs/calibration-wall-time.md has
  // the figures). The frame is the same whatever the count. The setting is
  // for FFmpeg's backend; a file that backend does not open is opened as
  // before. OpenCV has the setting from 4.7, and from there on the count is
  // set for every read. An older one, Ubuntu 24.04's 4.6 among them, opens
  // the file as before, with a decoder thread for each processor: there a
  // pair's frames are read one after the other (kPairFramesInTurn).
#if HM_OPENCV_SETS_DECODER_THREADS
  const int decoder_threads = start_seconds > 0 ? 6 : 1;
  cv::VideoCapture capture(file, cv::CAP_FFMPEG, {cv::CAP_PROP_N_THREADS, decoder_threads});
  if (!capture.isOpened())
    capture.open(file);
#else
  cv::VideoCapture capture(file);
#endif
  if (!capture.isOpened())
    return absl::NotFoundError("Failed to open orientation video: " + file);
  // Apply the same display matrix and subsequent manual corrections as the GPU decoder.
  // Suppress the decoder's implicit rotation so that the matrix is applied exactly once.
  if (capture.get(cv::CAP_PROP_ORIENTATION_AUTO) > 0 && !capture.set(cv::CAP_PROP_ORIENTATION_AUTO, 0))
    return absl::FailedPreconditionError("Failed to disable automatic video rotation for orientation: " + file);
  if (start_seconds > 0 && !capture.set(cv::CAP_PROP_POS_MSEC, start_seconds * 1000))
    return absl::FailedPreconditionError("Failed to seek orientation video to the camera start: " + file);
  cv::Mat frame;
  if (!capture.read(frame) || frame.empty())
    return absl::InternalError("Failed to decode the orientation frame at the camera start: " + file);
  if (display.transpose)
    cv::transpose(frame, frame);
  if (display.flip.enabled())
    cv::flip(frame, frame, display.flip.horizontal ? (display.flip.vertical ? -1 : 1) : 0);
  return frame;
}

absl::Status orientation_internal::save_orientation_config(
    const fs::path& game_dir,
    const VideoChapter& left,
    const VideoChapter& right,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    bool require_pending,
    YAML::Node* staged_config) {
  if (left.empty() || right.empty()) {
    return absl::InvalidArgumentError("Both camera orientations need at least one chapter");
  }
  std::vector<std::string> left_paths;
  std::vector<std::string> right_paths;
  auto append_relative_paths = [&](const VideoChapter& chapters, std::vector<std::string>& paths) -> absl::Status {
    paths.reserve(chapters.size());
    for (const auto& [_, chapter_path] : chapters) {
      std::error_code error;
      // Keep workspace-local media links named inside the workspace. fs::relative
      // canonicalizes symlinks, escaping to the original game and breaking the
      // frozen player-frame playlist when it is handed to another experiment.
      const fs::path absolute_chapter = fs::absolute(chapter_path, error).lexically_normal();
      if (error)
        return absl::InternalError("Failed to relativize video path: " + error.message());
      const fs::path absolute_game = fs::absolute(game_dir, error).lexically_normal();
      if (error)
        return absl::InternalError("Failed to resolve game directory: " + error.message());
      const fs::path relative = absolute_chapter.lexically_relative(absolute_game);
      if (relative.empty())
        return absl::InvalidArgumentError("Video path cannot be made relative to the game directory");
      paths.push_back(relative.string());
    }
    return absl::OkStatus();
  };
  HM_RETURN_IF_ERROR(append_relative_paths(left, left_paths));
  HM_RETURN_IF_ERROR(append_relative_paths(right, right_paths));

  if (staged_config) {
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Camera orientation cancelled");
    (*staged_config)["game"]["videos"]["left"] = left_paths;
    (*staged_config)["game"]["videos"]["right"] = right_paths;
    return absl::OkStatus();
  }
  auto config_lock = GameConfigTransactionLock::Acquire(game_dir);
  if (!config_lock.ok())
    return config_lock.status();
  const fs::path config_path = hm::game_storage::StateDirectory(game_dir) / "config.yaml";
  YAML::Node config(YAML::NodeType::Map);
  try {
    if (fs::is_regular_file(config_path))
      config = YAML::LoadFile(config_path.string());
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Camera orientation cancelled");
    HM_RETURN_IF_ERROR(require_pending ? validate_pending_stitching_invalidation(config, expected_invalidation_id)
                                       : validate_stitching_generation_owner(config, expected_invalidation_id));
    config["game"]["videos"]["left"] = left_paths;
    config["game"]["videos"]["right"] = right_paths;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Failed to update private game config: " + std::string(error.what()));
  }

  std::ostringstream serialized;
  serialized << config << '\n';
  return publish_game_config(game_dir, serialized.str());
}

absl::StatusOr<OrientationScores> rink_orientation_scores(const cv::Mat& binary_mask) {
  if (binary_mask.empty() || binary_mask.channels() != 1) {
    return absl::InvalidArgumentError("Orientation requires a non-empty single-channel rink mask");
  }
  cv::Mat mask;
  cv::compare(binary_mask, 0, mask, cv::CMP_GT);
  const int band_width = mask.cols / 8;
  const int band_height = mask.rows / 8;
  if (band_width <= 0 || band_height <= 0) {
    return absl::InvalidArgumentError("Orientation rink mask is too small");
  }
  return OrientationScores{
      static_cast<double>(cv::countNonZero(mask(cv::Rect(0, 0, band_width, mask.rows)))),
      static_cast<double>(cv::countNonZero(mask(cv::Rect(mask.cols - band_width, 0, band_width, mask.rows)))),
      static_cast<double>(cv::countNonZero(mask(cv::Rect(0, 0, mask.cols, band_height)))),
      static_cast<double>(cv::countNonZero(mask(cv::Rect(0, mask.rows - band_height, mask.cols, band_height)))),
  };
}

absl::StatusOr<std::string> classify_rink_orientation(const cv::Mat& binary_mask) {
  auto scores = rink_orientation_scores(binary_mask);
  if (!scores.ok())
    return scores.status();
  if (scores->left > scores->right)
    return std::string("right");
  if (scores->right > scores->left)
    return std::string("left");
  return absl::FailedPreconditionError(
      "Ambiguous camera orientation: left edge sum=" + std::to_string(scores->left) +
      ", right edge sum=" + std::to_string(scores->right));
}

namespace {

// The frame a camera's side is inferred from: the one at its source start,
// oriented as the GPU decoder shows it.
absl::StatusOr<cv::Mat> read_camera_orientation_frame(
    const fs::path& game_dir,
    const std::string& camera,
    const VideoChapter& chapters,
    const CameraSourceStarts& source_starts,
    const CameraFrameFlips& flips) {
  std::vector<std::string> playlist;
  for (const auto& [number, file] : chapters)
    playlist.push_back((game_dir / file).string());
  const double start = CameraSourceStart(source_starts, game_dir, playlist.front());
  const auto window = CameraRecordingWindowAt(playlist, start, 1);
  if (!window.ok())
    return window.status();
  const auto& selected = window->chapters.front();
  media::FrameFlip flip;
  HM_ASSIGN_OR_RETURN(flip, SourceFrameFlip(flips, game_dir, playlist));
  hm::ScopedStepTimer decode_timer("startup", "roles-decode", camera);
  return orientation_internal::read_orientation_frame(
      selected.file, selected.start_seconds, selected.display.corrected(flip));
}

} // namespace

// A game's source record (SourceIdentity.h) keeps the roles saved here while
// its sources are unchanged. A change to what is inferred from the same
// recordings, the frame read, its orientation, the rink mask made of it or how
// that mask names a side, has to raise kVersion in SourceIdentity.cpp.
absl::Status configure_game_orientation(
    const std::string& game_dir_string,
    const std::function<absl::StatusOr<RinkOrientationInference>()>& create_rink_inference,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    const CameraSourceStarts& source_starts,
    const CameraFrameFlips& flips,
    const YAML::Node* effective_config,
    bool require_pending,
    YAML::Node* staged_config) {
  const fs::path game_dir(game_dir_string);
  // Each camera's frame. Those of a game with two cameras are read while this
  // thread creates the session: each on a thread of its own, or one after the
  // other on one thread where the decoder's thread count cannot be set. Their
  // futures wait for the work when they go, so no return leaves a thread
  // behind. Any other number of cameras cannot be given sides, and each of
  // them is read only when its turn asks for its frame.
  std::map<std::string, std::future<absl::StatusOr<cv::Mat>>> frames;
  // What ends the function before its first inference, if anything does. The
  // session used to exist before any of this was looked at, so it is still
  // created, and its failure reported, first.
  absl::Status before_inference;
  auto videos = get_available_videos(game_dir.string(), false, effective_config);
  bool sides_named = false;
  if (!videos.ok()) {
    before_inference = videos.status();
  } else {
    const auto chapters_status = ValidateDiscoveredCameraChapters(*videos);
    if (!chapters_status.ok())
      std::cerr << "Warning: " << chapters_status.message() << " Continuing with the selected inputs.\n";
    sides_named = videos->count("left") && videos->count("right");
  }
  if (videos.ok() && !sides_named) {
    std::vector<std::string> first_chapters;
    for (const auto& [camera, chapters] : *videos)
      if (camera != "stitched" && !chapters.empty())
        first_chapters.push_back(chapters.begin()->second);
    before_inference = ValidateCameraSourceStarts(source_starts, game_dir, first_chapters);
    // A game folder can hold any number of recordings, and the inferences end
    // at the third camera at the latest: only a pair is read ahead of them.
    const bool read_ahead = first_chapters.size() == 2;
    // The pair's cameras and reads where they go one after the other, in
    // camera order.
    std::vector<std::string> in_turn;
    std::vector<std::function<absl::StatusOr<cv::Mat>()>> reads_in_turn;
    // A frame's work keeps its own copy of the camera: the discovered ones
    // go before the futures do.
    for (const auto& [camera, chapters] : *videos) {
      if (!before_inference.ok() || camera == "stitched" || chapters.empty())
        continue;
      auto read = [&game_dir, &source_starts, &flips, camera = camera, chapters = chapters] {
        return read_camera_orientation_frame(game_dir, camera, chapters, source_starts, flips);
      };
      if (read_ahead && kPairFramesInTurn) {
        in_turn.push_back(camera);
        reads_in_turn.emplace_back(std::move(read));
      } else {
        frames[camera] =
            read_ahead ? hm::RunAhead(std::move(read)) : std::async(std::launch::deferred, std::move(read));
      }
    }
    if (!reads_in_turn.empty()) {
      auto begun = hm::RunAheadInTurn(std::move(reads_in_turn));
      for (size_t camera = 0; camera < in_turn.size(); ++camera)
        frames[in_turn[camera]] = std::move(begun[camera]);
    }
  }
  RinkOrientationInference infer_rink;
  HM_ASSIGN_OR_RETURN(infer_rink, create_rink_inference());
  HM_RETURN_IF_ERROR(before_inference);
  if (sides_named) {
    return orientation_internal::save_orientation_config(
        game_dir,
        videos->at("left"),
        videos->at("right"),
        expected_invalidation_id,
        is_cancelled,
        require_pending,
        staged_config);
  }
  std::map<std::string, VideoChapter> oriented;
  for (const auto& [camera, chapters] : *videos) {
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Camera orientation cancelled");
    if (camera == "stitched" || chapters.empty())
      continue;
    // A camera's frame is asked for at its turn, so a frame that could not be
    // read is reported after what an earlier camera's inference found.
    cv::Mat first_frame;
    HM_ASSIGN_OR_RETURN(first_frame, frames.at(camera).get());
    hm::ScopedStepTimer infer_timer("startup", "roles-infer", camera);
    auto rink = infer_rink(first_frame);
    infer_timer.Stop();
    if (!rink.ok()) {
      return absl::Status(
          rink.status().code(),
          "Rink inference failed for camera " + camera + ": " + std::string(rink.status().message()));
    }
    auto scores = rink_orientation_scores(rink->combined_mask);
    if (!scores.ok())
      return scores.status();
    auto orientation = classify_rink_orientation(rink->combined_mask);
    if (!orientation.ok()) {
      return absl::Status(
          orientation.status().code(),
          "Camera " + camera + " orientation failed (left=" + std::to_string(scores->left) +
              ", right=" + std::to_string(scores->right) + "): " + std::string(orientation.status().message()));
    }
    std::cout << "Camera " << camera << " orientation=" << *orientation << " left_edge=" << scores->left
              << " right_edge=" << scores->right << std::endl;
    if (oriented.count(*orientation)) {
      return absl::FailedPreconditionError("Multiple cameras classified as " + *orientation);
    }
    oriented[*orientation] = chapters;
  }
  if (!oriented.count("left") || !oriented.count("right") || oriented.size() != 2) {
    return absl::FailedPreconditionError("Native orientation did not identify exactly one left and one right camera");
  }
  return orientation_internal::save_orientation_config(
      game_dir,
      oriented.at("left"),
      oriented.at("right"),
      expected_invalidation_id,
      is_cancelled,
      require_pending,
      staged_config);
}

/**
 * @brief Example main function demonstrating the usage of get_available_videos.
 *
 * This function retrieves available videos from a given directory and prints the results.
 *
 * @return int Exit code.
 */
#if 0
int main() {
  // Example directory (modify as needed)
  std::string directory = "path/to/your/video/directory";

  // Retrieve available videos without pruning.
  VideosDict videos = get_available_videos(directory, false);

  // Print out the videos dictionary.
  for (const auto& [key, chapters] : videos) {
    std::cout << "Video key: " << key << std::endl;
    for (const auto& [chapter, filename] : chapters) {
      std::cout << "  Chapter " << chapter << ": " << filename << std::endl;
    }
  }

  return 0;
}
#endif
} // namespace stitching
} // namespace hm
