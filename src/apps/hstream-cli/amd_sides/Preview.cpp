// Windows, previews and the browser session for AMD, in the one application (ApplicationPreview.h,
// BrowserSession.h, HmGpuPreview.h, the stitcher's preview sink of deepstream_dsfieldmask.h). The
// application makes its preview object in every launch, so there is one. The object keeps the application's
// stages as it is given them, and the launch's resolved document is read from them (ResolvedDocument.h).
//
// The preview (unit 28). A launch's render sink is Program's preview: one output of the instance's sinks,
// behind the branch the sinks' bin makes for it (PreviewBranch.h). Under the desktop's channels
// (`--ui-preview-windows`) the builder attaches one element a channel to the graph (PreviewChannel.h,
// PreviewAttach.h): Program's is that branch's bin, Stitched's stands behind the element the tracked
// panorama leaves, and a camera's behind the sources. Behind each stands an output of the AMD launcher's
// (PreviewOutputs.h). The application's route owner selects among them through each channel's route, and
// its own lines set the layers on the channels' elements, capture a presented picture and hold one.
//
// What is the object's and outlives a pipeline: the display a launch that draws into no window draws with
// (HSTREAM_AMD_PREVIEW_OFFSCREEN=1), from the stage's first step to its last, which comes after its
// pipelines are destroyed; the desktop's rink map, prepared once a build; the channels' elements, each by
// a reference of the object's own, so that what a channel's window had drawn can be said when the stage
// ends; the watch that says a selection's first picture; and the channels' place in the process's pause
// and in the run's seek (unit 29): Stitched's and a camera's channel begin a seek themselves, and
// Program's is begun by the sinks' bin. No seek begins without a channel whose output cannot begin it,
// which is one whose stream has ended (PreviewChannel.h, PreviewChannelSeekParty). A Stitched or camera
// preview that has failed is not such a one: its output keeps the failure and begins the seek, so the run
// goes on without that preview, as in the AMD launcher.
//
// A launch that only stitches (unit 29b). Its stage's stream is the panorama, and its render sink is the
// stitched monitor (StitchedMonitor.h): the same branch of the instance's sinks, made as the channel
// `stitched`, and lent, paused and sought as Program's is. Under the desktop's channels the builder
// publishes that branch as `stitched` and attaches no other Stitched: the tracked panorama, which
// Stitched's own channel takes, is not made on such a stage. The cameras' channels stand behind the sources
// as on any stage. No rink map is prepared and nothing is said of one: the monitor draws none.
//
// A graph that prepares a stitching calibration (unit 30b; CalibrationRecord.h, OutputsOf). Where the
// application retires the graph for its calibration and makes it again, the preview is closed: every channel
// the launch names is published, so that the application has its routes and its records, and none shows a
// picture. The render sink's is the closed branch of the instance's sinks; Stitched's and a camera's are
// made and are not attached to the graph, so no branch of theirs takes a picture or changes the retiring
// pipeline's state. Nothing of the game is read for such a build: no rink map, and no mask for the Rink
// layer. The build of the graph that replaces it is an ordinary one, on the same context: the object's
// display, its watch and its places in the pause and the seek are the stage's, and each channel's element
// replaces the one of its name. Where the application keeps the graph, the preview is an ordinary one, built
// before the graph's calibration: the Rink layer's mask names its stitched output when the layer is first
// asked for, which is behind the graph's first picture.
//
// Refused by name: a window a camera for the older renderer (`--source-render-window-ids`), a stage of
// more than one pipeline, the desktop's channels without the window of the render sink's channel
// (Program's, or on a launch that only stitches Stitched's) or without a render sink, a window for Program
// on a launch that only stitches, a graph of which the application and the run's record say two things, a
// browser's session and the stitcher's own preview sink.
// docs/gpu-backend-one-application-plan.md, units 22, 23, 28, 29b and 30b.
#include "src/apps/hstream-cli/ApplicationPreview.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/PlayerAnalyticsRouting.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "hstream/src/libs/program/VaOffscreenDisplay.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/hstream-cli/BrowserSession.h"
#include "src/apps/hstream-cli/PreviewOverlayRuntime.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/LaterCaps.h"
#include "src/apps/hstream-cli/amd_sides/PreviewAttach.h"
#include "src/apps/hstream-cli/amd_sides/PreviewBranch.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"
#include "src/apps/hstream-cli/amd_sides/PreviewOutputs.h"
#include "src/apps/hstream-cli/amd_sides/PreviewRinkMasks.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/RunPause.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"
#include "src/apps/hstream-cli/configurator.h"

