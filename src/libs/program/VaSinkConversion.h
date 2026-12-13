#pragma once

#include <gst/video/video-info.h>
#include <nvbufsurface.h>
#include <nvdsmeta.h>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "hstream/src/apps/apps-common/RinkMaskImage.h"
#include "hstream/src/libs/draw_display/AnalyticsOverlay.h"
#include "hstream/src/libs/draw_display/RinkMiniMap.h"
#include "hstream/src/libs/gpu/ColorConvert.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/ProgramGpu.h"

namespace hm::playcropper {
// Resolve once when constructing an archive branch. Algo4 selects nearest
// on AMD, with a diagnostic before the branch starts.
absl::StatusOr<gpu::RgbResizeFilter> VaArchiveFilter(program::ArchiveInterpolation method);

// The stitched branch owns one compositor on its submission thread/device.
// The caller must complete its stream before destroying this owner.
class VaArchiveWatermark {
 public:
  explicit VaArchiveWatermark(
      const char* font_path = nullptr,
      std::optional<std::pair<unsigned, unsigned>> reference = std::nullopt)
      : compositor_({}, font_path), reference_(reference) {}

  absl::Status Draw(const YuvOutput& output, hipStream_t stream);

 private:
  draw_display::analytics::Compositor compositor_;
  draw_display::analytics::CommandList commands_;
  int width_ = 0, height_ = 0;
  std::optional<std::pair<unsigned, unsigned>> reference_;
};

// One output's rink mini-map, drawn on its VA surface at the size the output
// has. The prepared map is shared and immutable; the smoothing, the commands
// and the compositor are this output's, on its submission thread and device.
// The caller must complete its stream before destroying this owner.
class VaArchiveRinkMap {
 public:
  // preview_run is the desktop's run number where the output is a preview,
  // and absent for an archive. preview_channel is the preview's channel,
  // `program` or `stitched`.
  VaArchiveRinkMap(
      std::shared_ptr<const stitching::PlaybackRinkMap> map,
      draw_display::RinkMiniMapOptions options,
      std::optional<uint64_t> preview_run = std::nullopt,
      std::string preview_channel = "program")
      : map_(std::move(map), options), preview_run_(preview_run), preview_channel_(std::move(preview_channel)) {}

  // A frame the map cannot be drawn for is left as it is. An archive prints
  // the reason as `HSTREAM_OUTPUT_RINK_MAP status=unavailable`, when it is new
  // or has changed. A preview prints `HSTREAM_RINK_MAP_FRAME` with its
  // channel as the NVIDIA preview does: its first frame's answer, ready or
  // the reason it is not, and after that an answer other than the last one
  // printed, at most once a second. It says ready for a frame whose map the
  // compositor has taken, which is before the caller completes the stream: a
  // frame whose drawing ran out of the compositor's budget is said to be
  // without its map.
  absl::Status Draw(const YuvOutput& output, const draw_display::RinkMapFrame& frame, hipStream_t stream);
  // A seek starts the tracks' smoothing again.
  void Reset();

 private:
  // The preview's record of whether this frame's map could be drawn.
  void ReportPreviewFrame(const char* reason);
  draw_display::RinkMiniMap map_;
  draw_display::analytics::Compositor compositor_;
  draw_display::analytics::CommandList commands_;
  std::string last_reason_;
  std::optional<uint64_t> preview_run_;
  std::string preview_channel_;
  // The preview's last printed answer: its reason, or empty for ready.
  bool preview_reported_ = false;
  std::string preview_answer_;
  gint64 preview_report_time_ = 0;
};

// A preview's diagnostic layers, drawn on its VA surface, from what the play
// tracker froze on the frame in the panorama's coordinates. On the Program
// preview the cropper's transform on the same frame puts it on the picture.
// On the Stitched preview the picture is the whole panorama, and it is scaled
// to that.
//
// The Players layer is the tracked players' boxes. Each has its track's
// colour; a player the camera ignores is grey and says so, and a goalie or a
// referee is named. The Play layer is the play tracker's own drawing: its
// rectangles, lines, arrows and circles. Both are the drawing the NVIDIA
// preview makes from the same metadata, with its line widths scaled to this
// picture's height.
//
// The commands and the compositor are this output's, on its submission thread
// and device. The caller must complete its stream before destroying this
// owner.
class VaPreviewLayers {
 public:
  // Draws on the picture the conversion has written, before its stream is
  // completed. `panorama` is the panorama's size where the picture is the
  // whole of it, and absent where the cropper made the picture. A frame
  // without the snapshot, or without the transform where the cropper made the
  // picture, is left as it is.
  absl::Status Draw(
      const YuvOutput& output,
      const NvDsFrameMeta* frame,
      hipStream_t stream,
      bool players,
      bool play,
      std::optional<std::pair<int, int>> panorama = std::nullopt);

