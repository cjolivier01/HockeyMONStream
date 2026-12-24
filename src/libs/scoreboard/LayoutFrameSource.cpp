#include "hstream/src/libs/scoreboard/LayoutFrameSource.h"

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/scoreboard/LayoutRecording.h"
#include "hstream/src/libs/scoreboard/ScoreboardMapFrame.h"
#include "hstream/src/libs/stitching/CalibrationImageLimits.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/InputLens.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

#include <sys/stat.h>
#include <tiffio.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>

namespace hm::scoreboard {
namespace {
namespace fs = std::filesystem;
using Canvas = stitching::ScoreboardSelector::CanvasInspection;
using Polygon = std::array<std::array<float, 2>, 4>;
using Cancel = std::function<bool()>;

using Tiff = std::unique_ptr<TIFF, decltype(&TIFFClose)>;

Tiff OpenTiff(const Canvas& canvas) {
  if (!canvas.panorama_tiff)
    return {nullptr, &TIFFClose};
  const auto path = "/proc/self/fd/" + std::to_string(fileno(canvas.panorama_tiff.get()));
  return {TIFFOpen(path.c_str(), "rm"), &TIFFClose};
}

struct TiffLayout {
  uint16_t bits = 0, samples = 0;
  uint32_t rows_per_strip = 0;
  size_t stride = 0;
};

absl::StatusOr<TiffLayout> TiffHeader(const Canvas& canvas, TIFF* tiff) {
  if (!tiff)
    return absl::DataLossError("Cannot read the calibrated panorama TIFF");
  TiffLayout pixels;
  auto& [bits, samples, rows, stride] = pixels;
  uint32_t w = 0, h = 0;
  uint16_t planar = 0, photo = 0, orientation = 0, format = 0;
  TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &w);
  TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &h);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, &planar);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_PHOTOMETRIC, &photo);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_ORIENTATION, &orientation);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &format);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_ROWSPERSTRIP, &rows);
  if (w != unsigned(canvas.width) || h != unsigned(canvas.height) || TIFFIsTiled(tiff) || (bits != 8 && bits != 16) ||
      (samples != 3 && samples != 4) || planar != PLANARCONFIG_CONTIG || photo != PHOTOMETRIC_RGB ||
      orientation != ORIENTATION_TOPLEFT || format != SAMPLEFORMAT_UINT)
    return absl::FailedPreconditionError("Calibrated panorama TIFF geometry or pixel format does not match the canvas");
  float xpos = 0, ypos = 0, xres = 0, yres = 0;
  const bool has_x = TIFFGetField(tiff, TIFFTAG_XPOSITION, &xpos);
  const bool has_y = TIFFGetField(tiff, TIFFTAG_YPOSITION, &ypos);
  if (has_x != has_y ||
      ((has_x || has_y) &&
       (!TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &xres) || !TIFFGetField(tiff, TIFFTAG_YRESOLUTION, &yres) ||
        !(xres > 0 && yres > 0))))
    return absl::DataLossError("Calibrated panorama TIFF placement is incomplete");
  if (!(std::abs(xpos * xres - canvas.origin_x) <= 0.51f && std::abs(ypos * yres - canvas.origin_y) <= 0.51f))
    return absl::FailedPreconditionError("Calibrated panorama TIFF origin does not match the current mapping canvas");
  stride = size_t(w) * samples * (bits / 8);
  if (!rows || TIFFScanlineSize64(tiff) != stride || uint64_t(stride) * std::min(rows, h) > 64ULL * 1024 * 1024)
    return absl::ResourceExhaustedError("Calibrated panorama TIFF strip exceeds the preview budget");
  return pixels;
}

