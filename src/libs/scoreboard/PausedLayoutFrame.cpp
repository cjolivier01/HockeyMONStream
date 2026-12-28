#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <optional>
#include <sstream>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/RuntimeConsole.h"
#include "hstream/src/libs/program/ProgramGpu.h"
#include "hstream/src/libs/runtime_worker/Json.h"
#include "hstream/src/libs/scoreboard/CameraRegion.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/ScoreboardRectangle.h"

namespace hm::scoreboard {
namespace {
constexpr char kDirectory[] = "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR";
constexpr char kProperty[] = "hstream-paused-scoreboard-layout-frame-v1";
constexpr char kReceiverHistory[] = "hstream-scoreboard-receiver-history";
using Owner = std::shared_ptr<PausedLayoutFrame>;
using Polygon = PausedLayoutFrame::Polygon;

absl::StatusOr<Plan> LayoutPlan(const gpu::Image& source, const Polygon& quad, Orientation flip, int limit) {
  if (limit < 2 || limit > 8192)
    return absl::InvalidArgumentError("Check the scoreboard preview dimension limit.");
  auto region = MakeCameraRegion(quad, source.width, source.height, 1);
  if (!region.ok())
    return region.status();
  std::array<cv::Point2f, 4> corners;
  for (size_t i = 0; i < 4; ++i)
    corners[i] = {quad[i][0], quad[i][1]};
  const auto w = 1 + (cv::norm(corners[0] - corners[1]) + cv::norm(corners[2] - corners[3])) / 2;
  const auto h = 1 + (cv::norm(corners[1] - corners[2]) + cv::norm(corners[3] - corners[0])) / 2;
  const auto scale = std::min(1., std::min(limit, kMaximumLayoutDimension) / std::max(w, h));
  const int width = std::max(2, int(std::lround(w * scale))), height = std::max(2, int(std::lround(h * scale)));
  const auto inverse = cv::getPerspectiveTransform(RectangleCorners(width, height, flip), corners);
  Plan plan{source.width, source.height, width, height, 0, 0, width, height, {}};
  for (int i = 0; i < 9; ++i)
    plan.inverse[i] = static_cast<float>(inverse.at<double>(i / 3, i % 3));
  if (!ValidatePlan(plan))
    return absl::InvalidArgumentError("Check the scoreboard corners in the current stitched frame.");
  return plan;
}

// All temporary and final names are relative to the opened, owner-only run
// directory. A failed write cannot expose a partially encoded PNG or receipt.
bool Replace(int dir, const char* name, const void* bytes, size_t size) {
  const std::string temporary = std::string(".") + name + ".tmp";
  int fd = openat(dir, temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0)
    return false;
  const auto cleanup = absl::MakeCleanup([&] {
    if (fd >= 0)
      close(fd);
    unlinkat(dir, temporary.c_str(), 0);
  });
  const auto* next = static_cast<const uint8_t*>(bytes);
  while (size) {
    const auto written = write(fd, next, size);
    if (written <= 0) {
      if (written < 0 && errno == EINTR)
        continue;
      return false;
    }
    next += written;
    size -= written;
  }
  const int closed = close(fd);
  fd = -1;
  return !closed && renameat(dir, temporary.c_str(), dir, name) == 0;
}
} // namespace

struct PausedLayoutFrame::Impl {
  struct Stitched {
    Polygon polygon;
    Orientation flip;
    std::string generation;
    int limit;
    Timeline timeline;
    bool camera = false;
  };
  std::shared_ptr<const Stitched> stitched;
  std::mutex mutex;
  bool flushing = false;
  std::string reason = "Waiting for a current scoreboard frame.";
  const char* source = nullptr;
  Unavailable unavailable = Unavailable::kTransient;
  std::optional<Plan> plan;
  Polygon polygon{};
  Orientation flip{};
  int limit = 0, device = -1;
  struct Sample {
    GstClockTime frame_pts = GST_CLOCK_TIME_NONE;
    uint64_t game_time = 0;
    const char* source = nullptr;
  };
  // Bound both renderer queues by the same GPU byte budget. Browser
  // presentation also includes the encoder, network and decoder latency.
  static constexpr size_t kLocalFrames = 16;
  static constexpr size_t kReceiverFrames = 128;
  static constexpr size_t kMaximumBytes = 64u << 20;
  std::array<Sample, kReceiverFrames> samples{};
  bool receiver_history = false;
  size_t Slots(size_t bytes) const {
    return std::min(receiver_history ? kReceiverFrames : kLocalFrames, kMaximumBytes / bytes);
  }
  size_t count = 0, next = 0;
  cudaStream_t last_stream = nullptr;
  void* pixels = nullptr;
  size_t capacity = 0;
  // All GPU work uses the producer stream. Observe is called before its
  // ordinary frame-completion fence. The event also orders pause readback.
  cudaEvent_t complete = nullptr;
  ~Impl() {
    if (device < 0)
      return;
    int previous;
    if (cudaGetDevice(&previous) != cudaSuccess || cudaSetDevice(device) != cudaSuccess)
      return;
    if (complete)
      (void)cudaEventSynchronize(complete);
    if (pixels)
      (void)gpu::FreeDeviceReady(pixels);
    if (complete)
      (void)cudaEventDestroy(complete);
    (void)cudaSetDevice(previous);
  }
  void Announce() const {
    const char* token = nullptr;
    switch (unavailable) {
      case Unavailable::kTransient:
        break;
      case Unavailable::kCorners:
        token = "corners";
        break;
      case Unavailable::kClock:
        token = "clock";
        break;
      case Unavailable::kCapture:
        token = "capture";
        break;
      case Unavailable::kCameraUnavailable:
        token = "camera-unavailable";
        break;
      case Unavailable::kCameraWait:
        token = "camera-wait";
        break;
    }
    std::string record = std::string("HSTREAM_SCOREBOARD_LAYOUT_READY source=") + (source ? source : "none");
    if (!source && token)
      record += std::string(" reason=") + token;
    WriteRuntimeRecord(record.c_str());
  }
  void State(const char* next, Unavailable why = Unavailable::kTransient) {
    if (source != next || unavailable != why) {
      source = next;
      unavailable = why;
      Announce();
    }
  }
  void Fail(std::string message, Unavailable why) {
    count = next = 0;
    reason = std::move(message);
    State(nullptr, why);
  }
};

PausedLayoutFrame::PausedLayoutFrame() : impl_(std::make_unique<Impl>()) {}
PausedLayoutFrame::~PausedLayoutFrame() {
  impl_->State(nullptr);
}
bool PausedLayoutFrame::Requested() {
  const char* dir = std::getenv(kDirectory);
  return dir && dir[0] == '/';
}
Owner PausedLayoutFrame::Create() {
  return Requested() ? Owner(new PausedLayoutFrame()) : nullptr;
}
void PausedLayoutFrame::Attach(GstElement* element, const Owner& frame) {
  if (!element)
    return;
  g_object_set_data_full(G_OBJECT(element), kProperty, frame ? new Owner(frame) : nullptr, [](gpointer p) {
    delete static_cast<Owner*>(p);
  });
  if (frame && g_object_get_data(G_OBJECT(element), kReceiverHistory))
    frame->EnableReceiverHistory();
}
void PausedLayoutFrame::EnableReceiverHistory(GstElement* element) {
  if (!element || !Requested())
    return;
  g_object_set_data(G_OBJECT(element), kReceiverHistory, GINT_TO_POINTER(1));
  if (auto owner = From(element))
    owner->EnableReceiverHistory();
}
void PausedLayoutFrame::EnableReceiverHistory() {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->receiver_history) {
    impl_->receiver_history = true;
    if (impl_->count)
      impl_->Fail("Waiting for a current scoreboard frame.", Unavailable::kTransient);
  }
}
Owner PausedLayoutFrame::From(GstElement* element) {
  if (!element)
    return {};
  Owner result;
  g_object_dup_data(
      G_OBJECT(element),
      kProperty,
      [](gpointer data, gpointer user) -> gpointer {
        if (data)
          *static_cast<Owner*>(user) = *static_cast<Owner*>(data);
        return nullptr;
      },
      &result);
  return result;
}
void PausedLayoutFrame::Announce(const Owner& owner) {
  if (!Requested())
    return;
  if (!owner) {
    WriteRuntimeRecord("HSTREAM_SCOREBOARD_LAYOUT_READY source=none");
    return;
  }
  std::lock_guard lock(owner->impl_->mutex);
  owner->impl_->Announce();
}
void PausedLayoutFrame::Reset(std::string reason, Unavailable why) {
  std::lock_guard guard(impl_->mutex);
  impl_->Fail(std::move(reason), why);
}

