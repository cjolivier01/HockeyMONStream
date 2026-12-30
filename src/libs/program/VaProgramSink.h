#pragma once

#include <optional>

#include "hstream/src/libs/common/CompressedQueues.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/media/Mp4AudioReader.h"
#include "hstream/src/libs/program/PreviewFrameCapture.h"

namespace hm::program {
enum class VaProgramSinkKind { kDiscard, kHevcMp4, kPreview, kH264Mp4 };
struct VaProgramAudioConfig {
  media::AudioFormat format;
  size_t queue_samples;
  int bitrate;
  std::string alsa_device;
  bool muted;
  std::optional<hm::gst::PacedPlaybackSettings> paced_playback;
};
struct VaProgramSinkConfig {
  VaProgramSinkKind kind;
  int device;
  GstVideoInfo video;
  unsigned pool_frames; // Preview needs at least two: displayed frame and replacement.
  GstClockTime operation_timeout, cancellation_poll;
  // Paces the output to its clock, which is the sound device's when the
  // preview plays paced audio. A paced preview draws every picture it is
  // given, a late one late, and so holds its producer to what it can draw.
  bool realtime;
  // Encode mode duplicates this empty regular file's writable descriptor at
  // offset zero. No other writer may use it during this owner. Its caller owns
  // output naming, exclusive creation, publication and cleanup after failure.
  // With audio it must be O_RDWR, for the post-EOS AAC metadata edit.
  int output_fd;
  unsigned bitrate_kbps, keyframe_interval;
  size_t maximum_encoded_packet_bytes;
  // Preview mode accepts an external X11 window or zero for a sink-owned one.
  uintptr_t window;
  // Optional caller-owned GL display context, retained by the pipeline. Any
  // externally wrapped EGL/GBM/native-display resources must outlive this sink.
  GstContext* gl_context;
  std::optional<VaProgramAudioConfig> audio;
  // Preview-only overlay reference; archive marks remain in encoded pixels.
  std::optional<std::pair<unsigned, unsigned>> overlay_reference;
  gst::ArchiveQueue archive_queue{};
};

// Bounded GPU output owner. Acquire returns an exclusively owned linear VA
// surface for AmdProgramProcessor::Render. Push consumes that surface, including
// on failure. No video map/readback occurs here but in CapturePresented, which
// reads one picture back on the explicit diagnostic command. One thread owns all operations
// and destruction except concurrent Cancel and InterruptTimeline; driver calls are not interruptible.
class VaProgramSink {
 public:
  // The output's pipeline waits in PAUSED until its timeline's first picture
  // has reached its sink, or the end of a stream that has none, and plays
  // from the owner's next call on: its clock starts with that picture, at
  // its creation and after a timeline reset alike, and sound given before
  // waits for it. No sink of the output changes state asynchronously, so
  // every state change is complete when the call that asks for it returns.
  static absl::StatusOr<std::unique_ptr<VaProgramSink>> Create(const VaProgramSinkConfig& config);
  ~VaProgramSink();
  VaProgramSink(const VaProgramSink&) = delete;
  VaProgramSink& operator=(const VaProgramSink&) = delete;

