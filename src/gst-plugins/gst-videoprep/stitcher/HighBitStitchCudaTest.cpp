#include "hstream/src/gst-plugins/gst-videoprep/playcropper/ShadowToneCurve.h"
#include "hstream/src/gst-plugins/gst-videoprep/stitcher/cudaHighBitStitch.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include "cupano/cuda/cudaRemap.h"
#include "cupano/pano/cudaMat.h"

#include <cstring>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

bool cuda_ok(cudaError_t result, const char* operation) {
  if (result != cudaSuccess) {
    std::cerr << operation << " failed: " << cudaGetErrorString(result) << '\n';
    return false;
  }
  return true;
}

uint32_t pack_rgb10a2(uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha = 3) {
  return (red & 0x3ffu) | ((green & 0x3ffu) << 10) | ((blue & 0x3ffu) << 20) | ((alpha & 0x3u) << 30);
}

uint32_t pack_bgr10a2(uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha = 3) {
  return (blue & 0x3ffu) | ((green & 0x3ffu) << 10) | ((red & 0x3ffu) << 20) | ((alpha & 0x3u) << 30);
}

uint8_t composed_grade(float value, float shadow_lift_percent, float exposure) {
  float normalized = value / 255.0f;
  if (shadow_lift_percent > 0.0f) {
    normalized = hm::playcropper::evaluate_shadow_lift_luma(normalized, shadow_lift_percent, false);
  }
  return static_cast<uint8_t>(hm::playcropper::clamp_shadow_value(
      normalized * 255.0f * hm::playcropper::exposure_gain(exposure) + 0.5f, 0.0f, 255.0f));
}

uint32_t composed_grade_10(float value, float shadow_lift_percent, float exposure) {
  float normalized = value / 255.0f;
  if (shadow_lift_percent > 0.0f) {
    normalized = hm::playcropper::evaluate_shadow_lift_luma(normalized, shadow_lift_percent, false);
  }
  const float graded =
      hm::playcropper::clamp_shadow_value(normalized * 255.0f * hm::playcropper::exposure_gain(exposure), 0.0f, 255.0f);
  return static_cast<uint32_t>(std::lrint(graded * (1023.0f / 255.0f)));
}

using hm::stitcher::UngradedQuad;

// How far beyond one of the quad's edges a pixel centre lies, at most: negative inside the quad.
// The conversions move every edge out by the margin, so a pixel beyond that is graded.
double beyond_quad_edges(const UngradedQuad& quad, double x, double y) {
  const double cross =
      (quad[1][0] - quad[0][0]) * (quad[2][1] - quad[1][1]) - (quad[1][1] - quad[0][1]) * (quad[2][0] - quad[1][0]);
  const double turn = cross > 0 ? 1.0 : -1.0;
  double beyond = -1e30;
  for (size_t i = 0; i < quad.size(); ++i) {
    const auto& from = quad[i];
    const auto& to = quad[(i + 1) % quad.size()];
    const double dx = to[0] - from[0], dy = to[1] - from[1];
    const double inward = ((y - from[1]) * dx - (x - from[0]) * dy) * turn / std::hypot(dx, dy);
    beyond = std::max(beyond, -inward);
  }
  return beyond;
}

