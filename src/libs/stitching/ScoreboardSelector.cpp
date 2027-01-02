#include "hstream/src/libs/stitching/ScoreboardSelector.h"
#include "ScoreboardAlignmentPage.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/runtime_worker/Json.h"
#include "hstream/src/libs/scoreboard/ReadingFields.h"
#include "hstream/src/libs/scoreboard/ScoreboardRectangle.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/ScoreboardCornerOrder.h"
#include "hstream/src/libs/stitching/ScoreboardProposal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

#include "absl/status/status.h"

namespace hm::stitching {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMaximumHeaderBytes = 16 * 1024;
constexpr size_t kMaximumBodyBytes = 32 * 1024; // Four points plus a JSON-escaped custom layout path.
constexpr size_t kMaximumSnapshotBytes = 256 * 1024 * 1024;
constexpr auto kTokenLifetime = std::chrono::minutes(30);
constexpr auto kDefaultClientLifetime = std::chrono::seconds(10);

template <class Acquire>
auto acquire_scoreboard_lock(Acquire acquire, const std::function<bool()>& is_cancelled) -> decltype(acquire(true)) {
  if (!is_cancelled)
    return acquire(true);
  while (!is_cancelled()) {
    auto lock = acquire(false);
    if (lock.ok() || !absl::IsUnavailable(lock.status()))
      return lock;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return absl::CancelledError("Scoreboard save expired before changing the selection");
}

auto acquire_scoreboard_config(const fs::path& game, const std::function<bool()>& is_cancelled) {
  return acquire_scoreboard_lock(
      [&](bool wait) {
        return wait ? GameConfigTransactionLock::Acquire(game) : GameConfigTransactionLock::TryAcquire(game);
      },
      is_cancelled);
}

std::string snapshot_identity(const struct stat& metadata) {
  std::ostringstream value;
  value << static_cast<uint64_t>(metadata.st_dev) << ':' << static_cast<uint64_t>(metadata.st_ino) << ':'
        << static_cast<uint64_t>(metadata.st_size) << ':' << metadata.st_mtim.tv_sec << ':' << metadata.st_mtim.tv_nsec;
  return value.str();
}

absl::StatusOr<std::string> snapshot_file_identity(const fs::path& path) {
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0)
    return absl::NotFoundError("Stitched snapshot is missing: " + path.string());
  struct CloseDescriptor {
    int descriptor;
    ~CloseDescriptor() {
      ::close(descriptor);
    }
  } close{descriptor};
  struct stat metadata{};
  if (::fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size <= 0)
    return absl::FailedPreconditionError("Stitched snapshot is not a readable regular file: " + path.string());
  return snapshot_identity(metadata);
}

struct OpenedSnapshotFile {
  int descriptor{-1};
  size_t size{0};
  std::string identity;

  OpenedSnapshotFile() = default;
  OpenedSnapshotFile(int descriptor, size_t size, std::string identity)
      : descriptor(descriptor), size(size), identity(std::move(identity)) {}
  ~OpenedSnapshotFile() {
    if (descriptor >= 0)
      ::close(descriptor);
  }
  OpenedSnapshotFile(const OpenedSnapshotFile&) = delete;
  OpenedSnapshotFile& operator=(const OpenedSnapshotFile&) = delete;
  OpenedSnapshotFile(OpenedSnapshotFile&& other) noexcept
      : descriptor(std::exchange(other.descriptor, -1)), size(other.size), identity(std::move(other.identity)) {}
  OpenedSnapshotFile& operator=(OpenedSnapshotFile&& other) noexcept {
    if (this == &other)
      return *this;
    if (descriptor >= 0)
      ::close(descriptor);
    descriptor = std::exchange(other.descriptor, -1);
    size = other.size;
    identity = std::move(other.identity);
    return *this;
  }
};

absl::StatusOr<OpenedSnapshotFile> open_snapshot_file(const fs::path& path) {
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0) {
    if (errno == ENOENT)
      return absl::NotFoundError("Stitched snapshot is missing: " + path.string());
    return absl::FailedPreconditionError("Cannot open stitched snapshot: " + path.string());
  }
  struct stat metadata{};
  if (::fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size <= 0 ||
      static_cast<uint64_t>(metadata.st_size) > kMaximumSnapshotBytes) {
    ::close(descriptor);
    return absl::FailedPreconditionError("Stitched snapshot size or type is invalid: " + path.string());
  }
  return OpenedSnapshotFile(descriptor, static_cast<size_t>(metadata.st_size), snapshot_identity(metadata));
}

absl::StatusOr<std::string> read_opened_snapshot_file(
    OpenedSnapshotFile* snapshot,
    const std::function<bool()>& is_cancelled) {
  if (snapshot == nullptr || snapshot->descriptor < 0 || snapshot->size == 0)
    return absl::InvalidArgumentError("Stitched snapshot descriptor is not open");
  std::string bytes;
  try {
    bytes.resize(snapshot->size);
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the bounded stitched snapshot buffer");
  }
  size_t offset = 0;
  while (offset < bytes.size()) {
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Scoreboard snapshot read cancelled");
    const ssize_t count =
        ::read(snapshot->descriptor, bytes.data() + offset, std::min<size_t>(bytes.size() - offset, 1024 * 1024));
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::FailedPreconditionError("Stitched snapshot changed while it was being read");
    offset += static_cast<size_t>(count);
  }
  struct stat after{};
  if (::fstat(snapshot->descriptor, &after) != 0 || snapshot->identity != snapshot_identity(after))
    return absl::AbortedError("Stitched snapshot changed while it was being read");
  return bytes;
}

absl::StatusOr<std::pair<size_t, size_t>> png_snapshot_dimensions(const std::string& bytes) {
  constexpr std::array<unsigned char, 8> kPngSignature = {137, 80, 78, 71, 13, 10, 26, 10};
  if (bytes.size() < 24 ||
      !std::equal(kPngSignature.begin(), kPngSignature.end(), bytes.begin(), [](unsigned char expected, char actual) {
        return expected == static_cast<unsigned char>(actual);
      })) {
    return absl::FailedPreconditionError("Stitched snapshot has an invalid PNG header");
  }
  const auto big_endian_u32 = [&](size_t offset) {
    return (static_cast<uint32_t>(static_cast<unsigned char>(bytes[offset])) << 24) |
        (static_cast<uint32_t>(static_cast<unsigned char>(bytes[offset + 1])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(bytes[offset + 2])) << 8) |
        static_cast<uint32_t>(static_cast<unsigned char>(bytes[offset + 3]));
  };
  if (big_endian_u32(8) != 13 || bytes.compare(12, 4, "IHDR") != 0)
    return absl::FailedPreconditionError("Stitched snapshot PNG is missing its leading IHDR chunk");
  const uint32_t width = big_endian_u32(16);
  const uint32_t height = big_endian_u32(20);
  if (width == 0 || height == 0)
    return absl::FailedPreconditionError("Stitched snapshot PNG dimensions are invalid");
  return std::make_pair(static_cast<size_t>(width), static_cast<size_t>(height));
}

absl::StatusOr<std::string> configured_stitched_output_generation(const YAML::Node& config) {
  try {
    const YAML::Node rink = config["rink"];
    const YAML::Node generation = rink && rink.IsMap() ? rink["stitched_output_generation"] : YAML::Node();
    if (!generation || !generation.IsScalar())
      return absl::FailedPreconditionError("Run stitching calibration for this game before selecting its scoreboard");
    return generation.as<std::string>();
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to read scoreboard stitched-output generation: " + std::string(exception.what()));
  }
}

bool has_single_source(const YAML::Node& config) {
  const auto game = config["game"];
  if (!game || !game.IsMap())
    return false;
  const auto videos = game["videos"];
  if (!videos || !videos.IsMap())
    return false;
  size_t playlists = 0;
  for (const auto& entry : videos) {
    if (!entry.second || entry.second.IsNull())
      continue;
    if (entry.second.IsScalar()) {
      if (!entry.second.as<std::string>().empty())
        ++playlists;
    } else if (entry.second.IsSequence()) {
      if (entry.second.size() > 0)
        ++playlists;
    } else {
      return false;
    }
  }
  return playlists == 1;
}