// Read strips intersecting the board, starting at a strip boundary for compression.
absl::StatusOr<cv::Mat> TiffCrop(
    const fs::path& game,
    const Canvas& canvas,
    const cv::Rect& roi,
    const Cancel& cancelled) {
  FILE* src = canvas.panorama_tiff.get();
  struct stat before{};
  if (fstat(fileno(src), &before) || !S_ISREG(before.st_mode))
    return absl::FailedPreconditionError("Missing calibrated panorama TIFF");
  auto tiff = OpenTiff(canvas);
  TiffLayout pixels;
  HM_ASSIGN_OR_RETURN(pixels, TiffHeader(canvas, tiff.get()));
  const auto [bits, samples, rows, stride] = pixels;
  cv::Mat crop(roi.height, roi.width, CV_8UC4);
  std::vector<uint16_t> row((stride + 1) / 2);
  for (uint32_t y = uint32_t(roi.y) / rows * rows; y < unsigned(roi.y + roi.height); ++y) {
    if (cancelled && cancelled())
      return absl::CancelledError("Scoreboard frame cancelled");
    if (y % rows == 0 && TIFFRawStripSize64(tiff.get(), y / rows) > 64ULL * 1024 * 1024)
      return absl::ResourceExhaustedError("Compressed panorama TIFF strip exceeds the preview budget");
    if (TIFFReadScanline(tiff.get(), row.data(), y) < 0)
      return absl::DataLossError("Cannot decode the scoreboard region of the panorama TIFF");
    if (y < unsigned(roi.y))
      continue;
    auto* out = crop.ptr<cv::Vec4b>(y - roi.y);
    for (int x = 0; x < roi.width; ++x) {
      const auto i = size_t(x + roi.x) * samples;
      for (int c = 0; c < 3; ++c)
        out[x][c] = bits == 8 ? reinterpret_cast<const uint8_t*>(row.data())[i + c] : row[i + c] >> 8;
      out[x][3] = 255;
    }
  }
  const LayoutFileSnapshot snapshot{game / "_hockeymon/panorama.tif", before};
  HM_RETURN_IF_ERROR(snapshot.Verify(src));
  return crop;
}

struct SingleSource {
  std::vector<std::string> names;
  std::optional<LayoutRecording> recording;
  std::vector<LayoutFileSnapshot> previous;
  media::VideoStillSize size{};
  std::string path;
  int64_t chapter_start = 0;
  bool live = false;
  absl::Status Verify() const {
    for (const auto& snapshot : previous)
      HM_RETURN_IF_ERROR(snapshot.Verify());
    return recording ? recording->Verify() : absl::OkStatus();
  }
};
absl::StatusOr<SingleSource> SelectSingleSource(
    const fs::path& game,
    const Canvas& canvas,
    const LayoutFrameProgramInputs* inputs,
    int64_t time,
    int64_t max_pixels,
    int64_t timeout,
    const Cancel& cancelled) {
  SingleSource source;
  for (const auto& entry : canvas.config["game"]["videos"]) {
    if (entry.second.IsScalar() && !entry.second.as<std::string>().empty())
      source.names.push_back(entry.second.as<std::string>());
    if (entry.second.IsSequence())
      for (const auto& chapter : entry.second)
        source.names.push_back(chapter.as<std::string>());
  }
  auto files = source.names;
  if (inputs) {
    const auto it = inputs->sources.find("single");
    if (it == inputs->sources.end() || it->second.size() != files.size() || inputs->sources.size() != 1)
      return absl::FailedPreconditionError("The authorized single Program playlist does not match the saved recording");
    files = it->second;
  }
  for (size_t i = 0; i < files.size(); ++i) {
    const auto& name = files[i];
    if (name.rfind("rtsp://", 0) == 0 || name.rfind("rtsps://", 0) == 0) {
      if (files.size() != 1)
        return absl::InvalidArgumentError("Choose one live Program camera or an ordered recording playlist");
      source.path = name;
      source.live = true;
      return source;
    }
    LayoutRecording chosen;
    HM_ASSIGN_OR_RETURN(chosen, LayoutRecording::Open(game / name));
    HM_ASSIGN_OR_RETURN(source.size, media::ProbeVideoStill(chosen.url(), max_pixels, timeout, cancelled));
    const auto duration = source.size.duration_ns;
    if (!duration && time != source.chapter_start && i + 1 < files.size())
      return absl::FailedPreconditionError("The Program chapter has no reliable video duration");
    if (!duration || time - source.chapter_start < *duration) {
      source.recording = std::move(chosen);
      source.path = source.recording->url();
      HM_RETURN_IF_ERROR(source.Verify());
      return source;
    }
    source.previous.push_back(chosen.snapshot);
    source.chapter_start += *duration;
  }
  return absl::OutOfRangeError("The selected time is past the end of the Program recording");
}

