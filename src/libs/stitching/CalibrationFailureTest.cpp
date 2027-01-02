#include "hstream/src/libs/stitching/CalibrationFailureProtocol.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "hstream/src/libs/stitching/CalibrationFrameExif.h"

namespace failure = hm::stitching::failure;
namespace {
void check(bool value, const char* message) {
  if (!value) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
failure::Context context(int width = 8192) {
  failure::Context value;
  value.matcher = "akaze-hamming";
  value.mapping_backend = "opencv-magsac";
  value.projection = "rectilinear";
  value.frame_count = 4;
  value.control_point_limit = value.default_control_point_limit = 1500;
  value.max_output_width = width;
  value.camera = value.default_camera = {"gopro-mission-1", 127.2, 95};
  value.calibration_required = true;
  value.calibration_start_stage = "input";
  return value;
}
const std::string binding(64, 'a'), invocation(32, 'b');
void scope(failure::Session& session, unsigned generation, const failure::Context& value) {
  const auto start = failure::ScopeRecord(binding, invocation, generation, 0, 1);
  const auto record = failure::ContextRecord(binding, invocation, generation, value);
  check(start.ok() && record.ok(), "Context must serialize");
  check(session.Record(*start).ok() && session.Record(*record).ok(), "Bound context must round-trip");
}
void line(failure::Session& session, const std::string& value) {
  check(session.Record(value).ok(), "Evidence rejected");
}
bool has(const std::string& value, const std::string& part) {
  return value.find(part) != std::string::npos;
}
} // namespace
int main() {
  failure::Session session(binding);
  scope(session, 1, context());
  line(session, "Cuda failure: status=2");
  line(session, "ERROR from hmstitcher_conv0: failed to activate bufferpool");
  line(
      session,
      "HSTREAM_CALIBRATION stage=calibration status=failed message=Pipeline failed during stitching calibration");
  for (int i = 0; i < 30; ++i)
    line(session, "INTERNAL: noisy teardown " + std::to_string(i));
  auto result = session.Analyze("INTERNAL: App run failed");
  check(
      result.category == "cuda-oom-input-pool" && result.cause_generation == 1 &&
          has(result.action, "try 4096 pixels (half)") && has(result.action, "does not reduce the pre-stitch"),
      "Input-pool OOM or width guidance lost");
  check(result.evidence.size() == 6 && result.applicability == "calibration", "Evidence bound/applicability changed");
  scope(session, 2, context(16384));
  line(session, "HSTREAM_CALIBRATION stage=calibration status=complete");
  line(session, "HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback could not restart");
  line(session, "CUDA error at cudaBlend.cu:875: out of memory");
  result = session.Analyze("App run failed");
  check(
      result.category == "cuda-oom-blender" && result.cause_generation == 2 &&
          result.applicability == "playback-restart" && result.solve_outcome == "complete" &&
          result.restart_outcome == "failed" && has(result.action, "try 8192 pixels (half)"),
      "Solve completion must not suppress restart failure");
  line(session, "HSTREAM_CALIBRATION stage=playback-restart status=complete");
  result = session.Analyze("PERMISSION_DENIED: archive publication failed");
  check(result.applicability == "none", "Completed solve/restart must defeat unrelated later output errors");

  session = failure::Session(binding);
  scope(session, 1, context());
  line(session, "Rejected calibrated MAGSAC hypothesis 1: FAILED_PRECONDITION: unsafe canvas extent");
  line(session, "ERROR: first no-progress watchdog expired");
  line(session, "Cuda failure: status=2");
  scope(session, 2, context(4096));
  line(session, "HSTREAM_ONNX_FALLBACK provider=cpu reason=cuda-out-of-memory model=/private/model.onnx");
  line(session, "ERROR: later no-progress watchdog expired");
  result = session.Analyze("INTERNAL: App run failed");
  check(
      result.category == "watchdog" && has(result.reported_cause, "first") && result.cause_generation == 1 &&
          result.rejected_hypotheses == 1,
      "Fallback/generation must preserve first watchdog and counters");
  line(session, "Cuda failure: status=2");
  result = session.Analyze("INTERNAL: App run failed");
  check(
      result.category == "cuda-oom" && result.cause_generation == 2 && has(result.action, "do not reduce it further"),
      "Fresh OOM must outrank watchdog with its own context");

  session = failure::Session(binding);
  scope(session, 1, context());
  line(session, "Cuda failure: status=2");
  scope(session, 2, context(2048));
  line(session, "ERROR from hmstitcher_conv0: failed to activate bufferpool");
  result = session.Analyze("App run failed");
  check(
      result.category == "cuda-oom" && result.cause_generation == 1,
      "Different generations must not combine allocation flags");
  line(session, "HSTREAM_ONNX_FALLBACK provider=cpu reason=cuda-out-of-memory model=/private/model.onnx");
  line(session, "FAILED_PRECONDITION: No stitching calibration frame pair produced usable matches");
  result = session.Analyze("App run failed");
  check(
      result.category == "overlap" && !has(result.reported_cause, "CUDA"),
      "Recovered OOM must not mask later model/geometry failure");

  for (const int width : {0, 16384, 8192, 6000, 4096, 2048, 16385}) {
    failure::Session sample(binding);
    scope(sample, 1, context(width));
    line(sample, "Cuda failure: status=2");
    const auto advice = sample.Analyze("failed").action;
    check(width != 0 || has(advice, "was Auto"), "Auto width changed");
    check(width != 6000 || has(advice, "4096 pixels (the lowest reasonable value)"), "Width floor changed");
    check(width != 16385 || has(advice, "8192 pixels (half, rounded down)"), "Odd width rounding changed");
    check(width > 4096 || !has(advice, "try 2048"), "Advice crossed existing width floor");
  }
  auto selected = context();
  selected.control_point_limit = 250;
  selected.camera_differs_from_defaults = true;
  selected.camera.configuration = "gopro-hero-11";
  session = failure::Session(binding);
  scope(session, 1, selected);
  result = session.Analyze("No stitching calibration frame pair produced a usable solution");
  check(
      result.category == "selected-geometry" && has(result.action, "CP limit is 250") &&
          has(result.action, "gopro-hero-11"),
      "Frozen selected/default guidance changed");
  for (const auto& error :
       {"NOT_FOUND: HM_NONA is not executable: /bad/nona",
        "PERMISSION_DENIED: publish stitch artifact failed",
        "INVALID_ARGUMENT: unsafe canvas extent"}) {
    result = session.Analyze(error);
    check(
        result.reported_cause == error && result.category != "selected-geometry",
        "Specific final cause must outrank generic selected-settings fallback");
  }

  session = failure::Session(binding);
  line(session, *failure::ScopeRecord(binding, invocation, 1, 0, 1));
  line(session, "Cuda failure: status=2");
  line(session, *failure::ContextRecord(binding, invocation, 1, context(16384)));
  line(session, "HSTREAM_CALIBRATION stage=calibration status=failed message=App run failed");
  result = session.Analyze("App run failed");
  check(
      result.category == "cuda-oom" && result.cause_generation == 0 &&
          result.configuration == "Native launch context unavailable" && !has(result.action, "16384"),
      "Pre-context cause inherited later configuration guidance");
  line(session, *failure::ScopeRecord(binding, invocation, 2, 0, 1));
  line(session, "ERROR from hmstitcher_conv0: failed to activate bufferpool");
  result = session.Analyze("App run failed");
  check(result.category == "cuda-oom", "Unbound evidence combined allocation flags across generations");

  session = failure::Session(binding);
  scope(session, 1, selected);
  line(session, *failure::ScopeRecord(binding, invocation, 2, 0, 1));
  result = session.Analyze("No stitching calibration frame pair produced a usable solution");
  check(
      result.cause_generation == 0 && result.category != "selected-geometry" &&
          result.configuration == "Native launch context unavailable",
      "Missing successor context inherited preceding configuration");

  session = failure::Session(binding);
  scope(session, 1, context());
  line(session, "HSTREAM_CALIBRATION stage= status=failed message=ignored");
  check(session.Analyze("failed").solve_outcome == "not-observed", "Empty stage mutated native outcome");
  line(session, "HSTREAM_CALIBRATION stage=calibration status=complete");
  line(session, "HSTREAM_CALIBRATION stage=playback-restart status=started");
  line(session, "HSTREAM_CALIBRATION stage=playback-restart status=skipped");
  result = session.Analyze("PERMISSION_DENIED: archive publication failed");
  check(
      result.restart_outcome == "pending" && result.applicability == "none",
      "Missing restart completion was inferred as failure");
  line(session, "HSTREAM_CALIBRATION stage=playback-restart status=failed message=Could not resume playback");
  check(
      session.Analyze("App run failed").stage == "Restarting playback",
      "Restart failure retained the preceding solve stage");
  line(session, "HSTREAM_CALIBRATION stage=playback-restart status=complete");
  line(session, "HSTREAM_CALIBRATION stage=calibration status=complete");
  check(session.Analyze("failed").restart_outcome == "complete", "Late solve completion reset completed restart");

  // Native progress includes substeps that are not separate rows in the main
  // calibration dialog. They must still replace the preceding failed stage.
  for (const auto& [stage, label] : std::map<std::string, std::string>{
           {"input", "Wait for synchronized camera frames"},
           {"orientation", "Find the ice rink and orient cameras"},
           {"features", "Look for control points"},
           {"matching", "Match control points"},
           {"optimizer", "Run panorama optimizer (autooptimiser)"},
           {"projection", "Apply panorama projection"},
           {"leveling", "Optionally level the rink"},
           {"canvas", "Build stitch maps and panorama"},
           {"rink-mask", "Find the ice surface"},
           {"materialize", "Prepare selected calibration frames"}}) {
    session = failure::Session(binding);
    scope(session, 1, context());
    line(session, "HSTREAM_CALIBRATION stage=optimizer status=started");
    line(session, "HSTREAM_CALIBRATION stage=optimizer status=complete");
    line(session, "HSTREAM_CALIBRATION stage=" + stage + " status=started");
    line(session, "HSTREAM_CALIBRATION stage=calibration status=failed message=Native substep failed");
    result = session.Analyze("App run failed");
    check(result.stage == label && result.solve_outcome == "failed", "Native calibration substep was ignored");
  }

  session = failure::Session(binding);
  scope(session, 1, context());
  line(session, std::string(65000, 'x') + " INVALID_ARGUMENT: unsafe canvas extent");
  result = session.Analyze("App run failed");
  check(
      result.category == "unsafe-geometry" && result.reported_cause.size() == 4096 &&
          result.evidence.front().size() == 4096,
      "Display truncation ran before full bounded evidence classification");

  session = failure::Session(binding);
  scope(session, 1, context());
  check(!session.Record(std::string(failure::kContextPrefix) + "{}").ok(), "Malformed context accepted");
  check(
      !session.Record("HSTREAM_CALIBRATION stage=calibration status=failed message=original native failure").ok(),
      "Protocol rejection was not permanent");
  result = session.Analyze("App run failed");
  check(
      result.solve_outcome == "failed" && result.reported_cause == "original native failure" &&
          result.configuration == "Native launch context unavailable",
      "Optional malformed protocol replaced the original outcome");

  const auto good = *failure::ScopeRecord(binding, invocation, 1, 0, 1);
  session = failure::Session(binding);
  check(session.Record(good).ok() && !session.Record(good).ok(), "Repeated scope accepted");
  session = failure::Session(binding);
  auto duplicate = good;
  duplicate.insert(duplicate.find('{') + 1, "\"version\":1,");
  check(!session.Record(duplicate).ok(), "Duplicate JSON fields accepted");
  session = failure::Session(binding);
  check(
      !session.Record(*failure::ScopeRecord(std::string(64, 'c'), invocation, 1, 0, 1)).ok(),
      "Foreign binding accepted");
  session = failure::Session(binding);
  line(session, good);
  check(
      !session.Record(*failure::ScopeRecord(binding, std::string(32, 'd'), 2, 0, 1)).ok(),
      "Second invocation accepted");
  session = failure::Session(binding);
  check(!session.Record(*failure::ContextRecord(binding, invocation, 1, context())).ok(), "Unscoped context accepted");
  session = failure::Session(binding);
  check(
      !session.Record(*failure::ScopeRecord(binding, invocation, 1, 0, 2)).ok(),
      "Ambiguous multiple instances accepted");
  // A line the session does not read. The pipeline answers its operator on the output the analysis reads: the
  // reply to a graph read, which the desktop's Pipeline tab and the web page ask for by themselves in every
  // session, is one line, and for a Program pipeline with a preview peer it is 76,461 bytes, more than
  // kMaximumLineBytes. It is no record and no evidence. The session passes it over and is as it was, so a run
  // has the verdict and the report it has without the line, wherever the line falls. While such a line was
  // refused, the refusal took the verdict from every record after it: a Program run that failed once its graph
  // had been read had no diagnosis in the browser, and in the window a report without its configuration.
  {
    // The reply as the pipeline writes it, of exactly `size` bytes. Its elements are named for the stitcher's
    // input conversion, which the evidence filter looks for.
    const auto graph_reply = [](std::size_t size) {
      std::string reply =
          "HSTREAM_PIPELINE_INSPECTOR {\"version\":1,\"kind\":\"graph\",\"requestId\":4308727222744075,"
          "\"status\":\"ok\",\"stage\":0,\"generation\":3,\"nodes\":[";
      const std::string element =
          "{\"id\":\"0:8:pipeline/16:processing_bin_0/16:hmstitcher_conv0\",\"appIndex\":0,"
          "\"path\":\"8:pipeline/16:processing_bin_0/16:hmstitcher_conv0\","
          "\"parentId\":\"0:8:pipeline/16:processing_bin_0\",\"name\":\"hmstitcher_conv0\","
          "\"factory\":\"nvvideoconvert\",\"type\":\"Gstnvvideoconvert\",\"state\":\"PLAYING\",\"bin\":false},";
      // The last element's name takes what is left of the size.
      const std::string last = "{\"id\":\"0:8:pipeline\",\"name\":\"pipeline", end = "\"}],\"edges\":[]}";
      while (reply.size() + element.size() + last.size() + end.size() <= size)
        reply += element;
      reply += last;
      reply.append(size - reply.size() - end.size(), '0');
      return reply + end;
    };
    // A line that is everything the analysis acts on when it reads it: the solve's failure with its message, an
    // out-of-memory failure of the stitcher's input pool, the watchdog.
    const auto loud = [](std::size_t size) {
      std::string text =
          "HSTREAM_CALIBRATION stage=calibration status=failed message=Cuda failure: status=2 from "
          "hmstitcher_conv0: failed to activate bufferpool; no-progress watchdog expired ";
      return text + std::string(size - text.size(), 'x');
    };
    const std::size_t measured = 76461, megabyte_size = std::size_t(1) << 20;
    const std::string graph = graph_reply(measured), megabyte = graph_reply(megabyte_size);
    const std::string over = loud(failure::kMaximumLineBytes + 1), within = loud(failure::kMaximumLineBytes);
    check(
        graph.size() == measured && megabyte.size() == megabyte_size && over.size() == failure::kMaximumLineBytes + 1 &&
            within.size() == failure::kMaximumLineBytes,
        "The long-line fixtures do not have their sizes");
    // The output of a first Program Play that solved, made its ice mask and restarted, in the order a run on
    // the GPU host printed it: three configuration generations, the second's context after a line of its own.
    auto solving = context(0);
    solving.mapping_backend = "nona";
    solving.projection = "general-panini";
    solving.camera = solving.default_camera = {"auto", 108, 90};
    solving.camera_differs_from_defaults = true;
    auto masking = solving;
    masking.calibration_start_stage = "rink-mask";
    auto playing = masking;
    playing.calibration_required = false;
    const auto played = [&](bool restart_failed) {
      std::vector<std::string> output{
          *failure::ScopeRecord(binding, invocation, 1, 0, 1),
          *failure::ContextRecord(binding, invocation, 1, solving),
          "reason: depends on invalid upstream item \"autooptimiser_out.pto\"",
          "HSTREAM_CALIBRATION stage=input status=started message=Waiting for synchronized frames from both cameras",
          "HSTREAM_CALIBRATION stage=input status=complete message=Captured synchronized frames from both cameras",
          "HSTREAM_CALIBRATION stage=orientation status=started message=Loading the configured camera orientation",
          "HSTREAM_CALIBRATION stage=orientation status=complete message=Camera orientation is configured",
          "HSTREAM_CALIBRATION stage=features status=started message=Looking for control points in 4 synchronized "
          "camera frame pairs",
          "HSTREAM_CALIBRATION stage=features status=complete message=Control points found in 4/4 synchronized "
          "camera frame pairs",
          "HSTREAM_CALIBRATION stage=matching status=started message=Selecting and validating control-point matches",
          "HSTREAM_CALIBRATION stage=matching status=complete message=Matched candidates from 1252 usable control "
          "points across 4/4 frame pairs)",
          "Trying pooled stitching calibration across 4 frame pairs with 1252 selected control points",
          "HSTREAM_CALIBRATION stage=optimizer status=started message=Preparing and running panorama optimizer "
          "(autooptimiser)",
          "Written output to autooptimiser_out.pto",
          "HSTREAM_CALIBRATION stage=optimizer status=complete message=Panorama alignment optimized",
          "HSTREAM_CALIBRATION stage=projection status=started message=Applying General Panini projection",
          "Written output to .autooptimiser_out.projection.pto",
          "HSTREAM_CALIBRATION stage=projection status=complete message=Projection-aware canvas and crop are ready",
          "HSTREAM_CALIBRATION stage=leveling status=started message=Waiting for optional rink leveling",
          "HSTREAM_CALIBRATION stage=leveling status=complete message=Rink leveling skipped",
          "HSTREAM_CALIBRATION stage=canvas status=started message=Building stitch maps and panorama preview",
          "Native stitch render declined (Hugin cannot transform panorama pixels next to the image of camera 0 at "
          "panorama pixel (160, 0)); rendering with nona and enblend",
          "enblend: info: loading next image: mapping_0000.tif 1/1",
          "enblend: info: loading next image: mapping_0001.tif 1/1",
          "enblend: info: writing final output",
          "HSTREAM_CALIBRATION stage=canvas status=complete message=Stitch maps and panorama preview are ready",
          *failure::ScopeRecord(binding, invocation, 2, 0, 1),
          "Rink mask cannot be reused: FAILED_PRECONDITION: Field mask was generated with a different rink mask "
          "frame time",
          *failure::ContextRecord(binding, invocation, 2, masking),
          "HSTREAM_CALIBRATION stage=rink-mask status=started message=Preparing mask at recording time 59.005 "
          "seconds (-00:00:01)",
          "HSTREAM_CALIBRATION stage=rink-mask status=started message=Looking for the ice surface in the stitched "
          "panorama",
          "HSTREAM_CALIBRATION stage=rink-mask status=complete message=Ice surface calibration is ready",
          "HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching and ice mask preparation are "
          "complete",
          *failure::ScopeRecord(binding, invocation, 3, 0, 1),
          *failure::ContextRecord(binding, invocation, 3, playing),
          "** INFO: <bus_callback:392>: Pipeline running"};
      if (restart_failed) {
        output.push_back("HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback could not restart");
        output.push_back("CUDA error at cudaBlend.cu:875: out of memory");
      } else {
        output.push_back(
            "HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted after ice mask "
            "preparation");
      }
      return output;
    };
    // Reads `output` with `extra`, if any, put before the line at `place` (after the last line for its size).
    const auto session_of = [](const std::vector<std::string>& output, const std::string* extra, std::size_t place) {
      failure::Session run(binding);
      for (std::size_t index = 0; index <= output.size(); ++index) {
        if (extra && index == place)
          check(run.Record(*extra).ok(), "A line over the bound that is no record was refused");
        if (index < output.size())
          check(run.Record(output[index]).ok(), "A line of the run's own output was refused");
      }
      return run;
    };
    const auto same = [](const failure::Diagnosis& a, const failure::Diagnosis& b) {
      return a.category == b.category && a.stage == b.stage && a.configuration == b.configuration &&
          a.reported_cause == b.reported_cause && a.explanation == b.explanation && a.action == b.action &&
          a.rendered_text == b.rendered_text && a.solve_outcome == b.solve_outcome &&
          a.restart_outcome == b.restart_outcome && a.applicability == b.applicability &&
          a.cause_generation == b.cause_generation && a.rejected_hypotheses == b.rejected_hypotheses &&
          a.rejected_candidates == b.rejected_candidates && a.evidence == b.evidence;
    };
    for (const bool restart_failed : {false, true}) {
      const auto output = played(restart_failed);
      // What the two readers of a session give the analysis: the web's helper the supervisor's empty message
      // for a pipeline that was ended, the window the pipeline's own last words.
      const std::string terminal = restart_failed ? "INTERNAL: App run failed" : "";
      const auto alone = session_of(output, nullptr, 0);
      const auto report = alone.Analyze(terminal);
      // A cause the launch's owner names is attributed to the generation the evidence was last recorded under,
      // and to whether that generation had its context by then: the report of such a cause needs both.
      const std::string named_cause = "INVALID_ARGUMENT: unsafe canvas extent";
      const auto named = alone.Analyze(named_cause);
      check(has(named.configuration, "NONA"), "A cause the owner names is not reported with the launch's context");
      // Where the restart failed for the blender's memory, that failure overrides a named cause:
      // the report of the named cause is then the ending's own, and does not depend on the pair.
      check(
          !restart_failed || same(named, report),
          "In the failed-restart ending the named cause's report is not the ending's own");
      check(alone.has_verdict() && alone.records().size() == 3, "The run's own output must leave a verdict");
      if (restart_failed)
        // The report that needs its context: the advice is for the width the launch resolved.
        check(
            report.applicability == "playback-restart" && report.category == "cuda-oom-blender" &&
                report.cause_generation == 3 && has(report.action, "Max stitched width was Auto") &&
                has(report.configuration, "NONA"),
            "The failed restart of the long-line fixture is not reported with its context");
      else
        // What lets the web keep the calibration of a run that was ended while it played.
        check(
            report.applicability == "none" && report.solve_outcome == "complete" &&
                report.restart_outcome == "complete" && report.stage == "Find the ice surface",
            "The run that was ended while it played is not reported as solved and restarted");
      for (const std::string* extra : {&graph, &megabyte, &over}) {
        for (std::size_t place = 0; place <= output.size(); ++place) {
          const auto run = session_of(output, extra, place);
          check(
              run.has_verdict() && run.error().empty() && run.invocation() == alone.invocation() &&
                  run.records() == alone.records(),
              "A line over the bound that is no record took the verdict or changed the session's records");
          check(
              same(run.Analyze(terminal), report),
              "A line over the bound that is no record changed the report of the run");
          check(
              same(run.Analyze(named_cause), named),
              "A line over the bound that is no record changed the report of a cause the owner names");
        }
      }
    }
    // The bound is the line's length without its line end, and a line within it is read: the same words then
    // are the solve's failure.
    const auto output = played(false);
    for (const std::string& line_read : {within, within + "\r"}) {
      auto run = session_of(output, nullptr, 0);
      check(run.Record(line_read).ok(), "A line of exactly the bound was refused");
      result = run.Analyze("");
      check(
          result.solve_outcome == "failed" && result.category == "cuda-oom-input-pool" &&
              result.applicability == "calibration",
          "A line of exactly the bound was not read as evidence");
    }
    // Without a binding, as for a launcher that prints no records, the window keeps its own fallback context
    // only while the session has no error: the line is passed over there too.
    failure::Session unbound;
    check(
        unbound.Record(graph).ok() && unbound.error().empty() && unbound.Record("Cuda failure: status=2").ok() &&
            unbound.Analyze("failed").category == "cuda-oom",
        "A session without a binding did not pass a line over the bound over");
    // The pair in its other direction. A line over the bound straight after a scope record whose
    // context has not come: a cause the owner names stays without a generation.
    {
      failure::Session open(binding);
      scope(open, 1, context());
      line(open, *failure::ScopeRecord(binding, invocation, 2, 0, 1));
      const std::string cause = "INVALID_ARGUMENT: unsafe canvas extent";
      const auto before = open.Analyze(cause);
      check(before.cause_generation == 0, "A cause named after a scope record without its context has a generation");
      check(
          open.Record(graph).ok() && same(open.Analyze(cause), before),
          "A line over the bound after a scope record gave its generation a context");
    }
    // What stays refused, for good. A NUL, in a line of any length: in a short line, among the first 65,536
    // bytes of a graph reply, and as that reply's last byte, past the bound.
    std::string nul = "ordinary output";
    nul[8] = '\0';
    std::string long_nul = graph;
    long_nul[graph.size() / 2] = '\0';
    std::string last_nul = graph;
    last_nul.back() = '\0';
    // A record's prefix on a line over the record's bound, and either record's prefix on a line over the line's
    // bound: a record is never passed over, so a line cannot hide one from the session by its length.
    const std::string long_record =
        std::string(failure::kContextPrefix) + std::string(failure::kMaximumRecordBytes, 'x');
    const std::string longer_record = std::string(failure::kScopePrefix) + graph;
    const std::string longer_context = std::string(failure::kContextPrefix) + graph;
    for (const std::string& refused :
         std::vector<std::string>{nul, long_nul, last_nul, long_record, longer_record, longer_context}) {
      auto run = session_of(output, nullptr, 0);
      check(!run.Record(refused).ok(), "A NUL or a record over its bound was accepted or passed over");
      check(
          !run.has_verdict() && !run.error().empty() && !run.Record("ordinary output").ok(),
          "The refusal of a NUL or of a record over its bound was not permanent");
      // A session that has refused a record still reads what follows as evidence no context explains, and
      // still reads nothing of a line over the bound.
      const auto before = run.Analyze("");
      check(!run.Record(over).ok(), "A session that has refused a record must answer every line with its refusal");
      check(same(run.Analyze(""), before), "A line over the bound was read as evidence after a refusal");
      check(
          !run.Record(within).ok() && run.Analyze("").solve_outcome == "failed",
          "A line within the bound was not read as evidence after a refusal");
    }
  }
  check(
      !failure::IsCudaOutOfMemory("Cuda failure: status=20") &&
          !failure::IsCudaOutOfMemory("CUDA error at cudaBlend.cu: illegal memory access"),
      "Non-OOM CUDA error misclassified");
  // Step timings name the tool they timed, and a load that left its scratch
  // for the game says so. Neither is a diagnostic: the evidence must be what
  // the same log gives without them.
  const auto timed_evidence = [](bool with_timings) {
    failure::Session timed(binding);
    scope(timed, 1, context());
    for (int attempt = 0; attempt < 4; ++attempt) {
      line(timed, "Trying stitching calibration frame pair " + std::to_string(attempt + 1) + "/4 with 500 points");
      if (with_timings)
        line(timed, "HSTREAM_TIMING scope=calibration step=tool ms=370.6 detail=autooptimiser");
      line(timed, "Skipping stitching calibration frame pair " + std::to_string(attempt + 1) + "/4: no overlap");
    }
    line(timed, "enblend: info: loading next image: mapping_0000.tif 1/1");
    if (with_timings) {
      line(timed, "HSTREAM_TIMING scope=calibration step=tool ms=32160.4 detail=nona");
      line(timed, "HSTREAM_TIMING scope=calibration step=tool ms=22841.9 detail=enblend");
      line(timed, "HSTREAM_TIMING scope=stitcher step=load-validate ms=5920.0");
      // The desktop's dialogs log theirs under a scope of their own. The
      // record's name is what drops it, whatever its scope and detail say.
      line(timed, "HSTREAM_TIMING scope=dialog step=leveling-preview ms=2371.0 detail=blend, as enblend would");
      line(timed, "HSTREAM_TIMING scope=stitcher step=load-snapshot ms=1800.0 detail=copy on local scratch");
      // A load that recovered from a failed scratch copy says so. The load
      // went on, so the notice is no diagnostic of what failed later.
      line(
          timed,
          "Stitcher load snapshot could not be made on local scratch (Unable to copy pinned stitch validation "
          "artifact); making it in the game");
      // So does a stitcher load that was handed the renderer's images and read the published
      // files a second time, from the files, after their hash had come out wrong: it went on.
      line(
          timed,
          "Stitcher load: the published stitching artifacts did not have the contents their identity records when "
          "they were checked after the renderer's images were loaded, and a second load, from the files, found that "
          "they do. This host's first reading of them was wrong.");
      line(
          timed,
          "Stitcher load: the renderer's images could not fill the control masks, which were loaded from the "
          "published files instead.");
      // So does a solve whose stand-ins for the camera images did not serve: it started again
      // from the images, and what that pass made of them is the solve's outcome.
      line(
          timed,
          "Stand-ins for the camera images did not serve (pto_gen made another project from the camera images than "
          "from their stand-ins); starting again from the images themselves");
      line(
          timed,
          "Stand-ins for the camera images did not serve (Command failed with exit code 1: /usr/bin/pto_gen -p 3 -o "
          "hm_project.pto -f 125.1 left.png right.png); starting again from the images themselves");
    }
    line(timed, "HSTREAM_CALIBRATION stage=canvas status=failed message=Canvas generation failed");
    return timed.Analyze("INTERNAL: App run failed");
  };
  const auto with_timings = timed_evidence(true);
  const auto without_timings = timed_evidence(false);
  check(!without_timings.evidence.empty(), "The timing fixture produced no evidence at all");
  check(
      with_timings.evidence == without_timings.evidence,
      "Step timing records or the load's scratch notice changed the failure evidence");
  check(
      with_timings.category == without_timings.category &&
          with_timings.rendered_text == without_timings.rendered_text &&
          with_timings.reported_cause == without_timings.reported_cause,
      "Step timing records or the load's scratch notice changed the failure report");
  for (const auto& item : with_timings.evidence) {
    check(!has(item, "HSTREAM_TIMING"), "A step timing record was kept as failure evidence");
    check(!has(item, "local scratch"), "The load's scratch notice was kept as failure evidence");
    check(!has(item, "Stand-ins"), "The stand-in notice was kept as failure evidence");
    check(!has(item, "first reading"), "The notice of a second load from the files was kept as failure evidence");
    check(!has(item, "could not fill"), "The notice of images that could not be used was kept as failure evidence");
  }
  // A record that another thread writes inside one of the runner's lines cuts
  // the line in two (a match worker's timing inside "Skipping ... 3/4: ", as a
  // live run printed it). This is what the analysis makes of the cut form: the
  // candidate is still counted and the cause is the same, but the evidence
  // holds the two halves in place of the line, so the two reports of one
  // failure differ. The NVIDIA runner therefore writes its lines whole
  // (common/RuntimeConsole, WholeLineStreams); the analysis is not changed.
  const auto skipped_pairs = [](bool cut) {
    const std::string skipped = "Skipping stitching calibration frame pair ";
    const std::string reason = "NOT_FOUND: AKAZE produced no usable M-LDB descriptors";
    failure::Session solve(binding);
    scope(solve, 1, context());
    line(solve, "HSTREAM_CALIBRATION stage=features status=started message=Looking for control points");
    for (int pair = 1; pair <= 4; ++pair) {
      if (cut && pair == 3) {
        line(solve, skipped + "3/4: ");
        line(solve, "HSTREAM_TIMING scope=calibration step=feature-match ms=378.3 detail=pair 3");
        line(solve, reason);
      } else {
        line(solve, skipped + std::to_string(pair) + "/4: " + reason);
      }
    }
    line(solve, "HSTREAM_CALIBRATION stage=features status=complete message=Control points found in 0/4 pairs");
    line(solve, "HSTREAM_CALIBRATION stage=matching status=started message=Selecting control-point matches");
    line(solve, "FAILED_PRECONDITION: No stitching calibration frame pair produced usable matches");
    line(
        solve,
        "HSTREAM_CALIBRATION stage=calibration status=failed message=FAILED_PRECONDITION: No stitching calibration "
        "frame pair produced usable matches");
    return solve.Analyze("INTERNAL: App run failed");
  };
  const auto whole_line = skipped_pairs(false);
  const auto cut_line = skipped_pairs(true);
  const std::string third =
      "Skipping stitching calibration frame pair 3/4: NOT_FOUND: AKAZE produced no usable M-LDB "
      "descriptors";
  const auto holds = [](const failure::Diagnosis& diagnosis, const std::string& item) {
    return std::find(diagnosis.evidence.begin(), diagnosis.evidence.end(), item) != diagnosis.evidence.end();
  };
  check(holds(whole_line, third), "A whole skipped-pair line is not in the evidence");
  check(whole_line.rejected_candidates == 4 && cut_line.rejected_candidates == 4, "A cut line changed the count");
  check(
      whole_line.reported_cause == cut_line.reported_cause && whole_line.category == cut_line.category,
      "A cut line changed the reported cause");
  check(
      !holds(cut_line, third) && holds(cut_line, "Skipping stitching calibration frame pair 3/4:") &&
          holds(cut_line, "NOT_FOUND: AKAZE produced no usable M-LDB descriptors"),
      "A cut skipped-pair line is no longer read as its two halves");
  check(whole_line.rendered_text != cut_line.rendered_text, "A cut line no longer changes the report");
  // A native stitch render that was declined, or that failed, is followed by nona and enblend,
  // which finish the maps. Its log line names enblend and is kept as evidence, and it must never
  // be reported as the cause of what fails later: it carries no status code in upper case.
  for (const std::string render :
       {"Native stitch render failed (internal: Unable to create /games/g/_hockeymon/mapping_0000_x.tif); "
        "rendering with nona and enblend",
        "Native stitch render failed (resource_exhausted: Unable to allocate panorama strips); "
        "rendering with nona and enblend",
        "Native stitch render declined (the seam would follow a camera's image edge for 153 of 8123 pixels); "
        "rendering with nona and enblend"}) {
    failure::Session recovered(binding);
    scope(recovered, 1, context());
    line(recovered, "HSTREAM_CALIBRATION stage=canvas status=started");
    line(recovered, render);
    line(recovered, "HSTREAM_CALIBRATION stage=canvas status=complete");
    // A later stage of the same invocation fails without a status line of its own.
    for (const auto& terminal : {"App run failed", "Pipeline failed during stitching calibration"}) {
      result = recovered.Analyze(terminal);
      check(
          result.category == "terminal" && result.reported_cause == terminal,
          "A recovered native render was reported as the cause of a later failure");
    }
    line(recovered, "HSTREAM_CALIBRATION stage=calibration status=complete");
    line(recovered, "HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback could not restart");
    result = recovered.Analyze("INTERNAL: App run failed");
    check(
        result.category == "terminal" && result.reported_cause == "Playback could not restart" &&
            result.applicability == "playback-restart" && result.solve_outcome == "complete",
        "A recovered native render was reported as the cause of a failed playback restart");
    check(
        result.evidence.size() == 1 && result.evidence.front() == render,
        "A recovered native render must stay among the recent diagnostics");
  }
  // A chapter the native metadata reader could not read goes to ExifTool, and the still writer says so on stderr
  // (frame_exif::NativeReadFailureNotice). That is no failure of the calibration: a calibration that fails later,
  // for another reason, has to be reported as the same log is without those lines.
  const auto later_failure = [](const std::vector<std::string>& lines) {
    failure::Session later(binding);
    scope(later, 1, context());
    line(later, "HSTREAM_CALIBRATION stage=features status=started message=Looking for control points");
    for (const std::string& item : lines)
      line(later, item);
    line(later, "Trying stitching calibration frame pair 1/4 with 500 selected control points");
    line(
        later,
        "HSTREAM_CALIBRATION stage=optimizer status=started message=Saving the camera frames and capture metadata "
        "the panorama optimizer reads");
    line(later, "HSTREAM_CALIBRATION stage=canvas status=started message=Building stitch maps and panorama preview");
    line(later, "enblend: info: loading next image: mapping_0000.tif 1/1");
    line(
        later,
        "HSTREAM_CALIBRATION stage=calibration status=failed message=Pipeline failed during stitching calibration");
    return later.Analyze("INTERNAL: App run failed");
  };
  const std::string chapter = "/games/tv-14-2/GX010106.MP4";
  // The reader's three error statuses, with its own messages.
  const std::vector<absl::Status> reader_errors{
      absl::NotFoundError("Cannot open camera metadata source: " + chapter + ": No such file or directory"),
      absl::DataLossError("Cannot read camera metadata from " + chapter + ": the file ended early"),
      absl::DataLossError("Cannot read camera metadata from " + chapter + ": Input/output error"),
      absl::InternalError("Cannot read camera metadata from " + chapter + ": std::bad_alloc")};
  std::vector<std::string> notices;
  for (const auto& error : reader_errors)
    notices.push_back(hm::stitching::frame_exif::NativeReadFailureNotice(chapter, error));
  const auto without_notices = later_failure({});
  const auto with_notices = later_failure(notices);
  check(!without_notices.evidence.empty(), "The reader notice fixture produced no evidence at all");
  check(
      with_notices.evidence == without_notices.evidence &&
          with_notices.reported_cause == without_notices.reported_cause &&
          with_notices.category == without_notices.category &&
          with_notices.rendered_text == without_notices.rendered_text,
      "A metadata reader notice changed the report of a later failure");
  // The fixture is one in which a line that names a status code is taken for the cause: the same reader error
  // printed as a status, as the stills' tagging prints a failure of its own, is.
  const auto with_status = later_failure({"Calibration PNG metadata unavailable: " + reader_errors[1].ToString()});
  check(
      has(with_status.reported_cause, "the file ended early") &&
          !has(without_notices.reported_cause, "the file ended early"),
      "The reader notice fixture would not show a notice taken for the cause");
  // A Save at the scoreboard selector's page that fails ahead of its write ends the selection and not the run,
  // and the selector says so on stderr in one line that names no status code (ScoreboardSelector::Run; its own
  // test holds the line's words). A calibration that fails later in that run is reported as without the line:
  // for a Save that lost to a change of the game, and for the other sentences the selector's test saves under.
  const std::string refused_save =
      "The game scoreboard changed. Reopen the selector to review the current layout and corners.";
  for (const std::string& sentence :
       {refused_save,
        std::string("Run stitching calibration for this game before selecting its scoreboard"),
        std::string("Stitched snapshot is missing: /games/example/_hockeymon/s.png"),
        std::string("Unable to open game config lock: Is a directory"),
        std::string(
            "Unable to update scoreboard config: yaml-cpp: error at line 2, column 1: end of sequence "
            "not found"),
        std::string("Transaction directory remains nonempty after cleanup: .hstream-rink-leftover")}) {
    const auto with_selection = later_failure({"Scoreboard selection not saved: " + sentence});
    check(
        with_selection.evidence == without_notices.evidence &&
            with_selection.reported_cause == without_notices.reported_cause &&
            with_selection.category == without_notices.category &&
            with_selection.rendered_text == without_notices.rendered_text,
        ("A scoreboard selection that was not saved changed the report of a later failure: " + sentence).c_str());
  }
  // The same refusal as the cropper's error said it before, with its status code, is taken for the cause.
  const auto with_refusal =
      later_failure({"ERROR from playcropper0: Video preparation failed: ABORTED: " + refused_save});
  check(
      has(with_refusal.reported_cause, "The game scoreboard changed") &&
          !has(without_notices.reported_cause, "The game scoreboard changed"),
      "The selection fixture would not show a refused Save taken for the cause");
  // A rotation during Play. The playing stitcher makes each turned output's rink mask and announces nothing of a
  // calibration for it: its log has the stitcher's own lines and the timing records. A run that had two turns and
  // then fails, whatever made it fail, had no calibration. Stitchers before that printed the calibration's records
  // for such a mask, the start alone for one after their first: that start, which no completion follows, made the
  // same failure a calibration's, at the rink mask.
  const auto after_two_turns = [](bool announced) {
    failure::Session turned(binding);
    auto playing = context();
    playing.calibration_required = false;
    playing.calibration_start_stage.clear();
    scope(turned, 1, playing);
    for (int turn = 0; turn < 2; ++turn) {
      if (announced)
        line(
            turned,
            "HSTREAM_CALIBRATION stage=rink-mask status=started message=Looking for the ice surface in the stitched "
            "panorama");
      line(turned, "HSTREAM_TIMING scope=calibration step=mask-identity ms=856.6");
      line(turned, "Rink-mask input reload: format=half4-bits raw-bytes=314071200 file-bytes=11158091 elapsed-ms=2589");
      line(turned, "HSTREAM_TIMING scope=calibration step=mask-readback ms=226.3 detail=12050x3258");
      line(turned, "HSTREAM_TIMING scope=calibration step=mask-publish ms=3307.8");
      line(turned, "Rink-mask inference/publication: elapsed-ms=6242 status=OK");
      if (announced && turn == 0) {
        line(turned, "HSTREAM_CALIBRATION stage=rink-mask status=complete message=Ice surface calibration is ready");
        line(turned, "HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration is complete");
      }
    }
    return turned.Analyze("INTERNAL: App run failed");
  };
  const auto unannounced = after_two_turns(false);
  check(
      unannounced.applicability == "none" && unannounced.solve_outcome == "not-observed" &&
          unannounced.restart_outcome == "not-observed" && unannounced.category == "terminal" &&
          unannounced.reported_cause == "INTERNAL: App run failed" && unannounced.evidence.empty(),
      "A run that fails after two rotations whose masks announced no calibration was reported as a calibration's");
  const auto announced = after_two_turns(true);
  check(
      announced.applicability == "calibration" && announced.solve_outcome == "started" &&
          announced.stage == "Find the ice surface",
      "The rotation fixture would not show a second turn's start record taken for a calibration in progress");
  // A rotation's mask that fails still reports the calibration's failure, with no start record before it. The
  // analyzer has no stage to name then, and a playing launch's context names none: the report says "calibration"
  // where the start record of an earlier stitcher gave it the rink mask's stage.
  for (const bool started : {false, true}) {
    failure::Session failed(binding);
    auto playing = context();
    playing.calibration_required = false;
    playing.calibration_start_stage.clear();
    scope(failed, 1, playing);
    if (started)
      line(failed, "HSTREAM_CALIBRATION stage=rink-mask status=started message=Looking for the ice surface");
    line(failed, "Rink-mask inference/publication: elapsed-ms=12 status=INTERNAL: Rink model inference failed");
    line(failed, "HSTREAM_CALIBRATION stage=calibration status=failed message=INTERNAL: Rink model inference failed");
    result = failed.Analyze("INTERNAL: App run failed");
    check(
        result.applicability == "calibration" && result.solve_outcome == "failed" &&
            result.reported_cause == "INTERNAL: Rink model inference failed" &&
            result.stage == (started ? "Find the ice surface" : "calibration"),
        "A rotation's failed mask must be reported as a failed calibration, at the stage its records name");
  }
  // The same failure where the mask ends before the rink model runs: at the game's settings, its artifacts or
  // the input a preparation pass kept. The stitcher has printed what it timed and no line of a mask, and then
  // the calibration's failure, which is what makes the run a failed calibration with that cause. Without the
  // record, which a rotation's mask did not print on those returns at first, the same run had no calibration.
  for (const bool reported : {true, false}) {
    failure::Session ended(binding);
    auto playing = context();
    playing.calibration_required = false;
    playing.calibration_start_stage.clear();
    scope(ended, 1, playing);
    line(ended, "HSTREAM_TIMING scope=calibration step=mask-identity ms=301.9");
    const std::string cause = "NOT_FOUND: The selected rink-mask frame has no retained original input";
    if (reported)
      line(ended, "HSTREAM_CALIBRATION stage=calibration status=failed message=" + cause);
    result = ended.Analyze("INTERNAL: App run failed");
    check(
        reported ? result.applicability == "calibration" && result.solve_outcome == "failed" &&
                result.stage == "calibration" && result.reported_cause == cause
                 : result.applicability == "none" && result.solve_outcome == "not-observed" &&
                result.reported_cause == "INTERNAL: App run failed",
        reported ? "A rotation's mask that fails before the rink model must be reported as a failed calibration"
                 : "The fixture would not show a failure with no record taken for no calibration");
  }
  // A launch whose cameras cannot be synchronized ends in configuration: after the runner's scope record, before
  // its context and before any calibration stage. The lines are that runner's output. The invocation has no
  // verdict and its analysis names no calibration, so the launch's owner decides: the desktop window from its
  // pending state, the web's helper from its supervisor's launch statement. Both read the same text.
  {
    failure::Session early(binding);
    const auto start = failure::ScopeRecord(binding, invocation, 1, 0, 1);
    check(start.ok() && early.Record(*start).ok(), "Scope must round-trip");
    line(early, "Using persisted stitching calibration frame count 4");
    line(early, "HSTREAM_TIMING scope=startup step=sync ms=120.4 detail=audio");
    const std::string cause =
        "FAILED_PRECONDITION: Audio synchronization could not find a reliable match. Set each camera's source "
        "start to roughly the same event before retrying synchronization.";
    line(early, cause);
    result = early.Analyze("");
    check(
        !early.has_verdict() && early.invocation() == invocation && result.applicability == "none" &&
            result.solve_outcome == "not-observed" && result.stage == "calibration" &&
            result.configuration == "Native launch context unavailable" && result.reported_cause == cause,
        "A launch that ends before its context must have no verdict and name its cause");
    check(
        failure::TerminalApplicability(early, result, true) == "calibration" &&
            failure::TerminalApplicability(early, result, false) == "none",
        "Without a verdict an unfinished calibration is a failed one, and only an unfinished one");
    check(
        early.Analyze(failure::EndedBeforeFinished(9, false)).rendered_text == result.rendered_text,
        "The desktop's sentence and the supervisor's empty message must give one text when the runner named a cause");
  }
  // A calibration's process that is ended while a stage is in progress prints no cause. The desktop window and
  // the web's helper then tell the analysis how the process ended, in one sentence made here, so that the two
  // cannot word the event differently. The analysis keeps it as the reported cause where the output offers
  // nothing better, and an owner that says nothing leaves the analysis its own sentence.
  {
    const std::string wrapped = "The calibration process ended before it finished (exit 137, normal exit).";
    check(
        failure::EndedBeforeFinished(137, false) == wrapped &&
            failure::EndedBeforeFinished(9, true) ==
                "The calibration process ended before it finished (exit 9, crashed).",
        "The sentence for a calibration process that ended early changed");
    failure::Session killed(binding);
    scope(killed, 1, context());
    line(killed, "HSTREAM_CALIBRATION stage=canvas status=started message=Building stitch maps");
    result = killed.Analyze(failure::EndedBeforeFinished(137, false));
    check(
        result.applicability == "calibration" && result.solve_outcome == "started" &&
            result.stage == "Build stitch maps and panorama" && result.reported_cause == wrapped &&
            result.rendered_text.find("Reported cause\n" + wrapped) != std::string::npos,
        "An interrupted solve must report how its process ended");
    check(
        killed.Analyze("").reported_cause == "The calibration process ended without reporting a specific cause.",
        "An owner that does not say how the process ended must leave the analysis its own sentence");
    line(killed, "FAILED_PRECONDITION: Hugin could not write the panorama");
    check(
        killed.Analyze(failure::EndedBeforeFinished(137, false)).reported_cause ==
            "FAILED_PRECONDITION: Hugin could not write the panorama",
        "A cause the output names must outrank how the process ended");
  }
  // With a verdict the analysis stands, whatever the owner recorded.
  {
    failure::Session later(binding);
    auto playing = context();
    playing.calibration_required = false;
    playing.calibration_start_stage.clear();
    scope(later, 1, playing);
    line(later, "PERMISSION_DENIED: archive output failed");
    result = later.Analyze("INTERNAL: App run failed");
    check(
        later.has_verdict() && result.applicability == "none" &&
            failure::TerminalApplicability(later, result, true) == "none",
        "A verdict that excludes a calibration must not be overruled by the launch's owner");
    // A record the session rejects takes the verdict away, and a failed restart stays one.
    const auto repeated = failure::ScopeRecord(binding, invocation, 1, 0, 1);
    check(repeated.ok() && !later.Record(*repeated).ok() && !later.has_verdict(), "A repeated scope must be rejected");
    result = later.Analyze("INTERNAL: App run failed");
    check(
        failure::TerminalApplicability(later, result, true) == "calibration" &&
            failure::TerminalApplicability(later, result, false) == "none",
        "A rejected record must leave the decision to the launch's owner");
    (void)later.Record("HSTREAM_CALIBRATION stage=calibration status=complete");
    (void)later.Record("HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback could not restart");
    result = later.Analyze("INTERNAL: App run failed");
    check(
        result.applicability == "playback-restart" &&
            failure::TerminalApplicability(later, result, true) == "playback-restart",
        "A failed playback restart must stay a restart failure without a verdict");
  }
  std::cout << "Calibration failure analysis and scoped protocol passed\n";
}
