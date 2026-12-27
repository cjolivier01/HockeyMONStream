// BrowserSession.h first in a source of its own, with the libraries its own includes come from as the only
// dependencies. Both backends build this: none of those libraries is one backend's. It holds that the header
// stands alone, that it brings in no CUDA header, that the class is abstract with a virtual destructor, and
// that a class which defines the twenty-five methods below is a whole session. A method added to the
// interface fails this build until the stand-in here has it too.
#include "src/apps/hstream-cli/BrowserSession.h"

// The include guards of the three CUDA headers that declare its runtime's types; cudaStream_t is the second's.
#if defined(__CUDA_RUNTIME_API_H__) || defined(__DRIVER_TYPES_H__) || defined(__CUDA_RUNTIME_H__)
#error "BrowserSession.h brought a CUDA header in"
#endif

#include <cstdlib>
#include <iostream>
#include <memory>
#include <type_traits>
#include <utility>

namespace {

int destroyed = 0;

class StandIn final : public hm::preview::BrowserSession {
 public:
  explicit StandIn(hm::preview::RouteOwner::Session identity) : identity_(std::move(identity)) {}
  ~StandIn() override {
    ++destroyed;
  }
  void ConfigureRinkMiniMap(
      std::shared_ptr<const hm::stitching::PlaybackRinkMap>,
      hm::draw_display::RinkMiniMapOptions,
      std::string) override {}
  absl::Status Attach(const std::function<bool()>&) override {
    return absl::OkStatus();
  }
  void SetOverlays(hm::pipeline_internal::PreviewOverlaySelection, uint64_t) override {}
  void RefreshOverlayStatus(const hm::preview::RouteOwner::Session&) override {}
  void RetireCallbacks() override {}
  absl::Status BeginSourceSeek() override {
    return absl::OkStatus();
  }
  bool OwnsSourceBridge(GstPad*) const override {
    return false;
  }
  absl::Status DetachSeekSources() override {
    return absl::OkStatus();
  }
  absl::Status AttachSeekSources(hm::preview::RouteOwner::Session) override {
    return absl::OkStatus();
  }
  absl::Status ResumeSourceSeek() override {
    return absl::OkStatus();
  }
  bool source_seek_pending() const override {
    return false;
  }
  void Stop() override {}
  std::string Capability(const hm::pipeline_internal::PreviewOverlayRuntimeState&, bool) const override {
    return {};
  }
  void SetPlayerDrawingLayers(unsigned) override {}
  absl::StatusOr<uint64_t> RearmRotation(hm::preview::RotationFrameFence) override {
    return uint64_t{0};
  }
  std::string Command(const hm::preview::RouteOwner::Request&) override {
    return {};
  }
  std::string MutationBlockReason() const override {
    return {};
  }
  const hm::preview::RouteOwner::Session& identity() const override {
    return identity_;
  }
  std::string selection() const override {
    return "none";
  }
  void BeginProcessPause() override {}
  void FinishProcessPause() override {}
  void AcknowledgeResume(uint64_t, uint64_t) override {}
  std::optional<hm::preview::PacketFrame> PausedProgramFrame(std::optional<uint64_t>) const override {
    return {};
  }
  uint64_t operation() const override {
    return 0;
  }
  bool available() const override {
    return false;
  }

 private:
  hm::preview::RouteOwner::Session identity_;
};

static_assert(std::is_abstract_v<hm::preview::BrowserSession>, "the session's interface is abstract");
static_assert(
    std::has_virtual_destructor_v<hm::preview::BrowserSession>,
    "a session is destroyed through the interface");
static_assert(!std::is_abstract_v<StandIn>, "the twenty-five methods are the whole interface");
// The factory's five parameters and what it gives.
static_assert(
    std::is_same_v<
        decltype(&hm::preview::PrepareBrowserSession),
        absl::StatusOr<std::unique_ptr<hm::preview::BrowserSession>> (*)(
            AppCtx&,
            const YAML::Node&,
            hm::preview::RouteOwner::Session,
            const std::string&,
            const std::string&)>,
    "the factory takes the application's graph, its resolved configuration, an identity and two strings");

} // namespace

int main() {
  int failures = 0;
  const auto expect = [&failures](bool held, const char* what) {
    if (!held) {
      ++failures;
      std::cerr << "FAILED: " << what << '\n';
    }
  };
  {
    std::unique_ptr<hm::preview::BrowserSession> session =
        std::make_unique<StandIn>(hm::preview::RouteOwner::Session{"01234567-89ab-cdef-0123-456789abcdef", 0, 3});
    expect(session->identity().topology == 3 && session->identity().stage == 0, "the identity is the one given");
    expect(session->selection() == "none" && !session->available(), "a stand-in answers through the interface");
    expect(destroyed == 0, "the session lives while its owner holds it");
  }
  expect(destroyed == 1, "destroying the interface's pointer destroys the session behind it");
  if (failures)
    return EXIT_FAILURE;
  std::cout << "browser session header: the interface stands alone\n";
  return EXIT_SUCCESS;
}
