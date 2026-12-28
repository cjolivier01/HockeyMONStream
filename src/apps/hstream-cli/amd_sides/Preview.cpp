// Windows, previews and the browser session for AMD, in the one application (ApplicationPreview.h,
// BrowserSession.h, HmGpuPreview.h, the stitcher's preview sink of deepstream_dsfieldmask.h). The
// application makes its preview object in every launch, so there is one; whatever is asked of it is
// refused by name. Nothing has to be prepared in the process for AMD's display.
// docs/gpu-backend-one-application-plan.md, unit 22.
#include "src/apps/hstream-cli/ApplicationPreview.h"

#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "src/apps/hstream-cli/BrowserSession.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace {
using hm::application::amd::SayUnsupported;
using hm::application::amd::Unsupported;

class AmdPreview final : public hm::application::Preview {
 public:
  absl::Status Build(const std::vector<std::shared_ptr<HmApp>>&, bool, bool) override {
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
  absl::Status OpenWindows(const std::vector<std::shared_ptr<HmApp>>&) override {
    return Unsupported("hm::application::Preview::OpenWindows", "opening the display for its windows");
  }
  void MakeWindows(
      const std::vector<std::shared_ptr<HmApp>>&,
      guint,
      std::map<int, guintptr>&,
      const std::shared_ptr<std::set<guintptr>>&) override {
    SayUnsupported("hm::application::Preview::MakeWindows", "making windows for its sinks");
  }
  void EndWindows(long, const std::shared_ptr<std::set<guintptr>>&) override {
    SayUnsupported("hm::application::Preview::EndWindows", "ending its windows");
  }
};
} // namespace

std::unique_ptr<hm::application::Preview> hm::application::MakePreview(const PreviewApplication&) {
  return std::make_unique<AmdPreview>();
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
void initialize_process() {}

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
