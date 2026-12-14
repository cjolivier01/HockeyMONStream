#include "hstream/src/libs/stitching/ControlMaskImages.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <unistd.h>

#include "cupano/pano/controlMasks.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"

namespace {

namespace fs = std::filesystem;
namespace stitching = hm::stitching;

bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

// A two-camera project: the crop of its panorama, its stills' sizes, and where each panorama
// pixel lies in each still.
struct Scene {
  std::string name;
  cv::Rect crop;
  std::array<cv::Size, 2> sources;
  std::function<cv::Point2d(int camera, const cv::Point& panorama)> point;
};

// Two 120x80 cameras side by side on a 200x80 crop that begins at `origin`, 40 columns of
// overlap. The quarter pixel keeps every coordinate off (-1, -1), which is how Hugin says it
// cannot transform a pixel.
Scene flat_scene(const std::string& name, cv::Point origin) {
  return {
      name,
      cv::Rect(origin, cv::Size(200, 80)),
      {cv::Size(120, 80), cv::Size(120, 80)},
      [origin](int camera, const cv::Point& panorama) {
        return cv::Point2d(panorama.x - origin.x - 80.0 * camera + 0.25, panorama.y - origin.y + 0.25);
      }};
}

// Two 480x400 cameras on an 800x320 crop. Camera 1 begins 40 rows down. Camera 0 begins at the
// top of the crop on its left and steps down to the same 40 rows before the overlap, so the two
// outlines coincide where the cameras meet and the seam has no image edge to follow; camera 1's
// rectangle still begins lower than camera 0's.
Scene stepped_scene() {
  return {
      "cameras that begin at different rows",
      cv::Rect(0, 0, 800, 320),
      {cv::Size(480, 400), cv::Size(480, 400)},
      [](int camera, const cv::Point& panorama) {
        if (camera == 1)
          return cv::Point2d(panorama.x - 320 + 0.25, panorama.y - 40 + 0.25);
        const double step = 40.0 / (1.0 + std::exp(-(panorama.x - 240) / 12.0));
        return cv::Point2d(panorama.x + 0.25, panorama.y - step + 0.25);
      }};
}

// Two cameras of different sizes whose coverage has curved edges inside a 3200x1000 crop.
Scene curved_scene() {
  return {
      "curved cameras of different sizes",
      cv::Rect(64, 32, 3200, 1000),
      {cv::Size(1700, 1100), cv::Size(1650, 1080)},
      [](int camera, const cv::Point& panorama) {
        const double x = panorama.x - 64, y = panorama.y - 32;
        if (camera == 0)
          return cv::Point2d(
              0.6180339887 * x + 40.0 * std::sin(y / 700.0) - 12.3, 1.0712345 * y + 25.0 * std::sin(x / 900.0) - 20.7);
        return cv::Point2d(
            0.6180339887 * (x - 1300.0) + 30.0 * std::cos(y / 650.0) - 33.1,
            1.0712345 * y - 22.0 * std::sin(x / 800.0) + 5.2);
      }};
}

// Renders the scene into `directory` and returns what its files were encoded from.
bool render(
    const Scene& scene,
    const fs::path& directory,
    stitching::PanoramaArtifactFormat format,
    stitching::PanoramaRendered* rendered) {
  fs::remove_all(directory);
  fs::create_directories(directory);
  std::ofstream project(directory / "autooptimiser_out.pto");
  project << "p f2 w" << scene.crop.br().x + 8 << " h" << scene.crop.br().y + 8 << " v200 S" << scene.crop.x << ','
          << scene.crop.br().x << ',' << scene.crop.y << ',' << scene.crop.br().y << '\n';
  for (int camera = 0; camera < 2; ++camera) {
    const cv::Size size = scene.sources[static_cast<size_t>(camera)];
    project << "i w" << size.width << " h" << size.height << " f0 v70 n\"" << (camera == 0 ? "left" : "right")
            << ".png\"\n";
    cv::Mat still(size, CV_8UC3);
    for (int y = 0; y < still.rows; ++y)
      for (int x = 0; x < still.cols; ++x)
        still.at<cv::Vec3b>(y, x) = cv::Vec3b(
            static_cast<uint8_t>(40 + x / 16 + 80 * camera),
            static_cast<uint8_t>(60 + y / 16),
            static_cast<uint8_t>(90 + 40 * camera));
    if (!cv::imwrite((directory / (camera == 0 ? "left.png" : "right.png")).string(), still))
      return false;
  }
  project.close();
  stitching::PanoramaArtifactOptions options;
  options.transform = [&scene](int camera, const std::vector<cv::Point>& panorama, std::vector<cv::Point2d>* source) {
    source->clear();
    for (const cv::Point& pixel : panorama)
      source->push_back(scene.point(camera, pixel));
    return absl::OkStatus();
  };
  options.format = format;
  options.rendered = rendered;
  const absl::Status status = stitching::RenderPanoramaArtifacts(directory, options);
  if (!status.ok())
    std::cerr << scene.name << ": " << status << '\n';
  return status.ok();
}

bool same_image(const cv::Mat& first, const cv::Mat& second) {
  return first.type() == second.type() && first.size() == second.size() && !first.empty() &&
      cv::norm(first, second, cv::NORM_INF) == 0;
}

bool same_masks(const hm::pano::ControlMasks& first, const hm::pano::ControlMasks& second) {
  return first.positions.size() == 2 && second.positions.size() == 2 &&
      first.positions[0].xpos == second.positions[0].xpos && first.positions[0].ypos == second.positions[0].ypos &&
      first.positions[1].xpos == second.positions[1].xpos && first.positions[1].ypos == second.positions[1].ypos &&
      same_image(first.img1_col, second.img1_col) && same_image(first.img1_row, second.img1_row) &&
      same_image(first.img2_col, second.img2_col) && same_image(first.img2_row, second.img2_row) &&
      same_image(first.whole_seam_mask_image, second.whole_seam_mask_image);
}

// What the stitcher gets from the images is what hm-cupano's loader makes of the files those
// images were encoded into, whichever form the files have.
bool fill_equals_load(const fs::path& root) {
  bool ok = true;
  const std::vector<Scene> scenes{
      flat_scene("side by side at the origin", {0, 0}),
      flat_scene("a crop that begins inside the panorama", {64, 32}),
      stepped_scene(),
      curved_scene(),
  };
  bool rows_differ = false, origin_moved = false;
  for (const Scene& scene : scenes) {
    for (const auto format :
         {stitching::PanoramaArtifactFormat::kCompact, stitching::PanoramaArtifactFormat::kClassic}) {
      const std::string label =
          scene.name + (format == stitching::PanoramaArtifactFormat::kCompact ? " (compact)" : " (classic)");
      const fs::path directory = root / "scene";
      stitching::PanoramaRendered rendered;
      if (!expect(render(scene, directory, format, &rendered), label + ": the scene must render"))
        return false;
      hm::pano::ControlMasks loaded;
      hm::pano::ControlMasks filled;
      ok &= expect(loaded.load(directory.string(), 0), label + ": hm-cupano must load the files");
      ok &= expect(stitching::FillControlMasks(rendered, 0, &filled), label + ": the images must fill the masks");
      ok &= expect(same_masks(filled, loaded), label + ": the filled masks must equal the loaded ones");
      ok &= expect(
          filled.is_valid() && filled.canvas_width() == loaded.canvas_width() &&
              filled.canvas_height() == loaded.canvas_height() && filled.img1_col.isContinuous() &&
              filled.img1_row.isContinuous() && filled.img2_col.isContinuous() && filled.img2_row.isContinuous(),
          label + ": the filled masks must be valid, of the loaded canvas, and each map one block of memory");
      rows_differ = rows_differ || loaded.positions[0].ypos != loaded.positions[1].ypos;
      origin_moved = origin_moved || (rendered.maps.canvas.x != 0 && rendered.maps.canvas.y != 0);
    }
  }
  // Without these the cases above would prove less than their names say.
  ok &= expect(rows_differ, "one scene must place its cameras at different rows of the canvas");
  ok &= expect(origin_moved, "one scene must have a canvas that does not begin at the panorama's origin");
  return ok;
}

// A renderer's map is a view into a larger area. The stitcher uploads rows * cols samples from
// one pointer, so such a map has to be copied.
bool views_are_copied(const fs::path& root) {
  stitching::PanoramaRendered rendered;
  if (!expect(
          render(flat_scene("views", {0, 0}), root / "views", stitching::PanoramaArtifactFormat::kCompact, &rendered),
          "the scene must render"))
    return false;
  hm::pano::ControlMasks expected;
  if (!expect(stitching::FillControlMasks(rendered, 0, &expected), "the images must fill the masks"))
    return false;
  stitching::PanoramaRendered padded = rendered;
  std::array<cv::Mat, 4> areas;
  for (size_t camera = 0; camera < 2; ++camera) {
    auto& map = padded.maps.cameras[camera];
    cv::Mat* const maps[2] = {&map.x, &map.y};
    for (size_t axis = 0; axis < 2; ++axis) {
      cv::Mat& area = areas[2 * camera + axis];
      area = cv::Mat(map.rectangle.height + 5, map.rectangle.width + 7, CV_16UC1, cv::Scalar(4321));
      const cv::Rect inside(3, 2, map.rectangle.width, map.rectangle.height);
      maps[axis]->copyTo(area(inside));
      *maps[axis] = area(inside);
    }
  }
  hm::pano::ControlMasks filled;
  bool ok = expect(
      !padded.maps.cameras[0].x.isContinuous() && stitching::FillControlMasks(padded, 0, &filled),
      "maps that are views must fill the masks");
  ok &= expect(
      same_masks(filled, expected) && filled.img1_col.isContinuous() && filled.img2_row.isContinuous(),
      "maps that are views must be handed on as blocks of their own");
  return ok;
}

// OpenCV's allocator, except that it cannot give the first 16-bit image asked of it on the
// calling thread, or on any other one: a map's copy, when the maps are views.
class FailingMapAllocator : public cv::MatAllocator {
 public:
  explicit FailingMapAllocator(bool on_calling_thread)
      : on_calling_thread_(on_calling_thread), caller_(std::this_thread::get_id()) {}
  cv::UMatData* allocate(
      int dims,
      const int* sizes,
      int type,
      void* data,
      size_t* step,
      cv::AccessFlag flags,
      cv::UMatUsageFlags usage) const override {
    if (data == nullptr && type == CV_16UC1 && (std::this_thread::get_id() == caller_) == on_calling_thread_ &&
        !failed_.exchange(true))
      throw cv::Exception(cv::Error::StsNoMem, "no memory for a map's copy", "allocate", __FILE__, __LINE__);
    return cv::Mat::getStdAllocator()->allocate(dims, sizes, type, data, step, flags, usage);
  }
  bool allocate(cv::UMatData* data, cv::AccessFlag flags, cv::UMatUsageFlags usage) const override {
    return cv::Mat::getStdAllocator()->allocate(data, flags, usage);
  }
  void deallocate(cv::UMatData* data) const override {
    cv::Mat::getStdAllocator()->deallocate(data);
  }
  bool failed() const {
    return failed_.load();
  }