void PausedLayoutFrame::SetFlushing(bool value) {
  std::lock_guard lock(impl_->mutex);
  impl_->flushing = value;
  impl_->Fail("Waiting for a current scoreboard frame.", Unavailable::kTransient);
}
void PausedLayoutFrame::SetRecordingOrigin(GstElement* element, std::optional<uint64_t> value) {
  if (element)
    g_object_set_data_full(
        G_OBJECT(element),
        "hstream-layout-recording-origin",
        value ? new uint64_t(*value) : nullptr,
        [](gpointer data) { delete static_cast<uint64_t*>(data); });
}
uint64_t PausedLayoutFrame::RecordingTime(GstElement* element, uint64_t relative, uint64_t fallback) {
  std::optional<uint64_t> origin;
  if (element)
    g_object_dup_data(
        G_OBJECT(element),
        "hstream-layout-recording-origin",
        [](gpointer data, gpointer user) -> gpointer {
          if (data)
            *static_cast<std::optional<uint64_t>*>(user) = *static_cast<uint64_t*>(data);
          return nullptr;
        },
        &origin);
  if (!origin)
    return fallback;
  return relative <= UINT64_MAX - *origin ? *origin + relative : GST_CLOCK_TIME_NONE;
}

void PausedLayoutFrame::ConfigureStitched(GstElement* element, const YAML::Node& config, Timeline timeline) {
  if (!element || !Requested())
    return;
  auto owner = From(element);
  if (!owner) {
    owner = Create();
    Attach(element, owner);
  }
  owner->Reset();
  std::shared_ptr<const Impl::Stitched> next;
  try {
    const auto rink = config["rink"];
    const auto board = rink["scoreboard"];
    const auto camera = board["camera"];
    auto s = std::make_shared<Impl::Stitched>();
    s->camera = camera["enabled"].as<bool>();
    if (!s->camera) {
      s->generation = rink["stitched_output_generation"].as<std::string>();
      s->polygon = board["perspective_polygon"].as<Polygon>();
      s->limit = camera["preview_max_dimension"].as<int>();
      s->flip = {board["flip_horizontal"].as<bool>(), board["flip_vertical"].as<bool>()};
      s->timeline = timeline;
    }
    next = std::move(s);
  } catch (const YAML::Exception&) {
    // Geometry is optional for playback; a missing selection disables Manage.
  }
  std::atomic_store(&owner->impl_->stitched, std::move(next));
}
uint64_t PausedLayoutFrame::Timeline::Time(uint64_t pts, std::optional<uint64_t> segment_time) const {
  if (!GST_CLOCK_TIME_IS_VALID(pts))
    return GST_CLOCK_TIME_NONE;
  if (source_segment && segment_time)
    return *segment_time;
  if (fps_n <= 0 || fps_d <= 0)
    return source_segment || pts > UINT64_MAX - rebased_origin_ns ? GST_CLOCK_TIME_NONE : rebased_origin_ns + pts;
  const auto unit = uint64_t(fps_d) * GST_SECOND;
  const auto relative = gst_util_uint64_scale_round(pts, fps_n, unit);
  return relative > UINT64_MAX - origin_frame ? GST_CLOCK_TIME_NONE
                                              : gst_util_uint64_scale(relative + origin_frame, unit, fps_n);
}

