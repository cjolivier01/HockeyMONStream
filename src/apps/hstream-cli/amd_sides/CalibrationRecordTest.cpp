// What the run's record says of a graph that prepares a calibration (CalibrationRecord.h): which of the
// three records a graph has, row by row and against the application's own rule for the graphs it makes
// again; what each record says and counts; a pass read from a pipeline the application's own functions
// shaped; the reference time read as the application reads it; and what each record's outputs are (unit
// 30b). No graph and no device.
// docs/gpu-backend-one-application-plan.md, units 30a and 30b.
#include <gst/gst.h>

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/utils.h"
#include "src/apps/hstream-cli/StitchFrameTimePlan.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationPairs.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"

namespace {
namespace calibration = hm::application::amd::calibration;
using calibration::Graph;
using calibration::Record;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails. With this variable set the
    // test ends at its first failure, and does not wait out what would fail after it.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

const char* Name(Record record) {
  switch (record) {
    case Record::kPlays:
      return "plays";
    case Record::kPrepares:
      return "prepares";
    case Record::kKept:
      return "kept";
  }
  return "?";
}

constexpr uint64_t kSecond = 1000000000;

void TestTheRows() {
  // Each row: paced, preparing, pass, where the sources begin, the reference; and the record.
  struct Row {
    Graph graph;
    Record record;
    const char* what;
  };
  const std::vector<Row> rows = {
      {{false, false, false, 0, 0}, Record::kPlays, "a graph that calibrates nothing"},
      {{true, false, false, 60 * kSecond, 0}, Record::kPlays, "a paced graph that calibrates nothing"},
      // Without `preparing` nothing else is read: the application says it for every graph that calibrates.
      {{false, false, true, 0, 0}, Record::kPlays, "a pass the application did not call preparing"},
      {{false, true, true, 0, 0}, Record::kPrepares, "the alignment's pass of a mask of a selected time"},
      {{false, true, true, 5246 * kSecond, 0}, Record::kPrepares, "the mask's pass, at the mask's place"},
      {{false, true, false, 0, 0},
       Record::kKept,
       "one pass at the recording's beginning, not paced: the graph is kept"},
      {{true, true, false, 0, 0}, Record::kPrepares, "the same pass, paced: playback gets a graph of its own"},
      {{false, true, false, 60 * kSecond, 0}, Record::kPrepares, "one pass that begins at a later start"},
      {{false, true, false, 1, 0}, Record::kPrepares, "one pass a nanosecond into the recording"},
      {{false, true, false, 30 * kSecond, static_cast<int64_t>(30 * kSecond)},
       Record::kPrepares,
       "one pass at a reference of its own"},
      {{false, true, false, 0, static_cast<int64_t>(30 * kSecond)},
       Record::kPrepares,
       "a reference that is not nought, whatever the sources' beginning"},
      {{false, true, false, 5246 * kSecond, -static_cast<int64_t>(kSecond)},
       Record::kPrepares,
       "a reference from the recording's end"},
      {{false, true, false, 0, -static_cast<int64_t>(5247 * kSecond)},
       Record::kPrepares,
       "a reference from the end that lands on the recording's beginning"},
  };
  for (const Row& row : rows) {
    const Record record = calibration::RecordOf(row.graph);
    Expect(record == row.record, std::string(row.what) + ": " + Name(record) + ", expected " + Name(row.record));
  }
}

void TestAgainstTheApplicationsRule() {
  // For a graph that prepares a calibration and is no pass, the record is kept exactly where the
  // application's rule names no pipeline to make again, for the stage of one pipeline an AMD launch has.
  int kept = 0, asked = 0;
  for (const bool paced : {false, true}) {
    for (const uint64_t start : {uint64_t{0}, uint64_t{1}, kSecond, 60 * kSecond}) {
      for (const int64_t reference :
           {int64_t{0}, int64_t{1}, static_cast<int64_t>(30 * kSecond), -int64_t{1}, -static_cast<int64_t>(kSecond)}) {
        const bool again =
            !hm::pipeline_internal::stitch_frame_rewind_candidates(start, reference, {{true, false, false}}, paced)
                 .empty();
        const Record record = calibration::RecordOf({paced, true, false, start, reference});
        ++asked;
        kept += record == Record::kKept;
        Expect(
            record == (again ? Record::kPrepares : Record::kKept),
            "paced " + std::to_string(paced) + ", start " + std::to_string(start) + ", reference " +
                std::to_string(reference) + ": " + Name(record));
        // A pass is retired whatever the rule says of its times, and a graph that calibrates nothing plays.
        Expect(calibration::RecordOf({paced, true, true, start, reference}) == Record::kPrepares, "a pass is retired");
        Expect(
            calibration::RecordOf({paced, false, false, start, reference}) == Record::kPlays, "no calibration plays");
      }
    }
  }
  Expect(
      asked == 40 && kept == 1,
      "of forty graphs one is kept: " + std::to_string(kept) + " of " + std::to_string(asked));
}

void TestWhatARecordSays() {
  Expect(
      calibration::SaysPictures(Record::kPlays) && calibration::SaysTheEnd(Record::kPlays),
      "a playing graph says both");
  Expect(
      !calibration::SaysPictures(Record::kPrepares) && !calibration::SaysTheEnd(Record::kPrepares),
      "a graph that is retired for its calibration says neither");
  Expect(calibration::SaysPictures(Record::kKept) && calibration::SaysTheEnd(Record::kKept), "a kept graph says both");
}

void TestThePairsThatCameOut() {
  // A stand-in for a stitcher that took three batches and handed on the third: an element that drops the
  // batches a case marks, between a watch's two probes. Two will not come.
  GstElement* stitcher = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make("identity", nullptr)));
  g_object_set(G_OBJECT(stitcher), "drop-buffer-flags", GST_BUFFER_FLAG_DROPPABLE, nullptr);
  const auto pairs = calibration::StitcherPairs::Watch(stitcher);
  Expect(pairs != nullptr, "the stand-in is watched");
  if (pairs) {
    gst_element_set_state(stitcher, GST_STATE_PLAYING);
    GstPad* sink = gst_element_get_static_pad(stitcher, "sink");
    gst_pad_send_event(sink, gst_event_new_stream_start("calibration-record-test"));
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_send_event(sink, gst_event_new_segment(&segment));
    for (const GstClockTime time : {GstClockTime{0}, GstClockTime{1}, GstClockTime{2}}) {
      GstBuffer* batch = gst_buffer_new();
      GST_BUFFER_PTS(batch) = time;
      if (time < 2)
        GST_BUFFER_FLAG_SET(batch, GST_BUFFER_FLAG_DROPPABLE);
      // The third batch leaves by a pad nothing is linked to, behind the watch's probe.
      gst_pad_chain(sink, batch);
    }
    gst_object_unref(sink);
    gst_element_set_state(stitcher, GST_STATE_NULL);
    Expect(
        pairs->Taken() == 3 && pairs->HandedOn() == 1 && pairs->NotHandedOn() == 2,
        "the stand-in's counts: " + std::to_string(pairs->Taken()) + " taken, " + std::to_string(pairs->HandedOn()) +
            " handed on, " + std::to_string(pairs->NotHandedOn()) + " not handed on");
    Expect(calibration::PairsOut(Record::kPlays, 1, pairs.get()) == 1, "a playing graph counts its pictures alone");
    Expect(calibration::PairsOut(Record::kPrepares, 1, pairs.get()) == 3, "a retired graph adds what will not come");
    Expect(calibration::PairsOut(Record::kKept, 1, pairs.get()) == 3, "and so does a kept one");
  }
  Expect(calibration::PairsOut(Record::kKept, 7, nullptr) == 7, "a stitcher that is not watched adds nothing");
  Expect(calibration::PairsOut(Record::kPrepares, 0, nullptr) == 0, "nor to nothing");
  gst_object_unref(stitcher);
}