namespace {
namespace calibration = hm::application::amd::calibration;
using hm::application::amd::PreviewChannelName;
using hm::application::amd::PreviewPicture;
using hm::application::amd::SayUnsupported;
using hm::application::amd::Unsupported;

constexpr char kBuild[] = "hm::application::Preview::Build";
const PreviewChannelName kProgramChannel{PreviewPicture::kProgram, 0};
const PreviewChannelName kStitchedChannel{PreviewPicture::kStitched, 0};

// The game's directory as the application names it (its configurator's own rule), read without the first
// run's preferences: the application has read them by the time a preview is built.
std::filesystem::path GameDirectory(const std::string& game) {
  if (game.empty())
    return {};
  YAML::Node account(YAML::NodeType::Map);
  if (const auto snapshot = hm::user_config::load_snapshot(); snapshot.ok())
    account = snapshot->values;
  const auto root = hm::user_config::game_root(account);
  return (root.ok() ? *root : std::filesystem::path("/games")) / game;
}

// The stitched output a game's saved settings name (`rink.stitched_output_generation`), read now: one
// bounded read of the game's settings, with no lock and nothing created. Nothing where the game has no
// settings, where they do not read or where they name no output: the Rink layer then has no mask to draw,
// and its reader says so. The mask's own read is the one that holds the calibration's locks and takes only
// a mask of the output named (stitching::visit_current_field_mask).
std::string SavedStitchedOutput(const std::filesystem::path& game) {
  // The start-up's bound for a game's settings (ProgramLaunch.cpp).
  constexpr size_t kMostSettings = 4 * 1024 * 1024;
  try {
    const std::filesystem::path settings = hm::game_storage::StatePath(game, "config.yaml");
    const auto text = hm::stitching::read_bounded_regular_file_no_follow(settings, kMostSettings, "game settings");
    if (!text.ok())
      return {};
    const YAML::Node saved = YAML::Load(*text);
    const YAML::Node rink = saved.IsMap() ? saved["rink"] : YAML::Node();
    if (rink.IsMap() && rink["stitched_output_generation"].IsScalar())
      return rink["stitched_output_generation"].as<std::string>();
  } catch (const std::exception&) {
    // Settings that do not read name no output.
  }
  return {};
}

class AmdPreview;
// The application's preview object: one a process. The application makes it on its main thread before it
// configures anything and destroys it after its last stage, so the sides that ask through it never meet a
// change of this pointer.
AmdPreview* application_preview = nullptr;

// What a build of the preview keeps for the outputs that open after it: what the launch's settings give
// every preview, the rink map, and the Rink layer's mask. The channels' openers hold it, so it lasts as
// long as a channel of that build does.
struct Built {
  hm::application::amd::PreviewLaunch launch;
  hm::application::amd::PreviewEnvironment environment;
  std::optional<hm::application::amd::PreviewRinkMap> rink_map;
  std::function<hm::application::amd::PreviewRinkMask()> rink_mask;
  // The pair clock's rate.
  int rate_n = 0, rate_d = 0;
  // The graph calibrates and is kept: its outputs are open and it was not calibrated when it was made.
  bool kept = false;
  // The source pad of the graph's stitcher, where it has one: whose caps name the size of the panoramas.
  std::shared_ptr<GstPad> panorama;
};

class AmdPreview final : public hm::application::Preview {
 public:
  explicit AmdPreview(const hm::application::PreviewApplication& application) : application_(application) {
    application_preview = this;
  }
  ~AmdPreview() override {
    ForgetChannels();
    if (application_preview == this)
      application_preview = nullptr;
  }

  const std::map<long, std::vector<std::shared_ptr<HmApp>>>& stages() const {
    return application_.stage_app_contexts;
  }
  long stage() const {
    return application_.current_stage;
  }

  // Whether a context has a sink that takes a window from the application: a render sink that is enabled.
  // A sink that draws without a window system is no sink of an AMD instance: where the sinks are made it
  // is refused by its type.
  static bool TakesAWindow(const HmApp& context) {
    const NvDsConfig& config = context.config;
    for (guint sink = 0; sink < config.num_sink_sub_bins && sink < MAX_SINK_BINS; ++sink) {
      const NvDsSinkSubBinConfig& made = config.sink_bin_sub_bin_config[sink];
      if (made.enable && static_cast<int>(made.type) == hm::sink_schema::kRender)
        return true;
    }
    return false;
  }
  static bool TakeAWindow(const std::vector<std::shared_ptr<HmApp>>& contexts) {
    for (const auto& context : contexts)
      if (context && TakesAWindow(*context))
        return true;
    return false;
  }

