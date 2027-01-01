// What the preview of an AMD launch is made with (PreviewSettings.h).
// docs/gpu-backend-one-application-plan.md, units 28 and 29b.
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"

#include <algorithm>
#include <charconv>
#include <string_view>
#include <system_error>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/VaSinkConversion.h"

namespace hm::application::amd {
namespace {
constexpr char kCamera[] = "source";

// A whole number as the desktop writes one: decimal digits and nothing else.
template <class Number>
bool WholeNumber(std::string_view text, Number* number) {
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), *number);
  return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

// One of the map's two preferences: the environment's where it names one, else the document's.
absl::StatusOr<std::string> MapPreference(
    const YAML::Node& document,
    const std::optional<std::string>& named,
    const char* key) {
  if (named)
    return *named;
  const std::string path = std::string("hstream_ui.preview_rink_map.") + key;
  try {
    const auto saved = hm::get_node(document, path);
    if (saved && saved->IsScalar())
      return saved->Scalar();
  } catch (const YAML::Exception&) {
    // A document that is no map has no such key.
  }
  return absl::InvalidArgumentError("Missing " + path);
}
} // namespace

std::string PreviewChannelText(const PreviewChannelName& channel) {
  switch (channel.picture) {
    case PreviewPicture::kProgram:
      return "program";
    case PreviewPicture::kStitched:
    // The stitched monitor has Stitched's name (unit 29b).
    case PreviewPicture::kMonitor:
      return "stitched";
    case PreviewPicture::kCamera:
      break;
  }
  return kCamera + std::to_string(channel.camera);
}

std::optional<PreviewChannelName> PreviewChannelOf(const std::string& name) {
  if (name == "program")
    return PreviewChannelName{PreviewPicture::kProgram, 0};
  if (name == "stitched")
    return PreviewChannelName{PreviewPicture::kStitched, 0};
  const std::string_view text = name;
  const size_t prefix = sizeof(kCamera) - 1;
  if (text.substr(0, prefix) != kCamera)
    return std::nullopt;
  const std::string_view digits = text.substr(prefix);
  // The number as it is written when a camera is counted: digits alone, which the reading below holds, and
  // no zero before another digit.
  if (digits.size() > 1 && digits.front() == '0')
    return std::nullopt;
  unsigned camera = 0;
  if (!WholeNumber(digits, &camera))
    return std::nullopt;
  return PreviewChannelName{PreviewPicture::kCamera, camera};
}

absl::StatusOr<PreviewEnvironment> ReadPreviewEnvironment(const std::function<const char*(const char*)>& variable) {
  const auto is = [&](const char* name, std::string_view value) {
    const char* set = variable(name);
    return set && value == set;
  };
  PreviewEnvironment environment;
  if (const char* offscreen = variable("HSTREAM_AMD_PREVIEW_OFFSCREEN");
      offscreen && std::string_view(offscreen) != "0") {
    if (std::string_view(offscreen) != "1")
      return absl::InvalidArgumentError("HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1");
    environment.offscreen = true;
  }
  environment.muted = is("HSTREAM_RENDER_AUDIO_MUTED", "1");
  environment.rink_map = is("HSTREAM_UI_PREVIEW_RINK_MAP", "1");
  if (environment.rink_map) {
    if (const char* run = variable("HSTREAM_UI_PREVIEW_RINK_MAP_RUN"))
      environment.rink_map_run = run;
    if (const char* size = variable("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE"))
      environment.rink_map_size = size;
    if (const char* position = variable("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION"))
      environment.rink_map_position = position;
  }
  return environment;
}

absl::StatusOr<PreviewEnvironment> ReadPreviewEnvironment() {
  return ReadPreviewEnvironment([](const char* name) { return g_getenv(name); });
}

absl::StatusOr<std::optional<PreviewRinkMapChoice>> ResolvePreviewRinkMap(
    const YAML::Node& document,
    const PreviewEnvironment& environment,
    std::optional<bool> home_is_dark) {
  if (!environment.rink_map)
    return std::optional<PreviewRinkMapChoice>();
  PreviewRinkMapChoice choice;
  choice.run_text = environment.rink_map_run;
  if (!WholeNumber(std::string_view(choice.run_text), &choice.run))
    return absl::InvalidArgumentError("HSTREAM_UI_PREVIEW_RINK_MAP_RUN is a run number");
  const auto size = MapPreference(document, environment.rink_map_size, "size");
  if (!size.ok())
    return size.status();
  const auto position = MapPreference(document, environment.rink_map_position, "position");
  if (!position.ok())
    return position.status();
  const bool sized = *size == "icon" || *size == "compact" || *size == "standard" || *size == "large";
  const bool placed = *position == "upper-right" || *position == "upper-left" || *position == "lower-left";
  if (!sized || !placed)
    return absl::InvalidArgumentError(
        "The preview rink mini-map has no size " + *size + " or no position " + *position);
  choice.options = draw_display::RinkMiniMapPreferences(*size, *position, home_is_dark);
  return std::optional<PreviewRinkMapChoice>(std::move(choice));
}

