#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hockeymon/csrc/play_tracker/BoxUtils.h"
#include "hstream/src/apps/apps-common/PreviewCaptureReceipt.h"

// `@capture-preview-frame CHANNEL PATH` on the AMD runners: one diagnostic
// picture of what a preview channel presented, and what that picture was,
// answered in the NVIDIA application's records. The command is the only place
// a preview's pixels reach the host. Nothing here runs for a frame that is
// not captured, but for PresentedFrames, which a run keeps only when it was
// launched with HSTREAM_PREVIEW_CAPTURE_METADATA=1.
namespace hm::program {

// The most one capture reads back, as bytes of RGBA. It is the bound of the
// NVIDIA preview's capture.
inline constexpr size_t kMaximumPreviewFrameCaptureBytes = 32u * 1024u * 1024u;

// A preview's texture carries its mip pyramid. A capture reads the first
// level whose RGBA bytes fit the bound, which is the texture itself when it
// fits: each level halves both sides, rounding down, and no side is less than
// one. A picture with no side, or a bound under one pixel, has no level:
// width and height are then zero.
struct PreviewFrameLevel {
  unsigned level, width, height;
};
PreviewFrameLevel PreviewFrameCaptureLevel(unsigned width, unsigned height, size_t maximum_bytes);

// One captured picture, and what the preview that presented it knows of it.
struct PreviewFrameCapture {
  // Rows from the top, four bytes a pixel, red first.
  std::vector<uint8_t> rgba;
  unsigned width = 0, height = 0;
  // The picture's time on its preview's timeline, which starts at zero with
  // the run's first pair and again at a seek.
  GstClockTime time = GST_CLOCK_TIME_NONE;
  // Whether the picture belongs to the selection the preview is showing: it
  // is no older than the request that made the channel the shown one. A
  // window goes on showing the picture it held until a newer one comes, and
  // that older picture has no identity under the newer request.
  bool current = false;
};

// What a preview's owner knew of each picture it handed to the preview: the
// physical camera frames and the Program crop, by the picture's time on the
// preview's timeline. Scalars only. It holds the newest `capacity` pictures,
// which has to cover the pictures between the owner and the window. A seek
// starts the timeline again, where the same times name other pictures: the
// owner clears the table then. One thread uses it.
class PresentedFrames {
 public:
  explicit PresentedFrames(size_t capacity);
  void Remember(GstClockTime time, const preview::CaptureMetadata& metadata);
  std::optional<preview::CaptureMetadata> Find(GstClockTime time) const;
  void Clear();

 private:
  struct Entry {
    GstClockTime time = GST_CLOCK_TIME_NONE;
    preview::CaptureMetadata metadata;
  };
  std::vector<Entry> entries_;
  size_t next_ = 0;
};

// Whether the launch asked for the physical frame pair and the crop of each
// captured picture: HSTREAM_PREVIEW_CAPTURE_METADATA=1, as for the NVIDIA
// preview. A run asks when it sets its previews up, never for a frame.
bool PreviewCaptureMetadataEnabled();

// The Program crop of one frame as the default AMD runner renders it, in the
// form the shared cropper publishes for its own: the same two geometry steps
// the renderer takes, from the same inputs. `crop` is the camera's box in the
// panorama's coordinates, or none where the frame has no follower.
absl::StatusOr<preview_overlay::PlayCropperTransform> ProgramCaptureCrop(
    size_t panorama_width,
    size_t panorama_height,
    size_t output_width,
    size_t output_height,
    const std::optional<BBox>& crop,
    bool no_crop,
    float fixed_edge_rotation_angle_left,
    float fixed_edge_rotation_angle_right);

// The answer to a capture that has no picture, as one record:
// `runtime preview frame unavailable channel=C path=P[ message=M]`.
std::string PreviewFrameUnavailable(const std::string& channel, const std::string& path, const std::string& message);

// Answers one capture. `captured` is the picture the channel's preview gave,
// or why it gave none, which is answered `unavailable`. A picture is written
// to `path`, in the format its extension names; the directory must exist and
// the path be absolute, or the answer is `failed`, as it is when the image
// cannot be written. Then the records, each a line with its newline, to be
// printed one by one as the NVIDIA application prints them, so that the
// console frames the last as it frames every `HSTREAM_` record:
//   runtime preview frame channel=C path=P width=W height=H
//   runtime preview frame identity channel=C path=P generation=G pipeline-pts-ns=T
//   HSTREAM_PREVIEW_CAPTURE {receipt}
// The identity is given for a picture of the shown selection, under
// `generation`: the request the channel was shown under, or zero for a window
// that has no channels. The receipt follows an identity where `metadata` has
// the picture's.
std::vector<std::string> AnswerPreviewFrameCapture(
    const std::string& channel,
    const std::string& path,
    const absl::StatusOr<PreviewFrameCapture>& captured,
    uint64_t generation,
    const std::optional<preview::CaptureMetadata>& metadata);

} // namespace hm::program
