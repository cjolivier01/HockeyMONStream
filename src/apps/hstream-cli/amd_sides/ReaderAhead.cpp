// The recording's reader, made ahead of the source that takes it (ReaderAhead.h): the process's own making.
// What a reader is begun from, and what opens it, is the sources' side's (Sources.cpp).
// docs/gpu-backend-one-application-plan.md, unit 24c.
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"

#include <gst/gst.h>

#include "hstream/src/libs/common/ShutdownWatchdog.h"
#include "hstream/src/libs/common/pipeline_utils.h"

namespace hm::application::amd {
namespace {
// How long one operation of the reader that was begun or given last may take, in microseconds: the budget
// of its teardown's watchdog, as a lent reader's is (EndLentReader). Nought until a making was begun or a
// reader given.
std::atomic<gint64> operation_us{0};

// Whether the process has begun a making. Until then nothing asks the process's object anything, so that
// the object is made where the first making begins (ReaderAheadOfTheProcess).
std::atomic<bool> begun{false};

// The watchdog's budget for the end of a making: HM_SHUTDOWN_WATCHDOG_SECONDS, or one operation's time.
gint64 Budget() {
  return hm::parse_watchdog_budget_us(g_getenv("HM_SHUTDOWN_WATCHDOG_SECONDS"), operation_us.load());
}

// The process's making and its end. An exit that finds a making standing ends it, as any end does, and
// waits for its thread; it takes back the reader that was given to a source which never took it, and ends
// it; and it ends the reader that stands in the process's slot, the making's or a source's: in that order
// (EndWhatStands). No thread of a making or of a reader is then left in a camera's library while the
// process's statics and libraries go: a reader that is left as it is keeps its cameras' streaming threads,
// and one that was being placed is decoding, in a driver that the process's end takes down under it. An end
// that does not come would keep the process from ending, with nothing left to say so: the watchdog says
// where the thread stands and ends the process, as it does for a lent reader's end. Where nothing stands,
// which is the end of every launch that went on, nothing is done.
struct OfTheProcess {
  Ahead<hm::program::VaStereoLentReader> ahead{&LentReaderOfTheProcess()};
  ~OfTheProcess() {
    EndWhatStands(
        ahead, GivenReaderOfTheProcess(), LentReaderOfTheProcess(), "The cameras' reader at the process's end", Budget);
  }
};

OfTheProcess& Own() {
  // A function's static, with a destructor. It is made here, by the first call, which in a launch is the
  // first making's begin (BeginWork) or, in a launch that begins none, the first giving of a reader to a
  // source (ReaderEndsWithTheProcess): behind the plugins a reader needs, which the plan of that making
  // required (PlanReader) and which a reader that is given was made with. What those registered for the
  // process's end is therefore run behind this object's end, when the making's thread has been waited for
  // and no reader is left.
  static OfTheProcess own;
  return own;
}
} // namespace

Ahead<hm::program::VaStereoLentReader>& ReaderAheadOfTheProcess() {
  OfTheProcess& own = Own();
  begun.store(true);
  return own.ahead;
}

void ReaderEndsWithTheProcess(uint64_t operation_timeout) {
  operation_us.store(static_cast<gint64>(operation_timeout / GST_USECOND));
  Own();
}

bool AwaitReaderAhead(uint64_t bound) {
  if (!begun.load())
    return true;
  auto& ahead = ReaderAheadOfTheProcess();
  if (!ahead.Standing())
    return true;
  // Past the bound the making is stopped and waited for, and ends what it had made: a decoder that does
  // not go down then would keep the launch at its first sources, with nothing to say so. The watchdog a
  // reader's teardown has stands over the wait and that end together: the bound, and one teardown's time.
  const gint64 teardown = Budget();
  hm::ShutdownWatchdog watchdog(
      "The wait for the cameras' reader", teardown > 0 ? static_cast<gint64>(bound / GST_USECOND) + teardown : 0);
  return ahead.Await(std::chrono::nanoseconds(bound));
}

void EndReaderAhead() {
  if (!begun.load())
    return;
  auto& ahead = ReaderAheadOfTheProcess();
  if (!ahead.Standing())
    return;
  // A making that does not end would keep the launch from ending, with nothing left to say so: the
  // watchdog says where the thread stands and ends the process, as it does for a lent reader's end.
  hm::ShutdownWatchdog watchdog("The cameras' reader teardown", Budget());
  ahead.End();
}

namespace ahead {
namespace {
// What the start-up kept of the launch's line. Written by the start-up on the main thread, before anything
// of the launch reads it.
std::mutex kept_mutex;
std::optional<Plays> kept_plays;
} // namespace

void KeepPlays(std::optional<Plays> plays) {
  std::lock_guard<std::mutex> lock(kept_mutex);
  kept_plays = std::move(plays);
}

std::optional<Plays> KeptPlays() {
  std::lock_guard<std::mutex> lock(kept_mutex);
  return kept_plays;
}

bool BeginWork(Ahead<hm::program::VaStereoLentReader>::Work work, uint64_t operation_timeout) {
  operation_us.store(static_cast<gint64>(operation_timeout / GST_USECOND));
  // GLib makes every thread of its shared pools on one helper thread, which it starts where the process
  // first makes such a pool, and a thread has the signal mask of the thread that made it. GStreamer's
  // streaming threads are such a pool's. The making's thread takes no signal (Ahead::Begin), and in a
  // launch it is the first to start a streaming thread: the helper would be started there, and every
  // streaming thread of the launch, the application's own among them, would take no signal for the rest
  // of the run. So a shared pool is made and let go here first, by the thread that begins the making and
  // with the mask it has, which is where a launch started the helper before: the streaming threads keep
  // the mask they had, and the making's own thread alone takes no signal.
  static std::once_flag helper;
  std::call_once(helper, [] {
    if (GThreadPool* const pool = g_thread_pool_new([](gpointer, gpointer) {}, nullptr, 1, FALSE, nullptr))
      g_thread_pool_free(pool, TRUE, FALSE);
  });
  return ReaderAheadOfTheProcess().Begin(std::move(work));
}

} // namespace ahead
} // namespace hm::application::amd
