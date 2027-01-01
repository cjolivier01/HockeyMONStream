#pragma once

#include <gst/gst.h>
#include <gst/video/video.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/PreviewResolution.h"
#include "hstream/src/libs/draw_display/RinkMiniMapOptions.h"
#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/program/VaProgramSink.h"
#include "yaml-cpp/yaml.h"

// What the preview of an AMD launch is made with: the settings of each channel's output, read from the
// launch's resolved document, from the windows the launch named and from the environment. A channel's output
// is the AMD launcher's own (program/VaProgramBridge.h over program/VaProgramSink.h); what is decided here is
// what that output is asked for.
//
// A launch's preview has up to four channels. Program's picture is the render sink's: it is there in every
// launch with a render sink, it keeps the run's pace where the launch asks for normal speed, and it plays
// the recorded sound. Stitched shows the whole panorama, and each camera's channel that camera's picture as
// the stitcher is given it: these are there for a window the desktop named, show each picture as it comes,
// play no sound, and must not hold the run.
//
// On a launch that only stitches (unit 29b) the stage's stream is the panorama, and the render sink's picture
// is that: the stitched monitor (StitchedMonitor.h). It is the render sink's as Program's is, with the pace
// and the sound, and under the desktop's channels it has Stitched's name; such a launch has no Program.
//
// Where each setting comes from:
//
//   `runtime.amd` of the document: the device (`gpu_id`), the surfaces a preview's pool holds
//   (`output_pool_frames`), the outputs' two deadlines (`operation_timeout_ms`, `cancellation_poll_ms`), the
//   largest encoded packet, which a preview has no use for and its sink is given all the same, and the
//   reader's queue (`reader_queue_frames`), from which the element a branch ends in has how many serialized
//   events it keeps.
//
//   `desktop_preview` of the document: the bounds of a side (`max_width`, `max_height`), the GPU memory one
//   preview may take (`max_gpu_bytes`, and under the low memory profile at most `low_memory_max_gpu_bytes`)
//   and the filter of the fit (`interpolation`, as an archive names its filter). A picture is shown in its
//   own shape, as large as those allow, and is never enlarged (hm::preview::NativePreviewSize).
//
//   `preview_reference` of the document: the size the layers' marks are measured against (`program_width`,
//   `program_height`), for every channel: the layers keep their size on a texture of any density.
//
//   The launch: `--render-realtime` as the run takes it, for the render sink's preview alone (Program's, or
//   the stitched monitor); the desktop's window for each channel (`--ui-preview-windows`), or the launch's
//   own for the render sink's (`--render-window-id`).
//
//   The environment: HSTREAM_AMD_PREVIEW_OFFSCREEN (every preview draws into no window, and then a window's
//   number only names its channel), HSTREAM_RENDER_AUDIO_MUTED (the sound starts muted), and the desktop's
//   Rink checkbox: HSTREAM_UI_PREVIEW_RINK_MAP with its run (HSTREAM_UI_PREVIEW_RINK_MAP_RUN) and the map's
//   size and place (HSTREAM_UI_PREVIEW_RINK_MAP_SIZE, HSTREAM_UI_PREVIEW_RINK_MAP_POSITION). Where the
//   environment names no size or no place, the document's `hstream_ui.preview_rink_map` does: the AMD
//   launcher's rule.
//
// What the run's first pair gives is not here: the cameras' colorimetry, which each output's surface is
// tagged with, and the sound.
// docs/gpu-backend-one-application-plan.md, units 28, 29b and 31h.
namespace hm::application::amd {

// The picture a channel shows. kMonitor (unit 29b) is the panorama as the render sink's own picture, on a
// launch that only stitches: the stitched monitor.
enum class PreviewPicture { kProgram, kStitched, kCamera, kMonitor };

// A channel: its picture and, for a camera's, which camera (0 is the left).
struct PreviewChannelName {
  PreviewPicture picture = PreviewPicture::kProgram;
  unsigned camera = 0;
};

// The desktop's name of a channel: `program`, `stitched`, `source<camera>`. The stitched monitor is
// `stitched` too: the desktop's Stitched channel of a launch that only stitches.
std::string PreviewChannelText(const PreviewChannelName& channel);

// The channel a name of the desktop's is. Nothing for any other text: `none` is no channel, and a camera
// is named by its number in decimal digits alone. `stitched` is Stitched's channel here: whether a launch
// has Stitched's or the stitched monitor under that name is its stage's to say (StitchedMonitor.h).
std::optional<PreviewChannelName> PreviewChannelOf(const std::string& name);

// What the environment asks of a launch's preview.
struct PreviewEnvironment {
  // Every preview draws into no window.
  bool offscreen = false;
  // The sound the Program preview plays starts muted.
  bool muted = false;
  // The desktop's Rink checkbox: the reviewed rink map is drawn on Program's and on Stitched's preview.
  bool rink_map = false;
  // The desktop's number of the run it starts, as the desktop wrote it: `0` where it wrote none.
  std::string rink_map_run = "0";
  // The map's size and place, where the environment names them.
  std::optional<std::string> rink_map_size, rink_map_position;
};

// The environment as `variable` answers it: the value of a variable, or null where it is not set. Refused
// in the AMD launcher's words: HSTREAM_AMD_PREVIEW_OFFSCREEN set to anything but 0 or 1. The map's variables
// are read where the checkbox is on, and passed over otherwise.
absl::StatusOr<PreviewEnvironment> ReadPreviewEnvironment(const std::function<const char*(const char*)>& variable);

// The process's own environment.
absl::StatusOr<PreviewEnvironment> ReadPreviewEnvironment();

// The reviewed rink map on the previews of a launch whose desktop asked for it.
struct PreviewRinkMapChoice {
  // The desktop's run, which each preview's reports of the map name.
  uint64_t run = 0;
  // The same as the desktop wrote it, for the record that says the map is ready.
  std::string run_text;
  // Where the map is drawn and how large, and which side wore the dark sweaters where the game says.
  draw_display::RinkMiniMapOptions options;
};

// The choice of a launch: nothing where the environment's checkbox is off. The size and the place are the
// environment's where it names them, and else the document's `hstream_ui.preview_rink_map.size` and
// `.position`. Refused in the AMD launcher's words: a run that is no number, and a size or a place the map
// has not. A document that names neither, where the environment does not either, is an invalid argument
// that names the key.
absl::StatusOr<std::optional<PreviewRinkMapChoice>> ResolvePreviewRinkMap(
    const YAML::Node& document,
    const PreviewEnvironment& environment,
    std::optional<bool> home_is_dark);

// What a launch gives every channel of its preview.
struct PreviewLaunch {
  // `runtime.amd`: the HIP device, which is the previews' too; the surfaces a preview's pool holds; the
  // outputs' deadlines; the largest encoded packet.
  int device = 0;
  unsigned pool_frames = 0;
  GstClockTime operation_timeout = 0, cancellation_poll = 0;
  size_t maximum_encoded_packet_bytes = 0;
  // How many serialized events the element a branch ends in keeps for its output: the AMD launcher's count.
  guint pending_events = 0;
  // `desktop_preview`, under the launch's memory profile.
  hm::preview::DesktopResolution resolution{};
  // `preview_reference`: the size the layers' marks are measured against.
  std::pair<unsigned, unsigned> overlay_reference{};
  // The filter of a picture's fit to its preview.
  gpu::RgbResizeFilter filter = gpu::RgbResizeFilter::kArea;
  // Whether Program's preview keeps the run's pace.
  bool realtime = false;
};

// The document's part of a launch, with the launch's memory profile and whether it plays at normal speed.
// What the document's readers refuse is refused in their words: `runtime.amd` (ResolveAmdProgramSettings),
// `desktop_preview` and `preview_reference` (common/PreviewResolution.h).
absl::StatusOr<PreviewLaunch> ReadPreviewLaunch(const YAML::Node& document, bool low_memory, bool realtime);

// One channel's output.
struct PreviewOutputSettings {
  PreviewChannelName channel{};
  // The picture as its branch brings it.
  int picture_width = 0, picture_height = 0;
  // The output's sink but for two things the run's first pair gives: the cameras' colorimetry, and the
  // sound of Program's preview. Its picture (`sink.video`) is the preview's: the picture above in its own
  // shape, as large as the desktop's bounds for one preview allow, ten bits a sample at the pair clock's
  // rate, never enlarged. Program's preview keeps the run's pace where the launch does, and so does the
  // stitched monitor; Stitched's and a camera's never do, and each of their waits has a quarter of the
  // time the launch gives an output's.
  hm::program::VaProgramSinkConfig sink{};
  // The filter of the fit.
  gpu::RgbResizeFilter filter = gpu::RgbResizeFilter::kArea;
};

// The settings of the output of `channel`, for a picture of `width` by `height` at the pair clock's rate,
// drawn into `window` (0: a window of the output's own, or none at all where the launch draws into none)
// through `gl_context` (the display of a launch that draws into no window, or null).
//
// `sized` is the size a launch asked the output's own window to have (unit 31h: the panorama's window,
// scaled, as the configurator wrote it for the render sink): the preview is of that size, whatever the
// desktop's bounds, as the AMD launcher's scaled window is. Without one the preview is the picture in its
// own shape, as large as the desktop's bounds allow.
//
// Invalid arguments: a picture or a rate that is none, a picture the desktop's bounds do not hold
// (hm::preview::NativePreviewSize's words), and a size that is none.
absl::StatusOr<PreviewOutputSettings> ResolvePreviewOutput(
    const PreviewLaunch& launch,
    const PreviewChannelName& channel,
    int width,
    int height,
    int rate_n,
    int rate_d,
    uintptr_t window,
    GstContext* gl_context,
    const std::optional<std::pair<int, int>>& sized = std::nullopt);

// The window a channel's preview is given. With the desktop's channels (`channels`, by their names): the
// desktop's window for that channel, and nothing for a channel the desktop named no window for. Without
// them: for the render sink's picture, Program's or the stitched monitor's, the launch's own window
// (`render_window`), which is 0 for a window the preview makes itself, and nothing for any other channel.
// In a launch that draws into no window (`offscreen`) every window that would be given is 0: the numbers
// then only say which channels there are.
std::optional<uintptr_t> PreviewWindowOf(
    const std::map<std::string, guint64>& channels,
    gint64 render_window,
    bool offscreen,
    const PreviewChannelName& channel);

} // namespace hm::application::amd
