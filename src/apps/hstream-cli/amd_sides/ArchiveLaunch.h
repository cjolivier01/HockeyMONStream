#pragma once

#include <gst/gst.h>

#include <functional>
#include <memory>
#include <optional>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveOutputs.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSinks.h"
#include "src/apps/hstream-cli/amd_sides/AudioRoute.h"
#include "src/apps/hstream-cli/amd_sides/MonitorSound.h"
#include "src/apps/hstream-cli/amd_sides/PreviewBranch.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "yaml-cpp/yaml.h"

// The archives of one instance of the one application on AMD, from the launch to the outputs: what the
// sinks' seam makes of a configuration that enables archives, in the order the application asks for it.
//
// When the application makes the instance's sinks (create_sink_bin), each Program archive's settings are
// made from the application's parse of its sink (ArchiveSettings.h), said as the AMD launcher says them
// (`HSTREAM_AMD_ARCHIVE`), and its file is opened where the application named it (ArchiveOutputs.h): what
// can turn a launch down is asked before anything flows. Then the bin is made (ArchiveSinks.h).
// The stitched archive is the panorama as its encoder takes it, and no panorama is known before the
// first one comes: its sink is tried with Program's picture in the panorama's place, for what it refuses
// of any picture, and its file is opened; its settings are made, and said, at the first panorama.
// When the application makes the instance's audio (create_hmaudio_bin, which comes after the sinks),
// nothing goes into the graph: the camera whose sound the archives carry is kept (AudioRoute.h).
// At the run's first picture each output is opened from the run's record (RunRecord.h): the cameras'
// colorimetry and the first pair's time, which nothing knows before the cameras are read, and, for an
// instance with sound, the selected camera's chapters and where its track begins. The stitched archive's
// output is opened the same way at the first panorama, which has to be the stitcher's ten-bit one, blue
// first: the archive is ten-bit HEVC, and an eight-bit panorama would be encoded without the precision its
// stream claims (the AMD launcher's rule).
// When the sinks are destroyed (destroy_sink_bin) what was kept is forgotten.
//
// A render sink is Program's preview (PreviewBranch.h, unit 28), in the same bin and by the same steps but
// for what an archive alone has: it has no settings of an encoder, no file and no record at the launch.
// Its branch's bin is the element of the preview's `program` channel, which the launch's preview makes.
// Its output is opened at the run's first Program picture from the run's record and from what the
// launch's preview knows by then (its window, its display, the rink map), with the recorded track the
// instance's archives carry, played on the device the audio's block names: a preview with sound and an
// archive beside it read the same camera. A sink that discards may stand beside it.
//
// On a launch that only stitches the instance's stream is the panorama, and its render sink is the stitched
// monitor (StitchedMonitor.h, unit 29b): the same branch and the same steps, with the channel `stitched`,
// the panorama's size read at the first picture in the place of Program's, and its own words where its
// output fails.
//
// A file the launch made that no output took goes again: where the sinks' own refusals turn the launch
// down, where the sinks are forgotten before an output took it (a stop or an error before the first
// picture), where the process ends with its sinks never destroyed (a launch that a later builder turns
// down: the application then ends with its pipeline as it stands), and where its output cannot be opened.
// A file the launch found, as a managed run's reserved file, is never removed. A file an output took stays
// as that output left it: whole, or as far as it was written where the run is stopped. A process that
// ends without its exit handlers (a kill, an abort, _exit) leaves the empty file a launch made, and the
// next launch takes it.
// docs/gpu-backend-one-application-plan.md, units 26, 28, 29b, 30b and 31h.
namespace hm::application::amd {

// What a launch gives every archive of an instance. The seam's function reads it: Program's picture from
// the stage's context, the encoders from the launch's device, the rest from the resolved document.
struct ArchiveLaunch {
  // Program's picture as the cropper makes it, at the pair clock's rate.
  ArchiveSource program{};
  // Which channel the instance's render sink is (unit 29b): Program's, or on a launch that only stitches
  // the stitched monitor's (StitchedMonitor.h), whose picture is the panorama and not `program`.
  PreviewChannelName render_sinks{};
  // The application said that the render sink's video is the panorama's own window (set_local_render_video
  // with the calibration's window: its line is the panorama's and names no window of a desktop's). The
  // stitched monitor of such an instance has the size its render sink's own section names (unit 31h). In a
  // launch the start-up opens only the configurator writes one there, for a scaled window (`--show-scaled`):
  // the ratio times the larger camera's picture, fitted to the panorama's shape, which is the AMD
  // launcher's rule for that window too. A section without a size leaves the monitor sized as every
  // preview is, and so does a launch under the desktop's windows, where the launcher passes the ratio by.
  bool panoramas_window = false;
  // What the device's encoders take.
  ArchiveEncoders encoders;
  // `runtime.amd`: the device, the surfaces an encoder may hold, the outputs' deadlines and the largest
  // encoded packet.
  ArchiveDevice device{};
  // How many serialized events a branch's element keeps for its output: the AMD launcher's count.
  guint pending_events = 0;
  // `runtime.amd.output.keyframe_interval`, for an archive no layer gave an interval.
  unsigned default_keyframe_interval = 0;
  // `runtime.amd.audio`, or why it cannot be read: said only by an instance with sound.
  absl::StatusOr<AudioBounds> audio = absl::FailedPreconditionError("The audio's bounds were not read");
  // The instance's outputs are closed (unit 30b; CalibrationRecord.h, OutputsOf): the sinks of a graph that
  // prepares a stitching calibration and is retired for it. Each archive's settings are resolved, so that a
  // configuration that is refused is refused before the calibration's work; no file's place is taken, no
  // archive's line is said and no output is ever opened. The graph that replaces this one takes the files.
  bool closed = false;
  // What the launch asks of the pipeline when the sinks go from NULL to READY (ArchiveSinks.h, `going_up`):
  // Program's copy of a ten-bit panorama, which every pipeline of the stage needs prepared (PanoramaCopy.h).
  std::function<absl::Status()> going_up;
};

// The document's part of a launch: `runtime.amd`'s device and bounds, the default keyframe interval, the
// audio's bounds. The caller adds Program's picture and the encoders.
absl::StatusOr<ArchiveLaunch> ReadArchiveLaunch(const YAML::Node& document);

// What the instance asks of the run and of the launcher's outputs. The application's are TheArchiveRun();
// a test hands its own.
struct ArchiveRun {
  // RunRecord.h's, each asked at the first picture. The sinks are not made for a run without one of them.
  std::function<std::optional<run::FirstPair>()> first;
  std::function<std::optional<run::Positions>()> positioned;
  std::function<std::optional<run::Recordings>()> recording;
  // A pair is out, with the timestamp of the picture that made it whole; the stream's end is out.
  std::function<void(GstClockTime timestamp)> picture_out;
  std::function<void()> end_out;
  // Opens one Program archive's output (OpenProgramArchive).
  std::function<absl::StatusOr<std::unique_ptr<ArchiveOutput>>(
      const ArchiveSettings& settings,
      ArchiveFile file,
      const ArchiveDevice& device,
      const ArchiveClock& clock,
      const std::optional<ArchiveSound>& sound,
      GstElement* handoff,
      ArchivePictureTaken taken)>
      open_program;
  // Opens the stitched archive's output (OpenStitchedArchive).
  std::function<absl::StatusOr<std::unique_ptr<ArchiveOutput>>(
      const ArchiveSettings& settings,
      ArchiveFile file,
      const ArchiveDevice& device,
      const ArchiveClock& clock,
      const std::optional<ArchiveSound>& sound,
      std::pair<int, int> panorama,
      guint pending_events,
      ArchivePictureTaken taken)>
      open_stitched;
  // Program's preview, for a configuration with a render sink. The sinks are not made for one without
  // these three.
  // The element of the preview's `program` channel, by the name its branch has (NewProgramPreviewChannel
  // with the launch's parts): a floating reference. Asked once, while the sinks are made.
  std::function<GstElement*(const char* name)> preview_channel;
  // What the launch's preview gives the output: asked at the run's first Program picture.
  std::function<absl::StatusOr<ProgramPreview>()> preview;
  // Opens the output (OpenPreviewOutput).
  std::function<absl::StatusOr<std::unique_ptr<PreviewOutput>>(
      const PreviewOutputSettings& settings,
      const PreviewClock& clock,
      const std::optional<PreviewSound>& sound,
      const std::optional<PreviewRinkMap>& rink_map,
      GstElement* handoff,
      PreviewPictureTaken taken)>
      open_preview;
};
ArchiveRun TheArchiveRun();

// Whether the configuration enables an archive or a render sink for source `index`: such an instance's
// sinks are made here, and any other instance's are not.
bool HasArchiveSink(guint count, const NvDsSinkSubBinConfig* configs, guint index);

// The sinks of an instance with archives, as create_sink_bin is asked for them. Each Program archive's
// settings are said on the standard output, one `HSTREAM_AMD_ARCHIVE` line an archive in the order of the
// configuration, and each archive's file is opened. Nothing is made, said or opened where anything is
// refused: a file this call made is removed again, and a file it found is left as it was. The stitched
// archive's line is said at the first panorama.
//
// A launch whose outputs are closed (`launch.closed`) has the same sinks with nothing behind them: what the
// settings refuse is refused, and no line is said and no file opened. The instance still stands for the
// questions the application asks of its sinks: its sound's route, its preview's channel, its mute.
//
// Refused by name: what ArchiveSettings.h and ArchiveSinks.h refuse. At the first panorama, as an error of
// the bin's: a panorama that is not the stitcher's ten-bit one, by name, and what the settings refuse of
// the panorama's size. At the first Program picture, as an error of the bin's: what the preview's settings
// refuse of Program's picture and of the desktop's bounds (PreviewSettings.h), and a preview that plays an
// instance's sound without the device it plays on. For the stitched monitor, at the first panorama: the
// same, and a panorama whose size cannot be read at the sinks (StitchedMonitor.h).
absl::Status MakeLaunchArchiveSinks(
    guint count,
    NvDsSinkSubBinConfig* configs,
    NvDsSinkBin* bin,
    guint index,
    const ArchiveLaunch& launch,
    ArchiveRun run);

// Whether `sinks` is an instance this side made archives for.
bool HasLaunchArchiveSinks(const NvDsSinkBin* sinks);

// One enabled audio block of an instance with archives or a preview, as create_hmaudio_bin is asked for it:
// the camera whose sound the instance's outputs carry is kept, and nothing is put into a graph. `monitor`
// is how Program's preview plays that sound (MonitorSound.h): kept for an instance with a render sink, and
// not read for any other. Refused by name what AudioRoute.h refuses, a second block for the instance, and
// bounds that cannot be read.
absl::Status RouteLaunchAudio(
    const NvDsHmAudioConfig& block,
    const NvDsSinkBin* sinks,
    const std::optional<MonitorSound>& monitor = std::nullopt);

// Whether the instance of `sinks` has a render sink: Program's preview is among its outputs.
bool HasLaunchPreview(const NvDsSinkBin* sinks);

// The element of the preview's `program` channel of the instance of `sinks`, with a reference of the
// caller's; null for an instance without a render sink.
GstElement* LaunchPreviewChannel(const NvDsSinkBin* sinks);

// Mutes the sound Program's preview of the instance of `sinks` plays, or lets it be heard. How many
// branches took it: 1 where the instance's preview plays the instance's sound, else 0.
guint MuteLaunchPreview(const NvDsSinkBin* sinks, bool muted);

// The sinks are destroyed: every instance is forgotten. A file no output took is closed, and removed where
// this launch made it. The outputs themselves are the bins' and go with them. A process that ends with
// instances it never forgot forgets them as it ends.
void ForgetLaunchArchiveSinks();

} // namespace hm::application::amd
