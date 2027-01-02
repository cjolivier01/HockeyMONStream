#pragma once

#include <gst/gst.h>

#include <atomic>
#include <csignal>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "yaml-cpp/yaml.h"

#include "PreviewOverlayRuntime.h"
#include "deepstream_app.h"
#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"

// The preview and the windows of one application, as the backend the application is built for has them:
// the channels the desktop shows in its own windows, the sinks a capture reads where a channel has no
// such route, and the windows the application makes itself for its render sinks, with the thread that
// takes their keys and their closing. The application's own files ask through hm::application::Preview
// and name no element, no field of a source bin or a sink bin, and nothing of a window system for it.
// Each backend's build links one definition of MakePreview: NVIDIA's is DeepStreamApplicationPreview.cpp.
//
// A window is a guintptr here, GStreamer's type for the handle a video overlay is given.
//
// Two things the application's files still know of a preview branch, which a side keeps to:
// - An element of a preview branch has `gpu_preview` or `hmstitcher_preview` in its name, or stands in a
//   bin that has. The bus handlers of deepstream_app.cpp tell by that that an error is a preview's own
//   and leave the run alone.
// - A channel's sink takes the per-sink operations HmGpuPreview.h declares and has the four properties
//   the application sets on it: show-player-tracking, show-play-tracking, show-rink-mask and
//   player-drawing-layers.
// docs/gpu-backend-one-application-plan.md, unit 17.
namespace hm::pipeline {
class PlayerFrameScan;
}

namespace hm::application {

// One channel of the desktop's preview as the builder attached it: the two gates of its route, which
// the route's callbacks open and close, and the sink that shows it.
struct PreviewChannel {
  GstElement* ingress_isolation{nullptr};
  GstElement* isolation{nullptr};
  GstElement* sink{nullptr};
};

// What a preview is given of its application, once, when it is made. But for the functions each member
// is a reference to a member of the application object, which outlives the preview, and is named for
// that member. The comments say who writes each and on which thread the preview uses it.
struct PreviewApplication {
  // What the launch asked for. Written while the command line is read, before any graph.
  // `--ui-preview-windows`: the desktop's window for each channel it shows.
  const std::map<std::string, guint64>& ui_preview_window_ids;
  // `--source-render-window-ids`: one window a camera, for the older renderer.
  const std::vector<guint64>& source_render_window_ids;
  // `--render-window-id`, and the window a command gave since: the window of the first context's render
  // sink in place of one the application makes. Zero for none.
  const gint64& render_window_id;

  // The route owner. The builder forgets its routes, registers one for each channel it attaches and
  // reconciles the selection.
  hm::preview::RouteOwner& preview_routes;
  // The channels that are attached, by name. The builder clears it and records each channel it attaches:
  // this table is what the builder returns. The application reads it for which channels exist and for a
  // channel's sink, and takes the cameras' entries out before a seek replaces the sources.
  std::map<std::string, PreviewChannel>& ui_preview_channels;

  // What the builder reads of the run, on the thread that builds the graph: the main thread, or the
  // worker of a seek.
  const hm::pipeline_internal::PreviewOverlayRuntimeState& preview_overlay_state;
  gchar**& game_id;
  const bool& rink_map_preview_requested;
  // Written by the builder: whether the rink's map is drawn on the channels it attached.
  bool& rink_map_preview_active;
  // The interrupt's mark, which ends the loading of the rink's map.
  volatile sig_atomic_t& cintr;
  // The drawing selection a command gave since the launch, where one did.
  const std::optional<guint>& player_drawing_layers;
  // The application's two reconciliations of the overlays, which the builder ends with: the first where a
  // channel that draws them is attached, with the selection and `true`; the second otherwise.
  std::function<bool(const hm::pipeline_internal::PreviewOverlaySelection&, bool)> apply_preview_overlay_state;
  std::function<bool()> update_preview_overlay_producers;

  // What the windows' thread reads and writes of the application, under the locks it takes there.
  // The windows by stage and by context. The application keeps the map: it gives a rebuilt sink its
  // window from it and puts a command's window into it. The side writes a stage's windows as it makes
  // them, zeroes them when the stage ends, and its thread finds an event's context by them.
  std::map<long, std::map<int, guintptr>>& stage_windows;
  std::map<long, std::vector<std::shared_ptr<HmApp>>>& stage_app_contexts;
  long& current_stage;
  // Set by a key or a closed window, with the main loop told to quit; read to end the thread.
  gboolean& quit;
  GMainLoop*& main_loop;
  // A player scan that such a key or closing interrupts.
  const std::unique_ptr<hm::pipeline::PlayerFrameScan>& player_frame_scan;
  volatile sig_atomic_t& player_scan_interrupted;
  // An event is handled under this lock, and not at all while the graph is being made again.
  std::atomic<bool>& pipeline_recreation_active;
  std::mutex& pipeline_access_mu;
  // The pause key does nothing while a seek blocks pausing.
  std::atomic<bool>& runtime_seek_blocks_pause;