// A pipeline as a structural file gives it, as far as the application's two functions look at it.
YAML::Node Pipeline() {
  return YAML::Load(
      "hmstitcher: {enable: 1, configure-only: 0, private-properties: {calibrate-field-mask: 1}}\n"
      "primary-gie: {enable: 1}\n"
      "sink0: {enable: 1, type: 4}\n"
      "sink1: {enable: 1, type: 1}\n"
      "hmaudio: {enable: 1}\n"
      "tests: {file-loop: 0}\n");
}

void TestAPass() {
  const auto pass = [](const YAML::Node& pipeline) {
    YAML::Node document;
    document["pipeline"] = pipeline;
    return calibration::PreparationPass(document);
  };
  auto read = pass(Pipeline());
  Expect(read.ok() && !*read, "a pipeline as it is configured is no pass");
  // The application's own shaping of a pass, with and without the mask.
  for (const bool mask : {false, true}) {
    YAML::Node pipeline = Pipeline();
    hm::pipeline_internal::configure_rink_mask_preparation_pipeline(pipeline, mask);
    read = pass(pipeline);
    Expect(read.ok() && *read, std::string("the application's pass ") + (mask ? "of the mask" : "of the alignment"));
  }
  // A calibration that is no pass: the stages a calibration switches off, and the scans' graph.
  YAML::Node only = Pipeline();
  hm::pipeline_internal::configure_stitching_calibration_pipeline(only, true);
  read = pass(only);
  Expect(read.ok() && !*read, "calibration-only is no pass");
  YAML::Node sampling = Pipeline();
  hm::pipeline_internal::configure_int8_sampling_pipeline(sampling);
  read = pass(sampling);
  Expect(read.ok() && !*read, "a sampling graph is no pass");
  // The key's own values.
  for (const auto& [text, expected] : std::vector<std::pair<std::string, int>>{
           {"1", 1},
           {"0", 0},
           {"true", 1},
           {"false", 0},
           {"2", 1},
           {"~", 0},
           {"[1]", -1},
           {"{a: 1}", -1},
           {"yes!", -1}}) {
    YAML::Node pipeline = Pipeline();
    pipeline["hmstitcher"]["private-properties"]["mask-preparation"] = YAML::Load(text);
    read = pass(pipeline);
    Expect(
        expected < 0 ? !read.ok() : read.ok() && *read == (expected == 1),
        "mask-preparation: " + text + (read.ok() ? std::string(*read ? " is a pass" : " is no pass") : " is refused"));
    if (expected < 0)
      Expect(
          read.status().message() ==
              "pipeline.hmstitcher.private-properties.mask-preparation must be a number or a truth value",
          "mask-preparation: " + text + " is refused by the key's name: " + std::string(read.status().message()));
  }
  read = calibration::PreparationPass(YAML::Load("{}"));
  Expect(read.ok() && !*read, "a document without a pipeline is no pass");
  read = calibration::PreparationPass(YAML::Load("pipeline: {hmstitcher: 3}"));
  Expect(read.ok() && !*read, "nor is one whose stitcher has no settings");
}

