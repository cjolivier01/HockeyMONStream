// The playback record both AMD runners print for the desktop: its text, and
// its rates at given moments.
#include "AmdPlaybackRecord.h"

#include <iostream>

int main() {
  using std::chrono::milliseconds;
  using std::chrono::seconds;
  const hm::AmdPlaybackRecord::Clock::time_point start{};
  hm::AmdPlaybackRecord record(start);
  bool ok = true;
  const auto expect = [&](const std::string& line, const std::string& wanted) {
    if (line == wanted)
      return;
    std::cerr << "got:    " << line << "\nwanted: " << wanted << '\n';
    ok = false;
  };
  // A run of eight seconds whose frames are a second long, completed twice
  // as fast as they play. The output's rate is three frames in two seconds.
  const uint64_t second = 1000000000, horizon = 8 * second;
  // The first frame has no rate: a rate needs two.
  expect(
      record.Line(second, horizon, second, 3, 2, 3, start + milliseconds(500)),
      "HSTREAM_PROGRESS processed_ns=1000000000 total_ns=8000000000 remaining_ns=7000000000 eta_ns=unknown"
      " speed_x=0.000000 fps=0.000000 fps_avg=2.000000 fraction=0.125000 stage=0 instance=aggregate instances=1"
      " generation=3");
  // The second has the rate of the interval since the first, and the time
  // the rest takes at that rate.
  expect(
      record.Line(2 * second, horizon, second, 3, 2, 3, start + milliseconds(1000)),
      "HSTREAM_PROGRESS processed_ns=2000000000 total_ns=8000000000 remaining_ns=6000000000 eta_ns=3000000000"
      " speed_x=2.000000 fps=3.000000 fps_avg=2.000000 fraction=0.250000 stage=0 instance=aggregate instances=1"
      " generation=3");
  // The record keeps the numbers it printed, for the terminal screen.
  {
    const auto& shown = record.shown();
    if (shown.position_ns != 2 * second || shown.horizon_ns != horizon || shown.eta_ns != 3 * second ||
        shown.speed != 2 || shown.fps != 3 || shown.average_fps != 2) {
      std::cerr << "the record's kept numbers differ from its text\n";
      ok = false;
    }
  }
  // After a reset the rates and the average count from the reset. The next
  // frame comes half a second after the last one, as the frames before it
  // did: a record that had kept its last frame would give it a rate, and one
  // that had kept its count would give another average.
  record.Reset(start + milliseconds(1250));
  expect(
      record.Line(3 * second, horizon, second, 3, 2, 4, start + milliseconds(1500)),
      "HSTREAM_PROGRESS processed_ns=3000000000 total_ns=8000000000 remaining_ns=5000000000 eta_ns=unknown"
      " speed_x=0.000000 fps=0.000000 fps_avg=4.000000 fraction=0.375000 stage=0 instance=aggregate instances=1"
      " generation=4");
  if (record.shown().eta_ns != hm::kUnknownPlaybackTime || record.shown().speed != 0) {
    std::cerr << "a record without a rate kept one\n";
    ok = false;
  }
  expect(
      record.Line(4 * second, horizon, second, 3, 2, 4, start + milliseconds(2000)),
      "HSTREAM_PROGRESS processed_ns=4000000000 total_ns=8000000000 remaining_ns=4000000000 eta_ns=2000000000"
      " speed_x=2.000000 fps=3.000000 fps_avg=2.666667 fraction=0.500000 stage=0 instance=aggregate instances=1"
      " generation=4");
  // A frame that comes after the run stood still has no rate. The average
  // counts every frame since the reset.
  expect(
      record.Line(5 * second, horizon, second, 3, 2, 4, start + milliseconds(7000)),
      "HSTREAM_PROGRESS processed_ns=5000000000 total_ns=8000000000 remaining_ns=3000000000 eta_ns=unknown"
      " speed_x=0.000000 fps=0.000000 fps_avg=0.521739 fraction=0.625000 stage=0 instance=aggregate instances=1"
      " generation=4");
  // The run's last frame: nothing remains.
  expect(
      record.Line(horizon, horizon, second, 3, 2, 4, start + milliseconds(7500)),
      "HSTREAM_PROGRESS processed_ns=8000000000 total_ns=8000000000 remaining_ns=0 eta_ns=0"
      " speed_x=6.000000 fps=9.000000 fps_avg=0.640000 fraction=1.000000 stage=0 instance=aggregate instances=1"
      " generation=4");
  // A frame past the horizon, where a seek moved a run with a time limit on.
  // The record shows the horizon, and the rate still counts the frame.
  expect(
      record.Line(9 * second, horizon, second, 3, 2, 4, start + milliseconds(8000)),
      "HSTREAM_PROGRESS processed_ns=8000000000 total_ns=8000000000 remaining_ns=0 eta_ns=0"
      " speed_x=2.000000 fps=3.000000 fps_avg=0.740741 fraction=1.000000 stage=0 instance=aggregate instances=1"
      " generation=4");
  return ok ? 0 : 1;
}
