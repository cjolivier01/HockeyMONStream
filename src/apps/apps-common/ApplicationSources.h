#pragma once

#include <gst/gst.h>

#include <optional>
#include <string>
#include <vector>

// The application's sources: what the files both backends compile ask of the source bin their
// pipeline holds, beyond the functions deepstream_sources.h declares. Those files hold the bin by
// value in NvDsPipeline, hand its address to these functions and read no member of it.
//
// A program links one definition of the functions it reaches. NVIDIA's are in
// DeepStreamApplicationSources.cpp and, for a seek's steps, deepstream_seek.cpp, which
// :deepstream_apps_common brings with it: each does what its caller did. There is no default.
// RecoverFromError() and TearDown() are in DeepStreamSourceErrors.cpp, in one library with the
// first of those: their lines are the sample application's, and that file carries its notice.
//
// The bin is the application's own and is never null. A bin whose sources were never made, or
// were torn down, is all zeros, and each function answers for it what it reads there: no, none,
// nothing. Each answer is of the moment it is asked; an element is borrowed, not referenced, and
// lives as long as the sources do.
// docs/gpu-backend-one-application-plan.md, units 18 to 20.
struct NvDsSrcParentBin;

namespace hm::sources {

// Whether the sources are two cameras whose frames are delivered in exact pairs.
gboolean ExactPair(const NvDsSrcParentBin* sources);

// Whether a source plays on a playlist's timeline: the run's position is then what its outputs
// have completed, not what the pipeline answers.
gboolean HasPlaylist(const NvDsSrcParentBin* sources);

// Whether there is a source and every source is a playlist: sources that can be given a start
// before the pipeline prerolls.
gboolean AllPlaylists(const NvDsSrcParentBin* sources);

// Whether a source is live.
gboolean Live(const NvDsSrcParentBin* sources);

// How many sources were made.
guint Count(const NvDsSrcParentBin* sources);

// The element the pipeline adds and links to what follows the sources.
GstElement* Element(const NvDsSrcParentBin* sources);

// The element that batches the sources, which is given the configuration's mux settings.
GstElement* Mux(const NvDsSrcParentBin* sources);

// Whether the sources were given the mux that keeps every frame, which is also the one that
// hands on ten-bit frames.
gboolean MuxIsLossless(const NvDsSrcParentBin* sources);

// Says that no mux has been made for these sources yet. A pipeline says it before it makes its
// sources, so that MuxIsLossless() does not answer for an earlier pipeline's.
void ForgetMux(NvDsSrcParentBin* sources);

// An error message of the pipeline's bus, after the application has parsed and reported it:
// `error` and `debuginfo` are what gst_message_parse_error() gave for `message`. The sources look
// whether one of them posted it, by the message's source and that element's parents, and report
// what only they know of it, the file a source could not read. `restart` is the application's
// answer to whether the sources of its configuration are started again when they fail.
// TRUE: a source posted the error and is started again from the default main context, or is
// being started again already; the run goes on and the application does nothing more about the
// error. FALSE: the error is the run's. Called on the thread that dispatches the bus.
gboolean RecoverFromError(
    NvDsSrcParentBin* sources,
    GstMessage* message,
    const GError* error,
    const gchar* debuginfo,
    gboolean restart);

// Says that the pipeline the sources were in is gone: its elements are disposed, and what the
// sources keep of an element that the next pipeline's sources would take for their own is
// forgotten. A pipeline says it when it has dropped its last reference, on the thread that
// destroys it, before the bin is cleared for the next one.
void TearDown(NvDsSrcParentBin* sources);

// A frame rate, frames to seconds.
struct FrameRate {
  gint numerator;
  gint denominator;
};

// The rate at which the first source delivers frames, which is the rate an exact pair's frames
// are counted at. Nothing where that source was not made.
std::optional<FrameRate> PairFrameRate(const NvDsSrcParentBin* sources);

// A camera that plays a recording.
struct RecordedCamera {
  // The element that takes the camera's position: a seek, or the clock of its segment.
  GstElement* element;
  // Whether the camera is a playlist, which keeps the recording's clock itself.
  gboolean playlist;
};

// Each source that is a camera playing a recording, in the sources' order.
std::vector<RecordedCamera> RecordedCameras(const NvDsSrcParentBin* sources);

// Whether the sources were given the start's positions before the pipeline prerolled.
gboolean InitialOffsetsConfigured(const NvDsSrcParentBin* sources);

// Whether the start's seeks are still to be made. Read under the lock that guards the sources'
// pairing; where there is no such lock the answer is no. The caller holds no lock of the bin.
gboolean InitialSeekPending(NvDsSrcParentBin* sources);

} // namespace hm::sources

