#pragma once

#include <gst/gst.h>
#include <gst/video/video.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveOutputs.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"

// The outputs of an AMD launch's preview: the AMD launcher's own (program/VaProgramBridge.h over
// program/VaProgramSink.h), behind what a channel asks of its output (PreviewChannel.h). Each converts the
// pictures of its branch to its window's surface on a thread of its own and draws them; nothing of a picture
// reaches the host but for the one a capture is asked for.
//
// Program's output is the launcher's Program preview: it keeps the run's pace where the launch does, on the
// sound monitor's clock where it plays sound, and plays the recorded track of one camera, each picture with
// the sound that covers it. Stitched's is the launcher's Stitched preview, the whole panorama with the brand
// mark, and a camera's the launcher's camera preview: both open hidden, convert nothing while hidden, wait
// for no surface, keep a failure of their own to themselves and go on taking pictures after it. On a launch
// that only stitches the render sink's output is the launcher's stitched monitor (StitchedMonitor.h, unit
// 29b): the whole panorama with the brand mark, with the pace and the sound as Program's has them.
//
// What only the run's first pair tells is given when an output is opened: the cameras' colorimetry, which
// its surface is tagged with, and the pair's time, which the sound starts from.
//
// The Rink layer of Program's and Stitched's output tints the ice with the saved field mask of the stitched
// output the launch plays. The mask is read once, when the layer is first asked for, under the
// calibration's locks and against that output's generation; an output tints only frames of that output, and
// says that it has the mask when it has put it on its device. A mask that cannot be read is said once for
// each of the two channels, in the record the desktop reads, and the layer then draws nothing:
//   HSTREAM_PREVIEW_OVERLAY channel=C rink-mask=FILE status=validation-failed message=WHY
// docs/gpu-backend-one-application-plan.md, units 28 and 29b.
namespace hm::application::amd {

// What the run's first pair tells every output of a preview.
struct PreviewClock {
  // The cameras' colorimetry as they are decoded.
  GstVideoColorimetry colorimetry{};
  // The first pair's time in the synchronized recording.
  GstClockTime first_pair = 0;
};

// The sound Program's preview plays, or the stitched monitor: the recorded track of one camera, on a device.
struct PreviewSound {
  // How the track is read, the selected camera's chapters, and where the track stands at the pair clock's
  // zero, less the first pair's time: as an archive's.
  ArchiveSound track;
  // The ALSA device it plays on; none: the default one.
  std::string device;
  // Whether it starts muted.
  bool muted = false;
  // `runtime.local_playback`: how a paced preview maps the sound's clock onto its pictures.
  std::optional<hm::gst::PacedPlaybackSettings> paced;
};

// The reviewed rink map Program's and Stitched's previews draw.
struct PreviewRinkMap {
  std::shared_ptr<const stitching::PlaybackRinkMap> map;
  PreviewRinkMapChoice choice;
};

// Opens the output of one channel, by its settings, for the element `handoff` its branch ends in. Program's
// and the stitched monitor's take the sound, where the launch has any; Program's and Stitched's take the
// rink map, where the desktop asked for it. `taken` is said for each picture the output takes.
//
// Invalid arguments: settings without a size, sound for a channel that is neither Program's nor the
// stitched monitor's, a rink map for a camera's, for the stitched monitor's or without its prepared map,
// and a recorded track without a chapter. What the launcher's output refuses is refused in its words.
absl::StatusOr<std::unique_ptr<PreviewOutput>> OpenPreviewOutput(
    const PreviewOutputSettings& settings,
    const PreviewClock& clock,
    const std::optional<PreviewSound>& sound,
    const std::optional<PreviewRinkMap>& rink_map,
    GstElement* handoff,
    PreviewPictureTaken taken);

// Where the Rink layer's mask is read from.
struct PreviewRinkMaskSource {
  // The game's directory.
  std::filesystem::path game;
  // The stitched output the launch plays, as a frame names it.
  std::string generation, authorization;
  // The calibration the launch runs under, where it runs under one; else nothing.
  std::string invalidation;
  // The panorama's size: the mask is that output's only if it is of this size.
  int canvas_width = 0, canvas_height = 0;
  // Where the build could not know the stitched output the launch plays: asked at every call for the
  // output's name as the game saves it then, and the panorama's size is the size that name holds. A graph
  // that makes its calibration itself and goes on playing is built before that calibration, and a graph
  // that replaces one retired for its calibration is built with the settings the launch resolved before it
  // (unit 30b; CalibrationRecord.h, OutputsOf): what the build read of the game is not there yet, or is of
  // the output the calibration replaces. While the game names no output there is no mask and nothing is
  // said: the calibration is still to come. Once it names one the mask is read for it, and read again
  // when a later call finds another name. None: the build's `generation` and size stand, read once.
  std::function<std::string()> generation_as_saved;
  // The channels whose previews draw the mask, by their names: each says a mask that cannot be read.
  std::vector<std::string> channels;
  // Where those records go, each a line with its end. None: the standard output.
  std::function<void(const std::string&)> say;
  // Runs a reader against the game's current mask under the calibration's locks. None: the stitching
  // library's (stitching::visit_current_field_mask). A test hands its own.
  std::function<absl::Status(const std::function<absl::Status(const std::string& mask_path)>& reader)> visit;
};

// The mask of a launch's Rink layer, for its channels (PreviewChannelParts::rink_mask): read at the first
// call, on the thread that asks, and the same answer from then on, a mask that could not be read included.
// A source that names its output as the game saves it (`generation_as_saved`) answers by that name: no mask
// while there is none, the mask read for the name once there is one, and read again for another name.
std::function<PreviewRinkMask()> ReadsPreviewRinkMask(PreviewRinkMaskSource source);

} // namespace hm::application::amd
