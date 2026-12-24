#include "hstream/src/libs/scoreboard/TeamIconCodec.h"

#include <algorithm>
#include <array>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace hm::scoreboard {
namespace {
int Base64UrlValue(char c) {
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  return c == '-' ? 62 : c == '_' ? 63 : -1;
}

absl::Status InvalidIcon() {
  return absl::InvalidArgumentError("Team icon must be a PNG image of at most 128 by 128 pixels");
}

uint32_t BigEndian32(const std::vector<uint8_t>& bytes, size_t offset) {
  return (uint32_t(bytes[offset]) << 24) | (uint32_t(bytes[offset + 1]) << 16) | (uint32_t(bytes[offset + 2]) << 8) |
      uint32_t(bytes[offset + 3]);
}
} // namespace

absl::StatusOr<std::shared_ptr<const TeamIcon>> DecodeTeamIcon(std::string_view encoded) {
  if (!ValidTeamIcon(encoded) || encoded.empty() || encoded.size() % 4 == 1)
    return InvalidIcon();
  std::vector<uint8_t> bytes;
  bytes.reserve(encoded.size() * 3 / 4);
  uint32_t bits = 0;
  int bit_count = 0;
  for (const char c : encoded) {
    bits = (bits << 6) | Base64UrlValue(c);
    bit_count += 6;
    if (bit_count >= 8) {
      bit_count -= 8;
      bytes.push_back((bits >> bit_count) & 255);
    }
  }
  if (bit_count && (bits & ((1U << bit_count) - 1)))
    return InvalidIcon();
  constexpr std::array<uint8_t, 8> kPngSignature{137, 80, 78, 71, 13, 10, 26, 10};
  if (bytes.size() < 24 || !std::equal(kPngSignature.begin(), kPngSignature.end(), bytes.begin()) || bytes[12] != 'I' ||
      bytes[13] != 'H' || bytes[14] != 'D' || bytes[15] != 'R')
    return InvalidIcon();
  const uint32_t width = BigEndian32(bytes, 16), height = BigEndian32(bytes, 20);
  if (!width || !height || width > kMaximumTeamIconSide || height > kMaximumTeamIconSide)
    return InvalidIcon();
  try {
    const cv::Mat encoded_image(1, static_cast<int>(bytes.size()), CV_8UC1, bytes.data());
    const cv::Mat decoded = cv::imdecode(encoded_image, cv::IMREAD_UNCHANGED);
    if (decoded.empty() || decoded.cols != static_cast<int>(width) || decoded.rows != static_cast<int>(height) ||
        decoded.channels() != 4 || decoded.depth() != CV_8U)
      return InvalidIcon();
    cv::Mat rgba;
    cv::cvtColor(decoded, rgba, cv::COLOR_BGRA2RGBA);
    auto icon = std::make_shared<TeamIcon>();
    icon->width = width;
    icon->height = height;
    icon->encoded = std::string(encoded);
    icon->rgba.resize(size_t(width) * height * 4);
    for (uint32_t y = 0; y < height; ++y)
      std::copy_n(rgba.ptr<uint8_t>(y), width * 4, icon->rgba.data() + size_t(y) * width * 4);
    return icon;
  } catch (const cv::Exception&) {
    return InvalidIcon();
  }
}
} // namespace hm::scoreboard
