#include "DecodeTiming.h"

#include <cmath>
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

namespace {

using hm::benchmark::DecodeOptions;
using hm::benchmark::DecodeWindow;
using hm::benchmark::ParseDecodeOptions;
using Clock = DecodeWindow::Clock;
using std::chrono::milliseconds;

bool ok = true;
int checks = 0;

void expect(bool condition, const std::string& message) {
  ++checks;
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}

// The shared start of every run below. It is far from the clock's epoch, so a
// window that counted from the epoch instead would be more than a month out.
const Clock::time_point kStart{std::chrono::duration_cast<Clock::duration>(std::chrono::hours(1000))};

DecodeOptions parse(std::initializer_list<const char*> arguments) {
  std::vector<const char*> argv{"hstream-cli", "--benchmark-decode"};
  argv.insert(argv.end(), arguments);
  return ParseDecodeOptions(int(argv.size()), argv.data());
}

// What the command line is refused with; empty when it is accepted.
std::string refusal(std::initializer_list<const char*> arguments) {
  try {
    parse(arguments);
  } catch (const std::invalid_argument& error) {
    return error.what();
  }
  return "";
}

bool near(double value, double expected) {
  return std::abs(value - expected) < 1e-9;
}

void test_options() {
  const auto whole = parse({"game"});
  expect(whole.game == "game" && !whole.frames && whole.seconds == 0, "a game alone is its playlists");
  expect(whole.warmup() == 0, "complete playlists are measured whole");
  const auto timed = parse({"game", "--seconds=60"});
  expect(timed.seconds == 60 && !timed.frames, "a timed run");
  expect(timed.warmup() == 15, "its first quarter is warmup");
  // A run's length need not be a whole number of seconds, and its quarter follows it.
  const auto decimal = parse({"game", "--seconds=7.5"});
  expect(decimal.seconds == 7.5 && near(decimal.warmup(), 1.875), "seven and a half seconds");
  const auto brief = parse({"game", "--seconds=0.8"});
  expect(near(brief.seconds, 0.8) && near(brief.warmup(), 0.2), "less than a second");
  expect(parse({"game", "--seconds=604800"}).seconds == 604800, "a week is the longest run");
  const auto counted = parse({"game", "--frames=600"});
  expect(counted.frames == 600 && counted.seconds == 0 && counted.warmup() == 0, "a frame count is measured whole");

  const std::string usage = hm::benchmark::kDecodeUsage;
  expect(usage.find("GAME_ID [--frames=N | --seconds=S]") != std::string::npos, "the usage names both options");
  expect(usage.find("warmup") == std::string::npos, "and no warmup: it is not an option");
  for (const auto& arguments : std::initializer_list<std::initializer_list<const char*>>{
           {},
           {""},
           {"."},
           {".."},
           {"games/game"},
           {"game/"},
           {"game", "--frame=5"},
           {"game", "--seconds"},
           {"game", "60"},
           {"game", "--seconds=5", "--seconds=6"},
           {"game", "--frames=5", "--frames=5"},
           // The warmup is a quarter of the run. Nobody chooses another.
           {"game", "--warmup=5"},
           {"game", "--seconds=60", "--warmup=20"},
           {"game", "--warmup=0", "--seconds=60"},
           {"game", "--frames=600", "--warmup=5"},
       })
    expect(refusal(arguments) == usage, "a command line that is not the usage is answered with it");
  for (const char* value :
       {"--frames=0", "--frames=-3", "--frames=", "--frames=1.5", "--frames=five", "--frames=99999999999"})
    expect(refusal({"game", value}) == "--frames requires a positive integer per camera", value);
  for (const char* value :
       {"--seconds=0",
        "--seconds=0.0",
        "--seconds=-1",
        "--seconds=",
        "--seconds=+5",
        "--seconds=60s",
        "--seconds=1e1",
        "--seconds=0x10",
        "--seconds=nan",
        "--seconds=inf",
        "--seconds=604800.5",
        "--seconds=99999999999999999999",
        "--seconds=1,5",
        "--seconds=five",
        "--seconds=."})
    expect(refusal({"game", value}) == "--seconds requires a number of seconds above 0 and no more than 604800", value);
  expect(refusal({"game", "--frames=5", "--seconds=5"}) == "Use --frames or --seconds, not both", "frames or seconds");
  expect(refusal({"game", "--seconds=5", "--frames=5"}) == "Use --frames or --seconds, not both", "seconds or frames");
}

void test_timing_line_states_the_length_and_its_quarter() {
  using hm::benchmark::DecodeTimingLine;
  expect(
      DecodeTimingLine(parse({"game", "--seconds=60"})) ==
          "Timing: 60 s per camera, the first 15 s not counted (warmup)",
      "a minute");
  expect(
      DecodeTimingLine(parse({"game", "--seconds=7.5"})) ==
          "Timing: 7.5 s per camera, the first 1.875 s not counted (warmup)",
      "seven and a half seconds");
  expect(
      DecodeTimingLine(parse({"game", "--seconds=0.8"})) ==
          "Timing: 0.8 s per camera, the first 0.2 s not counted (warmup)",
      "less than a second");
  expect(
      DecodeTimingLine(parse({"game", "--seconds=604800"})) ==
          "Timing: 604800 s per camera, the first 151200 s not counted (warmup)",
      "a week, without an exponent");
  // A length is stated as it was written, however many digits that takes, and so is its quarter.
  expect(
      DecodeTimingLine(parse({"game", "--seconds=1234.567"})) ==
          "Timing: 1234.567 s per camera, the first 308.64175 s not counted (warmup)",
      "seven digits are not rounded to six");
  expect(
      DecodeTimingLine(parse({"game", "--seconds=0.0003"})) ==
          "Timing: 0.0003 s per camera, the first 0.000075 s not counted (warmup)",
      "a short run, without an exponent");
  using hm::benchmark::DecodeSeconds;
  expect(DecodeSeconds(2.5) == "2.5" && DecodeSeconds(15) == "15", "seconds as written");
  expect(DecodeSeconds(1.23456789) == "1.23456789" && DecodeSeconds(0.3086419725) == "0.3086419725", "nine digits");
  expect(DecodeSeconds(0.000075) == "0.000075" && DecodeSeconds(0.0000001) == "0.0000001", "small numbers in full");
  expect(DecodeSeconds(604800) == "604800" && DecodeSeconds(151200) == "151200", "large numbers in full");
}

DecodeOptions timed(double seconds) {
  DecodeOptions options;
  options.seconds = seconds;
  return options;
}

void test_window_counts_between_the_looks_that_found_its_ends() {
  const auto start = kStart;
  DecodeWindow window(start, timed(60));
  expect(!window.open(), "a timed run starts outside its window");
  expect(!window.Observe(start + milliseconds(10000), 3000), "ten seconds in, the run goes on");
  // During the warmup the counts are of the run so far, for the progress records.
  expect(!window.open() && window.frames() == 3000 && near(window.fps(), 300), "warmup progress is cumulative");
  expect(!window.Observe(start + milliseconds(14990), 4497) && !window.open(), "just short of the first quarter's end");
  // The look that finds the warmup over comes 0.2 s late. The window opens there, not at 15 s.
  expect(!window.Observe(start + milliseconds(15200), 4560) && window.open(), "the first look past the warmup");
  expect(window.frames() == 0 && window.seconds() == 0 && window.fps() == 0, "an empty window has no rate");
  expect(!window.Observe(start + milliseconds(25200), 7560), "ten seconds into the window");
  expect(window.frames() == 3000 && near(window.seconds(), 10) && near(window.fps(), 300), "progress in the window");
  expect(!window.Observe(start + milliseconds(59990), 17997), "just short of the run's end");
  // The look that finds the time up is late too, by 0.1 s.
  expect(window.Observe(start + milliseconds(60100), 18030), "the first look past the run's end stops the camera");
  expect(window.frames() == 18030 - 4560, "the frames between the two looks");
  expect(near(window.seconds(), 44.9), "the time between the two looks, not the nominal forty-five seconds");
  expect(near(window.fps(), 300), "300 FPS throughout is reported as 300 FPS");
}

void test_window_of_a_run_shorter_than_a_second() {
  const auto start = kStart;
  DecodeWindow window(start, timed(0.8));
  expect(!window.Observe(start + milliseconds(199), 60) && !window.open(), "inside its first fifth of a second");
  expect(!window.Observe(start + milliseconds(200), 60) && window.open(), "the quarter's last instant is its end");
  expect(!window.Observe(start + milliseconds(799), 240), "inside its eight tenths");
  expect(window.Observe(start + milliseconds(800), 240), "the instant the time is up");
  expect(window.frames() == 180 && near(window.seconds(), 0.6) && near(window.fps(), 300), "six tenths are counted");
}

void test_window_without_a_time_is_the_whole_run() {
  const auto start = kStart;
  DecodeWindow window(start, DecodeOptions{});
  expect(window.open(), "no time limit: everything counts");
  expect(!window.Observe(start + milliseconds(500), 100), "and the run goes on");
  expect(!window.Observe(start + std::chrono::hours(5), 2000000), "for as long as the playlists last");
  expect(window.frames() == 2000000 && near(window.seconds(), 5 * 3600), "counted from the shared start");
  DecodeOptions counted;
  counted.frames = 600;
  DecodeWindow bounded(start, counted);
  expect(bounded.open() && !bounded.Observe(start + std::chrono::hours(1), 599), "a frame count has no time limit");
  expect(bounded.frames() == 599 && near(bounded.seconds(), 3600), "and counts from the shared start too");
  // A default window, as a camera has before the run starts, counts nothing.
  DecodeWindow idle;
  expect(idle.open() && idle.frames() == 0 && idle.fps() == 0, "a window nothing was observed in");
}

void test_window_that_never_opens() {
  const auto start = kStart;
  // The camera's video ended five seconds into an eighty-second run: that is its last look.
  DecodeWindow window(start, timed(80));
  expect(!window.Observe(start + milliseconds(5000), 1500) && !window.open(), "ended inside the warmup");
  // A last look after the warmup, with nothing decoded since, opens an empty window.
  DecodeWindow late(start, timed(80));
  late.Observe(start + milliseconds(19000), 5700);
  late.Observe(start + milliseconds(20100), 5700);
  expect(late.open() && late.frames() == 0, "nothing after the warmup");
}

void test_wait_stops_at_the_next_instant() {
  const auto start = kStart;
  const auto longest = milliseconds(250);
  DecodeWindow window(start, timed(60));
  expect(window.Wait(start, longest) == longest, "far from the warmup's end, the usual wait");
  expect(window.Wait(start + milliseconds(14900), longest) == milliseconds(100), "no further than the warmup's end");
  expect(window.Wait(start + milliseconds(15050), longest) == Clock::duration::zero(), "overdue: look at once");
  window.Observe(start + milliseconds(15050), 1);
  expect(window.Wait(start + milliseconds(15050), longest) == longest, "then on towards the run's end");
  expect(window.Wait(start + milliseconds(59800), longest) == milliseconds(200), "no further than the run's end");
  expect(window.Wait(start + milliseconds(60000), longest) == Clock::duration::zero(), "time up: look at once");
  // A short run's quarter is nearer than the usual wait.
  DecodeWindow brief(start, timed(0.8));
  expect(brief.Wait(start, longest) == milliseconds(200), "no further than a fifth of a second");
  // Without a time limit there is no instant to wake for.
  DecodeWindow whole(start, DecodeOptions{});
  expect(whole.Wait(start + std::chrono::hours(100), longest) == longest, "complete playlists wait as usual");
}

} // namespace

int main() {
  test_options();
  test_timing_line_states_the_length_and_its_quarter();
  test_window_counts_between_the_looks_that_found_its_ends();
  test_window_of_a_run_shorter_than_a_second();
  test_window_without_a_time_is_the_whole_run();
  test_window_that_never_opens();
  test_wait_stops_at_the_next_instant();
  // A run that stopped early says so by what it does not print.
  std::cout << "Ran " << checks << " checks\n" << (ok ? "OK" : "FAILED") << '\n';
  return ok ? 0 : 1;
}
