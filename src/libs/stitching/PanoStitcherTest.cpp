// hm-cupano's two stitchers behind hm::stitching::PanoStitcher, on the same two cameras: the
// N-camera one has to be given the cameras, the seam and every setting the way the two-camera one
// is, and so give the same picture wherever a camera covers the canvas: identical under a hard
// seam, within one 8-bit step under a soft blend.

#include "hstream/src/libs/stitching/PanoStitcher.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace {

using hm::pano::BlendSettings;
using hm::stitching::PanoStitcher;

int failures = 0;

void expect(bool condition, const std::string& what) {
  if (!condition) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}

bool gpu_ok(cudaError_t result, const std::string& what) {
  expect(result == cudaSuccess, what + ": " + cudaGetErrorString(result));
  return result == cudaSuccess;
}

// Where a camera's remap grid sits on the canvas, and which frame pixel a grid entry reads:
// entry (i, j) reads frame pixel (i + shift_x, j + shift_y).
struct Camera {
  int frame_width, frame_height;
  int x, y;
  int shift_x, shift_y;
};

// Two cameras side by side on a canvas 640 wide and 40 high. Camera 0 owns the columns left of
// column 320 and camera 1 the rest. Their frames differ in size and in content, and each grid
// reads its frame at an offset of its own, so a camera read in the other's place, or a seam taken
// the other way round, gives other pixels. Each camera maps every pixel it owns and the overlap
// is 160 columns in the middle.
constexpr int kGridWidth = 400, kGridHeight = 40;
constexpr int kCanvasWidth = 640, kCanvasHeight = 40, kSeamColumn = 320;
constexpr Camera kCameras[2] = {{400, 40, 0, 0, 0, 0}, {416, 44, 240, 0, 9, 3}};
// Columns this far from the seam are outside any blend the test asks for.
constexpr int kOwnColumns = 64;

hm::pano::ControlMasks rig() {
  hm::pano::ControlMasks masks;
  cv::Mat* columns[2] = {&masks.img1_col, &masks.img2_col};
  cv::Mat* rows[2] = {&masks.img1_row, &masks.img2_row};
  for (int camera = 0; camera < 2; ++camera) {
    cv::Mat map_x(kGridHeight, kGridWidth, CV_16UC1), map_y(kGridHeight, kGridWidth, CV_16UC1);
    for (int y = 0; y < kGridHeight; ++y)
      for (int x = 0; x < kGridWidth; ++x) {
        map_x.at<uint16_t>(y, x) = static_cast<uint16_t>(x + kCameras[camera].shift_x);
        map_y.at<uint16_t>(y, x) = static_cast<uint16_t>(y + kCameras[camera].shift_y);
      }
    *columns[camera] = map_x;
    *rows[camera] = map_y;
    masks.positions.push_back(
        hm::pano::SpatialTiff{static_cast<float>(kCameras[camera].x), static_cast<float>(kCameras[camera].y)});
  }
  // The two-camera seam holds 1 where camera 0 is used.
  masks.whole_seam_mask_image = cv::Mat(kCanvasHeight, kCanvasWidth, CV_8UC1, cv::Scalar(0));
  masks.whole_seam_mask_image.colRange(0, kSeamColumn).setTo(1);
  return masks;
}

// The same two cameras on a calibration that leaves part of the canvas to no camera, as a real one
// does where the edges of the two pictures meet: camera 1's grid maps nothing in a triangle at its
// top right corner, which camera 0's grid does not reach.
constexpr int kGapWidth = 48, kGapHeight = 24;
constexpr uint16_t kUnmapped = 65535;

bool in_gap(int x, int y) {
  return y < kGapHeight && x >= kCanvasWidth - kGapWidth * (kGapHeight - y) / kGapHeight;
}

hm::pano::ControlMasks rig_with_a_gap() {
  hm::pano::ControlMasks masks = rig();
  for (int y = 0; y < kCanvasHeight; ++y)
    for (int x = 0; x < kCanvasWidth; ++x)
      if (in_gap(x, y)) {
        masks.img2_col.at<uint16_t>(y - kCameras[1].y, x - kCameras[1].x) = kUnmapped;
        masks.img2_row.at<uint16_t>(y - kCameras[1].y, x - kCameras[1].x) = kUnmapped;
      }
  return masks;
}