void TestTheReference() {
  const auto reference = [](const std::string& yaml) { return calibration::ReferenceTime(YAML::Load(yaml)); };
  auto read = reference("{}");
  Expect(read.ok() && *read == 0, "a document without a reference: nought");
  read = reference("stitching: {enabled: true}");
  Expect(read.ok() && *read == 0, "a stitching without one: nought");
  // Every spelling is the shared reader's.
  for (const char* time : {"00:00:00", "00:00:30", "-00:00:01", "00:04:30.250", "-00:01:00.500", "10:00:00"}) {
    read = reference(std::string("stitching: {stitch_frame_time: \"") + time + "\"}");
    Expect(
        read.ok() && *read == hm::stitch_frame_time_to_nanoseconds(time),
        std::string("the reference ") + time + ": " +
            (read.ok() ? std::to_string(*read) : std::string(read.status().message())));
  }
  read = reference("stitching: {stitch_frame_time: \"00:00:30\"}");
  Expect(read.ok() && *read == static_cast<int64_t>(30 * kSecond), "thirty seconds are thirty seconds");
  read = reference("stitching: {stitch_frame_time: \"-00:00:01\"}");
  Expect(read.ok() && *read == -static_cast<int64_t>(kSecond), "a second from the end is negative");
  // What the application refuses: what is no scalar by the key's name, and a scalar that is no time in the
  // shared reader's words.
  const std::string scalar = "stitching.stitch_frame_time must be a scalar HH:MM:SS or HH:MM:SS.mmm value";
  for (const auto& [yaml, words] : std::vector<std::pair<std::string, std::string>>{
           {"stitching: {stitch_frame_time: [1]}", scalar},
           {"stitching: {stitch_frame_time: {a: 1}}", scalar},
           {"stitching: {stitch_frame_time: ~}", scalar},
           {"stitching: {stitch_frame_time: soon}",
            "Invalid stitching.stitch_frame_time: Expected HH:MM:SS or HH:MM:SS.mmm: soon"},
           {"stitching: {stitch_frame_time: \"-00:01:00.5\"}",
            "Invalid stitching.stitch_frame_time: Expected HH:MM:SS or HH:MM:SS.mmm: 00:01:00.5"}}) {
    read = reference(yaml);
    Expect(
        !read.ok() && read.status().message() == words,
        "refused: " + yaml + ": " + (read.ok() ? std::string("read") : std::string(read.status().message())));
  }
}

