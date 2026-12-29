#pragma once

#include <gst/gst.h>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_tracker.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/tracking/NativeTracker.h"

// A recording's replay in the graph the one application makes for AMD.
//
// A launch that replays a recording has the application's own replacement elements where its detector and,
// for a replay of tracks, its tracker would stand: the application opens the recording once its game is
// claimed and its configuration is complete, switches the detector's section off (and the tracker's for a
// replay of tracks) and makes the elements itself (PipelineApp.cpp, configureInstances; deepstream_app.cpp,
// create_common_elements). Both are shared, and so is the reader they share. Two things are left to an AMD
// side:
//
// - A replay of DETECTIONS tracks them, so the application asks the tracker's builder (deepstream_tracker.h).
//   The tracker is the panorama's, as for a launch that detects for itself; the component it tracks is the
//   recording's detector's, which the replacement element gives every object it writes, and no detector's
//   section says it: that section is off. And the recording's detector may have passed frames by: a track the
//   detector missed waits `interval + 1` frames for its next detection, and `runtime.amd.tracker.keep_lost_frames`
//   is how many it may wait, so an interval of the budget or more is refused, as the AMD launcher refuses it
//   and in its words.
// - A replay of TRACKS has no tracker's bin, which is where the run's record counts what a tracker put on a
//   picture (ProgramBins.h, RunRecord.h). The AMD launcher counts what leaves its tracker's place, the
//   replacement element there too, so its last record says the replayed tracks. Here they are counted where
//   they reach the play tracker's bin.
// docs/gpu-backend-one-application-plan.md, unit 31a.
namespace hm::application::amd {

// The component of the detector whose objects the tracker of a launch that replays `replay`'s detections
// tracks: the recording's. `tuning` is the launch's `runtime.amd.tracker`.
//
// An error in the AMD launcher's words where the recording's detector passed as many frames by as the
// tracker's lost-frame budget, or more (`Recorded detector interval exceeds this tracker's lost-frame
// budget`). A recording whose TRACKS are replayed has no tracker: the application makes none for it, and one
// that is asked for here is refused by name.
absl::StatusOr<int> ReplayedDetectionsComponent(
    const hm::recording::TelemetryReplay& replay,
    const hm::tracking::TrackerConfig& tuning);

// The tracker's bin of such a launch: BuildTrackerBin (ProgramBins.h) with that component, or the refusal
// above with nothing made and `bin` as it was.
absl::Status BuildReplayTrackerBin(
    const NvDsTrackerConfig* config,
    const hm::tracking::TrackerConfig& tuning,
    const hm::recording::TelemetryReplay& replay,
    NvDsTrackerBin* bin);

// Counts the objects on every buffer that reaches `pad` into the run's record, as the tracker's bin counts
// what leaves its tracker (run::TrackObservations). Returns the probe, 0 for no pad.
gulong CountTracksAt(GstPad* pad);

// For a context whose recording's TRACKS are replayed: counts them where they reach the play tracker's bin,
// its pad `sink`. `replay` is the context's recording (`_AppCtx::telemetry_replay`), null for a context that
// replays none, and `play_tracker` its play tracker's bin (`dsplaytracker_bin.bin`), null where it has none.
// True where the bin's tracks are counted. Nothing is counted for any other context: one that replays nothing
// or a recording's detections counts at its tracker's bin already, and a context without a play tracker's bin
// has nowhere to count. Asked once a stage's bins stand and before a picture flows (the AMD side of
// CheckDetectorDevice, Models.cpp). The count is begun once a bin, which keeps its probe: a stage whose bins
// are kept is asked again, and the second ask adds nothing.
bool CountReplayedTracks(const hm::recording::TelemetryReplay* replay, GstElement* play_tracker);

} // namespace hm::application::amd
