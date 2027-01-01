#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/program/VaStereoSourceBin.h"

namespace hm::program {

// What a stereo source that drives itself is made from. Every value is the caller's: no device, queue,
// deadline or format is chosen here.
struct VaStereoSourceSettings {
  struct Camera {
    // The camera's chapters, in order.
    std::vector<std::filesystem::path> chapters;
    // The correction after each chapter's own display matrix.
    media::FrameFlip correction;
    gpu::VaVideoCodec codec;
    // The size the camera is displayed at, which is what the stitcher was calibrated for.
    int display_width, display_height;
    // The camera's own frame rate, as the chapters' headers give it. A reader that finds another is
    // refused: the offsets a start is given were made for this one.
    int fps_n, fps_d;
  };
  std::array<Camera, 2> cameras;
  // The HIP device, whose render node decodes.
  unsigned gpu_id;
  // What the decoders hand the converters: P010 for a ten-bit stitch, NV12 for an eight-bit one.
  GstVideoFormat decoded_format;
  // Pairs waiting in front of the converters, and each converter's buffers.
  unsigned queued_pairs;
  // The decoders' own pools.
  unsigned reader_pool_frames;
  GstClockTime operation_timeout, cancellation_poll;
  // How many of the pairs this source delivered have left the graph behind it, as its owner counts them
  // where the graph ends. A source that is given this queues its end only once the number has reached
  // the pairs it took, and fails where that takes longer than `operation_timeout`. One that is not
  // queues its end behind its last pair at once. Asked on the source's thread.
  std::function<uint64_t()> pairs_out;
  // The clock that wait is measured on, in nanoseconds: the owner's, which stands while the owner has
  // said that nothing can come out (its graph is paused, a stage is in a phase of its own, the process is
  // about to be stopped), so that such a time is no part of `operation_timeout`. A source that is given
  // none measures on the steady clock. Asked on the source's thread.
  std::function<GstClockTime()> wait_clock;
  gst::ReadAhead read_ahead{};
};

// The first pair a source delivers: its time in the synchronized recording, and each camera's video as the
// decoder gives it (the size and format it decodes to and its colorimetry), at the rate of the pairs, which
// is the slower camera's.
struct VaStereoFirstPair {
  GstClockTime time;
  std::array<GstVideoInfo, 2> cameras;
};

// How far a source that was given a number of pairs is.
enum class VaStereoPairLimit {
  // No number was given.
  kNone,
  // The last of the pairs has not been taken yet.
  kPending,
  // Every pair has been taken by the converters' queues, and no further pair is read.
  kDelivered,
};

// One chapter's file as a stat of its path shows it: the five things a reader holds a chapter to where it
// opens it (gpu/vaapi/VaVideoPlaylist.cpp): the device and the inode, the size, and the times of its last
// modification and of its last change.
struct VaStereoChapterIdentity {
  uint64_t device = 0, inode = 0;
  int64_t size = 0;
  int64_t modified_s = 0, modified_ns = 0, changed_s = 0, changed_ns = 0;
};
bool operator==(const VaStereoChapterIdentity& a, const VaStereoChapterIdentity& b);
inline bool operator!=(const VaStereoChapterIdentity& a, const VaStereoChapterIdentity& b) {
  return !(a == b);
}
// Both cameras' chapters, each camera's in its chapters' order.
using VaStereoChapterIdentities = std::array<std::vector<VaStereoChapterIdentity>, 2>;

// Every chapter as its file is now, by one stat a chapter and no open. Nothing where a chapter cannot be
// asked.
std::optional<VaStereoChapterIdentities> ReadVaStereoChapters(
    const std::array<std::vector<std::filesystem::path>, 2>& chapters);
// Whether every chapter's file is now what `seen` has it as: as many chapters a camera, each with the
// same five things. One stat a chapter at most, none behind the first that differs, and no open. A chapter
// that cannot be asked is not what it was, and neither is any chapter where `seen` has none.
bool VaStereoChaptersAre(
    const std::array<std::vector<std::filesystem::path>, 2>& chapters,
    const VaStereoChapterIdentities& seen);

// A reader that goes from one stereo source to the source that follows it, or that was made ahead of a
// source: both cameras as they were opened (their chapters' headers read, their decoders made, a chapter
// open each), with what they were opened from. A reader that a source left is placed anew before it is
// read; one that was made ahead stands where it was put (`placed`).
struct VaStereoLentReader {
  std::unique_ptr<gpu::VaStereoVideo> reader;
  // What the reader was made from; every value nought where there is no reader.
  gpu::VaStereoVideoConfig config{};
  // Every chapter's file as it was just before the reader was made. The reader keeps what it read of each
  // chapter then, and holds a chapter to it only where it opens that chapter: at the place it is put, and
  // where its reading crosses into the chapter. So a source that is given the reader asks first whether
  // every chapter is still this, and makes its own where one is not, which reads each chapter as it is.
  // Empty where there is no reader.
  VaStereoChapterIdentities chapters{};
  // Where the reader stands, unread: the time it was placed at (VaStereoVideo::Seek) by whoever made it
  // ahead of a source, with nothing read of it since. A placing leaves a reader in a state that depends on
  // the time alone, so a source whose own start is that time does not place the reader again. No value for
  // a reader that was never placed and for one a source's thread has had: such a reader is placed by the
  // source that takes it.
  std::optional<GstClockTime> placed;
};

// The render node of the HIP device `gpu_id`, as a reader's owners name it. An error, in a source's own
// words, where HIP has no such device.
absl::StatusOr<std::filesystem::path> VaStereoRenderNode(unsigned gpu_id);

// The reader a source made from `settings` makes, on its device's render node and with its cameras'
// offsets in frames: each camera's chapters and its decoder's settings. A source's thread makes its reader
// from this and uses a reader it was given only where that reader was made from the same, value for value;
// whoever makes a reader ahead of a source makes it from this.
gpu::VaStereoVideoConfig VaStereoReaderConfig(
    const VaStereoSourceSettings& settings,
    const std::filesystem::path& render_node,
    const std::array<double, 2>& frame_offsets);

// Opens the cameras of `config` as a source's thread opens them: every chapter's file as it is now (one
// stat each), then the reader, which reads every chapter's header and makes its decoders. `stopped` is
// asked while the headers are read. The reader is unplaced.
absl::StatusOr<VaStereoLentReader> OpenVaStereoReader(
    const gpu::VaStereoVideoConfig& config,
    const std::function<bool()>& stopped);

// Whether each camera of `reader` plays at the rate `settings` names for it: the offsets a start is given
// were made for that rate. The error is a source's own for a camera that plays at another.
absl::Status VaStereoRatesAre(const gpu::VaStereoVideo& reader, const VaStereoSourceSettings& settings);

// A stereo source for a pipeline that drives its elements: one element, a bin over VaStereoSourceBin,
// that reads its two cameras on a thread of its own from the moment it is started. VaStereoGraphSource
// is the same chain for an owner that reads the cameras itself.
//
// The element's pad `src` carries the lossless batch of two packed surfaces. A thread of the element owns
// the reader while it is at work, as VaStereoVideo asks: it makes the reader, or takes the one the element
// was given, positions it, unless a given reader stands at the element's start already, unread
// (VaStereoLentReader::placed), and hands the chain one pair after another for as long as the chain has room.
// It starts when the element goes from READY to PAUSED, where the chain's own elements start, and is
// interrupted and joined when the element goes back to READY. An element plays once: the chain's inputs
// are fresh only once.
//
// The reader outlives the element where it can. Opening the cameras (every chapter's header, two decoders)
// was about a sixth of the time a new source took to stand at its place on the reference recording, the
// reader's seek being the rest, and a pipeline that replaces its source, at a seek or when it is made
// again, opens the same cameras. So a thread that ends in order, or by its owner's interruption,
// leaves its reader with the element, whole and at worst unplaced, for the owner to take (TakeReader) and
// to give to the source that follows (GiveReader). A thread that failed, with its reader or with its
// chain, destroys the reader before it ends: such a reader is retired or was never placed. A reader that
// nobody takes ends with the element. One user at a time: the thread that left a reader has ended, and
// the thread that is given one has not started.
//
// A reader that was given has one owner at a time too. The element holds it until its thread takes it, which
// a thread that starts does once it has the device; until then whoever gave it can take it back
// (TakeGivenReader), as for an element that is never started. The thread's taking and the taking back are
// under the element's one lock: whoever takes first has the reader, and the other finds none.
//
// The stream ends in one of three ways. At the recording's end the source ends it. A source that was
// given a number of pairs takes that many and then waits: it queues no end, and its owner finishes it.
// Finish() ends the stream behind the pairs already taken; an end-of-stream event sent to the element
// does the same and is not handed to the chain's inputs, which would drop the pairs still queued in
// front of them. A source that failed or was interrupted has no end of its own, and there the event is
// handed on.
//
// An end that is queued behind the last pair can still pass that pair's picture further on. The mux
// tells of each camera's end with an event of its own, an element that works on a frame on a thread of
// its own (the stitcher) hands that event on while it still holds frames, and the batch demux ends the
// camera's pad when the event arrives: a picture that comes after it is refused. So a source whose
// owner counts the pictures that leave the graph (`pairs_out`) keeps its cameras open until every pair
// it took is out, and queues the end then, whichever of the three ways the stream ends.
//
// A stream has a pair before its end. A source that is finished before it has handed a pair on, by
// Finish() or by an end-of-stream event, hands its first pair on and ends the stream behind it, whether
// it is held or not: the chain's mux sends the stream's end from a task that an input's first pair
// starts, and the stages a graph puts behind a source start their own work with a first picture, so an
// end with nothing before it reaches no sink in order.
//
// A failure of the reader or of the chain is posted as an error message of the element, once. An
// interruption is none. A source that finds no pair at its first look, because it was put at the
// recording's end or behind its last pair, has nothing to play and fails so: "The requested start has no
// complete stereo frame", the words the AMD launcher refuses that start with. It queues no end: the
// chain's mux sends the stream's end from a task that an input's first pair starts, and the end of a
// source that handed no pair on would not leave the element.
//
// A source can be held between two pairs: Hold(). A held source reads no pair and hands the chain none;
// what it handed on before stays in the graph behind it. It is how its owner makes a run quiet before
// the process is stopped: a reader that is stopped in the middle of a read would find its deadline run
// out when the process goes on.
//
// Position(), BoundPairs() and the settings are taken before the element starts. The questions, Hold()
// and Finish() may be asked from any thread at any time. Interrupt() takes no lock that a thread of the
// pipeline holds while it posts a message, and never waits.
class VaStereoSourceElement {
 public:
  // A new element, floating: the bin it is added to owns it. Nothing is read and no device is opened.
  static absl::StatusOr<GstElement*> Create(const VaStereoSourceSettings& settings);
  static bool Is(GstElement* element);
  // What the element was made from, borrowed: it does not change and lives as long as the element. Nothing
  // for an element that is no stereo source.
  static const VaStereoSourceSettings* Settings(GstElement* element);

