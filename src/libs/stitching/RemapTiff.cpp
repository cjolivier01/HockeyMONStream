#include "hstream/src/libs/stitching/RemapTiff.h"
#include <tiffio.h>
#include <cmath>
#include <memory>
#include <vector>
namespace hm::stitching {
namespace {
constexpr uint64_t kMaximumPixels = 256ULL * 1024 * 1024;
constexpr int kMaximumDimension = 65536;

using Tiff = std::unique_ptr<TIFF, decltype(&TIFFClose)>;

absl::Status invalid(const std::string& message) {
  return absl::FailedPreconditionError("Stitching remap: " + message);
}

} // namespace

absl::Status ValidateRemapSize(cv::Size size) {
  if (size.width <= 0 || size.height <= 0 || size.width > kMaximumDimension || size.height > kMaximumDimension ||
      static_cast<uint64_t>(size.width) * size.height > kMaximumPixels)
    return invalid("mapping dimensions exceed bounds");
  return absl::OkStatus();
}

static absl::StatusOr<cv::Size> tiff_size(TIFF* tiff) {
  uint32_t width = 0, height = 0;
  if (!TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width) || !TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height) ||
      width > kMaximumDimension || height > kMaximumDimension)
    return invalid("missing or oversized TIFF dimensions");
  cv::Size size(static_cast<int>(width), static_cast<int>(height));
  const auto status = ValidateRemapSize(size);
  if (!status.ok())
    return status;
  return size;
}

absl::StatusOr<RemapPlacement> ReadRemapPlacement(const std::filesystem::path& path) {
  Tiff tiff(TIFFOpen(path.c_str(), "r"), &TIFFClose);
  if (!tiff)
    return invalid("cannot open placement TIFF " + path.string());
  auto size = tiff_size(tiff.get());
  if (!size.ok())
    return size.status();
  float x = 0, y = 0, rx = 0, ry = 0;
  if (!TIFFGetField(tiff.get(), TIFFTAG_XPOSITION, &x) || !TIFFGetField(tiff.get(), TIFFTAG_YPOSITION, &y) ||
      !TIFFGetField(tiff.get(), TIFFTAG_XRESOLUTION, &rx) || !TIFFGetField(tiff.get(), TIFFTAG_YRESOLUTION, &ry) ||
      !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(rx) || !std::isfinite(ry) || rx <= 0 || ry <= 0)
    return invalid("invalid placement TIFF offsets/resolution");
  // The production placement reader multiplies these TIFF float tags as floats.
  const float px = x * rx, py = y * ry;
  if (!std::isfinite(px) || !std::isfinite(py) || std::abs(px) > 4.0 * kMaximumDimension ||
      std::abs(py) > 4.0 * kMaximumDimension)
    return invalid("placement offset exceeds bounds");
  return RemapPlacement{{px, py}, *size};
}

absl::StatusOr<cv::Size> NormalizeRemapPlacements(std::array<RemapPlacement, 2>* placements) {
  // Production keeps TIFF positions, normalized offsets and extent arithmetic
  // in float. Widening before subtracting/adding can put an integer boundary
  // just below its validated size (13009.999877 instead of 13010 on real maps).
  const float min_x =
      std::min(static_cast<float>((*placements)[0].position.x), static_cast<float>((*placements)[1].position.x));
  const float min_y =
      std::min(static_cast<float>((*placements)[0].position.y), static_cast<float>((*placements)[1].position.y));
  float width = 0, height = 0;
  for (auto& placement : *placements) {
    auto status = ValidateRemapSize(placement.size);
    if (!status.ok())
      return status;
    placement.position.x = static_cast<float>(placement.position.x) - min_x;
    placement.position.y = static_cast<float>(placement.position.y) - min_y;
    if (!std::isfinite(placement.position.x) || !std::isfinite(placement.position.y))
      return invalid("nonfinite mapping placement");
    width = std::max(width, static_cast<float>(placement.position.x) + placement.size.width);
    height = std::max(height, static_cast<float>(placement.position.y) + placement.size.height);
  }
  if (width < 1 || height < 1 || width > kMaximumDimension || height > kMaximumDimension)
    return invalid("placed mapping canvas exceeds bounds");
  // Match ControlMasks::canvas_width/height and ConfigureStitching's truncation.
  const cv::Size size(static_cast<int>(width), static_cast<int>(height));
  const auto status = ValidateRemapSize(size);
  if (!status.ok())
    return status;
  return size;
}

