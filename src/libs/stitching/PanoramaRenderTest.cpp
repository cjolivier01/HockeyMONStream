#include "hstream/src/libs/stitching/PanoramaRender.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <signal.h>
#include <sys/stat.h>
#include <tiffio.h>
#include <unistd.h>

#include "cupano/pano/controlMasks.h"
#include "hstream/src/libs/stitching/HuginProject.h"

namespace {

namespace fs = std::filesystem;
namespace stitching = hm::stitching;

constexpr uint16_t kUnmapped = 65535;

bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

// Two cameras side by side on a 3200x1000 crop of a larger panorama. The transforms are smooth
// but not polynomial, the cameras differ in size, and their coverage has curved edges inside the
// crop, so rectangles, coverage and interpolation are all exercised. At this size the grid step
// is four pixels.
const cv::Rect kCrop(64, 32, 3200, 1000);
const std::array<cv::Size, 2> kSources{cv::Size(1700, 1100), cv::Size(1650, 1080)};

cv::Point2d scene(int camera, const cv::Point& panorama) {
  const double x = panorama.x - kCrop.x, y = panorama.y - kCrop.y;
  if (camera == 0)
    return {0.6180339887 * x + 40.0 * std::sin(y / 700.0) - 12.3, 1.0712345 * y + 25.0 * std::sin(x / 900.0) - 20.7};
  return {
      0.6180339887 * (x - 1300.0) + 30.0 * std::cos(y / 650.0) - 33.1,
      1.0712345 * y - 22.0 * std::sin(x / 800.0) + 5.2};
}

// The same two images turned on the crop, camera 0 by 20 degrees and camera 1 by 3, with camera
// 1's top left corner inside camera 0's image. Their overlap ends inside the canvas, and its
// highest point is that corner, about 740 pixels left of where camera 1's top edge leaves camera
// 0's image: the stretch of the camera boundary a top-to-bottom seam puts on that edge.
cv::Point2d turned_scene(int camera, const cv::Point& panorama) {
  const double angle = (camera == 0 ? 20.0 : 3.0) * CV_PI / 180.0;
  const cv::Point2d corner = camera == 0 ? cv::Point2d(500.0, -500.0) : cv::Point2d(1300.0, 200.0);
  const double x = panorama.x - kCrop.x - corner.x, y = panorama.y - kCrop.y - corner.y;
  return {std::cos(angle) * x + std::sin(angle) * y, -std::sin(angle) * x + std::cos(angle) * y};
}

using PointTransform = std::function<cv::Point2d(int, const cv::Point&)>;

stitching::PanoramaTransform transform_of(PointTransform point) {
  return
      [point = std::move(point)](int camera, const std::vector<cv::Point>& panorama, std::vector<cv::Point2d>* source) {
        source->clear();
        for (const cv::Point& pixel : panorama)
          source->push_back(point(camera, pixel));
        return absl::OkStatus();
      };
}

stitching::PanoramaGeometry scene_geometry() {
  stitching::PanoramaGeometry geometry;
  geometry.crop = kCrop;
  geometry.sources = kSources;
  return geometry;
}

// nona's rule, applied to the exact transform.
bool exact_pixel(const cv::Point2d& value, const cv::Size& source, cv::Point* pixel) {
  const double x = std::floor(value.x + 0.5), y = std::floor(value.y + 0.5);
  if (!(x >= 0 && x < source.width && y >= 0 && y < source.height))
    return false;
  *pixel = cv::Point(static_cast<int>(x), static_cast<int>(y));
  return true;
}

struct MapComparison {
  int differing{0};
  int largest{0};
  int coverage{0};
  cv::Rect covered;
};

// Compares one camera's maps with the exact transform at every pixel of the crop.
MapComparison compare_with_exact(
    const stitching::PanoramaCameraMap& map,
    const PointTransform& exact,
    int camera,
    const cv::Rect& crop,
    const cv::Size& source) {
  MapComparison result;
  int left = crop.br().x, right = crop.x - 1, top = crop.br().y, bottom = crop.y - 1;
  for (int y = crop.y; y < crop.br().y; ++y) {
    for (int x = crop.x; x < crop.br().x; ++x) {
      cv::Point expected;
      const bool covered = exact_pixel(exact(camera, cv::Point(x, y)), source, &expected);
      const cv::Point inside(x - map.rectangle.x, y - map.rectangle.y);
      const bool in_rectangle = cv::Rect(cv::Point(0, 0), map.rectangle.size()).contains(inside);
      const bool mapped = in_rectangle && map.x.at<uint16_t>(inside) != kUnmapped;
      if (covered) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
      if (covered != mapped) {
        ++result.coverage;
        continue;
      }
      if (!covered)
        continue;
      const int dx = std::abs(map.x.at<uint16_t>(inside) - expected.x);
      const int dy = std::abs(map.y.at<uint16_t>(inside) - expected.y);
      if (dx != 0 || dy != 0)
        ++result.differing;
      result.largest = std::max({result.largest, dx, dy});
    }
  }
  result.covered = cv::Rect(left, top, right - left + 1, bottom - top + 1);
  return result;
}

bool declined(const absl::Status& status, const std::string& reason) {
  if (!stitching::IsPanoramaRenderDeclined(status) || status.message().find(reason) == std::string::npos) {
    std::cerr << "expected a declined render mentioning \"" << reason << "\", got " << status << '\n';
    return false;
  }
  return true;
}

bool maps_tests(stitching::PanoramaMaps* scene_maps) {
  bool ok = true;
  const auto maps = stitching::ComputePanoramaMaps(scene_geometry(), transform_of(scene));
  if (!expect(maps.ok(), "a smooth side-by-side scene must render: " + maps.status().ToString()))
    return false;
  ok &= expect(maps->grid_step == 4, "a 3.2 megapixel crop must use a four-pixel grid");
  for (int camera = 0; camera < 2; ++camera) {
    const auto& map = maps->cameras[static_cast<size_t>(camera)];
    const MapComparison compared = compare_with_exact(map, scene, camera, kCrop, kSources[static_cast<size_t>(camera)]);
    // A coordinate within rounding noise of a half pixel may land on either side.
    ok &= expect(
        compared.differing <= 2 && compared.largest <= 1 && compared.coverage <= 2,
        "interpolated maps must equal the rounded exact transform: camera " + std::to_string(camera) + " differs at " +
            std::to_string(compared.differing) + " pixels by up to " + std::to_string(compared.largest) +
            ", coverage at " + std::to_string(compared.coverage));
    ok &= expect(
        std::abs(map.rectangle.x - compared.covered.x) <= 1 && std::abs(map.rectangle.y - compared.covered.y) <= 1 &&
            std::abs(map.rectangle.br().x - compared.covered.br().x) <= 1 &&
            std::abs(map.rectangle.br().y - compared.covered.br().y) <= 1,
        "a camera's rectangle must be the bounding box of the pixels it covers");
    ok &= expect(
        map.x.type() == CV_16UC1 && map.y.type() == CV_16UC1 && map.x.size() == map.rectangle.size() &&
            map.y.size() == map.rectangle.size(),
        "maps must be uint16 and rectangle-sized");
    bool paired = true, edges = false;
    for (int y = 0; y < map.x.rows && paired; ++y)
      for (int x = 0; x < map.x.cols; ++x)
        if ((map.x.at<uint16_t>(y, x) == kUnmapped) != (map.y.at<uint16_t>(y, x) == kUnmapped))
          paired = false;
    for (int x = 0; x < map.x.cols; ++x)
      edges |= map.x.at<uint16_t>(0, x) != kUnmapped;
    ok &= expect(paired && edges, "unmapped pixels must be unmapped on both axes and the rectangle must be tight");
  }
  ok &= expect(
      maps->canvas == (maps->cameras[0].rectangle | maps->cameras[1].rectangle) &&
          (maps->canvas & kCrop) == maps->canvas,
      "the canvas must be the union of the rectangles inside the crop");
  ok &= expect(
      maps->cameras[0].rectangle.x < maps->cameras[1].rectangle.x && maps->cameras[1].rectangle.br().x == kCrop.br().x,
      "camera 0 must be on the left and camera 1 must reach the crop's right edge");

  // A node on every pixel: a small canvas is evaluated exactly, whatever the transform's shape.
  stitching::PanoramaGeometry small;
  small.crop = cv::Rect(10, 5, 300, 120);
  small.sources = {cv::Size(200, 140), cv::Size(200, 140)};
  const PointTransform kinked = [](int camera, const cv::Point& panorama) {
    return cv::Point2d(
        0.9 * (panorama.x - 10) - (camera == 0 ? 20.3 : 110.3) + 0.3 * std::abs(panorama.x - 150),
        1.1 * (panorama.y - 5) - 4.6);
  };
  const auto exact = stitching::ComputePanoramaMaps(small, transform_of(kinked));
  ok &= expect(exact.ok() && exact->grid_step == 1, "a small canvas must be evaluated at every pixel");
  if (exact.ok()) {
    for (int camera = 0; camera < 2; ++camera) {
      const MapComparison compared =
          compare_with_exact(exact->cameras[static_cast<size_t>(camera)], kinked, camera, small.crop, small.sources[0]);
      ok &= expect(
          compared.differing == 0 && compared.coverage == 0, "a one-pixel grid must reproduce the transform exactly");
    }
  }
  ok &= expect(
      maps->cameras[0].source == kSources[0] && maps->cameras[1].source == kSources[1],
      "maps must record the source size they address");
  // Coordinates are ints, and the grid reaches past the crop.
  stitching::PanoramaGeometry distant = scene_geometry();
  distant.crop.x = std::numeric_limits<int>::max() - distant.crop.width;
  ok &= expect(
      absl::IsInvalidArgument(stitching::ComputePanoramaMaps(distant, transform_of(scene)).status()),
      "a crop the grid would carry past the largest int must be refused");

  // A project's crop is its whole canvas when it has none, and an automatic canvas is far larger
  // than what the cameras cover. The crop sizes the grid; the maps are sized by the cameras.
  stitching::PanoramaGeometry wide = scene_geometry();
  wide.crop = cv::Rect(kCrop.x, kCrop.y, 24000, 16000);
  const auto within = stitching::ComputePanoramaMaps(wide, transform_of(scene));
  ok &= expect(
      within.ok() && within->grid_step == 16 && within->canvas.width > kCrop.width && within->canvas.area() < 5000000,
      "a crop of 384 megapixels must render the cameras it holds: " + within.status().ToString());
  if (within.ok()) {
    for (int camera = 0; camera < 2; ++camera) {
      const MapComparison compared = compare_with_exact(
          within->cameras[static_cast<size_t>(camera)], scene, camera, kCrop, kSources[static_cast<size_t>(camera)]);
      ok &= expect(
          compared.differing <= 2 && compared.largest <= 1 && compared.coverage <= 2,
          "maps in a large crop must equal the rounded exact transform");
    }
  }
  // More grid nodes than the renderer evaluates: declined before the transform is asked anything.
  std::atomic<int> asked{0};
  stitching::PanoramaGeometry vast = scene_geometry();
  vast.crop = cv::Rect(0, 0, 40000, 30000);
  auto status =
      stitching::ComputePanoramaMaps(vast, [&](int, const std::vector<cv::Point>&, std::vector<cv::Point2d>*) {
        ++asked;
        return absl::InternalError("not reached");
      }).status();
  ok &= expect(
      declined(status, "transform evaluations") && asked == 0,
      "a crop whose grid is larger than the renderer evaluates must be declined before the transform runs");
  // A camera that covers more pixels than an image may have: declined before its maps are allocated.
  stitching::PanoramaGeometry covered = scene_geometry();
  covered.crop = cv::Rect(0, 0, 45000, 9000);
  covered.sources = {cv::Size(40000, 8000), cv::Size(40000, 8000)};
  status =
      stitching::ComputePanoramaMaps(covered, transform_of([](int camera, const cv::Point& panorama) {
                                       return cv::Point2d(panorama.x - 100.0 - 4000.0 * camera, panorama.y - 100.0);
                                     }))
          .status();
  ok &= expect(
      declined(status, "more than an image may have"),
      "a camera covering 320 megapixels must be declined: " + status.ToString());
  *scene_maps = *maps;
  return ok;
}

// The 16-pixel grid of an 8K calibration: a crop of 44.9 megapixels, where the grid would be 17
// pixels if it were not capped. The transforms are the small scene's, four times as large.
bool production_grid_tests() {
  bool ok = true;
  stitching::PanoramaGeometry geometry;
  geometry.crop = cv::Rect(256, 128, 13600, 3300);
  geometry.sources = {cv::Size(5000, 3700), cv::Size(5000, 3650)};
  const cv::Rect crop = geometry.crop;
  const PointTransform large = [crop](int camera, const cv::Point& panorama) {
    const double x = panorama.x - crop.x, y = panorama.y - crop.y;
    if (camera == 0)
      return cv::Point2d(
          0.6180339887 * x + 160.0 * std::sin(y / 2800.0) - 12.3, 1.0712345 * y + 100.0 * std::sin(x / 3600.0) - 20.7);
    return cv::Point2d(
        0.6180339887 * (x - 5500.0) + 120.0 * std::cos(y / 2600.0) - 33.1,
        1.0712345 * y - 88.0 * std::sin(x / 3200.0) + 5.2);
  };
  const auto maps = stitching::ComputePanoramaMaps(geometry, transform_of(large));
  if (!expect(maps.ok(), "an 8K-sized scene must render: " + maps.status().ToString()))
    return false;
  ok &= expect(maps->grid_step == 16, "a crop of 44.9 megapixels must use the 16-pixel grid, not a coarser one");
  // Every pixel of three strips: each camera's outer edge and the columns where they overlap.
  for (const int first : {0, 5300, 12800}) {
    const cv::Rect strip(crop.x + first, crop.y, 800, crop.height);
    for (int camera = 0; camera < 2; ++camera) {
      const MapComparison compared = compare_with_exact(
          maps->cameras[static_cast<size_t>(camera)],
          large,
          camera,
          strip,
          geometry.sources[static_cast<size_t>(camera)]);
      ok &= expect(
          compared.differing <= 2 && compared.largest <= 1 && compared.coverage <= 2,
          "maps interpolated on the 16-pixel grid must equal the rounded exact transform: camera " +
              std::to_string(camera) + " from column " + std::to_string(first) + " differs at " +
              std::to_string(compared.differing) + " pixels by up to " + std::to_string(compared.largest) +
              ", coverage at " + std::to_string(compared.coverage));
    }
  }
  return ok;
}

bool decline_tests() {
  bool ok = true;
  const auto geometry = scene_geometry();
  // A crease the cubic cannot follow, under camera 0's image.
  auto status = stitching::ComputePanoramaMaps(geometry, transform_of([](int camera, const cv::Point& panorama) {
                                                 cv::Point2d value = scene(camera, panorama);
                                                 if (camera == 0)
                                                   value.x += 0.2 * std::abs(panorama.x - 1501.3);
                                                 return value;
                                               }))
                    .status();
  ok &= expect(declined(status, "not smooth enough"), "a creased transform must be declined");

  // Hugin's failure marker beside the image, and non-finite values beside it.
  for (const bool marker : {true, false}) {
    status = stitching::ComputePanoramaMaps(geometry, transform_of([marker](int camera, const cv::Point& panorama) {
                                              if (camera == 0 && panorama.x > 2000)
                                                return marker ? cv::Point2d(-1.0, -1.0)
                                                              : cv::Point2d(std::nan(""), std::nan(""));
                                              return scene(camera, panorama);
                                            }))
                 .status();
    ok &= expect(declined(status, "cannot transform"), "untransformable pixels beside an image must be declined");
  }
  // The same values repeated from node to node, whatever they are, are no transform either.
  status = stitching::ComputePanoramaMaps(geometry, transform_of([](int camera, const cv::Point& panorama) {
                                            if (camera == 1 && panorama.y > 700)
                                              return cv::Point2d(800.0, 500.0);
                                            return scene(camera, panorama);
                                          }))
               .status();
  ok &= expect(declined(status, "cannot transform"), "a constant region beside an image must be declined");

  // Far from every image the same values change nothing.
  const auto reference = stitching::ComputePanoramaMaps(geometry, transform_of(scene));
  const auto distant = stitching::ComputePanoramaMaps(
      geometry, transform_of([](int camera, const cv::Point& panorama) {
        if (camera == 0 && panorama.x > 3150)
          return (panorama.x + panorama.y) % 2 ? cv::Point2d(-1.0, -1.0) : cv::Point2d(std::nan(""), 1.0e30);
        return scene(camera, panorama);
      }));
  ok &= expect(reference.ok() && distant.ok(), "untransformable pixels far from the images must not matter");
  if (reference.ok() && distant.ok()) {
    ok &= expect(
        distant->cameras[0].rectangle == reference->cameras[0].rectangle &&
            cv::norm(distant->cameras[0].x, reference->cameras[0].x, cv::NORM_INF) == 0 &&
            cv::norm(distant->cameras[0].y, reference->cameras[0].y, cv::NORM_INF) == 0,
        "distant untransformable pixels must leave the maps unchanged");
  }

  // Smooth at every grid node, wrong between them: only the exact samples can see it.
  status = stitching::ComputePanoramaMaps(geometry, transform_of([](int camera, const cv::Point& panorama) {
                                            cv::Point2d value = scene(camera, panorama);
                                            if (camera == 1 && (panorama.x % 4 != 0 || panorama.y % 4 != 0) &&
                                                panorama.x > 2200 && panorama.x < 2700 && panorama.y > 300 &&
                                                panorama.y < 800)
                                              value.x += 3.0;
                                            return value;
                                          }))
               .status();
  ok &= expect(declined(status, "from Hugin's transform"), "a disagreement at sampled pixels must be declined");

  status = stitching::ComputePanoramaMaps(geometry, transform_of([](int camera, const cv::Point& panorama) {
                                            const cv::Point2d value = scene(camera, panorama);
                                            return camera == 1 ? cv::Point2d(value.x + 50000.0, value.y) : value;
                                          }))
               .status();
  ok &= expect(declined(status, "camera 1 covers no panorama pixel"), "a camera without coverage must be declined");

  status = stitching::ComputePanoramaMaps(geometry, [](int, const std::vector<cv::Point>&, std::vector<cv::Point2d>*) {
             return absl::InternalError("tool exploded");
           }).status();
  ok &= expect(declined(status, "tool exploded"), "a failing transform must be declined with its reason");
  status = stitching::ComputePanoramaMaps(
               geometry,
               [](int, const std::vector<cv::Point>& panorama, std::vector<cv::Point2d>* source) {
                 source->assign(panorama.size() - 1, cv::Point2d(1.0, 1.0));
                 return absl::OkStatus();
               })
               .status();
  ok &= expect(declined(status, "coordinates"), "a transform that drops points must be declined");
  status = stitching::ComputePanoramaMaps(geometry, [](int, const std::vector<cv::Point>&, std::vector<cv::Point2d>*) {
             return absl::CancelledError("stop");
           }).status();
  ok &= expect(absl::IsCancelled(status), "a cancelled transform must cancel the render, not decline it");
  std::atomic<int> polls{0};
  status = stitching::ComputePanoramaMaps(geometry, transform_of(scene), [&] { return ++polls > 3; }).status();
  ok &= expect(absl::IsCancelled(status), "cancellation between steps must cancel the render");

  // Layouts the seam search does not handle.
  const std::array<cv::Mat, 2> stills{
      cv::Mat(kSources[0], CV_8UC3, cv::Scalar(90, 100, 110)), cv::Mat(kSources[0], CV_8UC3, cv::Scalar(90, 100, 110))};
  stitching::PanoramaGeometry same = geometry;
  same.sources = {kSources[0], kSources[0]};
  auto stacked = stitching::ComputePanoramaMaps(same, transform_of([](int camera, const cv::Point& panorama) {
                                                  const cv::Point2d value = scene(0, panorama);
                                                  return camera == 0 ? value : cv::Point2d(value.x, value.y - 300.0);
                                                }));
  ok &= expect(stacked.ok(), "vertically stacked cameras still have maps");
  if (stacked.ok())
    ok &= expect(
        declined(stitching::ComputePanoramaSeam(*stacked, stills).status(), "not side by side"),
        "vertically stacked cameras must be declined");
  auto apart = stitching::ComputePanoramaMaps(same, transform_of([](int camera, const cv::Point& panorama) {
                                                const cv::Point2d value = scene(0, panorama);
                                                // Both images are narrower than the gap between them.
                                                return camera == 0 ? cv::Point2d(value.x + 900.0, value.y)
                                                                   : cv::Point2d(value.x - 1100.0, value.y);
                                              }));
  ok &= expect(apart.ok(), "cameras that do not overlap still have maps");
  if (apart.ok())
    ok &= expect(
        declined(stitching::ComputePanoramaSeam(*apart, stills).status(), "do not overlap"),
        "cameras without an overlap must be declined");

  // Rectangles that are side by side do not make a layout one top-to-bottom seam can cut. In a
  // view turned against the cameras the overlap ends inside the canvas, and the camera boundary
  // would run along camera 1's top edge from the seam to the edge of camera 0's image.
  auto turned = stitching::ComputePanoramaMaps(same, transform_of(turned_scene));
  ok &= expect(turned.ok(), "turned cameras still have maps: " + turned.status().ToString());
  if (turned.ok()) {
    ok &= expect(
        turned->cameras[0].rectangle.x < turned->cameras[1].rectangle.x &&
            turned->cameras[0].rectangle.br().x < turned->cameras[1].rectangle.br().x,
        "the turned cameras' rectangles must be side by side, so that only the seam can tell");
    ok &= expect(
        declined(stitching::ComputePanoramaSeam(*turned, stills).status(), "image edge"),
        "an overlap that ends inside the canvas away from the outlines' crossing must be declined");
  }
  // One camera above the other, fifteen columns apart: the rectangles are side by side by those
  // columns, and the seam would cut the band they share across its width.
  stitching::PanoramaGeometry above = geometry;
  above.sources = {cv::Size(1700, 640), cv::Size(1700, 640)};
  const std::array<cv::Mat, 2> short_stills{
      cv::Mat(above.sources[0], CV_8UC3, cv::Scalar(90, 100, 110)),
      cv::Mat(above.sources[1], CV_8UC3, cv::Scalar(90, 100, 110))};
  auto offset = stitching::ComputePanoramaMaps(above, transform_of([](int camera, const cv::Point& panorama) {
                                                 const double x = panorama.x - kCrop.x, y = panorama.y - kCrop.y;
                                                 return camera == 0 ? cv::Point2d(0.6 * x - 60.0, y - 10.0)
                                                                    : cv::Point2d(0.6 * (x - 15.0) - 60.0, y - 400.0);
                                               }));
  ok &= expect(offset.ok(), "stacked cameras a few columns apart still have maps: " + offset.status().ToString());
  if (offset.ok()) {
    ok &= expect(
        offset->cameras[0].rectangle.x < offset->cameras[1].rectangle.x &&
            offset->cameras[0].rectangle.br().x < offset->cameras[1].rectangle.br().x &&
            offset->cameras[0].rectangle.y < offset->cameras[1].rectangle.y,
        "the stacked cameras' rectangles must be side by side by their column offset");
    ok &= expect(
        declined(stitching::ComputePanoramaSeam(*offset, short_stills).status(), "image edge"),
        "vertically stacked cameras a few columns apart must be declined");
  }
  return ok;
}

// Camera 1's still has loud stripes in its columns [150, 600), which lie inside the overlap.
template <typename T>
std::array<cv::Mat, 2> striped_stills() {
  const double scale = std::numeric_limits<T>::max() / 255.0;
  const int type = CV_MAKETYPE(cv::DataType<T>::depth, 3);
  std::array<cv::Mat, 2> stills{
      cv::Mat(kSources[0], type, cv::Scalar(100 * scale, 110 * scale, 120 * scale)),
      cv::Mat(kSources[1], type, cv::Scalar(130 * scale, 120 * scale, 90 * scale))};
  for (int y = 0; y < stills[1].rows; ++y)
    for (int x = 150; x < 600; ++x)
      if ((x / 5 + y / 7) % 2)
        stills[1].at<cv::Vec<T, 3>>(y, x) = cv::Vec<T, 3>(0, 0, 0);
  return stills;
}

bool covered(const stitching::PanoramaMaps& maps, int camera, int x, int y) {
  const auto& map = maps.cameras[static_cast<size_t>(camera)];
  const cv::Point inside(x + maps.canvas.x - map.rectangle.x, y + maps.canvas.y - map.rectangle.y);
  return cv::Rect(cv::Point(0, 0), map.rectangle.size()).contains(inside) && map.x.at<uint16_t>(inside) != kUnmapped;
}

template <typename T>
bool seam_and_blend_tests(const stitching::PanoramaMaps& maps) {
  bool ok = true;
  const std::string depth = std::to_string(8 * sizeof(T)) + "-bit: ";
  const std::array<cv::Mat, 2> stills = striped_stills<T>();
  const absl::StatusOr<stitching::PanoramaSeam> seam = stitching::ComputePanoramaSeam(maps, stills);
  if (!expect(seam.ok(), depth + "the scene must have a seam: " + seam.status().ToString()))
    return false;
  const int width = maps.canvas.width, height = maps.canvas.height;
  ok &= expect(seam->left_camera == 0, depth + "camera 0 owns the left of the seam");
  ok &= expect(
      seam->labels.type() == CV_8UC1 && seam->labels.size() == maps.canvas.size() &&
          seam->column.size() == static_cast<size_t>(height),
      depth + "the seam must be canvas-sized");
  int wrong = 0, stripes = 0, both_rows = 0, steepest = 0;
  bool zero = false, full = false;
  for (int y = 0; y < height; ++y) {
    const int column = seam->column[static_cast<size_t>(y)];
    if (y > 0)
      steepest = std::max(steepest, std::abs(column - seam->column[static_cast<size_t>(y - 1)]));
    for (int x = 0; x < width; ++x) {
      const uint8_t label = seam->labels.at<uint8_t>(y, x);
      const bool first = covered(maps, 0, x, y), second = covered(maps, 1, x, y);
      const uint8_t expected = first != second ? (first ? 0 : 255) : (x < column ? 0 : 255);
      wrong += label != expected;
      zero |= label == 0;
      full |= label == 255;
    }
    // Where the seam crosses the overlap it must stay off the stripes.
    if (column < width && covered(maps, 0, column, y) && covered(maps, 1, column, y)) {
      ++both_rows;
      const auto& map = maps.cameras[1];
      const int source =
          map.x.at<uint16_t>(y + maps.canvas.y - map.rectangle.y, column + maps.canvas.x - map.rectangle.x);
      stripes += source >= 150 && source < 600;
    }
  }
  ok &= expect(wrong == 0, depth + "labels must follow coverage first and the seam second");
  ok &= expect(zero && full, depth + "the seam must have exactly two values, both present");
  ok &=
      expect(both_rows > height / 2 && stripes == 0, depth + "the seam must avoid the region where the cameras differ");
  ok &= expect(steepest <= 1, depth + "the seam must move at most one pixel a row");
  // The cameras' top edges cross at a shallow angle and leave a strip a few pixels thick that one
  // camera covers alone. The stripes keep the seam away from the crossing, so it enters the overlap
  // some 190 pixels along that strip. A strip that thin is no image edge with picture beyond it.
  ok &= expect(
      seam->boundary_pixels >= height && seam->edge_pixels <= 8,
      depth + "a thin strip of single coverage must not count as an image edge: " + std::to_string(seam->edge_pixels) +
          " of " + std::to_string(seam->boundary_pixels));

  const absl::StatusOr<cv::Mat> panorama = stitching::ComposePanorama(maps, *seam, stills);
  if (!expect(panorama.ok(), depth + "the scene must compose: " + panorama.status().ToString()))
    return false;
  const T opaque = std::numeric_limits<T>::max();
  ok &= expect(
      panorama->type() == CV_MAKETYPE(cv::DataType<T>::depth, 4) && panorama->size() == maps.canvas.size(),
      depth + "the panorama must be RGBA in the stills' depth and canvas-sized");
  int alpha_wrong = 0, copy_wrong = 0;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const auto& pixel = panorama->template at<cv::Vec<T, 4>>(y, x);
      const bool first = covered(maps, 0, x, y), second = covered(maps, 1, x, y);
      alpha_wrong += pixel[3] != (first || second ? opaque : 0);
      // Far from the seam a pixel is a plain copy through the maps, in RGB order.
      const int column = seam->column[static_cast<size_t>(y)];
      if ((x < 60 && first) || (x >= width - 60 && second && std::abs(x - column) > 2100)) {
        const int camera = x < 60 ? 0 : 1;
        const auto& map = maps.cameras[static_cast<size_t>(camera)];
        const cv::Point inside(x + maps.canvas.x - map.rectangle.x, y + maps.canvas.y - map.rectangle.y);
        const auto& source = stills[static_cast<size_t>(camera)].template at<cv::Vec<T, 3>>(
            map.y.at<uint16_t>(inside), map.x.at<uint16_t>(inside));
        copy_wrong += pixel[0] != source[2] || pixel[1] != source[1] || pixel[2] != source[0];
      }
    }
  }
  ok &= expect(alpha_wrong == 0, depth + "alpha must be coverage by either camera");
  ok &= expect(copy_wrong == 0, depth + "pixels far from the seam must be copies through the maps");

  // Plain colours: the blend must move from one camera's colour to the other's without a step.
  const double scale = opaque / 255.0;
  const int type = CV_MAKETYPE(cv::DataType<T>::depth, 3);
  const std::array<cv::Mat, 2> plain{
      cv::Mat(kSources[0], type, cv::Scalar(100 * scale, 110 * scale, 120 * scale)),
      cv::Mat(kSources[1], type, cv::Scalar(130 * scale, 120 * scale, 90 * scale))};
  const absl::StatusOr<stitching::PanoramaSeam> plain_seam = stitching::ComputePanoramaSeam(maps, plain);
  const absl::StatusOr<cv::Mat> blended =
      plain_seam.ok() ? stitching::ComposePanorama(maps, *plain_seam, plain) : plain_seam.status();
  if (!expect(blended.ok(), depth + "plain stills must compose"))
    return false;
  const int y = height / 2;
  double largest_step = 0.0;
  bool monotone = true, between = true;
  for (int x = 1; x < width; ++x) {
    const auto& pixel = blended->template at<cv::Vec<T, 4>>(y, x);
    const auto& before = blended->template at<cv::Vec<T, 4>>(y, x - 1);
    if (pixel[3] == 0 || before[3] == 0)
      continue;
    // Red falls from 120 to 90 and green from 110 to 120 while blue rises from 100 to 130.
    monotone &= pixel[0] <= before[0] && pixel[1] >= before[1] && pixel[2] >= before[2];
    between &= pixel[0] <= std::lround(120 * scale) && pixel[0] >= std::lround(90 * scale);
    for (int channel = 0; channel < 3; ++channel)
      largest_step = std::max(largest_step, std::abs(double(pixel[channel]) - double(before[channel])) / scale);
  }
  const auto& first = blended->template at<cv::Vec<T, 4>>(y, 5);
  const auto& last = blended->template at<cv::Vec<T, 4>>(y, width - 5);
  ok &= expect(monotone && between, depth + "the blend must move monotonically between the cameras' colours");
  ok &= expect(largest_step <= 1.0, depth + "the blend must not step by more than one 8-bit level a pixel");
  ok &= expect(
      first[0] == std::lround(120 * scale) && first[2] == std::lround(100 * scale) &&
          last[0] == std::lround(90 * scale) && last[2] == std::lround(130 * scale),
      depth + "the blend must end on each camera's own colour");

  // The same scene with the cameras exchanged: camera 1 is then on the left.
  stitching::PanoramaMaps swapped = maps;
  std::swap(swapped.cameras[0], swapped.cameras[1]);
  const absl::StatusOr<stitching::PanoramaSeam> swapped_seam =
      stitching::ComputePanoramaSeam(swapped, {stills[1], stills[0]});
  ok &= expect(
      swapped_seam.ok() && swapped_seam->left_camera == 1 && swapped_seam->column == seam->column &&
          cv::countNonZero(swapped_seam->labels + seam->labels != 255) == 0,
      depth + "exchanged cameras must give the same seam with inverted labels");
  return ok;
}