  absl::Status Build(const std::vector<std::shared_ptr<HmApp>>& contexts, bool sources_only, bool retiring) override {
    using namespace hm::application::amd;
    const auto& windows = application_.ui_preview_window_ids;
    // A launch that asked for no channel and no camera's window gets nothing: its render sink, where it
    // has one, is Program's preview by itself.
    if (windows.empty() && application_.source_render_window_ids.empty())
      return absl::OkStatus();
    if (!application_.source_render_window_ids.empty())
      return Unsupported(kBuild, "a window a camera for the older renderer (--source-render-window-ids)");
    if (contexts.size() != 1 || !contexts.front())
      return Unsupported(kBuild, "the desktop's preview on a stage that is not one pipeline");
    // What the graph's outputs are is the record's to say, which the sources' side said when it began the
    // graph and the instance's sinks were made by (unit 30b). `retiring` is the application's own word for
    // the same thing: it retires the graph for its calibration and makes it again. The two follow one rule
    // of the application's, and a build of which they say two things is not made.
    const calibration::Outputs outputs = calibration::OutputsOf(calibration::RecordOfTheGraph());
    if (retiring == outputs.open)
      return Unsupported(
          kBuild,
          retiring ? "the desktop's preview on a graph the application retires and the run's record plays"
                   : "the desktop's preview on a graph the run's record retires and the application keeps");
    const bool closed = !outputs.open;
    // An open build that follows a closed one is of the graph that replaces a retired one: the application
    // makes it on the retired graph's context, with the settings the launch resolved before the calibration
    // and the selection it armed while the closed channels stood.
    const bool replaces = !closed && !sources_only && retired_;
    if (!sources_only) {
      retired_ = closed;
      application_.preview_routes.forget_routes();
      application_.ui_preview_channels.clear();
      ForgetChannels();
    }
    HmApp& context = *contexts.front();
    NvDsPipeline& pipeline = context.pipeline;
    const YAML::Node document = context.configurator().config();
    if (!sources_only) {
      const absl::Status begun = Begin(context, document, outputs, replaces);
      if (!begun.ok())
        return begun;
      // Program's channel is the render sink's branch of the instance's sinks. On a stage whose stream is
      // the panorama that branch is the stitched monitor, the launch's `stitched` (unit 29b): such a launch
      // has no Program to show.
      const bool monitor = InstanceStreamIsThePanorama(context.config);
      if (monitor && windows.count("program"))
        return Unsupported(kBuild, "a window for Program on a launch that only stitches");
      if (!windows.count(monitor ? "stitched" : "program"))
        return Unsupported(
            kBuild,
            monitor ? "the desktop's channels without a window for Stitched on a launch that only stitches"
                    : "the desktop's channels without a window for Program");
      GstElement* program = LaunchPreviewChannel(&pipeline.instance_bins[0].sink_bin);
      if (!program)
        return Unsupported(
            kBuild,
            monitor ? "a window for Stitched without a render sink (RENDER) on a launch that only stitches"
                    : "a window for Program without a render sink (RENDER)");
      Publish(monitor ? "stitched" : "program", program);
      gst_object_unref(program);
      // Stitched's channel takes the tracked panorama, which a stage whose stream is the panorama does not
      // make: its `stitched` is the monitor.
      if (!monitor && windows.count("stitched")) {
        GstElement* tracked = hm::gst::SelectTrackedPreviewSource(
            pipeline.dsplaytracker_bin.bin,
            pipeline.common_elements.player_analytics,
            pipeline.common_elements.tracker_bin.bin);
        GstElement* channel = MakePreviewChannel(Parts(kStitchedChannel));
        const absl::Status attached = closed
            ? PublishClosed("stitched", channel)
            : AttachStitchedPreview(pipeline.pipeline, tracked, channel, [&] { return Publish("stitched", channel); });
        if (!attached.ok())
          return attached;
      }
    }
    const absl::Status cameras = BuildCameras(pipeline, closed);
    if (!cameras.ok())
      return cameras;
    // A window for a camera the graph has not: said as NVIDIA's builder says it.
    for (const auto& [name, window] : windows)
      if (name.rfind("source", 0) == 0 && !application_.ui_preview_channels.count(name)) {
        g_print(
            "HSTREAM_PREVIEW channel=%s status=unavailable generation=%" G_GUINT64_FORMAT
            " message=no active camera source for XID %" G_GUINT64_FORMAT "\n",
            name.c_str(),
            static_cast<guint64>(application_.preview_routes.operation_generation()),
            window);
      }
    application_.preview_routes.reconcile_selection();
    // The launch's own channel is shown from its first picture, with no answer owed until the application
    // arms it. A closed build shows none: the graph that replaces it does. There the application has armed
    // the selection already, at the closed channel, which answered nothing and never will: the channel that
    // takes its place owes that answer, under the request the selection stands at.
    if (!sources_only && !closed) {
      const std::string selected = application_.preview_routes.selected_channel();
      const auto shown = application_.ui_preview_channels.find(selected);
      if (shown != application_.ui_preview_channels.end()) {
        const uint64_t request = application_.preview_routes.operation_generation();
        ShowPreviewChannelFromTheStart(shown->second.sink, request);
        if (replaces)
          if (const auto route = PreviewChannelRoute(shown->second.sink); route.prepare)
            route.prepare(request);
      }
    }
    const bool layered = std::any_of(
        application_.ui_preview_channels.begin(), application_.ui_preview_channels.end(), [](const auto& channel) {
          return hm::pipeline_internal::preview_overlay_channel_supports_diagnostics(channel.first);
        });
    if (layered && !application_.apply_preview_overlay_state(application_.preview_overlay_state.selection(), true))
      return absl::InternalError("Could not apply the initial GPU preview overlay state");
    if (!layered)
      application_.update_preview_overlay_producers();
    std::shared_ptr<const Built> built;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      built = built_;
    }
    if (built)
      g_print(
          "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=%" G_GUINT64_FORMAT " routes=%zu\n",
          static_cast<guint64>(built->launch.resolution.max_gpu_bytes),
          application_.ui_preview_channels.size());
    return absl::OkStatus();
  }

