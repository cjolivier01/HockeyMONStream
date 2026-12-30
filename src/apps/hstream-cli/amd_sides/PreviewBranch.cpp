// Program's preview as a branch of an instance's sinks (PreviewBranch.h).
// docs/gpu-backend-one-application-plan.md, unit 28.
#include "src/apps/hstream-cli/amd_sides/PreviewBranch.h"

#include <atomic>
#include <utility>

namespace hm::application::amd {
namespace {

class Branch final : public ArchiveOutput {
 public:
  Branch(
      GstElement* channel,
      std::unique_ptr<PreviewOutput> output,
      std::function<std::optional<GstClockTime>()> first_pair)
      : channel_(GST_ELEMENT(gst_object_ref(channel))), output_(std::move(output)), first_pair_(std::move(first_pair)) {
    LendPreviewOutput(channel_, output_.get());
  }
  ~Branch() override {
    // The channel lets go of the output first: no call of the channel's is in it when it goes.
    TakeBackPreviewOutput(channel_, output_.get(), ended_.load());
    output_.reset();
    gst_object_unref(channel_);
  }

  absl::Status Finish() override {
    const absl::Status drawn = output_->Finish();
    ended_.store(drawn.ok());
    return drawn;
  }
  void Cancel() override {
    output_->Cancel();
  }
  absl::StatusOr<bool> SetPaused(bool paused) override {
    // Through the channel, which also pauses the output where the pipeline waits in PAUSED: the output is
    // asked once for the two.
    return PauseLentPreviewOutput(channel_, paused);
  }
  absl::Status BeginSeek(uint32_t sequence) override {
    // Through the channel, which begins the seek for the output and for what it keeps of the output's
    // timeline, as it does for a channel's own output.
    return BeginPreviewChannelSeek(channel_, sequence);
  }
  absl::Status AtFirstPicture() override {
    if (!first_pair_)
      return absl::OkStatus();
    const std::optional<GstClockTime> first = first_pair_();
    if (!first)
      return absl::FailedPreconditionError("the first pair there is not known at its first picture");
    return SetPreviewChannelFirstPair(channel_, *first);
  }

 private:
  GstElement* const channel_;
  std::unique_ptr<PreviewOutput> output_;
  // The time of the first pair of the run of pairs that plays.
  const std::function<std::optional<GstClockTime>()> first_pair_;
  // Whether the output's stream ended in order: what its window had drawn is final then.
  std::atomic<bool> ended_{false};
};
} // namespace

std::unique_ptr<ArchiveOutput> ProgramPreviewBranch(
    GstElement* channel,
    std::unique_ptr<PreviewOutput> output,
    std::function<std::optional<GstClockTime>()> first_pair) {
  if (!channel || !output)
    return nullptr;
  return std::make_unique<Branch>(channel, std::move(output), std::move(first_pair));
}

PreviewPictureTaken TakenByBoth(GstElement* channel, ArchivePictureTaken bin) {
  PreviewPictureTaken kept = channel ? PreviewChannelPictures(channel) : PreviewPictureTaken();
  return [kept = std::move(kept), bin = std::move(bin)](uint64_t sequence, GstClockTime timestamp) {
    if (kept)
      kept(sequence, timestamp);
    if (bin)
      bin(sequence, timestamp);
  };
}

} // namespace hm::application::amd
