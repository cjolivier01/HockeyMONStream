#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <functional>
#include <optional>

// What the AMD sides of one pipeline know of its run together: the sources' side, which takes the pairs,
// and the sinks' side, which takes their pictures. An AMD stage has one pipeline, so there is one record.
//
// The record is what the AMD launcher's two records are said from, in the launcher's words:
//   HSTREAM_AMD_FRAME sequence=N time-ns=T       a picture reached the sinks; T is its pair's time in
//                                                the synchronized recording
//   HSTREAM_AMD_COMPLETE frames=N track-observations=M    the stream's end reached the sinks
// And its count of pictures is what the source keeps its cameras open for (VaStereoSourceElement.h,
// `pairs_out`): the source ends its stream once every pair it took has come out here.
// docs/gpu-backend-one-application-plan.md, unit 24.
namespace hm::application::amd::run {

// A new run: nothing has come out, nothing has ended, nothing is said. `first_pair_time` answers the time
// of the first pair the source took, in the synchronized recording: a picture's time is that and its
// buffer's timestamp. It is asked once, at the first picture, on the thread that brings it.
// The sources' side begins a run for each source it makes, before anything flows.
void Begin(std::function<std::optional<GstClockTime>()> first_pair_time);

// A picture reached the sinks, with this timestamp on its buffer: says its record, then counts it.
// One sink says this; called on that sink's streaming thread.
void PictureOut(GstClockTime timestamp);
// How many pictures have come out. Any thread.
uint64_t PicturesOut();
// The objects a tracker put on a picture, for the last record's second number. Any thread.
void TrackObservations(uint64_t more);
// The stream's end reached the sinks.
void EndOut();

// Says the last record, once, for a run whose end reached the sinks, and lets the source's function go.
// A run that did not end in order says nothing. Called when the pipeline has stopped.
void SayComplete();

} // namespace hm::application::amd::run
