// The reader that is lent from one stereo source to the source that follows it (LentReader.h).
// docs/gpu-backend-one-application-plan.md, unit 29d.
#include "src/apps/hstream-cli/amd_sides/LentReader.h"

#include <gst/gst.h>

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

bool LendReaderOf(GstElement* element) {
  auto left = hm::program::VaStereoSourceElement::TakeReader(element);
  if (!left || !left->reader)
    return false;
  LentReaderOfTheProcess().Put(std::move(*left));
  return true;
}

bool GiveLentReaderTo(GstElement* element) {
  // A reader that is being made ahead of this source (ReaderAhead.h, unit 24c) is waited for first: what
  // its thread makes goes to the slot. The wait lasts no longer than one operation of the source's own may
  // (`runtime.amd.operation_timeout_ms`): past that the making is stopped and ended, and the source opens
  // its cameras itself. Where none is being made this waits for nothing.
  const auto* settings = hm::program::VaStereoSourceElement::Settings(element);
  AwaitReaderAhead(settings ? settings->operation_timeout : 0);
  auto lent = LentReaderOfTheProcess().Take();
  if (!lent)
    return false;
  // What comes back was not taken, and ends here with no lock held.
  return !hm::program::VaStereoSourceElement::GiveReader(element, std::move(*lent));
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
  hm::ShutdownWatchdog watchdog(
      "The cameras' reader teardown",
      hm::parse_watchdog_budget_us(
          g_getenv("HM_SHUTDOWN_WATCHDOG_SECONDS"),
          static_cast<gint64>(last->config.readers[0].operation_timeout / GST_USECOND)));
  last.reset();
  return true;
}

} // namespace hm::application::amd
