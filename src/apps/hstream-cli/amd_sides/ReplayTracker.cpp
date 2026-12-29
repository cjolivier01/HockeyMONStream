// A recording's replay in the graph the one application makes for AMD (ReplayTracker.h): the tracker of a
// launch that replays a recording's detections, and the count of the tracks a launch that replays a
// recording's tracks is given.
// docs/gpu-backend-one-application-plan.md, unit 31a.
#include "src/apps/hstream-cli/amd_sides/ReplayTracker.h"

#include <gstnvdsmeta.h>

#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

namespace hm::application::amd {
namespace {
constexpr char kTrackerBuilder[] = "create_tracking_bin";
// The name a bin keeps its count's probe under, once the count is begun.
constexpr char kCountedAt[] = "hstream-amd-replayed-tracks-probe";

// Counts the objects on a buffer into the run's record, whose last line says how many track observations
// the run had.
GstPadProbeReturn CountTracks(GstPad*, GstPadProbeInfo* info, gpointer) {
  guint64 objects = 0;
  if (NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info)))
    for (GList* frame = batch->frame_meta_list; frame; frame = frame->next)
      objects += static_cast<NvDsFrameMeta*>(frame->data)->num_obj_meta;
  run::TrackObservations(objects);
  return GST_PAD_PROBE_OK;
}
} // namespace

absl::StatusOr<int> ReplayedDetectionsComponent(
    const hm::recording::TelemetryReplay& replay,
    const hm::tracking::TrackerConfig& tuning) {
  if (replay.mode() != hm::recording::ReplayMode::kDetections)
    return Unsupported(kTrackerBuilder, "a tracker beside a recording's replayed tracks");
  // The AMD launcher's check, in its words (AmdPipelineApp.cpp).
  if (replay.detector_interval() >= tuning.keep_lost_frames)
    return absl::InvalidArgumentError("Recorded detector interval exceeds this tracker's lost-frame budget");
  return replay.component_id();
}

absl::Status BuildReplayTrackerBin(
    const NvDsTrackerConfig* config,
    const hm::tracking::TrackerConfig& tuning,
    const hm::recording::TelemetryReplay& replay,
    NvDsTrackerBin* bin) {
  const auto component = ReplayedDetectionsComponent(replay, tuning);
  if (!component.ok())
    return component.status();
  return BuildTrackerBin(config, tuning, *component, bin);
}

gulong CountTracksAt(GstPad* pad) {
  return pad ? gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, CountTracks, nullptr, nullptr) : 0;
}

bool CountReplayedTracks(const hm::recording::TelemetryReplay* replay, GstElement* play_tracker) {
  if (!replay || replay->mode() != hm::recording::ReplayMode::kTracks || !play_tracker)
    return false;
  // Once a bin: a stage whose bins are kept is asked again, and a second probe would count every track twice.
  if (g_object_get_data(G_OBJECT(play_tracker), kCountedAt))
    return true;
  GstPad* const in = gst_element_get_static_pad(play_tracker, "sink");
  const gulong probe = CountTracksAt(in);
  if (in)
    gst_object_unref(in);
  if (probe != 0)
    g_object_set_data(G_OBJECT(play_tracker), kCountedAt, GSIZE_TO_POINTER(probe));
  return probe != 0;
}

} // namespace hm::application::amd