  absl::StatusOr<GstBuffer*> Acquire();
  // The same without the wait: null when every surface is in use. For an
  // output that may leave a picture out and must not hold its producer.
  absl::StatusOr<GstBuffer*> TryAcquire();
  // A preview makes its picture from the pushed surface after this returns,
  // and can go on reading the surface for as long as its sink has the
  // picture: a draw does not end that, only the GPU running the conversion
  // does, and nothing here waits for it. The surface stays out of the pool
  // for as long as the sink has that picture, waiting for its time or on the
  // window, and comes back when the sink lets the picture go: for a newer
  // one, when it drops the picture, or when the timeline is reset. Acquire
  // waits for that where every surface is out, and TryAcquire gives none.
  absl::Status Push(GstBuffer* buffer, GstClockTime time, GstClockTime duration);
  // Interleaved float audio on a zero-based sample clock. Frames must be
  // contiguous; the caller trims/fills the recording timeline before pushing.
  absl::Status PushAudio(const media::AudioFrame& frame);
  // Drain output through mux/sink EOS with a bounded, cancellable wait. File
  // publication is permitted only after this succeeds.
  absl::Status Finish();
  // Close the encoded writer's duplicated output descriptor after Finish and
  // before ProgramFileOutput::Commit. Other sink kinds have nothing to release.
  // A DataLoss status reports that close() failed to write the file back and
  // the output must not be published; any other failure is teardown only and
  // costs the hidden temporary's cleanup, not the recording.
  absl::Status ReleaseOutputDescriptor();
  absl::Status SetWindow(uintptr_t window);
  // Changes visibility at a complete frame boundary. Disabling fences earlier
  // GL draws; subsequent exposes draw black. Enabling starts a new readiness
  // epoch: only a frame at/after minimum_time on this output timeline makes
  // the preview ready. A frame older than drawn_from, which is at most
  // minimum_time, is not drawn: the next draw of one clears the window
  // instead, the frame the sink holds included. Zero draws any frame. This
  // asks for no draw: what the window shows changes at its next one. A window
  // change keeps drawn_from, and a timeline reset makes it zero.
  absl::Status SetPreviewVisible(bool visible, GstClockTime minimum_time, GstClockTime drawn_from = 0);
  // Hides the preview without looking at the output's state or waiting for
  // the GL thread, for an owner that has given a failed output up. The next
  // draw clears the window.
  void HidePreview() noexcept;
  // True only after an admitted GL draw and a GL-thread completion barrier.
  // Buffer submission/base-sink statistics do not imply window presentation.
  absl::StatusOr<bool> PreviewReady();
  // The paused GL draw on this output's clock, or NONE if it has no settled picture.
  GstClockTime PausedPreviewPts();
  // What the preview's GL draws have done since the sink was made: how many
  // let a picture be drawn, and how many cleared the window instead, because
  // the preview was hidden or fenced against the picture. A draw can repeat
  // a picture: `different` counts the draws of a picture whose time is not
  // that of the picture drawn before it, so a preview that shows every
  // picture it is given once counts each of them, and one that stands at a
  // picture counts it once however often it is drawn. For qualification; it
  // may be read from any thread.
  struct PreviewDraws {
    uint64_t pictures, cleared, different;
  };
  absl::StatusOr<PreviewDraws> PreviewDrawn();
  // One diagnostic picture of what the preview presents, for the explicit
  // capture command and nothing else: the only place this output's pixels
  // reach the host. The picture the sink holds is drawn again and read from
  // its GL texture on that draw, at the first level of its mip pyramid whose
  // RGBA bytes fit `maximum_bytes`, with its time on this output's timeline:
  // the pixels and the time are one draw's. The returned status is the
  // output's own, as every other call's. `captured` gets the picture, or why
  // this capture has none. NotFound: the window shows no picture, because the
  // preview is hidden, because the picture it holds is older than its
  // selection draws, or because nothing has been pushed since the timeline
  // last started. Where the sink has not taken its timeline's first picture
  // yet and one has been pushed, as straight after a seek, the call waits for
  // that picture's draw, up to the operation timeout; it never waits for a
  // newer picture than the one the sink holds. Unavailable: the readback
  // failed. Nothing of the picture is kept after the call, and a draw without
  // a capture pays one atomic load.
  absl::Status CapturePresented(size_t maximum_bytes, absl::StatusOr<PreviewFrameCapture>* captured);
  // Call between submissions. PAUSED freezes the shared audio/video clock;
  // the pause, and the resume, are complete when this returns, whatever the
  // sink holds and whenever it is asked: with a picture waiting for its time,
  // with none, before the first picture or straight after it. No waits
  // or application operation deadlines remain active after this returns.
  absl::Status SetPaused(bool paused);
  // Looks at this output's own pipeline: for a failure it has reported, and to
  // play it once its timeline's first picture is in the sink. Every other call
  // does so too but PreviewDrawn, HidePreview, ReleaseOutputDescriptor, Cancel,
  // InterruptTimeline and video_info, so "the owner's next call" is its next
  // call that looks. A paused run makes none of them, and calls this.
  absl::Status Poll();
  absl::Status SetAudioMuted(bool muted);
  // Local preview/discard only. Flush queued audio/video through READY and
  // restart the existing graph with timestamp/sample origin zero. The VA pool,
  // native window and mute choice survive; encoded archives cannot seek.
  absl::Status ResetTimeline();
  // Thread-safe seek interruption for preview and discard. Pending and new
  // submissions return Aborted until the owner resets the timeline. Returns
  // false for archive output. Cancel remains permanent across timeline resets.
  bool InterruptTimeline() noexcept;
  void Cancel() noexcept;
  const GstVideoInfo& video_info() const;

 private:
  struct Impl;
  explicit VaProgramSink(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::program