// The replacement of the sources at a seek.
//
// A seek puts new sources where the old ones were, under a pipeline that stays paused and keeps
// everything after them. The application's seek calls the nine functions below in the order they
// stand in, on its seek worker, with its own work between them: it pauses its pipeline between
// SeekFlush() and SeekStop(), and the other things it retires, positions and starts stand between
// the rest. It holds no lock of the bin across a call. They are six steps: what the sources feed;
// stop, which is two functions around the application's pause; unlink; remove; create and link,
// which is three around two of the application's test hooks; start.
//
// A function that returns FALSE has failed and has undone nothing. The application then gives the
// seek up as failed and ends the run, which takes its pipeline to NULL. The two that return
// nothing cannot fail.
//
// A program links one definition of each. NVIDIA's is deepstream_seek.cpp, a source of
// //src/apps/apps-common:deepstream_apps_common: the lines the application's seek ran on the bin
// itself. docs/gpu-backend-one-application-plan.md, unit 19.
struct NvDsSourceConfig;
struct NvDsStreammuxConfig;

namespace hm::sources {

// What a seek keeps of the sources it replaces: each pad of theirs that feeds the rest of the
// pipeline, and the pad it feeds. SeekBegin() fills it and the later steps read it. It is the
// application's, made where the seek begins and gone when the seek returns, however it returns;
// it releases the pads it holds then, and nothing else does.
struct SeekRecord {
  struct Link {
    // The name of the sources' pad.
    std::string name;
    // The pad it feeds, with a reference.
    GstPad* peer;
    // The source whose sound the pad carries, or -1 for the pad that carries the pictures.
    int audio_source{-1};
  };
  std::vector<Link> links;

  SeekRecord() = default;
  SeekRecord(const SeekRecord&) = delete;
  SeekRecord& operator=(const SeekRecord&) = delete;
  ~SeekRecord() {
    for (const auto& link : links)
      gst_object_unref(link.peer);
  }
};

// Whether a pad of the sources is one the seek does not record: `data` is what the application
// gave SeekBegin() with the function.
using SeekSkipsPad = gboolean (*)(GstPad* pad, gpointer data);

// Step 1, what the sources feed. Records each pad of the sources that feeds a pad, but for the
// ones `skip` answers for. FALSE where they feed nothing, or through a pad that is neither the
// one that carries the pictures nor a source's sound: such a seek is not begun.
gboolean SeekBegin(NvDsSrcParentBin* sources, SeekSkipsPad skip, gpointer data, SeekRecord* record);

// Step 2, stop, before the application pauses its pipeline: what the sources feed is told to let
// go of what it holds, and the sources' own waits are ended.
void SeekFlush(NvDsSrcParentBin* sources, const SeekRecord& record);

// Step 2, stop, once the pipeline is paused: the sources stop and give up what they decoded with.
gboolean SeekStop(NvDsSrcParentBin* sources);

// Step 3, unlink: the sources no longer feed the pads of the record.
void SeekUnlink(NvDsSrcParentBin* sources, const SeekRecord& record);

// Step 4, remove: `pipeline` gives the sources up, and what they held is released. Count() and
// the other questions then answer as for sources that were never made.
gboolean SeekRemove(NvDsSrcParentBin* sources, GstElement* pipeline);

// Step 5, create: sources are made from the launch's `count` configurations, as at a start, and
// `pipeline` takes them. They are stopped and feed nothing yet.
gboolean SeekCreate(NvDsSrcParentBin* sources, GstElement* pipeline, guint count, NvDsSourceConfig* configs);

// Step 5, once they are made: they are given the launch's settings for what batches them, and
// what they would ask of the application's main context is held back until the application lets
// it through.
gboolean SeekConfigure(NvDsSrcParentBin* sources, NvDsStreammuxConfig* mux);

// Step 5, link: the new sources feed each pad of the record under the pad name the old ones fed
// it by, and that pad is told that the flush is over and that the camera it follows stays.
gboolean SeekLink(NvDsSrcParentBin* sources, const SeekRecord& record);

// Step 6, start: the new sources take their pipeline's state.
gboolean SeekStart(NvDsSrcParentBin* sources);

} // namespace hm::sources
