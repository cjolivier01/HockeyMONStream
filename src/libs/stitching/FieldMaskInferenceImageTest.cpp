// The rink model used to be given a stitched frame that had gone through a
// file: cv::imwrite of the downloaded frame, then cv::imread(IMREAD_COLOR).
// create_field_mask now converts the frame in memory. This pins the conversion
// to that round trip, bit for bit, for each frame a stitched surface downloads
// to, and the PNG published as s.png to the bytes cv::imwrite produced.
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

#include <opencv2/imgcodecs.hpp>
#include <unistd.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using hm::stitching::field_mask_inference_image;

namespace {
bool expect(bool ok, const std::string& message) {
  if (!ok)
    std::cerr << "FAIL: " << message << '\n';
  return ok;
}

bool same_pixels(const cv::Mat& a, const cv::Mat& b) {
  if (a.type() != b.type() || a.size() != b.size() || a.empty())
    return false;
  for (int y = 0; y < a.rows; ++y)
    if (std::memcmp(a.ptr(y), b.ptr(y), static_cast<size_t>(a.cols) * a.elemSize()) != 0)
      return false;
  return true;
}

// A 10-bit code as download_image expands it for an RGB10A2 surface.
uint16_t expand10(uint32_t code) {
  return static_cast<uint16_t>((code * 65535u + 511u) / 1023u);
}
} // namespace

int main() {
  char pattern[] = "/tmp/field-mask-inference-image-XXXXXX";
  const fs::path directory = ::mkdtemp(pattern);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{directory};
  bool ok = true;

  std::vector<std::pair<std::string, cv::Mat>> frames;
  {
    // NVBUF_COLOR_FORMAT_RGBA downloads to 8-bit BGRA: every value of a color
    // channel beside every alpha, including the transparent and opaque ends.
    cv::Mat frame(256, 256, CV_8UC4);
    for (int y = 0; y < frame.rows; ++y)
      for (int x = 0; x < frame.cols; ++x)
        frame.at<cv::Vec4b>(y, x) = cv::Vec4b(x, 255 - x, (x * 7 + y * 3) & 255, y);
    frames.emplace_back("RGBA surface, 8-bit BGRA", frame);
  }
  {
    // NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 and _2020 download to 16-bit BGR
    // holding the 1024 codes expanded to sixteen bits.
    cv::Mat frame(3, 1024, CV_16UC3);
    for (int x = 0; x < frame.cols; ++x) {
      frame.at<cv::Vec3w>(0, x) = cv::Vec3w(expand10(x), expand10(1023 - x), expand10((x * 5) % 1024));
      frame.at<cv::Vec3w>(1, x) = cv::Vec3w(expand10(1023 - x), expand10((x * 5) % 1024), expand10(x));
      frame.at<cv::Vec3w>(2, x) = cv::Vec3w(expand10((x * 5) % 1024), expand10(x), expand10(1023 - x));
    }
    frames.emplace_back("RGB10A2 surface, 16-bit BGR", frame);
  }
  {
    // Every sixteen-bit value, whatever produced it.
    cv::Mat frame(256, 256, CV_16UC3);
    for (int y = 0; y < frame.rows; ++y)
      for (int x = 0; x < frame.cols; ++x) {
        const uint16_t value = static_cast<uint16_t>(y * 256 + x);
        frame.at<cv::Vec3w>(y, x) =
            cv::Vec3w(value, static_cast<uint16_t>(~value), static_cast<uint16_t>(value * 257u));
      }
    frames.emplace_back("any 16-bit BGR", frame);
  }
  {
    cv::Mat frame(64, 96, CV_8UC3);
    cv::randu(frame, cv::Scalar::all(0), cv::Scalar::all(256));
    frames.emplace_back("8-bit BGR", frame);
  }

  for (const auto& [name, frame] : frames) {
    const fs::path file = directory / "frame.png";
    ok &= expect(cv::imwrite(file.string(), frame), name + ": write the frame as the old path did");
    const cv::Mat round_trip = cv::imread(file.string(), cv::IMREAD_COLOR);
    const auto converted = field_mask_inference_image(frame);
    ok &= expect(
        converted.ok() && converted->type() == CV_8UC3 && same_pixels(*converted, round_trip),
        name + ": the image given to the rink model must equal the PNG round trip bit for bit");
    if (!converted.ok())
      continue;
    // s.png is this image, encoded in memory instead of by cv::imwrite.
    const fs::path snapshot = directory / "s.png";
    std::vector<uchar> encoded;
    ok &= expect(cv::imwrite(snapshot.string(), round_trip) && cv::imencode(".png", *converted, encoded), name);
    std::ifstream stream(snapshot, std::ios::binary);
    const std::string written{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    ok &= expect(
        !written.empty() && written == std::string(encoded.begin(), encoded.end()),
        name + ": the encoded snapshot must be the bytes cv::imwrite wrote");
  }

  ok &= expect(
      absl::IsInvalidArgument(field_mask_inference_image(cv::Mat(4, 4, CV_8UC1, cv::Scalar(1))).status()) &&
          absl::IsInvalidArgument(field_mask_inference_image(cv::Mat(4, 4, CV_16UC4, cv::Scalar::all(1))).status()) &&
          absl::IsInvalidArgument(field_mask_inference_image(cv::Mat(4, 4, CV_32FC3, cv::Scalar::all(1))).status()),
      "a frame no stitched surface downloads to is refused, not converted some other way");
  ok &= expect(!field_mask_inference_image(cv::Mat()).ok(), "an empty frame is refused");
  return ok ? 0 : 1;
}