// One channel of a frame pixel as a 10-bit value. The cameras' frames differ everywhere.
unsigned sample(int camera, int x, int y, int channel) {
  static constexpr int kX[3] = {5, 2, 1}, kY[3] = {3, 9, 17}, kCamera[3] = {400, 250, 600}, kFirst[3] = {0, 100, 50};
  return static_cast<unsigned>(x * kX[channel] + y * kY[channel] + camera * kCamera[channel] + kFirst[channel]) % 1024u;
}

// A packed 10-bit channel on the 0..255 scale the half-float canvas uses.
constexpr float kTenBitScale = 255.0f / 1023.0f;

void set_pixel(uchar4& pixel, int camera, int x, int y) {
  pixel.x = static_cast<unsigned char>(sample(camera, x, y, 0) >> 2);
  pixel.y = static_cast<unsigned char>(sample(camera, x, y, 1) >> 2);
  pixel.z = static_cast<unsigned char>(sample(camera, x, y, 2) >> 2);
  pixel.w = 255;
}
void set_pixel(half4& pixel, int camera, int x, int y) {
  pixel.x = __float2half(sample(camera, x, y, 0) * kTenBitScale);
  pixel.y = __float2half(sample(camera, x, y, 1) * kTenBitScale);
  pixel.z = __float2half(sample(camera, x, y, 2) * kTenBitScale);
  pixel.w = __float2half(255.0f);
}
void set_pixel(Rgb10A2& pixel, int camera, int x, int y) {
  pixel.value =
      sample(camera, x, y, 0) | (sample(camera, x, y, 1) << 10) | (sample(camera, x, y, 2) << 20) | (3u << 30);
}

// The largest difference between two canvas pixels in any channel, on the 0..255 scale.
float difference(const uchar4& a, const uchar4& b) {
  return static_cast<float>(
      std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z), std::abs(a.w - b.w)}));
}
float difference(const half4& a, const half4& b) {
  return std::max(
      {std::abs(__half2float(a.x) - __half2float(b.x)),
       std::abs(__half2float(a.y) - __half2float(b.y)),
       std::abs(__half2float(a.z) - __half2float(b.z)),
       std::abs(__half2float(a.w) - __half2float(b.w))});
}

float alpha(const uchar4& pixel) {
  return pixel.w;
}
float alpha(const half4& pixel) {
  return __half2float(pixel.w);
}

template <typename T>
std::unique_ptr<hm::CudaMat<T>> frame(int camera) {
  const Camera& c = kCameras[camera];
  std::vector<T> host(static_cast<size_t>(c.frame_width) * c.frame_height);
  for (int y = 0; y < c.frame_height; ++y)
    for (int x = 0; x < c.frame_width; ++x)
      set_pixel(host[static_cast<size_t>(y) * c.frame_width + x], camera, x, y);
  auto device = std::make_unique<hm::CudaMat<T>>(1, c.frame_width, c.frame_height);
  expect(device->is_valid() && device->size() == host.size() * sizeof(T), "a frame is allocated without padding");
  if (!device->is_valid() || device->size() != host.size() * sizeof(T))
    return nullptr;
  if (!gpu_ok(cudaMemcpy(device->data(), host.data(), device->size(), cudaMemcpyHostToDevice), "upload a frame"))
    return nullptr;
  return device;
}

// The canvas pixel a hard seam gives: the pixel of the camera that owns the column, copied.
template <typename T_pipeline, typename T_input>
T_pipeline owned_pixel(int x, int y) {
  const int camera = x < kSeamColumn ? 0 : 1;
  const Camera& c = kCameras[camera];
  const int frame_x = x - c.x + c.shift_x, frame_y = y - c.y + c.shift_y;
  if constexpr (std::is_same_v<T_pipeline, T_input>) {
    T_pipeline pixel;
    set_pixel(pixel, camera, frame_x, frame_y);
    return pixel;
  } else {
    // Packed frames come out on the half-float canvas's scale.
    half4 pixel;
    set_pixel(pixel, camera, frame_x, frame_y);
    return pixel;
  }
}

template <typename T>
struct Picture {
  int width = 0, height = 0;
  std::vector<T> pixels;
  // Whether process() returned storage it owns, and whether it returned the canvas it was given.
  bool owned = false, supplied = false;
  bool ok() const {
    return !pixels.empty();
  }
};

enum class Canvas { kSupplied, kManaged, kBorrowed };

