#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/GameTimeline.h"

#include <glib.h>
#ifdef __linux__
#include <fcntl.h>
#include <sys/stat.h>
#endif
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>

#include <opencv2/imgproc.hpp>
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/RuntimeConsole.h"
#include "hstream/src/libs/program/ProgramGpu.h"
#include "hstream/src/libs/runtime_worker/Json.h"
#include "hstream/src/libs/scoreboard/ReadingFilter.h"
#include "hstream/src/libs/scoreboard/ReadingKernel.h"
#include "hstream/src/libs/scoreboard/ScoreboardRectangle.h"
#include "hstream/src/libs/scoreboard/TeamIconCodec.h"

namespace hm::scoreboard {
namespace {
using Quad = std::array<std::array<float, 2>, 4>;
absl::Status Gpu(cudaError_t error) {
  return error == cudaSuccess ? absl::OkStatus() : absl::InternalError(cudaGetErrorString(error));
}
// HIP can wait for other streams' host callbacks when destroying even an idle stream.
// Reuse one nonblocking stream per device for retirement. It only receives frees for
// observations whose producer work has finished; a reader never borrows it to do a read.
class RetirementStreams {
 public:
  cudaError_t Get(int device, cudaStream_t& result) {
    std::lock_guard<std::mutex> guard(mutex_);
    auto found = streams_.find(device);
    if (found != streams_.end()) {
      result = found->second;
      return cudaSuccess;
    }
    const auto error = cudaStreamCreateWithFlags(&result, cudaStreamNonBlocking);
    if (error == cudaSuccess)
      streams_.emplace(device, result);
    return error;
  }
  ~RetirementStreams() {
    int former;
    if (cudaGetDevice(&former) != cudaSuccess)
      return;
    for (auto [device, stream] : streams_)
      if (cudaSetDevice(device) == cudaSuccess)
        (void)cudaStreamDestroy(stream);
    (void)cudaSetDevice(former);
  }