// Two cameras whose maps are plain translations: camera 0 covers the canvas columns [0, width)
// and camera 1 the columns [offset, offset + width), both over the whole height. A still is then
// its camera's picture of the canvas, pixel for pixel.
stitching::PanoramaMaps translated_maps(int width, int height, int offset) {
  stitching::PanoramaMaps maps;
  for (int camera = 0; camera < 2; ++camera) {
    auto& map = maps.cameras[static_cast<size_t>(camera)];
    map.rectangle = cv::Rect(camera * offset, 0, width, height);
    map.source = cv::Size(width, height);
    map.x.create(height, width, CV_16UC1);
    map.y.create(height, width, CV_16UC1);
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        map.x.at<uint16_t>(y, x) = static_cast<uint16_t>(x);
        map.y.at<uint16_t>(y, x) = static_cast<uint16_t>(y);
      }
    }
  }
  maps.canvas = maps.cameras[0].rectangle | maps.cameras[1].rectangle;
  maps.grid_step = 1;
  return maps;
}

cv::Vec3b grey(int value) {
  return cv::Vec3b(static_cast<uint8_t>(value), static_cast<uint8_t>(value), static_cast<uint8_t>(value));
}

bool seam_detail_tests() {
  bool ok = true;

  // Exposure must not steer the seam. Camera 1 is a quarter brighter everywhere. In the bright
  // band the cameras show the same thing, and in the dark band they do not; without the gain the
  // dark band is where their pixels are closest. The rows' signs cancel in the gain's samples.
  {
    const int width = 600, height = 320, offset = 300;
    const stitching::PanoramaMaps maps = translated_maps(width, height, offset);
    const auto level = [](int x) { return x >= 340 && x < 420 ? 20 : x >= 480 && x < 560 ? 160 : 100; };
    const auto detail = [](int x) { return x >= 340 && x < 420 ? 6 : x >= 480 && x < 560 ? 0 : 60; };
    std::array<cv::Mat, 2> stills{cv::Mat(height, width, CV_8UC3), cv::Mat(height, width, CV_8UC3)};
    for (int y = 0; y < height; ++y) {
      const int sign = (y / 8) % 2 == 0 ? 1 : -1;
      for (int x = 0; x < width; ++x) {
        stills[0].at<cv::Vec3b>(y, x) = grey(level(x));
        stills[1].at<cv::Vec3b>(y, x) = grey(level(x + offset) * 5 / 4 + sign * detail(x + offset));
      }
    }
    const auto seam = stitching::ComputePanoramaSeam(maps, stills);
    bool bright = seam.ok();
    for (int y = 0; bright && y < height; ++y)
      bright = seam->column[static_cast<size_t>(y)] >= 480 && seam->column[static_cast<size_t>(y)] <= 560;
    ok &= expect(bright, "the seam must run where the cameras agree once their exposure difference is taken out");
  }

  // The seam is refined to the pixel. The cameras differ everywhere but on one column, which is
  // one of sixteen samples of its blocks and three pixels from their centre.
  {
    const int width = 800, height = 320, offset = 240, agreed = offset + 8 * 35 + 1;
    const stitching::PanoramaMaps maps = translated_maps(width, height, offset);
    std::array<cv::Mat, 2> stills{
        cv::Mat(height, width, CV_8UC3, cv::Scalar::all(100)), cv::Mat(height, width, CV_8UC3)};
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x)
        stills[1].at<cv::Vec3b>(y, x) = grey(x + offset == agreed ? 100 : (y / 16) % 2 == 0 ? 140 : 60);
    const auto seam = stitching::ComputePanoramaSeam(maps, stills);
    bool refined = seam.ok();
    for (int y = 0; refined && y < height; ++y)
      refined = std::abs(seam->column[static_cast<size_t>(y)] - agreed) <= 1;
    ok &= expect(refined, "the seam must follow a one-pixel column where the cameras agree");
  }

  // Detail finer than the blend's lattice cross-fades over four pixels on each side of the seam.
  // Camera 1's stripes are two pixels wide, so every lattice cell's mean difference is zero and
  // the lattice adds nothing: what is left is the cross-fade alone.
  {
    const int width = 800, height = 512, offset = 240, column = 520;
    const stitching::PanoramaMaps maps = translated_maps(width, height, offset);
    std::array<cv::Mat, 2> stills{
        cv::Mat(height, width, CV_8UC3, cv::Scalar::all(100)), cv::Mat(height, width, CV_8UC3)};
    const auto striped = [](int x) { return (x / 2) % 2 == 0 ? 140 : 60; };
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x)
        stills[1].at<cv::Vec3b>(y, x) = grey(striped(x + offset));
    stitching::PanoramaSeam seam;
    seam.left_camera = 0;
    seam.column.assign(static_cast<size_t>(height), column);
    const auto panorama = stitching::ComposePanorama(maps, seam, stills);
    bool faded = panorama.ok();
    for (int y = 0; faded && y < height; y += 37) {
      for (int x = column - 8; faded && x < column + 8; ++x) {
        // Outside the ramp a pixel is its own camera's; inside, the share of camera 1 rises by an
        // eighth a pixel from a sixteenth.
        const double share = x < column - 4 ? 0.0 : x >= column + 4 ? 1.0 : (x - (column - 4) + 0.5) / 8.0;
        const auto expected = static_cast<uint8_t>(std::floor(100.0 + (striped(x) - 100.0) * share + 0.5));
        faded = panorama->at<cv::Vec4b>(y, x) == cv::Vec4b(expected, expected, expected, 255);
      }
    }
    ok &= expect(faded, "fine detail must cross-fade over four pixels on each side of the seam");
  }

  // Stills smaller than the image the maps address would be read past their end.
  {
    const stitching::PanoramaMaps maps = translated_maps(600, 320, 300);
    const std::array<cv::Mat, 2> small{
        cv::Mat(160, 300, CV_8UC3, cv::Scalar::all(90)), cv::Mat(160, 300, CV_8UC3, cv::Scalar::all(90))};
    stitching::PanoramaSeam seam;
    seam.left_camera = 0;
    seam.column.assign(320, 450);
    ok &= expect(
        absl::IsInvalidArgument(stitching::ComputePanoramaSeam(maps, small).status()) &&
            absl::IsInvalidArgument(stitching::ComposePanorama(maps, seam, small).status()),
        "stills that are not the size their maps address must be refused");
  }
  return ok;
}