absl::Status VisitRemapTiff(
    const std::filesystem::path& path,
    cv::Size expected,
    cv::Rect region,
    const std::function<void(const uint16_t*, int, int, int)>& visit,
    const std::function<bool()>& cancelled) {
  if (region.empty() || (region & cv::Rect({}, expected)) != region)
    return invalid("requested rectangle exceeds mapping dimensions");
  Tiff tiff(TIFFOpen(path.c_str(), "r"), &TIFFClose);
  if (!tiff)
    return invalid("cannot open remap TIFF " + path.string());
  auto size = tiff_size(tiff.get());
  if (!size.ok())
    return size.status();
  uint16_t samples = 0, bits = 0, format = 0, orientation = 0, planar = 0;
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_SAMPLEFORMAT, &format);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_ORIENTATION, &orientation);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_PLANARCONFIG, &planar);
  if (*size != expected || samples != 1 || bits != 16 || format != SAMPLEFORMAT_UINT ||
      orientation != ORIENTATION_TOPLEFT || planar != PLANARCONFIG_CONTIG)
    return invalid("remap TIFF format/size differs from placement");
  if (TIFFIsTiled(tiff.get())) {
    uint32_t width = 0, height = 0;
    TIFFGetField(tiff.get(), TIFFTAG_TILEWIDTH, &width);
    TIFFGetField(tiff.get(), TIFFTAG_TILELENGTH, &height);
    const auto bytes = TIFFTileSize(tiff.get());
    if (!width || !height || width > kMaximumDimension || height > kMaximumDimension || bytes <= 0 ||
        static_cast<uint64_t>(bytes) > 16 * 1024 * 1024 || static_cast<uint64_t>(bytes) != width * uint64_t(height) * 2)
      return invalid("remap tile exceeds bounded reader capacity");
    std::vector<uint16_t> tile(static_cast<size_t>(bytes) / 2);
    for (uint32_t y = region.y / height * height; y < unsigned(region.br().y); y += height) {
      for (uint32_t x = region.x / width * width; x < unsigned(region.br().x); x += width) {
        if (cancelled && cancelled())
          return absl::CancelledError("Reading stitching maps cancelled");
        if (TIFFReadTile(tiff.get(), tile.data(), x, y, 0, 0) < bytes)
          return invalid("cannot decode complete remap tile");
        const auto part = region & cv::Rect(x, y, width, height);
        for (int yy = part.y; yy < part.br().y; ++yy)
          visit(tile.data() + (yy - y) * width + part.x - x, part.width, part.x, yy);
      }
    }
  } else {
    const auto bytes = TIFFScanlineSize(tiff.get());
    if (bytes != expected.width * 2)
      return invalid("invalid remap scanline size");
    std::vector<uint16_t> row(expected.width);
    uint32_t rowsPerStrip = 0;
    TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_ROWSPERSTRIP, &rowsPerStrip);
    if (!rowsPerStrip)
      return invalid("invalid remap strip height");
    // Compressed strips must be decoded sequentially from their first row.
    for (int y = unsigned(region.y) / rowsPerStrip * rowsPerStrip; y < region.br().y; ++y) {
      if (cancelled && cancelled())
        return absl::CancelledError("Reading stitching maps cancelled");
      if (TIFFReadScanline(tiff.get(), row.data(), static_cast<uint32_t>(y), 0) < 0)
        return invalid("cannot decode remap scanline");
      if (y >= region.y)
        visit(row.data() + region.x, region.width, region.x, y);
    }
  }
  return absl::OkStatus();
}

} // namespace hm::stitching