  GstElement* CaptureProgramSink(const std::vector<std::shared_ptr<HmApp>>&, bool& release) override {
    // A window without the desktop's channels has no route over Program's preview. The application reads
    // such a sink's retained sample, which a preview's element does not keep: it is handed an element whose
    // sample is the picture Program's window presents, and lets go of it when it has read it.
    std::shared_ptr<GstElement> program;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      program = program_;
    }
    GstElement* picture =
        program ? hm::application::amd::NewPreviewChannelPicture(program.get(), CaptureWait()) : nullptr;
    release = picture != nullptr;
    return picture;
  }
  GstElement* CaptureSourceSink(const std::vector<std::shared_ptr<HmApp>>&, guint64) override {
    // A camera has a preview only as a channel of the desktop's.
    return nullptr;
  }
  size_t GiveRenderSinksWindow(const std::vector<std::shared_ptr<HmApp>>&, guint64 window) override {
    // Program's preview takes the window where its output stands; one that opens later takes the window
    // the application has kept by then. Under the desktop's channels the render sink is the `program`
    // channel, whose window is the desktop's: no sink takes a window of the launch's own there.
    std::shared_ptr<GstElement> program;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      program = program_;
    }
    if (!program || !application_.ui_preview_window_ids.empty())
      return 0;
    const auto given = hm::application::amd::SetPreviewChannelWindow(program.get(), static_cast<uintptr_t>(window));
    if (!given.ok()) {
      g_printerr("The preview could not be given its window: %s\n", std::string(given.status().message()).c_str());
      return 0;
    }
    return 1;
  }

  absl::Status OpenWindows(const std::vector<std::shared_ptr<HmApp>>& contexts) override {
    using namespace hm::application::amd;
    if (!TakeAWindow(contexts))
      return absl::OkStatus();
    const auto environment = ReadPreviewEnvironment();
    if (!environment.ok())
      return environment.status();
    // A launch that draws into no window draws with a display of its own, on the launch's device. Any
    // other launch's sink opens the display itself.
    if (!environment->offscreen || display_)
      return absl::OkStatus();
    const auto document = ResolvedDocument();
    if (!document.ok())
      return document.status();
    const auto amd = hm::program::ResolveAmdProgramSettings(*document);
    if (!amd.ok())
      return amd.status();
    const auto node = hm::gpu::VaOutputPool::RenderNodeForDevice(amd->gpu_id);
    if (!node.ok())
      return node.status();
    auto display = hm::program::VaOffscreenDisplay::Create(*node);
    if (!display.ok())
      return display.status();
    display_ = std::move(*display);
    return absl::OkStatus();
  }
  void MakeWindows(
      const std::vector<std::shared_ptr<HmApp>>& contexts,
      guint context,
      std::map<int, guintptr>& windows,
      const std::shared_ptr<std::set<guintptr>>&) override {
    // The application makes no window on AMD: the preview's sink has one of its own, or the launch's. The
    // launch's window is recorded as the first context's, in the words NVIDIA's side says it with.
    if (context != 0 || context >= contexts.size() || !contexts[context] || !TakesAWindow(*contexts[context]))
      return;
    if (application_.render_window_id > 0) {
      windows[static_cast<int>(context)] = static_cast<guintptr>(application_.render_window_id);
      g_print("Using external render window id: %" G_GINT64_FORMAT "\n", application_.render_window_id);
    }
  }
  void EndWindows(long ended, const std::shared_ptr<std::set<guintptr>>&) override {
    // The stage's pipelines are destroyed. A run that drew into no window says what each preview's draws
    // did: how many let a picture be drawn and how many cleared the window instead.
    std::map<std::string, std::shared_ptr<GstElement>> channels;
    std::shared_ptr<GstElement> program;
    {
      // What the stage's build read goes with the stage: the outputs that opened from it keep their own.
      std::lock_guard<std::mutex> lock(mutex_);
      channels.swap(channels_);
      program.swap(program_);
      built_.reset();
    }
    // The render sink's channel under its own name: Program's, or the stitched monitor's (unit 29b).
    if (program)
      channels.emplace(hm::application::amd::RenderSinksChannelText(program.get()), program);
    if (display_)
      for (const auto& [name, element] : channels) {
        const auto drawn = hm::application::amd::PreviewChannelDrawn(element.get());
        g_print(
            "HSTREAM_AMD_PREVIEW_DRAWN channel=%s pictures=%" G_GUINT64_FORMAT " cleared=%" G_GUINT64_FORMAT "\n",
            name.c_str(),
            static_cast<guint64>(drawn ? drawn->pictures : 0),
            static_cast<guint64>(drawn ? drawn->cleared : 0));
      }
    channels.clear();
    program.reset();
    ForgetChannels();
    // The display goes after every output that drew with it.
    display_.reset();
    const auto windows = application_.stage_windows.find(ended);
    if (windows != application_.stage_windows.end())
      for (auto& [context, window] : windows->second)
        window = 0;
  }

  // The element of the render sink's channel, by the name its branch has: made when the instance's sinks
  // are, and kept so that a capture, a window and the stage's end find the render sink's preview.
  GstElement* MakeProgramChannel(const char* name) {
    using namespace hm::application::amd;
    PreviewChannelParts parts;
    // Which channel the render sink's branch is, by the configuration of the stage's one pipeline:
    // Program's, or on a stage whose stream is the panorama the stitched monitor's (unit 29b).
    const NvDsConfig* configuration = StageConfiguration();
    parts.channel = configuration ? RenderSinksChannel(*configuration) : kProgramChannel;
    parts.rink_mask = [this] {
      std::shared_ptr<const Built> built;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        built = built_;
      }
      return built && built->rink_mask ? built->rink_mask() : PreviewRinkMask{};
    };
    GstElement* element = NewProgramPreviewChannel(name, std::move(parts));
    if (element) {
      // A launch without the desktop's channels has nothing to select: its window shows Program from the
      // first picture, under no request. With them every channel starts hidden, and the builder shows the
      // launch's own.
      if (application_.ui_preview_window_ids.empty())
        ShowPreviewChannelFromTheStart(element, 0);
      std::lock_guard<std::mutex> lock(mutex_);
      program_ = Held(element);
    }
    return element;
  }

  // What Program's output is opened with, at the run's first Program picture.
  absl::StatusOr<hm::application::amd::ProgramPreview> ProgramFacts() {
    using namespace hm::application::amd;
    std::shared_ptr<const Built> built;
    std::shared_ptr<GstElement> program;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      built = built_;
      program = program_;
    }
    ProgramPreview preview;
    PreviewEnvironment environment;
    if (built) {
      preview.launch = built->launch;
      preview.rink_map = built->rink_map;
      environment = built->environment;
    } else {
      // A window without the desktop's channels: nothing was built, and the launch's settings are read now.
      const auto document = ResolvedDocument();
      if (!document.ok())
        return document.status();
      const auto read = ReadPreviewEnvironment();
      if (!read.ok())
        return read.status();
      environment = *read;
      const auto launch =
          ReadPreviewLaunch(*document, application_.low_gpu_memory_profile(*document), render_playback_realtime());
      if (!launch.ok())
        return launch.status();
      preview.launch = *launch;
    }
    // The window of the render sink's channel: Program's, or the stitched monitor's (unit 29b).
    preview.window = PreviewWindowOf(
                         application_.ui_preview_window_ids,
                         application_.render_window_id,
                         environment.offscreen,
                         ChannelOfPreviewElement(program.get()).value_or(kProgramChannel))
                         .value_or(0);
    preview.display = display_ ? display_->context() : nullptr;
    return preview;
  }

  // The configuration of the one pipeline of the stage the application is on; none where the stage has no
  // pipeline, or more than one.
  const NvDsConfig* StageConfiguration() const {
    const auto contexts = stages().find(stage());
    if (contexts == stages().end() || contexts->second.size() != 1 || !contexts->second.front())
      return nullptr;
    return &contexts->second.front()->config;
  }

  // How long a capture that comes behind a seek waits for the first picture of the new place
  // (CapturePreviewChannel): a quarter of the time the launch gives one operation of an output. Nothing
  // where the launch's settings cannot be read: the capture then asks at once. The wait is made on the
  // application's main context and cannot hold the seek's new source back, which that context lets go:
  // the application lets it go before it reads the capture's command (PreviewChannel.cpp, at the wait).
  GstClockTime CaptureWait() {
    std::shared_ptr<const Built> built;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      built = built_;
    }
    if (built)
      return built->launch.operation_timeout / 4;
    const auto document = hm::application::amd::ResolvedDocument();
    if (!document.ok())
      return 0;
    const auto amd = hm::program::ResolveAmdProgramSettings(*document);
    return amd.ok() ? static_cast<GstClockTime>(amd->operation_timeout_ns) / 4 : 0;
  }

  // The stitched output the run is on has changed: the render sink's channel and the desktop's Stitched
  // follow it with their Rink layer (PreviewChannel.h). A camera's channel has no layers.
  void FollowTheOutput() {
    std::vector<std::shared_ptr<GstElement>> following;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (program_)
        following.push_back(program_);
      for (const auto& [name, channel] : channels_)
        if (channel && channel != program_)
          following.push_back(channel);
    }
    for (const auto& channel : following)
      hm::application::amd::FollowPreviewChannelOutput(channel.get());
  }

 private:
  static std::shared_ptr<GstElement> Held(GstElement* element) {
    return std::shared_ptr<GstElement>(
        GST_ELEMENT(gst_object_ref(element)), [](GstElement* held) { gst_object_unref(held); });
  }

  // What a build reads once: the launch's settings, the environment, the rink map and the Rink layer's
  // mask. Refused in each reader's own words.
  absl::Status Begin(HmApp& context, const YAML::Node& document, const calibration::Outputs& outputs, bool replaces) {
    using namespace hm::application::amd;
    auto built = std::make_shared<Built>();
    const auto environment = ReadPreviewEnvironment();
    if (!environment.ok())
      return environment.status();
    built->environment = *environment;
    const auto launch =
        ReadPreviewLaunch(document, application_.low_gpu_memory_profile(document), render_playback_realtime());
    if (!launch.ok())
      return launch.status();
    built->launch = *launch;
    const NvDsSourceConfig& camera = context.config.multi_source_config[0];
    built->rate_n = camera.camera_fps_n;
    built->rate_d = camera.camera_fps_d;
    built->kept = outputs.open && !outputs.calibrated_when_made;
    if (GstElement* stitcher = context.pipeline.hmstitcher_bin.elem_hmstitcher)
      if (GstPad* source = gst_element_get_static_pad(stitcher, "src"))
        built->panorama = std::shared_ptr<GstPad>(source, [](GstPad* pad) { gst_object_unref(pad); });
    const std::filesystem::path directory =
        GameDirectory(application_.game_id && *application_.game_id ? *application_.game_id : "");
    // The desktop's rink map, where its checkbox asks for it: prepared before anything plays.
    application_.rink_map_preview_active = false;
    // A closed build reads nothing of the game and says nothing of a map (unit 30b): no channel of it shows
    // a picture, the game's calibration is the one the graph is about to make again, and the build of the
    // graph that replaces this one reads the map and the mask. The launch's settings were read above, so
    // that what they refuse is refused before the calibration's work.
    if (!outputs.open) {
      std::lock_guard<std::mutex> lock(mutex_);
      built_ = std::move(built);
      return absl::OkStatus();
    }
    // A stage whose stream is the panorama reads nothing of the desktop's rink map (unit 29b): its render
    // sink is the stitched monitor, which draws no map, and it has no Program and no tracked Stitched to draw
    // one. The checkbox's variables are not resolved for it, whatever they hold, and no map is taken for it,
    // the sinks' or a load: the launch plays as without them, as the AMD launcher's stitched playback does,
    // which never reads them.
    if (!InstanceStreamIsThePanorama(context.config)) {
      const auto choice = ResolvePreviewRinkMap(
          document, built->environment, context.config.player_analytics_config.analytics.home_is_dark);
      if (!choice.ok())
        return choice.status();
      if (application_.rink_map_preview_requested && *choice) {
        // The game's map is the one the instance's sinks loaded for their archives, where they keep one, as
        // the AMD launcher's preview takes its archives' map (ArchiveRinkMap.h, unit 31e); else a load of its
        // own.
        const auto archives = ArchiveRinkMapOf(context.pipeline.instance_bins[0].sink_bin.bin);
        auto prepared = archives ? absl::StatusOr<std::shared_ptr<const hm::stitching::PlaybackRinkMap>>(archives)
                                 : hm::stitching::LoadPlaybackRinkMap(
                                       directory, [this] { return g_atomic_int_get(&application_.cintr) != 0; });
        if (prepared.ok()) {
          built->rink_map = PreviewRinkMap{std::move(*prepared), **choice};
          application_.rink_map_preview_active = true;
          g_print("HSTREAM_RINK_MAP status=ready teams=unknown run=%s\n", (*choice)->run_text.c_str());
        } else {
          g_printerr(
              "HSTREAM_RINK_MAP status=unavailable run=%s message=%s\n",
              (*choice)->run_text.c_str(),
              prepared.status().ToString().c_str());
        }
      }
    }
    // The Rink layer's mask is the saved one of the stitched output the launch plays, which the game's
    // saved settings name with its size: read where the layer is first asked for.
    PreviewRinkMaskSource mask;
    mask.game = directory;
    if (outputs.calibrated_when_made && !replaces) {
      try {
        const YAML::Node rink = document["rink"];
        if (rink.IsMap() && rink["stitched_output_generation"].IsScalar())
          mask.generation = rink["stitched_output_generation"].as<std::string>();
      } catch (const YAML::Exception&) {
        // Settings without the output's name have no mask to draw: the reader says so where it is asked.
      }
      if (const auto size = hm::stitching::stitched_output_generation_dimensions(mask.generation); size.ok()) {
        mask.canvas_width = static_cast<int>(size->first);
        mask.canvas_height = static_cast<int>(size->second);
      }
    } else {
      // The document is not the game's any more, or not yet (unit 30b). A graph that replaces a retired one
      // is made with the document the launch resolved before the calibration: the output is named by the
      // game's saved settings where the layer is asked for, nothing while they name none, and the mask of
      // the output they name from then on.
      //
      // A graph the application keeps makes its calibration itself, behind this build, and the layers are
      // first asked for at this build. What the game names then is no output, or, for a calibrated game
      // whose rink mask the launch makes again, the output whose mask the calibration replaces: so the
      // launch names none, there is no mask, and nothing is said of one (unit 30m). The first frame that
      // leaves the graph's stitcher names its output, and the layer's reader takes that name from the run's
      // watch (PreviewRinkMasks.h) where the layer is asked again: where an output opens, at the graph's
      // first picture.
      if (outputs.calibrated_when_made)
        mask.generation_as_saved = [directory] { return SavedStitchedOutput(directory); };
      else
        mask.generation_as_saved = [] { return std::string(); };
    }
    if (const char* owner = std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID"))
      mask.invalidation = owner;
    for (const char* name : {"program", "stitched"})
      if (application_.ui_preview_window_ids.count(name))
        mask.channels.push_back(name);
    // The mask by the output the run is on (unit 30c, PreviewRinkMasks.h): the launch's until the stitched
    // output is turned while the run plays, and the turned output's once its first frame has left the
    // stitcher, which the run's watch at the stitcher says.
    PreviewRinkMasksSource masks;
    masks.launch = std::move(mask);
    masks.played = PlayedOutputOfTheRun;
    built->rink_mask = ReadsPreviewRinkMasks(std::move(masks));
    std::lock_guard<std::mutex> lock(mutex_);
    built_ = std::move(built);
    return absl::OkStatus();
  }

  // The cameras' channels: each camera the launch names a window for and the graph has, behind the
  // sources. One that stands already, as after a seek, is found and published again.
  absl::Status BuildCameras(NvDsPipeline& pipeline, bool closed = false) {
    using namespace hm::application::amd;
    const NvDsSrcParentBin& sources = pipeline.multi_src_bin;
    for (guint camera = 0; camera < sources.num_bins; ++camera) {
      const PreviewChannelName name{PreviewPicture::kCamera, camera};
      const std::string text = PreviewChannelText(name);
      if (!application_.ui_preview_window_ids.count(text))
        continue;
      if (GstElement* standing = StandingPreviewChannel(pipeline.pipeline, name)) {
        Publish(text, standing);
        gst_object_unref(standing);
        continue;
      }
      GstElement* channel = MakePreviewChannel(Parts(name));
      const absl::Status attached = closed
          ? PublishClosed(text, channel)
          : AttachCameraPreview(
                pipeline.pipeline, hm::sources::Element(&sources), channel, [&] { return Publish(text, channel); });
      if (!attached.ok())
        return attached;
    }
    return absl::OkStatus();
  }

  // What Stitched's or a camera's channel is made with: its output opens at the branch's first picture,
  // from the run's first pair and what the build kept.
  hm::application::amd::PreviewChannelParts Parts(const PreviewChannelName& name) {
    using namespace hm::application::amd;
    std::shared_ptr<const Built> built;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      built = built_;
    }
    PreviewChannelParts parts;
    parts.channel = name;
    parts.pending_events = built ? built->launch.pending_events : 0;
    if (name.picture == PreviewPicture::kStitched && built)
      parts.rink_mask = built->rink_mask;
    // Stitched's pictures are the stitcher's panoramas, and in a kept graph the stitcher says its caps a
    // second time, at its canvas's size (unit 30m): the channel's demux hands later caps on.
    parts.later_caps = name.picture == PreviewPicture::kStitched && built && built->kept;
    // The caps that come to the channel are the play tracker's, which keep the play tracker's first size
    // (LaterCaps.h): the later size reaches the demux only where the channel takes it from the stitcher's
    // own source caps. It asks in every graph with a stitcher: with saved maps the two sizes agree.
    if (name.picture == PreviewPicture::kStitched && built && built->panorama)
      parts.picture_size = [panorama = built->panorama](int* width, int* height) {
        return SizeSaidAt(panorama.get(), width, height);
      };
    parts.open = [this, built, name](const GstCaps* picture, GstElement* handoff, PreviewPictureTaken taken)
        -> absl::StatusOr<std::unique_ptr<PreviewOutput>> {
      if (!built)
        return absl::InternalError("The preview was not built");
      const auto first = run::First();
      if (!first)
        return absl::FailedPreconditionError("The run's first pair is not known at its first picture");
      // Stitched's picture is the panorama its branch brings; a camera's is that camera's as it is decoded.
      int width = 0, height = 0;
      if (name.picture == PreviewPicture::kCamera) {
        if (name.camera >= first->cameras.size())
          return absl::InvalidArgumentError("The run has no camera " + std::to_string(name.camera));
        width = GST_VIDEO_INFO_WIDTH(&first->cameras[name.camera]);
        height = GST_VIDEO_INFO_HEIGHT(&first->cameras[name.camera]);
      } else {
        GstVideoInfo panorama;
        gst_video_info_init(&panorama);
        if (!picture || !gst_video_info_from_caps(&panorama, picture))
          return absl::InvalidArgumentError("The panorama came with caps that are no picture's");
        width = GST_VIDEO_INFO_WIDTH(&panorama);
        height = GST_VIDEO_INFO_HEIGHT(&panorama);
      }
      const auto window = PreviewWindowOf(
          application_.ui_preview_window_ids, application_.render_window_id, built->environment.offscreen, name);
      const auto settings = ResolvePreviewOutput(
          built->launch,
          name,
          width,
          height,
          built->rate_n,
          built->rate_d,
          window.value_or(0),
          display_ ? display_->context() : nullptr);
      if (!settings.ok())
        return settings.status();
      return OpenPreviewOutput(
          *settings,
          PreviewClock{first->cameras[0].colorimetry, first->time},
          std::nullopt,
          name.picture == PreviewPicture::kStitched ? built->rink_map : std::nullopt,
          handoff,
          std::move(taken));
    };
    return parts;
  }

  // A channel is attached: its route is the owner's, its record the application's, and the watch looks at
  // it. Stitched's and a camera's take their place in the process's pause and in the run's seek.
  //
  // A camera's channel that stands is published again where a seek replaced the sources: the application
  // forgot its route and its record before the replacement, and nothing else of it. It gets those two
  // back, and keeps its place in the watch, in the pause and in the seek: joined again, it would be paused
  // and begun twice.
  bool Publish(const std::string& name, GstElement* channel) {
    using namespace hm::application::amd;
    if (!channel || !application_.preview_routes.register_route(name, PreviewChannelRoute(channel)))
      return false;
    application_.ui_preview_channels[name] = hm::application::PreviewChannel{nullptr, nullptr, channel};
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const auto standing = channels_.find(name);
      if (standing != channels_.end() && standing->second.get() == channel && joined_.count(name))
        return true;
    }
    const std::shared_ptr<GstElement> held = Held(channel);
    if (!watch_)
      watch_ = std::make_unique<PreviewWatch>();
    watch_->Add(channel);
    uint64_t party = 0, seek = 0;
    // The render sink's channel, Program's or the stitched monitor's (unit 29b), is lent by the instance's
    // sinks, which pause it and begin its seek: it takes neither place itself.
    if (!IsRenderSinksChannel(channel)) {
      RunPause::Party joined;
      joined.rank = RunPause::Rank::kOutput;
      joined.pause = [held] { return PausePreviewChannel(held.get(), true); };
      joined.resume = [held]() -> absl::Status { return PausePreviewChannel(held.get(), false).status(); };
      party = RunPause::OfTheRun().Join(std::move(joined));
      // And in the run's seek: its output begins a seek, and no seek begins without a channel whose output
      // cannot, which is one whose stream has ended; an output that has failed keeps that to itself and
      // begins (PreviewChannelSeekParty).
      seek = RunSeek::OfTheRun().Join(PreviewChannelSeekParty(held));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    channels_[name] = held;
    joined_.insert(name);
    if (party)
      parties_.push_back(party);
    if (seek)
      seek_parties_.push_back(seek);
    return true;
  }

  // Stitched's or a camera's channel of a closed build (unit 30b): published as any channel is and not
  // attached to the graph. Nothing brings it a picture, so its output never opens and it shows none; its
  // route answers a selection as a channel's does before its first picture. `channel` is taken, whatever
  // comes of it: the object keeps it as it keeps every channel, until the next build's of its name.
  absl::Status PublishClosed(const std::string& name, GstElement* channel) {
    if (!channel)
      return absl::InternalError("The preview's channel `" + name + "` could not be made");
    gst_object_ref_sink(channel);
    const bool published = Publish(name, channel);
    gst_object_unref(channel);
    return published ? absl::OkStatus()
                     : absl::InternalError("The preview's channel `" + name + "` could not be published");
  }

  // The routes are forgotten: the watch looks at no channel, and the channels leave the process's pause
  // and the run's seek. The elements stay until the stage's end says what they drew.
  void ForgetChannels() {
    if (watch_)
      watch_->Forget();
    std::vector<uint64_t> parties, seeks;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      parties.swap(parties_);
      seeks.swap(seek_parties_);
      joined_.clear();
    }
    for (const uint64_t party : parties)
      hm::application::amd::RunPause::OfTheRun().Leave(party);
    for (const uint64_t party : seeks)
      hm::application::amd::RunSeek::OfTheRun().Leave(party);
  }

  const hm::application::PreviewApplication application_;
  // The display of a launch that draws into no window, from a stage's first step to its last.
  std::unique_ptr<hm::program::VaOffscreenDisplay> display_;
  std::unique_ptr<hm::application::amd::PreviewWatch> watch_;
  // The rest is asked from the threads that bring a branch's first picture as well.
  std::mutex mutex_;
  std::shared_ptr<const Built> built_;
  std::shared_ptr<GstElement> program_;
  std::map<std::string, std::shared_ptr<GstElement>> channels_;
  // The stage's last build was a closed one: the next open one is of the graph that replaces it. Read and
  // written by Build alone, on the thread that builds.
  bool retired_ = false;
  // The channels that have their places in the watch, the pause and the seek, by name, and those places.
  std::set<std::string> joined_;
  std::vector<uint64_t> parties_, seek_parties_;
};
} // namespace