// Camera 0 covers the canvas columns [0, width) of every row and camera 1 the columns [offset,
// offset + width) of the rows from `top` down. The overlap is then a rectangle whose upper edge
// is camera 1's top image edge, with a strip of camera 0 alone above it that is `top` rows thick.
// The unconstrained seam follows `agreed`, the only column where the cameras agree.
// It enters the overlap there, and the camera boundary follows camera 1's top edge from there to
// camera 0's last column: width - agreed label changes with camera 0 alone above them, beside the
// height - top changes of the seam itself.
struct SteppedScene {
  stitching::PanoramaMaps maps;
  std::array<cv::Mat, 2> stills;
};

SteppedScene stepped_scene(int width, int height, int offset, int top, int agreed) {
  SteppedScene scene;
  for (int camera = 0; camera < 2; ++camera) {
    auto& map = scene.maps.cameras[static_cast<size_t>(camera)];
    const int rows = camera == 0 ? height : height - top;
    map.rectangle = cv::Rect(camera * offset, camera * top, width, rows);
    map.source = cv::Size(width, rows);
    map.x.create(rows, width, CV_16UC1);
    map.y.create(rows, width, CV_16UC1);
    for (int y = 0; y < rows; ++y) {
      for (int x = 0; x < width; ++x) {
        map.x.at<uint16_t>(y, x) = static_cast<uint16_t>(x);
        map.y.at<uint16_t>(y, x) = static_cast<uint16_t>(y);
      }
    }
  }
  scene.maps.canvas = scene.maps.cameras[0].rectangle | scene.maps.cameras[1].rectangle;
  scene.maps.grid_step = 1;
  scene.stills[0] = cv::Mat(height, width, CV_8UC3, cv::Scalar::all(100));
  scene.stills[1] = cv::Mat(height - top, width, CV_8UC3);
  for (int y = top; y < height; ++y) {
    // The sign changes from one row of search blocks to the next, so that the gain's samples
    // cancel and the cameras' difference is the distance from the agreed column alone.
    const int sign = (y / 8) % 2 == 0 ? 1 : -1;
    for (int x = 0; x < width; ++x)
      scene.stills[1].at<cv::Vec3b>(y - top, x) = grey(100 + sign * std::min(60, std::abs(x + offset - agreed)));
  }
  return scene;
}

