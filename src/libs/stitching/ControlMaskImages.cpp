#include "hstream/src/libs/stitching/ControlMaskImages.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <system_error>
#include <thread>
#include <vector>

#include <opencv2/core.hpp>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/HuginProject.h"

namespace hm::stitching {
namespace {

// Runs every task, each on a thread of its own where one can be had. False when a task threw:
// here that is a copy that could not be allocated. An exception that left a thread's function
// would end the process, and one that left this function with threads still running would too.
bool run_together(const std::vector<std::function<void()>>& tasks) {
  std::atomic<bool> threw{false};
  const auto run = [&tasks, &threw](size_t task) {
    try {
      tasks[task]();
    } catch (...) {
      threw.store(true, std::memory_order_relaxed);
    }
  };
  std::vector<std::thread> threads;
  threads.reserve(tasks.size());
  size_t started = 1;
  try {
    for (; started < tasks.size(); ++started)
      threads.emplace_back(run, started);
  } catch (const std::exception&) {
    // The tasks without a thread run here.
  }
  if (!tasks.empty())
    run(0);
  for (std::thread& thread : threads)
    thread.join();
  for (size_t task = started; task < tasks.size(); ++task)
    run(task);
  return !threw.load(std::memory_order_relaxed);
}

// The stitcher uploads a map as one block of rows * cols samples. A renderer's map is a view
// into the larger area it worked in, whose rows are further apart than that.
cv::Mat contiguous(const cv::Mat& map) {
  return map.isContinuous() ? map : map.clone();
}

// 1 where the labels are 0 and 0 where they are 255, which is what ControlMasks::load makes of
// a seam whose smaller value is 0. `counts` receives how many labels were 0, 255 and neither.
void seam_rows(const cv::Mat& labels, int first, int end, cv::Mat* seam, std::array<int64_t, 3>* counts) {
  int64_t zeros = 0, others = 0;
  for (int row = first; row < end; ++row) {
    const uint8_t* const in = labels.ptr<uint8_t>(row);
    uint8_t* const out = seam->ptr<uint8_t>(row);
    int row_zeros = 0, row_others = 0;
    for (int column = 0; column < labels.cols; ++column) {
      const uint8_t value = in[column];
      out[column] = value == 0 ? 1 : 0;
      row_zeros += value == 0;
      row_others += value != 0 && value != 255;
    }
    zeros += row_zeros;
    others += row_others;
  }
  (*counts)[0] = zeros;
  (*counts)[1] = static_cast<int64_t>(end - first) * labels.cols - zeros - others;
  (*counts)[2] = others;
}

bool same_image(const cv::Mat& first, const cv::Mat& second) {
  return first.type() == second.type() && first.size() == second.size() &&
      (first.empty() || cv::norm(first, second, cv::NORM_INF) == 0);
}

bool same_masks(const hm::pano::ControlMasks& first, const hm::pano::ControlMasks& second) {
  if (first.positions.size() != 2 || second.positions.size() != 2)
    return false;
  for (size_t camera = 0; camera < 2; ++camera)
    if (first.positions[camera].xpos != second.positions[camera].xpos ||
        first.positions[camera].ypos != second.positions[camera].ypos)
      return false;
  return same_image(first.img1_col, second.img1_col) && same_image(first.img1_row, second.img1_row) &&
      same_image(first.img2_col, second.img2_col) && same_image(first.img2_row, second.img2_row) &&
      same_image(first.whole_seam_mask_image, second.whole_seam_mask_image);
}

// The second load of a generation whose first load was handed the renderer's images and ended
// with `failure`. `masks` are emptied, the lock is given up and the generation is locked once
// more: no images are left to hand over, so this lock makes a snapshot of the files, with the
// second reading such a load has, and the masks are filled from it. The load stands for the
// first one only when it found the generation and the artifact revision the first lock
// described; anything else it found is what `failure` reported. Nothing stays locked unless the
// masks were filled.
absl::Status load_again_from_files(
    LockedStitchingArtifacts* artifacts,
    const std::string& game_directory,
    int max_output_width,
    const absl::Status& failure,
    hm::pano::ControlMasks* masks) {
  *masks = hm::pano::ControlMasks();
  const std::string generation = std::move(artifacts->generation_id);
  const std::string revision = std::move(artifacts->artifact_revision);
  // The second lock is the artifact lock again: the first one has to be released for it.
  *artifacts = LockedStitchingArtifacts{};
  LockedStitchingArtifacts again;
  HM_ASSIGN_OR_RETURN(
      again, lock_stitching_artifacts_for_stitcher(game_directory, static_cast<size_t>(std::max(max_output_width, 0))));
  if (!again.artifact_lock || !again.load_snapshot || again.rendered != nullptr ||
      again.load_snapshot->directory().empty() || again.generation_id != generation ||
      again.artifact_revision != revision)
    return failure;
  *artifacts = std::move(again);
  const absl::Status loaded = LoadControlMasks(artifacts, game_directory, max_output_width, masks);
  if (!loaded.ok()) {
    *masks = hm::pano::ControlMasks();
    *artifacts = LockedStitchingArtifacts{};
  }
  return loaded;
}

// FillControlMasks, which catches what this lets out: an allocation on the calling thread.
bool fill_control_masks(const PanoramaRendered& rendered, int max_output_width, hm::pano::ControlMasks* masks) {
  const auto& cameras = rendered.maps.cameras;
  for (const PanoramaCameraMap& camera : cameras)
    if (camera.x.empty() || camera.x.type() != CV_16UC1 || camera.y.type() != CV_16UC1 ||
        camera.x.size() != camera.rectangle.size() || camera.y.size() != camera.rectangle.size())
      return false;
  const cv::Rect canvas = cameras[0].rectangle | cameras[1].rectangle;
  if (max_output_width > 0 && canvas.width > max_output_width)
    return false;
  const cv::Mat& labels = rendered.labels;
  if (labels.type() != CV_8UC1 || labels.size() != canvas.size())
    return false;

  // The four maps are copied where they have to be and the seam is converted, all at once.
  std::array<cv::Mat, 4> maps;
  cv::Mat seam(labels.size(), CV_8UC1);
  const int bands = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1, 8);
  std::vector<std::array<int64_t, 3>> counts(static_cast<size_t>(bands), std::array<int64_t, 3>{0, 0, 0});
  std::vector<std::function<void()>> tasks;
  for (size_t camera = 0; camera < 2; ++camera) {
    tasks.push_back([&maps, &cameras, camera] { maps[2 * camera] = contiguous(cameras[camera].x); });
    tasks.push_back([&maps, &cameras, camera] { maps[2 * camera + 1] = contiguous(cameras[camera].y); });
  }
  for (int band = 0; band < bands; ++band) {
    const int first = static_cast<int>(static_cast<int64_t>(labels.rows) * band / bands);
    const int end = static_cast<int>(static_cast<int64_t>(labels.rows) * (band + 1) / bands);
    tasks.push_back([&labels, &seam, &counts, band, first, end] {
      seam_rows(labels, first, end, &seam, &counts[static_cast<size_t>(band)]);
    });
  }
  if (!run_together(tasks))
    return false;
  int64_t zeros = 0, full = 0, others = 0;
  for (const auto& count : counts) {
    zeros += count[0];
    full += count[1];
    others += count[2];
  }
  // Labels of one camera, or of anything but the two, are not a rendered seam.
  if (zeros == 0 || full == 0 || others != 0)
    return false;