absl::StatusOr<PreviewLaunch> ReadPreviewLaunch(const YAML::Node& document, bool low_memory, bool realtime) {
  const auto amd = hm::program::ResolveAmdProgramSettings(document);
  if (!amd.ok())
    return amd.status();
  const auto resolution = hm::preview::ReadDesktopResolution(document, low_memory);
  if (!resolution.ok())
    return resolution.status();
  const auto reference = hm::preview::ReadPreviewReferenceGeometry(document);
  if (!reference.ok())
    return reference.status();
  // The desktop names the fit's filter as an archive names its own, by the same numbers.
  const auto filter =
      hm::playcropper::VaArchiveFilter(static_cast<hm::program::ArchiveInterpolation>(resolution->interpolation));
  if (!filter.ok())
    return filter.status();
  PreviewLaunch launch;
  launch.device = amd->gpu_id;
  launch.pool_frames = amd->output_pool_frames;
  launch.operation_timeout = amd->operation_timeout_ns;
  launch.cancellation_poll = amd->cancellation_poll_ns;
  launch.maximum_encoded_packet_bytes = amd->maximum_encoded_packet_bytes;
  // The AMD launcher's count for a preview's element: the events of a stream's start, and one for each
  // pair the reader may hold.
  launch.pending_events = 8 + amd->reader_queue_frames;
  launch.resolution = *resolution;
  launch.overlay_reference = {reference->program_width, reference->program_height};
  launch.filter = *filter;
  launch.realtime = realtime;
  return launch;
}

absl::StatusOr<PreviewOutputSettings> ResolvePreviewOutput(
    const PreviewLaunch& launch,
    const PreviewChannelName& channel,
    int width,
    int height,
    int rate_n,
    int rate_d,
    uintptr_t window,
    GstContext* gl_context,
    const std::optional<std::pair<int, int>>& sized) {
  const std::string name = PreviewChannelText(channel);
  if (width <= 0 || height <= 0)
    return absl::InvalidArgumentError("The preview of " + name + " has no picture");
  if (rate_n <= 0 || rate_d <= 0)
    return absl::InvalidArgumentError("The preview of " + name + " has no frame rate");
  if (sized && (sized->first <= 0 || sized->second <= 0))
    return absl::InvalidArgumentError("The preview of " + name + " was asked for a window of no size");
  // A window the launch sized is of that size; any other preview is as large as the desktop's bounds allow.
  const absl::StatusOr<std::pair<unsigned, unsigned>> size = sized
      ? absl::StatusOr<std::pair<unsigned, unsigned>>(
            std::pair<unsigned, unsigned>(static_cast<unsigned>(sized->first), static_cast<unsigned>(sized->second)))
      : hm::preview::NativePreviewSize(
            launch.resolution, static_cast<unsigned>(width), static_cast<unsigned>(height), launch.pool_frames);
  if (!size.ok())
    return size.status();
  PreviewOutputSettings settings;
  settings.channel = channel;
  settings.picture_width = width;
  settings.picture_height = height;
  settings.filter = launch.filter;
  hm::program::VaProgramSinkConfig& sink = settings.sink;
  sink.kind = hm::program::VaProgramSinkKind::kPreview;
  sink.device = launch.device;
  if (!gst_video_info_set_format(
          &sink.video, GST_VIDEO_FORMAT_P010_10LE, static_cast<guint>(size->first), static_cast<guint>(size->second)))
    return absl::InvalidArgumentError("Invalid size for the preview of " + name);
  sink.video.fps_n = rate_n;
  sink.video.fps_d = rate_d;
  sink.video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  sink.pool_frames = launch.pool_frames;
  sink.operation_timeout = launch.operation_timeout;
  sink.cancellation_poll = launch.cancellation_poll;
  // The render sink's own picture: Program's, or on a launch that only stitches the stitched monitor's
  // (unit 29b).
  const bool program = channel.picture == PreviewPicture::kProgram || channel.picture == PreviewPicture::kMonitor;
  // Program's preview keeps the run's pace, and so does the stitched monitor. Stitched's and a camera's show
  // each picture as it comes.
  sink.realtime = program && launch.realtime;
  if (!program) {
    // Neither may hold the run: its sink's own waits, of which the stream's end is one, get a quarter of
    // the time the launch gives an output's. Its poll comes down with them: the launch's own can be longer
    // than that quarter, and a wait that polls once at its deadline is no shorter.
    sink.operation_timeout = launch.operation_timeout / 4;
    sink.cancellation_poll = std::min(sink.cancellation_poll, sink.operation_timeout);
  }
  // A preview writes no file: no descriptor, and the encoder's two numbers stay nought.
  sink.output_fd = -1;
  sink.maximum_encoded_packet_bytes = launch.maximum_encoded_packet_bytes;
  sink.window = window;
  sink.gl_context = gl_context;
  sink.overlay_reference = launch.overlay_reference;
  return settings;
}

std::optional<uintptr_t> PreviewWindowOf(
    const std::map<std::string, guint64>& channels,
    gint64 render_window,
    bool offscreen,
    const PreviewChannelName& channel) {
  uintptr_t window = 0;
  if (channels.empty()) {
    // The launch's own window is the render sink's: Program's, or the stitched monitor's (unit 29b).
    if (channel.picture != PreviewPicture::kProgram && channel.picture != PreviewPicture::kMonitor)
      return std::nullopt;
    window = render_window > 0 ? static_cast<uintptr_t>(render_window) : 0;
  } else {
    const auto named = channels.find(PreviewChannelText(channel));
    if (named == channels.end())
      return std::nullopt;
    window = static_cast<uintptr_t>(named->second);
  }
  return offscreen ? 0 : window;
}

} // namespace hm::application::amd
