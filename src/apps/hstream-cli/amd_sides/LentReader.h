#pragma once

#include <functional>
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
//   - ended at the process's end, in a process that has begun a reader ahead or given one to a source, by
//     the process's object (ReaderAhead.cpp): a reader left here as it is would keep its cameras' streaming
//     threads while the process's libraries go.
//
// A reader that was given is the source's, and a source that never starts never takes it. Every end of a
// reader is an owner's that runs, under the watchdog a reader's teardown has, so what was given and not
// taken comes back (GivenNote, below):
//   - where sources are released whose element never took what it was given (a stage's cleanup of a
//     pipeline that was made and never played; a seek's new source, or a graph made again, that never
//     started): back into the slot, which the pass's release then ends, or the next making takes;
//   - at the process's end, from an element whose sources nobody released: a pipeline's making that failed
//     behind its sources ends the launch with nothing that destroys that pipeline, and the process's
//     object then takes the reader back and ends it, between the making's end and the slot's.
// The element's own end of a reader it still holds (its finalize, under no watchdog) is left as the last
// resort, and no launch of the application comes to it: the sources' side holds a reference of every
// element it made until it has released that element's sources, and the release takes the reader back
// first. What still comes to it is an element whose sources are made again with no release between, which
// the side lets go where the next is made, and no launch makes sources so: each making follows a release
// or is its pipeline's first, and a making that fails ends the launch.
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

// Who a lent thing was given to, of anything that is moved: its test needs no reader and no element.
//
// One note, the process's: the one a thing was last given to. Nothing of that one is held here. It is known
// by a name, which is compared and never followed, and by the one question the giver lets the note ask it
// (`Back`), made over a weak reference: the thing back, which that one answers under its own lock, where it
// still is and has not taken the thing for its own. The note is dropped where the one it names says that
// it took the thing, or gave it back (Drop); where the thing is asked back through the note (TakeBack); and
// where another giving is noted. A note says nothing of whether the one it names still is: only the asking
// does, and a note whose holder is gone is dropped by the asking, with nothing touched.
//
// The note's lock is its own and is held for the exchange alone: the question is asked, and what a dropped
// note held ends, with no lock of the note's held. The one that is named says its word (Drop) with no lock
// of its own held. So nothing is called out of a holder under the holder's lock, and nothing into a holder
// under the note's. The asking can let the holder's last reference go: whoever asks does so where a
// holder's end is bounded (the watchdog a reader's teardown has).
template <typename Lent>
class GivenNote {
 public:
  // The thing back from the one it was given to: where that one still is and has not taken the thing for
  // its own. Nothing otherwise.
  using Back = std::function<std::optional<Lent>()>;

  // Notes that a thing was given to the one named `holder`, in the place of whatever was noted before.
  void Note(const void* holder, Back back) {
    Back before;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      before = std::move(back_);
      holder_ = holder;
      back_ = std::move(back);
    }
  }
  // Drops the note where it names `holder`: that one took the thing for its own, or gave it back. True
  // where it did; a note of another is left.
  bool Drop(const void* holder) {
    Back dropped;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!holder_ || holder_ != holder)
        return false;
      dropped = std::move(back_);
      holder_ = nullptr;
      back_ = nullptr;
    }
    return true;
  }
  // The thing back from the one the note names, and the note dropped. Nothing where no giving is noted,
  // where that one is gone, and where it has taken the thing for its own: it is then not asked again.
  std::optional<Lent> TakeBack() {
    Back asked;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!holder_)
        return std::nullopt;
      asked = std::move(back_);
      holder_ = nullptr;
      back_ = nullptr;
    }
    return asked ? asked() : std::nullopt;
  }
  // Whether a note stands: a giving was noted and has neither been dropped nor asked back. Nothing is
  // asked of the one it names.
  bool Noted() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return holder_ != nullptr;
  }

 private:
  mutable std::mutex mutex_;
  const void* holder_ = nullptr;
  Back back_;
};

// The process's slot of a lent reader.
LentSlot<hm::program::VaStereoLentReader>& LentReaderOfTheProcess();

// The process's note of the element its reader was last given to (GiveLentReaderTo): the element by a weak
// reference of GLib's, which names nothing once the element goes.
GivenNote<hm::program::VaStereoLentReader>& GivenReaderOfTheProcess();

// Takes the reader the thread of `element` left, if it left one, and puts it in the process's slot; and
// for an element whose thread is not at work and never took what the element was given (an element that
// never started), takes that reader back and puts it there, and drops the process's note of the giving.
// True where a reader was put. Nothing for an element that is at work, that holds none, or that is no
// stereo source: what stands in the slot then stays.
bool LendReaderOf(GstElement* element);

// Gives `element`, which has not started, the reader in the process's slot, if one stands there. True
// where the element took it. A reader the element does not take (an element that is no stereo source)
// ends here. A reader that is being made ahead (ReaderAhead.h) is waited for first, up to one operation's
// time of the element's own; past that it is stopped and waited for, and the slot holds what it had put
// there, if it ended by itself in between, or nothing.
// Every giving is noted here and nowhere else (GivenReaderOfTheProcess), a seek's new source's and a first
// source's alike, and the element is given the word that drops the note where its thread takes the reader.
// One note names one source: what the source of an earlier note still holds comes back first, and is what
// is given where the slot holds nothing (a source made over one whose sources nobody released); where the
// slot holds a reader too, the one that came back ends here, under the watchdog a reader's teardown has.
// From the first giving on the process's end ends what stands of a reader (ReaderEndsWithTheProcess,
// ReaderAhead.h), under a watchdog of one operation's time of the reader that was given.
bool GiveLentReaderTo(GstElement* element);

// Ends the reader in the process's slot, if one stands there, on the caller's thread. True where one did.
// A reader that is being made ahead (ReaderAhead.h) is stopped first and its thread waited for.
// Two decoders go down with it. Before a reader was lent they went down inside the stop of their pipeline,
// which the application bounds with its teardown's watchdog (common/ShutdownWatchdog.h); this end is
// bounded the same way, by one operation's time of the reader's own (`runtime.amd.operation_timeout_ms`)
// unless HM_SHUTDOWN_WATCHDOG_SECONDS gives another time or, with zero, none.
bool EndLentReader();

} // namespace hm::application::amd