// The record of the graph the application is making: the two words it last said at the sinks, with the
// document's pass and reference and the launch's start.
void TestTheGraphBeingMade() {
  const auto document = [](bool pass, const char* reference) {
    YAML::Node made;
    YAML::Node pipeline = Pipeline();
    if (pass)
      hm::pipeline_internal::configure_rink_mask_preparation_pipeline(pipeline, false);
    made["pipeline"] = pipeline;
    if (reference)
      made["stitching"]["stitch_frame_time"] = reference;
    return made;
  };
  const auto record = [&](bool paced, bool preparing, const YAML::Node& made, uint64_t start) {
    calibration::SinksWereTold(paced, preparing);
    return calibration::RecordOfTheGraphBeingMade(made, start);
  };
  struct Row {
    bool paced, preparing, pass;
    const char* reference;
    uint64_t start;
    Record record;
    const char* what;
  };
  const std::vector<Row> rows = {
      {false, false, false, "00:00:00", 0, Record::kPlays, "nothing is prepared"},
      {true, false, true, "00:00:30", 60 * kSecond, Record::kPlays, "nothing is prepared, whatever the document holds"},
      {false, true, true, "00:00:00", 0, Record::kPrepares, "a pass"},
      {false, true, true, nullptr, 60 * kSecond, Record::kPrepares, "a pass of a launch that begins later"},
      {false, true, false, "00:00:00", 0, Record::kKept, "one pass at the recording's beginning, not paced"},
      {false, true, false, nullptr, 0, Record::kKept, "the same with no reference in the document"},
      {true, true, false, "00:00:00", 0, Record::kPrepares, "the same, paced: made again"},
      {false, true, false, "00:00:00", 60 * kSecond, Record::kPrepares, "one pass of a launch that begins later"},
      {false, true, false, "00:00:00", 1, Record::kPrepares, "a nanosecond later"},
      {false, true, false, "00:00:30", 0, Record::kPrepares, "one pass with a reference of its own"},
      {false, true, false, "-00:00:01", 0, Record::kPrepares, "one pass with a reference from the end"},
  };
  for (const Row& row : rows) {
    const auto read = record(row.paced, row.preparing, document(row.pass, row.reference), row.start);
    Expect(
        read.ok() && *read == row.record,
        std::string("the graph being made, ") + row.what + ": " +
            (read.ok() ? Name(*read) : std::string(read.status().message())));
    // The same graph by its parts.
    const auto pass = calibration::PreparationPass(document(row.pass, row.reference));
    const auto reference = calibration::ReferenceTime(document(row.pass, row.reference));
    Expect(
        pass.ok() && reference.ok() && read.ok() &&
            *read == calibration::RecordOf({row.paced, row.preparing, *pass, row.start, *reference}),
        std::string("and it is RecordOf of its parts: ") + row.what);
  }
  // The words are the ones last said.
  calibration::SinksWereTold(false, true);
  calibration::SinksWereTold(false, false);
  auto read = calibration::RecordOfTheGraphBeingMade(document(true, "00:00:00"), 0);
  Expect(read.ok() && *read == Record::kPlays, "the words last said decide");
  // A graph that prepares nothing reads nothing of its document; one that prepares refuses what does not read.
  YAML::Node unread = document(false, nullptr);
  unread["stitching"]["stitch_frame_time"] = "soon";
  read = record(false, false, unread, 0);
  Expect(read.ok() && *read == Record::kPlays, "a reference that is no time, where nothing is prepared");
  read = record(false, true, unread, 0);
  Expect(!read.ok(), "and where a calibration is prepared it is refused");
  YAML::Node marked = document(false, "00:00:00");
  marked["pipeline"]["hmstitcher"]["private-properties"]["mask-preparation"] = YAML::Load("[1]");
  read = record(false, true, marked, 0);
  Expect(!read.ok(), "a pass's mark that does not read is refused where a calibration is prepared");
  calibration::SinksWereTold(false, false);

  // The record of the graph the sources' side began, for the sides that are asked next.
  Expect(calibration::RecordOfTheGraph() == Record::kPlays, "before any graph was begun: it plays");
  for (const Record began : {Record::kPrepares, Record::kKept, Record::kPlays}) {
    calibration::GraphBegan(began);
    Expect(calibration::RecordOfTheGraph() == began, std::string("the graph that began: ") + Name(began));
  }
}

