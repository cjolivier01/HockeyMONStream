#pragma once

#include <array>
#include <optional>
#include <string_view>

namespace hm::gpu {
// How HIP reaches a VA surface, which `runtime.amd.va_import` names.
//
// kKept: one import for each pooled surface, made at the surface's first use
//   and kept on its GstMemory until the memory is freed, which is when its
//   pool stops. A use waits for the surface's producer and imports nothing.
// kKeptChecked: the same, and every later use exports the surface again and
//   compares what the driver says of it with what was imported.
// kPerUse: an import made for each use and freed after it. Freeing one waits
//   for the whole device.
enum class VaImportMode { kKept, kKeptChecked, kPerUse };

inline constexpr std::array<VaImportMode, 3> kVaImportModes{
    VaImportMode::kKept, VaImportMode::kKeptChecked, VaImportMode::kPerUse};

constexpr std::string_view VaImportModeName(VaImportMode mode) {
  switch (mode) {
    case VaImportMode::kKept:
      return "kept";
    case VaImportMode::kKeptChecked:
      return "kept-checked";
    case VaImportMode::kPerUse:
      return "per-use";
  }
  return {};
}

constexpr std::optional<VaImportMode> ParseVaImportMode(std::string_view name) {
  for (const auto mode : kVaImportModes)
    if (VaImportModeName(mode) == name)
      return mode;
  return std::nullopt;
}
} // namespace hm::gpu