  // The chain's mux, borrowed: it lives as long as the element.
  static GstElement* Mux(GstElement* element);

  // Where the cameras begin: a time in the synchronized recording, and each camera's offset in frames.
  static absl::Status Position(GstElement* element, GstClockTime start, const std::array<double, 2>& frame_offsets);
  // The pairs the source delivers, counted from its first. Zero is refused.
  static absl::Status BoundPairs(GstElement* element, uint64_t pairs);
  // The state of that number, and in `pairs` the number, which is zero where none was given.
  static VaStereoPairLimit Limit(GstElement* element, uint64_t* pairs = nullptr);

  // Ends the stream behind the pairs taken, and waits up to `wait` for the thread to have queued the
  // end, which a source with `pairs_out` does once those pairs are out. Nothing for a source that never
  // started, and nothing more for one that has ended.
  static void Finish(GstElement* element, GstClockTime wait);
  // Wakes every wait of the thread and of its reader. The source then delivers nothing more and queues
  // no end.
  static void Interrupt(GstElement* element);
  // Holds the source between two pairs (`held`), or lets it go on. Hold(true) returns once the thread
  // stands: in the hold, behind the last pair of a bounded source, past its last pair, or not at work at
  // all; that is at most the read of one pair later. False where `wait` passes first: the source is
  // held from then on all the same. A held source takes Finish() and Interrupt() as any other: one that
  // is finished goes on to wait for its last pairs. A source held before it starts opens its cameras and
  // takes its position when it starts, and stands before its first pair: its start still reads, so an
  // owner whose process is to be stopped starts no source in between.
  // True at once for an element that is no stereo source.
  static bool Hold(GstElement* element, bool held, GstClockTime wait);
  // Whether the owner holds the source now: the last word Hold() was given. For an owner that has more
  // than one reason to hold, and for its test.
  static bool Held(GstElement* element);