// One frame through a stitcher, read back before the stitcher is used again: an output borrowed
// from its workspace is only good until then.
template <typename T_pipeline, typename T_compute, typename T_input>
Picture<T_pipeline> stitch(
    PanoStitcher<T_pipeline, T_compute>& stitcher,
    const hm::CudaMat<T_input>& left,
    const hm::CudaMat<T_input>& right,
    Canvas canvas_kind,
    const std::string& what) {
  Picture<T_pipeline> picture;
  std::unique_ptr<hm::CudaMat<T_pipeline>> canvas;
  const hm::CudaMat<T_pipeline>* given = nullptr;
  if (canvas_kind == Canvas::kSupplied) {
    canvas = std::make_unique<hm::CudaMat<T_pipeline>>(1, stitcher.canvas_width(), stitcher.canvas_height());
    // Not zeroes: a canvas the stitcher left alone must not pass for one it cleared.
    if (!canvas->is_valid() || !gpu_ok(cudaMemset(canvas->data(), 0x5a, canvas->size()), what + ": fill the canvas"))
      return picture;
    given = canvas.get();
  }
  auto result = stitcher.process(left, right, /*stream=*/nullptr, std::move(canvas), canvas_kind == Canvas::kBorrowed);
  if (!result.ok()) {
    expect(false, what + ": " + result.status().message());
    return picture;
  }
  const std::unique_ptr<hm::CudaMat<T_pipeline>> output = result.ConsumeValueOrDie();
  if (!output || !gpu_ok(cudaDeviceSynchronize(), what + ": wait for the stitcher"))
    return picture;
  picture.width = output->width();
  picture.height = output->height();
  picture.owned = output->owns_memory();
  picture.supplied = output.get() == given;
  std::vector<T_pipeline> pixels(static_cast<size_t>(picture.width) * picture.height);
  const size_t row = picture.width * sizeof(T_pipeline);
  if (gpu_ok(
          cudaMemcpy2D(
              pixels.data(), row, output->data(), output->pitch(), row, picture.height, cudaMemcpyDeviceToHost),
          what + ": read the canvas back"))
    picture.pixels = std::move(pixels);
  return picture;
}

// The largest difference between two pictures of one size, or -1 when they are not.
template <typename T>
float largest_difference(const Picture<T>& a, const Picture<T>& b) {
  if (!a.ok() || !b.ok() || a.width != b.width || a.height != b.height)
    return -1.0f;
  float largest = 0.0f;
  for (size_t i = 0; i < a.pixels.size(); ++i)
    largest = std::max(largest, difference(a.pixels[i], b.pixels[i]));
  return largest;
}

// The largest difference between a picture's columns in [first, last) and the pixels of the
// cameras that own them.
template <typename T_pipeline, typename T_input>
float difference_from_owners(const Picture<T_pipeline>& picture, int first, int last) {
  if (!picture.ok() || picture.width != kCanvasWidth || picture.height != kCanvasHeight)
    return -1.0f;
  float largest = 0.0f;
  for (int y = 0; y < kCanvasHeight; ++y)
    for (int x = first; x < last; ++x)
      largest = std::max(
          largest,
          difference(
              picture.pixels[static_cast<size_t>(y) * kCanvasWidth + x], owned_pixel<T_pipeline, T_input>(x, y)));
  return largest;
}

struct Blend {
  const char* name;
  BlendSettings settings;
};
// The plugin's three seams. Its Laplacian has more levels than a canvas 40 high has rows to halve.
const Blend kBlends[] = {
    {"hard seam", BlendSettings::HardSeam()},
    {"alpha", BlendSettings::Alpha(0.05f)},
    {"laplacian", BlendSettings::Laplacian(4)},
};

// How far the two stitchers' soft blends may differ, on the 0..255 scale. They run different
// kernels, cudaBlend and cudaBlendN, over the same pixels. A wrong camera, seam or setting is
// tens of units out.
template <typename T_pipeline>
constexpr float kSoftTolerance = std::is_same_v<T_pipeline, uchar4> ? 1.0f : 0.5f;

struct Largest {
  float between_stitchers = 0.0f, from_owners = 0.0f;
};

