#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "hstream/src/libs/media/StereoFramePlan.h"

namespace hm::gpu {
struct VaStereoVideo::Impl {
  std::array<std::unique_ptr<VaVideoPlaylist>, 2> readers;
  std::array<double, 2> offsets;
  std::array<std::vector<std::filesystem::path>, 2> chapters;
  std::array<uint64_t, 2> begin{}, next{}, end{};
  media::StereoFrameRates rates{};
  std::optional<VaStereoFrame> prefetched;
  bool mixed() const {
    return rates.step[0] != rates.step[1];
  }
  GstClockTime duration{}, last_pair_time{};
  uint64_t sequence{};
  bool positioned{false}, eos{false}, retired{false};
  std::atomic<bool> cancelled{false};
  absl::Status Check() const {
    if (cancelled.load(std::memory_order_relaxed))
      return absl::CancelledError("Stereo video cancelled");
    if (retired)
      return absl::FailedPreconditionError("Stereo video retired after failure");
    return absl::OkStatus();
  }
  absl::Status ReadFailure(absl::Status status) {
    positioned = false;
    if (absl::IsAborted(status))
      return status;
    return Retire(std::move(status));
  }
  absl::Status Retire(absl::Status status) {
    retired = true;
    for (auto& reader : readers)
      reader->Cancel();
    return status;
  }
  absl::StatusOr<GstClockTime> Time(uint64_t left_frame) const {
    const auto& video = readers[0]->video_info();
    if (mixed())
      return gst_util_uint64_scale(
          (left_frame - begin[0]) / rates.step[0], uint64_t(rates.fps_d) * GST_SECOND, rates.fps_n);
    long double frames = static_cast<long double>(left_frame) - offsets[0];
    // The frame planner snaps values within the original double's uncertainty
    // at integer boundaries. Preserve that same tolerance at synchronized zero.
    const long double error =
        2 * std::numeric_limits<double>::epsilon() * (static_cast<long double>(left_frame) + offsets[0]);
    if (frames < 0 && frames >= -error)
      frames = 0;
    const long double time = frames * video.fps_d * GST_SECOND / video.fps_n;
    if (!std::isfinite(time) || time < 0 || time > INT64_MAX)
      return absl::OutOfRangeError("Synchronized video time exceeds its clock");
    return static_cast<GstClockTime>(time);
  }
};

VaStereoVideo::VaStereoVideo(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VaStereoVideo::~VaStereoVideo() = default;
absl::StatusOr<std::unique_ptr<VaStereoVideo>> VaStereoVideo::Create(
    const VaStereoVideoConfig& config,
    const std::function<bool()>& is_cancelled) {
  auto impl = std::make_unique<Impl>();
  impl->offsets = config.frame_offsets;
  impl->chapters = config.chapters;
  for (size_t camera = 0; camera < 2; ++camera) {
    auto reader = VaVideoPlaylist::Create(config.readers[camera], config.chapters[camera], is_cancelled);
    if (!reader.ok())
      return reader.status();
    impl->readers[camera] = std::move(*reader);
  }
  const auto& left = impl->readers[0]->video_info();
  const auto& right = impl->readers[1]->video_info();
  auto rates = media::ResolveStereoFrameRates(left.fps_n, left.fps_d, right.fps_n, right.fps_d);
  if (!rates.ok())
    return rates.status();
  impl->rates = *rates;
  if (impl->mixed()) {
    // The trim applies on each native clock before the first decimation group.
    for (size_t camera = 0; camera < 2; ++camera) {
      const double offset = impl->offsets[camera];
      if (!std::isfinite(offset) || offset < 0 || offset >= impl->readers[camera]->frame_count())
        return absl::InvalidArgumentError("Invalid native camera frame offset");
      impl->begin[camera] = static_cast<uint64_t>(offset);
    }
  } else {
    const auto start = media::PlanStereoFrames(0, impl->offsets[0], impl->offsets[1], left.fps_n, left.fps_d);
    if (!start.ok())
      return start.status();
    impl->begin = {start->left_frame, start->right_frame};
  }
  uint64_t count = UINT64_MAX;
  for (size_t camera = 0; camera < 2; ++camera) {
    const auto native_count = impl->readers[camera]->frame_count();
    if (impl->begin[camera] >= native_count)
      return absl::InvalidArgumentError("Camera synchronization leaves no paired frames");
    count = std::min(count, 1 + (native_count - impl->begin[camera] - 1) / impl->rates.step[camera]);
  }
  for (size_t camera = 0; camera < 2; ++camera)
    impl->end[camera] = impl->begin[camera] + count * impl->rates.step[camera];
  const auto duration = impl->Time(impl->end[0]);
  if (!duration.ok())
    return duration.status();
  impl->duration = *duration;
  const auto last_pair = impl->Time(impl->end[0] - impl->rates.step[0]);
  if (!last_pair.ok())
    return last_pair.status();
  impl->last_pair_time = *last_pair;
  return std::unique_ptr<VaStereoVideo>(new VaStereoVideo(std::move(impl)));
}

absl::Status VaStereoVideo::Seek(GstClockTime time) {
  auto& impl = *impl_;
  const auto check = impl.Check();
  if (!check.ok())
    return check;
  if (time > impl.duration)
    return absl::OutOfRangeError("Seek exceeds the synchronized video duration");
  impl.prefetched.reset();
  if (time == impl.duration) {
    impl.positioned = impl.eos = true;
    impl.sequence = 0;
    return absl::OkStatus();
  }
  const auto& video = impl.readers[0]->video_info();
  std::array<uint64_t, 2> next{};
  if (impl.mixed()) {
    const auto index = gst_util_uint64_scale_ceil(time, impl.rates.fps_n, uint64_t(impl.rates.fps_d) * GST_SECOND);
    for (size_t camera = 0; camera < next.size(); ++camera)
      next[camera] = impl.begin[camera] + index * impl.rates.step[camera];
  } else {
    const auto plan =
        media::PlanStereoFrames(double(time) / GST_SECOND, impl.offsets[0], impl.offsets[1], video.fps_n, video.fps_d);
    if (!plan.ok())
      return plan.status();
    next = {plan->left_frame, plan->right_frame};
  }
  // A sub-frame tail has no next complete pair, so it selects clean EOS.
  if (next[0] >= impl.end[0] || next[1] >= impl.end[1]) {
    impl.positioned = impl.eos = true;
    impl.sequence = 0;
    return absl::OkStatus();
  }
  for (size_t camera = 0; camera < 2; ++camera) {
    const auto seek = impl.readers[camera]->SeekFrame(next[camera]);
    if (!seek.ok())
      return impl.Retire(seek);
  }
  impl.next = next;
  impl.sequence = 0;
  impl.positioned = true;
  impl.eos = false;
  return absl::OkStatus();
}

absl::StatusOr<const VaStereoFrame*> VaStereoVideo::Peek() {
  if (auto status = impl_->Check(); !status.ok())
    return status;
  if (!impl_->prefetched) {
    auto next = Read();
    if (!next.ok())
      return next.status();
    impl_->prefetched = std::move(*next);
  }
  return impl_->prefetched ? &*impl_->prefetched : nullptr;
}

absl::StatusOr<std::optional<VaStereoFrame>> VaStereoVideo::Read(const std::function<bool()>& interrupt) {
  auto& impl = *impl_;
  const auto check = impl.Check();
  if (!check.ok())
    return check;
  if (!impl.positioned)
    return absl::FailedPreconditionError("Seek stereo video before reading");
  if (impl.prefetched) {
    if (interrupt && interrupt())
      return impl.ReadFailure(absl::AbortedError("Stereo pair interrupted for seek"));
    auto frame = std::move(impl.prefetched);
    impl.prefetched.reset();
    return frame;
  }
  if (impl.eos)
    return std::nullopt;
  if (impl.next[0] == impl.end[0]) {
    // Verify actual EOS on whichever camera(s) set the paired end. The longer
    // camera may retain frames beyond that end, which are intentionally unused.
    for (size_t camera = 0; camera < 2; ++camera) {
      if (impl.next[camera] < impl.readers[camera]->frame_count())
        continue;
      const auto extra = impl.readers[camera]->Read(interrupt);
      if (!extra.ok())
        return impl.ReadFailure(extra.status());
      if (*extra)
        return impl.Retire(absl::DataLossError("Stereo camera exceeded its prepared frame count"));
    }
    impl.eos = true;
    return std::nullopt;
  }
  VaStereoFrame pair;
  for (size_t camera = 0; camera < 2; ++camera) {
    auto frame = impl.readers[camera]->Read(interrupt);
    if (!frame.ok())
      return impl.ReadFailure(frame.status());
    if (!*frame)
      return impl.Retire(absl::DataLossError("Stereo camera ended before its prepared frame count"));
    pair.cameras[camera] = std::move(**frame);
    for (uint64_t skip = 1;
         skip < uint64_t(impl.rates.step[camera]) && skip < impl.readers[camera]->frame_count() - impl.next[camera];
         ++skip) {
      auto discarded = impl.readers[camera]->Read(interrupt);
      if (!discarded.ok())
        return impl.ReadFailure(discarded.status());
      if (!*discarded)
        return impl.Retire(absl::DataLossError("Stereo camera ended inside a decimation group"));
    }
    if (impl.rates.step[camera] > 1)
      pair.cameras[camera].SetFrameRate(impl.rates.fps_n, impl.rates.fps_d);
  }
  if (interrupt && interrupt())
    return impl.ReadFailure(absl::AbortedError("Stereo pair interrupted for seek"));
  const auto time = impl.Time(impl.next[0]), next_time = impl.Time(impl.next[0] + impl.rates.step[0]);
  if (!time.ok())
    return impl.Retire(time.status());
  if (!next_time.ok())
    return impl.Retire(next_time.status());
  pair.source_indices = impl.next;
  pair.sequence = impl.sequence++;
  pair.time = *time;
  pair.duration = *next_time - *time;
  for (size_t camera = 0; camera < 2; ++camera)
    impl.next[camera] += impl.rates.step[camera];
  return std::optional<VaStereoFrame>(std::move(pair));
}
void VaStereoVideo::Cancel() noexcept {
  impl_->cancelled.store(true, std::memory_order_relaxed);
  for (auto& reader : impl_->readers)
    reader->Cancel();
}
GstClockTime VaStereoVideo::duration() const {
  return impl_->duration;
}
GstClockTime VaStereoVideo::last_pair_time() const {
  return impl_->last_pair_time;
}
bool VaStereoVideo::uses_sources(
    const std::array<std::vector<std::filesystem::path>, 2>& chapters,
    const std::array<double, 2>& frame_offsets) const {
  return chapters == impl_->chapters && frame_offsets == impl_->offsets;
}
const media::Mp4VideoTrack& VaStereoVideo::video_info(size_t camera) const {
  return impl_->readers.at(camera)->video_info();
}
} // namespace hm::gpu
