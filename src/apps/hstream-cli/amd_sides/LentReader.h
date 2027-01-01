#pragma once

#include <mutex>
#include <optional>
#include <utility>

#include "hstream/src/libs/program/VaStereoSourceElement.h"

// The reader that is lent from one stereo source to the source that follows it.
//
// A stereo source's element plays once (program/VaStereoSourceElement.h), and the application replaces it
// where it replaces its sources: at a seek (SeekSteps.h), and where it makes a pipeline again inside one
// preparation pass (a calibration's restart, the seek that rebuilds the whole graph). The element that
// follows opens the same cameras. Opening them (every chapter's header, two decoders) was about a sixth of
// the time a seek's source took to stand at its place on the reference recording, the reader's seek being
// the rest. So the thread that ends leaves its reader with its element, and the sources' side carries it
// to the next element it makes: through here.
//
// One slot, the process's: an AMD stage has one pipeline and one pair of cameras, and the reader has to
// outlive the record the sources' side keeps of a bin, which a pipeline's release erases. What is put in
// stays until it is taken, replaced or let go:
//   - put where sources are released whose element's thread left a reader: a seek's step 4, and a
//     pipeline's release; and by the thread that makes a launch's reader ahead of its first source
//     (ReaderAhead.h, unit 24c), which puts a reader that stands at that source's start;
//   - taken where the next sources are made, a seek's step 5 or the next pipeline's making, and given to
//     the new element, whose thread uses it or destroys it (VaStereoSourceElement::GiveReader): it uses it
//     where the cameras, the settings and every chapter's file are what the reader was made from. A
//     reader that is still being made ahead is waited for there first;
//   - ended where the application releases what model preparation kept (ReleasePreparedModels), which it
//     does once a pipeline has its models and when a preparation pass ends, however it ends: so no reader
//     is held past a launch's end, and none crosses from one pass to the next (EndLentReader). A making
//     ahead that still stands is stopped there first;
//   - ended at the process's end, in a process that has begun a reader ahead, by that making's object
//     (ReaderAhead.cpp): a reader left here as it is would keep its cameras' streaming threads while the
//     process's libraries go.
//
// The slot's lock is its own and is held for the exchange alone. A reader ends with two decoders going
// down: whatever leaves the slot without being handed on is destroyed by the caller's thread with no lock
// of the slot's held, and the slot calls nothing while it holds its lock. So a destructor may ask the
// slot, and a caller may hold a lock of its own across a call only if it would also hold it across a
// reader's end; the sources' side holds none.
// docs/gpu-backend-one-application-plan.md, unit 29d.
namespace hm::application::amd {

// The slot, of anything that is moved: its test needs no reader, which only a device makes.
template <typename Lent>
class LentSlot {
 public:
  // Puts `lent` in the slot. What stood there ends here, on this thread, with the lock not held.
  void Put(Lent lent) {
    std::optional<Lent> before;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      before = std::move(held_);
      held_.emplace(std::move(lent));
    }
  }
  // What stands in the slot, which is empty from then on; nothing where it was empty.
  std::optional<Lent> Take() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::optional<Lent> taken = std::move(held_);
    held_.reset();
    return taken;
  }
  // Empties the slot: what stood there ends here, on this thread, with the lock not held. True where
  // something did.
  bool LetGo() {
    std::optional<Lent> before;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      before = std::move(held_);
      held_.reset();
    }
    return before.has_value();
  }
  // Whether something stands in the slot now.
  bool Holds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return held_.has_value();
  }

 private:
  mutable std::mutex mutex_;
  std::optional<Lent> held_;
};

// The process's slot of a lent reader.
LentSlot<hm::program::VaStereoLentReader>& LentReaderOfTheProcess();

// Takes the reader the thread of `element` left, if it left one, and puts it in the process's slot. True
// where it did. Nothing for an element that is at work, that left none, or that is no stereo source: what
// stands in the slot then stays.
bool LendReaderOf(GstElement* element);

// Gives `element`, which has not started, the reader in the process's slot, if one stands there. True
// where the element took it. A reader the element does not take (an element that is no stereo source)
// ends here. A reader that is being made ahead (ReaderAhead.h) is waited for first, up to one operation's
// time of the element's own; past that it is stopped and ended, and nothing of it is given.
bool GiveLentReaderTo(GstElement* element);

// Ends the reader in the process's slot, if one stands there, on the caller's thread. True where one did.
// A reader that is being made ahead (ReaderAhead.h) is stopped first and its thread waited for.
// Two decoders go down with it. Before a reader was lent they went down inside the stop of their pipeline,
// which the application bounds with its teardown's watchdog (common/ShutdownWatchdog.h); this end is
// bounded the same way, by one operation's time of the reader's own (`runtime.amd.operation_timeout_ms`)
// unless HM_SHUTDOWN_WATCHDOG_SECONDS gives another time or, with zero, none.
bool EndLentReader();

} // namespace hm::application::amd
