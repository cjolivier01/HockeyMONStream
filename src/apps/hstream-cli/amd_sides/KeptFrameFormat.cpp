// The format of the frame a game's rink mask keeps, from the frame's manifest (KeptFrameFormat.h): the
// manifest's text held to the name the game gives the frame, the frame's raw size and its payload's length
// to the launch's limits, the payload to the length the manifest says, and no byte of the payload read.
// Nothing here takes a lock or writes.
// docs/gpu-backend-one-application-plan.md, unit 30k.
#include "src/apps/hstream-cli/amd_sides/KeptFrameFormat.h"

#include <fcntl.h>
#include <glib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <optional>

#include "hstream/src/libs/common/GameStorage.h"
#include "yaml-cpp/yaml.h"

namespace hm::application::amd {
namespace {

// The store's own bounds of a manifest and of a frame (stitching/RinkMaskInputStore.cpp).
constexpr size_t kMaximumManifestBytes = 64 * 1024;
constexpr uint64_t kMaximumPixels = 256ULL * 1024 * 1024;
constexpr uint32_t kMaximumDimension = 65536;

// A reference is the hexadecimal SHA-256 of a manifest, in lower case: the store's own rule.
bool IsReference(const std::string& id) {
  return id.size() == 64 &&
      std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// What `path` is, with no link followed: nothing where nothing is there.
std::optional<struct stat> What(const std::filesystem::path& path) {
  struct stat found{};
  if (::lstat(path.c_str(), &found) != 0)
    return std::nullopt;
  return found;
}

// The text of the regular file `path` of at most `bound` bytes, with no link followed at its last component.
absl::StatusOr<std::string> Text(const std::filesystem::path& path, size_t bound) {
  struct Open {
    int file;
    ~Open() {
      if (file >= 0)
        ::close(file);
    }
  } const open{::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
  const int file = open.file;
  if (file < 0)
    return absl::NotFoundError(
        std::string("Cannot open the retained rink-mask input's manifest: ") + std::strerror(errno));
  struct stat status{};
  if (::fstat(file, &status) != 0 || !S_ISREG(status.st_mode))
    return absl::DataLossError("The retained rink-mask input's manifest is no regular file");
  if (status.st_size <= 0 || static_cast<uint64_t>(status.st_size) > bound)
    return absl::ResourceExhaustedError("The retained rink-mask input's manifest is empty or exceeds its bound");
  std::string text(static_cast<size_t>(status.st_size), '\0');
  size_t have = 0;
  while (have < text.size()) {
    const ssize_t got = ::read(file, text.data() + have, text.size() - have);
    if (got < 0 && errno == EINTR)
      continue;
    if (got <= 0)
      return absl::DataLossError("The retained rink-mask input's manifest changed while it was read");
    have += static_cast<size_t>(got);
  }
  return text;
}

// The SHA-256 of `text`, as the store writes a reference: hexadecimal, in lower case. By GLib, which the
// sides link themselves: no library is asked for that the sides' rule does not name.
absl::StatusOr<std::string> Sha256(const std::string& text) {
  gchar* digits =
      g_compute_checksum_for_data(G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(text.data()), text.size());
  if (!digits)
    return absl::InternalError("Cannot hash the retained rink-mask input's manifest");
  std::string hex(digits);
  g_free(digits);
  if (hex.size() != 64)
    return absl::InternalError("Cannot hash the retained rink-mask input's manifest");
  return hex;
}

} // namespace

absl::StatusOr<std::string> KeptFrameFormat(
    const std::filesystem::path& game,
    const std::string& input_id,
    const hm::stitching::RinkMaskInputLimits& limits) {
  if (!IsReference(input_id))
    return absl::InvalidArgumentError("Invalid rink-mask input reference");
  const std::filesystem::path store = hm::game_storage::StateDirectory(game) / "rink-mask-input";
  const auto kept = What(store);
  if (!kept || !S_ISDIR(kept->st_mode))
    return absl::NotFoundError("No retained rink-mask input store");
  const std::filesystem::path bundle = store / input_id;
  const auto found = What(bundle);
  if (!found || !S_ISDIR(found->st_mode))
    return absl::NotFoundError("Retained rink-mask input is missing");
  const auto text = Text(bundle / "manifest.yaml", kMaximumManifestBytes);
  if (!text.ok())
    return text.status();
  const auto name = Sha256(*text);
  if (!name.ok())
    return name.status();
  if (*name != input_id)
    return absl::DataLossError("Rink-mask input manifest differs from its reference");
  // The manifest's fields in the order the library's reader takes them, each answered in its sentence: the
  // version; the frame's size and format, with the launch's raw limit asked before the format is; the
  // payload's length and checksum, with the launch's limit of the file.
  std::string format;
  uint64_t length = 0;
  try {
    const YAML::Node manifest = YAML::Load(*text);
    if (manifest["version"].as<int>() != 1)
      return absl::InvalidArgumentError("Unsupported rink-mask input version");
    const uint32_t width = manifest["width"].as<uint32_t>();
    const uint32_t height = manifest["height"].as<uint32_t>();
    format = manifest["format"].as<std::string>();
    if (!limits.max_raw_bytes || !limits.max_file_bytes)
      return absl::InvalidArgumentError("Rink-mask input byte limits must be positive");
    // A pixel of a ten-bit frame is four half floats, and of any other four bytes: the library's rule,
    // asked of a format it has not held to its two yet.
    const uint64_t pixel = format == kKeptAtTenBits ? 8 : 4;
    if (!width || !height || width > kMaximumDimension || height > kMaximumDimension ||
        uint64_t(width) * height > kMaximumPixels || uint64_t(width) * height * pixel > limits.max_raw_bytes)
      return absl::ResourceExhaustedError(kKeptFrameOverItsRawLimit);
    if (format != kKeptAtTenBits && format != kKeptAtEightBits)
      return absl::InvalidArgumentError("Unsupported rink-mask input pixel format");
    length = manifest["payload"]["bytes"].as<uint64_t>();
    const std::string checksum = manifest["payload"]["sha256"].as<std::string>();
    if (!length || length > limits.max_file_bytes || !IsReference(checksum))
      return absl::ResourceExhaustedError(kKeptFrameOverItsFileLimit);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid rink-mask input manifest: " + std::string(error.what()));
  }
  const auto payload = What(bundle / "input.tiff");
  if (!payload)
    return absl::NotFoundError("Cannot open retained rink-mask input: no payload beside its manifest");
  if (!S_ISREG(payload->st_mode) || payload->st_size <= 0 || static_cast<uint64_t>(payload->st_size) != length)
    return absl::DataLossError("Retained rink-mask input size differs from its manifest");
  return format;
}

bool KeptFrameIsOverItsLimits(const absl::Status& refusal) {
  return refusal.code() == absl::StatusCode::kResourceExhausted &&
      (refusal.message() == kKeptFrameOverItsRawLimit || refusal.message() == kKeptFrameOverItsFileLimit);
}

} // namespace hm::application::amd