void TestWhatTheOutputsAre() {
  // Each record's outputs, a row a record: whether they take pictures, and whether the game's calibration
  // stands when the graph is made.
  struct Row {
    Record record;
    bool open, calibrated_when_made;
  };
  const Row rows[] = {
      {Record::kPlays, true, true},
      {Record::kPrepares, false, false},
      {Record::kKept, true, false},
  };
  for (const Row& row : rows) {
    const calibration::Outputs outputs = calibration::OutputsOf(row.record);
    Expect(outputs.open == row.open, std::string("the outputs take pictures: ") + Name(row.record));
    Expect(
        outputs.calibrated_when_made == row.calibrated_when_made,
        std::string("the calibration stands when the graph is made: ") + Name(row.record));
    // A graph whose pictures are not said writes and shows none of them, and one that says them shows them:
    // the two rules name the same graphs.
    Expect(
        outputs.open == calibration::SaysPictures(row.record),
        std::string("outputs are open where pictures are said: ") + Name(row.record));
    // A closed graph reads nothing of the game for an output, so it never needs the calibration to stand.
    Expect(outputs.open || !outputs.calibrated_when_made, std::string("closed reads nothing: ") + Name(row.record));
  }
  // A graph made by the rule's own parts: one pass in a graph that is made again closes its outputs, and the
  // graph the application keeps opens them before its calibration stands.
  const Graph made_again{true, true, false, 0, 0};
  const Graph kept{false, true, false, 0, 0};
  const Graph pass{false, true, true, 0, 0};
  const Graph plays{true, false, false, 0, 0};
  Expect(!calibration::OutputsOf(calibration::RecordOf(made_again)).open, "a paced graph that calibrates: closed");
  Expect(!calibration::OutputsOf(calibration::RecordOf(pass)).open, "a pass: closed");
  Expect(
      calibration::OutputsOf(calibration::RecordOf(kept)).open &&
          !calibration::OutputsOf(calibration::RecordOf(kept)).calibrated_when_made,
      "an unpaced graph that calibrates at the recording's beginning: open, before its calibration");
  Expect(
      calibration::OutputsOf(calibration::RecordOf(plays)).open &&
          calibration::OutputsOf(calibration::RecordOf(plays)).calibrated_when_made,
      "a graph that calibrates nothing: open, on a calibration that stands");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  TestTheRows();
  TestAgainstTheApplicationsRule();
  TestWhatARecordSays();
  TestThePairsThatCameOut();
  TestAPass();
  TestTheReference();
  TestTheGraphBeingMade();
  TestWhatTheOutputsAre();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