  // Four of the application's own helpers that the side's work calls.
  // Whether the launch resolved the low GPU memory profile, read from a context's configuration: the
  // preview's budget follows it.
  bool (*low_gpu_memory_profile)(const YAML::Node& config);
  // Whether a sink makes its own window, and so is given none.
  bool (*manages_its_own_window)(GstElement* sink);
  // Prints what a render sink retains, once the sink has been given a window by a command.
  void (*report_last_render_sample)(GstElement* sink);
  // Selects the configuration's video converter before elements are made, or says why it cannot.
  absl::Status (*select_video_converter_for_element_creation)(const NvDsConfig& config, const char* context);

  // The operator's pause and resume of the stage's pipelines by a key, as the application does them for
  // the keys p and r of its input. The windows' thread calls them for its keys P and R, on that thread and
  // under `pipeline_access_mu`, and pauses and resumes no pipeline itself: the application notes a pause an
  // operator made by a key, which its timed run's no-progress watchdog does not count. They are the last
  // members, so a side that makes no window of its own, and so has no key to take, may leave them out.
  std::function<void()> pause_by_key;
  std::function<void()> resume_by_key;
};

class Preview {
 public:
  virtual ~Preview() = default;

  // The builder. Attaches the preview the launch asked for to the graph of `app_contexts`, which stands
  // and has not started: a route for each channel of `ui_preview_window_ids` that the graph can show,
  // registered with the route owner and recorded in `ui_preview_channels`; or, for a launch with
  // `source_render_window_ids` alone, the older renderer's branches. A launch that asked for neither
  // gets nothing. With `sources_only` the routes that stand are kept and only the cameras' are attached,
  // which is what a seek that replaced the sources needs. `restarting_after_calibration`: the graph is
  // the one a calibration is about to retire, so its Stitched channel shows no picture.
  //
  // An error is the launch's own: nothing of a channel that failed stays in the graph, and the channels
  // attached before it stay recorded.
  virtual absl::Status Build(
      const std::vector<std::shared_ptr<HmApp>>& app_contexts,
      bool sources_only,
      bool restarting_after_calibration) = 0;

  // The sink a capture of Program reads where Program has no channel in `ui_preview_channels`: the older
  // renderer's retained Program picture, with a reference the caller releases (`release_sink` is set), or
  // else the first render sink that takes a window from the application. Null where there is neither.
  virtual GstElement* CaptureProgramSink(const std::vector<std::shared_ptr<HmApp>>& contexts, bool& release_sink) = 0;

  // The sink at the end of camera `source_index`'s own branch, for a capture of that camera where it has
  // no channel. Null where no context has such a camera or the branch has no sink.
  virtual GstElement* CaptureSourceSink(const std::vector<std::shared_ptr<HmApp>>& contexts, guint64 source_index) = 0;

  // Gives every render sink of `app_contexts` that takes a window from the application the window
  // `window_id`, has it redraw and reports what it retains. Returns how many sinks took it.
  virtual size_t GiveRenderSinksWindow(const std::vector<std::shared_ptr<HmApp>>& app_contexts, guint64 window_id) = 0;

  // The windows the application makes itself, in the three steps of a stage. All three are called on
  // the main thread.
  //
  // Before the first context: opens what the windows need, where a render sink of `app_contexts` takes
  // a window from the application. An error ends the stage.
  virtual absl::Status OpenWindows(const std::vector<std::shared_ptr<HmApp>>& app_contexts) = 0;
  // For context `i`: gives each of its render sinks that takes a window one, and records it as
  // `windows[i]`. The first context's is the launch's window where the launch named one; any other is
  // made, noted in `owned_windows`, and has a thread take its keys and its closing: `p` and `r` ask the
  // application's pause and resume by a key, `q` and a closed window quit.
  virtual void MakeWindows(
      const std::vector<std::shared_ptr<HmApp>>& app_contexts,
      guint i,
      std::map<int, guintptr>& windows,
      const std::shared_ptr<std::set<guintptr>>& owned_windows) = 0;
  // When the stage's pipelines are destroyed: destroys the windows of `stage` that are in
  // `owned_windows`, zeroes the stage's entries, ends the thread and closes what OpenWindows opened.
  virtual void EndWindows(long stage, const std::shared_ptr<std::set<guintptr>>& owned_windows) = 0;
};

// The preview of the application that owns `application`'s members. One a process: the windows'
// thread finds it without being told.
std::unique_ptr<Preview> MakePreview(const PreviewApplication& application);

} // namespace hm::application