absl::StatusOr<std::vector<fs::path>> single_source_paths(const YAML::Node& config, const fs::path& directory) {
  std::vector<fs::path> paths;
  if (!has_single_source(config))
    return paths;
  try {
    for (const auto& entry : config["game"]["videos"]) {
      const auto values = entry.second;
      if (!values || values.IsNull())
        continue;
      const auto append = [&](const YAML::Node& value) -> absl::Status {
        const fs::path path(value.as<std::string>());
        if (path.empty())
          return absl::OkStatus();
        std::error_code error;
        auto resolved = fs::weakly_canonical(path.is_absolute() ? path : directory / path, error);
        if (error)
          return absl::FailedPreconditionError("Scoreboard source is unavailable: " + path.string());
        paths.push_back(std::move(resolved));
        return absl::OkStatus();
      };
      if (values.IsScalar()) {
        HM_RETURN_IF_ERROR(append(values));
      } else {
        for (const auto& value : values)
          HM_RETURN_IF_ERROR(append(value));
      }
    }
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid scoreboard source ownership: " + std::string(error.what()));
  }
  return paths;
}

std::chrono::milliseconds client_lifetime() {
  const char* configured = std::getenv("HM_SCOREBOARD_CLIENT_TIMEOUT_MS");
  if (configured == nullptr || *configured == '\0')
    return kDefaultClientLifetime;
  try {
    const long long milliseconds = std::stoll(configured);
    if (milliseconds >= 100 && milliseconds <= 60000)
      return std::chrono::milliseconds(milliseconds);
  } catch (const std::exception&) {
  }
  std::cerr << "Warning: ignoring invalid HM_SCOREBOARD_CLIENT_TIMEOUT_MS=" << configured << '\n';
  return kDefaultClientLifetime;
}

absl::Status wait_socket(
    int socket,
    short events,
    std::chrono::steady_clock::time_point deadline,
    const std::function<bool()>& is_cancelled) {
  for (;;) {
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Scoreboard selection cancelled by pipeline stop");
    const auto remaining = deadline - std::chrono::steady_clock::now();
    if (remaining <= std::chrono::steady_clock::duration::zero())
      return absl::DeadlineExceededError("Scoreboard HTTP client deadline expired");
    const int timeout = static_cast<int>(
        std::clamp<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count(), 1, 100));
    pollfd descriptor{socket, events, 0};
    const int ready = ::poll(&descriptor, 1, timeout);
    if (ready > 0)
      return absl::OkStatus();
    if (ready < 0 && errno != EINTR)
      return absl::InternalError("Scoreboard HTTP socket wait failed");
  }
}

std::string random_token() {
  std::array<unsigned char, 32> bytes{};
  std::random_device source;
  for (unsigned char& byte : bytes)
    byte = static_cast<unsigned char>(source());
  std::ostringstream output;
  output << std::hex << std::setfill('0');
  for (unsigned char byte : bytes)
    output << std::setw(2) << static_cast<unsigned>(byte);
  return output.str();
}

absl::Status write_all(
    int socket,
    const void* data,
    size_t size,
    std::chrono::steady_clock::time_point deadline,
    const std::function<bool()>& is_cancelled) {
  const char* cursor = static_cast<const char*>(data);
  while (size > 0) {
    auto timeout_status = wait_socket(socket, POLLOUT, deadline, is_cancelled);
    if (!timeout_status.ok())
      return timeout_status;
    const ssize_t written = ::send(socket, cursor, size, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (written < 0) {
      if (errno == EINTR)
        continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK)
        continue;
      return absl::InternalError("Failed writing scoreboard HTTP response");
    }
    cursor += written;
    size -= static_cast<size_t>(written);
  }
  return absl::OkStatus();
}

absl::Status respond(
    int socket,
    int status,
    const char* reason,
    const std::string& content_type,
    const std::string& body,
    std::chrono::steady_clock::time_point deadline,
    const std::function<bool()>& is_cancelled) {
  std::ostringstream header;
  header << "HTTP/1.1 " << status << ' ' << reason << "\r\n"
         << "Content-Type: " << content_type << "\r\n"
         << "Content-Length: " << body.size() << "\r\n"
         << "Cache-Control: no-store\r\n"
         << "X-Content-Type-Options: nosniff\r\n"
         << "Content-Security-Policy: default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
            "img-src 'self' data:; connect-src 'self'\r\n"
         << "Connection: close\r\n\r\n";
  const std::string header_bytes = header.str();
  auto result = write_all(socket, header_bytes.data(), header_bytes.size(), deadline, is_cancelled);
  if (!result.ok())
    return result;
  return write_all(socket, body.data(), body.size(), deadline, is_cancelled);
}

void respond_best_effort(
    int socket,
    int status,
    const char* reason,
    const std::string& content_type,
    const std::string& body,
    std::chrono::steady_clock::time_point deadline,
    const std::function<bool()>& is_cancelled) {
  const auto result = respond(socket, status, reason, content_type, body, deadline, is_cancelled);
  if (!result.ok())
    std::cerr << "Warning: unable to send scoreboard selector response: " << result << '\n';
}

struct Request {
  std::string method;
  std::string target;
  std::map<std::string, std::string> headers;
  std::string body;
};

std::string lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
  return value;
}

absl::StatusOr<Request> read_request(
    int socket,
    std::chrono::steady_clock::time_point deadline,
    const std::function<bool()>& is_cancelled) {
  std::string bytes;
  std::array<char, 2048> buffer{};
  size_t end = std::string::npos;
  while ((end = bytes.find("\r\n\r\n")) == std::string::npos) {
    auto timeout_status = wait_socket(socket, POLLIN, deadline, is_cancelled);
    if (!timeout_status.ok())
      return timeout_status;
    const ssize_t count = ::recv(socket, buffer.data(), buffer.size(), MSG_DONTWAIT);
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      continue;
    if (count <= 0)
      return absl::InvalidArgumentError("Incomplete scoreboard HTTP request");
    bytes.append(buffer.data(), static_cast<size_t>(count));
    if (bytes.size() > kMaximumHeaderBytes)
      return absl::ResourceExhaustedError("HTTP headers are too large");
  }
  const std::string header_block = bytes.substr(0, end);
  std::istringstream lines(header_block);
  std::string line;
  Request request;
  if (!std::getline(lines, line))
    return absl::InvalidArgumentError("Missing HTTP request line");
  if (!line.empty() && line.back() == '\r')
    line.pop_back();
  std::istringstream request_line(line);
  std::string version;
  if (!(request_line >> request.method >> request.target >> version) || version != "HTTP/1.1") {
    return absl::InvalidArgumentError("Malformed HTTP request line");
  }
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const size_t colon = line.find(':');
    if (colon == std::string::npos)
      return absl::InvalidArgumentError("Malformed HTTP header");
    std::string value = line.substr(colon + 1);
    value.erase(0, value.find_first_not_of(" \t"));
    request.headers[lowercase(line.substr(0, colon))] = value;
  }
  size_t content_length = 0;
  if (auto found = request.headers.find("content-length"); found != request.headers.end()) {
    try {
      content_length = std::stoull(found->second);
    } catch (const std::exception&) {
      return absl::InvalidArgumentError("Invalid Content-Length");
    }
  }
  if (content_length > kMaximumBodyBytes)
    return absl::ResourceExhaustedError("HTTP request body is too large");
  request.body = bytes.substr(end + 4);
  while (request.body.size() < content_length) {
    auto timeout_status = wait_socket(socket, POLLIN, deadline, is_cancelled);
    if (!timeout_status.ok())
      return timeout_status;
    const ssize_t count =
        ::recv(socket, buffer.data(), std::min(buffer.size(), content_length - request.body.size()), MSG_DONTWAIT);
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      continue;
    if (count <= 0)
      return absl::InvalidArgumentError("Incomplete HTTP request body");
    request.body.append(buffer.data(), static_cast<size_t>(count));
  }
  if (request.body.size() > content_length)
    request.body.resize(content_length);
  return request;
}