// The distance from a pixel centre to the quad, zero inside it. A pixel within the margin is left
// ungraded.
double distance_to_quad(const UngradedQuad& quad, double x, double y) {
  if (beyond_quad_edges(quad, x, y) <= 0.0)
    return 0.0;
  double distance = 1e30;
  for (size_t i = 0; i < quad.size(); ++i) {
    const auto& from = quad[i];
    const auto& to = quad[(i + 1) % quad.size()];
    const double dx = to[0] - from[0], dy = to[1] - from[1];
    const double along = std::clamp(((x - from[0]) * dx + (y - from[1]) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
    distance = std::min(distance, std::hypot(x - (from[0] + along * dx), y - (from[1] + along * dy)));
  }
  return distance;
}

// Both conversions leave the pixels of a quad ungraded: inside it, and up to the margin around
// it, they give what an ungraded conversion gives, byte for byte, and beyond the margin what a
// graded one gives. Without a quad they give what a caller that names none gets.
bool expect_ungraded_quad(cudaStream_t stream) {
  constexpr int kWidth = 96;
  constexpr int kHeight = 64;
  constexpr float kLift = 100.0f;
  constexpr float kExposure = 0.6f;
  constexpr double kMargin = hm::stitcher::kUngradedQuadMarginPixels;
  // A picture every part of the tone changes: three channels that differ, none black or white,
  // and dark enough for the black-point toe.
  std::vector<uint32_t> packed(kWidth * kHeight);
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      packed[y * kWidth + x] = pack_rgb10a2(150 + (x * 5) % 500, 200 + (y * 9) % 450, 120 + ((x + y) * 3) % 600);
    }
  }
  uint32_t* device_packed = nullptr;
  half4* device_half = nullptr;
  uint32_t* device_out = nullptr;
  const size_t half_pitch = (kWidth * sizeof(half4) + 255) & ~size_t(255);
  const size_t out_pitch = (kWidth * sizeof(uint32_t) + 255) & ~size_t(255);
  NvBufSurfaceParams input{};
  input.width = kWidth;
  input.height = kHeight;
  input.pitch = kWidth * sizeof(uint32_t);
  input.colorFormat = NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
  bool ok =
      cuda_ok(hm::gpu::AllocateDeviceReady(&device_packed, packed.size() * sizeof(uint32_t)), "allocate quad input") &&
      cuda_ok(hm::gpu::AllocateDeviceReady(&device_half, half_pitch * kHeight), "allocate quad canvas") &&
      cuda_ok(hm::gpu::AllocateDeviceReady(&device_out, out_pitch * kHeight), "allocate quad output") &&
      cuda_ok(
          cudaMemcpyAsync(
              device_packed, packed.data(), packed.size() * sizeof(uint32_t), cudaMemcpyHostToDevice, stream),
          "upload quad input");
  input.dataPtr = device_packed;
  ok = ok && cuda_ok(hm::stitcher::unpackRgb10A2ToHalf4(&input, device_half, half_pitch, stream), "unpack quad input");

  NvBufSurfaceParams output{};
  output.width = kWidth;
  output.height = kHeight;
  output.pitch = out_pitch;
  output.dataPtr = device_out;
  const auto download = [&](std::vector<uint32_t>* pixels) {
    pixels->assign(kWidth * kHeight, 0);
    const cudaError_t copied = cudaMemcpy2DAsync(
        pixels->data(),
        kWidth * sizeof(uint32_t),
        device_out,
        out_pitch,
        kWidth * sizeof(uint32_t),
        kHeight,
        cudaMemcpyDeviceToHost,
        stream);
    return copied == cudaSuccess ? cudaStreamSynchronize(stream) : copied;
  };
  // One conversion of the picture, as 32-bit words in either format.
  const auto convert =
      [&](bool ten_bit, double rotation, bool graded, const UngradedQuad* quad, std::vector<uint32_t>* pixels) {
        output.colorFormat = ten_bit ? NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA;
        const auto conversion = ten_bit ? hm::stitcher::convertHalf4ToBgr10A2 : hm::stitcher::convertHalf4ToRgba8;
        const cudaError_t converted = conversion(
            device_half,
            half_pitch,
            kWidth,
            kHeight,
            &output,
            rotation,
            graded ? kLift : 0.0f,
            /*lift_shadow_black_point=*/graded,
            graded ? kExposure : 0.0f,
            stream,
            quad);
        return converted == cudaSuccess ? download(pixels) : converted;
      };

  const UngradedQuad rectangle{{{20.0f, 10.0f}, {60.0f, 10.0f}, {60.0f, 40.0f}, {20.0f, 40.0f}}};
  const UngradedQuad slanted{{{22.3f, 14.6f}, {70.8f, 11.2f}, {66.1f, 47.9f}, {18.4f, 41.5f}}};
  const UngradedQuad reversed{{slanted[3], slanted[2], slanted[1], slanted[0]}};
  const UngradedQuad off_the_edge{{{-10.0f, -6.0f}, {14.0f, -6.0f}, {14.0f, 11.0f}, {-10.0f, 11.0f}}};
  const UngradedQuad elsewhere{{{300.0f, 300.0f}, {340.0f, 300.0f}, {340.0f, 330.0f}, {300.0f, 330.0f}}};
  // Corners far beyond what a pixel coordinate can hold: the quad is cut to the output first.
  const UngradedQuad everything{{{-1e30f, -1e30f}, {1e30f, -1e30f}, {1e30f, 1e30f}, {-1e30f, 1e30f}}};
  // One corner at infinity. The corners still turn the same way at each of them, as the
  // conversions measure it, so nothing but their test for finite corners refuses this quad.
  const UngradedQuad infinite{
      {{20.0f, 40.0f}, {20.0f, 20.0f}, {60.0f, 10.0f}, {std::numeric_limits<float>::infinity(), 30.0f}}};
  for (size_t i = 0; i < infinite.size(); ++i) {
    const auto& p = infinite[i];
    const auto& q = infinite[(i + 1) % infinite.size()];
    const auto& r = infinite[(i + 2) % infinite.size()];
    const double cross = (static_cast<double>(q[0]) - p[0]) * (static_cast<double>(r[1]) - q[1]) -
        (static_cast<double>(q[1]) - p[1]) * (static_cast<double>(r[0]) - q[0]);
    if (!(cross > 0.0)) {
      std::cerr << "The quad with a corner at infinity does not turn one way at corner " << i << '\n';
      ok = false;
    }
  }

  for (const bool ten_bit : {false, true}) {
    for (const double rotation : {0.0, 5.0}) {
      const std::string where =
          std::string(ten_bit ? "BGR10A2" : "RGBA") + (rotation == 0.0 ? "" : " rotated") + " conversion";
      std::vector<uint32_t> graded, ungraded, mixed, other;
      ok = ok && cuda_ok(convert(ten_bit, rotation, true, nullptr, &graded), "graded conversion") &&
          cuda_ok(convert(ten_bit, rotation, false, nullptr, &ungraded), "ungraded conversion");
      if (!ok)
        break;

      // The argument defaults to no quad: a call that leaves it out, as every call did before there
      // was one, is a call that names none. This holds the header's default and nothing of the
      // kernel, which no build can compare with the source it replaced.
      output.colorFormat = ten_bit ? NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA;
      const cudaError_t unnamed = ten_bit
          ? hm::stitcher::convertHalf4ToBgr10A2(
                device_half, half_pitch, kWidth, kHeight, &output, rotation, kLift, true, kExposure, stream)
          : hm::stitcher::convertHalf4ToRgba8(
                device_half, half_pitch, kWidth, kHeight, &output, rotation, kLift, true, kExposure, stream);
      ok = cuda_ok(unnamed, "conversion without a quad") && cuda_ok(download(&other), "download") && ok;
      if (other != graded) {
        std::cerr << where << ": a call without the quad argument differs from one that names no quad\n";
        ok = false;
      }

      // The quad's own pixels, and those within the margin, are ungraded. Those beyond an edge
      // moved out by the margin are graded. Only the band between the two is left open.
      for (const UngradedQuad* quad : {&rectangle, &slanted, &off_the_edge}) {
        ok = cuda_ok(convert(ten_bit, rotation, true, quad, &mixed), "conversion with a quad") && ok;
        size_t kept = 0, toned = 0, wrong = 0;
        for (int y = 0; ok && y < kHeight; ++y) {
          for (int x = 0; x < kWidth; ++x) {
            const size_t index = y * kWidth + x;
            const bool changes = graded[index] != ungraded[index];
            if (distance_to_quad(*quad, x, y) <= kMargin - 0.25) {
              kept += changes;
              wrong += mixed[index] != ungraded[index];
            } else if (beyond_quad_edges(*quad, x, y) > kMargin + 0.25) {
              toned += changes;
              wrong += mixed[index] != graded[index];
            }
          }
        }
        // Without pixels the tone changes on both sides, the comparison would prove nothing.
        if (wrong || kept < 100 || toned < 100) {
          std::cerr << where << ": " << wrong << " pixels were not graded as the quad says (" << kept
                    << " ungraded and " << toned << " graded pixels compared)\n";
          ok = false;
        }
      }

      // Corners on whole pixels show the margin exactly: the edges move out by it, so the
      // ungraded pixels are the rectangle two pixels larger on every side, corners included.
      ok = cuda_ok(convert(ten_bit, rotation, true, &rectangle, &mixed), "conversion with a rectangle") && ok;
      for (int y = 0; ok && y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
          const bool inside = x >= 18 && x <= 62 && y >= 8 && y <= 42;
          const size_t index = y * kWidth + x;
          if (mixed[index] != (inside ? ungraded : graded)[index]) {
            std::cerr << where << ": pixel " << x << "," << y << " is on the wrong side of the rectangle's margin\n";
            ok = false;
            break;
          }
        }
      }

      // The corners may run either way round.
      ok = cuda_ok(convert(ten_bit, rotation, true, &slanted, &mixed), "conversion with a quad") &&
          cuda_ok(convert(ten_bit, rotation, true, &reversed, &other), "conversion with a reversed quad") && ok;
      if (mixed != other) {
        std::cerr << where << ": the order of the corners changed the output\n";
        ok = false;
      }
      // A quad outside the output leaves nothing ungraded, and one around it everything.
      ok = cuda_ok(convert(ten_bit, rotation, true, &elsewhere, &mixed), "conversion with a quad elsewhere") &&
          cuda_ok(convert(ten_bit, rotation, true, &everything, &other), "conversion with a quad around it") && ok;
      if (mixed != graded || other != ungraded) {
        std::cerr << where << ": a quad outside the output, or one around it, was not applied whole\n";
        ok = false;
      }

      // Corners that do not make a convex quad are refused, and nothing is converted. So are
      // corners that are not finite.
      const float nan = std::nanf("");
      for (const UngradedQuad& refused :
           {UngradedQuad{{rectangle[0], rectangle[2], rectangle[1], rectangle[3]}},
            UngradedQuad{{{20.0f, 10.0f}, {40.0f, 10.0f}, {60.0f, 10.0f}, {20.0f, 40.0f}}},
            UngradedQuad{{{20.0f, 10.0f}, {60.0f, 10.0f}, {30.0f, 15.0f}, {20.0f, 40.0f}}},
            UngradedQuad{{{20.0f, 10.0f}, {20.0f, 10.0f}, {60.0f, 40.0f}, {20.0f, 40.0f}}},
            UngradedQuad{{{20.0f, 10.0f}, {60.0f, nan}, {60.0f, 40.0f}, {20.0f, 40.0f}}},
            infinite,
            UngradedQuad{}}) {
        if (hm::stitcher::isConvexQuad(refused) ||
            convert(ten_bit, rotation, true, &refused, &mixed) != cudaErrorInvalidValue) {
          std::cerr << where << ": corners that make no convex quad were accepted\n";
          ok = false;
        }
      }
      if (!hm::stitcher::isConvexQuad(rectangle) || !hm::stitcher::isConvexQuad(reversed)) {
        std::cerr << "A convex quad was refused\n";
        ok = false;
      }
    }
  }

  hm::gpu::FreeDeviceReady(device_out);
  hm::gpu::FreeDeviceReady(device_half);
  hm::gpu::FreeDeviceReady(device_packed);
  return ok;
}

