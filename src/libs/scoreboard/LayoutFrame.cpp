#include "hstream/src/libs/scoreboard/LayoutFrame.h"

#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/scoreboard/CameraRegion.h"
#include "hstream/src/libs/scoreboard/LayoutFrameSource.h"
#include "hstream/src/libs/scoreboard/ScoreboardRectangle.h"
#include "hstream/src/libs/stitching/CalibrationImageLimits.h"
#include "hstream/src/libs/stitching/ScoreboardSelector.h"

#include <png.h>

#include <opencv2/imgproc.hpp>
#include <cmath>
#include <cstring>
#include <limits>

namespace hm::scoreboard {
namespace {
using Polygon = std::array<std::array<float, 2>, 4>;
using Selector = stitching::ScoreboardSelector;
using Cancel = std::function<bool()>;

absl::StatusOr<Polygon> PolygonFromYaml(const YAML::Node& node) {
  Polygon polygon;
  if (!node.IsSequence() || node.size() != polygon.size())
    return absl::FailedPreconditionError("Select the four scoreboard corners first");
  for (size_t i = 0; i < polygon.size(); ++i) {
    if (!node[i].IsSequence() || node[i].size() != 2)
      return absl::InvalidArgumentError("A scoreboard corner needs two coordinates");
    polygon[i] = {node[i][0].as<float>(), node[i][1].as<float>()};
  }
  return polygon;
}

absl::StatusOr<media::VideoStill> Rectify(
    const cv::Mat& rgba,
    const Polygon& polygon,
    Orientation flip,
    int limit,
    int64_t time,
    const Cancel& cancelled) {
  std::array<cv::Point2f, 4> points;
  for (size_t i = 0; i < points.size(); ++i)
    points[i] = {polygon[i][0], polygon[i][1]};
  // The same average opposing edge lengths as the Program perspective plan.
  const double w = 1 + (cv::norm(points[0] - points[1]) + cv::norm(points[2] - points[3])) / 2;
  const double h = 1 + (cv::norm(points[1] - points[2]) + cv::norm(points[3] - points[0])) / 2;
  const double scale = std::min(1.0, limit / std::max(w, h));
  const int width = std::max(2, static_cast<int>(std::lround(w * scale)));
  const int height = std::max(2, static_cast<int>(std::lround(h * scale)));
  const auto rectangle = RectangleCorners(width, height, flip);
  media::VideoStill output{int(std::lround(w)), int(std::lround(h)), width, height, time, {}};
  output.rgba.resize(size_t(width) * height * 4);
  cv::Mat image(height, width, CV_8UC4, output.rgba.data());
  cv::warpPerspective(rgba, image, cv::getPerspectiveTransform(points, rectangle), image.size(), cv::INTER_LINEAR);
  if (cancelled && cancelled())
    return absl::CancelledError("Scoreboard layout frame cancelled");
  return output;
}

struct SnapshotInput {
  const std::string& bytes;
  const Cancel& cancelled;
  size_t offset = 0;
  bool stopped = false;
};

void ReadSnapshotBytes(png_structp png, png_bytep out, png_size_t count) {
  auto* input = static_cast<SnapshotInput*>(png_get_io_ptr(png));
  if (input->cancelled && input->cancelled()) {
    input->stopped = true;
    png_error(png, "Scoreboard snapshot read cancelled");
  }
  if (count > input->bytes.size() - input->offset)
    png_error(png, "Truncated scoreboard snapshot");
  std::memcpy(out, input->bytes.data() + input->offset, count);
  input->offset += count;
}

struct PngReader {
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  png_infop info = png ? png_create_info_struct(png) : nullptr;
  ~PngReader() {
    png_destroy_read_struct(&png, &info, nullptr);
  }
};

// Keep the libpng jump target inside this function. The caller owns the PNG
// reader, scanline and crop, so errors and cancellation release all three.
absl::Status ReadBoardRows(
    const PngReader& reader,
    SnapshotInput& input,
    int width,
    int height,
    const CameraRegion& region,
    uint8_t* row,
    cv::Mat& crop) {
  auto* png = reader.png;
  auto* info = reader.info;
  if (setjmp(png_jmpbuf(png))) {
    if (input.stopped)
      return absl::CancelledError("Scoreboard layout frame cancelled");
    return absl::DataLossError("Could not decode the scoreboard calibration PNG");
  }
  png_set_read_fn(png, &input, ReadSnapshotBytes);
  png_set_user_limits(png, stitching::kMaximumCalibrationImageDimension, stitching::kMaximumCalibrationImageDimension);
  // Decode image samples only. Skipping text and profiles also avoids retaining
  // expanded metadata alongside the crop. libpng still checks the chunk CRCs.
  png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_NEVER, nullptr, -1);
  png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_AS_DEFAULT, nullptr, 0);
  png_set_crc_action(png, PNG_CRC_ERROR_QUIT, PNG_CRC_ERROR_QUIT);
  png_read_info(png, info);
  if (png_get_image_width(png, info) != unsigned(width) || png_get_image_height(png, info) != unsigned(height))
    return absl::DataLossError("Scoreboard calibration PNG dimensions changed");
  const int type = png_get_color_type(png, info);
  if (png_get_bit_depth(png, info) == 16)
    png_set_strip_16(png);
  if (type == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb(png);
  if (type == PNG_COLOR_TYPE_GRAY && png_get_bit_depth(png, info) < 8)
    png_set_expand_gray_1_2_4_to_8(png);
  if (!(type & PNG_COLOR_MASK_COLOR))
    png_set_gray_to_rgb(png);
  // Match the previous IMREAD_COLOR preview: ignore transparency and return opaque RGBA.
  png_set_strip_alpha(png);
  png_set_filler(png, 0xff, PNG_FILLER_AFTER);
  const int passes = png_set_interlace_handling(png);
  png_read_update_info(png, info);
  if (png_get_rowbytes(png, info) != size_t(width) * 4 || png_get_bit_depth(png, info) != 8)
    return absl::DataLossError("Unsupported scoreboard calibration PNG format");
  const size_t stride = size_t(region.width) * 4;
  for (int pass = 0; pass < passes; ++pass) {
    for (int y = 0; y < height; ++y) {
      if (input.cancelled && input.cancelled())
        return absl::CancelledError("Scoreboard layout frame cancelled");
      if (y < region.top || y >= region.top + region.height) {
        png_read_row(png, nullptr, nullptr);
        continue;
      }
      auto* target = crop.ptr(y - region.top);
      auto* slice = row + size_t(region.left) * 4;
      if (pass)
        std::memcpy(slice, target, stride); // Adam7 refines the previous pass in place.
      png_read_row(png, row, nullptr);
      std::memcpy(target, slice, stride);
    }
  }
  png_read_end(png, nullptr);
  return absl::OkStatus();
}

absl::StatusOr<cv::Mat> ReadBoardCrop(
    const Selector::CanvasSnapshot& canvas,
    const CameraRegion& region,
    int64_t max_pixels,
    const Cancel& cancelled) {
  if (int64_t(region.width) * region.height > max_pixels ||
      std::max(region.width, region.height) >= std::numeric_limits<int16_t>::max())
    return absl::ResourceExhaustedError("The selected scoreboard region is too large to preview");
  PngReader reader;
  if (!reader.info)
    return absl::ResourceExhaustedError("Cannot allocate the scoreboard PNG reader");
  SnapshotInput input{canvas.png_bytes, cancelled};
  std::vector<uint8_t> row(size_t(canvas.width) * 4);
  cv::Mat crop(region.height, region.width, CV_8UC4);
  HM_RETURN_IF_ERROR(ReadBoardRows(reader, input, canvas.width, canvas.height, region, row.data(), crop));
  return crop;
}

absl::StatusOr<media::VideoStill> CameraFrame(
    const std::filesystem::path& game,
    const YAML::Node& camera,
    int64_t time,
    int limit,
    int64_t max_pixels,
    Orientation flip,
    const Cancel& cancelled) {
  const auto dimensions = camera["source_dimensions"];
  if (!dimensions.IsSequence() || dimensions.size() != 2)
    return absl::FailedPreconditionError("Select the camera scoreboard corners first");
  const int width = dimensions[0].as<int>(), height = dimensions[1].as<int>();
  Polygon polygon;
  HM_ASSIGN_OR_RETURN(polygon, PolygonFromYaml(camera["polygon"]));
  CameraRegion region;
  HM_ASSIGN_OR_RETURN(region, MakeCameraRegion(polygon, width, height, 2));
  const int64_t ms = camera["operation_timeout_ms"].as<int64_t>();
  if (ms <= 0 || ms > INT64_MAX / 1000000)
    return absl::InvalidArgumentError("Invalid camera preview timeout");
  const int64_t timeout = ms * 1000000;
  LayoutCameraSource selected;
  HM_ASSIGN_OR_RETURN(selected, SelectLayoutCameraSource(game, camera, time, width, height, timeout, cancelled));
  media::VideoStill frame;
  HM_ASSIGN_OR_RETURN(
      frame,
      media::ReadVideoStill(
          selected.source,
          selected.live,
          time - selected.chapter_start_ns,
          limit,
          max_pixels,
          timeout,
          cancelled,
          media::VideoStillRegion{region.left, region.top, region.width, region.height}));
  if (frame.source_width != width || frame.source_height != height || frame.width != region.width ||
      frame.height != region.height)
    return absl::FailedPreconditionError("Scoreboard camera dimensions changed; select its corners again");
  if (frame.time_ns < 0 || frame.time_ns > INT64_MAX - selected.chapter_start_ns)
    return absl::OutOfRangeError("Scoreboard frame time overflow");
  return Rectify(
      cv::Mat(frame.height, frame.width, CV_8UC4, frame.rgba.data()),
      region.polygon,
      flip,
      limit,
      selected.chapter_start_ns + frame.time_ns,
      cancelled);
}
} // namespace