void PausedLayoutFrame::ObserveStitched(
    const gpu::Image& image,
    const std::string& generation,
    uint64_t pts,
    std::optional<uint64_t> segment_time,
    cudaStream_t stream) {
  auto s = std::atomic_load(&impl_->stitched);
  if (s && s->camera)
    return Reset("The stitched-only graph has no scoreboard camera source.", Unavailable::kCameraUnavailable);
  if (!s || s->generation != generation)
    return Reset("Select the scoreboard corners for the current stitched output.", Unavailable::kCorners);
  Observe(image, s->polygon, s->flip, s->limit, s->timeline.Time(pts, segment_time), false, stream, pts);
}

void PausedLayoutFrame::Observe(
    const gpu::Image& image,
    const Polygon& polygon,
    Orientation flip,
    int limit,
    uint64_t game_time,
    bool camera,
    cudaStream_t stream,
    GstClockTime frame_pts) {
  auto& p = *impl_;
  std::lock_guard lock(p.mutex);
  if (p.flushing)
    return;
  try {
    if (game_time > INT64_MAX)
      return p.Fail("Waiting for a recording timestamp.", Unavailable::kClock);
    if (!p.plan || p.polygon != polygon || p.flip.horizontal != flip.horizontal || p.flip.vertical != flip.vertical ||
        p.limit != limit || image.width != p.plan->source_width || image.height != p.plan->source_height) {
      auto plan = LayoutPlan(image, polygon, flip, limit);
      if (!plan.ok())
        return p.Fail(std::string(plan.status().message()), Unavailable::kCorners);
      p.count = p.next = 0;
      p.plan = *plan;
      p.polygon = polygon;
      p.flip = flip;
      p.limit = limit;
    }
    int device;
    cudaError_t status = cudaGetDevice(&device);
    if (status != cudaSuccess || (p.device >= 0 && device != p.device))
      return p.Fail("The current scoreboard GPU is unavailable.", Unavailable::kCapture);
    p.device = device;
    if (!p.complete)
      status = cudaEventCreateWithFlags(&p.complete, cudaEventDisableTiming);
    const size_t bytes = size_t(p.plan->width) * p.plan->height * 4;
    const size_t slots = p.Slots(bytes);
    const size_t required = slots * bytes;
    if (status == cudaSuccess && p.capacity && p.last_stream != stream)
      status = cudaStreamWaitEvent(stream, p.complete, 0);
    if (status == cudaSuccess && p.capacity < required) {
      if (p.pixels) {
        status = cudaFreeAsync(p.pixels, stream);
        if (status == cudaSuccess) {
          p.pixels = nullptr;
          p.capacity = 0;
        }
      }
      if (status == cudaSuccess)
        status = cudaMallocAsync(&p.pixels, required, stream);
      if (status == cudaSuccess)
        p.capacity = required;
    }
    if (status == cudaSuccess)
      status = playcropper::CompositeScoreboard(
          image,
          {static_cast<unsigned char*>(p.pixels) + p.next * bytes,
           size_t(p.plan->width) * 4,
           p.plan->width,
           p.plan->height,
           gpu::PixelFormat::kRgba8},
          *p.plan,
          stream);
    if (status == cudaSuccess)
      status = cudaEventRecord(p.complete, stream);
    if (status != cudaSuccess)
      return p.Fail(
          std::string("Cannot retain the current scoreboard frame: ") + cudaGetErrorString(status),
          Unavailable::kCapture);
    p.last_stream = stream;
    const char* source = camera ? "camera" : "stitched";
    p.samples[p.next] = {frame_pts, game_time, source};
    p.next = (p.next + 1) % slots;
    p.count = std::min(p.count + 1, slots);
    p.State(source);
  } catch (const std::exception& e) {
    p.Fail(e.what(), Unavailable::kCapture);
  }
}

