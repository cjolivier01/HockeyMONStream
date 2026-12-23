#include "hstream/src/libs/program/PreviewFrameCapture.h"

#include <unistd.h>

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <filesystem>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "hstream/src/libs/program/FrameGeometry.h"

namespace hm::program {
namespace {
// A record is one line, and its fields are separated by spaces: a message keeps its words.
std::string OneLine(std::string text) {
  std::replace_if(text.begin(), text.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
  return text;
}
std::string Refused(const char* how, const std::string& channel, const std::string& path, const std::string& message) {
  return std::string("runtime preview frame ") + how + " channel=" + channel + " path=" + path +
      (message.empty() ? std::string() : " message=" + OneLine(message)) + "\n";
}
} // namespace

PreviewFrameLevel PreviewFrameCaptureLevel(unsigned width, unsigned height, size_t maximum_bytes) {
  if (!width || !height || maximum_bytes < 4)
    return {0, 0, 0};
  const uint64_t pixels = maximum_bytes / 4;
  for (unsigned level = 0;; ++level) {
    const unsigned w = std::max(1u, width >> std::min(level, 31u)), h = std::max(1u, height >> std::min(level, 31u));
    if (uint64_t(w) * h <= pixels)
      return {level, w, h};
  }
}

PresentedFrames::PresentedFrames(size_t capacity) : entries_(std::max<size_t>(capacity, 1)) {}
void PresentedFrames::Remember(GstClockTime time, const preview::CaptureMetadata& metadata) {
  entries_[next_] = {time, metadata};
  next_ = (next_ + 1) % entries_.size();
}
std::optional<preview::CaptureMetadata> PresentedFrames::Find(GstClockTime time) const {
  if (!GST_CLOCK_TIME_IS_VALID(time))
    return std::nullopt;
  // From the oldest picture on. A timeline's times rise, so one timeline holds a time once.
  for (size_t index = 0; index < entries_.size(); ++index) {
    const auto& entry = entries_[(next_ + index) % entries_.size()];
    if (entry.time == time)
      return entry.metadata;
  }
  return std::nullopt;
}
void PresentedFrames::Clear() {
  for (auto& entry : entries_)
    entry = {};
  next_ = 0;
}

bool PreviewCaptureMetadataEnabled() {
  return g_strcmp0(g_getenv("HSTREAM_PREVIEW_CAPTURE_METADATA"), "1") == 0;
}

absl::StatusOr<preview_overlay::PlayCropperTransform> ProgramCaptureCrop(
    size_t panorama_width,
    size_t panorama_height,
    size_t output_width,
    size_t output_height,
    const std::optional<BBox>& crop,
    bool no_crop,
    float fixed_edge_rotation_angle_left,
    float fixed_edge_rotation_angle_right) {
  // The default runner's panorama carries its metadata in its own pixels, so
  // the metadata's size is the panorama's.
  const auto tracking = playcropper::ResolveTrackingBox(
      panorama_width, panorama_height, panorama_width, panorama_height, output_width, output_height, crop);
  if (!tracking.ok())
    return tracking.status();
  const auto geometry = playcropper::CalculateFrameTransformGeometry(
      panorama_width,
      panorama_height,
      *tracking,
      no_crop,
      fixed_edge_rotation_angle_left,
      fixed_edge_rotation_angle_right);
  preview_overlay::PlayCropperTransform transform{
      static_cast<float>(panorama_width),
      static_cast<float>(panorama_height),
      static_cast<float>(panorama_width),
      static_cast<float>(panorama_height),
      geometry.source_rect.left,
      geometry.source_rect.top,
      geometry.anchor_point.x,
      geometry.anchor_point.y,
      geometry.crop_box.left,
      geometry.crop_box.top,
      geometry.crop_box.width(),
      geometry.crop_box.height(),
      static_cast<float>(output_width),
      static_cast<float>(output_height),
      geometry.angle,
      // This runner changes no object metadata and draws no player layer into Program's pixels.
      false};
  transform.fixed_edge_rotation_left = fixed_edge_rotation_angle_left;
  transform.fixed_edge_rotation_right = fixed_edge_rotation_angle_right;
  transform.rotation_controls_valid = true;
  return transform;
}

std::string PreviewFrameUnavailable(const std::string& channel, const std::string& path, const std::string& message) {
  return Refused("unavailable", channel, path, message);
}

std::vector<std::string> AnswerPreviewFrameCapture(
    const std::string& channel,
    const std::string& path,
    const absl::StatusOr<PreviewFrameCapture>& captured,
    uint64_t generation,
    const std::optional<preview::CaptureMetadata>& metadata) {
  if (!captured.ok())
    return {PreviewFrameUnavailable(channel, path, std::string(captured.status().message()))};
  const auto& picture = *captured;
  if (!picture.width || !picture.height ||
      picture.rgba.size() != static_cast<size_t>(picture.width) * picture.height * 4u)
    return {Refused("failed", channel, path, "invalid GPU diagnostic frame")};
  try {
    const std::filesystem::path output(path);
    if (!output.is_absolute() || !output.has_parent_path() || !std::filesystem::is_directory(output.parent_path()))
      return {Refused("failed", channel, path, "output directory is unavailable")};
    // The matrix borrows the picture's bytes, which the conversion only reads.
    const cv::Mat source(
        static_cast<int>(picture.height),
        static_cast<int>(picture.width),
        CV_8UC4,
        const_cast<uint8_t*>(picture.rgba.data()));
    cv::Mat bgr;
    cv::cvtColor(source, bgr, cv::COLOR_RGBA2BGR);
    if (!cv::imwrite(output.string(), bgr))
      return {Refused("failed", channel, path, "diagnostic image write failed")};
  } catch (const std::exception& error) {
    return {Refused("failed", channel, path, error.what())};
  }
  std::vector<std::string> records{
      "runtime preview frame channel=" + channel + " path=" + path + " width=" + std::to_string(picture.width) +
      " height=" + std::to_string(picture.height) + "\n"};
  if (!picture.current || !GST_CLOCK_TIME_IS_VALID(picture.time))
    return records;
  records.push_back(
      "runtime preview frame identity channel=" + channel + " path=" + path +
      " generation=" + std::to_string(generation) + " pipeline-pts-ns=" + std::to_string(picture.time) + "\n");
  if (metadata) {
    preview::CaptureContext context;
    context.interface = "qt";
    context.run = "native-pid:" + std::to_string(getpid());
    context.channel = channel;
    context.renderer_generation = generation;
    context.source_pts = picture.time;
    context.path = path;
    // Emitted by the explicit capture command alone. The pair and the crop
    // are the ones the owner recorded for the picture of this very time.
    records.push_back("HSTREAM_PREVIEW_CAPTURE " + preview::CaptureReceipt(context, *metadata) + "\n");
  }
  return records;
}

} // namespace hm::program