  masks->img1_col = maps[0];
  masks->img1_row = maps[1];
  masks->img2_col = maps[2];
  masks->img2_row = maps[3];
  masks->whole_seam_mask_image = seam;
  masks->positions = {
      hm::pano::SpatialTiff{
          static_cast<float>(cameras[0].rectangle.x - canvas.x), static_cast<float>(cameras[0].rectangle.y - canvas.y)},
      hm::pano::SpatialTiff{
          static_cast<float>(cameras[1].rectangle.x - canvas.x), static_cast<float>(cameras[1].rectangle.y - canvas.y)},
  };
  return true;
}

} // namespace

bool FillControlMasks(const PanoramaRendered& rendered, int max_output_width, hm::pano::ControlMasks* masks) {
  *masks = hm::pano::ControlMasks();
  bool filled = false;
  try {
    filled = fill_control_masks(rendered, max_output_width, masks);
  } catch (const std::exception&) {
    // An image could not be allocated: cv::Exception and std::bad_alloc are both of this kind.
  }
  if (!filled)
    *masks = hm::pano::ControlMasks();
  return filled;
}

absl::Status LoadControlMasks(
    LockedStitchingArtifacts* artifacts,
    const std::string& game_directory,
    int max_output_width,
    hm::pano::ControlMasks* masks,
    bool* cross_checked,
    bool* loaded_again) {
  if (cross_checked != nullptr)
    *cross_checked = false;
  if (loaded_again != nullptr)
    *loaded_again = false;
  if (artifacts->rendered == nullptr) {
    // The lock gives the images or a snapshot of the files, and nothing else is loaded from:
    // `game_directory` is the game's root, where no artifact is.
    if (!artifacts->load_snapshot)
      return absl::FailedPreconditionError(
          "No rendered images and no load snapshot to fill the control masks of " + game_directory + " from");
    // A lock that handed the images over made no snapshot of the files: its snapshot has no
    // directory. Once a first call has taken the images there is nothing left to load from,
    // and an empty directory would make hm-cupano read the process's working directory.
    if (artifacts->load_snapshot->directory().empty())
      return absl::FailedPreconditionError(
          "The rendered images of " + game_directory + " were already taken from this lock");
    const std::string directory = artifacts->load_snapshot->directory().string();
    if (!masks->load(directory, max_output_width))
      return absl::NotFoundError("Could not load control masks from " + directory);
    return absl::OkStatus();
  }
  // The switch is read before the images are taken: a value that is neither 0 nor 1 is an
  // error, not a run that passes without having compared.
  bool verify = false;
  HM_ASSIGN_OR_RETURN(verify, HuginProject::DiagnosticSwitch("HM_STITCH_VERIFY_HANDOFF", false));
  // One load gets the images, and they are as large as the masks they fill.
  std::shared_ptr<const PanoramaRendered> rendered = std::move(artifacts->rendered);
  const bool filled = FillControlMasks(*rendered, max_output_width, masks);
  rendered.reset();
  if (!filled) {
    // Images that cannot be used, for want of memory to copy a map or because they are not what
    // a render leaves, are no reason to end what a load from the files can finish: the
    // generation is loaded once more, from its files.
    HM_RETURN_IF_ERROR(load_again_from_files(
        artifacts,
        game_directory,
        max_output_width,
        absl::NotFoundError("Could not fill control masks from the rendered images of " + game_directory),
        masks));
    if (loaded_again != nullptr)
      *loaded_again = true;
    // No status code in this line: see the notice in VerifyLoadedControlMasks.
    std::cerr << "Stitcher load: the renderer's images could not fill the control masks, which were loaded from the "
                 "published files instead."
              << std::endl;
    return absl::OkStatus();
  }
  if (verify) {
    if (cross_checked != nullptr)
      *cross_checked = true;
    hm::pano::ControlMasks published;
    if (!published.load(hm::game_storage::StateDirectory(game_directory).string(), max_output_width) ||
        !same_masks(*masks, published)) {
      *masks = hm::pano::ControlMasks();
      return absl::DataLossError(
          "The rendered maps and seam handed to the stitcher differ from the published files of " + game_directory);
    }
  }
  return absl::OkStatus();
}

