// Whether the scoreboard's selection is pending in the run's pipeline (SelectionWatch.h).
// docs/gpu-backend-one-application-plan.md, unit 30d.
#include "src/apps/hstream-cli/amd_sides/SelectionWatch.h"

namespace hm::application::amd {
namespace {
constexpr char kWaiting[] = "waiting-for-user-input";

// The cropper's own word: whether it has begun a selection. The property is the shared element's; an
// element that has none says nothing. The cropper answers it from a flag of its own and takes no lock for
// it, so the answer comes while its page stands.
bool Waits(GstElement* cropper) {
  gboolean waiting = FALSE;
  const GParamSpec* const property = g_object_class_find_property(G_OBJECT_GET_CLASS(cropper), kWaiting);
  if (property && G_PARAM_SPEC_VALUE_TYPE(property) == G_TYPE_BOOLEAN && (property->flags & G_PARAM_READABLE))
    g_object_get(cropper, kWaiting, &waiting, nullptr);
  return waiting != FALSE;
}
} // namespace

SelectionWatch::SelectionWatch() {
  g_weak_ref_init(&cropper_, nullptr);
}

SelectionWatch& SelectionWatch::OfTheRun() {
  // Never destroyed: a side may ask as the process ends.
  static SelectionWatch* const watch = new SelectionWatch();
  return *watch;
}

void SelectionWatch::Watch(GstElement* cropper, bool asks_at_first_picture) {
  std::lock_guard lock(mutex_);
  g_weak_ref_set(&cropper_, cropper);
  ++pipeline_;
  // Only a cropper asks, and only where the launch has one does a first picture's page come.
  first_owed_ = cropper != nullptr && asks_at_first_picture;
  depth_ = 0;
}

void SelectionWatch::Forget() {
  Watch(nullptr, false);
}

void SelectionWatch::Phase(bool active) {
  std::lock_guard lock(mutex_);
  if (active)
    ++depth_;
  else if (depth_ > 0)
    --depth_;
}

SelectionWatch::Pending SelectionWatch::Now(uint64_t pictures_out) {
  // A reference of this call's own: the cropper may be let go by its pipeline meanwhile. It is asked, and
  // where this reference is its last let go, with the watch's lock free: nothing of the watch waits for an
  // element.
  GstElement* cropper = nullptr;
  uint64_t pipeline = 0;
  {
    std::lock_guard lock(mutex_);
    cropper = GST_ELEMENT(g_weak_ref_get(&cropper_));
    pipeline = pipeline_;
  }
  const bool waits = cropper && Waits(cropper);
  Pending pending = Pending::kNone;
  {
    std::lock_guard lock(mutex_);
    // A pipeline that was made meanwhile is another's: what was read of the old one's cropper, and the
    // count of the old one's pictures, say nothing of it.
    const bool same = pipeline == pipeline_;
    if (depth_ > 0 || (same && waits)) {
      pending = Pending::kOpen;
    } else if (first_owed_) {
      // A picture has come out, or the cropper is gone with its pipeline: the first picture is owed no more.
      if (same && (pictures_out != 0 || !cropper))
        first_owed_ = false;
      else
        pending = Pending::kFirstPicture;
    }
  }
  if (cropper)
    gst_object_unref(cropper);
  return pending;
}

const char* SelectionWatch::WhyNoSeek(Pending pending) {
  switch (pending) {
    case Pending::kOpen:
      return "A seek is not taken while the scoreboard's corners are being chosen: the selector is open\n";
    case Pending::kFirstPicture:
      return "A seek is not taken before the first picture of a launch that asks for the scoreboard's corners "
             "there\n";
    case Pending::kNone:
      break;
  }
  return nullptr;
}

} // namespace hm::application::amd