absl::StatusOr<LayoutFrameCrop> SingleCrop(
    const fs::path& game,
    const Canvas& canvas,
    const Polygon& polygon,
    const LayoutFrameProgramInputs* inputs,
    int limit,
    int64_t max_pixels,
    int64_t timeout,
    const Cancel& cancelled,
    int64_t time) {
  SingleSource source;
  HM_ASSIGN_OR_RETURN(source, SelectSingleSource(game, canvas, inputs, time, max_pixels, timeout, cancelled));
  media::FrameFlip flip;
  const auto stitching = canvas.config["stitching"];
  if (stitching.IsDefined() && stitching.IsMap()) {
    hm::stitching::CameraFrameFlips configured;
    HM_ASSIGN_OR_RETURN(configured, hm::stitching::ReadCameraFrameFlips(stitching["input_cameras"]));
    HM_ASSIGN_OR_RETURN(flip, hm::stitching::SourceFrameFlip(configured, game, source.names));
  }
  CameraRegion region;
  const auto select =
      [&](int width, int height, media::DisplayTransform display) -> absl::StatusOr<media::VideoStillRegion> {
    display = display.corrected(flip);
    const int shown_w = display.transpose ? height : width, shown_h = display.transpose ? width : height;
    if (inputs && inputs->single_width && (inputs->single_width != shown_w || inputs->single_height != shown_h))
      return absl::FailedPreconditionError("Program recording dimensions changed; select its scoreboard corners again");
    Polygon coded = polygon;
    for (auto& p : coded) {
      if (display.flip.horizontal)
        p[0] = shown_w - 1 - p[0];
      if (display.flip.vertical)
        p[1] = shown_h - 1 - p[1];
      if (display.transpose)
        std::swap(p[0], p[1]);
    }
    HM_ASSIGN_OR_RETURN(region, MakeCameraRegion(coded, width, height, 1));
    // The codec crop starts on chroma-aligned pixels. Its far edge may be odd.
    const int dx = region.left % 2, dy = region.top % 2;
    region.left -= dx;
    region.top -= dy;
    region.width += dx;
    region.height += dy;
    for (auto& p : region.polygon) {
      p[0] += dx;
      p[1] += dy;
    }
    if (std::max(region.width, region.height) >= std::numeric_limits<int16_t>::max())
      return absl::ResourceExhaustedError("The selected scoreboard region is too large to preview");
    return media::VideoStillRegion{region.left, region.top, region.width, region.height};
  };
  media::VideoStill still;
  HM_ASSIGN_OR_RETURN(
      still,
      media::ReadVideoStill(
          source.path,
          source.live,
          source.live ? 0 : time - source.chapter_start,
          limit,
          max_pixels,
          timeout,
          cancelled,
          std::nullopt,
          select));
  HM_RETURN_IF_ERROR(source.Verify());
  return LayoutFrameCrop{
      cv::Mat(still.height, still.width, CV_8UC4, still.rgba.data()).clone(),
      region.polygon,
      source.chapter_start + still.time_ns};
}
} // namespace

absl::StatusOr<int64_t> LayoutGameTime(const Canvas& canvas, std::optional<int64_t> start) {
  if (canvas.mask_time_ns)
    return *canvas.mask_time_ns;
  if (start)
    return *start >= 0 ? absl::StatusOr<int64_t>(*start)
                       : absl::InvalidArgumentError("Game start time must be nonnegative");
  const auto playback = canvas.config["playback"];
  YAML::Node seconds;
  if (playback && playback.IsMap() && playback["start_seconds"])
    seconds = playback["start_seconds"];
  else {
    hm::baseline_config::BaselineConfig baseline;
    HM_ASSIGN_OR_RETURN(baseline, hm::baseline_config::load());
    seconds = baseline.values["playback"]["start_seconds"];
  }
  const double value = seconds.as<double>();
  if (!std::isfinite(value) || value < 0 || value >= 86400)
    return absl::InvalidArgumentError("Game start time must be within one day");
  return std::llround(value * 1e9);
}

absl::StatusOr<media::VideoStillSize> ProbeSingleLayoutSource(
    const fs::path& game,
    const Canvas& canvas,
    int64_t time,
    int64_t max_pixels,
    int64_t timeout,
    const Cancel& cancelled) {
  SingleSource source;
  HM_ASSIGN_OR_RETURN(source, SelectSingleSource(game, canvas, nullptr, time, max_pixels, timeout, cancelled));
  return source.size;
}

absl::Status CheckLayoutPanoramaTiff(const stitching::ScoreboardSelector::CanvasInspection& canvas) {
  auto tiff = OpenTiff(canvas);
  return TiffHeader(canvas, tiff.get()).status();
}