 private:
  draw_display::analytics::Compositor compositor_;
  draw_display::analytics::CommandList commands_;
  // The last picture's drawing was more than the command list holds, or the
  // compositor's budget ran out for it, and it has neither boxes nor Play
  // drawing. `HSTREAM_PREVIEW_OVERLAY status=suppressed` says when that
  // starts, and `status=drawn` when it ends.
  bool suppressed_ = false;
};

// A preview's Rink layer: the game's ice mask as a green tint over the
// picture, 28% where the mask covers, as the NVIDIA preview draws it. The
// mask is the saved field mask of the stitched output the run produces, at
// the size it was loaded at, with the canvas it covers. On the Program
// preview the cropper's transform on the frame says where the canvas lies
// under the picture. On the Stitched preview the picture is the whole canvas.
// The device copy is made at the first picture the mask fits, on the caller's
// device. `record` begins the two records about it, where it is not empty:
// `HSTREAM_PREVIEW_OVERLAY channel=CHANNEL rink-mask=FILE`. With
// ` status=loaded` it is printed when the copy is made, and tells the desktop
// this channel has its mask. A device that cannot take the copy leaves the
// picture without its tint and is asked again after the NVIDIA preview's
// delays; ` status=texture-upload-failed retry=Ns` says so, once until a copy
// is made. The caller must complete its stream before destroying this owner.
class VaPreviewRinkMask {
 public:
  // What a test replaces: how the device's memory is asked for, which is
  // hipMalloc, and the time the delays are counted on, which is the steady
  // clock's.
  struct Seams {
    std::function<hipError_t(void** device, size_t bytes)> allocate;
    std::function<std::chrono::steady_clock::time_point()> now;
  };
  explicit VaPreviewRinkMask(
      std::shared_ptr<const gpu_preview::RinkMaskImage> mask,
      std::string record = {},
      Seams seams = {})
      : mask_(std::move(mask)), record_(std::move(record)), seams_(std::move(seams)) {}
  ~VaPreviewRinkMask();
  VaPreviewRinkMask(const VaPreviewRinkMask&) = delete;
  VaPreviewRinkMask& operator=(const VaPreviewRinkMask&) = delete;

  // Tints the converted picture, before anything else is drawn on it.
  // `panorama` is as for VaPreviewLayers. A frame without the cropper's
  // transform, where the cropper made the picture, is left as it is, and so
  // is a picture of another canvas than the mask's.
  absl::Status Draw(
      const YuvOutput& output,
      const NvDsFrameMeta* frame,
      hipStream_t stream,
      std::optional<std::pair<int, int>> panorama = std::nullopt);

 private:
  std::shared_ptr<const gpu_preview::RinkMaskImage> mask_;
  std::string record_;
  Seams seams_;
  void* device_ = nullptr;
  unsigned failures_ = 0;
  bool failure_reported_ = false;
  std::chrono::steady_clock::time_point retry_after_{};
};

// Submit a whole-frame resize and color conversion into the VA sink's
// exclusively owned output. The returned import is available for overlays
// on the same stream. Keep the input alive through Complete(), then release
// the import before handing the output to the sink. `under` is given the
// converted picture first, and what it draws lies under everything drawn
// here: a preview's diagnostic layers, which may cover neither the mini-map
// nor a brand mark this function draws. A mark that came in the input, as
// Program's does from the cropper, is under them. The watermark follows, and
// the rink map, with the frame it is drawn for, goes on after the watermark.
// The map keeps clear of the mark's corner, so the two never cover each
// other.
absl::StatusOr<std::unique_ptr<gpu::VaHipFrame>> ConvertToVaSinkSurface(
    const NvBufSurface& input,
    const GstVideoColorimetry& rgb,
    GstBuffer* output,
    const GstVideoInfo& info,
    gpu::RgbResizeFilter filter,
    hipStream_t stream,
    VaArchiveWatermark* stitched_watermark = nullptr,
    VaArchiveRinkMap* rink_map = nullptr,
    const draw_display::RinkMapFrame* rink_frame = nullptr,
    const std::function<absl::Status(const YuvOutput&)>& under = {});
} // namespace hm::playcropper
