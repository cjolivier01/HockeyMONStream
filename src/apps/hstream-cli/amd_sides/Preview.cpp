// Windows, previews and the browser session for AMD, in the one application (ApplicationPreview.h,
// BrowserSession.h, HmGpuPreview.h, the stitcher's preview sink of deepstream_dsfieldmask.h). The
// application makes its preview object in every launch, so there is one. A launch that named no window
// and has no sink that takes one gets nothing of it, and nothing is said (unit 24); whatever else is asked
// of it is refused by name. The object keeps the application's stages as it is given them, and the launch's
// resolved document is read from them (ResolvedDocument.h). Nothing has to be prepared in the process
// for AMD's display; what the start-up kept for the log is said where the application prepares it.
// docs/gpu-backend-one-application-plan.md, units 22 and 23.
#include "src/apps/hstream-cli/ApplicationPreview.h"

#include <cstdint>

#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "src/apps/hstream-cli/BrowserSession.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"

namespace {
using hm::application::amd::SayUnsupported;
using hm::application::amd::Unsupported;

class AmdPreview;
// The application's preview object: one a process. The application makes it on its main thread before it
// configures anything and destroys it after its last stage, so the sides that ask through it never meet a
// change of this pointer.
const AmdPreview* application_preview = nullptr;

class AmdPreview final : public hm::application::Preview {
 public:
  explicit AmdPreview(const hm::application::PreviewApplication& application)
      : stage_app_contexts(application.stage_app_contexts),
        current_stage(application.current_stage),
        ui_preview_window_ids(application.ui_preview_window_ids),
        source_render_window_ids(application.source_render_window_ids) {
    application_preview = this;
  }
  ~AmdPreview() override {
    if (application_preview == this)
      application_preview = nullptr;
  }
  // The application's own members, which outlive this object: the contexts of every stage, and the stage
  // the application is on.
  const std::map<long, std::vector<std::shared_ptr<HmApp>>>& stage_app_contexts;
  const long& current_stage;
  // The windows the launch named for the desktop's channels and for the cameras' older renderer.
  const std::map<std::string, guint64>& ui_preview_window_ids;
  const std::vector<guint64>& source_render_window_ids;

  // Whether a context has a sink that takes a window from the application: a render sink that is enabled.
  static bool TakesAWindow(const HmApp& context) {
    const NvDsConfig& config = context.config;
    for (guint sink = 0; sink < config.num_sink_sub_bins && sink < MAX_SINK_BINS; ++sink) {
      const NvDsSinkSubBinConfig& made = config.sink_bin_sub_bin_config[sink];
      const int type = static_cast<int>(made.type);
      if (made.enable && (type == hm::sink_schema::kRender || type == hm::sink_schema::kRenderDrm))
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

  absl::Status Build(const std::vector<std::shared_ptr<HmApp>>&, bool, bool) override {
    // A launch that asked for no channel and no camera's window gets nothing.
    if (ui_preview_window_ids.empty() && source_render_window_ids.empty())
      return absl::OkStatus();
    return Unsupported("hm::application::Preview::Build", "the preview's sinks");
  }
  GstElement* CaptureProgramSink(const std::vector<std::shared_ptr<HmApp>>&, bool&) override {
    SayUnsupported("hm::application::Preview::CaptureProgramSink", "capturing the Program preview");
    return nullptr;
  }
  GstElement* CaptureSourceSink(const std::vector<std::shared_ptr<HmApp>>&, guint64) override {
    SayUnsupported("hm::application::Preview::CaptureSourceSink", "capturing a camera's preview");
    return nullptr;
  }
  size_t GiveRenderSinksWindow(const std::vector<std::shared_ptr<HmApp>>&, guint64) override {
    SayUnsupported("hm::application::Preview::GiveRenderSinksWindow", "giving the render sinks a window");
    return 0;
  }
  // The windows the application makes itself are for its render sinks: contexts that have none need
  // nothing opened, get no window, and leave none to end.
  absl::Status OpenWindows(const std::vector<std::shared_ptr<HmApp>>& contexts) override {
    if (!TakeAWindow(contexts))
      return absl::OkStatus();
    return Unsupported("hm::application::Preview::OpenWindows", "opening the display for its windows");
  }
  void MakeWindows(
      const std::vector<std::shared_ptr<HmApp>>& contexts,
      guint context,
      std::map<int, guintptr>&,
      const std::shared_ptr<std::set<guintptr>>&) override {
    if (context < contexts.size() && contexts[context] && TakesAWindow(*contexts[context]))
      SayUnsupported("hm::application::Preview::MakeWindows", "making windows for its sinks");
  }
  void EndWindows(long, const std::shared_ptr<std::set<guintptr>>& owned) override {
    if (owned && !owned->empty())
      SayUnsupported("hm::application::Preview::EndWindows", "ending its windows");
  }
};
} // namespace

std::unique_ptr<hm::application::Preview> hm::application::MakePreview(const PreviewApplication& application) {
  return std::make_unique<AmdPreview>(application);
}

absl::StatusOr<YAML::Node> hm::application::amd::ResolvedDocument() {
  if (!application_preview)
    return absl::FailedPreconditionError("The resolved document was asked for where no application holds one");
  const long stage = application_preview->current_stage;
  const auto contexts = application_preview->stage_app_contexts.find(stage);
  if (contexts == application_preview->stage_app_contexts.end() || contexts->second.empty())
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
  const auto contexts = application_preview->stage_app_contexts.find(application_preview->current_stage);
  if (contexts == application_preview->stage_app_contexts.end())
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
  const auto contexts = application_preview->stage_app_contexts.find(application_preview->current_stage);
  if (contexts == application_preview->stage_app_contexts.end())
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
  SayUnsupported("hm::gpu_preview::register_elements", "the desktop's preview elements");
  return false;
}

bool renderer_available() {
  SayUnsupported("hm::gpu_preview::renderer_available", "the desktop's preview renderer");
  return false;
}

bool capture_presented_frame(
    GstElement*,
    std::vector<std::uint8_t>*,
    unsigned*,
    unsigned*,
    std::string* error,
    std::optional<CapturedFrameIdentity>*) {
  if (error)
    *error = hm::application::amd::UnsupportedText(
        "hm::gpu_preview::capture_presented_frame", "capturing a presented frame");
  else
    SayUnsupported("hm::gpu_preview::capture_presented_frame", "capturing a presented frame");
  return false;
}

GstClockTime hold_presented_frame(GstElement*, std::optional<uint64_t>) {
  SayUnsupported("hm::gpu_preview::hold_presented_frame", "holding a presented frame");
  return GST_CLOCK_TIME_NONE;
}
} // namespace hm::gpu_preview

gboolean create_hmstitcher_preview_sink(HmStitcherConfig*, HmStitcherBin*) {
  SayUnsupported("create_hmstitcher_preview_sink", "the stitcher's preview sink");
  return FALSE;
}