// The two bounds on the camera boundary's image-edge pixels and the depth of the strip that makes
// a pixel one of them, each from both sides. The overlap is 516 columns wide, so the seam search
// works on blocks of eight pixels, as it does at 8K, and the depth is sixteen.
bool seam_edge_tests() {
  bool ok = true;
  const int width = 1000, offset = 484;
  struct Layout {
    int height;
    int top;
    int distance;
    bool retry;
    const char* message;
  };
  const Layout layouts[] = {
      // More than 800 boundary pixels: the bound is the sixteen pixels.
      {1024, 16, 16, false, "sixteen image-edge pixels in 1024 must keep the original seam"},
      {1024, 16, 17, true, "seventeen image-edge pixels in 1025 must move the endpoint"},
      // Fewer: the bound is the 2% share.
      {336, 16, 6, false, "six image-edge pixels in 326, 1.8%, must keep the original seam"},
      {336, 16, 7, true, "seven image-edge pixels in 327, 2.1%, must move the endpoint"},
      // A strip of single coverage sixteen pixels thick is an image edge with picture beyond it.
      // One of fifteen is not, however long the boundary runs along it.
      {1024, 15, 40, false, "a strip fifteen pixels thick must not count as an image edge"},
      {1024, 16, 40, true, "a strip sixteen pixels thick must count as an image edge"},
  };
  for (const Layout& layout : layouts) {
    const int agreed = width - layout.distance;
    const SteppedScene scene = stepped_scene(width, layout.height, offset, layout.top, agreed);
    const auto seam = stitching::ComputePanoramaSeam(scene.maps, scene.stills);
    if (!expect(seam.ok(), std::string(layout.message) + ": " + seam.status().ToString())) {
      ok = false;
      continue;
    }
    if (layout.retry) {
      // Enter at the corner, then follow the agreement again once it is reachable.
      ok &= expect(
          seam->column[layout.top] == width - 1 && seam->edge_pixels == 1 && seam->column.back() == agreed,
          layout.message);
    } else {
      const int counted = layout.top < 16 ? 0 : layout.distance;
      ok &= expect(
          std::all_of(seam->column.begin(), seam->column.end(), [&](int x) { return x == agreed; }) &&
              seam->edge_pixels == counted && seam->boundary_pixels == layout.height - layout.top + counted,
          layout.message);
    }
  }

  // Here the images touch without overlapping for the first rows. No search
  // can move that part of the boundary. Check both limits after the retry.
  for (const auto& [height, touching] : {std::pair{1025, 17}, std::pair{327, 7}}) {
    const int agreed = 768;
    SteppedScene scene = stepped_scene(width, height, offset, 0, agreed);
    auto& left = scene.maps.cameras[0];
    auto& right = scene.maps.cameras[1];
    for (cv::Mat* map : {&left.x, &left.y})
      (*map)(cv::Rect(agreed, 0, width - agreed, touching)).setTo(kUnmapped);
    for (cv::Mat* map : {&right.x, &right.y})
      (*map)(cv::Rect(0, 0, agreed - offset, touching)).setTo(kUnmapped);
    const auto seam = stitching::ComputePanoramaSeam(scene.maps, scene.stills);
    ok &= expect(
        declined(
            seam.status(), "image edge for " + std::to_string(touching) + " of " + std::to_string(height) + " pixels"),
        "an unavoidable stretch on an image edge must still be declined");
  }
  return ok;
}

// The right image ends inside the left one, as at the bottom of the leveled
// Blackhawks view. The outlines cross at x=900, then the overlap continues
// for another 24 rows and ends over 200 columns away. Following it to its last row
// puts a long stretch of the boundary on the right camera's image edge.
bool seam_crossing_tests() {
  bool ok = true;
  constexpr int width = 1000, height = 600, offset = 480, crossing = 550;
  for (bool flip : {false, true}) {
    SteppedScene scene = stepped_scene(width, height, offset, 0, 640);
    const auto row = [&](int y) { return flip ? height - 1 - y : y; };
    auto& left_map = scene.maps.cameras[0];
    auto& right_map = scene.maps.cameras[1];
    for (int y = crossing - 50; y < height; ++y) {
      const int end = 900 - 2 * (y - crossing);
      for (cv::Mat* map : {&left_map.x, &left_map.y})
        map->row(row(y)).colRange(end, width).setTo(kUnmapped);
      const int tip = y < crossing + 24 ? 900 - 10 * (y - crossing) : offset;
      for (cv::Mat* map : {&right_map.x, &right_map.y})
        map->row(row(y)).colRange(tip - offset, width).setTo(kUnmapped);
    }
    if (flip) {
      for (auto& still : scene.stills)
        still.convertTo(still, CV_16UC3, 257);
      std::swap(scene.maps.cameras[0], scene.maps.cameras[1]);
      std::swap(scene.stills[0], scene.stills[1]);
    }
    const auto seam = stitching::ComputePanoramaSeam(scene.maps, scene.stills);
    if (!expect(seam.ok(), "the seam must reach the crossing: " + seam.status().ToString()))
      return false;
    // The last right-only row ends the allowed range at 902, the next
    // left-only tail starts it at 898. One step either way at the crossing.
    ok &= expect(
        seam->edge_pixels <= 2 && std::abs(seam->column[row(crossing)] - 900) <= 3 && seam->column[row(0)] == 640,
        "the seam must leave at the outline crossing and keep following the matching detail away from it");
    bool continuous = true;
    for (int y = 1; y < height; ++y)
      continuous &= std::abs(seam->column[y] - seam->column[y - 1]) <= 1;
    ok &= expect(continuous, "the constrained search must move by at most one column a row");
    const int left = flip ? 255 : 0;
    bool tip_on_left = true;
    for (int y = crossing + 1; y < crossing + 24; ++y)
      for (int x = offset; x < 900 - 2 * (y - crossing); ++x)
        tip_on_left &= seam->labels.at<uint8_t>(row(y), x) == left;
    ok &= expect(tip_on_left, "the overlap past the crossing must stay with the surrounding camera");
  }
  return ok;
}

std::vector<unsigned char> read_bytes(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::vector<unsigned char>((std::istreambuf_iterator<char>(input)), {});
}

const std::array<const char*, 9> kOutputs{
    "mapping_0000.tif",
    "mapping_0000_x.tif",
    "mapping_0000_y.tif",
    "mapping_0001.tif",
    "mapping_0001_x.tif",
    "mapping_0001_y.tif",
    "seam_file.png",
    "panorama.tif",
    "s.png"};

bool no_outputs(const fs::path& directory) {
  return std::none_of(kOutputs.begin(), kOutputs.end(), [&](const char* name) { return fs::exists(directory / name); });
}

// A file's modification time in nanoseconds, which is what HockeyMON's blender compares.
int64_t modified_ns(const fs::path& path) {
  struct stat status{};
  if (::stat(path.c_str(), &status) != 0)
    return -1;
  return static_cast<int64_t>(status.st_mtim.tv_sec) * 1000000000 + status.st_mtim.tv_nsec;
}

// That blender takes a mapping file newer than the seam for a stale seam and builds its own. The
// renderer writes the seam once the mapping files are complete, so this holds for every render.
// A seam written beside them instead shows here as one of them a few milliseconds newer, in most
// renders and not in all: every render of this test is checked.
bool seam_written_last(const fs::path& directory) {
  const int64_t seam = modified_ns(directory / "seam_file.png");
  bool last = seam >= 0;
  for (const char* name : kOutputs) {
    const int64_t written = modified_ns(directory / name);
    if (std::string(name).rfind("mapping_", 0) == 0 && (written < 0 || written > seam)) {
      std::cerr << name << " was modified " << (written - seam) << " ns after seam_file.png\n";
      last = false;
    }
  }
  return last;
}

std::string scene_project(const std::string& extra = {}) {
  return "# hugin project file\n"
         "p f2 w3400 h1100 v200  E0 R0 S64,3264,32,1032 n\"TIFF_m c:LZW r:CROP\"\n"
         "m i0\n"
         "#-hugin  cropFactor=1\n"
         "i w1700 h1100 f0 v70 r0 p0 y-20 n\"left.png\"\n"
         "#-hugin  cropFactor=1\n"
         "i w1650 h1080 f0 v70 r0 p0 y20 n\"right.png\"\n" +
      extra + "v\n";
}