 private:
  const bool on_calling_thread_;
  const std::thread::id caller_;
  mutable std::atomic<bool> failed_{false};
};

// A copy that cannot be allocated is images that cannot be used, not the end of the process:
// the copies run on threads of their own, where an exception that leaves the thread's function
// ends the program, and one on the calling thread would leave with those threads still running.
bool copies_that_fail(const fs::path& root) {
  stitching::PanoramaRendered rendered;
  if (!expect(
          render(flat_scene("copies", {0, 0}), root / "copies", stitching::PanoramaArtifactFormat::kCompact, &rendered),
          "the scene must render"))
    return false;
  // Maps that are views, as a renderer's are, so that each is copied.
  stitching::PanoramaRendered padded = rendered;
  std::array<cv::Mat, 4> areas;
  for (size_t camera = 0; camera < 2; ++camera) {
    auto& map = padded.maps.cameras[camera];
    cv::Mat* const maps[2] = {&map.x, &map.y};
    for (size_t axis = 0; axis < 2; ++axis) {
      cv::Mat& area = areas[2 * camera + axis];
      area = cv::Mat(map.rectangle.height + 5, map.rectangle.width + 7, CV_16UC1, cv::Scalar(4321));
      const cv::Rect inside(3, 2, map.rectangle.width, map.rectangle.height);
      maps[axis]->copyTo(area(inside));
      *maps[axis] = area(inside);
    }
  }
  bool ok = true;
  cv::MatAllocator* const standard = cv::Mat::getDefaultAllocator();
  for (const bool on_calling_thread : {false, true}) {
    const std::string where = on_calling_thread ? "on the calling thread" : "on a thread of its own";
    hm::pano::ControlMasks masks;
    FailingMapAllocator failing(on_calling_thread);
    cv::Mat::setDefaultAllocator(&failing);
    const bool filled = stitching::FillControlMasks(padded, 0, &masks);
    cv::Mat::setDefaultAllocator(standard);
    ok &= expect(failing.failed(), "a map's copy must have been asked for " + where);
    ok &= expect(
        !filled && !masks.is_valid() && masks.positions.empty(),
        "a copy that cannot be allocated " + where + " must leave the masks unfilled");
    // LoadControlMasks answers as for images it cannot use. Nothing else can be loaded here:
    // this directory is no game, so the second load, from the files, finds nothing to lock.
    stitching::LockedStitchingArtifacts artifacts;
    artifacts.rendered = std::make_shared<stitching::PanoramaRendered>(padded);
    FailingMapAllocator failing_again(on_calling_thread);
    cv::Mat::setDefaultAllocator(&failing_again);
    bool loaded_again = true;
    const absl::Status status =
        stitching::LoadControlMasks(&artifacts, (root / "copies-game").string(), 0, &masks, nullptr, &loaded_again);
    cv::Mat::setDefaultAllocator(standard);
    ok &= expect(
        absl::IsNotFound(status) && failing_again.failed() && artifacts.rendered == nullptr && !masks.is_valid() &&
            !loaded_again,
        "images whose copy cannot be allocated " + where + " must be reported as not found: " + status.ToString());
  }
  // The images themselves are sound.
  hm::pano::ControlMasks masks;
  ok &= expect(stitching::FillControlMasks(padded, 0, &masks), "the same images must fill the masks with memory");
  return ok;
}

// Images hm-cupano's loader would not have taken from files are not taken from memory either.
bool refusals(const fs::path& root) {
  bool ok = true;
  const fs::path directory = root / "refusals";
  stitching::PanoramaRendered rendered;
  if (!expect(
          render(flat_scene("refusals", {0, 0}), directory, stitching::PanoramaArtifactFormat::kCompact, &rendered),
          "the scene must render"))
    return false;
  hm::pano::ControlMasks masks;
  const auto refused = [&](const stitching::PanoramaRendered& images, int max_output_width) {
    const bool filled = stitching::FillControlMasks(images, max_output_width, &masks);
    return !filled && !masks.is_valid() && masks.positions.empty();
  };
  for (const int value : {0, 255}) {
    stitching::PanoramaRendered uniform = rendered;
    uniform.labels = cv::Mat(rendered.labels.size(), CV_8UC1, cv::Scalar(value));
    ok &= expect(refused(uniform, 0), "a seam that names one camera must be refused: " + std::to_string(value));
  }
  stitching::PanoramaRendered third = rendered;
  third.labels = rendered.labels.clone();
  third.labels.at<uint8_t>(40, 100) = 128;
  ok &= expect(refused(third, 0), "a seam with a third value must be refused");
  stitching::PanoramaRendered small = rendered;
  small.labels = rendered.labels(cv::Rect(0, 0, rendered.labels.cols - 1, rendered.labels.rows)).clone();
  ok &= expect(refused(small, 0), "a seam that is not the canvas's size must be refused");
  stitching::PanoramaRendered narrow = rendered;
  narrow.maps.cameras[1].y = rendered.maps.cameras[1].y(cv::Rect(0, 0, 100, 80)).clone();
  ok &= expect(refused(narrow, 0), "a map that is not its rectangle's size must be refused");
  stitching::PanoramaRendered bytes = rendered;
  bytes.maps.cameras[0].x = cv::Mat(rendered.maps.cameras[0].x.size(), CV_8UC2, cv::Scalar::all(0));
  ok &= expect(refused(bytes, 0), "a map that is not 16-bit must be refused");
  // The canvas is 200 wide. hm-cupano's loader refuses the files under the same cap.
  hm::pano::ControlMasks loaded;
  ok &= expect(
      refused(rendered, 199) && !loaded.load(directory.string(), 199),
      "a canvas wider than the output cap must be refused, as the loader refuses its files");
  ok &= expect(
      stitching::FillControlMasks(rendered, 200, &masks) && loaded.load(directory.string(), 200),
      "a canvas at the output cap must fill the masks");
  return ok;
}

// LoadControlMasks is what both stitcher stages call: images when the lock handed them over,
// released once they are used, and hm-cupano's loader otherwise.
bool load_control_masks(const fs::path& root) {
  bool ok = true;
  const fs::path game = root / "game";
  const fs::path state = hm::game_storage::StateDirectory(game);
  auto rendered = std::make_shared<stitching::PanoramaRendered>();
  if (!expect(
          render(flat_scene("game", {0, 0}), state, stitching::PanoramaArtifactFormat::kCompact, rendered.get()),
          "the game's generation must render"))
    return false;
  hm::pano::ControlMasks from_files;
  if (!expect(from_files.load(state.string(), 0), "hm-cupano must load the game's files"))
    return false;
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");

  // No images: the files of the directory the lock would have loaded from. Without a snapshot
  // that is the directory the caller names, as it was before.
  stitching::LockedStitchingArtifacts artifacts;
  hm::pano::ControlMasks masks;
  // Whether a call compared the images with the published files, which only the switch asks for.
  bool cross_checked = true;
  absl::Status status = stitching::LoadControlMasks(&artifacts, state.string(), 0, &masks, &cross_checked);
  ok &=
      expect(status.ok() && same_masks(masks, from_files) && !cross_checked, "without images the files must be loaded");
  status = stitching::LoadControlMasks(&artifacts, (root / "missing").string(), 0, &masks);
  ok &= expect(absl::IsNotFound(status), "files that cannot be loaded must be reported as not found");

  // Images: no file is needed, and the images are released.
  artifacts.rendered = rendered;
  cross_checked = true;
  status = stitching::LoadControlMasks(&artifacts, (root / "missing").string(), 0, &masks, &cross_checked);
  ok &= expect(
      status.ok() && same_masks(masks, from_files) && artifacts.rendered == nullptr && rendered.use_count() == 1 &&
          !cross_checked,
      "handed-over images must fill the masks without the files and be released");
  auto uniform = std::make_shared<stitching::PanoramaRendered>(*rendered);
  uniform->labels = cv::Mat(rendered->labels.size(), CV_8UC1, cv::Scalar(0));
  artifacts.rendered = uniform;
  status = stitching::LoadControlMasks(&artifacts, game.string(), 0, &masks);
  ok &= expect(
      absl::IsNotFound(status) && artifacts.rendered == nullptr,
      "images that cannot fill the masks must be reported as not found and released");

  // HM_STITCH_VERIFY_HANDOFF=1 also decodes the published files and holds them to the images.
  // The call says that it did, for the stitcher's load-masks record.
  ::setenv("HM_STITCH_VERIFY_HANDOFF", "1", 1);
  artifacts.rendered = rendered;
  cross_checked = false;
  status = stitching::LoadControlMasks(&artifacts, game.string(), 0, &masks, &cross_checked);
  ok &= expect(
      status.ok() && same_masks(masks, from_files) && cross_checked,
      "the cross-check must pass a faithful generation and report that it ran");
  cv::Mat altered = from_files.img2_row.clone();
  altered.at<uint16_t>(20, 30) = static_cast<uint16_t>(altered.at<uint16_t>(20, 30) + 1);
  ok &= expect(cv::imwrite((state / "mapping_0001_y.tif").string(), altered), "a published map must be rewritten");
  artifacts.rendered = rendered;
  cross_checked = false;
  status = stitching::LoadControlMasks(&artifacts, game.string(), 0, &masks, &cross_checked);
  ok &= expect(
      absl::IsDataLoss(status) && !masks.is_valid() && cross_checked,
      "the cross-check must fail when a published file is not what was rendered: " + status.ToString());
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  artifacts.rendered = rendered;
  status = stitching::LoadControlMasks(&artifacts, game.string(), 0, &masks, &cross_checked);
  ok &= expect(status.ok() && !cross_checked, "without the cross-check the published files are not read");

  // The switch is 0 or 1. 0 is the default spelled out. Any other value is refused before the
  // images are taken, where it used to be read as unset; a load from the files never reads it.
  ::setenv("HM_STITCH_VERIFY_HANDOFF", "0", 1);
  artifacts.rendered = rendered;
  cross_checked = true;
  status = stitching::LoadControlMasks(&artifacts, game.string(), 0, &masks, &cross_checked);
  ok &= expect(status.ok() && !cross_checked, "the cross-check switch at 0 must not read the published files");
  ::setenv("HM_STITCH_VERIFY_HANDOFF", "true", 1);
  artifacts.rendered = rendered;
  status = stitching::LoadControlMasks(&artifacts, game.string(), 0, &masks, &cross_checked);
  ok &= expect(
      absl::IsInvalidArgument(status) && status.message().find("HM_STITCH_VERIFY_HANDOFF") != std::string_view::npos &&
          artifacts.rendered == rendered && !cross_checked,
      "the cross-check switch must refuse a value that is neither 0 nor 1 and leave the images: " + status.ToString());
  artifacts.rendered.reset();
  status = stitching::LoadControlMasks(&artifacts, state.string(), 0, &masks, &cross_checked);
  ok &= expect(status.ok(), "a load from the files must not read the cross-check switch");
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  return ok;
}

// Off by default. With HSTREAM_TEST_CONTROL_MASKS_PROJECT, a directory that holds a real project
// (autooptimiser_out.pto, left.png and right.png), the project is rendered into copies under
// HSTREAM_TEST_CONTROL_MASKS_SCRATCH in both forms, through Hugin's pano_trafo (HM_PANO_TRAFO, or
// /usr/bin/pano_trafo). The masks filled from each render's images have to equal hm-cupano's
// load of that render's files, and the two forms' masks each other:
// docs/calibration-wall-time.md has the two 8K projects.
bool run_project_probe(const fs::path& project, const fs::path& scratch) {
  bool ok = true;
  const char* const tool = std::getenv("HM_PANO_TRAFO");
  const std::string pano_trafo = tool != nullptr && *tool != '\0' ? tool : "/usr/bin/pano_trafo";
  hm::pano::ControlMasks first;
  for (const auto format : {stitching::PanoramaArtifactFormat::kClassic, stitching::PanoramaArtifactFormat::kCompact}) {
    const std::string form = format == stitching::PanoramaArtifactFormat::kCompact ? "compact" : "classic";
    const fs::path directory = scratch / ("control-masks-probe-" + form);
    std::error_code error;
    fs::remove_all(directory, error);
    fs::create_directories(directory);
    for (const char* name : {"autooptimiser_out.pto", "left.png", "right.png"})
      fs::copy_file(project / name, directory / name, error);
    stitching::PanoramaRendered rendered;
    stitching::PanoramaArtifactOptions options;
    options.transform = stitching::PanoTrafoTransform(pano_trafo, directory / "autooptimiser_out.pto");
    options.format = format;
    options.rendered = &rendered;
    const absl::Status status = stitching::RenderPanoramaArtifacts(directory, options);
    if (!expect(status.ok(), form + ": the project must render: " + status.ToString()))
      return false;
    hm::pano::ControlMasks loaded, filled;
    ok &= expect(loaded.load(directory.string(), 0), form + ": hm-cupano must load the files");
    ok &= expect(stitching::FillControlMasks(rendered, 0, &filled), form + ": the images must fill the masks");
    ok &= expect(same_masks(filled, loaded), form + ": the filled masks must equal the loaded ones");
    if (format == stitching::PanoramaArtifactFormat::kClassic)
      first = loaded;
    else
      ok &= expect(same_masks(loaded, first), "the compact files must load as the classic ones do");
    uint64_t bytes = 0;
    for (const auto& entry : fs::directory_iterator(directory))
      if (entry.path().filename().string().rfind("mapping_", 0) == 0 || entry.path().filename() == "seam_file.png")
        bytes += entry.file_size();
    std::cout << form << ": canvas " << loaded.canvas_width() << "x" << loaded.canvas_height() << ", cameras at ("
              << loaded.positions[0].xpos << ", " << loaded.positions[0].ypos << ") and (" << loaded.positions[1].xpos
              << ", " << loaded.positions[1].ypos << "), " << bytes << " bytes in the seven load files\n";
    fs::remove_all(directory, error);
  }
  return ok;
}

} // namespace

int main() {
  if (const char* project = std::getenv("HSTREAM_TEST_CONTROL_MASKS_PROJECT")) {
    const char* scratch = std::getenv("HSTREAM_TEST_CONTROL_MASKS_SCRATCH");
    const bool ok = run_project_probe(project, scratch != nullptr ? fs::path(scratch) : fs::temp_directory_path());
    std::cout << (ok ? "control masks probe passed\n" : "control masks probe FAILED\n");
    return ok ? 0 : 1;
  }
  char pattern[] = "/tmp/control-mask-images-test-XXXXXX";
  const char* created = ::mkdtemp(pattern);
  if (created == nullptr) {
    std::cerr << "Unable to create a temporary directory\n";
    return 1;
  }
  const fs::path root(created);
  ::unsetenv("HM_STITCH_ARTIFACT_FORMAT");
  bool ok = fill_equals_load(root);
  ok &= views_are_copied(root);
  ok &= copies_that_fail(root);
  ok &= refusals(root);
  ok &= load_control_masks(root);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (ok)
    std::cout << "control_mask_images_test passed\n";
  return ok ? 0 : 1;
}
