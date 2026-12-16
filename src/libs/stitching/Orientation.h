#pragma once

#include <functional>
#include <string>

#include <opencv2/core.hpp>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

#include "hstream/src/libs/stitching/CameraSourceStart.h"
#include "hstream/src/libs/stitching/InputLens.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"

namespace hm {
namespace stitching {

struct OrientationScores {
  double left{0.0};
  double right{0.0};
  double top{0.0};
  double bottom{0.0};
};

absl::StatusOr<OrientationScores> rink_orientation_scores(const cv::Mat& binary_mask);
absl::StatusOr<std::string> classify_rink_orientation(const cv::Mat& binary_mask);

// What finds the rink in one camera's frame.
using RinkOrientationInference = std::function<absl::StatusOr<RinkProfile>(const cv::Mat&)>;

// Decides which camera is Left and which is Right and saves the two playlists.
// `create_rink_inference` makes the rink model's session. It is called once,
// on the calling thread, while each camera's frame is read on a thread of its
// own; the frames are then inferred one after the other, on the calling thread
// too. The outcome is that of doing it all in turn, the session first and then
// each camera read and inferred before the next: what fails first in that
// order is what is returned, and nothing is saved unless all of it succeeded.
// A caller that supplies staged_config publishes these playlists with its synchronized offsets.
// Every thread has ended when the function returns.
// Only a game with two cameras is read ahead so. Any other number cannot be
// given sides: each of those frames is read at its camera's turn, and none
// after the inference that ends the function.
// A build against an OpenCV before 4.7 cannot set the decoder's thread count
// and reads the pair's frames one after the other on one thread, still while
// the session is created.
// `is_cancelled` is asked before each camera's turn. A session being created
// and a frame being read are not interrupted; the function waits for them.
absl::Status configure_game_orientation(
    const std::string& game_dir,
    const std::function<absl::StatusOr<RinkOrientationInference>()>& create_rink_inference,
    const std::string& expected_invalidation_id = {},
    const std::function<bool()>& is_cancelled = {},
    const CameraSourceStarts& source_starts = {},
    const CameraFrameFlips& flips = {},
    const YAML::Node* effective_config = nullptr,
    bool require_pending = false,
    YAML::Node* staged_config = nullptr);

} // namespace stitching
} // namespace hm