  // The first pair. It is known from the moment the source has looked at it, which is before it hands
  // it to the chain: no picture leaves the source before this answers. That moment is on the source's
  // own thread, after the element has started; nothing before it.
  static std::optional<VaStereoFirstPair> FirstPair(GstElement* element);
  // Its time, in the synchronized recording. A later pair's time is this and its buffer's timestamp.
  static std::optional<GstClockTime> FirstPairTime(GstElement* element);
  // How many pairs have been taken.
  static uint64_t Pairs(GstElement* element);

  // The reader the element's thread left when it ended in order or by an interruption, once. Nothing while
  // the thread is at work; for an element whose thread made no reader, failed, or never ran; for one whose
  // reader was taken; and for an element that is no stereo source. Any thread.
  static std::optional<VaStereoLentReader> TakeReader(GstElement* element);
  // Gives the element a reader to use in the place of one of its own, before it starts. Its thread uses
  // the reader where the reader's cameras and settings are the element's own (the chapters, the frame
  // offsets, each decoder's settings), every chapter's file is what it was when the reader was made
  // (VaStereoLentReader::chapters) and the reader takes the element's place, and then only places it; a
  // reader that stands at the element's start already, unread (VaStereoLentReader::placed), is not placed
  // again.
  // Otherwise (a reader of another source; one of whose chapters has changed since, wherever in the
  // recording that chapter lies; one that cannot be placed) the thread destroys the given reader first and
  // makes its own, so that the device never holds two readers' decoders, and the element says and does
  // what it would have with no reader given. An element that is dropped before it starts destroys what it
  // was given. Returns what was not taken: `lent` itself for an element that has started and for one that
  // is no stereo source, nothing otherwise.
  // `taken`, where one is given, is the giver's word for the moment the reader is the thread's: the element's
  // thread says it once, where it takes the reader for its own, with no lock of the element held. It is
  // never said where the reader is taken back (TakeGivenReader), where a later giving takes its place, and
  // where it ends with the element; nor for a reader that came back from here.
  static std::optional<VaStereoLentReader> GiveReader(
      GstElement* element,
      VaStereoLentReader lent,
      std::function<void()> taken = {});
  // What the element holds from GiveReader, back, once: for an element that has not started, and for one
  // whose thread has ended without taking it. Nothing while the element's thread is at work: what the
  // element was given is that thread's, taken or about to be. Nothing where nothing was given, where it was
  // taken before, by the thread or by this, and for an element that is no stereo source. The word that came
  // with the reader is then never said. Under the lock the thread's own taking is under. Any thread.
  static std::optional<VaStereoLentReader> TakeGivenReader(GstElement* element);
  // What the reader that the element holds from GiveReader was made from. The element holds it until its
  // thread takes it, which a thread that starts does once it has the device, or until the element goes.
  // Nothing for an element that holds none, and for one that is no stereo source. It is how an owner's
  // test tells that an element was given a reader, and which.
  static std::optional<gpu::VaStereoVideoConfig> GivenReaderConfig(GstElement* element);
  // Where the reader the element holds from GiveReader stands (VaStereoLentReader::placed). Nothing for an
  // element that holds none, for a reader that has no place, and for an element that is no stereo source.
  static std::optional<GstClockTime> GivenReaderPlace(GstElement* element);
  // Whether the element's thread plays from a reader it was given. False until the thread has placed that
  // reader, or has found it standing at its start, and where it made its own.
  static bool UsedGivenReader(GstElement* element);
  // Whether the element's thread plays from a given reader that it did not place: the reader stood at the
  // element's own start, unread. False until the thread has taken that reader, where it placed the reader
  // it was given, and where it made its own.
  static bool UsedGivenReaderWhereItStood(GstElement* element);
};

} // namespace hm::program