bool target_has_token(const std::string& target, const std::string& token) {
  const size_t query = target.find('?');
  if (query == std::string::npos)
    return false;
  std::istringstream fields(target.substr(query + 1));
  std::string field;
  while (std::getline(fields, field, '&')) {
    if (field == "token=" + token)
      return true;
  }
  return false;
}

std::string target_path(const std::string& target) {
  return target.substr(0, target.find('?'));
}

absl::StatusOr<ScoreboardSelector::Polygon> parse_polygon(
    const std::string& json,
    std::optional<YAML::Node>& alignment) {
  try {
    const YAML::Node root = YAML::Load(json);
    const YAML::Node points = root["points"];
    if (!root.IsMap() || !points || !points.IsSequence() || points.size() != 4) {
      return absl::InvalidArgumentError("Save request must contain exactly four points");
    }
    ScoreboardSelector::Polygon polygon;
    for (size_t index = 0; index < polygon.size(); ++index) {
      if (!points[index].IsSequence() || points[index].size() != 2) {
        return absl::InvalidArgumentError("Every scoreboard point must contain x and y");
      }
      polygon[index] = {points[index][0].as<int>(), points[index][1].as<int>()};
    }
    if (const auto fit = root["alignment"]; fit.IsDefined()) {
      if (!fit.IsMap() || fit.size() > 2 || fit.size() == 1)
        return absl::InvalidArgumentError("Invalid game layout alignment");
      if (fit.size()) {
        const auto layout = fit["layout"].as<std::string>();
        const auto box = fit["bounds"].as<std::array<int, 4>>();
        if (layout.empty() || layout.size() > 4096 || box[0] < 0 || box[1] < 0 || box[2] < 1 || box[3] < 1 ||
            box[0] > 4096 - box[2] || box[1] > 4096 - box[3])
          return absl::InvalidArgumentError("Invalid game layout alignment bounds");
      }
      alignment = fit;
    }
    return polygon;
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Invalid scoreboard JSON: " + std::string(exception.what()));
  }
}

YAML::Node child(const YAML::Node& parent, const char* key) {
  return parent.IsMap() && parent[key].IsDefined() ? parent[key] : YAML::Node{};
}

YAML::Node saved_board(const YAML::Node& config) {
  return child(child(config, "rink"), "scoreboard");
}

// Bind an operator edit to the selection they opened, including native polygon aliases.
std::string selection_state(const YAML::Node& config) {
  YAML::Node state(YAML::NodeType::Sequence);
  const auto board = saved_board(config);
  for (const char* key : {"layout_alignment", "flip_horizontal", "flip_vertical"})
    state.push_back(child(board, key));
  const auto readings = child(board, "readings");
  for (const char* key : {"layout", "catalog"})
    state.push_back(child(readings, key));
  if (const auto points = ScoreboardSelector::ReadConfiguredSelection(config)) {
    for (const auto& point : *points) {
      state.push_back(point.x);
      state.push_back(point.y);
    }
  }
  return YAML::Dump(state);
}

