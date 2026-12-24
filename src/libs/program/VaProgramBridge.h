#pragma once

#include "hstream/src/apps/apps-common/RinkMaskImage.h"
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

// The reviewed rink map an output draws on each picture, and how. The
// prepared map is shared and immutable. The branch reads the tracked players
// from the frame's own metadata. An archive's map has no run; a preview's has
// the desktop's run number and its channel, `program` or `stitched`, and
// reports each change as the desktop expects.
struct VaBridgeRinkMap {
  std::shared_ptr<const stitching::PlaybackRinkMap> map;
  draw_display::RinkMiniMapOptions options;
  std::optional<uint64_t> preview_run;
  std::string preview_channel = "program";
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
  // The Stitched preview: the whole panorama of this size, fitted to the
  // preview sink's own, with the mandatory mark drawn on its surface. It
  // takes no audio. While it is not visible it takes each picture and
  // converts none, so a hidden one costs a run nothing; it starts hidden.
  //
  // It does not hold its producer, and neither does a source preview. It
  // waits for no surface: with every surface still in its window's hands it
  // leaves the picture out and takes the pair. A failure of its conversion or
  // of its sink after it has opened is its own: a picture it cannot convert,
  // a window that is gone. It keeps the failure for PreviewFailure(), hides
  // its window's pictures, takes each pair as a hidden one does, and ends
  // with the stream without an error. What the graph hands it is not its
  // own: caps it cannot take, or a frame without its metadata, end its branch
  // as they end any other.
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> CreateStitchedPreview(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      gpu::RgbResizeFilter filter,
      std::pair<int, int> panorama,
      FrameCompleted completed,
      std::optional<VaBridgeRinkMap> rink_map = std::nullopt);
  // The main calibration monitor shows the same marked panorama and owns
  // the local audio and realtime clock when there is no Program branch.
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> CreateStitchedMonitor(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      gpu::RgbResizeFilter filter,
      std::pair<int, int> panorama,
      std::optional<VaBridgeAudio> audio,
      FrameCompleted completed);
  // A source channel's preview: one camera's picture as the stitcher is given
  // it, fitted to the preview sink's size. The picture has its camera's own
  // size, whatever the branch's caps say: they are the pair's, and the two
  // cameras may differ. Nothing is drawn on it. It takes no audio, and like
  // the Stitched preview it starts hidden and converts no picture while it
  // is.
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> CreateCameraPreview(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      gpu::RgbResizeFilter filter,
      FrameCompleted completed);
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
  // Shows the preview's pictures from `minimum_time` on its timeline, or
  // hides it. Program's sink goes on drawing the picture it held until a
  // newer one comes. A Stitched or source preview that was hidden draws none
  // older than `minimum_time`: the next draw of an older one clears its
  // window. Shown already, it keeps the pictures it has been shown since it
  // was hidden last. One that has failed refuses.
  absl::Status SetPreviewVisible(bool visible, GstClockTime minimum_time);
  // Whether the selection has drawn a picture. After the stream has ended,
  // which Wait() says, this is what held when the last picture was drawn. A
  // Stitched or source preview that has failed has drawn none.
  absl::StatusOr<bool> PreviewReady();
  // The paused draw on the upstream frame metadata clock, after undoing the output rebase.
  GstClockTime PausedFramePts();
  // What a Stitched or source preview failed with, or OK. Any other output's
  // failure ends its branch and is the run's.
  absl::Status PreviewFailure();
  // A preview only: what its window's draws have done, as
  // VaProgramSink::PreviewDrawn counts them. After the stream has ended this
  // is what they had done by then. For qualification.
  absl::StatusOr<VaProgramSink::PreviewDraws> PreviewDrawn();
  // A preview only. Draws the diagnostic layers on each picture from the next
  // one on, or stops drawing them: the tracked players' boxes, the play
  // tracker's own drawing, and the ice mask as a tint. The first two are what
  // the play tracker froze on the frame. The mask is the saved field mask of
  // the run's stitched output, or null for no Rink layer. The Stitched
  // preview scales all three to the panorama's picture. The layers lie under
  // the mini-map, and under the brand mark where the bridge draws it: the
  // panorama's. Program's mark is in the cropper's picture already, and a
  // layer can cover it there. `rink_record` begins the records about the
  // mask on this preview's device, as VaPreviewRinkMask takes it. The mask is
  // one stitched output's: `rink_generation` and `rink_authorization` are that
  // output as a frame names it, and only a frame of it is tinted. A live
  // rotation changes the output between two frames, and the mask after it.
  absl::Status SetPreviewLayers(
      bool players,
      bool play,
      std::shared_ptr<const gpu_preview::RinkMaskImage> rink = nullptr,
      std::string rink_record = {},
      std::string rink_generation = {},
      std::string rink_authorization = {});
  // A preview only. One diagnostic picture of what its window presents, for
  // the explicit capture command and nothing else: VaProgramSink's
  // CapturePresented on the output's own thread. With it comes what the
  // frame's metadata said of the picture of that time, the physical camera
  // pair and the Program crop, where the run keeps them
  // (HSTREAM_PREVIEW_CAPTURE_METADATA=1): scalars the bridge copied when it
  // handed the picture over, for the newest pictures, forgotten at a seek.
  // An error says why this capture has no picture and is not the branch's:
  // NotFound where the window shows none, a failed readback, or the refusal
  // of a Stitched or source preview that has failed.
  absl::StatusOr<PreviewFrameCapture> CapturePresented(
      size_t maximum_bytes,
      std::optional<preview::CaptureMetadata>* metadata);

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
  // A preview that is not Program's: unpaced, without audio, hidden from the
  // start, and idle while hidden. `panorama` is the whole panorama's size
  // where that is the picture.
  static absl::StatusOr<std::unique_ptr<VaProgramBridge>> OpenHiddenPreview(
      GstElement* handoff,
      const VaProgramSinkConfig& sink,
      gpu::RgbResizeFilter filter,
      std::optional<std::pair<int, int>> panorama,
      FrameCompleted completed,
      std::optional<VaBridgeRinkMap> rink_map);
  struct Impl;
  explicit VaProgramBridge(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::program