template <typename T>
fs::path staged_scene(const fs::path& root, const std::string& name, const std::string& project = scene_project()) {
  const fs::path directory = root / name;
  fs::create_directories(directory);
  std::ofstream(directory / "autooptimiser_out.pto") << project;
  const auto stills = striped_stills<T>();
  cv::imwrite((directory / "left.png").string(), stills[0]);
  cv::imwrite((directory / "right.png").string(), stills[1]);
  return directory;
}

struct TiffTags {
  uint32_t width{0}, height{0}, rows_per_strip{0};
  uint16_t bits{0}, samples{0}, compression{0}, photometric{0}, extra_count{0}, extra{0}, predictor{0};
  float x{-1}, y{-1};
  int directories{0};
  uint64_t largest_strip{0};
  std::string software;
};

bool read_tags(const fs::path& path, TiffTags* tags) {
  TIFF* tiff = TIFFOpen(path.c_str(), "r");
  if (tiff == nullptr)
    return false;
  float xres = 0, yres = 0, xpos = 0, ypos = 0;
  uint16_t* extras = nullptr;
  bool ok = TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &tags->width) &&
      TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &tags->height) && TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &xres) &&
      TIFFGetField(tiff, TIFFTAG_YRESOLUTION, &yres) && TIFFGetField(tiff, TIFFTAG_XPOSITION, &xpos) &&
      TIFFGetField(tiff, TIFFTAG_YPOSITION, &ypos);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &tags->bits);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &tags->samples);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_COMPRESSION, &tags->compression);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_PHOTOMETRIC, &tags->photometric);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_ROWSPERSTRIP, &tags->rows_per_strip);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_PREDICTOR, &tags->predictor);
  if (TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &tags->extra_count, &extras) && tags->extra_count == 1)
    tags->extra = extras[0];
  char* software = nullptr;
  if (TIFFGetField(tiff, TIFFTAG_SOFTWARE, &software) && software != nullptr)
    tags->software = software;
  tags->x = xpos * xres;
  tags->y = ypos * yres;
  tags->largest_strip = static_cast<uint64_t>(TIFFStripSize64(tiff));
  ok = ok && !TIFFIsTiled(tiff);
  do {
    ++tags->directories;
  } while (TIFFReadDirectory(tiff));
  TIFFClose(tiff);
  return ok;
}

// A PNG's bit depth and colour type, from its header.
bool png_depth_and_colour(const fs::path& path, int* bits, int* colour) {
  const std::vector<unsigned char> bytes = read_bytes(path);
  if (bytes.size() < 26 || std::string(bytes.begin() + 12, bytes.begin() + 16) != "IHDR")
    return false;
  *bits = bytes[24];
  *colour = bytes[25];
  return true;
}

// One render of the staged scene in `format`, checked file by file against the library's own
// maps, seam and panorama. `load_bytes` receives the size of the seven files the stitcher loads.
template <typename T>
bool artifact_tests(const fs::path& root, stitching::PanoramaArtifactFormat format, uint64_t* load_bytes) {
  bool ok = true;
  const bool compact = format == stitching::PanoramaArtifactFormat::kCompact;
  const std::string form = compact ? "compact" : "classic";
  const std::string depth = std::to_string(8 * sizeof(T)) + "-bit " + form + ": ";
  const int bits = 8 * static_cast<int>(sizeof(T));
  stitching::PanoramaArtifactOptions options;
  options.transform = transform_of(scene);
  options.format = format;
  stitching::PanoramaRendered images;
  options.rendered = &images;
  const fs::path directory = staged_scene<T>(root, "artifacts-" + form + "-" + std::to_string(bits));
  const absl::Status rendered = stitching::RenderPanoramaArtifacts(directory, options);
  options.rendered = nullptr;
  if (!expect(rendered.ok(), depth + "the staged scene must render: " + rendered.ToString()))
    return false;

  const absl::StatusOr<stitching::PanoramaMaps> maps =
      stitching::ComputePanoramaMaps(scene_geometry(), options.transform);
  const std::array<cv::Mat, 2> stills = striped_stills<T>();
  const absl::StatusOr<stitching::PanoramaSeam> seam =
      maps.ok() ? stitching::ComputePanoramaSeam(*maps, stills) : maps.status();
  const absl::StatusOr<cv::Mat> panorama = seam.ok() ? stitching::ComposePanorama(*maps, *seam, stills) : seam.status();
  if (!expect(maps.ok() && seam.ok() && panorama.ok(), depth + "the library must render the same scene"))
    return false;

  // What the render hands back is what it encoded: the library's maps and labels.
  bool handed_back = images.maps.canvas == maps->canvas && images.labels.type() == CV_8UC1 &&
      images.labels.size() == seam->labels.size() && cv::norm(images.labels, seam->labels, cv::NORM_INF) == 0;
  for (size_t camera = 0; camera < 2 && handed_back; ++camera) {
    const auto& given = images.maps.cameras[camera];
    const auto& expected = maps->cameras[camera];
    handed_back = given.rectangle == expected.rectangle && given.source == expected.source &&
        given.x.size() == expected.x.size() && cv::norm(given.x, expected.x, cv::NORM_INF) == 0 &&
        cv::norm(given.y, expected.y, cv::NORM_INF) == 0;
  }
  ok &= expect(handed_back, depth + "a render must hand back the maps and labels its files hold");

  const std::string software = compact ? "hstream panorama render 2" : "hstream panorama render 1";
  for (int camera = 0; camera < 2; ++camera) {
    const auto& map = maps->cameras[static_cast<size_t>(camera)];
    const std::string prefix = "mapping_000" + std::to_string(camera);
    for (const char* suffix : {".tif", "_x.tif", "_y.tif"}) {
      const bool placement = suffix[0] == '.';
      TiffTags tags;
      ok &= expect(
          read_tags(directory / (prefix + suffix), &tags), depth + prefix + suffix + " must have placement tags");
      ok &= expect(
          tags.width == static_cast<uint32_t>(map.rectangle.width) &&
              tags.height == static_cast<uint32_t>(map.rectangle.height) && tags.x == map.rectangle.x &&
              tags.y == map.rectangle.y && tags.directories == 1 && tags.largest_strip <= 8ULL * 1024 * 1024 &&
              tags.software == software,
          depth + prefix + suffix + " must be a strip TIFF placed at its rectangle");
      // The compact maps are Deflate without a predictor: the stitcher's loader decodes those
      // nearly as fast as uncompressed maps, and half as fast with one.
      ok &= expect(
          tags.compression == (compact ? COMPRESSION_ADOBE_DEFLATE : COMPRESSION_NONE) &&
              tags.predictor != PREDICTOR_HORIZONTAL,
          depth + prefix + suffix + " must be compressed as its form says");
      if (!placement) {
        ok &= expect(
            tags.samples == 1 && tags.bits == 16 && tags.photometric == PHOTOMETRIC_MINISBLACK,
            depth + prefix + suffix + " must be a 16-bit coordinate map");
      } else if (compact) {
        ok &= expect(
            tags.samples == 1 && tags.bits == 8 && tags.photometric == PHOTOMETRIC_MINISBLACK,
            depth + prefix + suffix + " must hold one 8-bit coverage sample a pixel");
      } else {
        ok &= expect(
            tags.samples == 4 && tags.bits == bits && tags.photometric == PHOTOMETRIC_RGB &&
                tags.extra == EXTRASAMPLE_UNASSALPHA,
            depth + prefix + suffix + " must be the camera's RGBA remap");
      }
    }
    const cv::Mat x = cv::imread((directory / (prefix + "_x.tif")).string(), cv::IMREAD_UNCHANGED);
    const cv::Mat y = cv::imread((directory / (prefix + "_y.tif")).string(), cv::IMREAD_UNCHANGED);
    ok &= expect(
        x.type() == CV_16UC1 && x.size() == map.x.size() && cv::norm(x, map.x, cv::NORM_INF) == 0 &&
            cv::norm(y, map.y, cv::NORM_INF) == 0,
        depth + "the coordinate TIFFs must hold the maps");
    const cv::Mat remap = cv::imread((directory / (prefix + ".tif")).string(), cv::IMREAD_UNCHANGED);
    if (compact) {
      // 255 where the camera has a source pixel, 0 elsewhere.
      ok &= expect(
          remap.type() == CV_8UC1 && remap.size() == map.x.size() &&
              cv::countNonZero(remap != ((map.x != kUnmapped) & 255)) == 0 && cv::countNonZero(remap) > 0 &&
              cv::countNonZero(remap) < static_cast<int>(remap.total()),
          depth + "the placement file must hold the camera's coverage");
      continue;
    }
    // The RGBA remap is the still through those maps, nearest neighbour, with alpha as coverage.
    int wrong = remap.type() == CV_MAKETYPE(cv::DataType<T>::depth, 4) && remap.size() == map.x.size() ? 0 : 1;
    for (int row = 0; row < remap.rows && wrong == 0; ++row) {
      for (int column = 0; column < remap.cols; ++column) {
        const auto& pixel = remap.at<cv::Vec<T, 4>>(row, column);
        if (map.x.at<uint16_t>(row, column) == kUnmapped) {
          wrong += pixel != cv::Vec<T, 4>(0, 0, 0, 0);
          continue;
        }
        const auto& source = stills[static_cast<size_t>(camera)].template at<cv::Vec<T, 3>>(
            map.y.at<uint16_t>(row, column), map.x.at<uint16_t>(row, column));
        wrong += pixel != cv::Vec<T, 4>(source[0], source[1], source[2], std::numeric_limits<T>::max());
      }
    }
    ok &= expect(wrong == 0, depth + "the RGBA remap must be the still copied through its maps");
  }
  const cv::Mat labels = cv::imread((directory / "seam_file.png").string(), cv::IMREAD_UNCHANGED);
  ok &= expect(
      labels.type() == CV_8UC1 && labels.size() == seam->labels.size() &&
          cv::norm(labels, seam->labels, cv::NORM_INF) == 0,
      depth + "seam_file.png must decode to the labels as 8-bit grey");
  int seam_bits = 0, seam_colour = -1;
  ok &= expect(
      png_depth_and_colour(directory / "seam_file.png", &seam_bits, &seam_colour) && seam_colour == 0 &&
          seam_bits == (compact ? 1 : 8),
      depth + "seam_file.png must be a grey PNG of " + (compact ? "one bit" : "eight bits") + " a pixel");
  TiffTags tags;
  ok &= expect(
      read_tags(directory / "panorama.tif", &tags) && tags.x == maps->canvas.x && tags.y == maps->canvas.y &&
          tags.samples == 4 && tags.bits == bits && tags.compression == COMPRESSION_NONE &&
          tags.extra == EXTRASAMPLE_UNASSALPHA && tags.largest_strip <= 8ULL * 1024 * 1024,
      depth + "panorama.tif must be uncompressed RGBA placed at the canvas, in strips a row reader can hold");
  cv::Mat published = cv::imread((directory / "panorama.tif").string(), cv::IMREAD_UNCHANGED), expected;
  cv::cvtColor(*panorama, expected, cv::COLOR_RGBA2BGRA);
  ok &= expect(
      published.type() == expected.type() && published.size() == expected.size() &&
          cv::norm(published, expected, cv::NORM_INF) == 0,
      depth + "panorama.tif must be the composed panorama");

  // The scoreboard selector shows s.png and saves corners in its coordinates,
  // which the play cropper samples out of the stitched canvas. It is published
  // here, from this render's own maps and seam, so that those are the same
  // picture; a canvas captured from a running graph need not be.
  cv::Mat canvas = cv::imread((directory / "s.png").string(), cv::IMREAD_UNCHANGED), canvas_expected;
  cv::Mat narrowed = *panorama;
  if (bits != 8)
    panorama->convertTo(narrowed, CV_8UC4, 1.0 / 257.0);
  cv::cvtColor(narrowed, canvas_expected, cv::COLOR_RGBA2BGR);
  ok &= expect(
      canvas.type() == CV_8UC3 && canvas.size() == maps->canvas.size(),
      depth + "s.png must be an 8-bit BGR picture of the whole canvas");
  ok &= expect(
      canvas.size() == canvas_expected.size() && canvas.type() == canvas_expected.type() &&
          cv::norm(canvas, canvas_expected, cv::NORM_INF) == 0,
      depth + "s.png must be the composed panorama, so selected corners land where the cropper samples");

  // The validators calibration runs on a staged render leave these files alone.
  const auto before_maps = read_bytes(directory / "mapping_0000_x.tif");
  const auto before_seam = read_bytes(directory / "seam_file.png");
  ok &= expect(
      stitching::HuginProject::NormalizeNonaCoordinateMaps(directory).ok() &&
          read_bytes(directory / "mapping_0000_x.tif") == before_maps,
      depth + "the coordinate maps must already match their placement rectangles");
  ok &= expect(
      stitching::HuginProject::ValidateAndNormalizeSeam(
          directory / "seam_file.png", maps->canvas.width, maps->canvas.height)
              .ok() &&
          read_bytes(directory / "seam_file.png") == before_seam,
      depth + "the seam must already be a valid full-canvas seam");

  // The live stitcher's loader.
  hm::pano::ControlMasks masks(directory.string());
  ok &= expect(masks.is_valid(), depth + "the live stitcher must load the artifacts");
  if (masks.is_valid()) {
    ok &= expect(
        masks.canvas_width() == static_cast<size_t>(maps->canvas.width) &&
            masks.canvas_height() == static_cast<size_t>(maps->canvas.height) &&
            masks.positions[0].xpos == maps->cameras[0].rectangle.x - maps->canvas.x &&
            masks.positions[1].xpos == maps->cameras[1].rectangle.x - maps->canvas.x &&
            masks.positions[0].ypos == maps->cameras[0].rectangle.y - maps->canvas.y &&
            masks.positions[1].ypos == maps->cameras[1].rectangle.y - maps->canvas.y,
        depth + "the live stitcher must place the cameras on the same canvas");
    ok &= expect(
        cv::norm(masks.img1_col, maps->cameras[0].x, cv::NORM_INF) == 0 &&
            cv::norm(masks.img1_row, maps->cameras[0].y, cv::NORM_INF) == 0 &&
            cv::norm(masks.img2_col, maps->cameras[1].x, cv::NORM_INF) == 0 &&
            cv::norm(masks.img2_row, maps->cameras[1].y, cv::NORM_INF) == 0,
        depth + "the live stitcher must read the same maps");
    // It gives camera 0 the seam's smaller value.
    ok &= expect(
        cv::countNonZero((masks.whole_seam_mask_image == 1) != (seam->labels == 0)) == 0,
        depth + "the live stitcher must assign the same pixels to camera 0");
  }

  // The same inputs give the same bytes.
  const fs::path again = staged_scene<T>(root, "artifacts-again-" + form + "-" + std::to_string(bits));
  ok &= expect(stitching::RenderPanoramaArtifacts(again, options).ok(), depth + "a second render must succeed");
  for (const char* name : kOutputs)
    ok &= expect(
        read_bytes(directory / name) == read_bytes(again / name) && !read_bytes(again / name).empty(),
        depth + std::string(name) + " must be reproducible byte for byte");
  ok &= expect(
      seam_written_last(directory) && seam_written_last(again),
      depth + "the seam must be written after the six mapping files");
  *load_bytes = 0;
  // Neither of the two pictures is loaded by a stitcher: panorama.tif is the
  // visual check of a calibration and s.png is the scoreboard selector's
  // canvas. Both forms publish the same s.png, so counting it here would only
  // dilute the ratio this measures.
  for (const char* name : kOutputs)
    if (std::string(name) != "panorama.tif" && std::string(name) != "s.png")
      *load_bytes += fs::file_size(directory / name);
  return ok;
}