// The running reader can have command-line flip overrides. A game fit must describe
// the orientation that will be used on the next ordinary launch.
absl::Status check_saved_orientation(const YAML::Node& board, const ScoreboardLayoutSource& layout) {
  try {
    const char* keys[] = {"flip_horizontal", "flip_vertical"};
    std::array<bool, 2> flips;
    YAML::Node baseline, preferences;
    for (size_t i = 0; i < flips.size(); ++i) {
      const auto key = keys[i];
      const auto game = board.IsMap() ? board[key] : YAML::Node(YAML::NodeType::Undefined);
      if (game.IsDefined() && game.IsScalar()) {
        flips[i] = game.as<bool>();
        continue;
      }
      if (baseline.IsNull()) {
        const auto base = baseline_config::load();
        if (!base.ok())
          return base.status();
        baseline = saved_board(base->values);
        const auto user = user_config::load_snapshot();
        if (!user.ok())
          return user.status();
        preferences = saved_board(user->values);
      }
      const auto value = child(preferences, key);
      flips[i] = (!game.IsDefined() && value.IsScalar() ? value : baseline[key]).as<bool>();
    }
    if (flips[0] != layout.flip_horizontal || flips[1] != layout.flip_vertical)
      return absl::FailedPreconditionError(
          "Save the game's flip settings and reopen the selector before saving this alignment. Reset is available.");
    return absl::OkStatus();
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

hm::runtime_worker::Json alignment_review(const ScoreboardLayoutSource* layout, const YAML::Node& saved) {
  using hm::runtime_worker::Json;
  Json review;
  if (!layout || layout->profile.empty())
    return review;
  if (saved.IsMap() && saved["layout"].as<std::string>("") == layout->key) {
    Json fit, bounds = Json::Array();
    for (int n : saved["bounds"].as<scoreboard::LayoutBox>())
      bounds.Append(n);
    fit.Set("layout", layout->key);
    fit.Set("bounds", bounds);
    review.Set("alignment", fit);
  }
  review.Set("layout", layout->key);
  review.Set("profile", Json::Parse(layout->profile));
  review.Set("flipHorizontal", layout->flip_horizontal);
  review.Set("flipVertical", layout->flip_vertical);
  return review;
}

absl::StatusOr<std::string> review_image(
    const cv::Mat& encoded,
    cv::Size original,
    const ScoreboardSelector::Polygon& polygon,
    const ScoreboardLayoutSource& layout) {
  try {
    const auto profile = scoreboard::ReadingLayout::Parse(layout.profile);
    if (!profile.ok())
      return profile.status();
    const auto preview = DecodeScoreboardPreview(encoded, original);
    if (preview.empty())
      return absl::FailedPreconditionError("Cannot decode the scoreboard preview");
    std::array<cv::Point2f, 4> corners;
    for (size_t i = 0; i < corners.size(); ++i)
      corners[i] = {
          float((polygon[i].x + 0.5) * preview.cols / original.width - 0.5),
          float((polygon[i].y + 0.5) * preview.rows / original.height - 0.5)};
    const auto rectangle =
        scoreboard::RectangleCorners(profile->width, profile->height, {layout.flip_horizontal, layout.flip_vertical});
    cv::Mat board;
    cv::warpPerspective(
        preview, board, cv::getPerspectiveTransform(corners, rectangle), {profile->width, profile->height});
    std::vector<unsigned char> png;
    if (!cv::imencode(".png", board, png))
      return absl::InternalError("Cannot encode the scoreboard preview");
    return std::string(png.begin(), png.end());
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

std::string selector_html(int width, int height, const std::optional<ScoreboardSelector::Polygon>& existing) {
  std::ostringstream initial;
  initial << '[';
  if (existing.has_value() && !ScoreboardSelector::IsDisabled(*existing)) {
    for (size_t i = 0; i < existing->size(); ++i) {
      if (i)
        initial << ',';
      initial << '[' << (*existing)[i].x << ',' << (*existing)[i].y << ']';
    }
  }
  initial << ']';
  std::ostringstream html;
  html << R"HTML(<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>HStream scoreboard selector</title><style>body{font-family:sans-serif;background:#111;color:#eee;margin:1rem}#wrap{position:relative;display:inline-block;max-width:100%}img{display:block;max-width:100%;height:auto}canvas{position:absolute;inset:0;width:100%;height:100%;cursor:crosshair}button{margin:.75rem .5rem 0 0;padding:.6rem 1rem}</style></head><body>
<h1>Select scoreboard corners</h1><p>Click upper-left, upper-right, lower-right, and lower-left. You can also explicitly disable the scoreboard.</p><div id="wrap"><img id="image"><canvas id="overlay"></canvas></div><br><button id="save">Save</button><button id="clear">Clear</button><button id="none">No scoreboard</button><button id="cancel">Cancel</button><pre id="status"></pre><script>
const token=new URLSearchParams(location.search).get('token');const image=document.getElementById('image'),canvas=document.getElementById('overlay'),ctx=canvas.getContext('2d');let points=)HTML"
       << initial.str() << ";const nativeWidth=" << width << ",nativeHeight=" << height << R"HTML(;
image.src='/image?token='+encodeURIComponent(token);image.onload=()=>{canvas.width=nativeWidth;canvas.height=nativeHeight;draw()};function draw(){ctx.clearRect(0,0,canvas.width,canvas.height);ctx.fillStyle='#ff2d55';ctx.strokeStyle='#ff2d55';ctx.lineWidth=5;points.forEach((p,i)=>{ctx.beginPath();ctx.arc(p[0],p[1],12,0,Math.PI*2);ctx.fill();ctx.fillText(String(i+1),p[0]+15,p[1]-15)});if(points.length>1){ctx.beginPath();ctx.moveTo(...points[0]);points.slice(1).forEach(p=>ctx.lineTo(...p));ctx.stroke()}}canvas.onclick=e=>{if(points.length>=4)return;const r=canvas.getBoundingClientRect();points.push([Math.round((e.clientX-r.left)*nativeWidth/r.width),Math.round((e.clientY-r.top)*nativeHeight/r.height)]);draw()};
fetch('/initial?token='+encodeURIComponent(token)).then(r=>r.json()).then(s=>{document.getElementById('status').textContent=s.message}).catch(()=>{document.getElementById('status').textContent='Could not load proposal status. Select corners manually.'});
async function post(path,body='{}'){const r=await fetch(path+'?token='+encodeURIComponent(token),{method:'POST',headers:{'Content-Type':'application/json'},body});document.getElementById('status').textContent=await r.text();if(r.ok)document.querySelectorAll('button').forEach(b=>b.disabled=true);return r.ok}document.getElementById('clear').onclick=()=>{points=[];draw()};document.getElementById('none').onclick=()=>post('/none');document.getElementById('cancel').onclick=()=>post('/cancel');</script>)HTML"
       << kScoreboardAlignmentPage << "</body></html>";
  return html.str();
}

std::optional<ScoreboardSelector::Polygon> read_configured_selection(const YAML::Node& config) {
  try {
    const YAML::Node polygon = child(saved_board(config), "perspective_polygon");
    if (polygon.IsSequence() && polygon.size() == 4) {
      ScoreboardSelector::Polygon result;
      for (size_t index = 0; index < result.size(); ++index) {
        if (!polygon[index].IsSequence() || polygon[index].size() != 2)
          throw std::invalid_argument("Saved scoreboard polygon must contain four [x, y] pairs");
        result[index] = {polygon[index][0].as<int>(), polygon[index][1].as<int>()};
      }
      return result;
    }
    // Older/native game configs may save only the plugin's CSV property.
    // Recognize the same aliases Save clears so reselect never redetects them.
    const YAML::Node cropper = child(child(config, "pipeline"), "hmplaycropper");
    if (!cropper.IsMap())
      return std::nullopt;
    for (const YAML::Node& bag : {cropper, child(cropper, "properties"), child(cropper, "private-properties")}) {
      if (!bag.IsMap())
        continue;
      for (const char* key : {"scoreboard-perspective-polygon", "scoreboard_perspective_polygon"}) {
        const YAML::Node value = bag[key];
        if (!value.IsDefined() || value.IsNull())
          continue;
        const YAML::Node coordinates = YAML::Load("[" + value.as<std::string>() + "]");
        if (!coordinates.IsSequence() || coordinates.size() != 8)
          throw std::invalid_argument("Saved native scoreboard polygon must contain eight coordinates");
        std::array<int, 8> rounded;
        for (size_t i = 0; i < rounded.size(); ++i) {
          const double coordinate = std::round(coordinates[i].as<double>());
          if (!std::isfinite(coordinate) || coordinate < std::numeric_limits<int>::min() ||
              coordinate > std::numeric_limits<int>::max())
            throw std::invalid_argument("Saved native scoreboard coordinate is outside the integer range");
          rounded[i] = static_cast<int>(coordinate);
        }
        ScoreboardSelector::Polygon result;
        for (size_t i = 0; i < result.size(); ++i)
          result[i] = {rounded[2 * i], rounded[2 * i + 1]};
        return result;
      }
    }
  } catch (const std::exception& error) {
    std::cerr << "Unable to load saved scoreboard selection: " << error.what() << '\n';
  }
  return std::nullopt;
}

bool valid_public_host(const std::string& host) {
  if (host.empty() || host.size() > 253 || host == "0.0.0.0" || host == "127.0.0.1" || host == "localhost" ||
      host.front() == '.' || host.back() == '.') {
    return false;
  }
  size_t label_length = 0;
  bool label_starts_with_hyphen = false;
  char previous = '\0';
  for (unsigned char character : host) {
    if (character == '.') {
      if (label_length == 0 || label_length > 63 || label_starts_with_hyphen || previous == '-')
        return false;
      label_length = 0;
      label_starts_with_hyphen = false;
    } else if (std::isalnum(character) || character == '-') {
      if (label_length == 0)
        label_starts_with_hyphen = character == '-';
      ++label_length;
    } else {
      return false;
    }
    previous = static_cast<char>(character);
  }
  return label_length > 0 && label_length <= 63 && !label_starts_with_hyphen && previous != '-';
}

} // namespace

std::optional<ScoreboardSelector::Polygon> ScoreboardSelector::ReadConfiguredSelection(const YAML::Node& config) {
  return read_configured_selection(config);
}

bool ScoreboardSelector::IsDisabled(const Polygon& polygon) {
  return std::all_of(
      polygon.begin(), polygon.end(), [](const ScoreboardPoint& point) { return point.x == 0 && point.y == 0; });
}

absl::StatusOr<ScoreboardSelector::Polygon> ScoreboardSelector::ValidateAndOrder(
    Polygon polygon,
    int image_width,
    int image_height) {
  if (image_width <= 0 || image_height <= 0)
    return absl::InvalidArgumentError("Invalid scoreboard image dimensions");
  if (IsDisabled(polygon))
    return polygon;
  for (const ScoreboardPoint& point : polygon) {
    if (point.x < 0 || point.y < 0 || point.x >= image_width || point.y >= image_height) {
      return absl::OutOfRangeError("Scoreboard point lies outside the stitched image");
    }
  }
  return OrderScoreboardCorners(polygon);
}

absl::StatusOr<bool> ScoreboardSelector::SameSingleSource(const fs::path& game_dir, const fs::path& reference_dir) {
  try {
    const auto game = YAML::LoadFile((hm::game_storage::StateDirectory(game_dir) / "config.yaml").string());
    const auto reference = YAML::LoadFile((hm::game_storage::StateDirectory(reference_dir) / "config.yaml").string());
    std::vector<fs::path> game_sources, reference_sources;
    HM_ASSIGN_OR_RETURN(game_sources, single_source_paths(game, game_dir));
    HM_ASSIGN_OR_RETURN(reference_sources, single_source_paths(reference, reference_dir));
    return !game_sources.empty() && game_sources == reference_sources;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Cannot read scoreboard source ownership: " + std::string(error.what()));
  }
}

namespace {

// Where a save failed, for a caller that asks.
enum class SaveFailure {
  // Ahead of the one write of the game's settings, their publication, which every check of a save stands
  // ahead of: the save left the settings as they were.
  kBeforeWrite,
  // The same, at a lock's take, where the game operation refuses this process the game's admission: the game
  // is another owner's, or a recovery revoked this process's authorization. The game is no longer the caller's.
  kAdmissionRefused,
  // The publication failed. Whether the settings changed is not known: its last step, the inventory's
  // refresh, comes behind the rename that puts them in place.
  kWrite,
};

// ScoreboardSelector::Save, which also tells a caller that asks where it failed.
absl::Status save_selection(
    const fs::path& game_dir,
    const ScoreboardSelector::Polygon& polygon,
    const std::optional<ScoreboardSelector::CanvasGeneration>& expected_generation,
    const fs::path& single_source_reference,
    const std::function<bool()>& is_cancelled,
    const std::optional<YAML::Node>& alignment,
    const std::optional<std::string>& expected_selection_state,
    SaveFailure* failure) {
  if (failure)
    *failure = SaveFailure::kBeforeWrite;
  // A lock of the game that could not be taken. Every such lock first asks the game operation for the game,
  // and the same question, asked here of the game operation itself, tells a game that is no longer this
  // process's from a lock that failed otherwise (its recovery, its file): no sentence is read for it.
  const auto not_taken = [&](const absl::Status& status) {
    if (failure && !hm::game_operation::Mutation(game_dir).ok())
      *failure = SaveFailure::kAdmissionRefused;
    return status;
  };
  if (!single_source_reference.empty() &&
      (!expected_generation.has_value() || !expected_generation->hugin_generation.empty()))
    return absl::InvalidArgumentError("A private source reference requires an unstitched canvas generation");
  std::unique_ptr<HuginProject::ArtifactLock> hugin_lock;
  if (expected_generation.has_value() && !expected_generation->hugin_generation.empty()) {
    auto lock =
        acquire_scoreboard_lock([&](bool wait) { return HuginProject::RecoverAndLock(game_dir, wait); }, is_cancelled);
    if (!lock.ok())
      return not_taken(lock.status());
    auto current_generation = HuginProject::GenerationId(game_dir, **lock);
    if (!current_generation.ok())
      return current_generation.status();
    if (*current_generation != expected_generation->hugin_generation) {
      return absl::AbortedError(
          "Stitching artifacts changed while the scoreboard selector was open; reopen it on the current canvas");
    }
    hugin_lock = std::move(*lock);
  }
  auto config_lock = acquire_scoreboard_config(game_dir, is_cancelled);
  if (!config_lock.ok())
    return not_taken(config_lock.status());
  std::unique_ptr<GameConfigTransactionLock> reference_lock;
  if (!single_source_reference.empty()) {
    if (fs::equivalent(game_dir, single_source_reference))
      return absl::InvalidArgumentError("A source reference must be private to the run");
    auto lock = acquire_scoreboard_config(single_source_reference, is_cancelled);
    if (!lock.ok())
      return lock.status();
    bool same_sources = false;
    HM_ASSIGN_OR_RETURN(same_sources, ScoreboardSelector::SameSingleSource(game_dir, single_source_reference));
    if (!same_sources)
      return absl::AbortedError("Saved game sources changed; reopen the scoreboard selector");
    reference_lock = std::move(*lock);
  }
  const fs::path config_path = hm::game_storage::StateDirectory(game_dir) / "config.yaml";
  YAML::Node config(YAML::NodeType::Map);
  try {
    if (fs::is_regular_file(config_path))
      config = YAML::LoadFile(config_path.string());
    if (expected_selection_state && *expected_selection_state != selection_state(config))
      return absl::AbortedError(
          "The game scoreboard changed. Reopen the selector to review the current layout and corners.");
    if (expected_generation.has_value() && !expected_generation->hugin_generation.empty()) {
      auto current_output_generation = configured_stitched_output_generation(config);
      if (!current_output_generation.ok())
        return current_output_generation.status();
      HM_RETURN_IF_ERROR(
          validate_stitched_output_generation_hugin(*current_output_generation, expected_generation->hugin_generation));
      if (*current_output_generation != expected_generation->stitched_output_generation) {
        return absl::AbortedError(
            "Stitched output changed while the scoreboard selector was open; reopen it on the current canvas");
      }
      std::string current_generation;
      HM_ASSIGN_OR_RETURN(
          current_generation,
          current_stitched_output_generation_id_locked(
              game_dir.string(), config, expected_generation->hugin_generation));
      if (*current_output_generation != current_generation) {
        return absl::AbortedError(
            "Configured stitched output no longer matches the current rotation or canvas dimensions");
      }
    }
    if (expected_generation.has_value()) {
      if (expected_generation->hugin_generation.empty() &&
          (!expected_generation->stitched_output_generation.empty() || !has_single_source(config)))
        return absl::AbortedError("Unstitched scoreboard canvas requires exactly one source playlist");
      auto current_snapshot_identity = snapshot_file_identity(
          hm::game_storage::StateDirectory(single_source_reference.empty() ? game_dir : single_source_reference) /
          "s.png");
      if (!current_snapshot_identity.ok())
        return current_snapshot_identity.status();
      if (!expected_generation->snapshot_identity.empty() &&
          *current_snapshot_identity != expected_generation->snapshot_identity) {
        return absl::AbortedError(
            "Stitched snapshot changed while the scoreboard selector was open; reopen it on the current canvas");
      }
    }
    YAML::Node points(YAML::NodeType::Sequence);
    for (const ScoreboardPoint& point : polygon) {
      YAML::Node pair(YAML::NodeType::Sequence);
      pair.push_back(point.x);
      pair.push_back(point.y);
      points.push_back(pair);
    }
    config["rink"]["scoreboard"]["perspective_polygon"] = points;
    if (alignment) {
      if (alignment->size())
        config["rink"]["scoreboard"]["layout_alignment"] = *alignment;
      else
        config["rink"]["scoreboard"].remove("layout_alignment");
    }
    // An accepted operator selection replaces saved native aliases too.
    // Otherwise they win over the canonical polygon on the next launch.
    auto pipeline = config["pipeline"];
    if (pipeline.IsMap()) {
      auto cropper = pipeline["hmplaycropper"];
      if (cropper.IsMap()) {
        for (const char* key : {"scoreboard-perspective-polygon", "scoreboard_perspective_polygon"}) {
          cropper.remove(key);
          for (const char* bag : {"properties", "private-properties"}) {
            auto properties = cropper[bag];
            if (properties.IsMap())
              properties.remove(key);
          }
        }
      }
    }
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Unable to update scoreboard config: " + std::string(exception.what()));
  }
  std::ostringstream serialized;
  serialized << config << '\n';
  // A deadline stops an unstarted mutation. Once publication starts, only its
  // result can establish whether the selection changed; elapsed time cannot.
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Scoreboard save expired before changing the selection");
  const absl::Status published = publish_game_config(game_dir, serialized.str());
  if (!published.ok() && failure)
    *failure = SaveFailure::kWrite;
  return published;
}

} // namespace

absl::Status ScoreboardSelector::Save(
    const fs::path& game_dir,
    const Polygon& polygon,
    const std::optional<CanvasGeneration>& expected_generation,
    const fs::path& single_source_reference,
    const std::function<bool()>& is_cancelled,
    const std::optional<YAML::Node>& alignment,
    const std::optional<std::string>& expected_selection_state) {
  return save_selection(
      game_dir,
      polygon,
      expected_generation,
      single_source_reference,
      is_cancelled,
      alignment,
      expected_selection_state,
      nullptr);
}

namespace {
absl::StatusOr<std::pair<size_t, size_t>> layout_png_dimensions(const OpenedSnapshotFile& opened) {
  std::string header(24, '\0');
  size_t offset = 0;
  while (offset < header.size()) {
    const ssize_t count = ::pread(opened.descriptor, header.data() + offset, header.size() - offset, offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::DataLossError("Restore the truncated calibrated panorama or run stitching calibration again");
    offset += size_t(count);
  }
  auto png = png_snapshot_dimensions(header);
  if (!png.ok())
    return absl::DataLossError("Restore this game's calibrated panorama or run stitching calibration again");
  return *png;
}

absl::StatusOr<std::pair<size_t, size_t>> bound_canvas_dimensions(
    const fs::path& game_dir,
    const YAML::Node& config,
    const HuginProject::ArtifactLock* hugin_lock,
    ScoreboardSelector::CanvasInspection& result, const std::function<bool()>& cancelled) {
  auto& hugin = result.generation.hugin_generation;
  auto& output = result.generation.stitched_output_generation;
  HM_ASSIGN_OR_RETURN(
      hugin,
      hugin_lock ? HuginProject::GenerationId(game_dir, *hugin_lock)
                 : inspect_stitch_artifact_generation_id_locked(game_dir, cancelled, &result.hugin_fingerprint));
  HM_ASSIGN_OR_RETURN(result.rotation, stitched_output_generation_rotation(output, hugin));
  std::string current_output_generation;
  std::pair<float, float> origin;
  HM_ASSIGN_OR_RETURN(
      current_output_generation,
      current_stitched_output_generation_id_locked(game_dir.string(), config, hugin, &origin));
  result.origin_x = origin.first;
  result.origin_y = origin.second;
  if (output != current_output_generation)
    return absl::FailedPreconditionError(
        "Scoreboard selector requires a stitched-output generation matching the current rotation and canvas size");
  return stitched_output_generation_dimensions(output);
}

absl::StatusOr<ScoreboardSelector::CanvasInspection> inspect_canvas(
    const fs::path& game_dir,
    bool allow_single_source,
    bool layout_frame,
    const std::function<bool()>& is_cancelled,
    OpenedSnapshotFile* required_png,
    bool idle = false) {
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Scoreboard frame check cancelled");
  std::unique_ptr<HuginProject::ArtifactLock> hugin_lock;
  std::unique_ptr<GameConfigTransactionLock> config_lock;
  std::unique_ptr<CanvasConstraintArtifactLock> snapshot_lock;
  if (!layout_frame) {
    HM_ASSIGN_OR_RETURN(
        hugin_lock,
        acquire_scoreboard_lock([&](bool wait) { return HuginProject::RecoverAndLock(game_dir, wait); }, is_cancelled));
    HM_ASSIGN_OR_RETURN(config_lock, acquire_scoreboard_config(game_dir, is_cancelled));
  } else {
    HM_ASSIGN_OR_RETURN(snapshot_lock, try_lock_canvas_constraint_snapshot(game_dir));
    if (!snapshot_lock)
      return absl::UnavailableError("Stitching calibration is changing; wait until it finishes");
  }
  YAML::Node config(YAML::NodeType::Map);
  try {
    const fs::path config_path = hm::game_storage::StateDirectory(game_dir) / "config.yaml";
    if (fs::is_regular_file(config_path))
      config = YAML::LoadFile(config_path.string());
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Unable to read scoreboard config generation: " + std::string(exception.what()));
  }
  if (!config.IsMap())
    return absl::FailedPreconditionError("Choose a game with a valid recording configuration");
  ScoreboardSelector::CanvasInspection result;
  result.config = config;
  result.configured_selection = ScoreboardSelector::ReadConfiguredSelection(config);
  std::pair<size_t, size_t> dimensions{};
  if (allow_single_source && has_single_source(config)) {
    const YAML::Node videos = static_cast<const YAML::Node&>(config)["game"]["videos"];
    for (const auto& entry : videos) {
      const auto& playlist = entry.second;
      if (playlist.IsSequence() && playlist.size() && playlist[0].IsScalar())
        result.single_source = playlist[0].as<std::string>();
      else if (playlist.IsScalar())
        result.single_source = playlist.as<std::string>();
      if (!result.single_source.empty())
        break;
    }
  } else {
    const auto ui = static_cast<const YAML::Node&>(config)["hstream_ui"];
    const auto calibration = ui && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node();
    if (layout_frame && calibration && calibration.IsMap()) {
      const auto stage = calibration["stale_from"].as<std::string>("");
      const auto status = calibration["status"].as<std::string>("");
      if (stage != "rink-mask" && (!stage.empty() || (!status.empty() && status != "complete")))
        return absl::FailedPreconditionError("Finish stitching calibration for the selected game cameras");
    }
    auto output = configured_stitched_output_generation(config);
    if (!output.ok())
      return output.status();
    result.generation.stitched_output_generation = *output;
    auto bound = bound_canvas_dimensions(game_dir, config, hugin_lock.get(), result, is_cancelled);
    if (!bound.ok())
      return absl::Status(
          bound.status().code(),
          "Run stitching calibration for the selected cameras. " + std::string(bound.status().message()));
    dimensions = *bound;
  }
  const fs::path state = hm::game_storage::StateDirectory(game_dir);
  bool allow_snapshot = true;
  std::optional<std::pair<size_t, size_t>> legacy_mask_dimensions;
  if (idle) {
    const auto& saved = static_cast<const YAML::Node&>(config);
    const auto rink = saved["rink"];
    const auto frame = rink && rink.IsMap() ? rink["mask_frame"] : YAML::Node();
    if (frame && !frame.IsNull() && !frame.IsMap())
      return absl::InvalidArgumentError("The saved rink mask has invalid provenance");
    const bool adopted = frame && frame.IsMap() && frame["input_id"];
    bool archived = false;
    if (adopted) {
      const auto id = frame["input_id"].as<std::string>();
      bool present;
      HM_ASSIGN_OR_RETURN(present, RinkMaskInputFilesAvailable(game_dir, id));
      if (present)
        result.retained_input = id;
      else
        archived = true;
    }
    if (!archived && frame && frame.IsMap() && frame["recording_time_ns"]) {
      result.mask_time_ns = frame["recording_time_ns"].as<int64_t>();
      if (*result.mask_time_ns < 0 || !frame["selection"] || !frame["selection"].IsScalar() || !frame["sources"] ||
          !frame["sources"].IsSequence() || frame["sources"].size() != 2)
        return absl::InvalidArgumentError("The saved rink mask has incomplete recording provenance");
      std::string selection;
      HM_ASSIGN_OR_RETURN(selection, read_rink_mask_frame_time(config));
      if (selection != frame["selection"].as<std::string>())
        return absl::FailedPreconditionError("Run rink mask calibration for the selected recording time");
    }
    if (!result.retained_input.empty()) {
      if (!result.mask_time_ns || result.generation.hugin_generation.empty())
        return absl::FailedPreconditionError("The retained rink-mask frame has incomplete calibration provenance");
    }
    const auto count = rink && rink.IsMap() ? rink["ice_contours_mask_count"] : YAML::Node();
    allow_snapshot = false;
    if (!adopted && count && count.IsScalar() && count.as<int>() > 0) {
      auto mask = open_snapshot_file(state / "rink_mask_0.png");
      if (mask.ok()) {
        HM_ASSIGN_OR_RETURN(legacy_mask_dimensions, layout_png_dimensions(*mask));
        allow_snapshot = true;
      } else if (!absl::IsNotFound(mask.status())) {
        return mask.status();
      }
    }
  }
  absl::StatusOr<OpenedSnapshotFile> opened =
      allow_snapshot ? open_snapshot_file(state / "s.png") : absl::NotFoundError("No adopted rink-mask PNG");

  if (opened.ok()) {
    auto png = layout_png_dimensions(*opened);
    if (!png.ok())
      return png.status();
    if (legacy_mask_dimensions && *png != *legacy_mask_dimensions)
      return absl::FailedPreconditionError(
          "The saved rink-mask frame dimensions changed; run rink mask calibration again");
    dimensions = *png;
    const auto& output = result.generation.stitched_output_generation;
    if (!output.empty())
      HM_RETURN_IF_ERROR(validate_stitched_output_generation_dimensions(output, dimensions.first, dimensions.second));
    result.generation.snapshot_identity = opened->identity;
    if (required_png)
      *required_png = std::move(*opened);
  } else if (required_png || !absl::IsNotFound(opened.status())) {
    return opened.status();
  } else if (!result.generation.hugin_generation.empty() && result.retained_input.empty()) {
    const int fd = idle ? -1 : ::open((state / "panorama.tif").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd >= 0) {
      struct stat info{};
      FILE* stream = nullptr;
      if (::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size <= (int64_t{2} << 30))
        stream = ::fdopen(fd, "rb");
      if (!stream) {
        ::close(fd);
        return absl::FailedPreconditionError("Invalid calibrated panorama TIFF");
      }
      result.panorama_tiff = std::shared_ptr<FILE>(stream, std::fclose);
    } else if (!idle && errno != ENOENT) {
      return absl::FailedPreconditionError("Cannot open calibrated panorama TIFF");
    } else {
      auto provenance = HuginProject::ReadCanvasProvenanceLocked(game_dir);
      if (!provenance.ok())
        return provenance.status();
      if (*provenance) {
        result.source_sizes = (**provenance).source_sizes;
        result.display_oriented = (**provenance).display_oriented;
      }
    }
  }
  if (dimensions.first > INT_MAX || dimensions.second > INT_MAX)
    return absl::FailedPreconditionError("Stitched snapshot dimensions exceed the coordinate range");
  result.width = int(dimensions.first);
  result.height = int(dimensions.second);
  return result;
}
absl::StatusOr<ScoreboardSelector::CanvasSnapshot> capture_canvas(
    const fs::path& game_dir,
    bool allow_single_source,
    bool layout_frame,
    const std::function<bool()>& is_cancelled) {
  OpenedSnapshotFile snapshot;
  ScoreboardSelector::CanvasInspection inspected;
  HM_ASSIGN_OR_RETURN(inspected, inspect_canvas(game_dir, allow_single_source, layout_frame, is_cancelled, &snapshot));
  std::string bytes;
  HM_ASSIGN_OR_RETURN(bytes, read_opened_snapshot_file(&snapshot, is_cancelled));
  return ScoreboardSelector::CanvasSnapshot{
      inspected.width,
      inspected.height,
      std::move(bytes),
      std::move(inspected.generation),
      inspected.configured_selection,
      saved_board(inspected.config),
      selection_state(inspected.config)};
}

} // namespace

absl::StatusOr<ScoreboardSelector::CanvasInspection> ScoreboardSelector::InspectCanvas(
    const fs::path& game_dir,
    const std::function<bool()>& is_cancelled,
    bool idle) {
  return inspect_canvas(game_dir, true, true, is_cancelled, nullptr, idle);
}

absl::StatusOr<ScoreboardSelector::CanvasSnapshot> ScoreboardSelector::CaptureEncodedCanvas(
    const fs::path& game_dir, bool allow_single_source, const std::function<bool()>& is_cancelled) {
  return capture_canvas(game_dir, allow_single_source, true, is_cancelled);
}

absl::StatusOr<ScoreboardSelector::CanvasSnapshot> ScoreboardSelector::OpenCanvas(
    const fs::path& game_dir,
    bool allow_single_source,
    const std::function<bool()>& is_cancelled) {
  CanvasSnapshot canvas;
  HM_ASSIGN_OR_RETURN(canvas, capture_canvas(game_dir, allow_single_source, false, is_cancelled));
  const cv::Mat encoded(1, static_cast<int>(canvas.png_bytes.size()), CV_8U, canvas.png_bytes.data());
  cv::Mat dimensions;
  try {
    dimensions = cv::imdecode(encoded, cv::IMREAD_GRAYSCALE);
  } catch (const cv::Exception& exception) {
    return absl::FailedPreconditionError("Unable to decode stitched snapshot: " + std::string(exception.what()));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the decoded stitched snapshot");
  }
  if (dimensions.empty())
    return absl::NotFoundError(
        "Scoreboard selector requires " + (hm::game_storage::StateDirectory(game_dir) / "s.png").string());
  if (dimensions.cols != canvas.width || dimensions.rows != canvas.height) {
    return absl::FailedPreconditionError("Decoded stitched snapshot dimensions do not match its PNG header");
  }

  return canvas;
}

absl::Status ScoreboardSelector::Run(
    const fs::path& game_dir,
    const std::function<bool()>& is_cancelled,
    bool explicit_request,
    const ScoreboardLayoutSource* layout) {
  const auto cancellation = [&]() -> absl::Status {
    return is_cancelled && is_cancelled() ? absl::CancelledError("Scoreboard selection cancelled by pipeline stop")
                                          : absl::OkStatus();
  };
  HM_RETURN_IF_ERROR(cancellation());
  const auto respond_to_client = [&](int socket,
                                     int status,
                                     const char* reason,
                                     const std::string& content_type,
                                     const std::string& body,
                                     std::chrono::steady_clock::time_point deadline) {
    respond_best_effort(socket, status, reason, content_type, body, deadline, is_cancelled);
  };
  // Suppress automatic startup prompts without swallowing a deliberate Qt or
  // browser Select scoreboard action later in the same session.
  if (const char* disabled = std::getenv("HM_NO_SCOREBOARD");
      !explicit_request && disabled != nullptr && std::string(disabled) == "1") {
    return Save(game_dir, {});
  }
  CanvasSnapshot canvas;
  HM_ASSIGN_OR_RETURN(canvas, OpenCanvas(game_dir));
  const auto& canvas_generation = canvas.generation;
  const auto& snapshot_bytes = canvas.png_bytes;
  const cv::Mat encoded(1, static_cast<int>(snapshot_bytes.size()), CV_8U, const_cast<char*>(snapshot_bytes.data()));

  HM_RETURN_IF_ERROR(cancellation());
  std::string bind_host = "127.0.0.1";
  if (const char* configured = std::getenv("HM_SCOREBOARD_BIND_HOST"); configured != nullptr && *configured != '\0') {
    bind_host = configured;
  }
  if (bind_host != "127.0.0.1" && bind_host != "0.0.0.0") {
    return absl::InvalidArgumentError("HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0");
  }
  if (bind_host != "127.0.0.1") {
    const char* allow = std::getenv("HM_SCOREBOARD_ALLOW_REMOTE");
    if (allow == nullptr || std::string(allow) != "1") {
      return absl::PermissionDeniedError("Non-loopback scoreboard binding requires HM_SCOREBOARD_ALLOW_REMOTE=1");
    }
  }

  std::string browser_host = "127.0.0.1";
  if (bind_host == "0.0.0.0") {
    const char* configured_public_host = std::getenv("HM_SCOREBOARD_PUBLIC_HOST");
    if (configured_public_host == nullptr || !valid_public_host(configured_public_host)) {
      return absl::InvalidArgumentError(
          "Remote scoreboard binding requires a valid, non-loopback HM_SCOREBOARD_PUBLIC_HOST hostname or IPv4 address");
    }
    browser_host = configured_public_host;
  }

  const int server = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (server < 0)
    return absl::InternalError("Unable to create scoreboard selector socket");
  struct SocketCleanup {
    int fd;
    ~SocketCleanup() {
      ::close(fd);
    }
  } cleanup{server};
  int reuse = 1;
  ::setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = 0;
  if (::inet_pton(AF_INET, bind_host.c_str(), &address.sin_addr) != 1 ||
      ::bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || ::listen(server, 4) != 0) {
    return absl::InternalError("Unable to bind scoreboard selector to " + bind_host);
  }
  socklen_t address_size = sizeof(address);
  if (::getsockname(server, reinterpret_cast<sockaddr*>(&address), &address_size) != 0) {
    return absl::InternalError("Unable to read scoreboard selector port");
  }
  const unsigned port = ntohs(address.sin_port);
  const std::string token = random_token();
  const std::string expected_host = browser_host + ":" + std::to_string(port);
  const std::string expected_origin = "http://" + expected_host;
  HM_RETURN_IF_ERROR(cancellation());
  // Saved selections (including the disabled sentinel) bypass model lookup,
  // download and inference. A generated polygon remains session-local until Save.
  auto initial = canvas.configured_selection;
  hm::runtime_worker::Json review;
  try {
    review = alignment_review(layout, child(canvas.scoreboard, "layout_alignment"));
  } catch (const std::exception& e) {
    return absl::InvalidArgumentError("Cannot open the game alignment: " + std::string(e.what()));
  }
  std::string proposal_message = "Review the corners, then save the selection.";
  if (!initial.has_value()) {
    std::clog << "Finding scoreboard corners for operator review\n";
    try {
      const cv::Mat preview = DecodeScoreboardPreview(encoded, {canvas.width, canvas.height});
      auto suggested = SuggestScoreboard(
          preview, cv::Size(canvas.width, canvas.height), is_cancelled, false, ScoreboardSearch::kPanoramaAndHalves);
      if (!suggested.ok()) {
        if (absl::IsCancelled(suggested.status()))
          return suggested.status();
        std::cerr << "Scoreboard proposal unavailable: " << suggested.status() << '\n';
        proposal_message = "Automatic detection unavailable. Select the four corners manually; see the run log.";
      } else if (suggested->has_value()) {
        Polygon polygon;
        for (size_t i = 0; i < polygon.size(); ++i)
          polygon[i] = {(**suggested).corners[i].x, (**suggested).corners[i].y};
        auto validated = ValidateAndOrder(polygon, canvas.width, canvas.height);
        if (!validated.ok()) {
          std::cerr << "Scoreboard proposal rejected: " << validated.status() << '\n';
          proposal_message = "Automatic corners could not be used. Select the four corners manually; see the run log.";
        } else {
          initial = *validated;
          proposal_message = "Suggested scoreboard corners. Review or adjust them, then save.";
        }
      } else {
        proposal_message = "No confident scoreboard found. Please select its four corners.";
      }
    } catch (const std::exception& error) {
      std::cerr << "Scoreboard proposal failed: " << error.what() << '\n';
      proposal_message = "Automatic detection failed. Select the four corners manually; see the run log.";
    }
  }
  HM_RETURN_IF_ERROR(cancellation());
  // Small authenticated metadata response shared by the native Qt dialog and
  // browser. It never changes config.yaml or outlives this canvas generation.
  std::ostringstream initial_json;
  initial_json << "{\"message\":\"" << proposal_message << "\",\"points\":[";
  if (initial.has_value() && !IsDisabled(*initial)) {
    for (size_t i = 0; i < initial->size(); ++i) {
      if (i)
        initial_json << ',';
      initial_json << '[' << (*initial)[i].x << ',' << (*initial)[i].y << ']';
    }
  }
  initial_json << "]}";
  std::cerr << "Scoreboard corners are not configured. Open this private, expiring URL:\n  " << expected_origin
            << "/?token=" << token << "\n";
  std::cerr << std::flush;

  const auto deadline = std::chrono::steady_clock::now() + kTokenLifetime;
  while (std::chrono::steady_clock::now() < deadline) {
    HM_RETURN_IF_ERROR(cancellation());
    fd_set reads;
    FD_ZERO(&reads);
    FD_SET(server, &reads);
    timeval timeout{0, 100000};
    const int selected = ::select(server + 1, &reads, nullptr, nullptr, &timeout);
    if (selected < 0) {
      if (errno == EINTR)
        continue;
      return absl::InternalError("Scoreboard selector wait failed");
    }
    if (selected == 0)
      continue;
    const int client = ::accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
    if (client < 0) {
      if (errno == EINTR)
        continue;
      return absl::InternalError("Scoreboard selector accept failed");
    }
    struct ClientCleanup {
      int fd;
      ~ClientCleanup() {
        ::close(fd);
      }
    } client_cleanup{client};
    const auto client_deadline = std::min(deadline, std::chrono::steady_clock::now() + client_lifetime());
    auto request = read_request(client, client_deadline, is_cancelled);
    HM_RETURN_IF_ERROR(cancellation());
    if (!request.ok()) {
      respond_to_client(
          client,
          400,
          "Bad Request",
          "text/plain; charset=utf-8",
          std::string(request.status().message()),
          client_deadline);
      continue;
    }
    const auto host = request->headers.find("host");
    const bool valid_host = host != request->headers.end() &&
        (host->second == expected_host ||
         (bind_host == "127.0.0.1" && host->second == "localhost:" + std::to_string(port)));
    if (!valid_host || !target_has_token(request->target, token)) {
      respond_to_client(
          client, 403, "Forbidden", "text/plain; charset=utf-8", "Invalid selector capability\n", client_deadline);
      continue;
    }
    const std::string path = target_path(request->target);
    if (request->method == "GET" && path == "/") {
      respond_to_client(
          client,
          200,
          "OK",
          "text/html; charset=utf-8",
          selector_html(canvas.width, canvas.height, initial),
          client_deadline);
      continue;
    }
    if (request->method == "GET" && path == "/image") {
      respond_to_client(client, 200, "OK", "image/png", snapshot_bytes, client_deadline);
      continue;
    }
    if (request->method == "GET" && path == "/alignment") {
      respond_to_client(client, 200, "OK", "application/json", review.Dump(), client_deadline);
      continue;
    }
    if (request->method == "GET" && path == "/initial") {
      respond_to_client(client, 200, "OK", "application/json", initial_json.str(), client_deadline);
      continue;
    }
    const auto origin = request->headers.find("origin");
    if (request->method != "POST" || origin == request->headers.end() ||
        (origin->second != expected_origin &&
         (bind_host != "127.0.0.1" || origin->second != "http://localhost:" + std::to_string(port)))) {
      respond_to_client(
          client, 403, "Forbidden", "text/plain; charset=utf-8", "Invalid mutation origin\n", client_deadline);
      continue;
    }
    if (path == "/cancel") {
      respond_to_client(client, 200, "OK", "text/plain; charset=utf-8", "Selection cancelled\n", client_deadline);
      return absl::CancelledError("Scoreboard selection was cancelled");
    }
    Polygon polygon{};
    std::optional<YAML::Node> alignment;
    if (path == "/save" || path == "/review-frame") {
      auto parsed = parse_polygon(request->body, alignment);
      if (!parsed.ok()) {
        respond_to_client(
            client,
            400,
            "Bad Request",
            "text/plain; charset=utf-8",
            std::string(parsed.status().message()),
            client_deadline);
        continue;
      }
      auto ordered = ValidateAndOrder(*parsed, canvas.width, canvas.height);
      if (!ordered.ok()) {
        respond_to_client(
            client,
            400,
            "Bad Request",
            "text/plain; charset=utf-8",
            std::string(ordered.status().message()),
            client_deadline);
        continue;
      }
      polygon = *ordered;
      if (path == "/review-frame") {
        const auto frame = review.Has("alignment")
            ? review_image(encoded, {canvas.width, canvas.height}, polygon, *layout)
            : absl::StatusOr<std::string>(absl::InvalidArgumentError("No saved game alignment to review"));
        if (frame.ok())
          respond_to_client(client, 200, "OK", "image/png", *frame, client_deadline);
        else
          respond_to_client(
              client, 400, "Bad Request", "text/plain", std::string(frame.status().message()), client_deadline);
        continue;
      }
      absl::Status valid;
      if (review.Has("alignment") && !alignment)
        valid = absl::InvalidArgumentError("Review the game alignment before saving these corners.");
      if (alignment && alignment->size()) {
        if (!layout || layout->profile.empty() || (*alignment)["layout"].as<std::string>() != layout->key)
          valid = absl::InvalidArgumentError("The reviewed layout differs from the playing scoreboard layout.");
        else
          valid = scoreboard::AlignedReadingProfile(layout->profile, (*alignment)["bounds"].as<scoreboard::LayoutBox>())
                      .status();
        if (valid.ok())
          valid = check_saved_orientation(canvas.scoreboard, *layout);
      }
      if (!valid.ok()) {
        respond_to_client(client, 400, "Bad Request", "text/plain", std::string(valid.message()), client_deadline);
        continue;
      }
    } else if (path != "/none") {
      respond_to_client(
          client, 404, "Not Found", "text/plain; charset=utf-8", "Unknown selector endpoint\n", client_deadline);
      continue;
    }
    HM_RETURN_IF_ERROR(cancellation());
    SaveFailure failure = SaveFailure::kBeforeWrite;
    auto saved =
        save_selection(game_dir, polygon, canvas_generation, {}, {}, alignment, canvas.selection_state, &failure);
    if (!saved.ok()) {
      respond_to_client(
          client,
          500,
          "Internal Server Error",
          "text/plain; charset=utf-8",
          std::string(saved.message()),
          client_deadline);
      // A Save that failed ahead of its one write left the settings as they were, whatever its status. It
      // lost to a change of the game since this page opened (another alignment, stitched output, snapshot or
      // scoreboard; the output's name or the snapshot taken away, as the desktop's Save Preset of a turned
      // rotation takes them while its run plays; a file of the game replaced while the Save read it), or it
      // could not take a lock or read the settings. The page has said why and cannot save there any more.
      // That is a selection that was not made, as a Cancel is, and no failure of the run that asked for it:
      // the caller goes on as behind a Cancel, and a later request opens a page on the game as it is then, or
      // fails to open one. The line names no status code, which the calibration failure analysis would take
      // for the cause of a later failure. Two failures stay the selector's own and are returned: the write's,
      // behind which the settings may have changed, and a Save refused because the game is no longer this
      // process's, where a run that has lost its game must not be made to play on.
      if (failure == SaveFailure::kBeforeWrite) {
        const std::string notice = "Scoreboard selection not saved: " + std::string(saved.message());
        std::cerr << notice + "\n" << std::flush;
        return absl::CancelledError(notice);
      }
      return saved;
    }
    respond_to_client(
        client, 200, "OK", "text/plain; charset=utf-8", "Scoreboard configuration saved\n", client_deadline);
    return absl::OkStatus();
  }
  return absl::DeadlineExceededError("Scoreboard selector capability expired");
}

} // namespace hm::stitching