 private:
  std::mutex mutex_;
  std::map<int, cudaStream_t> streams_;
};
absl::Status CheckRate(uint64_t per_second) {
  if (per_second < 1 || per_second > uint64_t{kMaximumReadingsPerSecond})
    return absl::InvalidArgumentError(
        "rink.scoreboard.readings.per_second must be a whole number from 1 to " +
        std::to_string(kMaximumReadingsPerSecond));
  return absl::OkStatus();
}
// The rate as it is configured: decimal digits and nothing else. A key that is absent is no scalar either.
absl::StatusOr<uint64_t> ReadRate(const YAML::Node& node) {
  uint64_t rate = 0;
  if (node.IsDefined() && node.IsScalar()) {
    const auto& text = node.Scalar();
    if (!text.empty() && text.size() <= 9 && text.find_first_not_of("0123456789") == std::string::npos)
      rate = std::stoull(text);
  }
  auto status = CheckRate(rate);
  if (!status.ok())
    return status;
  return rate;
}
absl::StatusOr<Plan> ReadingPlan(
    const Quad& polygon,
    Orientation flip,
    const gpu::Image& image,
    const ReadingLayout& layout) {
  std::vector<cv::Point2f> source;
  for (const auto& point : polygon) {
    if (!std::isfinite(point[0]) || !std::isfinite(point[1]) || point[0] < 0 || point[1] < 0 ||
        point[0] > image.width - 1 || point[1] > image.height - 1)
      return absl::InvalidArgumentError("Reading corners outside scoreboard source");
    source.emplace_back(point[0], point[1]);
  }
  if (!cv::isContourConvex(source) || cv::contourArea(source) < 1)
    return absl::InvalidArgumentError("Expected four convex scoreboard corners");
  const auto destination = RectangleCorners(layout.width, layout.height, flip);
  const auto inverse = cv::getPerspectiveTransform(destination, source);
  Plan p{image.width, image.height, layout.width, layout.height, 0, 0, layout.width, layout.height, {}};
  for (int i = 0; i < 9; ++i)
    p.inverse[i] = inverse.at<double>(i / 3, i % 3);
  if (!ValidatePlan(p))
    return absl::InvalidArgumentError("Invalid scoreboard reading homography");
  return p;
}
// Which fields the filter treats as clocks: those whose formats have a separator.
std::map<std::string, bool> Clocks(const ReadingLayout& layout) {
  std::map<std::string, bool> clocks;
  for (const auto& [name, formats] : layout.fields)
    clocks[name] = formats.front().pattern != "number";
  return clocks;
}
} // namespace

absl::StatusOr<Teams> ReadScoreboardTeams(const YAML::Node& teams) {
  Teams result{};
  for (const char* side : {"home", "away"}) {
    const auto path = std::string("rink.scoreboard.teams.") + side;
    const auto team = teams && teams.IsMap() ? teams[side] : YAML::Node();
    const auto name = team && team.IsMap() ? team["name"] : YAML::Node();
    if (!name || !name.IsScalar() || !ValidTeamName(name.Scalar()))
      return absl::InvalidArgumentError(
          path +
          ".name must be 1 to 24 ASCII characters, starting with a letter or "
          "digit, using letters, digits or [ .&'()-], with no trailing space");
    const auto color = team["color"];
    if (!color || !color.IsScalar() || !ValidTeamColor(color.Scalar()))
      return absl::InvalidArgumentError(path + ".color must be #RRGGBB");
    auto& label = std::string_view(side) == "home" ? result.home : result.away;
    label.name = name.Scalar();
    const auto& hex = color.Scalar();
    std::from_chars(hex.data() + 1, hex.data() + hex.size(), label.rgb, 16);
    const auto icon = team["icon"];
    if (icon.IsDefined()) {
      if (!icon.IsScalar() || !ValidTeamIcon(icon.Scalar()))
        return absl::InvalidArgumentError(path + ".icon must be unpadded base64url PNG data");
      if (!icon.Scalar().empty()) {
        auto decoded = DecodeTeamIcon(icon.Scalar());
        if (!decoded.ok())
          return absl::InvalidArgumentError(path + ".icon: " + std::string(decoded.status().message()));
        label.icon = *decoded;
      }
    }
  }
  return result;
}

namespace {
std::filesystem::path EditorLayoutPath() {
  const char* directory = std::getenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
  if (!directory || directory[0] != '/')
    return {};
  return std::filesystem::path(directory) / "selected-layout.json";
}

absl::StatusOr<std::optional<runtime_worker::Json>> EditorSelection(const std::filesystem::path& path) {
  if (path.empty())
    return std::nullopt;
  // The browser can publish from a different NFS client. Revalidate the
  // directory before looking up a name that was absent when the run started.
#ifdef __linux__
  struct statx info{};
  (void)::statx(AT_FDCWD, path.parent_path().c_str(), AT_STATX_FORCE_SYNC, STATX_BASIC_STATS, &info);
#endif
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    if (errno == ENOENT)
      return std::nullopt;
    return absl::UnavailableError("Cannot open edited scoreboard layout");
  }
  std::string bytes(128 * 1024 + 1, '\0');
  input.read(bytes.data(), bytes.size());
  if (!input.eof())
    return absl::InvalidArgumentError("Edited scoreboard layout exceeds its size limit");
  bytes.resize(input.gcount());
  try {
    return runtime_worker::Json::Parse(bytes);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}
} // namespace

absl::StatusOr<bool> ReadingSettings::LoadEditorLayout(uint64_t generation) {
  const auto selected = EditorSelection(EditorLayoutPath());
  if (!selected.ok())
    return selected.status();
  if (!*selected)
    return false;
  try {
    const auto& update = **selected;
    if (generation && update.Text("generation") != std::to_string(generation))
      return false;
    auto next = *this;
    next.profile = update.Get("profile").Dump();
    next.layout_key = update.Text("key");
    const auto parsed = ReadingLayout::Parse(next.profile);
    if (!parsed.ok())
      return parsed.status();
    const auto fitNode = update.Get("alignment");
    next.alignment.reset();
    const auto fit = fitNode.IsNull() || (fitNode.IsObject() && fitNode.Keys().empty())
        ? absl::OkStatus()
        : next.ReadAlignment(YAML::Load(fitNode.Dump()));
    if (!fit.ok())
      return fit;
    profile = std::move(next.profile);
    layout_key = std::move(next.layout_key);
    alignment = next.alignment;
    return true;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

absl::Status ReadingSettings::SaveEditorAlignment() const {
  const auto path = EditorLayoutPath();
  auto selected = EditorSelection(path);
  if (!selected.ok())
    return selected.status();
  if (!*selected)
    return absl::OkStatus();
  try {
    // Corner review and layout editing are mutually exclusive. Only carry
    // this fit forward for the exact profile the selector was given.
    auto& snapshot = **selected;
    if (snapshot.Text("key") != layout_key || snapshot.Get("profile").Dump() != profile)
      return absl::FailedPreconditionError("The active scoreboard layout changed during corner review");
    runtime_worker::Json fit;
    if (alignment) {
      auto bounds = runtime_worker::Json::Array();
      for (const auto value : *alignment)
        bounds.Append(value);
      fit.Set("layout", layout_key);
      fit.Set("bounds", bounds);
    }
    snapshot.Set("alignment", fit);
    if (!g_file_set_contents(path.c_str(), snapshot.Dump().c_str(), -1, nullptr))
      return absl::UnavailableError("Cannot update the playback layout after corner review");
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

absl::Status ReadingSettings::ReadAlignment(const YAML::Node& node) {
  alignment.reset();
  try {
    if (node.IsDefined() && !node.IsNull() && node["layout"].as<std::string>() == layout_key)
      alignment = node["bounds"].as<LayoutBox>();
  } catch (const YAML::Exception& e) {
    return absl::InvalidArgumentError(std::string("Invalid game scoreboard alignment: ") + e.what());
  }
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<Reader>> ReadingSettings::CreateReader() const {
  if (!alignment)
    return Reader::Create(profile, per_second, log_readings);
  const auto adjusted = AlignedReadingProfile(profile, *alignment);
  if (!adjusted.ok())
    return adjusted.status();
  return Reader::Create(*adjusted, per_second, log_readings);
}

absl::StatusOr<ReadingSettings> ResolveReadingSettings(const YAML::Node& config) {
  try {
    const auto scoreboard = config["rink"]["scoreboard"];
    const auto name = scoreboard["display"].as<std::string>();
    const auto readings = scoreboard["readings"];
    ReadingSettings result;
    if (name == "real")
      result.display = DisplayMode::kReal;
    else if (name == "both")
      result.display = DisplayMode::kBoth;
    else if (name == "none")
      result.display = DisplayMode::kNone;
    else if (name == "generated")
      result.display = DisplayMode::kGenerated;
    else
      return absl::InvalidArgumentError("Scoreboard display must be real, generated, both, or none");
    const auto rate = ReadRate(readings["per_second"]);
    if (!rate.ok())
      return rate.status();
    result.per_second = *rate;
    try {
      result.log_readings = readings["log"].as<bool>();
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError("rink.scoreboard.readings.log must be a boolean");
    }
    try {
      result.record_timeline = readings["record"].as<bool>();
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError("rink.scoreboard.readings.record must be a boolean");
    }
    const auto bytes = ResolveTimelineBytes(config);
    if (!bytes.ok())
      return bytes.status();
    result.record_max_bytes = *bytes;
    // The interval's former key is not an alias. A run that reads a board would have published by it.
    std::string selected;
    const auto edited = result.LoadEditorLayout();
    if (!edited.ok())
      return edited.status();
    const auto reads_board = [&]() -> absl::StatusOr<ReadingSettings> {
      if (readings["sample_ms"].IsDefined())
        return absl::InvalidArgumentError(
            "rink.scoreboard.readings.sample_ms is no longer read: remove it and set "
            "rink.scoreboard.readings.per_second, a whole number of readings a second");
      if (result.display == DisplayMode::kGenerated || result.display == DisplayMode::kBoth) {
        const auto teams = ReadScoreboardTeams(scoreboard["teams"]);
        if (!teams.ok())
          return teams.status();
        result.teams = *teams;
      }
      if (*edited)
        return result;
      result.layout_key = selected;
      const auto alignment = result.ReadAlignment(scoreboard["layout_alignment"]);
      if (!alignment.ok())
        return alignment;
      return result;
    };
    if (*edited)
      return reads_board();
    const auto selection = readings["layout"];
    if (!selection.IsDefined())
      return absl::InvalidArgumentError("Missing scoreboard readings.layout");
    selected = selection.IsNull() ? "" : selection.as<std::string>();
    if (selected == "@rink" || selected.rfind("managed:", 0) == 0) {
      const auto contents = readings["catalog"];
      if (!contents.IsDefined() || contents.IsNull()) {
        if (selected != "@rink")
          return absl::NotFoundError("The selected scoreboard layout is missing from your catalog");
        selected.clear();
      } else {
        if (!contents.IsScalar() || contents.Scalar().size() > 512 * 1024)
          return absl::InvalidArgumentError("Scoreboard layout catalog must be JSON of at most 512 KiB");
        const auto catalog = runtime_worker::Json::Parse(contents.Scalar());
        catalog.Integer("version", 1, 1);
        if (selected == "@rink") {
          const auto stitching = config["stitching"];
          const auto rink =
              stitching.IsDefined() && stitching.IsMap() ? stitching["rink_config"].as<std::string>("") : std::string{};
          const auto rinks = catalog.Get("rinks");
          selected = !rink.empty() && rinks.Has(rink.c_str()) ? rinks.Text(rink.c_str()) : "";
          static const std::regex named("(managed:[a-z0-9]+(-[a-z0-9]+)*|[a-zA-Z0-9][a-zA-Z0-9_-]{0,80})");
          if (selected.size() > 88 || (!selected.empty() && !std::regex_match(selected, named)))
            return absl::InvalidArgumentError("A rink scoreboard default must reference a named layout");
        }
        if (selected.rfind("managed:", 0) == 0) {
          const auto id = selected.substr(8);
          static const std::regex slug("[a-z0-9]+(-[a-z0-9]+)*");
          if (id.size() > 80 || !std::regex_match(id, slug))
            return absl::InvalidArgumentError("Invalid managed scoreboard layout ID");
          const auto profiles = catalog.Get("layouts");
          if (!profiles.Has(id.c_str()))
            return absl::NotFoundError("Missing managed scoreboard layout " + id);
          result.profile = profiles.Get(id.c_str()).Dump();
          const auto layout = ReadingLayout::Parse(result.profile);
          if (!layout.ok())
            return layout.status();
          return reads_board();
        }
      }
    }
    if (selected.empty()) {
      if (result.display == DisplayMode::kGenerated || result.display == DisplayMode::kBoth)
        return absl::InvalidArgumentError("A generated scoreboard requires rink.scoreboard.readings.layout");
      return result;
    }
    std::filesystem::path path(selected);
    // A desktop launch carries paths containing option separators as local URIs.
    if (selected.rfind("file:", 0) == 0) {
      gchar* host = nullptr;
      gchar* filename = g_filename_from_uri(selected.c_str(), &host, nullptr);
      const bool local = !host || g_ascii_strcasecmp(host, "localhost") == 0;
      g_free(host);
      if (filename)
        path = filename;
      g_free(filename);
      if (!local || !path.is_absolute())
        return absl::InvalidArgumentError("Expected a local absolute scoreboard layout URI");
    }
    if (path.is_absolute())
      selected = path.string();
    if (!path.is_absolute()) {
      static const std::regex bundled("[a-zA-Z0-9][a-zA-Z0-9_-]{0,80}");
      if (!std::regex_match(selected, bundled))
        return absl::InvalidArgumentError("Use a bundled scoreboard layout name or absolute JSON path");
      auto root = baseline_config::resolve_root();
      if (!root.ok())
        return root.status();
      path = *root / "scoreboard-layouts" / (selected + ".json");
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
      return absl::NotFoundError("Missing scoreboard layout file " + path.string());
    std::ifstream in(path, std::ios::binary);
    result.profile.resize(65537);
    in.read(result.profile.data(), result.profile.size());
    if (!in.eof())
      return absl::InvalidArgumentError("Scoreboard profile unreadable or exceeds 64 KiB");
    result.profile.resize(static_cast<size_t>(in.gcount()));
    const auto layout = ReadingLayout::Parse(result.profile);
    if (!layout.ok())
      return layout.status();
    return reads_board();
  } catch (const std::exception& e) {
    return absl::InvalidArgumentError(std::string("Invalid scoreboard settings: ") + e.what());
  }
}
struct Reader::Impl {
  ReadingLayout layout;
  uint64_t interval;
  bool log_readings;
  ReadingFilter filter;
  // When the next observation is due, and the time of the last frame.
  std::optional<uint64_t> next, previous;
  std::optional<Observation> observation;
  uint64_t reads{0};
  uint64_t published{0};
  Quad polygon{};
  Orientation flip{};
  std::optional<Plan> plan;
  int device{-1};
  uchar4* board{nullptr};
  ReadingCell* cells{nullptr};
  int8_t* results{nullptr};
  uint8_t* strengths{nullptr};
  int* registration_scratch{nullptr};
  std::vector<int8_t> host;
  std::vector<uint8_t> host_strengths;
  // What the kernel leaves in its scratch after the scores: the offset it applied to the game clock's cells
  // first, and whether it found the clock's lamps there. Empty for a layout without a scratch.
  std::vector<int> host_registration;
  bool uploaded{false};
  Impl(ReadingLayout parsed, uint64_t per_second, bool log_readings)
      : layout(std::move(parsed)),
        // In whole nanoseconds, rounded down: never longer than a frame of a recording at this rate, so a rate at
        // or above the frame rate is due at every frame of a recording whose frame times are exact.
        interval(1000000000 / per_second),
        log_readings(log_readings),
        filter(Clocks(layout)),
        host(layout.cells.size()),
        host_strengths(2 * layout.cells.size()),
        host_registration(RegistrationScratch(layout.registration) - RegistrationScores(layout.registration)) {}
  // Every Observe drains all submitted work, on error as well as success.
  ~Impl() {
    (void)ReleaseDevice();
  }
  cudaError_t ReleaseDevice() {
    if (!board)
      return cudaSuccess;
    int former;
    auto status = cudaGetDevice(&former);
    if (status != cudaSuccess)
      return status;
    const bool change_device = former != device;
    if (change_device && (status = cudaSetDevice(device)) != cudaSuccess)
      return status;
    // Read drains every use, even on error. The producer's stream may already be gone.
    static RetirementStreams streams;
    cudaStream_t retirement;
    status = streams.Get(device, retirement);
    if (status == cudaSuccess)
      status = cudaFreeAsync(board, retirement);
    if (status == cudaSuccess) {
      board = nullptr;
      uploaded = false;
      device = -1;
      status = cudaStreamSynchronize(retirement);
    }
    if (change_device) {
      const auto restored = cudaSetDevice(former);
      if (status == cudaSuccess)
        status = restored;
    }
    return status;
  }
  absl::Status Prepare(cudaStream_t stream) {
    int current;
    auto error = cudaGetDevice(&current);
    if (error != cudaSuccess)
      return Gpu(error);
    if (board && device != current)
      return absl::FailedPreconditionError("Scoreboard reader changed GPU");
    if (uploaded)
      return absl::OkStatus();
    device = current;
    size_t pixels = size_t(layout.width) * layout.height, count = layout.cells.size();
    const size_t scratch_bytes = RegistrationScratch(layout.registration) * sizeof(int);
    // The board, the cells, the registration scratch, then a code and two strengths for each cell.
    if (!board)
      error = cudaMallocAsync(
          reinterpret_cast<void**>(&board),
          pixels * sizeof(uchar4) + count * (sizeof(ReadingCell) + sizeof(int8_t) + 2 * sizeof(uint8_t)) +
              scratch_bytes,
          stream);
    if (error != cudaSuccess)
      return Gpu(error);
    cells = reinterpret_cast<ReadingCell*>(board + pixels);
    registration_scratch = scratch_bytes ? reinterpret_cast<int*>(cells + count) : nullptr;
    results = reinterpret_cast<int8_t*>(cells + count) + scratch_bytes;
    strengths = reinterpret_cast<uint8_t*>(results + count);
    error = cudaMemcpyAsync(cells, layout.cells.data(), count * sizeof(ReadingCell), cudaMemcpyHostToDevice, stream);
    uploaded = error == cudaSuccess;
    return Gpu(error);
  }
};
Reader::Reader(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Reader::~Reader() = default;
absl::StatusOr<std::unique_ptr<Reader>> Reader::Create(
    std::string_view profile,
    uint64_t per_second,
    bool log_readings) {
  auto status = CheckRate(per_second);
  if (!status.ok())
    return status;
  auto layout = ReadingLayout::Parse(std::string(profile));
  if (!layout.ok())
    return layout.status();
  return std::unique_ptr<Reader>(new Reader(std::make_unique<Impl>(std::move(*layout), per_second, log_readings)));
}
void Reader::Reset() {
  impl_->plan.reset();
  impl_->next.reset();
  impl_->previous.reset();
  impl_->observation.reset();
  impl_->filter.Reset();
}
absl::Status Reader::Stop() {
  Reset();
  return Gpu(impl_->ReleaseDevice());
}
const Observation* Reader::latest() const {
  return impl_->observation ? &*impl_->observation : nullptr;
}
uint64_t Reader::reads() const {
  return impl_->reads;
}
uint64_t Reader::published() const {
  return impl_->published;
}
absl::Status Reader::Observe(
    const gpu::Image& image,
    const Quad& polygon,
    Orientation flip,
    uint64_t time,
    cudaStream_t stream) {
  return Observe(image, polygon, flip, time, stream, nullptr);
}

absl::Status Reader::Observe(
    const gpu::Image& image,
    const Quad& polygon,
    Orientation flip,
    uint64_t time,
    cudaStream_t stream,
    const Observation** published) {
  if (published)
    *published = nullptr;
  auto& p = *impl_;
  if (time > INT64_MAX) {
    Reset();
    return absl::InvalidArgumentError("Scoreboard requires a valid game timestamp");
  }
  if (!p.plan || polygon != p.polygon || flip.horizontal != p.flip.horizontal || flip.vertical != p.flip.vertical ||
      image.width != p.plan->source_width || image.height != p.plan->source_height ||
      (p.previous && time < *p.previous)) {
    Reset();
    auto plan = ReadingPlan(polygon, flip, image, p.layout);
    if (!plan.ok())
      return plan.status();
    p.plan = *plan;
    p.polygon = polygon;
    p.flip = flip;
  }
  const bool repeated = p.previous == time;
  p.previous = time;
  const bool due = !p.next || time >= *p.next;
  // The filter alone says which frames to read, so that what is read does not depend on how often a reading is
  // published. It counts its reads, so a frame is read once. The first frame after a reset is one it asks for.
  const bool read = !repeated && p.filter.Wants(static_cast<int64_t>(time));
  if (!due && !read)
    return absl::OkStatus();
  if (read) {
    auto status = Read(image, time, stream);
    if (!status.ok())
      return status;
  }
  if (!due)
    return absl::OkStatus();
  const auto scheduled = p.next.value_or(time);
  p.next = scheduled + ((time - scheduled) / p.interval + 1) * p.interval;
  p.observation = Observation{p.layout.name, time, p.filter.Publish(static_cast<int64_t>(time))};
  ++p.published;
  if (published)
    *published = &*p.observation;
  if (p.log_readings)
    WriteRuntimeRecord(("HSTREAM_SCOREBOARD_READING " + p.observation->JsonLine()).c_str());
  return absl::OkStatus();
}

absl::Status Reader::Read(const gpu::Image& image, uint64_t time, cudaStream_t stream) {
  auto& p = *impl_;
  auto status = p.Prepare(stream);
  if (status.ok())
    status =
        Gpu(playcropper::CompositeScoreboard(
            image,
            {p.board,
             size_t(p.layout.width) * sizeof(uchar4),
             p.layout.width,
             p.layout.height,
             gpu::PixelFormat::kRgba8},
            *p.plan,
            stream));
  if (status.ok())
    status = Gpu(ClassifyCells(
        p.board,
        p.layout.red_only,
        p.layout.width,
        p.layout.height,
        p.cells,
        p.layout.cells.size(),
        p.layout.registration,
        p.registration_scratch,
        p.results,
        p.strengths,
        stream));
  if (status.ok())
    status = Gpu(cudaMemcpyAsync(p.host.data(), p.results, p.host.size(), cudaMemcpyDeviceToHost, stream));
  if (status.ok())
    status = Gpu(
        cudaMemcpyAsync(p.host_strengths.data(), p.strengths, p.host_strengths.size(), cudaMemcpyDeviceToHost, stream));
  if (status.ok() && p.registration_scratch)
    status = Gpu(cudaMemcpyAsync(
        p.host_registration.data(),
        p.registration_scratch + RegistrationScores(p.layout.registration),
        p.host_registration.size() * sizeof(int),
        cudaMemcpyDeviceToHost,
        stream));
  auto complete = Gpu(cudaStreamSynchronize(stream));
  if (!status.ok() || !complete.ok()) {
    p.uploaded = false;
    Reset();
    return status.ok() ? complete : status;
  }
  ++p.reads;
  // A layout without a scratch is read where its cells are, and no lamps were found.
  int dx = 0, dy = 0;
  bool registered = false;
  if (!p.host_registration.empty()) {
    dx = p.host_registration[0];
    dy = p.host_registration[1];
    const int found = RegistrationFound(p.layout.registration) - RegistrationScores(p.layout.registration);
    registered = p.host_registration[found] != 0;
  }
  const auto read = p.layout.Decode(time, p.host, p.host_strengths);
  p.filter.Push(static_cast<int64_t>(time), read.fields, dx, dy, registered, read.alternatives);
  return absl::OkStatus();
}
} // namespace hm::scoreboard