// Both forms of the same scene: every reader above takes either, and what the stitcher loads of
// the compact one is a fraction of the classic one's bytes.
template <typename T>
bool artifact_form_tests(const fs::path& root) {
  uint64_t compact = 0, classic = 0;
  bool ok = artifact_tests<T>(root, stitching::PanoramaArtifactFormat::kCompact, &compact);
  ok &= artifact_tests<T>(root, stitching::PanoramaArtifactFormat::kClassic, &classic);
  ok &= expect(
      compact > 0 && compact * 20 < classic,
      "the compact form's seven load files must be under a twentieth of the classic form's: " +
          std::to_string(compact) + " against " + std::to_string(classic) + " bytes");
  return ok;
}

// HM_STITCH_ARTIFACT_FORMAT chooses the form of a render that was not given one.
bool artifact_format_environment_tests(const fs::path& root) {
  bool ok = true;
  const auto chosen = [](const char* value) {
    if (value == nullptr)
      ::unsetenv("HM_STITCH_ARTIFACT_FORMAT");
    else
      ::setenv("HM_STITCH_ARTIFACT_FORMAT", value, 1);
    return stitching::PanoramaArtifactFormatFromEnvironment();
  };
  for (const char* value : {static_cast<const char*>(nullptr), "", "compact"}) {
    const auto format = chosen(value);
    ok &= expect(
        format.ok() && *format == stitching::PanoramaArtifactFormat::kCompact,
        "the compact form must be the default and have a name");
  }
  const auto classic = chosen("classic");
  ok &= expect(
      classic.ok() && *classic == stitching::PanoramaArtifactFormat::kClassic,
      "\"classic\" must select the classic form");
  stitching::PanoramaArtifactOptions options;
  options.transform = transform_of(scene);
  // The environment decides for a render that names no form...
  fs::path directory = staged_scene<uint8_t>(root, "format-environment-classic");
  TiffTags tags;
  ok &= expect(
      stitching::RenderPanoramaArtifacts(directory, options).ok() && read_tags(directory / "mapping_0000.tif", &tags) &&
          tags.samples == 4 && tags.compression == COMPRESSION_NONE,
      "HM_STITCH_ARTIFACT_FORMAT=classic must make a render write the classic form");
  // ...and not for one that does.
  directory = staged_scene<uint8_t>(root, "format-environment-overridden");
  options.format = stitching::PanoramaArtifactFormat::kCompact;
  ok &= expect(
      stitching::RenderPanoramaArtifacts(directory, options).ok() && read_tags(directory / "mapping_0000.tif", &tags) &&
          tags.samples == 1,
      "a render given a form must not ask the environment");
  options.format.reset();
  for (const char* value : {"Classic", "small", "0"}) {
    const auto format = chosen(value);
    ok &= expect(
        absl::IsInvalidArgument(format.status()) &&
            format.status().message().find("HM_STITCH_ARTIFACT_FORMAT") != std::string::npos,
        std::string("an unknown form must be an error: ") + value);
    directory = staged_scene<uint8_t>(root, std::string("format-environment-invalid-") + value);
    const absl::Status status = stitching::RenderPanoramaArtifacts(directory, options);
    ok &= expect(
        absl::IsInvalidArgument(status) && no_outputs(directory),
        "a render under an unknown form must fail without writing or declining");
  }
  ::unsetenv("HM_STITCH_ARTIFACT_FORMAT");
  return ok;
}

bool artifact_failure_tests(const fs::path& root) {
  bool ok = true;
  stitching::PanoramaArtifactOptions options;
  options.transform = transform_of(scene);

  // A declined project leaves nothing for the caller to mistake for a render.
  fs::path directory = staged_scene<uint8_t>(root, "declined");
  stitching::PanoramaArtifactOptions creased;
  creased.transform = transform_of([](int camera, const cv::Point& panorama) {
    cv::Point2d value = scene(camera, panorama);
    value.y += 0.2 * std::abs(panorama.y - 500.2);
    return value;
  });
  ok &= expect(
      declined(stitching::RenderPanoramaArtifacts(directory, creased), "not smooth enough") && no_outputs(directory),
      "a declined render must leave no artifact");

  // Cancelled at any point, it leaves nothing either. The first limits stop it while the maps are
  // interpolated; the later ones are raised until a render gets through, so they stop it among the
  // writers too.
  int limit = 0;
  for (bool finished = false; !finished && limit < 5000;) {
    directory = staged_scene<uint8_t>(root, "cancelled-" + std::to_string(limit));
    std::atomic<int> polls{0};
    stitching::PanoramaArtifactOptions cancelled = options;
    cancelled.is_cancelled = [&] { return ++polls > limit; };
    const absl::Status status = stitching::RenderPanoramaArtifacts(directory, cancelled);
    finished = status.ok();
    ok &= expect(
        finished || (absl::IsCancelled(status) && no_outputs(directory)),
        "a render cancelled after " + std::to_string(limit) + " polls must leave no artifact: " + status.ToString());
    limit = limit < 3 ? 3 : limit < 40 ? 40 : limit < 400 ? 400 : limit + 45;
  }
  ok &= expect(limit > 445 && limit < 5000, "raising the limit must reach the writers and then a whole render");
  // Cancelled once a given file exists: the first one written, the seam that follows the mapping
  // files, and the panorama. Each time there are files to remove.
  for (const char* written : {"mapping_0000_x.tif", "seam_file.png", "panorama.tif"}) {
    directory = staged_scene<uint8_t>(root, std::string("cancelled-with-") + written);
    stitching::PanoramaArtifactOptions cancelled = options;
    bool existed = false;
    std::mutex mutex;
    cancelled.is_cancelled = [&] {
      if (!fs::exists(directory / written))
        return false;
      std::lock_guard<std::mutex> lock(mutex);
      existed = true;
      return true;
    };
    const absl::Status status = stitching::RenderPanoramaArtifacts(directory, cancelled);
    ok &= expect(
        absl::IsCancelled(status) && existed && no_outputs(directory),
        std::string("a render cancelled once ") + written + " exists must remove what it wrote: " + status.ToString());
  }
  // A still that fails to decode is found after the first writers have started.
  directory = staged_scene<uint8_t>(root, "truncated-still");
  fs::resize_file(directory / "right.png", 33);
  ok &= expect(
      declined(stitching::RenderPanoramaArtifacts(directory, options), "cannot be decoded") && no_outputs(directory),
      "a still with a header and no pixels must be declined and leave no artifact");
  // So is a seam that would follow an image edge: it is found from the stills.
  directory = staged_scene<uint8_t>(root, "turned");
  stitching::PanoramaArtifactOptions turned;
  turned.transform = transform_of(turned_scene);
  ok &= expect(
      declined(stitching::RenderPanoramaArtifacts(directory, turned), "image edge") && no_outputs(directory),
      "a layout whose seam would follow an image edge must be declined and leave no artifact");

  const auto render = [&](const std::string& name, const std::string& project) {
    return stitching::RenderPanoramaArtifacts(staged_scene<uint8_t>(root, name, project), options);
  };
  ok &= expect(declined(render("masked", scene_project("k i0 t0 p\"10 10 50 10 50 50\"\n")), "masks"), "masks");
  ok &= expect(
      declined(
          render(
              "cropped-source",
              "p f2 w3400 h1100 v200 S64,3264,32,1032\ni w1700 h1100 f3 v70 S10,1690,10,1090 n\"left.png\"\n"
              "i w1650 h1080 f0 v70 n\"right.png\"\n"),
          "crops a source image"),
      "a cropped source image must be declined");
  ok &= expect(
      declined(render("three", scene_project("i w1650 h1080 f0 v70 n\"third.png\"\n")), "two images"),
      "a third image must be declined");
  ok &= expect(
      declined(
          render(
              "wrong-size",
              "p f2 w3400 h1100 v200 S64,3264,32,1032\ni w1700 h1100 f0 v70 n\"left.png\"\n"
              "i w1600 h1080 f0 v70 n\"right.png\"\n"),
          "not the size"),
      "a still that is not its project line's size must be declined");
  ok &= expect(
      declined(
          render(
              "outside",
              "p f2 w3000 h1100 v200 S64,3264,32,1032\ni w1700 h1100 f0 v70 n\"left.png\"\n"
              "i w1650 h1080 f0 v70 n\"right.png\"\n"),
          "outside its canvas"),
      "a crop outside the canvas must be declined");
  directory = staged_scene<uint8_t>(root, "no-still");
  fs::remove(directory / "right.png");
  ok &= expect(
      declined(stitching::RenderPanoramaArtifacts(directory, options), "right.png") && no_outputs(directory),
      "a missing still must be declined");

  // Quoted values keep their spaces and their letters.
  const auto geometry = stitching::ReadPanoramaGeometry(
      "p f19 w22641 h14874 v234  k0 E10.2668 R0 S5836,17886,7203,10462 P\"100 0 0\" n\"TIFF_m c:LZW r:CROP w9 h9 S1,2,3,4\"\n"
      "i w7680 h4320 f3 v125.1 Ra0 n\"left w1 h1.png\"\ni w7680 h4320 f3 v=0 n\"right.png\"\n");
  ok &= expect(
      geometry.ok() && geometry->crop == cv::Rect(5836, 7203, 12050, 3259) &&
          geometry->sources[0] == cv::Size(7680, 4320) && geometry->sources[1] == cv::Size(7680, 4320),
      "the panorama line's crop and the image sizes must be read past quoted values");
  const auto uncropped =
      stitching::ReadPanoramaGeometry("p f2 w3000 h1500 v360\ni w640 h480 f0 v50 n\"a\"\ni w640 h480 f0 v50 n\"b\"\n");
  ok &= expect(
      uncropped.ok() && uncropped->crop == cv::Rect(0, 0, 3000, 1500), "a project without a crop uses its canvas");
  // The reference rig's leveled automatic canvas, 341 megapixels: its size is no reason to decline.
  const auto leveled = stitching::ReadPanoramaGeometry(
      "p f19 w22422 h15220 v233  k0 E10.2793 R0 P\"100 0 0\" n\"TIFF_m c:LZW r:CROP\"\n"
      "i w7680 h4320 f3 v125.1 n\"left.png\"\ni w7680 h4320 f3 v=0 n\"right.png\"\n");
  ok &= expect(
      leveled.ok() && leveled->crop == cv::Rect(0, 0, 22422, 15220),
      "a canvas larger than an image may be must still be read: " + leveled.status().ToString());

  // What would be published is bounded instead. Two strips side by side make a canvas 79000 pixels
  // wide, which no validator or loader accepts, and nothing is written for it.
  directory = root / "too-wide";
  fs::create_directories(directory);
  std::ofstream(directory / "autooptimiser_out.pto")
      << "p f2 w80000 h100 v360\ni w40000 h100 f0 v50 n\"left.png\"\ni w40000 h100 f0 v50 n\"right.png\"\n";
  for (const char* name : {"left.png", "right.png"})
    cv::imwrite((directory / name).string(), cv::Mat(100, 40000, CV_8UC3, cv::Scalar(90, 100, 110)));
  stitching::PanoramaArtifactOptions strips;
  strips.transform = transform_of([](int camera, const cv::Point& panorama) {
    return cv::Point2d(panorama.x - 10.0 - 39000.0 * camera, panorama.y);
  });
  ok &= expect(
      declined(stitching::RenderPanoramaArtifacts(directory, strips), "artifact size limits") && no_outputs(directory),
      "a canvas wider than an artifact may be must be declined and leave no artifact");
  // A crop at the far end of a canvas as wide as an int: the grid's padding would overflow.
  ok &= expect(
      declined(
          stitching::ReadPanoramaGeometry(
              "p f2 w2147483647 h10 v360 S2147483000,2147483647,0,10\ni w640 h480 f0 v50 n\"a\"\n"
              "i w640 h480 f0 v50 n\"b\"\n")
              .status(),
          "too large for integer panorama coordinates"),
      "a canvas the grid cannot address must be declined");
  return ok;
}

