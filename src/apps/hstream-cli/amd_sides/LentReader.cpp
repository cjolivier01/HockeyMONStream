// The reader that is lent from one stereo source to the source that follows it (LentReader.h).
// docs/gpu-backend-one-application-plan.md, unit 29d.
#include "src/apps/hstream-cli/amd_sides/LentReader.h"

#include <gst/gst.h>

#include <memory>

#include "hstream/src/libs/common/ShutdownWatchdog.h"
#include "hstream/src/libs/common/pipeline_utils.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"

namespace hm::application::amd {

LentSlot<hm::program::VaStereoLentReader>& LentReaderOfTheProcess() {
  // Never destroyed: a reader that stood here at the process's end would end with GStreamer already gone.
  // The application lets the slot go where a preparation pass ends. In a process that has begun a reader
  // ahead (ReaderAhead.cpp, unit 24c), what stands here at the process's end is ended by that making's
  // object, which goes early; in any other it is left as it is.
  static auto* const slot = new LentSlot<hm::program::VaStereoLentReader>();
  return *slot;
}

GivenNote<hm::program::VaStereoLentReader>& GivenReaderOfTheProcess() {
  // Never destroyed, as the slot is not: the word an element was given names this, and the element's
  // thread says it where it starts, whatever the process is doing then.
  static auto* const note = new GivenNote<hm::program::VaStereoLentReader>();
  return *note;
}

namespace {
// A weak reference of an element, GLib's: it names nothing from the moment the element is let go.
class WeakElement {
 public:
  explicit WeakElement(GstElement* element) {
    g_weak_ref_init(&reference_, element);
  }
  ~WeakElement() {
    g_weak_ref_clear(&reference_);
  }
  WeakElement(const WeakElement&) = delete;
  WeakElement& operator=(const WeakElement&) = delete;
  // The element, with a reference for the caller to let go; nothing where the element is gone.
  GstElement* Held() {
    return static_cast<GstElement*>(g_weak_ref_get(&reference_));
  }

 private:
  GWeakRef reference_;
};
} // namespace

bool LendReaderOf(GstElement* element) {
  if (auto left = hm::program::VaStereoSourceElement::TakeReader(element)) {
    if (!left->reader)
      return false;
    LentReaderOfTheProcess().Put(std::move(*left));
    return true;
  }
  // An element whose thread is not at work and never took what the element was given: one that never
  // started, or whose thread returned ahead of its taking. Its reader comes back, under the element's lock,
  // and goes where a reader that was left goes: one of the two, never both, and before the caller lets its
  // reference of the element go. The note of that giving is dropped. The element's own end of what it was
  // given, with no watchdog over it, is then never come to.
  auto given = hm::program::VaStereoSourceElement::TakeGivenReader(element);
  if (!given)
    return false;
  GivenReaderOfTheProcess().Drop(element);
  LentReaderOfTheProcess().Put(std::move(*given));
  return true;
}

namespace {
// The watchdog's time for the end of a reader whose one operation may take `operation` nanoseconds:
// HM_SHUTDOWN_WATCHDOG_SECONDS, or that time.
gint64 TeardownBudget(GstClockTime operation) {
  return hm::parse_watchdog_budget_us(
      g_getenv("HM_SHUTDOWN_WATCHDOG_SECONDS"), static_cast<gint64>(operation / GST_USECOND));
}
} // namespace

bool GiveLentReaderTo(GstElement* element) {
  // A reader that is being made ahead of this source (ReaderAhead.h, unit 24c) is waited for first: what
  // its thread makes goes to the slot. The wait lasts no longer than one operation of the source's own may
  // (`runtime.amd.operation_timeout_ms`): past that the making is stopped and waited for, and the source
  // opens its cameras itself, unless the making ended by itself in between and put its reader in the slot.
  // Where none is being made this waits for nothing.
  const auto* settings = hm::program::VaStereoSourceElement::Settings(element);
  AwaitReaderAhead(settings ? settings->operation_timeout : 0);
  auto& slot = LentReaderOfTheProcess();
  auto& note = GivenReaderOfTheProcess();
  // One note names one source. What the source of an earlier note still holds comes back ahead of a new
  // giving: a source that was made over with no release between, which no launch makes. The asking can let
  // that source's last reference go, so it stands under the watchdog a reader's teardown has; where the
  // slot holds a reader to give, what came back ends there too. No note stands in a launch that goes on,
  // whose sources took what they were given, and nothing is done for it.
  std::optional<hm::program::VaStereoLentReader> earlier;
  if (note.Noted()) {
    hm::ShutdownWatchdog watchdog("The cameras' reader teardown", TeardownBudget(settings ? settings->operation_timeout : 0));
    earlier = note.TakeBack();
    if (earlier && slot.Holds())
      earlier.reset();
  }
  auto lent = slot.Take();
  if (!lent)
    lent = std::move(earlier);
  if (!lent)
    return false;
  // What nothing takes ends here, with no lock held.
  if (!hm::program::VaStereoSourceElement::Is(element))
    return false;
  // Every giving is noted, ahead of the giving itself: the element by a weak reference, through which the
  // note asks it for the reader back. The element is given the word that drops the note, which its thread
  // says where it takes the reader for its own. So the reader of an element that never starts is taken
  // back by an owner that runs: where its sources are released (LendReaderOf), and at the process's end
  // (ReaderEndsWithTheProcess).
  const GstClockTime operation = lent->config.readers[0].operation_timeout;
  const auto weak = std::make_shared<WeakElement>(element);
  const void* const name = element;
  note.Note(name, [weak]() -> std::optional<hm::program::VaStereoLentReader> {
    GstElement* const held = weak->Held();
    if (!held)
      return std::nullopt;
    auto back = hm::program::VaStereoSourceElement::TakeGivenReader(held);
    // This reference can be the element's last: whoever asks stands under a watchdog.
    gst_object_unref(held);
    return back;
  });
  auto refused = hm::program::VaStereoSourceElement::GiveReader(
      element, std::move(*lent), [name] { GivenReaderOfTheProcess().Drop(name); });
  if (refused) {
    // An element that has started takes nothing: its note goes, and what came back ends here.
    note.Drop(name);
    return false;
  }
  ReaderEndsWithTheProcess(operation);
  return true;
}

bool EndLentReader() {
  // A reader that is still being made ahead (ReaderAhead.h, unit 24c) is stopped first, and its thread
  // waited for: what it had put in the slot ends below, with whatever else stands there.
  EndReaderAhead();
  auto last = LentReaderOfTheProcess().Take();
  if (!last)
    return false;
  // A decoder that does not go down would keep the launch from ending, with nothing left to say so: the
  // watchdog says where the thread stands and ends the process, as it does for a pipeline's stop.
  hm::ShutdownWatchdog watchdog("The cameras' reader teardown", TeardownBudget(last->config.readers[0].operation_timeout));
  last.reset();
  return true;
}

} // namespace hm::application::amd
