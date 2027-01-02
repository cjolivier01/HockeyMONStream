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
// No sink of the bin waits for a picture when the pipeline changes its state (`async` off), in any bin: the
// sink a Program archive's or the preview's output reads from, a sink that drops Program's pictures, and
// every sink of the element the stitched archive's output brings (below). NVIDIA's file sinks are made so
// (deepstream_sink_bin.cpp). A pipeline that is asked for PAUSED has arrived when every sink that waits for
// a picture has one, and three things keep a picture from a sink for longer than the asker waits. Beside
// Program's preview, which keeps the source's pace where the launch asks for normal speed and so holds the
// whole graph to it, the next picture of every other branch stands behind the preview's. At the start, the
// first picture comes behind the sources' start and its own way through the graph, and the application, on a
// device that is no integrated one, starts its main loop only when its pipeline has arrived in PAUSED: with a
// sink that waited it read no command until then, and an interrupt there was the preroll's. And while a page of the
// scoreboard's selector is open the picture stands in the cropper for as long as the operator takes. At a
// first picture's page into archives alone the application then had no main loop: a Stop was not read, and
// a Save the selector refused, which ended the cropper's work then, ended the launch as a start that failed. At
// a page on request a pause of the process, which first asks the pipeline for PAUSED where the scoreboard's
// layout is asked for, did not arrive, and the run that the page's answer set going again stayed paused.
// So a pipeline of this bin, asked for PAUSED, has arrived in the call with no picture; a picture that
// comes while it waits there stands at its sink until the pipeline plays, as at any sink of GStreamer's.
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
// message's place. A branch's end said again is dropped while its output is finished (the message kept
// back stands for it) and while its first end is on its way behind the run's own; once that first end
// has gone on, it goes on to the bin. A sink at its end says so again when a paused pipeline plays, and
// GStreamer's bin, which lets go of every end it kept on its way to PAUSED, needs each again before it
// says its own: the pause key and the key that ends it, between two ends, would leave a run without its end.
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
//
// A seek (RunSeek.h, unit 29) reaches a bin with a render sink: the application seeks in a run that writes
// nothing, so in no bin with an archive. Before the graph is flushed Program's preview begins the seek,
// which retires its work on the old place. Once the flush is over every branch counts its pictures from
// nought again: the preview's output does, a branch that discards is counted by the bin, and the pairs
// that are out are then the new run of pairs'. The first picture of the new place is said to the preview's
// output before it goes on, which starts its sound from that place's first pair.
//
// A seek and the stream's end can meet: the application takes a seek for as long as its pipeline plays,
// and the source ends its stream by itself. An end a branch says between a seek's beginning and the end
// of its flush is the old place's: it finishes nothing and ends no branch, and goes no further. A seek
// that comes once a branch's end has been seen does not begin, and the bin answers so: an output shows
// its run once.
//
// A closed bin (unit 30b) is the sinks of a graph that prepares a stitching calibration and is retired for
// it (CalibrationRecord.h, OutputsOf). The application makes the graph again once the calibration is
// complete, on the same context: the same archive paths and the same windows. So the first graph's bin opens
// nothing. It is laid out as the open one, so that the application finds each branch, the tee and the
// render sink's channel it asks for: every branch that takes Program's pictures ends in a sink that drops
// them and counts them, the render sink's inside its channel's bin, and the pad `stitched_sink` drops the
// panorama and every event that would go on. No sink of it waits for a picture at a change of state: the
// application takes a retiring pipeline to PAUSED when no further picture comes. Its pairs are counted as
// any bin's, a pair being out when every branch has dropped its picture, and its branches' ends go on as a
// discarding branch's do.
// docs/gpu-backend-one-application-plan.md, units 26 to 29 and 30b.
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
  // A seek begins (RunSeek.h), under the number the two events of its flush carry: the output retires its
  // work on the old place and takes pictures again behind the end of the flush with that number, counted
  // from 0 again. Program's preview meets a seek; an archive's output never does, because the application
  // seeks in no run that writes, and has nothing to do.
  virtual absl::Status BeginSeek(uint32_t sequence) {
    (void)sequence;
    return absl::OkStatus();
  }
  // The first picture of the place a seek came to is at the bin, about to go on to the branches: what the
  // output needs before it takes that picture. On the thread that brings the picture.
  virtual absl::Status AtFirstPicture() {
    return absl::OkStatus();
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
  // Whether the Program picture that is at the bin is the first of the place a seek came to: yes once a
  // seek (RunSeek::TakeFirst for the bin's party). Asked for every Program picture, on the thread that
  // brings it, before anything else; a bin that is given none meets no seek.
  std::function<bool()> first_of_a_place;
  // What the render sink's output is called where an error of the bin's names it: it could not be opened,
  // did not end, could not be paused or resumed, could not begin a seek or take up the place one came to.
  // Program's preview, unless the bin's maker says otherwise: on a launch that only stitches the render
  // sink's output is the stitched monitor, which is no preview of Program (StitchedMonitor.h, unit 29b).
  std::string preview_words = "Program's preview";
  // The bin is closed: no output is opened, and neither opener is asked for or needed. The render sink's
  // branch is still made in the bin `preview_branch` hands over, which is the channel the application
  // publishes.
  bool closed = false;
  // What the bin's maker asks of the pipeline when the bin goes from NULL to READY: every bin of the
  // pipeline stands by then, and nothing flows yet. Asked once a bin, on the thread that changes the
  // pipeline's state. A failure fails the change of state and is the bin's error.
  std::function<absl::Status()> going_up;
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
// configuration enables, are invalid arguments. A closed bin is refused the same things and needs no
// opener: only the render sink's channel.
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

// A seek across the element MakeArchiveSinks made (RunSeek.h; the bin's maker joins the run's seek with
// these two). A seek begins, under the number of its flush: every open output begins it, once an opening
// that is under way is over, and until the flush is over no output opens: a picture that comes meanwhile is
// the old place's, which the flush takes back. The first output's failure, in the name of whose output it
// is; a failure that says so where a branch's end has been seen, with no output asked; OK for an element
// that is none of these sinks, has gone down or has failed.
absl::Status BeginArchiveSinksSeek(GstElement* sinks, uint32_t sequence);
// The seek's flush is over: nothing of the old place comes any more, and nothing of the new one has come.
// Every branch counts its pictures from nought again, so the next pair that is out is the first of the
// new run of pairs, and outputs open again.
void ArchiveSinksSeekFlushed(GstElement* sinks);
// Whether the stream's end has reached a branch of the element: an output is being finished by it or has
// been, or a branch without an output has ended. A seek that began now would be refused
// (BeginArchiveSinksSeek); whoever takes a seek asks first. False for an element that is none of these
// sinks.
bool ArchiveSinksEndSeen(GstElement* sinks);

} // namespace hm::application::amd