absl::StatusOr<LayoutFrameCrop> MakeLayoutFrameCrop(
    const fs::path& game,
    const Canvas& canvas,
    const Polygon& polygon,
    const LayoutFrameProgramInputs* inputs,
    int limit,
    int64_t max_pixels,
    int64_t timeout,
    const Cancel& cancelled,
    int64_t time) {
  if (!canvas.single_source.empty())
    return SingleCrop(game, canvas, polygon, inputs, limit, max_pixels, timeout, cancelled, time);
  if (canvas.width < 2 || canvas.height < 2 || unsigned(canvas.width) > stitching::kMaximumCalibrationImageDimension ||
      unsigned(canvas.height) > stitching::kMaximumCalibrationImageDimension ||
      uint64_t(canvas.width) * canvas.height > stitching::kMaximumCalibrationImagePixels)
    return absl::FailedPreconditionError("Invalid calibrated scoreboard canvas dimensions");
  // The live stitcher's backward warp rotates around the centre pixel of the map union.
  const double r = -canvas.rotation * CV_PI / 180, c = std::cos(r), s = std::sin(r);
  const double cx = (canvas.width - 1) / 2.0, cy = (canvas.height - 1) / 2.0;
  Polygon raw = polygon;
  double left = canvas.width, top = canvas.height, right = 0, bottom = 0;
  for (auto& p : raw) {
    const double x = p[0] - cx, y = p[1] - cy;
    p = {float(cx + c * x + s * y), float(cy - s * x + c * y)};
    left = std::min<double>(left, p[0]);
    right = std::max<double>(right, p[0]);
    top = std::min<double>(top, p[1]);
    bottom = std::max<double>(bottom, p[1]);
  }
  const int x = std::clamp(int(std::floor(left)), 0, canvas.width - 1);
  const int y = std::clamp(int(std::floor(top)), 0, canvas.height - 1);
  const cv::Rect roi(
      x,
      y,
      std::clamp(int(std::ceil(right)), x, canvas.width - 1) - x + 1,
      std::clamp(int(std::ceil(bottom)), y, canvas.height - 1) - y + 1);
  if (int64_t(roi.width) * roi.height > max_pixels ||
      std::max(roi.width, roi.height) >= std::numeric_limits<int16_t>::max())
    return absl::ResourceExhaustedError("The selected scoreboard region is too large to preview");
  cv::Mat rgba;
  if (!canvas.retained_input.empty()) {
    stitching::RinkMaskInput input;
    HM_ASSIGN_OR_RETURN(
        input,
        stitching::LoadRinkMaskInputForConfig(
            game,
            canvas.config,
            canvas.generation.hugin_generation,
            canvas.hugin_fingerprint,
            canvas.width,
            canvas.height,
            cancelled));
    rgba.create(roi.size(), CV_8UC4);
    HM_RETURN_IF_ERROR(
        stitching::ReadRinkMaskInputRows(
            input,
            [&](uint32_t row, const void* data, size_t) {
              auto* out = rgba.ptr<uint8_t>(row - roi.y);
              if (input.description.format == "rgba8") {
                std::memcpy(out, static_cast<const uint8_t*>(data) + 4 * roi.x, 4 * roi.width);
              } else {
                const auto* bits = static_cast<const uint16_t*>(data) + 4 * roi.x;
                for (int i = 0; i < 4 * roi.width; ++i) {
                  cv::float16_t half;
                  static_assert(sizeof(half) == sizeof(bits[i]));
                  std::memcpy(&half, &bits[i], sizeof(half));
                  const float sample = float(half);
                  out[i] = sample > 0 ? static_cast<uint8_t>(std::min(sample, 255.f)) : 0;
                }
              }
              return absl::OkStatus();
            },
            cancelled,
            roi.y,
            roi.height));
  } else if (canvas.panorama_tiff) {
    HM_ASSIGN_OR_RETURN(rgba, TiffCrop(game, canvas, roi, cancelled));
  } else {
    HM_ASSIGN_OR_RETURN(
        rgba,
        ReadMappedLayoutCrop(
            game,
            canvas.generation.hugin_generation,
            roi,
            canvas.config,
            max_pixels,
            timeout,
            cancelled,
            inputs ? &inputs->sources : nullptr,
            time));
  }
  for (auto& p : raw) {
    p[0] -= x;
    p[1] -= y;
  }
  return LayoutFrameCrop{std::move(rgba), raw, time};
}
} // namespace hm::scoreboard
