// The reader that is lent from one stereo source to the source that follows it (LentReader.h).
// docs/gpu-backend-one-application-plan.md, unit 29d.
#include "src/apps/hstream-cli/amd_sides/LentReader.h"

#include <gst/gst.h>

#include "hstream/src/libs/common/ShutdownWatchdog.h"
#include "hstream/src/libs/common/pipeline_utils.h"

namespace hm::application::amd {

LentSlot<hm::program::VaStereoLentReader>& LentReaderOfTheProcess() {
  // Never destroyed: a reader that stood here at the process's end would end with GStreamer already gone.
  // The application lets the slot go where a preparation pass ends.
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
  auto lent = LentReaderOfTheProcess().Take();
  if (!lent)
    return false;
  // What comes back was not taken, and ends here with no lock held.
  return !hm::program::VaStereoSourceElement::GiveReader(element, std::move(*lent));
}

bool EndLentReader() {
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