template <typename T_pipeline, typename T_compute, typename T_input>
void check_one(const char* format, const Blend& blend, bool compact, Largest& largest_soft) {
  const std::string what =
      std::string(format) + ", " + blend.name + (compact ? ", compact workspace" : ", standard workspace");
  const hm::pano::ControlMasks masks = rig();
  PanoStitcher<T_pipeline, T_compute> two(false, 1, blend.settings, masks, /*quiet=*/true, 0, compact);
  PanoStitcher<T_pipeline, T_compute> n(true, 1, blend.settings, masks, /*quiet=*/true, 0, compact);
  expect(two.status().ok(), what + ": the two-camera stitcher: " + two.status().message());
  expect(n.status().ok(), what + ": the N-camera stitcher: " + n.status().message());
  if (!two.status().ok() || !n.status().ok())
    return;

  expect(
      !two.uses_cuda_pano_n() && std::string(two.class_name()) == "CudaStitchPano",
      what + ": false builds CudaStitchPano");
  expect(
      n.uses_cuda_pano_n() && std::string(n.class_name()) == "CudaStitchPanoN", what + ": true builds CudaStitchPanoN");
  expect(
      two.canvas_width() == kCanvasWidth && two.canvas_height() == kCanvasHeight && n.canvas_width() == kCanvasWidth &&
          n.canvas_height() == kCanvasHeight,
      what + ": both canvases are " + std::to_string(kCanvasWidth) + "x" + std::to_string(kCanvasHeight));

  const auto left = frame<T_input>(0), right = frame<T_input>(1);
  if (!left || !right)
    return;
  const bool same_types = std::is_same_v<T_pipeline, T_compute>;
  for (Canvas kind : {Canvas::kSupplied, Canvas::kManaged, Canvas::kBorrowed}) {
    const std::string which = what +
        (kind == Canvas::kSupplied      ? ", canvas supplied"
             : kind == Canvas::kManaged ? ", canvas managed"
                                        : ", canvas borrowed");
    const Picture<T_pipeline> from_two = stitch(two, *left, *right, kind, which + ", two-camera");
    const Picture<T_pipeline> from_n = stitch(n, *left, *right, kind, which + ", N-camera");
    if (!from_two.ok() || !from_n.ok())
      continue;
    expect(
        from_two.width == kCanvasWidth && from_two.height == kCanvasHeight && from_n.width == kCanvasWidth &&
            from_n.height == kCanvasHeight,
        which + ": both pictures are the canvas's size");
    expect(
        from_two.supplied == (kind == Canvas::kSupplied) && from_n.supplied == (kind == Canvas::kSupplied),
        which + ": a supplied canvas is the one returned");
    expect(from_two.owned == from_n.owned, which + ": both stitchers own their output, or neither does");
    // A soft blend is where a stitcher can lend its workspace, when the canvas has the
    // workspace's pixel type. It does so in a standard workspace only when asked.
    if (same_types && blend.settings.is_soft() && !compact && kind != Canvas::kSupplied)
      expect(
          from_two.owned == (kind == Canvas::kManaged) && from_n.owned == (kind == Canvas::kManaged),
          which + ": the workspace is lent when asked for and only then");

    const float between = largest_difference(from_two, from_n);
    if (blend.settings.is_hard_seam()) {
      // A hard seam copies pixels: both stitchers give exactly the owning camera's.
      expect(between == 0.0f, which + ": the stitchers differ by " + std::to_string(between));
      const float two_owners = difference_from_owners<T_pipeline, T_input>(from_two, 0, kCanvasWidth);
      const float n_owners = difference_from_owners<T_pipeline, T_input>(from_n, 0, kCanvasWidth);
      expect(
          two_owners == 0.0f,
          which + ": the two-camera picture is " + std::to_string(two_owners) + " from the cameras' pixels");
      expect(
          n_owners == 0.0f,
          which + ": the N-camera picture is " + std::to_string(n_owners) + " from the cameras' pixels");
    } else {
      expect(
          between >= 0.0f && between <= kSoftTolerance<T_pipeline>,
          which + ": the stitchers differ by " + std::to_string(between));
      // Away from the seam a blend leaves each camera's own pixels: camera 0's on the left and
      // camera 1's on the right, whichever stitcher made the picture.
      float from_owners = 0.0f;
      for (const Picture<T_pipeline>* picture : {&from_two, &from_n})
        for (const int first : {0, kCanvasWidth - kOwnColumns}) {
          const float owners = difference_from_owners<T_pipeline, T_input>(*picture, first, first + kOwnColumns);
          expect(
              owners >= 0.0f && owners <= kSoftTolerance<T_pipeline>,
              which + ": columns from " + std::to_string(first) + " are " + std::to_string(owners) +
                  " from their camera's pixels");
          from_owners = std::max(from_owners, owners);
        }
      largest_soft.between_stitchers = std::max(largest_soft.between_stitchers, between);
      largest_soft.from_owners = std::max(largest_soft.from_owners, from_owners);
    }
  }
}

