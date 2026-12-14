#include "hstream/src/libs/common/PreviewResolution.h"
#include "hstream/src/libs/common/BaselineConfig.h"

#include <cstdlib>
#include <iostream>

namespace {
void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
} // namespace
int main() {
  const auto baseline = hm::baseline_config::load();
  Check(baseline.ok(), "Could not load baseline");
  const auto limits = hm::preview::ReadDesktopResolution(baseline->values);
  Check(limits.ok(), "Missing native desktop preview policy");
  const auto native = hm::preview::NativePreviewSize(*limits, 7680, 4320, 2);
  Check(native.ok() && *native == std::make_pair(7680U, 4320U), "8K desktop preview lost original pixels");
  const auto low = hm::preview::ReadDesktopResolution(baseline->values, true);
  Check(low.ok() && low->max_gpu_bytes == 32ULL * 1024 * 1024, "Missing low-memory preview budget");
  for (unsigned pool : {1U, 2U, 8U}) {
    for (const auto source : {std::make_pair(7680U, 4320U), std::make_pair(14935U, 4760U)}) {
      const auto size = hm::preview::NativePreviewSize(*low, source.first, source.second, pool);
      Check(
          size.ok() && hm::preview::PreviewStorageBytes(size->first, size->second, pool) <= low->max_gpu_bytes,
          "Low-memory preview exceeded the route budget");
    }
  }
  const auto small = hm::preview::NativePreviewSize(*limits, 640, 360, 2);
  Check(small.ok() && *small == std::make_pair(640U, 360U), "Small source was upscaled");
  const auto wide = hm::preview::NativePreviewSize(*limits, 12000, 4320, 2);
  Check(
      wide.ok() && wide->first < 12000 && wide->second < 4320 &&
          hm::preview::PreviewStorageBytes(wide->first, wide->second, 2) <= limits->max_gpu_bytes &&
          std::abs(double(wide->first) / wide->second - 12000.0 / 4320) < 0.002,
      "Large panorama violated aspect or GPU budget");
  for (unsigned frames : {1U, 2U, 6U, 64U}) {
    for (auto source :
         {std::make_pair(65535U, 4U),
          std::make_pair(4U, 65535U),
          std::make_pair(8192U, 8192U),
          std::make_pair(7691U, 4321U)}) {
      const auto size = hm::preview::NativePreviewSize(*limits, source.first, source.second, frames);
      Check(
          size.ok() && size->first <= source.first && size->second <= source.second &&
              size->first <= limits->max_width && size->second <= limits->max_height &&
              ((size->first | size->second) & 1) == 0 &&
              hm::preview::PreviewStorageBytes(size->first, size->second, frames) <= limits->max_gpu_bytes,
          "Preview dimension/pitch/pool bounds failed");
    }
  }
  Check(!hm::preview::NativePreviewSize(*limits, 0, 4320, 2).ok(), "Invalid source admitted");
  Check(!hm::preview::NativePreviewSize(*limits, 1, 4320, 2).ok(), "One-pixel source was enlarged");
  auto configured = YAML::Clone(baseline->values);
  configured["desktop_preview"]["max_width"] = 1920;
  configured["desktop_preview"]["max_height"] = 1080;
  const auto bounded = hm::preview::ReadDesktopResolution(configured);
  Check(bounded.ok(), "Could not read desktop override");
  const auto program = hm::preview::NativePreviewSize(*bounded, 3840, 2160, 8);
  Check(program.ok() && *program == std::make_pair(1920U, 1080U), "Program ignored desktop override");
  auto missing = YAML::Clone(baseline->values);
  missing["desktop_preview"].remove("max_gpu_bytes");
  Check(!hm::preview::ReadDesktopResolution(missing).ok(), "Missing bound silently defaulted");
  missing = YAML::Clone(baseline->values);
  missing["desktop_preview"]["max_width"] = -2;
  Check(!hm::preview::ReadDesktopResolution(missing).ok(), "Negative limit admitted");
  configured["desktop_preview"]["max_gpu_bytes"] = 8 * 1024 * 1024;
  const auto smaller = hm::preview::ReadDesktopResolution(configured, true);
  Check(smaller.ok() && smaller->max_gpu_bytes == 8ULL * 1024 * 1024, "Low-memory profile increased a stricter budget");
  missing = YAML::Clone(baseline->values);
  missing["desktop_preview"].remove("low_memory_max_gpu_bytes");
  Check(!hm::preview::ReadDesktopResolution(missing, true).ok(), "Missing low-memory budget silently defaulted");
  return 0;
}