// The colour of a canvas pixel, or of a place between pixels: a plane in each channel, so that a bilinear
// sample is the plane's own value there and says where it was taken. Every pixel is a half above a whole
// number, and neighbours are whole numbers apart. The canvases here are at most 64 wide and 33 high, which
// keeps every channel inside its eight bits.
float turned_red(double x, double) {
  return static_cast<float>(8.5 + 3.0 * x);
}
float turned_green(double, double y) {
  return static_cast<float>(10.5 + 7.0 * y);
}
float turned_blue(double x, double y) {
  return static_cast<float>(230.5 - 2.0 * x - 3.0 * y);
}

// The post-stitch rotation of the high-bit path, which both conversions and the calibration image take. A pixel
// of the turned picture shows the canvas at the place a turn by `degrees` about the canvas's middle gives, the
// turn `StitcherPriv::apply_post_stitch_rotation` makes of an eight-bit canvas: the place is computed here
// from the same matrix. A pixel whose place is off the canvas is transparent black. Places within a hundredth
// of a pixel of the canvas's edge are not judged: single precision puts them on either side.
bool check_turn(int width, int height, double degrees, cudaStream_t stream) {
  const size_t half_pitch = width * sizeof(half4) + 64;
  const size_t out_pitch = width * sizeof(uint32_t) + 64;
  std::vector<half4> canvas(static_cast<size_t>(width) * height);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      half4& pixel = canvas[static_cast<size_t>(y) * width + x];
      pixel.x = __float2half(turned_red(x, y));
      pixel.y = __float2half(turned_green(x, y));
      pixel.z = __float2half(turned_blue(x, y));
      pixel.w = __float2half(255.0f);
    }
  half4* device_canvas = nullptr;
  uint32_t* device_out = nullptr;
  std::vector<uint32_t> rgba(canvas.size()), calibration(canvas.size()), bgr10(canvas.size());
  NvBufSurfaceParams out{};
  out.width = width;
  out.height = height;
  out.pitch = out_pitch;
  const auto download = [&](std::vector<uint32_t>& pixels, const char* what) {
    return cuda_ok(
               cudaMemcpy2DAsync(
                   pixels.data(),
                   width * sizeof(uint32_t),
                   device_out,
                   out_pitch,
                   width * sizeof(uint32_t),
                   height,
                   cudaMemcpyDeviceToHost,
                   stream),
               what) &&
        cuda_ok(cudaStreamSynchronize(stream), what);
  };
  bool ok = cuda_ok(hm::gpu::AllocateDeviceReady(&device_canvas, half_pitch * height), "turned canvas") &&
      cuda_ok(hm::gpu::AllocateDeviceReady(reinterpret_cast<void**>(&device_out), out_pitch * height),
              "turned output") &&
      cuda_ok(cudaMemcpy2DAsync(
                  device_canvas,
                  half_pitch,
                  canvas.data(),
                  width * sizeof(half4),
                  width * sizeof(half4),
                  height,
                  cudaMemcpyHostToDevice,
                  stream),
              "turned canvas upload");
  out.dataPtr = device_out;
  out.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  ok =
      ok &&
      cuda_ok(
          hm::stitcher::convertHalf4ToRgba8(
              device_canvas, half_pitch, width, height, &out, degrees, 0.0f, false, 0.0f, stream),
          "convertHalf4ToRgba8(turned)") &&
      download(rgba, "turned rgba") &&
      cuda_ok(
          hm::stitcher::convertHalf4ToCalibrationRgba8(device_canvas, half_pitch, width, height, &out, degrees, stream),
          "convertHalf4ToCalibrationRgba8(turned)") &&
      download(calibration, "turned calibration rgba");
  out.colorFormat = NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709;
  ok = ok &&
      cuda_ok(
           hm::stitcher::convertHalf4ToBgr10A2(
               device_canvas, half_pitch, width, height, &out, degrees, 0.0f, false, 0.0f, stream),
           "convertHalf4ToBgr10A2(turned)") &&
      download(bgr10, "turned bgr10");
  hm::gpu::FreeDeviceReady(device_out);
  hm::gpu::FreeDeviceReady(device_canvas);
  if (!ok)
    return false;
  if (rgba != calibration) {
    std::cerr << "The calibration image is not the eight-bit picture turned by " << degrees << '\n';
    return false;
  }
  const float radians = static_cast<float>(-degrees * M_PI / 180.0);
  const double cosine = std::cos(radians), sine = std::sin(radians);
  const double middle_x = (width - 1) * 0.5, middle_y = (height - 1) * 0.5;
  int shown = 0, empty = 0;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const double from_x = cosine * x + sine * y + (1.0 - cosine) * middle_x - sine * middle_y;
      const double from_y = -sine * x + cosine * y + sine * middle_x + (1.0 - cosine) * middle_y;
      const double inside = std::min(std::min(from_x, from_y), std::min(width - 1 - from_x, height - 1 - from_y));
      if (degrees != 0.0 && std::abs(inside) < 0.01)
        continue;
      const uint32_t eight = rgba[static_cast<size_t>(y) * width + x];
      const uint32_t ten = bgr10[static_cast<size_t>(y) * width + x];
      if (inside < 0) {
        ++empty;
        if (eight != 0 || ten != 0) {
          std::cerr << "A turn by " << degrees << " drew pixel " << x << "," << y << ", whose place " << from_x << ","
                    << from_y << " is off the canvas\n";
          return false;
        }
        continue;
      }
      ++shown;
      const float colour[3] = {turned_red(from_x, from_y), turned_green(from_x, from_y), turned_blue(from_x, from_y)};
      // The eight-bit picture drops the fraction; the ten-bit one rounds. BGR10A2 holds blue lowest.
      const uint32_t ten_bit[3] = {(ten >> 20) & 0x3ffu, (ten >> 10) & 0x3ffu, ten & 0x3ffu};
      for (int channel = 0; channel < 3; ++channel) {
        const double drawn = (eight >> (8 * channel)) & 0xffu;
        const double drawn_ten = ten_bit[channel];
        if (std::abs(drawn - (colour[channel] - 0.5)) > 0.52 ||
            std::abs(drawn_ten - colour[channel] * (1023.0 / 255.0)) > 0.6) {
          std::cerr << "A turn by " << degrees << " of " << width << "x" << height << " drew channel " << channel
                    << " of pixel " << x << "," << y << " as " << drawn << " and " << drawn_ten
                    << " in ten bits, not the canvas at " << from_x << "," << from_y << " (" << colour[channel]
                    << ")\n";
          return false;
        }
      }
      // A full alpha between four full neighbours can come out a hair under 255, and the eight-bit picture
      // drops the fraction.
      if ((eight >> 24) < 254 || (ten >> 30) != 3) {
        std::cerr << "A turn by " << degrees << " lost the alpha of pixel " << x << "," << y << ": " << (eight >> 24)
                  << " and " << (ten >> 30) << " in two bits\n";
        return false;
      }
    }
  // The check has something to say: a good part of the picture is canvas, a turn that is no quarter or half
  // turn leaves corners empty, and no turn at all judges every pixel.
  const bool cornered = std::abs(std::remainder(degrees, 90.0)) > 1e-9;
  if (shown * 3 < width * height || (cornered && empty == 0) || (degrees == 0.0 && shown != width * height)) {
    std::cerr << "A turn by " << degrees << " judged " << shown << " drawn and " << empty << " empty pixels of "
              << width * height << '\n';
    return false;
  }
  return true;
}

} // namespace

