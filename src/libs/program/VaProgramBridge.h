#pragma once

#include "hstream/src/libs/draw_display/RinkMiniMap.h"
#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/media/AudioPlaylist.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/VaProgramSink.h"

namespace hm::program {

struct VaBridgeAudio {
  media::Mp4AudioReaderConfig reader;
  std::vector<std::filesystem::path> chapters;
  GstClockTime source_offset;
};

// The reviewed rink map an encoded output draws on each picture, and how. The
// prepared map is shared and immutable. The branch reads the tracked players
// from the frame's own metadata.
struct VaBridgeRinkMap {
  std::shared_ptr<const stitching::PlaybackRinkMap> map;
  draw_display::RinkMiniMapOptions options;
};

// One owner for one Program output branch. The graph must supply a
// NewProgramHandoffSink element. Create returns once the VA sink and optional
// audio playlist have opened on their owner thread.
class VaProgramBridge {
 public:
  // Delivered on the output owner thread after the encoder branch accepts both
  // the picture and its recorded audio. pts uses the upstream generation clock.
  using FrameCompleted = std::function<void(uint64_t sequence, GstClockTime pts, GstClockTime duration)>;
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> Create(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      gpu::RgbResizeFilter filter,
      std::optional<VaBridgeAudio> audio);
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> Create(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      gpu::RgbResizeFilter filter,
      std::optional<VaBridgeAudio> audio,
      FrameCompleted completed,
      std::optional<VaBridgeRinkMap> rink_map = std::nullopt);
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> Create(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      ArchiveInterpolation archive_method,
      std::optional<VaBridgeAudio> audio);
  // The stitched tee carries an unmarked panorama. Draw the mandatory mark on
  // its private encoder surface. Program copies inherit theirs from the cropper.
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> CreateStitchedArchive(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      std::optional<VaBridgeAudio> audio);
  ~VaProgramBridge();
  VaProgramBridge(const VaProgramBridge&) = delete;
  VaProgramBridge& operator=(const VaProgramBridge&) = delete;

  absl::Status SetPaused(bool paused);
  // Looks at the output's own pipeline for a failure, as each picture does.
  // While the bridge is paused no picture comes, and an encoder that fails
  // then is found here.
  absl::Status Poll();
  absl::Status SetAudioMuted(bool muted);
  absl::Status SetWindow(uintptr_t window);
  absl::Status SetPreviewVisible(bool visible, GstClockTime minimum_time);
  absl::StatusOr<bool> PreviewReady();

  // Call before issuing the graph's flush. On return all work on the old
  // generation is retired. Data resumes after the branch's FLUSH_STOP with
  // this sequence, so a stale flush cannot admit the next seek's data.
  absl::Status BeginSeek(guint32 flush_sequence);
  // Before a position's first picture, which is before the first picture of
  // all or after BeginSeek: where the recorded track stands at that
  // position's time zero. A branch without recorded audio refuses.
  absl::Status SetAudioOrigin(GstClockTime source_offset);
  // A graceful caller drives the upstream graph through EOS in PLAYING and
  // waits here before tearing it down or committing any output.
  absl::Status Wait();
  void Cancel();

 private:
  friend class VaStitchedArchiveBranch;
  // The caller already fitted the encoder input against the device limits.
  // Keep the original geometry so a changing panorama cannot silently resize.
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> CreateStitchedArchive(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      std::optional<VaBridgeAudio> audio,
      std::pair<int, int> panorama,
      ArchiveInterpolation interpolation,
      FrameCompleted completed = {},
      std::optional<VaBridgeRinkMap> rink_map = std::nullopt);
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> Open(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      gpu::RgbResizeFilter filter,
      std::optional<VaBridgeAudio> audio,
      std::optional<std::pair<int, int>> panorama,
      FrameCompleted completed = {},
      std::optional<VaBridgeRinkMap> rink_map = std::nullopt);
  struct Impl;
  explicit VaProgramBridge(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::program