template <typename T_pipeline, typename T_compute, typename T_input>
void check_format(const char* format) {
  for (const Blend& blend : kBlends) {
    Largest largest;
    for (bool compact : {false, true})
      check_one<T_pipeline, T_compute, T_input>(format, blend, compact, largest);
    if (blend.settings.is_soft())
      std::printf(
          "%s, %s: the stitchers differ by at most %g, and are at most %g from a camera's own pixels away from the seam\n",
          format,
          blend.name,
          largest.between_stitchers,
          largest.from_owners);
  }
}

// Where no camera covers the canvas. Wherever one does, the two stitchers still give the same
// picture, and they leave the same alpha everywhere. A hard seam and an alpha blend agree in the
// gap as well. A Laplacian blend does not: the N-camera stitcher leaves colour in pixels of the
// gap beside camera 1's edge that the two-camera one leaves black.
template <typename T_pipeline, typename T_compute, typename T_input>
void check_gap(const char* format) {
  const hm::pano::ControlMasks masks = rig_with_a_gap();
  const auto left = frame<T_input>(0), right = frame<T_input>(1);
  if (!left || !right)
    return;
  for (const Blend& blend : kBlends) {
    const std::string what = std::string(format) + ", a gap in the cameras' coverage, " + blend.name;
    PanoStitcher<T_pipeline, T_compute> two(false, 1, blend.settings, masks, /*quiet=*/true, 0, false);
    PanoStitcher<T_pipeline, T_compute> n(true, 1, blend.settings, masks, /*quiet=*/true, 0, false);
    expect(two.status().ok() && n.status().ok(), what + ": both stitchers are built");
    if (!two.status().ok() || !n.status().ok())
      continue;
    const Picture<T_pipeline> from_two = stitch(two, *left, *right, Canvas::kManaged, what + ", two-camera");
    const Picture<T_pipeline> from_n = stitch(n, *left, *right, Canvas::kManaged, what + ", N-camera");
    const bool comparable = from_two.ok() && from_n.ok() && from_two.width == kCanvasWidth &&
        from_two.height == kCanvasHeight && from_n.width == kCanvasWidth && from_n.height == kCanvasHeight;
    expect(comparable, what + ": both pictures are the canvas's size");
    if (!comparable)
      continue;
    float covered = 0.0f, gap = 0.0f;
    bool same_alpha = true;
    for (int y = 0; y < kCanvasHeight; ++y)
      for (int x = 0; x < kCanvasWidth; ++x) {
        const T_pipeline& a = from_two.pixels[static_cast<size_t>(y) * kCanvasWidth + x];
        const T_pipeline& b = from_n.pixels[static_cast<size_t>(y) * kCanvasWidth + x];
        float& largest = in_gap(x, y) ? gap : covered;
        largest = std::max(largest, difference(a, b));
        same_alpha = same_alpha && alpha(a) == alpha(b);
      }
    expect(
        covered <= (blend.settings.is_hard_seam() ? 0.0f : kSoftTolerance<T_pipeline>),
        what + ": where a camera covers, the stitchers differ by " + std::to_string(covered));
    expect(same_alpha, what + ": the stitchers leave the same alpha");
    if (blend.settings.mode == hm::pano::BlendMode::kLaplacian)
      std::printf("%s: the stitchers differ by at most %g where no camera covers\n", what.c_str(), gap);
    else
      expect(gap == 0.0f, what + ": where no camera covers, the stitchers differ by " + std::to_string(gap));
  }
}