int main() {
  constexpr int kWidth = 1024;
  constexpr int kHeight = 2;
  constexpr size_t kPackedPitch = kWidth * sizeof(uint32_t);
  std::vector<uint32_t> packed(kWidth * kHeight);
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      packed[y * kWidth + x] = pack_rgb10a2(x, x, x, (x + y) % 4);
    }
  }

  uint32_t* device_packed = nullptr;
  half4* device_half = nullptr;
  uchar4* device_rgba = nullptr;
  const size_t half_pitch = (kWidth * sizeof(half4) + 255) & ~size_t(255);
  const size_t rgba_pitch = (kWidth * sizeof(uchar4) + 255) & ~size_t(255);
  cudaStream_t stream = nullptr;
  bool ok = cuda_ok(
                hm::gpu::AllocateDeviceReady(
                    reinterpret_cast<void**>(&device_packed), packed.size() * sizeof(uint32_t)),
                "hm::gpu::AllocateDeviceReady(input)") &&
      cuda_ok(hm::gpu::AllocateDeviceReady(&device_half, half_pitch * kHeight), "cudaMallocPitch(half)") &&
      cuda_ok(hm::gpu::AllocateDeviceReady(&device_rgba, rgba_pitch * kHeight), "cudaMallocPitch(rgba)") &&
      cuda_ok(cudaStreamCreate(&stream), "cudaStreamCreate") &&
      cuda_ok(cudaMemcpyAsync(
                  device_packed, packed.data(), packed.size() * sizeof(uint32_t), cudaMemcpyHostToDevice, stream),
              "cudaMemcpyAsync(input)");
  if (!ok) {
    if (stream) {
      cudaStreamDestroy(stream);
    }
    hm::gpu::FreeDeviceReady(device_rgba);
    hm::gpu::FreeDeviceReady(device_half);
    hm::gpu::FreeDeviceReady(device_packed);
    return 1;
  }

  NvBufSurfaceParams input_params{};
  input_params.width = kWidth;
  input_params.height = kHeight;
  input_params.pitch = kPackedPitch;
  input_params.colorFormat = NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
  input_params.dataPtr = device_packed;
  ok = cuda_ok(
      hm::stitcher::unpackRgb10A2ToHalf4(&input_params, device_half, half_pitch, stream), "unpackRgb10A2ToHalf4");

  std::vector<half4> unpacked(kWidth * kHeight);
  ok = ok &&
      cuda_ok(
           cudaMemcpy2DAsync(
               unpacked.data(),
               kWidth * sizeof(half4),
               device_half,
               half_pitch,
               kWidth * sizeof(half4),
               kHeight,
               cudaMemcpyDeviceToHost,
               stream),
           "cudaMemcpy2DAsync(half)") &&
      cuda_ok(cudaStreamSynchronize(stream), "cudaStreamSynchronize(half)");
  // Compare the fused conversion against the actual legacy CUDA unpack kernel.
  // Identity remapping covers all 1024 codes and all four packed alpha values.
  if (ok) {
    std::vector<uint16_t> mx(kWidth * kHeight), my(kWidth * kHeight);
    for (int y = 0; y < kHeight; ++y)
      for (int x = 0; x < kWidth; ++x) {
        mx[y * kWidth + x] = x;
        my[y * kWidth + x] = y;
      }
    hm::CudaMat<uint16_t> map_x(1, kWidth, kHeight), map_y(1, kWidth, kHeight);
    hm::CudaMat<half4> remapped(1, kWidth, kHeight);
    ok = map_x.is_valid() && map_y.is_valid() && remapped.is_valid() &&
        cuda_ok(
             cudaMemcpyAsync(map_x.data(), mx.data(), mx.size() * sizeof(uint16_t), cudaMemcpyHostToDevice, stream),
             "map x") &&
        cuda_ok(
             cudaMemcpyAsync(map_y.data(), my.data(), my.size() * sizeof(uint16_t), cudaMemcpyHostToDevice, stream),
             "map y") &&
        cuda_ok(
             batched_remap_kernel_ex_offset(
                 CudaSurface<Rgb10A2>{reinterpret_cast<Rgb10A2*>(device_packed), kWidth, kHeight, kPackedPitch},
                 remapped.surface(),
                 map_x.data(),
                 map_y.data(),
                 Rgb10A2{},
                 1,
                 kWidth,
                 kHeight,
                 0,
                 0,
                 false,
                 stream),
             "fused RGB10 remap");
    std::vector<half4> fused(unpacked.size());
    ok = ok &&
        cuda_ok(
             cudaMemcpyAsync(fused.data(), remapped.data(), remapped.size(), cudaMemcpyDeviceToHost, stream),
             "fused download") &&
        cuda_ok(cudaStreamSynchronize(stream), "fused synchronize");
    if (ok && std::memcmp(fused.data(), unpacked.data(), fused.size() * sizeof(half4)) != 0) {
      std::cerr << "Fused RGB10 remap differs from legacy unpack\n";
      ok = false;
    }
  }
  float previous = -1.0f;
  for (int code = 0; ok && code < kWidth; ++code) {
    const half4& pixel = unpacked[code];
    const float value = __half2float(pixel.x);
    const float expected = static_cast<float>(code) * 255.0f / 1023.0f;
    if (std::abs(value - expected) > 0.126f || value <= previous || __half2float(pixel.y) != value ||
        __half2float(pixel.z) != value || __half2float(pixel.w) != 255.0f) {
      std::cerr << "FP16 unpack did not preserve 10-bit code " << code << " with full stitch-valid alpha (actual "
                << value << ", expected " << expected << ", alpha " << __half2float(pixel.w) << ")\n";
      ok = false;
      break;
    }
    previous = value;
  }

  NvBufSurfaceParams output_params{};
  output_params.width = kWidth;
  output_params.height = kHeight;
  output_params.pitch = rgba_pitch;
  output_params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  output_params.dataPtr = device_rgba;
  ok = ok &&
      cuda_ok(
           hm::stitcher::convertHalf4ToRgba8(
               device_half,
               half_pitch,
               kWidth,
               kHeight,
               &output_params,
               /*rotation_degrees=*/0.0,
               /*shadow_lift_percent=*/0.0f,
               /*lift_shadow_black_point=*/false,
               /*exposure=*/0.0f,
               stream),
           "convertHalf4ToRgba8(identity)");
  std::vector<uchar4> rgba(kWidth * kHeight);
  ok = ok &&
      cuda_ok(
           cudaMemcpy2DAsync(
               rgba.data(),
               kWidth * sizeof(uchar4),
               device_rgba,
               rgba_pitch,
               kWidth * sizeof(uchar4),
               kHeight,
               cudaMemcpyDeviceToHost,
               stream),
           "cudaMemcpy2DAsync(rgba)") &&
      cuda_ok(cudaStreamSynchronize(stream), "cudaStreamSynchronize(rgba)");
  for (int y = 0; ok && y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      const uint8_t expected = static_cast<uint8_t>(__half2float(unpacked[y * kWidth + x].x));
      const uchar4 pixel = rgba[y * kWidth + x];
      if (pixel.x != expected || pixel.y != expected || pixel.z != expected || pixel.w != 255) {
        std::cerr << "Identity conversion changed pixel " << x << "," << y << '\n';
        ok = false;
        break;
      }
    }
  }
  if (ok &&
      (rgba[kWidth - 1].x != 255 || rgba[(kHeight - 1) * kWidth].w != 255 || rgba[kHeight * kWidth - 1].x != 255)) {
    std::cerr << "Identity conversion failed to preserve the last row or column\n";
    ok = false;
  }

  output_params.colorFormat = NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709;
  ok = ok &&
      cuda_ok(
           hm::stitcher::convertHalf4ToBgr10A2(
               device_half,
               half_pitch,
               kWidth,
               kHeight,
               &output_params,
               /*rotation_degrees=*/0.0,
               /*shadow_lift_percent=*/0.0f,
               /*lift_shadow_black_point=*/false,
               /*exposure=*/0.0f,
               stream),
           "convertHalf4ToBgr10A2(identity)");
  std::vector<uint32_t> bgr10(kWidth * kHeight);
  ok = ok &&
      cuda_ok(
           cudaMemcpy2DAsync(
               bgr10.data(),
               kWidth * sizeof(uint32_t),
               device_rgba,
               rgba_pitch,
               kWidth * sizeof(uint32_t),
               kHeight,
               cudaMemcpyDeviceToHost,
               stream),
           "cudaMemcpy2DAsync(bgr10)") &&
      cuda_ok(cudaStreamSynchronize(stream), "cudaStreamSynchronize(bgr10)");
  for (const int code : {0, 1, 64, 256, 614, 1023}) {
    if (bgr10[code] != pack_rgb10a2(code, code, code)) {
      std::cerr << "BGR10A2 identity conversion changed 10-bit code " << code << " to 0x" << std::hex << bgr10[code]
                << std::dec << '\n';
      ok = false;
    }
  }

  half4 colored{};
  colored.x = __float2half(255.0f);
  colored.y = __float2half(127.5f);
  colored.z = __float2half(0.25f);
  colored.w = __float2half(255.0f);
  ok = ok &&
      cuda_ok(
           cudaMemcpyAsync(device_half, &colored, sizeof(colored), cudaMemcpyHostToDevice, stream),
           "cudaMemcpyAsync(colored half)") &&
      cuda_ok(
           hm::stitcher::convertHalf4ToBgr10A2(
               device_half,
               half_pitch,
               kWidth,
               kHeight,
               &output_params,
               /*rotation_degrees=*/0.0,
               /*shadow_lift_percent=*/0.0f,
               /*lift_shadow_black_point=*/false,
               /*exposure=*/0.0f,
               stream),
           "convertHalf4ToBgr10A2(colored)") &&
      cuda_ok(
           cudaMemcpyAsync(bgr10.data(), device_rgba, sizeof(uint32_t), cudaMemcpyDeviceToHost, stream),
           "cudaMemcpyAsync(colored bgr10)") &&
      cuda_ok(cudaStreamSynchronize(stream), "cudaStreamSynchronize(colored bgr10)");
  if (ok) {
    const uint32_t actual_blue = bgr10[0] & 0x3ffu;
    const uint32_t actual_green = (bgr10[0] >> 10) & 0x3ffu;
    const uint32_t actual_red = (bgr10[0] >> 20) & 0x3ffu;
    const uint32_t actual_alpha = (bgr10[0] >> 30) & 0x3u;
    if (actual_red != 1023 || actual_green < 510 || actual_green > 512 || actual_blue != 1 || actual_alpha != 3) {
      std::cerr << "BGR10A2 conversion stored colored channels in the wrong fields (actual 0x" << std::hex << bgr10[0]
                << std::dec << ")\n";
      ok = false;
    }
  }
  ok = ok &&
      cuda_ok(
           cudaMemcpyAsync(device_half, unpacked.data(), sizeof(half4), cudaMemcpyHostToDevice, stream),
           "cudaMemcpyAsync(restore half)");

  constexpr float kShadowLift = 100.0f;
  constexpr float kExposure = 1.0f;
  ok = ok &&
      cuda_ok(
           hm::stitcher::convertHalf4ToBgr10A2(
               device_half,
               half_pitch,
               kWidth,
               kHeight,
               &output_params,
               /*rotation_degrees=*/0.0,
               kShadowLift,
               /*lift_shadow_black_point=*/false,
               kExposure,
               stream),
           "convertHalf4ToBgr10A2(grade)") &&
      cuda_ok(
           cudaMemcpy2DAsync(
               bgr10.data(),
               kWidth * sizeof(uint32_t),
               device_rgba,
               rgba_pitch,
               kWidth * sizeof(uint32_t),
               kHeight,
               cudaMemcpyDeviceToHost,
               stream),
           "cudaMemcpy2DAsync(graded bgr10)") &&
      cuda_ok(cudaStreamSynchronize(stream), "cudaStreamSynchronize(graded bgr10)");
  const int graded_code = 256;
  const uint32_t expected_graded_code =
      composed_grade_10(__half2float(unpacked[graded_code].x), kShadowLift, kExposure);
  if (ok &&
      (expected_graded_code <= static_cast<uint32_t>(graded_code) ||
       bgr10[graded_code] != pack_bgr10a2(expected_graded_code, expected_graded_code, expected_graded_code))) {
    std::cerr << "BGR10A2 output did not apply the FP16 shadow/exposure grade before quantization\n";
    ok = false;
  }
  output_params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;

  ok = ok &&
      cuda_ok(
           hm::stitcher::convertHalf4ToRgba8(
               device_half,
               half_pitch,
               kWidth,
               kHeight,
               &output_params,
               /*rotation_degrees=*/0.0,
               kShadowLift,
               /*lift_shadow_black_point=*/false,
               kExposure,
               stream),
           "convertHalf4ToRgba8(grade)") &&
      cuda_ok(
           cudaMemcpy2DAsync(
               rgba.data(),
               kWidth * sizeof(uchar4),
               device_rgba,
               rgba_pitch,
               kWidth * sizeof(uchar4),
               kHeight,
               cudaMemcpyDeviceToHost,
               stream),
           "cudaMemcpy2DAsync(graded rgba)") &&
      cuda_ok(cudaStreamSynchronize(stream), "cudaStreamSynchronize(graded rgba)");
  for (const int code : {0, 64, 256, 614, 1023}) {
    const float source = __half2float(unpacked[code].x);
    const uint8_t expected = code == 0 ? 0 : composed_grade(source, kShadowLift, kExposure);
    const uchar4 pixel = rgba[code];
    if (pixel.x != expected || pixel.y != expected || pixel.z != expected || pixel.w != 255) {
      std::cerr << "Composed FP16 grading mismatch at 10-bit code " << code << '\n';
      ok = false;
    }
  }

  ok = ok &&
      cuda_ok(
           hm::stitcher::convertHalf4ToCalibrationRgba8(
               device_half,
               half_pitch,
               kWidth,
               kHeight,
               &output_params,
               /*rotation_degrees=*/0.0,
               stream),
           "convertHalf4ToCalibrationRgba8") &&
      cuda_ok(
           cudaMemcpy2DAsync(
               rgba.data(),
               kWidth * sizeof(uchar4),
               device_rgba,
               rgba_pitch,
               kWidth * sizeof(uchar4),
               kHeight,
               cudaMemcpyDeviceToHost,
               stream),
           "cudaMemcpy2DAsync(calibration rgba)") &&
      cuda_ok(cudaStreamSynchronize(stream), "cudaStreamSynchronize(calibration rgba)");
  for (const int code : {0, 64, 256, 614, 1023}) {
    const uint8_t expected = static_cast<uint8_t>(__half2float(unpacked[code].x));
    const uchar4 pixel = rgba[code];
    if (pixel.x != expected || pixel.y != expected || pixel.z != expected || pixel.w != 255) {
      std::cerr << "Calibration conversion was contaminated by tone controls at 10-bit code " << code << '\n';
      ok = false;
    }
  }

  NvBufSurfaceParams invalid_params = input_params;
  invalid_params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  if (hm::stitcher::unpackRgb10A2ToHalf4(&invalid_params, device_half, half_pitch, stream) != cudaErrorInvalidValue ||
      !hm::stitcher::isRgb10A2ColorFormat(NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020) ||
      hm::stitcher::isRgb10A2ColorFormat(NVBUF_COLOR_FORMAT_RGBA)) {
    std::cerr << "RGB10A2 format validation failed\n";
    ok = false;
  }

  ok = expect_ungraded_quad(stream) && ok;
  // The turns a calibration is saved with are a few degrees; the quarter and half turns say which way the
  // picture goes and about which point, on a square canvas and on one that is not.
  ok = ok && check_turn(64, 32, 0.0, stream) && check_turn(9, 9, 90.0, stream) && check_turn(9, 9, -90.0, stream) &&
      check_turn(9, 5, 180.0, stream) && check_turn(64, 32, 3.0, stream) && check_turn(64, 32, -1.5, stream) &&
      check_turn(61, 33, 7.25, stream);

  cudaStreamDestroy(stream);
  hm::gpu::FreeDeviceReady(device_rgba);
  hm::gpu::FreeDeviceReady(device_half);
  hm::gpu::FreeDeviceReady(device_packed);
  return ok ? 0 : 1;
}
