#pragma once

#include <gst/gst.h>

#include <optional>
#include <vector>

// The application's sources: what the files both backends compile ask of the source bin their
// pipeline holds, beyond the functions deepstream_sources.h declares. Those files hold the bin by
// value in NvDsPipeline, hand its address to these functions and read no member of it.
//
// A program links one definition of the functions it reaches. NVIDIA's is
// DeepStreamApplicationSources.cpp, which //src/apps/apps-common:deepstream_apps_common brings
// with it: each function there reads the bin's members as its caller did. There is no default.
// RecoverFromError() and TearDown() are in DeepStreamSourceErrors.cpp beside it, in the same
// library: their lines are the sample application's, and that file carries its notice.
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
// pairing, and without it where the sources were never made; the caller holds no lock of the bin.
gboolean InitialSeekPending(NvDsSrcParentBin* sources);

} // namespace hm::sources