// A width limit halves this canvas. Both stitchers scale their own copy of the masks, and the
// N-camera constructor takes the limit and the workspace choice next to each other.
void check_width_limit() {
  const hm::pano::ControlMasks masks = rig();
  const auto left = frame<uchar4>(0), right = frame<uchar4>(1);
  if (!left || !right)
    return;
  for (const Blend& blend : kBlends) {
    const std::string what = std::string("width limit, ") + blend.name;
    PanoStitcher<uchar4, float4> two(false, 1, blend.settings, masks, /*quiet=*/true, kCanvasWidth / 2, false);
    PanoStitcher<uchar4, float4> n(true, 1, blend.settings, masks, /*quiet=*/true, kCanvasWidth / 2, false);
    expect(two.status().ok() && n.status().ok(), what + ": both stitchers are built");
    if (!two.status().ok() || !n.status().ok())
      continue;
    expect(
        two.canvas_width() == kCanvasWidth / 2 && two.canvas_height() == kCanvasHeight / 2 &&
            n.canvas_width() == kCanvasWidth / 2 && n.canvas_height() == kCanvasHeight / 2,
        what + ": both canvases are half the size");
    const Picture<uchar4> from_two = stitch(two, *left, *right, Canvas::kSupplied, what + ", two-camera");
    const Picture<uchar4> from_n = stitch(n, *left, *right, Canvas::kSupplied, what + ", N-camera");
    const float between = largest_difference(from_two, from_n);
    expect(
        between >= 0.0f && between <= (blend.settings.is_hard_seam() ? 0.0f : kSoftTolerance<uchar4>),
        what + ": the stitchers differ by " + std::to_string(between));
  }
}

// Masks the N-camera stitcher cannot take leave a stitcher that says so, as invalid masks do
// with the two-camera one.
void check_refusals() {
  const hm::pano::ControlMasks none;
  PanoStitcher<uchar4, float4> two(false, 1, BlendSettings::HardSeam(), none, /*quiet=*/true, 0, false);
  PanoStitcher<uchar4, float4> n(true, 1, BlendSettings::HardSeam(), none, /*quiet=*/true, 0, false);
  expect(!two.status().ok(), "the two-camera stitcher refuses empty masks");
  expect(!n.status().ok() && n.uses_cuda_pano_n(), "the N-camera stitcher refuses empty masks");

  hm::pano::ControlMasks float_seam = rig();
  float_seam.whole_seam_mask_image.convertTo(float_seam.whole_seam_mask_image, CV_32F);
  PanoStitcher<uchar4, float4> refused(true, 1, BlendSettings::HardSeam(), float_seam, /*quiet=*/true, 0, false);
  expect(!refused.status().ok(), "the N-camera stitcher refuses a seam that is not 8-bit labels");
}

// A two-camera stitcher its caller built is taken over as it is.
void check_adoption() {
  const hm::pano::ControlMasks masks = rig();
  const auto left = frame<half4>(0), right = frame<half4>(1);
  if (!left || !right)
    return;
  using Stitcher = PanoStitcher<half4, half4>;
  Stitcher built(false, 1, BlendSettings::Laplacian(4), masks, /*quiet=*/true, 0, false);
  Stitcher adopted(Stitcher::TwoCamera(1, BlendSettings::Laplacian(4), masks, /*quiet=*/true, 0, false));
  expect(built.status().ok() && adopted.status().ok(), "adoption: both stitchers are built");
  if (!built.status().ok() || !adopted.status().ok())
    return;
  expect(
      !adopted.uses_cuda_pano_n() && std::string(adopted.class_name()) == "CudaStitchPano",
      "an adopted stitcher is the two-camera one");
  expect(
      adopted.canvas_width() == kCanvasWidth && adopted.canvas_height() == kCanvasHeight,
      "an adopted stitcher keeps its canvas");
  const float between = largest_difference(
      stitch(built, *left, *right, Canvas::kManaged, "adoption, built"),
      stitch(adopted, *left, *right, Canvas::kManaged, "adoption, adopted"));
  expect(
      between == 0.0f,
      "an adopted stitcher gives the picture one built here does, not " + std::to_string(between) + " off");
}

} // namespace

int main() {
  // The plugin's three stitchers: 8-bit frames with single- and half-precision compute, and the
  // high-bit one, which takes half-float frames or packed RGB10A2 ones.
  check_format<uchar4, float4, uchar4>("8-bit, fp32 compute");
  check_format<uchar4, half3, uchar4>("8-bit, fp16 compute");
  check_format<half4, half4, half4>("half-float");
  check_format<half4, half4, Rgb10A2>("packed RGB10A2");
  check_gap<uchar4, float4, uchar4>("8-bit, fp32 compute");
  check_gap<uchar4, half3, uchar4>("8-bit, fp16 compute");
  check_gap<half4, half4, half4>("half-float");
  check_gap<half4, half4, Rgb10A2>("packed RGB10A2");
  check_width_limit();
  check_refusals();
  check_adoption();
  if (failures) {
    std::cerr << failures << " failure(s)\n";
    return 1;
  }
  std::cout << "pano stitcher: ok\n";
  return 0;
}