std::unique_ptr<hm::application::Preview> hm::application::MakePreview(const PreviewApplication& application) {
  return std::make_unique<AmdPreview>(application);
}

void hm::application::amd::PreviewOutputTurned() {
  // The application makes its preview before it configures anything and destroys it after its last stage:
  // the watch that says this ends with a stage's pipeline, inside that span.
  if (application_preview)
    application_preview->FollowTheOutput();
}

absl::StatusOr<hm::application::amd::ProgramPreview> hm::application::amd::ProgramPreviewOfTheRun() {
  if (!application_preview)
    return absl::FailedPreconditionError("Program's preview was asked for where no application holds one");
  return application_preview->ProgramFacts();
}

GstElement* hm::application::amd::ProgramPreviewChannelOfTheRun(const char* name) {
  return application_preview ? application_preview->MakeProgramChannel(name) : nullptr;
}

absl::StatusOr<YAML::Node> hm::application::amd::ResolvedDocument() {
  if (!application_preview)
    return absl::FailedPreconditionError("The resolved document was asked for where no application holds one");
  const long stage = application_preview->stage();
  const auto contexts = application_preview->stages().find(stage);
  if (contexts == application_preview->stages().end() || contexts->second.empty())
    return absl::FailedPreconditionError("Stage " + std::to_string(stage) + " has no configured pipeline");
  if (contexts->second.size() != 1)
    return Unsupported(
        "hm::application::amd::ResolvedDocument",
        ("a stage of " + std::to_string(contexts->second.size()) + " pipelines").c_str());
  return contexts->second.front()->configurator().config();
}