absl::Status VerifyLoadedControlMasks(
    LockedStitchingArtifacts* artifacts,
    const std::string& game_directory,
    int max_output_width,
    hm::pano::ControlMasks* masks,
    bool* loaded_again) {
  if (loaded_again != nullptr)
    *loaded_again = false;
  if (!artifacts->load_snapshot)
    return absl::FailedPreconditionError("No load snapshot to verify the control masks of " + game_directory);
  // A lock that handed the images over made no snapshot of the files: its snapshot has no directory.
  const bool handed_over = artifacts->load_snapshot->directory().empty();
  const absl::Status verified = artifacts->load_snapshot->verify();
  // One wrong read can only show where verify() reads contents: where metadata is untrusted, as
  // a hash of the published files that is not the sidecar's fingerprint, which is
  // FailedPrecondition. A load from the files has had its second reading already.
  if (verified.ok() || !handed_over || !absl::IsFailedPrecondition(verified) ||
      stitch_artifact_metadata_is_reliable(game_directory))
    return verified;
  HM_RETURN_IF_ERROR(load_again_from_files(artifacts, game_directory, max_output_width, verified, masks));
  const absl::Status verified_again = artifacts->load_snapshot->verify();
  if (!verified_again.ok()) {
    *masks = hm::pano::ControlMasks();
    *artifacts = LockedStitchingArtifacts{};
    return verified_again;
  }
  if (loaded_again != nullptr)
    *loaded_again = true;
  // No status code in this line: the failure synthesis keeps every line that has one, and would
  // report this one as the cause of a later failure it has nothing to do with
  // (stitching/CalibrationFailure).
  std::cerr << "Stitcher load: the published stitching artifacts did not have the contents their identity records "
               "when they were checked after the renderer's images were loaded, and a second load, from the files, "
               "found that they do. This host's first reading of them was wrong."
            << std::endl;
  return absl::OkStatus();
}

} // namespace hm::stitching