std::string PausedLayoutFrame::BeforeResume(uint64_t generation) {
  if (!generation || !published_pause_.compare_exchange_strong(generation, 0))
    return {};
  // Several pause/resume commands can run before the video worker gets its
  // next frame. Only another save can supersede the pending edit.
  ReadingSettings saved{};
  const auto edited = saved.LoadEditorLayout(generation);
  if (!edited.ok()) {
    g_printerr("Cannot read the saved scoreboard layout: %s\n", edited.status().ToString().c_str());
    return {};
  }
  if (!*edited)
    return {};
  editor_pause_.store(generation, std::memory_order_release);
  std::lock_guard lock(impl_->mutex);
  if (!impl_->source || std::string_view(impl_->source) != "stitched")
    return {};
  std::ostringstream corners;
  corners.imbue(std::locale::classic());
  corners << std::setprecision(std::numeric_limits<float>::max_digits10);
  const char* separator = "";
  for (const auto& point : impl_->polygon) {
    corners << separator << point[0] << ',' << point[1];
    separator = ",";
  }
  return corners.str();
}

bool PausedLayoutFrame::Publish(
    const Owner& owner,
    uint64_t generation,
    std::optional<GstClockTime> presented,
    std::optional<ReceiverFrame> receiver,
    Artifact artifact) {
  if (!Requested() || !generation)
    return false;
  const int directory = open(std::getenv(kDirectory), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (directory < 0)
    return false;
  const auto close_dir = absl::MakeCleanup([&] { close(directory); });
  struct stat st{};
  if (fstat(directory, &st) || st.st_uid != geteuid() || (st.st_mode & 077))
    return false;
  const bool requested = artifact == Artifact::kReceiverRequest;
  if ((requested && !receiver) ||
      (receiver &&
       (!presented || !GST_CLOCK_TIME_IS_VALID(*presented) || !receiver->peer || !receiver->operation ||
        !receiver->sequence || (receiver->channel != "program" && receiver->channel != "stitched"))))
    return false;
  runtime_worker::Json receipt;
  receipt.Set("version", int64_t(1));
  receipt.Set("generation", std::to_string(generation));
  try {
    if (!owner)
      throw std::runtime_error("This run has no current calibrated scoreboard frame.");
    auto& p = *owner->impl_;
    cv::Mat rgba;
    uint64_t time = 0;
    std::string source;
    {
      std::lock_guard lock(p.mutex);
      if (!p.source)
        throw std::runtime_error(p.reason);
      const size_t bytes = size_t(p.plan->width) * p.plan->height * 4;
      const size_t slots = p.Slots(bytes);
      size_t selected = (p.next + slots - 1) % slots;
      if (presented) {
        size_t matches = 0;
        for (size_t i = 0; i < p.count; ++i) {
          if (GST_CLOCK_TIME_IS_VALID(*presented) && p.samples[i].frame_pts == *presented) {
            selected = i;
            ++matches;
          }
        }
        if (matches != 1)
          throw std::runtime_error("The displayed scoreboard frame is unavailable. Resume playback and try again.");
      }
      int previous;
      if (cudaGetDevice(&previous) != cudaSuccess || cudaSetDevice(p.device) != cudaSuccess)
        throw std::runtime_error("The paused scoreboard GPU is unavailable.");
      const auto restore = absl::MakeCleanup([&] { (void)cudaSetDevice(previous); });
      rgba.create(p.plan->height, p.plan->width, CV_8UC4);
      // A graph can reach PAUSED while the last buffer's GPU work is still
      // retiring. Wait only for the already recorded event, with a deadline.
      const auto deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND / 2;
      auto status = cudaEventQuery(p.complete);
      while (status == cudaErrorNotReady && g_get_monotonic_time() < deadline) {
        g_usleep(1000);
        status = cudaEventQuery(p.complete);
      }
      if (status == cudaSuccess)
        status = cudaMemcpy(
            rgba.data, static_cast<unsigned char*>(p.pixels) + selected * bytes, bytes, cudaMemcpyDeviceToHost);
      if (status != cudaSuccess)
        throw std::runtime_error(std::string("Cannot read the paused scoreboard frame: ") + cudaGetErrorString(status));
      time = p.samples[selected].game_time;
      source = p.samples[selected].source;
      // A changed warp clears the frame history, so its orientation applies to every retained sample.
      receipt.Set("flip_horizontal", p.flip.horizontal);
      receipt.Set("flip_vertical", p.flip.vertical);
    }
    cv::cvtColor(rgba, rgba, cv::COLOR_RGBA2BGRA);
    std::vector<uint8_t> png;
    if (!cv::imencode(".png", rgba, png) ||
        !Replace(directory, requested ? "presented.png" : "frame.png", png.data(), png.size()))
      throw std::runtime_error("Cannot save the paused scoreboard frame.");
    receipt.Set("width", int64_t(rgba.cols));
    receipt.Set("height", int64_t(rgba.rows));
    receipt.Set("time_ns", std::to_string(time));
    receipt.Set("source", source);
    if (receiver) {
      runtime_worker::Json identity;
      identity.Set("channel", receiver->channel);
      identity.Set("peer", std::to_string(receiver->peer));
      identity.Set("operation", std::to_string(receiver->operation));
      identity.Set("sequence", std::to_string(receiver->sequence));
      receipt.Set("receiver_frame", identity);
    }
  } catch (const std::exception& e) {
    receipt.Set("error", e.what());
  }
  const auto json = receipt.Dump();
  if (!Replace(directory, requested ? "presented.json" : "frame.json", json.data(), json.size())) {
    g_printerr("Could not publish paused scoreboard layout receipt\n");
    return false;
  }
  if (receipt.Has("error"))
    return false;
  owner->published_pause_.store(generation, std::memory_order_release);
  return true;
}
} // namespace hm::scoreboard