HmApp* hm::application::amd::ContextOf(const void* member) {
  if (!application_preview || !member)
    return nullptr;
  const auto contexts = application_preview->stages().find(application_preview->stage());
  if (contexts == application_preview->stages().end())
    return nullptr;
  const auto address = reinterpret_cast<std::uintptr_t>(member);
  for (const auto& context : contexts->second) {
    if (!context)
      continue;
    const auto first = reinterpret_cast<std::uintptr_t>(&context->pipeline);
    if (address >= first && address - first < sizeof(context->pipeline))
      return context.get();
  }
  return nullptr;
}

bool hm::application::amd::StageEndedWell() {
  if (!application_preview)
    return true;
  const auto contexts = application_preview->stages().find(application_preview->stage());
  if (contexts == application_preview->stages().end())
    return true;
  for (const auto& context : contexts->second)
    if (context && context->return_value != 0)
      return false;
  return true;
}

absl::StatusOr<std::unique_ptr<hm::preview::BrowserSession>> hm::preview::PrepareBrowserSession(
    AppCtx&,
    const YAML::Node&,
    RouteOwner::Session,
    const std::string&,
    const std::string&) {
  return Unsupported("hm::preview::PrepareBrowserSession", "a browser's preview session");
}

namespace hm::gpu_preview {
void initialize_process() {
  // The first thing the application asks of a backend once its diagnostics have started: what the
  // start-up found is said here, for the launch's log, where the AMD launcher says it.
  hm::application::amd::SayStartUpRecord();
}

bool register_elements() {
  // A channel's element is a class of this side's own, registered where the first is made; its output's
  // sink is made of GStreamer's GL elements.
  return hm::gpu::RequireAmdGstPlugin("opengl").ok();
}

bool renderer_available() {
  // The preview's sink imports its pictures through EGL, which the start-up selects for a launch it opens
  // with a render sink, before GStreamer starts (Startup.cpp). No other launch has a renderer.
  return hm::application::amd::StartUpKept().draws;
}

bool capture_presented_frame(
    GstElement* sink,
    std::vector<std::uint8_t>* rgba,
    unsigned* width,
    unsigned* height,
    std::string* error,
    std::optional<CapturedFrameIdentity>* identity) {
  if (identity)
    identity->reset();
  auto captured = hm::application::amd::CapturePreviewChannel(
      sink, kMaximumPresentedFrameCaptureBytes, application_preview ? application_preview->CaptureWait() : 0);
  if (!captured.ok()) {
    if (error)
      *error = std::string(captured.status().message());
    return false;
  }
  if (rgba)
    *rgba = std::move(captured->rgba);
  if (width)
    *width = captured->width;
  if (height)
    *height = captured->height;
  // A picture that is of the selection the channel shows has that selection's request and its own time.
  if (identity && captured->identified)
    *identity = CapturedFrameIdentity{captured->request, captured->time, std::move(captured->metadata)};
  return true;
}

GstClockTime hold_presented_frame(GstElement* sink, std::optional<uint64_t> generation) {
  return hm::application::amd::HoldPreviewChannelPicture(sink, generation);
}
} // namespace hm::gpu_preview

gboolean create_hmstitcher_preview_sink(HmStitcherConfig*, HmStitcherBin*) {
  SayUnsupported("create_hmstitcher_preview_sink", "the stitcher's preview sink");
  return FALSE;
}
