#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <functional>
#include <memory>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"

// The sinks of one instance of the one application on AMD where the configuration enables archives or a
// render sink. The application adds the element, links Program's pictures to its pad `sink` and, where a
// stitched archive is enabled, the stitched panorama to its pad `stitched_sink`, and from then on knows it
// by the pipeline's messages alone: it reads no member but through the seam's questions
// (deepstream_sinks.h).
//
// The bin is laid out as NVIDIA's is: `sink_bin` with its queue `sink_bin_queue` behind the pad `sink` and
// its tee `sink_bin_tee`, and for each Program archive (the Program archive, the 4K copy, the mobile copy)
// a branch `sink_sub_bin<N>` of a queue of one picture, `sink_sub_bin_queue<N>`, and the element its output
// reads, `sink_sub_bin_sink<N>` (program/ProgramHandoffSink.h); N is the sink's place in the configuration.
// The render sink's branch is laid out the same and is Program's preview (PreviewBranch.h, unit 28): its
// output is one more of the bin's, and its bin is the element the application knows the preview's
// `program` channel by, which whoever makes the sinks hands over. A sink that discards, enabled beside a
// render sink, is a branch whose sink drops Program's pictures and counts them. An instance whose one
// archive is the stitched one still takes Program's pictures and drops them, at a sink that discards in the
// first free place. The encoders and the window are not in the graph: each branch ends where an output of the AMD
// launcher's takes its pictures on a thread of its own.
//
// In a bin with a render sink no branch's sink waits for a picture when the pipeline changes its state
// (`async` off). Program's preview keeps the source's pace where the launch asks for normal speed, and so
// holds the whole graph to that pace: every other branch has then taken all that reached it. A pipeline that
// is asked for PAUSED, as the application's pause key asks, has arrived when every sink that waits for a
// picture has one, and at those branches the next picture stands behind the preview's: the pipeline would
// never arrive. A bin without a render sink keeps its sinks as GStreamer makes them.
//
// What is the bin's own, and why it is a class of its own:
//
// The outputs open at the run's first picture, not when the bin is made. An output needs the cameras'
// colorimetry and the first pair's time, which nothing knows before the cameras have been read. So the
// first Program picture opens the Program archives' outputs, on the thread that brings it, before it goes
// on; and the first panorama opens the stitched archive's. That output brings the element that takes the
// panorama, which the bin adds behind its pad `stitched_sink` then. The pad has no target until then, and
// the bin keeps the serialized events that come to it meanwhile: the stream's start, its caps and its
// segment, and the batch layer's own events of a stream's start, which GStreamer holds for no pad. The
// element is handed them in their order, ahead of the panorama. Its sinks are set not to preroll, because
// a sink that prerolls, added to a playing pipeline, takes the pipeline back to PAUSED.
//
// The end of a stream waits for the files. The element a branch ends in says its end as soon as the end
// reaches it, while its output is still encoding. The bin keeps that message back, finishes the output on
// a thread of its own, and hands the message on once the output is whole: so the bin's own end, and the
// pipeline's, come when every file is written. An output that is not whole is an error on the bus in the
// message's place. A branch's end goes on once: said again, while its output is finished or after, it is
// dropped.
//
// A pipeline that is taken down without an end must not wait: going down, the bin gives every output up
// that is not whole and drops what it kept back.
//
// A pair is out when every output has taken its picture. Each output says each picture it takes; the bin
// says a pair once the last output has.
//
// A pause of the process (RunPause.h) reaches each output. A desktop pauses a run by stopping its
// process, and an output runs a pipeline of its own with waits that a stopped process would run out: so
// every open output is paused behind the picture it has, and takes pictures again at the resume. An
// output that is being opened or finished when the pause comes is waited for first: it has deadlines of
// its own, and ends by itself. So is one whose stream ends while the outputs are asked: it answers that
// it has nothing to pause, and the pause is made once it is whole. While the process is paused no output
// is opened: the first Program picture, or the first panorama, waits at the bin until the resume, with no
// clock, or until the bin goes down. The pictures behind a paused output wait in its branch, and so does
// its stream's end: nothing there waits against a clock.
// docs/gpu-backend-one-application-plan.md, units 26, 27 and 28.
namespace hm::application::amd {

// One output once it is open: what takes one branch's pictures and makes its file of them.
class ArchiveOutput {
 public:
  virtual ~ArchiveOutput() = default;
  // The branch's stream has ended in order. Returns once the output is whole, which is when every picture
  // it took is in its file and the file is as it will stay, or with why it is not. Asked once, on a thread
  // of the bin's own; it takes as long as the output's own deadlines allow. Asked of a paused output where
  // the end came during the pause: such an output reads its end once it takes pictures again, and none
  // of its deadlines runs before that.
  virtual absl::Status Finish() = 0;
  // Gives the output up: a Finish that is waiting returns soon, and nothing more is written. Any thread, at
  // any time, more than once.
  virtual void Cancel() = 0;
  // The process is about to be stopped (`paused`), or goes on. Returns once the output is paused behind
  // the picture it had, with no wait of its own running against a clock, or once it takes pictures again.
  // True where it did; false where there was nothing to pause: the output has read its stream's end, and
  // has ended or is ending. Asked by the bin, on the thread that pauses or resumes the process. A pause is
  // not asked of an output whose end the bin has seen; a resume is asked of every output the pause paused,
  // one that is asked to finish meanwhile included.
  virtual absl::StatusOr<bool> SetPaused(bool paused) {
    (void)paused;
    return false;
  }
  // The stitched archive's output alone: the element that takes the panorama at its pad `sink`. The bin
  // adds it to itself and gives it the bin's pad `stitched_sink`. The output keeps a reference of its own.
  // Nothing for an output that reads an element the bin made.
  virtual GstElement* Element() {
    return nullptr;
  }
};

// Said by an output for each picture it has taken, counted from 0, with the picture's timestamp; on the
// output's own thread.
using ArchivePictureTaken = std::function<void(uint64_t sequence, GstClockTime timestamp)>;

// What a bin asks of whoever made it.
struct ArchiveSinksOutputs {
  // Opens the output of the Program archive, or of Program's preview, whose sink is at `place` in the
  // configuration. `handoff` is the element its branch ends in. Asked once, at the first Program picture,
  // on the thread that brings it; the outputs are asked in the order of their places, and the first that
  // cannot be opened ends all.
  std::function<
      absl::StatusOr<std::unique_ptr<ArchiveOutput>>(guint place, GstElement* handoff, ArchivePictureTaken taken)>
      open_program;
  // Opens the stitched archive's output, for a panorama of these caps. Asked once, at the first panorama,
  // on the thread that brings it.
  std::function<
      absl::StatusOr<std::unique_ptr<ArchiveOutput>>(guint place, const GstCaps* panorama, ArchivePictureTaken taken)>
      open_stitched;
  // A pair is out: every output has taken its picture. Its place in the run, counted from 0, and the
  // timestamp of the picture that made it whole. Said in order, one at a time.
  std::function<void(uint64_t sequence, GstClockTime timestamp)> pair_out;
  // The stream's end is out: every branch has ended and every output is whole. Said once, before the
  // bin's own end goes to the pipeline.
  std::function<void()> end_out;
  // How many serialized events a branch's element keeps for its output before it fails the branch. The
  // events of a stream's start wait there until the first picture opens the output.
  guint pending_events = 0;
  // The bin of the render sink's branch, by the name it has: the element the application knows the
  // preview's `program` channel by (PreviewChannel.h), a floating reference which the sinks' bin fills as
  // it fills any branch. Asked once, while the sinks are made, for a configuration that enables a render
  // sink; such a configuration is refused where this is not given or hands over nothing.
  std::function<GstElement*(guint place, const char* name)> preview_branch;
};

// Fills `bin` for the archives, the render sink and the sinks that discard which the configuration enables
// for source `index`, as create_sink_bin is asked to, and writes each archive's `sync` into its encoder's
// settings as NVIDIA's builder does. A sink behind the demux (`link-to-demux`) is not this bin's. The render
// sink's `sync` is not read: its branch never keeps the pipeline's clock, because Program's preview keeps
// the run's pace itself where the launch asks for normal speed (PreviewBranch.h).
//
// Refused by name, with nothing made and `bin` as it was: a source with no archive and no render sink, a
// sink of any other type than these, a sink that discards where no render sink is enabled, a second
// stitched archive, and a second render sink. Missing arguments, and outputs that cannot open what the
// configuration enables, are invalid arguments.
absl::Status MakeArchiveSinks(
    guint count,
    NvDsSinkSubBinConfig* configs,
    NvDsSinkBin* bin,
    guint index,
    ArchiveSinksOutputs outputs);

// Whether the sinks of `bin` take the stitched canvas beside Program: whether their element has the pad
// `stitched_sink`. No for a bin that was never made.
bool ArchiveSinksTakeStitchedCanvas(const NvDsSinkBin* bin);

// A pause of the process (`paused`) or its resume, for the element MakeArchiveSinks made (the record's
// `bin`): what the comment above says of a pause. True where a pause is made, and a resume is owed: also
// with no output open yet, since none may open before the resume. False for an element that is none of
// these sinks, or that has gone down: nothing to pause. An output that cannot be paused or resumed has
// failed the run: the status is its, an error of the bin says it once, and a pause is undone for the
// other outputs.
absl::StatusOr<bool> PauseArchiveSinks(GstElement* sinks, bool paused);

} // namespace hm::application::amd