absl::StatusOr<LayoutCameraSource> SelectLayoutCameraSource(
    const std::filesystem::path& game,
    const YAML::Node& camera,
    int64_t time,
    int width,
    int height,
    int64_t timeout,
    const Cancel& cancelled) {
  if (time < 0)
    return absl::InvalidArgumentError("Scoreboard preview time must be nonnegative");
  const auto uri = camera["uri"];
  const auto files = camera["files"];
  if (!uri.IsDefined() || !files.IsSequence() || (uri.IsNull() && !files.size()) || (!uri.IsNull() && files.size()))
    return absl::InvalidArgumentError("Choose one live or recorded scoreboard camera");
  const bool live = !uri.IsNull();
  std::string source;
  int64_t chapter_start = 0;
  if (live) {
    if (time)
      return absl::InvalidArgumentError("A live scoreboard camera cannot seek");
    source = uri.as<std::string>();
  } else {
    for (const auto& file : files) {
      const auto path = game / file.as<std::string>();
      media::Mp4VideoTrack track;
      HM_ASSIGN_OR_RETURN(track, media::ReadMp4VideoTrack(path, timeout, cancelled));
      if (track.width != width || track.height != height)
        return absl::FailedPreconditionError("Scoreboard camera dimensions changed; select its corners again");
      if (track.duration_ns <= 0 || chapter_start > INT64_MAX - track.duration_ns)
        return absl::OutOfRangeError("Scoreboard recording duration overflow");
      if (time - chapter_start < track.duration_ns) {
        source = path.string();
        break;
      }
      chapter_start += track.duration_ns;
    }
    if (source.empty())
      return absl::OutOfRangeError("Time exceeds the scoreboard recording");
  }
  return LayoutCameraSource{source, live, chapter_start};
}