// One still of each kind a calibration frame reader returns, with every sample value among its
// pixels and, for the kind with an alpha channel, every alpha beside the colours.
cv::Mat frame_of_every_value(const cv::Size& size, int type, int camera) {
  cv::Mat frame(size, type);
  for (int y = 0; y < frame.rows; ++y) {
    for (int x = 0; x < frame.cols; ++x) {
      const uint32_t n = static_cast<uint32_t>(y) * static_cast<uint32_t>(frame.cols) + static_cast<uint32_t>(x) +
          7919u * static_cast<uint32_t>(camera);
      if (type == CV_16UC3)
        frame.at<cv::Vec3w>(y, x) =
            cv::Vec3w(static_cast<uint16_t>(n), static_cast<uint16_t>(~n), static_cast<uint16_t>(n * 257u));
      else if (type == CV_8UC4)
        frame.at<cv::Vec4b>(y, x) = cv::Vec4b(
            static_cast<uint8_t>(n),
            static_cast<uint8_t>(n >> 8),
            static_cast<uint8_t>(x * 7 + y * 3),
            static_cast<uint8_t>(x + y));
      else
        frame.at<cv::Vec3b>(y, x) =
            cv::Vec3b(static_cast<uint8_t>(n), static_cast<uint8_t>(n >> 8), static_cast<uint8_t>(x * 7 + y * 3));
    }
  }
  return frame;
}

// A caller that holds the stills hands them to the render, which then opens no still file. What
// it writes is what it writes from the PNGs cv::imwrite makes of those images, byte for byte: the
// same channel order and depth, and an alpha channel dropped as the decoder drops it.
bool handed_stills_tests(const fs::path& root) {
  bool ok = true;
  stitching::PanoramaArtifactOptions options;
  options.transform = transform_of(scene);
  const auto stage = [&](const std::string& name) {
    const fs::path directory = root / name;
    fs::create_directories(directory);
    std::ofstream(directory / "autooptimiser_out.pto") << scene_project();
    return directory;
  };
  const auto same_outputs = [&](const fs::path& first, const fs::path& second) {
    bool same = true;
    for (const char* name : kOutputs) {
      const auto bytes = read_bytes(first / name);
      same = same && !bytes.empty() && bytes == read_bytes(second / name);
    }
    return same;
  };
  struct Kind {
    const char* name;
    int type;
  };
  for (const Kind& kind : {Kind{"16-bit BGR", CV_16UC3}, Kind{"8-bit BGRA", CV_8UC4}, Kind{"8-bit BGR", CV_8UC3}}) {
    const std::string label = std::string(kind.name) + ": ";
    const std::array<cv::Mat, 2> frames{
        frame_of_every_value(kSources[0], kind.type, 0), frame_of_every_value(kSources[1], kind.type, 1)};
    const fs::path from_files = stage(std::string("from-files-") + std::to_string(kind.type));
    ok &= expect(
        cv::imwrite((from_files / "left.png").string(), frames[0]) &&
            cv::imwrite((from_files / "right.png").string(), frames[1]),
        label + "the stills must be written");
    const absl::Status decoded = stitching::RenderPanoramaArtifacts(from_files, options);
    ok &= expect(decoded.ok(), label + "the render from the files must succeed: " + decoded.ToString());

    // No still file at all: a handed still is not looked for.
    const fs::path handed = stage(std::string("handed-") + std::to_string(kind.type));
    stitching::PanoramaArtifactOptions with_frames = options;
    with_frames.stills = frames;
    const absl::Status rendered = stitching::RenderPanoramaArtifacts(handed, with_frames);
    ok &= expect(rendered.ok(), label + "the render from handed stills must succeed: " + rendered.ToString());
    ok &= expect(
        decoded.ok() && rendered.ok() && same_outputs(from_files, handed),
        label + "handed stills must render the bytes their PNGs render");
    ok &= expect(seam_written_last(handed), label + "the seam must be written after the six mapping files");

    // One still handed and the other decoded, each way round. The file of the handed one holds
    // other pixels, which a render that decoded it would show.
    for (size_t held = 0; held < 2; ++held) {
      const fs::path mixed = stage("mixed-" + std::to_string(kind.type) + "-" + std::to_string(held));
      const char* const names[] = {"left.png", "right.png"};
      ok &= expect(
          cv::imwrite((mixed / names[1 - held]).string(), frames[1 - held]) &&
              cv::imwrite((mixed / names[held]).string(), cv::Mat(kSources[held], kind.type, cv::Scalar::all(7))),
          label + "the mixed stills must be written");
      stitching::PanoramaArtifactOptions one = options;
      one.stills[held] = frames[held];
      ok &= expect(
          stitching::RenderPanoramaArtifacts(mixed, one).ok() && same_outputs(from_files, mixed),
          label + "a handed still must be used instead of its file, beside a still that is decoded");
    }
  }

  // What is handed over is checked as a file's header is.
  const std::array<cv::Mat, 2> frames{
      frame_of_every_value(kSources[0], CV_8UC3, 0), frame_of_every_value(kSources[1], CV_8UC3, 1)};
  const auto render_with = [&](const std::string& name, const cv::Mat& left, const cv::Mat& right) {
    const fs::path directory = stage(name);
    stitching::PanoramaArtifactOptions with = options;
    with.stills = {left, right};
    const absl::Status status = stitching::RenderPanoramaArtifacts(directory, with);
    return no_outputs(directory) ? status : absl::InternalError("a declined render left artifacts");
  };
  ok &= expect(
      declined(render_with("handed-grey", cv::Mat(kSources[0], CV_8UC1, cv::Scalar(9)), frames[1]), "no still is"),
      "a handed image no still is encoded from must be declined");
  ok &= expect(
      declined(
          render_with("handed-four-16", cv::Mat(kSources[0], CV_16UC4, cv::Scalar::all(9)), frames[1]), "no still"),
      "a handed 16-bit image with an alpha channel must be declined");
  ok &= expect(
      declined(render_with("handed-small", frames[0](cv::Rect(0, 0, 1600, 1000)).clone(), frames[1]), "not the size"),
      "a handed still that is not its project line's size must be declined");
  ok &= expect(
      declined(
          render_with("handed-depths", frames[0], frame_of_every_value(kSources[1], CV_16UC3, 1)),
          "not both 8-bit or both 16-bit"),
      "handed stills of two depths must be declined");
  return ok;
}

bool write_script(const fs::path& path, const std::string& body) {
  std::ofstream(path) << "#!/bin/sh\n" << body;
  return ::chmod(path.c_str(), 0700) == 0;
}

// Whether a process has ended: it is gone, or it is a zombie that only waits to be reaped.
bool process_ended(pid_t pid) {
  if (::kill(pid, 0) != 0)
    return errno == ESRCH;
  std::ifstream status("/proc/" + std::to_string(pid) + "/stat");
  const std::string text((std::istreambuf_iterator<char>(status)), {});
  const size_t name_end = text.rfind(')');
  return name_end != std::string::npos && name_end + 2 < text.size() && text[name_end + 2] == 'Z';
}

