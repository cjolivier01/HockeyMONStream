#pragma once

#include <gst/gst.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/apps/apps-common/PreviewCaptureReceipt.h"
#include "hstream/src/libs/draw_display/RinkMiniMapOptions.h"

struct _XDisplay;

namespace hm::stitching {
struct PlaybackRinkMap;
}

namespace hm::gpu_preview {

enum class RenderExceptionInjection {
  kNone,
  kBadAlloc,
  kLengthError,
  kUnknown,
};

enum class CallbackExceptionInjection {
  kNone,
  kBadAlloc,
  kLengthError,
  kUnknown,
};

enum class CallbackPoint {
  kIsolationChain,
  kIsolationChainList,
  kIsolationEvent,
  kIsolationQuery,
  kIsolationSetProperty,
  kIsolationGetProperty,
  kSinkStart,
  kSinkSetCaps,
  kSinkStop,
  kSinkSetProperty,
  kSinkGetProperty,
  kSinkUnlock,
  kSinkUnlockStop,
};

struct PreviewOverlayInspection {
  std::size_t path_count{0};
  bool diagnostic_coordinates_valid{false};
  std::vector<std::array<float, 4>> colors;
  std::size_t analytics_command_count{0};
  std::vector<std::array<float, 4>> disc_colors;
};

inline constexpr std::size_t kMaximumPresentedFrameCaptureBytes = 32U * 1024U * 1024U;

// Initialize before Qt/GStreamer or any Xlib/GLX use. On desktop NVIDIA builds
// this selects NVIDIA render offload unless the caller supplied a GLX policy.
void initialize_process();
// Register hmpreviewisolation/hmgpupreviewsink and the X11 error handler after
// QApplication startup, which installs its own handler. Available on x86_64
// and ARM64/X11; initialize_process() must precede graphics initialization.
bool register_elements();
bool renderer_available();

// hmpreviewisolation is a buffer gate and downstream-flow failure barrier.
void set_isolation_active(GstElement* isolation, bool active, std::uint64_t generation);
void set_isolation_generation(GstElement* isolation, std::uint64_t generation);
// Closes ingress automatically if a downstream drain barrier encounters a
// permanent flow failure, preventing an isolated failed preview from waking
// its queue indefinitely.
void set_isolation_failure_peer(GstElement* isolation, GstElement* ingress);
// Use one X11 client for successive camera graphs presenting to the same Qt
// window. Call before starting each sink, after retiring its predecessor.
using X11DisplayConnection = std::shared_ptr<_XDisplay>;
bool use_camera_display(GstElement* sink, X11DisplayConnection& connection);
void set_renderer_generation(GstElement* sink, std::uint64_t generation);
bool isolation_active(GstElement* isolation);

// Sets the original upstream aspect ratio used for GL letterboxing after the
// bounded preview conversion. This does not touch video pixels.
void set_source_geometry(GstElement* sink, unsigned width, unsigned height);
// Keep overlay sizing independent of native texture density. Zero uses the
// negotiated texture dimensions for callers without an overlay reference.
void set_overlay_reference_geometry(GstElement* sink, unsigned width, unsigned height);

// Waits for an in-flight render to finish and fences GL work before a target
// window can be destroyed. Returns false only when the sink is unavailable.
bool quiesce(GstElement* sink, std::uint64_t generation);

// The timestamp is acknowledged only after the GPU frame has been presented.
// It lets paused replay/stepping distinguish a newly rendered frame from the
// previous texture, without reading pixels back to the CPU.
bool presented_frame(GstElement* sink, std::uint64_t* generation, GstClockTime* pts);
// Hold the last completed draw under the renderer lock. A later preroll
// cannot replace that picture before resume. Returns the exact native frame
// PTS for this route generation, or NONE. An empty generation releases it.
GstClockTime hold_presented_frame(GstElement* sink, std::optional<uint64_t> generation);

// Preserves aspect ratio while enforcing the diagnostic readback budget.
// This calculation is exposed so callers and regression tests can reason
// about the dimensions returned by capture_presented_frame().
std::pair<unsigned, unsigned> bounded_capture_dimensions(unsigned width, unsigned height);

// Copies the most recently presented OpenGL texture to host memory for an
// explicit, one-shot diagnostic capture. Normal preview rendering never calls
// this function and remains entirely GPU-resident.
struct CapturedFrameIdentity {
  std::uint64_t generation;
  GstClockTime pipeline_pts;
  std::optional<hm::preview::CaptureMetadata> metadata;
};

// Optional identity is sampled with the pixels under the render mutex. It is
// absent if the current window/generation/size differs from the last render.
bool capture_presented_frame(
    GstElement* sink,
    std::vector<std::uint8_t>* rgba,
    unsigned* width,
    unsigned* height,
    std::string* error,
    std::optional<CapturedFrameIdentity>* identity = nullptr);

// Installs one-shot failures used to verify the GStreamer/GObject callback and
// explicit-capture exception boundaries. Production code never enables these
// hooks.
void set_render_exception_injection_for_test(GstElement* sink, RenderExceptionInjection injection);
void set_callback_exception_injection_for_test(
    GstElement* element,
    CallbackPoint point,
    CallbackExceptionInjection injection);
void set_capture_exception_injection_for_test(GstElement* sink, CallbackExceptionInjection injection);
// Next-run resolved preferences; layers are already gated by compute enables.
void configure_player_analytics(GstElement* sink, unsigned layers, float joint_confidence);
void configure_rink_mini_map(
    GstElement* sink,
    std::shared_ptr<const hm::stitching::PlaybackRinkMap> map,
    hm::draw_display::RinkMiniMapOptions options = {});
struct RinkMaskImage;
// Explicit historical mask, validated/decoded once by the replay owner. Its
// canvas must match each frame's recorded coordinate space, including scaled archives.
void configure_recorded_rink_mask(GstElement* sink, std::shared_ptr<const RinkMaskImage> mask);
// For a paused replay with enable-last-sample=true. Reuses that one GPU buffer;
// never decodes/seeks or reads video pixels back to the CPU.
bool redraw_last_sample(GstElement* sink);
PreviewOverlayInspection inspect_preview_overlays_for_test(GstElement* sink, GstBuffer* buffer);
bool renderer_rink_mask_loaded_for_test(
    GstElement* sink,
    const std::string& output_generation,
    unsigned width,
    unsigned height);
bool renderer_rink_mask_cache_cleared_for_test(GstElement* sink);
bool renderer_resources_released_for_test(GstElement* sink);

} // namespace hm::gpu_preview
