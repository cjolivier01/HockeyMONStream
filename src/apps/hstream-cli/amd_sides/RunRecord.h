#pragma once

#include <gst/gst.h>
#include <gst/video/video.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// What the AMD sides of one pipeline know of its run together: the sources' side, which takes the pairs,
// and the sinks' side, which takes their pictures. An AMD stage has one pipeline, so there is one record.
//
// The record is what the AMD launcher's two records are said from, in the launcher's words:
//   HSTREAM_AMD_FRAME sequence=N time-ns=T       a picture reached the sinks; T is its pair's time in
//                                                the synchronized recording
//   HSTREAM_AMD_COMPLETE frames=N track-observations=M    the stream's end reached the sinks of a run
//                                                that ended well
// And its count of pictures is what the source keeps its cameras open for (VaStereoSourceElement.h,
// `pairs_out`): the source ends its stream once every pair it took has come out here.
//
// It also holds what a sink's side needs of the sources and has no other way to: the run's first pair, with
// each camera's video as it is decoded, where the cameras begin, and the cameras' recordings.
// docs/gpu-backend-one-application-plan.md, units 24, 26, 29 and 30a.
namespace hm::application::amd::run {

// The run's first pair: its time in the synchronized recording, and each camera's video as the decoder
// gives it: the size and format it decodes to and its colorimetry, which no header's reader gives, at the
// rate of the pairs, which is the slower camera's.
struct FirstPair {
  GstClockTime time;
  std::array<GstVideoInfo, 2> cameras;
};

// Where the cameras begin: the start in the synchronized recording, each camera's offset in frames of its
// own rate (read back from the nanoseconds the application handed on, media/CutFrameOffset.h), and the
// camera whose sound a launch with sound takes.
struct Positions {
  GstClockTime start;
  std::array<double, 2> frame_offsets;
  guint audio_source;
};

// The cameras' recordings: each camera's chapters in their order, and its own frame rate as a numerator and
// a denominator, which is the rate its offset counts frames at. An archive's sound is read from the
// selected camera's chapters, from that camera's offset (unit 26).
struct Recordings {
  std::array<std::vector<std::filesystem::path>, 2> chapters;
  std::array<std::pair<int, int>, 2> rates;
};

// A new run: nothing has come out, nothing has ended, nothing is said, no position is given. `first_pair`
// answers the first pair once the source has looked at it, which is before any picture leaves the source,
// and nothing before. The sources' side begins a run for each source it makes, before anything flows.
//
// `said` is whether the run's two records are said at all. They are not for a graph that prepares a
// stitching calibration and is retired for it (CalibrationRecord.h): its pictures are counted, because its
// source waits for them, and neither a picture nor its end is said, as the AMD launcher's passes say none.
void Begin(std::function<std::optional<FirstPair>()> first_pair, bool said = true);

// A seek put a new source where the old one stood (SeekSteps.h): a new run of pairs. The frame records
// count from nought again, and PicturesOut() with them: it is what the new source keeps its cameras open
// for. The first pair is the new source's to say, through `first_pair` as Begin()'s, and so is where the
// cameras begin. What came out before stays in the last record's number, and so do the tracks: the last
// record is of every run of pairs. An end that reached the sinks before the seek was the end of the run of
// pairs the seek leaves, and counts no longer: the last record is said for an end that comes behind the
// seek. Said by the sources' side when it makes a seek's source, before anything of it flows.
void Sought(std::function<std::optional<FirstPair>()> first_pair);

// Lets the source's function go without a word: the source it names is about to go, and the run goes on.
// What the function answered already stays until the next source is made. Said by the sources' side
// before it lets a source go at a seek.
void ForgetSource();
// Whether the record has a source's function to ask: from a Begin() or a Sought() that gave one until the
// last record is asked for or the source is forgotten. The function names its source by a plain pointer,
// so the record has to name none when that source goes: this is for the test that holds it.
bool NamesASource();

// The run's first pair, or nothing where the source has not looked at one yet. From a pad's first buffer
// on it always answers: a picture has come, so its pair is known. It does not answer while a sink changes
// its own state to PAUSED: a pipeline starts its sinks before its sources. Any thread.
std::optional<FirstPair> First();

// Where the cameras begin, as the sources' side was given it; nothing for a launch that gave no start and
// no offset, whose cameras begin at their first frames. Said by the sources' side before anything flows.
void Position(const Positions& positions);
std::optional<Positions> Positioned();

// The cameras' recordings, as the sources' side said them when it made its source, after it began the run;
// nothing for a run whose source said none.
void Recorded(Recordings recordings);
std::optional<Recordings> Recording();

// A picture reached the sinks, with this timestamp on its buffer: says its record, where the run's records
// are said, then counts it. One sink says this; called on that sink's streaming thread.
void PictureOut(GstClockTime timestamp);
// How many pictures have come out since the run began, or since the last seek's source was made. Any
// thread.
uint64_t PicturesOut();
// The objects a tracker put on a picture, for the last record's second number. Any thread.
void TrackObservations(uint64_t more);
// The stream's end reached the sinks.
void EndOut();
// The objects a detector put on a picture, for a detection benchmark's last record. Any thread.
void Detections(uint64_t more);
// From here on the launch is a detection benchmark's (DetectionBenchmark.h): a run that says its last
// record says the benchmark's after it, in the AMD launcher's words:
//   HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=N detections=M
// with the pictures that came out and the objects counted since the run began, a seek's runs of pairs
// together, as the run's own record counts them. It holds for every run of the process: the application
// asks for a benchmark's record once a launch, before a graph is made.
void ReportDetections();
// Whether the launch is a detection benchmark's. Any thread.
bool DetectionsReported();

// Says the last record, once, for a run that ended well and whose end reached the sinks, with a detection
// benchmark's last record after it in a launch that is one's, and lets the source's function go. A run that
// did not end in order says nothing, and neither does one that failed, whose end can reach the sinks all the
// same: the application ends the sources of a failed run too. Nor does a run whose records are not said:
// neither record is said of it. `ended_well` is the caller's word for the run. Called when the pipeline has
// stopped. `before` is a record the run says with its last one, ahead of it, or nothing: the pairs its
// stitcher dropped under a turn (TurnedOutput.h), which is said where the last record is and nowhere else.
void SayComplete(bool ended_well, const std::string& before = std::string());

} // namespace hm::application::amd::run