absl::StatusOr<Polygon> SelectedLayoutPolygon(
    const std::optional<Selector::Polygon>& saved,
    const YAML::Node& scoreboard,
    int width,
    int height) {
  if (!saved || Selector::IsDisabled(*saved))
    return absl::FailedPreconditionError("Select the scoreboard corners in this game's panorama first");
  // A missing single-source still has no header. Its decoder validates the
  // ordered points against its actual display size before requesting any pixels.
  if (width == 0 && height == 0)
    width = height = stitching::kMaximumCalibrationImageDimension;
  Selector::Polygon selection;
  HM_ASSIGN_OR_RETURN(selection, Selector::ValidateAndOrder(*saved, width, height));
  Polygon polygon;
  for (size_t i = 0; i < polygon.size(); ++i)
    polygon[i] = {static_cast<float>(selection[i].x), static_cast<float>(selection[i].y)};
  if (const auto supplied = scoreboard["perspective_polygon"]; supplied && !supplied.IsNull()) {
    Polygon effective;
    HM_ASSIGN_OR_RETURN(effective, PolygonFromYaml(supplied));
    if (effective != polygon)
      return absl::AbortedError("Scoreboard corners changed; reopen the layout editor");
  }
  return polygon;
}

absl::StatusOr<media::VideoStill> ReadLayoutFrame(
    const std::filesystem::path& game,
    const YAML::Node& scoreboard,
    int64_t time,
    const Cancel& cancelled,
    const LayoutFrameProgramInputs* program_inputs,
    std::optional<int64_t> playback_start_ns,
    LayoutFrameOrigin* origin) {
  try {
    if (game.empty() || time < 0)
      return absl::InvalidArgumentError("Choose a game and a nonnegative scoreboard camera time");
    if (cancelled && cancelled())
      return absl::CancelledError("Scoreboard layout frame cancelled");
    const auto camera = scoreboard["camera"];
    const int preview_limit = camera["preview_max_dimension"].as<int>();
    const int64_t max_pixels = camera["preview_max_source_pixels"].as<int64_t>();
    if (preview_limit < 2 || preview_limit > 8192 || max_pixels < 4 || max_pixels > INT_MAX / 4)
      return absl::InvalidArgumentError("Invalid scoreboard preview image bounds");
    const int limit = std::min(preview_limit, kMaximumLayoutDimension);
    const auto finish = [origin](absl::StatusOr<media::VideoStill> frame, LayoutFrameOrigin selected) {
      if (frame.ok() && origin)
        *origin = selected;
      return frame;
    };
    const Orientation flip{scoreboard["flip_horizontal"].as<bool>(), scoreboard["flip_vertical"].as<bool>()};
    if (camera["enabled"].as<bool>())
      return finish(
          CameraFrame(game, camera, time, limit, max_pixels, flip, cancelled), LayoutFrameOrigin::kScoreboardCamera);

    Selector::CanvasInspection source;
    HM_ASSIGN_OR_RETURN(source, Selector::InspectCanvas(game, cancelled, true));
    int64_t game_time;
    HM_ASSIGN_OR_RETURN(game_time, LayoutGameTime(source, playback_start_ns));
    const auto verify_source = [&]() -> absl::Status {
      Selector::CanvasInspection current;
      HM_ASSIGN_OR_RETURN(current, Selector::InspectCanvas(game, cancelled, true));
      if (current.generation.hugin_generation != source.generation.hugin_generation ||
          current.generation.stitched_output_generation != source.generation.stitched_output_generation ||
          current.generation.snapshot_identity != source.generation.snapshot_identity ||
          current.retained_input != source.retained_input || current.mask_time_ns != source.mask_time_ns ||
          current.single_source != source.single_source || YAML::Dump(current.config) != YAML::Dump(source.config))
        return absl::AbortedError("Scoreboard geometry or source changed during frame capture");
      return absl::OkStatus();
    };
    if (source.generation.snapshot_identity.empty()) {
      Polygon polygon;
      HM_ASSIGN_OR_RETURN(
          polygon, SelectedLayoutPolygon(source.configured_selection, scoreboard, source.width, source.height));
      const auto ms = camera["operation_timeout_ms"].as<int64_t>();
      if (ms <= 0 || ms > INT64_MAX / 1000000)
        return absl::InvalidArgumentError("Invalid scoreboard source preview timeout");
      LayoutFrameCrop crop;
      HM_ASSIGN_OR_RETURN(
          crop,
          MakeLayoutFrameCrop(
              game, source, polygon, program_inputs, limit, max_pixels, ms * 1000000, cancelled, game_time));
      HM_RETURN_IF_ERROR(verify_source());
      const bool live = source.single_source.rfind("rtsp://", 0) == 0 || source.single_source.rfind("rtsps://", 0) == 0;
      const auto selected = source.mask_time_ns ? LayoutFrameOrigin::kRinkMask
          : live                                ? LayoutFrameOrigin::kLive
                                                : LayoutFrameOrigin::kPlaybackStart;
      return finish(Rectify(crop.rgba, crop.polygon, flip, limit, crop.time_ns, cancelled), selected);
    }
    Selector::CanvasSnapshot canvas;
    HM_ASSIGN_OR_RETURN(canvas, Selector::CaptureEncodedCanvas(game, true, cancelled));
    if (canvas.generation.snapshot_identity != source.generation.snapshot_identity ||
        canvas.generation.stitched_output_generation != source.generation.stitched_output_generation)
      return absl::AbortedError("The saved rink-mask frame changed during capture");
    if (uint64_t(canvas.width) * canvas.height > stitching::kMaximumCalibrationImagePixels ||
        unsigned(canvas.width) > stitching::kMaximumCalibrationImageDimension ||
        unsigned(canvas.height) > stitching::kMaximumCalibrationImageDimension)
      return absl::ResourceExhaustedError("Panorama exceeds the calibration image dimensions");
    Polygon polygon;
    HM_ASSIGN_OR_RETURN(
        polygon, SelectedLayoutPolygon(canvas.configured_selection, scoreboard, canvas.width, canvas.height));
    CameraRegion region;
    HM_ASSIGN_OR_RETURN(region, MakeCameraRegion(polygon, canvas.width, canvas.height, 1));
    cv::Mat rgba;
    HM_ASSIGN_OR_RETURN(rgba, ReadBoardCrop(canvas, region, max_pixels, cancelled));
    HM_RETURN_IF_ERROR(verify_source());
    return finish(
        Rectify(rgba, region.polygon, flip, limit, source.mask_time_ns.value_or(0), cancelled),
        LayoutFrameOrigin::kRinkMask);
  } catch (const YAML::Exception& e) {
    return absl::InvalidArgumentError(e.what());
  } catch (const cv::Exception& e) {
    return absl::DataLossError(e.what());
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Cannot allocate the scoreboard layout frame");
  }
}
} // namespace hm::scoreboard
