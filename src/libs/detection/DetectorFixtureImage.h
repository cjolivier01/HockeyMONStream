#pragma once

#include <glib.h>
#include <opencv2/imgcodecs.hpp>

#include <filesystem>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

namespace hm::detection {
// Both offline drivers record the digest of the exact bytes decoded by OpenCV.
inline cv::Mat ReadDetectorFixtureImage(const std::filesystem::path& path, std::string& digest) {
  gchar* raw = nullptr;
  gsize size = 0;
  if (!g_file_get_contents(path.c_str(), &raw, &size, nullptr))
    throw std::runtime_error("Cannot read " + path.string());
  const std::unique_ptr<gchar, decltype(&g_free)> bytes(raw, g_free);
  if (!size || size > std::numeric_limits<int>::max())
    throw std::runtime_error("Invalid encoded image size for " + path.string());
  const std::unique_ptr<gchar, decltype(&g_free)> sha(
      g_compute_checksum_for_data(G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(raw), size), g_free);
  digest = sha.get();
  return cv::imdecode(cv::Mat(1, static_cast<int>(size), CV_8UC1, raw), cv::IMREAD_COLOR);
}
} // namespace hm::detection
