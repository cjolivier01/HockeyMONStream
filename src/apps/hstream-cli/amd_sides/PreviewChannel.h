#pragma once

#include <gst/gst.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/PreviewCaptureReceipt.h"
#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/apps/apps-common/RinkMaskImage.h"
#include "hstream/src/libs/program/PreviewFrameCapture.h"
#include "hstream/src/libs/program/VaProgramSink.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"

// One channel of the preview of the one application on AMD: the element the application knows a channel by,
// and what the channel keeps.
//
// The application's own files know a channel by one element, its `sink` (ApplicationPreview.h), and ask four
// things of it. They require three booleans on Program's and on Stitched's, `show-player-tracking`,
// `show-play-tracking` and `show-rink-mask`, readable and writable, set them and read them back: these are
// the preview's layers. They set `player-drawing-layers` on every channel's. And they hand the element to
// the capture of a presented picture and to the hold of one (HmGpuPreview.h). The element here is a bin of a
// class of its own with those four properties.
//
// Behind it stands an output of the AMD launcher's (program/VaProgramBridge.h): it converts the pictures of
// the channel's branch on a thread of its own and draws them. The output does not exist when the element is
// made. It opens at the branch's first picture, because it needs what only the cameras' first pair tells,
// and by then the application has made its first selection and applied its layers. So the channel keeps
// what it is asked for, whether an output stands behind it or not: whether it is shown, the request it is
// shown under and whether an answer is owed for it, the layers, the mute. An output is given all of it when
// it opens.
//
// A route (PreviewRouteOwner.h) is six callables over that state. A preview has one gate, whether its
// window shows its pictures: `drain` shows or hides, `ingress` has nothing to do, `prepare` takes the
// request an answer is owed under, `rearm` shows and takes the request, `active` says whether the channel
// is shown and has not failed, and `quiesce` says the record of a channel that was switched off:
//   HSTREAM_PREVIEW channel=C status=deactivated generation=N message=GPU preview hidden and idle
// A selection counts from the channel's own next picture: the pictures it has taken stay as they were.
//
// Two more records are the channel's, each said by a look (LookAtPreviewChannel), which the launch's watch
// takes on the application's main context while an answer is owed (PreviewWatch):
//   HSTREAM_PREVIEW channel=C status=ready generation=N message=First GPU frame presented resolution=WxH
// once the window has drawn a picture of the selection, under the request that armed it; and, for
// Stitched's or a camera's channel whose output has failed while the channel is shown, once,
//   HSTREAM_PREVIEW channel=C status=failed generation=N message=WHY
// The words are the AMD launcher's.
//
// Stitched's and a camera's channel is whole: a queue of one picture, the element that takes the channel's
// frame out of its branch's batch, and the element its output reads (program/ProgramHandoffSink.h). Its
// first picture opens its output on the thread that brings it. A picture that finds the process paused waits
// there for the resume, with no clock: no output opens while the process is paused. An output that cannot
// be opened is an error of the element, and the channel has failed. From then on the channel takes its
// pictures and its stream's events off the stream at its entry and answers the stream's end itself, so
// that the branch holds nobody up and the run still ends with its stream. Nothing more is asked of the
// element an output would have read: an opener that fails on a thread of its own, as the AMD launcher's
// does, has ended that element, and an ended one refuses every picture and the stream's end
// (program/ProgramHandoffSink.h). Such a channel keeps the layers it is asked for and reads them back, as
// one does before its output opens, and a capture of it says at once that the preview has failed. The
// element's name has `gpu_preview` in it: the application's bus handlers tell by that that an error is a
// preview's own and leave the run alone.
//
// A channel whose output opened fails the same way where its branch fails later. The launcher's output ends
// the element it reads where its own thread cannot go on (caps it cannot take, a frame without its
// metadata), with an error of that element's, and that element fails by itself where it is given more
// events than it keeps for a reader. An error of any child of the element is the channel's failure, said
// under the request the channel is shown under with the error's own words, and the error goes on to the
// pipeline as it came. A picture that is past the entry by then is refused by the branch: the entry turns
// that answer (PreviewChannel.cpp, EntryChain), so that whoever pushed the picture reads that it was taken,
// and the channel has failed there if the error has not come yet. An end that passed the entry while the
// output read is the channel's to answer from then on. The output itself is given up when the element goes
// down and is not asked to finish. Program's channel is not of this kind: an error of its branch is the
// run's.
//
// What a branch past its stream's end answers a picture goes up as it is, and so does what a flush of the
// stream's answers. But not every flushing answer is the stream's, and the entry tells the two apart. The
// launcher's output ends the sink it reads where its thread cannot go on (program/VaProgramBridge.cpp,
// Work). A sink that is ended so answers the picture it was being offered with an error
// (program/ProgramHandoffSink.cpp, Render), then sends its own pad a flush-start, and only then posts its
// error (EndProgramHandoff). From that flush-start on, its pad answers every picture as a flushing pad
// does, though no flush of the stream's has passed the entry and no flush-stop will follow. A second
// picture that reaches the branch before the error has reached the channel is answered so. Taken for a
// flush of the stream's, that answer would stop the tee before the channel for every branch and leave the
// source waiting for a flush's end that never comes, without a word on the bus. So a flushing answer is
// the stream's in two cases: a flush is under way at the entry, its start having passed there and its stop
// not; or the element is going down. Any other is the branch's own, and the entry turns it as it turns an
// error. The first case is kept by the channel and is not the entry's pad's own flag: a flush's stop clears
// that flag and then waits for the pad's stream lock (gst_pad_send_event_unchecked), which whoever pushed
// the picture holds until the answer has gone up, so the flag can read clear while the answer of that very
// flush is still on its way. By the same lock a flush that began while a picture was inside is still under
// way when that picture's answer comes. The channel tells a flush's two events by the events' own type:
// GStreamer gives a pad's probes the flush's type for both where a peer pushes them, and for the start alone
// where they are sent to the pad.
//
// Going down, the element lets its output finish only where the sink the output reads from has handed it
// the stream's end, which the element learns from that sink's own end-of-stream message. The output then
// has no more to do than show what it holds, each picture against its own deadline. Every other output is
// given up, and so is one whose end is still on its way through the channel when the pipeline goes down.
// That one cannot be waited for. The output's wait for its stream's end has no deadline (the bridge's
// Wait(), program/VaProgramBridge.h: its caller is to have driven the end through in PLAYING), a sink that
// does not play keeps an end until it plays again, and the pipeline's first step down takes the sink out
// of PLAYING before the element's second step asks the output anything. A flush takes an end back: an
// output whose sink is flushed after its end is given up too.
//
// The sink a channel's output reads from changes its state without waiting for a picture (`async` off), as
// the preview sinks of the NVIDIA application do. A pipeline that is asked for PAUSED has arrived when every
// sink that waits for a picture has one. A preview that keeps the source's pace holds the whole graph to
// that pace: a channel beside it has taken every picture that reached it, its next one stands behind the
// paced one, and the pipeline of the application's pause key would never arrive.
//
// Program's channel is the render sink's branch of the sinks' bin, which makes the element, fills it, and
// owns the output: the bin opens it with its other outputs, keeps the stream's end back for it and gives
// it up. The output is lent to the channel while it stands. On a launch that only stitches (unit 29b) the
// render sink's branch is the stitched monitor's channel, `stitched`: made, filled, owned and lent in the
// same way, and what is said here of Program's channel as the lent one is said of it too.
//
// Two things pause an output, and it stays paused while either holds. One is the process's pause, which the
// desktop asks for before it stops the process (RunPause.h): Stitched's and a camera's channel take it
// themselves (PausePreviewChannel), and Program's lender passes it on (PauseLentPreviewOutput). The other
// is the pipeline's: where the application takes its pipeline from PLAYING to wait in PAUSED, as its key
// `p` does, the pictures stop at the element the output reads, and an output that keeps the source's pace
// would run its clock and its sound's device on with nothing to show, and find every picture late once
// the pipeline plays again. So the element's own change of state pauses the output behind it, Program's as
// any other's, and lets it go on when the pipeline plays again. A pipeline on its way down passes through
// PAUSED as well and pauses nothing: its next step gives the outputs up. An output that opens while
// something holds is not asked to pause: it has no picture yet, and its clock has not started. One
// function of the channel asks the output, for both and for every channel. A pause of the process that finds
// the channel's own output behind its stream's end, with nothing to pause, waits until that output has drawn
// what it holds: it draws each picture against a deadline of its own, which a stopped process would run out.
//
// A seek (RunSeek.h, unit 29) replaces the sources under a pipeline that stays, and every channel stays
// with it. Before the graph is flushed the output behind each channel begins the seek
// (BeginPreviewChannelSeek): Stitched's and a camera's channel are parties of the run's seek themselves,
// and Program's output is begun through its lender, the sinks' bin. The output's timeline begins again
// with the new place's first picture, so the channel's count of it does, a channel the application armed
// owes its `ready` again, and a capture waits for that first picture. The application takes its pipeline
// to PAUSED for the replacement, and no output is paused for that: one that has begun a seek waits for
// its timeline's first picture against no clock, and has to go on reading its branch's element.
//
// A seek and the stream's end can meet: the application takes a seek for as long as its pipeline plays,
// and the source ends its stream by itself. An end the channel's sink says between the seek's beginning
// and the end of its flush at the channel's entry is the old place's, and the output is not let finish
// by it when the element goes down. An output that has had the stream's end before the seek cannot begin
// it, and the seek does not begin (PreviewChannelSeekParty).
// docs/gpu-backend-one-application-plan.md, units 28, 29 and 29b.
namespace hm::application::amd {

// What a preview's window draws have done (VaProgramSink::PreviewDrawn).
using PreviewDraws = hm::program::VaProgramSink::PreviewDraws;

// The Rink layer's mask: the saved field mask of the stitched output the run is on.
struct PreviewRinkMask {
  // The mask, or null where there is none to draw: the layer then tints nothing.
  std::shared_ptr<const gpu_preview::RinkMaskImage> image;
  // The file it was read from, for the records each preview says of it.
  std::string file;
  // The stitched output it is of, as a frame names it: only a frame of that output is tinted.
  std::string generation, authorization;
};

// A channel's output once it is open. The AMD launcher's bridge is behind it; a test has a stand-in.
// The channel makes its own calls into an output one at a time, but for Cancel. An output that is lent to
// Program's channel is finished and given up by its lender, on the lender's threads (PreviewBranch.cpp):
// Finish and Cancel can then run beside one of the channel's calls (Ready, Capture, SetPaused and the
// rest), and the output has to take them so, as the launcher's bridge does.
class PreviewOutput {
 public:
  virtual ~PreviewOutput() = default;
  // The picture as its window shows it.
  virtual std::pair<int, int> Size() const = 0;
  // Shows the pictures from `minimum_time` on, on the output's own timeline, or hides them.
  virtual absl::Status SetVisible(bool visible, GstClockTime minimum_time) = 0;
  // Whether the selection has drawn a picture.
  virtual absl::StatusOr<bool> Ready() = 0;
  // What Stitched's or a camera's output has failed with, or OK.
  virtual absl::Status Failure() = 0;
  // The layers from the next picture on. `rink` is the mask, or null for no Rink layer; `record` begins the
  // records the output says of the mask.
  virtual absl::Status SetLayers(bool players, bool play, const PreviewRinkMask* rink, const std::string& record) = 0;
  // One picture of what the window presents, of at most `maximum_bytes`, with what the frame's metadata
  // said of it where the run keeps that.
  virtual absl::StatusOr<hm::program::PreviewFrameCapture> Capture(
      size_t maximum_bytes,
      std::optional<hm::preview::CaptureMetadata>* metadata) = 0;
  virtual absl::Status SetMuted(bool muted) = 0;
  virtual absl::Status SetWindow(uintptr_t window) = 0;
  // Pauses the output behind the picture it has, or lets it go on. False where there was nothing to pause:
  // the output has ended.
  virtual absl::StatusOr<bool> SetPaused(bool paused) = 0;
  // The time, on the branch's own clock, of the picture a paused window shows; none where it shows none.
  virtual GstClockTime PausedPicture() = 0;
  virtual absl::StatusOr<PreviewDraws> Drawn() = 0;
  // A seek begins (RunSeek.h), under the number the two events of its flush carry: the output retires its
  // work on the old place, and takes pictures again behind the end of the flush that carries that number.
  // Its timeline begins again with the first of them, a selection shows that timeline from its start, and
  // its pictures are counted from 0 again. Stitched's or a camera's output that cannot begin again has
  // failed, keeps that to itself and answers OK: the seek goes on without it.
  virtual absl::Status BeginSeek(uint32_t sequence) = 0;
  // Before the first picture of the place a seek came to: the time of the first pair there, in the
  // synchronized recording. The sound an output plays starts from it; an output that plays none has
  // nothing to do.
  virtual absl::Status SetFirstPair(GstClockTime first_pair) = 0;
  // The branch's stream has ended in order: returns once the output has drawn all it was given.
  virtual absl::Status Finish() = 0;
  // Gives the output up. Any thread, at any time, more than once.
  virtual void Cancel() = 0;
};

// Said by an output for each picture it has taken, counted from 0, with the picture's timestamp; on the
// output's own thread.
using PreviewPictureTaken = std::function<void(uint64_t sequence, GstClockTime timestamp)>;

// What a channel is made with.
struct PreviewChannelParts {
  PreviewChannelName channel{};
  // How many serialized events the element the output reads keeps for it.
  guint pending_events = 0;
  // Stitched's and a camera's: opens the output at the branch's first picture, whose caps `picture` are,
  // for the element `handoff`. Asked once, on the thread that brings the picture.
  std::function<absl::StatusOr<
      std::unique_ptr<PreviewOutput>>(const GstCaps* picture, GstElement* handoff, PreviewPictureTaken taken)>
      open;
  // The Rink layer's mask, asked for when the layer is: Program's and Stitched's. None: the layer has no
  // mask to draw.
  std::function<PreviewRinkMask()> rink_mask;
  // Where the channel's records go, each a line with its end. None: the standard output.
  std::function<void(const std::string&)> say;
  // Stitched's and a camera's: makes the element that takes the channel's frame out of its branch's batch,
  // with the pad `src` that frame leaves by. None: the batch demux, with the pad of the channel's frame. A
  // test hands a stand-in.
  std::function<GstElement*(GstPad** src)> frames;
  // Stitched's, in a graph that calibrates and is kept (unit 30m): the stitcher of such a graph can say its
  // caps a second time, at its canvas's size, and the batch demux makes nothing of the later ones by
  // itself. The channel then hands them on at the element that takes its frame (LaterCaps.h).
  bool later_caps = false;
  // Stitched's (unit 30m): the size of the channel's pictures as the stitcher's own source caps name it.
  // The channel's pictures are the stitcher's panoramas, and the caps that come to its entry are the play
  // tracker's, which keep the size of the play tracker's first negotiation (LaterCaps.h): behind a
  // stitcher that sizes its canvas after it has started they name the cameras' size for pictures of the
  // canvas's. So each caps event at the entry is given the size this answers, before anything of the
  // channel reads it: the entry's own caps, which the opener is handed, and what goes on to the element
  // that takes the frame. Asked in every graph, because the answer is right in every graph: where the
  // stitcher starts with the game's maps its first caps are its canvas's, the play tracker's name the same
  // size, and the event passes as it came. Asked where the event is handled, on the thread that brings it,
  // with no lock of the channel's held; it may wait for nothing and post nothing. False where the stitcher
  // has said no caps yet, or caps without a size: the event's own size stands. None: the caps at the entry
  // name the size, as for a camera's channel, whose caps are the sources' own.
  //
  // It is asked once more by the picture that opens the output, before the opener reads the entry's caps:
  // where the entry keeps another size than this answers, the entry is sent its own caps at the size
  // answered, ahead of that picture. The channel does not count on a caps event that comes behind the
  // stitcher's later size. One comes today, in a graph that calibrates and is kept, because the play
  // tracker's second source caps are another text than its first, though they name the same size: its first
  // took `interlace-mode` and `block-linear` from the converter behind it and its second have neither, and
  // GStreamer's base transform sends source caps only where they differ from the ones the pad has. Were the
  // two one text, no event would come. Nothing is asked of a picture behind the one that opens.
  std::function<bool(int* width, int* height)> picture_size;
};

// Stitched's or a camera's channel, whole, with the pad `sink`: named `stitched_gpu_preview_sink` or
// `source<N>_gpu_preview_sink`. A floating reference, or null where it could not be made: for Program's
// channel or the stitched monitor's, without an opener or without a count of events.
GstElement* MakePreviewChannel(PreviewChannelParts parts);

// The render sink's channel, Program's or the stitched monitor's: a bin of the channel's class named `name`
// and nothing in it, for the sinks' bin to fill as it fills a branch. A floating reference, or null for a
// channel that is neither.
GstElement* NewProgramPreviewChannel(const char* name, PreviewChannelParts parts);

// Which channel `element` is; nothing for an element that is no channel of this class.
std::optional<PreviewChannelName> ChannelOfPreviewElement(GstElement* element);

// What an output of Program's channel says for each picture it takes: its lender opens the output with it.
PreviewPictureTaken PreviewChannelPictures(GstElement* channel);
// The output of Program's channel stands, and is lent to the channel until it is taken back: the channel
// gives it what it was asked for meanwhile.
void LendPreviewOutput(GstElement* channel, PreviewOutput* output);
// The lender takes its output back. It returns once no call of the channel's into the output is under
// way; what the output's window had drawn by then, and whether its selection had drawn, stay with the
// channel. `ended` is whether the output's stream ended in order.
void TakeBackPreviewOutput(GstElement* channel, PreviewOutput* output, bool ended);

// The route of a channel: the six callables above. They hold a reference of their own on the element.
hm::preview::RouteOwner::Route PreviewChannelRoute(GstElement* channel);

// The channel is the launch's own selection: it is shown from its first picture, under `request`, and no
// answer is owed for it until it is armed.
void ShowPreviewChannelFromTheStart(GstElement* channel, uint64_t request);

// One look at a channel: says `ready` where it is owed and the window has drawn, and `failed` where the
// output of a shown channel has failed. True while an answer is still owed.
bool LookAtPreviewChannel(GstElement* channel);

// What the application's capture of a presented picture gets (HmGpuPreview.h): the picture, top row first,
// four bytes a pixel, of at most `maximum_bytes`; and, where the picture is of the selection the channel
// shows, the request the channel is shown under, the picture's time and what its frame's metadata said.
struct PreviewChannelCapture {
  std::vector<uint8_t> rgba;
  unsigned width = 0, height = 0;
  bool identified = false;
  uint64_t request = 0;
  GstClockTime time = GST_CLOCK_TIME_NONE;
  std::optional<hm::preview::CaptureMetadata> metadata;
};
// Not found where the channel has no output yet or shows no picture; the output's own words otherwise.
// Behind a seek the window has nothing of the new place until the channel's output has taken a picture
// there: a capture that comes before that waits for the picture, for at most `wait`, and then asks. A
// channel that has failed takes no picture: its capture does not wait, and one that is waiting when the
// channel's branch fails waits no longer.
absl::StatusOr<PreviewChannelCapture> CapturePreviewChannel(
    GstElement* channel,
    size_t maximum_bytes,
    GstClockTime wait = 0);

// A seek begins (RunSeek.h), under the number of its flush: the output behind the channel begins it,
// the channel's own or one that is lent to it. The channel counts the output's timeline from nought again,
// which its next selection counts from; a capture waits for the new place's first picture; and a channel
// the application has armed owes its `ready` again, said once its window has drawn a picture of the new
// place, under the request it is shown under. OK for a channel with no output, which has nothing to
// retire, and for an element that is no channel; the output's own status where it could not begin, with
// nothing of the channel changed.
absl::Status BeginPreviewChannelSeek(GstElement* channel, uint32_t sequence);

// The place of Stitched's or a camera's channel in a run's seek (RunSeek.h): the output behind it begins
// the seek, and a failure is said in the channel's name. The run does not go on without the channel. An
// output that cannot begin is one whose stream has ended: the element it reads answers every picture with
// that end from then on (program/ProgramHandoffSink.h), and a stream that is answered so stops, at the new
// place's first picture. An output that has failed is not such a one: it keeps its failure and begins.
// The party also says whether the stream's end has reached the channel: its sink has handed the output the
// end, and no flush has taken it back. The party keeps the element.
RunSeek::Party PreviewChannelSeekParty(std::shared_ptr<GstElement> channel);

// The first picture of the place a seek came to is about to reach the channel's output: the time of the
// first pair there, in the synchronized recording, which the sound the output plays starts from. Asked by
// the output's lender on the thread that brings the picture, before the picture goes on. OK where no
// output stands and for an element that is no channel; the output's own status where it refused.
absl::Status SetPreviewChannelFirstPair(GstElement* channel, GstClockTime first_pair);

// An element that hands the application the picture a channel's window presents, for a launch whose window
// has no channels: the application reads a render sink's `last-sample` there, a sample of pictures in host
// memory, and a channel's element keeps none. The element has that one property, which makes one capture
// each time it is read and answers no sample where the window presents no picture. It keeps the channel,
// stands in no pipeline, and is the caller's own reference; null for an element that is no channel.
// `wait` is the capture's, behind a seek (CapturePreviewChannel).
GstElement* NewPreviewChannelPicture(GstElement* channel, GstClockTime wait = 0);

// The time of the picture a paused channel's window shows, on its branch's clock, where the channel is
// shown under `request`; none otherwise (hold_presented_frame of HmGpuPreview.h). Without a request: none,
// and nothing is held: a paused output holds its picture by itself.
GstClockTime HoldPreviewChannelPicture(GstElement* channel, std::optional<uint64_t> request);

// Mutes the sound the channel's output plays, or lets it be heard: kept for an output that is not open
// yet. The output's own status where it refuses.
absl::Status MutePreviewChannel(GstElement* channel, bool muted);

// Gives the channel's output another window. False where no output is open: the one that opens takes the
// window its opener names.
absl::StatusOr<bool> SetPreviewChannelWindow(GstElement* channel, uintptr_t window);

// The process is about to be stopped (`paused`), or goes on: the channel's output is paused behind the
// picture it has, and no output opens until the resume. True where a pause is made and a resume owed;
// false for a channel that has gone down. The output's own status where it could not be paused or resumed.
// An output that had nothing to pause and has been handed its stream's end is let finish before the pause
// is answered.
absl::StatusOr<bool> PausePreviewChannel(GstElement* channel, bool paused);

// The process's pause for the output that is lent to Program's channel, which its lender asks in the place
// of the output's own SetPaused, and answered as that is: true where the output is paused, which it is
// already where its pipeline waits in PAUSED, or takes pictures again; false where it had nothing to
// pause, and where it stays paused for its pipeline; the output's own status where it refused.
absl::StatusOr<bool> PauseLentPreviewOutput(GstElement* channel, bool paused);

// What the channel's window had drawn when its output was last asked: at its end where it ended in order.
// Nothing for a channel that never had an output.
std::optional<PreviewDraws> PreviewChannelDrawn(GstElement* channel);

// The size the channel's window shows, once its output has opened.
std::optional<std::pair<int, int>> PreviewChannelSize(GstElement* channel);

// The stitched output the run is on has changed (unit 30c, TurnedOutput.h): a channel that draws the Rink
// layer gives its output its layers again, so that the layer's mask is asked for the output that plays now
// (PreviewRinkMasks.h) and the output is handed that mask. Nothing for a channel whose Rink layer is off,
// and nothing for a camera's. Whoever says it may not wait (the stitcher's worker says it, at the turned
// output's first frame): the mask is read and handed on, on a thread of GStreamer's own.
void FollowPreviewChannelOutput(GstElement* channel);

// The watch that takes a launch's looks: a timeout on a main context that stands while a channel owes an
// answer and is gone when none does. Each turn looks at every channel it was given. An answer that is
// never given keeps the timeout turning until the watch forgets its channels (Forget), which the preview's
// side asks at its next build, when its windows end and when it goes, and not when the graph is destroyed:
// until then a turn looks at channels that say nothing, whose elements the watch holds.
class PreviewWatch {
 public:
  // `context`: the main context the timeout stands on; null: the default one. `period`: milliseconds
  // from one look to the next.
  explicit PreviewWatch(GMainContext* context = nullptr, guint period = 40);
  ~PreviewWatch();
  PreviewWatch(const PreviewWatch&) = delete;
  PreviewWatch& operator=(const PreviewWatch&) = delete;

  // A channel the watch looks at from now on. The channel tells the watch when an answer is owed.
  void Add(GstElement* channel);
  // The routes are forgotten: the watch looks at no channel, and its timeout is gone.
  void Forget();
  // Whether the timeout stands.
  bool Standing() const;

 private:
  struct State;
  static gboolean Turn(gpointer state);
  std::shared_ptr<State> state_;
};

} // namespace hm::application::amd