bool pano_trafo_tests(const fs::path& root) {
  bool ok = true;
  const fs::path project = root / "project.pto";
  std::ofstream(project) << scene_project();
  // pano_trafo -r PROJECT CAMERA: one "x y" pair a line in, one out, six decimals.
  const fs::path tool = root / "pano_trafo";
  ok &= expect(
      write_script(
          tool,
          "test \"$1\" = -r && test -f \"$2\" || exit 9\n"
          "LC_ALL=C awk -v camera=\"$3\" '{ printf \"%.6f %.6f\\n\", 0.5 * $1 + 10 * camera + 0.25, 2 * $2 - 7.125 }'\n"),
      "a fake pano_trafo must be written");
  const std::vector<cv::Point> points{{0, 0}, {-16, 40}, {1001, 7}, {22640, 14873}};
  for (int camera = 0; camera < 2; ++camera) {
    std::vector<cv::Point2d> source;
    const absl::Status status = stitching::PanoTrafoTransform(tool.string(), project)(camera, points, &source);
    bool same = status.ok() && source.size() == points.size();
    for (size_t index = 0; same && index < points.size(); ++index)
      same = source[index] == cv::Point2d(0.5 * points[index].x + 10 * camera + 0.25, 2 * points[index].y - 7.125);
    ok &= expect(same, "pano_trafo must be given each point and camera, and its output read back in order");
  }
  // Many more points than a pipe holds.
  std::vector<cv::Point> many;
  for (int index = 0; index < 200000; ++index)
    many.emplace_back(index % 4000, index / 4000);
  std::vector<cv::Point2d> source;
  ok &= expect(
      stitching::PanoTrafoTransform(tool.string(), project)(1, many, &source).ok() && source.size() == many.size() &&
          source.back() == cv::Point2d(0.5 * many.back().x + 10.25, 2 * many.back().y - 7.125),
      "two hundred thousand points must pass through pano_trafo");

  // What Hugin prints for rays it cannot transform.
  const fs::path special = root / "pano_trafo-special";
  write_script(special, "cat > /dev/null\nprintf '%s\\n' '-nan -nan' 'inf 3.5' '-1.000000 -1.000000' 'nan 2'\n");
  source.clear();
  const absl::Status parsed =
      stitching::PanoTrafoTransform(special.string(), project)(0, {{0, 0}, {1, 0}, {2, 0}, {3, 0}}, &source);
  ok &= expect(
      parsed.ok() && source.size() == 4 && std::isnan(source[0].x) && std::isinf(source[1].x) &&
          source[2] == cv::Point2d(-1.0, -1.0) && std::isnan(source[3].x) && source[3].y == 2.0,
      "nan, inf and the failure marker must be read as values: " + parsed.ToString());

  const fs::path failing = root / "pano_trafo-failing";
  write_script(
      failing,
      "cat > /dev/null\necho 'cannot read project' >&2\necho 'and a second line' >&2\n"
      "head -c 3000 /dev/zero | tr '\\0' x >&2\nexit 3\n");
  absl::Status status = stitching::PanoTrafoTransform(failing.string(), project)(0, points, &source);
  ok &= expect(
      !status.ok() && !absl::IsCancelled(status) && status.message().find("cannot read project") != std::string::npos,
      "a failing pano_trafo must report what it printed");
  ok &= expect(
      status.message().find("second line") == std::string::npos && status.message().find('\n') == std::string::npos &&
          status.message().size() < 400,
      "what a failing pano_trafo printed must be quoted as one short line");
  const fs::path verbose = root / "pano_trafo-verbose";
  write_script(verbose, "cat > /dev/null\nhead -c 3000 /dev/zero | tr '\\0' x >&2\nexit 3\n");
  status = stitching::PanoTrafoTransform(verbose.string(), project)(0, points, &source);
  ok &= expect(
      !status.ok() && status.message().find("xxx...") != std::string::npos && status.message().size() < 400,
      "one long line from a failing pano_trafo must be cut short");
  const fs::path garbage = root / "pano_trafo-garbage";
  write_script(garbage, "cat > /dev/null\necho 'usage: pano_trafo'\n");
  status = stitching::PanoTrafoTransform(garbage.string(), project)(0, points, &source);
  ok &= expect(!status.ok(), "output that is not coordinates must be an error");
  status = stitching::PanoTrafoTransform((root / "missing-pano_trafo").string(), project)(0, points, &source);
  ok &= expect(!status.ok() && !absl::IsCancelled(status), "a missing pano_trafo must be an error");

  // A tool that never finishes is stopped with its children when the render is cancelled. The
  // child here outlives a signal sent to the tool alone, so it has to be looked at by itself.
  const fs::path slow = root / "pano_trafo-slow";
  const fs::path started = root / "slow.started";
  const fs::path child = root / "slow.child";
  write_script(slow, "sleep 30 &\necho $! > '" + child.string() + "'\ntouch '" + started.string() + "'\nwait\n");
  const auto begin = std::chrono::steady_clock::now();
  status =
      stitching::PanoTrafoTransform(slow.string(), project, [&] { return fs::exists(started); })(0, points, &source);
  const auto elapsed = std::chrono::steady_clock::now() - begin;
  ok &= expect(
      absl::IsCancelled(status) && elapsed < std::chrono::seconds(10),
      "a cancelled pano_trafo must stop promptly: " + status.ToString());
  pid_t child_pid = 0;
  std::ifstream(child) >> child_pid;
  bool stopped = false;
  for (int attempt = 0; child_pid > 0 && !stopped && attempt < 250; ++attempt) {
    stopped = process_ended(child_pid);
    if (!stopped)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ok &= expect(stopped, "a cancelled pano_trafo's own children must be stopped with it");
  if (child_pid > 0 && !stopped)
    ::kill(child_pid, SIGKILL);

  // Through the tool, a whole render: geometry no fake could get wrong by sharing code with it.
  const fs::path scene_tool = root / "pano_trafo-scene";
  write_script(
      scene_tool,
      "LC_ALL=C awk -v camera=\"$3\" '{ x = $1 - 64; y = $2 - 32;\n"
      "  if (camera == 0) printf \"%.6f %.6f\\n\", 0.6180339887 * x + 40 * sin(y / 700) - 12.3, "
      "1.0712345 * y + 25 * sin(x / 900) - 20.7;\n"
      "  else printf \"%.6f %.6f\\n\", 0.6180339887 * (x - 1300) + 30 * cos(y / 650) - 33.1, "
      "1.0712345 * y - 22 * sin(x / 800) + 5.2 }'\n");
  const fs::path directory = staged_scene<uint8_t>(root, "through-tool");
  stitching::PanoramaArtifactOptions options;
  options.transform = stitching::PanoTrafoTransform(scene_tool.string(), directory / "autooptimiser_out.pto");
  ok &= expect(
      stitching::RenderPanoramaArtifacts(directory, options).ok() && seam_written_last(directory),
      "a render through pano_trafo must succeed, with its seam written last");
  const auto maps = stitching::ComputePanoramaMaps(scene_geometry(), transform_of(scene));
  if (maps.ok()) {
    const cv::Mat x = cv::imread((directory / "mapping_0001_x.tif").string(), cv::IMREAD_UNCHANGED);
    // Six printed decimals can move a coordinate across a half pixel.
    ok &= expect(
        x.size() == maps->cameras[1].x.size() && cv::countNonZero(x != maps->cameras[1].x) <= 8,
        "a render through pano_trafo must give the maps of the transform it prints");
  }
  return ok;
}

bool run_tool(const std::vector<std::string>& command, const fs::path& directory) {
  std::string line = "cd '" + directory.string() + "' && LC_ALL=C";
  for (const std::string& argument : command)
    line += " '" + argument + "'";
  return std::system((line + " > tool.log 2>&1").c_str()) == 0;
}

// Against the real tools, when they are installed: a fisheye pair on an equirectangular canvas
// large enough for a three-pixel grid.
bool hugin_comparison(const fs::path& root) {
  const auto pano_trafo = stitching::HuginProject::ResolveExecutable("HM_PANO_TRAFO", "pano_trafo");
  const auto nona = stitching::HuginProject::ResolveExecutable("HM_NONA", "nona");
  if (!pano_trafo.ok() || !nona.ok()) {
    std::cout << "SKIP: comparison with nona (Hugin tools are not installed)\n";
    return true;
  }
  bool ok = true;
  const std::string project =
      "# hugin project file\n#hugin_ptoversion 2\n"
      "p f2 w2400 h800 v150  k0 E0 R0 n\"TIFF_m c:LZW r:CROP\"\nm i0\n"
      "i w1280 h960 f3 v95 Ra0 Rb0 Rc0 Rd0 Re0 Eev0 Er1 Eb1 r1.5 p-2 y-24 TrX0 TrY0 TrZ0 Tpy0 Tpp0 j0 "
      "a0.004 b-0.03 c0.01 d0 e0 g0 t0 Va1 Vb0 Vc0 Vd0 Vx0 Vy0  Vm5 n\"left.png\"\n"
      "i w1280 h960 f3 v95 Ra0 Rb0 Rc0 Rd0 Re0 Eev0 Er1 Eb1 r-2 p1 y25 TrX0 TrY0 TrZ0 Tpy0 Tpp0 j0 "
      "a0.004 b-0.03 c0.01 d0 e0 g0 t0 Va1 Vb0 Vc0 Vd0 Vx0 Vy0  Vm5 n\"right.png\"\nv\n";
  std::array<fs::path, 2> directories{root / "hugin-reference", root / "hugin-native"};
  for (const fs::path& directory : directories) {
    fs::create_directories(directory);
    std::ofstream(directory / "autooptimiser_out.pto") << project;
    for (const char* name : {"left.png", "right.png"}) {
      cv::Mat still(960, 1280, CV_8UC3);
      for (int y = 0; y < still.rows; ++y)
        for (int x = 0; x < still.cols; ++x)
          still.at<cv::Vec3b>(y, x) = cv::Vec3b(
              static_cast<uint8_t>(x / 6),
              static_cast<uint8_t>(y / 4),
              static_cast<uint8_t>(name[0] == 'l' ? 90 : 150));
      cv::imwrite((directory / name).string(), still);
    }
  }
  if (!expect(
          run_tool(
              {*nona, "-m", "TIFF_m", "-z", "NONE", "--bigtiff", "-c", "-o", "mapping_", "autooptimiser_out.pto"},
              directories[0]) &&
              stitching::HuginProject::NormalizeNonaCoordinateMaps(directories[0]).ok(),
          "nona must render the comparison project"))
    return false;
  stitching::PanoramaArtifactOptions options;
  options.transform = stitching::PanoTrafoTransform(*pano_trafo, directories[1] / "autooptimiser_out.pto");
  const absl::Status rendered = stitching::RenderPanoramaArtifacts(directories[1], options);
  if (!expect(rendered.ok(), "the native renderer must render the comparison project: " + rendered.ToString()))
    return false;
  ok &= expect(seam_written_last(directories[1]), "the comparison project's seam must be written last");
  for (int camera = 0; camera < 2; ++camera) {
    const std::string prefix = "mapping_000" + std::to_string(camera);
    std::array<cv::Mat, 2> x, y;
    std::array<cv::Point, 2> origin;
    for (size_t side = 0; side < 2; ++side) {
      TiffTags tags;
      ok &= expect(read_tags(directories[side] / (prefix + ".tif"), &tags), "placement of " + prefix);
      origin[side] = cv::Point(cvRound(tags.x), cvRound(tags.y));
      x[side] = cv::imread((directories[side] / (prefix + "_x.tif")).string(), cv::IMREAD_UNCHANGED);
      y[side] = cv::imread((directories[side] / (prefix + "_y.tif")).string(), cv::IMREAD_UNCHANGED);
    }
    // nona places a camera by its own estimate of the image's outline. That rectangle can hold
    // columns no pixel maps, and it can leave out pixels the transform puts inside the source
    // image, which the tight rectangle keeps. Coverage is therefore compared where nona has a
    // rectangle; a pixel mapped outside it is one nona cut off.
    const cv::Rect reference(origin[0], x[0].size()), native(origin[1], x[1].size());
    const cv::Rect all = reference | native;
    int differing = 0, largest = 0, coverage = 0, mapped = 0, cut_off = 0;
    const auto value = [&](const cv::Mat& map, const cv::Rect& rectangle, int px, int py) {
      return rectangle.contains(cv::Point(px, py)) ? map.at<uint16_t>(py - rectangle.y, px - rectangle.x) : kUnmapped;
    };
    for (int py = all.y; py < all.br().y; ++py) {
      for (int px = all.x; px < all.br().x; ++px) {
        const int rx = value(x[0], reference, px, py), nx = value(x[1], native, px, py);
        if ((rx == kUnmapped) != (nx == kUnmapped)) {
          ++(reference.contains(cv::Point(px, py)) ? coverage : cut_off);
          continue;
        }
        if (rx == kUnmapped)
          continue;
        ++mapped;
        const int dx = std::abs(rx - nx);
        const int dy = std::abs(value(y[0], reference, px, py) - value(y[1], native, px, py));
        differing += dx != 0 || dy != 0;
        largest = std::max({largest, dx, dy});
      }
    }
    std::cout << "nona comparison camera " << camera << ": " << mapped << " mapped pixels, " << differing
              << " differ by up to " << largest << ", coverage differs at " << coverage << " inside nona's rectangle, "
              << cut_off << " mapped outside it\n";
    ok &= expect(
        mapped > 500000 && differing <= 16 && largest <= 1 && coverage <= 4,
        "the native maps must equal nona's except at rounding ties");
  }
  return ok;
}

} // namespace

int main() {
  char pattern[] = "/tmp/panorama-render-test-XXXXXX";
  const char* created = ::mkdtemp(pattern);
  if (created == nullptr) {
    std::cerr << "Unable to create a temporary directory\n";
    return 1;
  }
  const fs::path root(created);
  // The form of a render is the default unless a case says otherwise.
  ::unsetenv("HM_STITCH_ARTIFACT_FORMAT");
  bool ok = true;
  stitching::PanoramaMaps maps;
  if (maps_tests(&maps)) {
    ok &= seam_and_blend_tests<uint8_t>(maps);
    ok &= seam_and_blend_tests<uint16_t>(maps);
  } else {
    ok = false;
  }
  ok &= production_grid_tests();
  ok &= seam_detail_tests();
  ok &= seam_edge_tests();
  ok &= seam_crossing_tests();
  ok &= decline_tests();
  ok &= artifact_form_tests<uint8_t>(root);
  ok &= artifact_form_tests<uint16_t>(root);
  ok &= artifact_format_environment_tests(root);
  ok &= artifact_failure_tests(root);
  ok &= handed_stills_tests(root);
  ok &= pano_trafo_tests(root);
  ok &= hugin_comparison(root);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (ok)
    std::cout << "panorama_render_test passed\n";
  return ok ? 0 : 1;
}
