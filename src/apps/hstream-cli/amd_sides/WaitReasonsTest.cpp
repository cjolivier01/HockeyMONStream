// Why the waits of an AMD source stand still (WaitReasons.h): each of the four reasons alone and said
// twice, every two of them overlapping in both orders, all four at once, phases that nest and an end
// without a beginning, the clock that stands while any reason holds, and the calibration's idle time. The
// times are the test's own numbers: nothing waits and no clock is read.
// docs/gpu-backend-one-application-plan.md, unit 27.
#include <iostream>
#include <string>

#include "src/apps/hstream-cli/amd_sides/WaitReasons.h"

namespace {
using hm::application::amd::WaitReasons;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// One of the four reasons, said through the function the seam says it with.
struct Said {
  const char* name;
  guint bit;
  bool (WaitReasons::*say)(bool, gint64);
};
const Said kSaid[] = {
    {"the pipeline's pause", WaitReasons::kPipelinePause, &WaitReasons::PausePipeline},
    {"a calibration phase", WaitReasons::kCalibration, &WaitReasons::CalibrationPhase},
    {"an operator's selection", WaitReasons::kOperatorSelection, &WaitReasons::OperatorSelectionPhase},
    {"the process's pause", WaitReasons::kProcessPause, &WaitReasons::PauseProcess},
};

void TestNothingSaid() {
  const WaitReasons reasons;
  Expect(!reasons.Suspended() && reasons.Reasons() == 0, "nothing said: nothing holds");
  Expect(reasons.Time(0) == 0 && reasons.Time(123456) == 123456, "nothing said: the clock is the time it is given");
  Expect(
      WaitReasons::kPipelinePause == 1 && WaitReasons::kCalibration == 2 && WaitReasons::kOperatorSelection == 4 &&
          WaitReasons::kProcessPause == 8,
      "the four reasons are four bits");
}

void TestEachReasonAlone() {
  for (const Said& said : kSaid) {
    const std::string name = said.name;
    WaitReasons reasons;
    Expect((reasons.*said.say)(true, 1000), name + " alone: the waits are suspended with it");
    Expect(reasons.Suspended() && reasons.Reasons() == said.bit, name + " alone: it is the one reason that holds");
    Expect(reasons.Time(1000) == 1000 && reasons.Time(5000) == 1000, name + " alone: the clock stands where it was");
    Expect((reasons.*said.say)(false, 4000), name + " alone: the waits go on when it ends");
    Expect(!reasons.Suspended() && reasons.Reasons() == 0, name + " alone: nothing holds after it");
    Expect(
        reasons.Time(4000) == 1000 && reasons.Time(9000) == 6000,
        name + " alone: the clock goes on from where it stood");
    // A second time: what was left out before stays left out, and the new time is added to it.
    Expect((reasons.*said.say)(true, 10000) && reasons.Time(10400) == 7000, name + " again: the clock stands again");
    Expect(
        (reasons.*said.say)(false, 10500) && reasons.Time(10500) == 7000 && reasons.Time(20000) == 16500,
        name + " again: both times are left out");
  }
}

void TestAPauseSaidTwice() {
  for (const Said& said : {kSaid[0], kSaid[3]}) {
    const std::string name = said.name;
    WaitReasons reasons;
    // A resume without a pause is nothing.
    Expect(!(reasons.*said.say)(false, 50), name + ": a resume without a pause changes nothing");
    Expect(!reasons.Suspended() && reasons.Time(70) == 70, name + ": a resume without a pause leaves the clock alone");
    Expect((reasons.*said.say)(true, 100), name + ": the first pause suspends");
    Expect(!(reasons.*said.say)(true, 300), name + ": the second pause changes nothing");
    Expect(reasons.Reasons() == said.bit && reasons.Time(900) == 100, name + ": said twice, it holds since the first");
    Expect((reasons.*said.say)(false, 1000), name + ": one resume ends a pause said twice");
    Expect(!(reasons.*said.say)(false, 2000), name + ": the second resume changes nothing");
    Expect(!reasons.Suspended() && reasons.Time(3000) == 2100, name + ": the time left out is the pause's own");
  }
}

void TestTwoReasonsOverlap() {
  for (const Said& first : kSaid) {
    for (const Said& second : kSaid) {
      if (first.bit == second.bit)
        continue;
      const std::string name = std::string(first.name) + ", then " + second.name;
      {
        // The first ends first.
        WaitReasons reasons;
        Expect((reasons.*first.say)(true, 100), name + ": the first suspends");
        Expect(!(reasons.*second.say)(true, 200), name + ": the second changes nothing");
        Expect(reasons.Reasons() == (first.bit | second.bit), name + ": both hold");
        Expect(!(reasons.*first.say)(false, 300), name + ": the first's end changes nothing");
        Expect(reasons.Suspended() && reasons.Reasons() == second.bit, name + ": the second still holds");
        Expect(reasons.Time(350) == 100, name + ": the clock stands since the first began");
        Expect((reasons.*second.say)(false, 400), name + ": the second's end lets the waits go on");
        Expect(
            !reasons.Suspended() && reasons.Time(400) == 100 && reasons.Time(1000) == 700,
            name + ": the time left out is from the first's beginning to the second's end");
      }
      {
        // The second ends first.
        WaitReasons reasons;
        (reasons.*first.say)(true, 100);
        (reasons.*second.say)(true, 200);
        Expect(!(reasons.*second.say)(false, 250), name + ", the second ends first: nothing changes");
        Expect(
            reasons.Suspended() && reasons.Reasons() == first.bit, name + ", the second ends first: the first holds");
        Expect(reasons.Time(260) == 100, name + ", the second ends first: the clock still stands");
        Expect(
            (reasons.*first.say)(false, 500) && reasons.Reasons() == 0 && reasons.Time(1000) == 600,
            name + ", the second ends first: the time left out is the first's own");
      }
    }
  }
}

void TestAllFourAtOnce() {
  WaitReasons reasons;
  Expect(reasons.PauseProcess(true, 10), "all four: the first to hold suspends");
  Expect(
      !reasons.CalibrationPhase(true, 20) && !reasons.PausePipeline(true, 30) &&
          !reasons.OperatorSelectionPhase(true, 40),
      "all four: the three after it change nothing");
  Expect(reasons.Reasons() == 15, "all four hold");
  Expect(
      !reasons.PausePipeline(false, 50) && !reasons.PauseProcess(false, 60) &&
          !reasons.OperatorSelectionPhase(false, 70),
      "all four: three ends change nothing");
  Expect(reasons.Suspended() && reasons.Reasons() == WaitReasons::kCalibration, "all four: the last still holds");
  Expect(reasons.Time(75) == 10, "all four: the clock stands since the first");
  Expect(reasons.CalibrationPhase(false, 80), "all four: the last end lets the waits go on");
  Expect(
      reasons.Time(80) == 10 && reasons.Time(100) == 30, "all four: the time left out is from the first to the last");
}

void TestPhasesNest() {
  for (const Said& said : {kSaid[1], kSaid[2]}) {
    const std::string name = said.name;
    WaitReasons reasons;
    // An end without a beginning is nothing, on an object nothing was said to.
    Expect(!(reasons.*said.say)(false, 10), name + ": an end without a beginning changes nothing");
    Expect(!reasons.Suspended() && reasons.Reasons() == 0, name + ": an end without a beginning holds nothing");
    Expect((reasons.*said.say)(true, 100), name + ": the outer phase suspends");
    Expect(!(reasons.*said.say)(true, 200), name + ": the inner phase changes nothing");
    Expect(!(reasons.*said.say)(false, 300), name + ": the inner phase's end changes nothing");
    Expect(reasons.Suspended() && reasons.Reasons() == said.bit, name + ": the outer phase still holds");
    Expect(reasons.Time(350) == 100, name + ": the clock stands since the outer phase began");
    Expect((reasons.*said.say)(false, 400), name + ": the outer phase's end lets the waits go on");
    Expect(!reasons.Suspended() && reasons.Time(500) == 200, name + ": the time left out is the outer phase's");
    // One end too many is nothing, and the next phase is one phase deep.
    Expect(!(reasons.*said.say)(false, 600), name + ": an end too many changes nothing");
    Expect(!reasons.Suspended() && reasons.Time(700) == 400, name + ": an end too many holds nothing");
    Expect((reasons.*said.say)(true, 800), name + ": the next phase suspends");
    Expect((reasons.*said.say)(false, 900), name + ": and its one end lets the waits go on");
    Expect(!reasons.Suspended() && reasons.Time(1000) == 600, name + ": both phases' times are left out");
  }
}

void TestTheCalibrationsIdleTime() {
  WaitReasons reasons;
  Expect(
      reasons.CalibrationIdle(0) == G_MAXINT64 && reasons.CalibrationIdle(12345) == G_MAXINT64,
      "no phase has begun: no idle time");
  // What is no calibration phase's beginning leaves it so.
  reasons.CalibrationPhase(false, 10);
  reasons.OperatorSelectionPhase(true, 20);
  reasons.OperatorSelectionPhase(false, 30);
  reasons.PausePipeline(true, 40);
  reasons.PausePipeline(false, 50);
  reasons.PauseProcess(true, 60);
  reasons.PauseProcess(false, 70);
  Expect(
      reasons.CalibrationIdle(80) == G_MAXINT64,
      "an end without a beginning, a selection and two pauses: no idle time");
  reasons.CalibrationPhase(true, 100);
  Expect(reasons.CalibrationIdle(100) == 0 && reasons.CalibrationIdle(999) == 0, "a phase is active: idle for no time");
  reasons.CalibrationPhase(true, 200);
  reasons.CalibrationPhase(false, 300);
  Expect(reasons.CalibrationIdle(350) == 0, "the inner phase has ended and the outer is active: idle for no time");
  reasons.CalibrationPhase(false, 400);
  Expect(reasons.CalibrationIdle(400) == 0, "the outer phase ends: idle since this moment");
  Expect(reasons.CalibrationIdle(1000) == 600, "idle since the outer phase ended, not the inner");
  Expect(reasons.CalibrationIdle(399) == 0, "a time before the phase's end: never less than no time");
  // Other reasons that hold do not make a calibration active.
  reasons.PauseProcess(true, 1100);
  reasons.OperatorSelectionPhase(true, 1200);
  Expect(reasons.CalibrationIdle(1500) == 1100, "a pause and a selection: the calibration is still idle");
  reasons.CalibrationPhase(true, 2000);
  Expect(reasons.CalibrationIdle(2500) == 0, "the next phase is active: idle for no time");
  reasons.CalibrationPhase(false, 3000);
  Expect(reasons.CalibrationIdle(3500) == 500, "idle since the last phase ended");
}
} // namespace

int main() {
  TestNothingSaid();
  TestEachReasonAlone();
  TestAPauseSaidTwice();
  TestTwoReasonsOverlap();
  TestAllFourAtOnce();
  TestPhasesNest();
  TestTheCalibrationsIdleTime();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
