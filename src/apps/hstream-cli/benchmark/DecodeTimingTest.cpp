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

void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}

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
  expect(whole.game == "game" && !whole.frames && !whole.seconds && !whole.warmup, "a game alone is its playlists");
  const auto timed = parse({"game", "--seconds=60", "--warmup=20"});
  expect(timed.seconds == 60 && timed.warmup == 20 && !timed.frames, "a timed run with a warmup");
  const auto reversed = parse({"game", "--warmup=1", "--seconds=3"});
  expect(reversed.seconds == 3 && reversed.warmup == 1, "options in either order");
  const auto counted = parse({"game", "--frames=600", "--warmup=5"});
  expect(counted.frames == 600 && counted.warmup == 5 && !counted.seconds, "a warmup with a frame count");
  expect(parse({"game", "--warmup=20"}).warmup == 20, "a warmup with complete playlists");
  expect(parse({"game", "--seconds=5", "--warmup=0"}).warmup == 0, "no warmup, said explicitly");

  const std::string usage = hm::benchmark::kDecodeUsage;
  expect(usage.find("[--frames=N | --seconds=N] [--warmup=N]") != std::string::npos, "the usage names every option");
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
           {"game", "--warmup=1", "--warmup=2", "--seconds=5"},
       })
    expect(refusal(arguments) == usage, "a command line that is not the usage is answered with it");
  for (const char* value :
       {"--frames=0", "--frames=-3", "--frames=", "--frames=1.5", "--frames=five", "--frames=99999999999"})
    expect(refusal({"game", value}) == "--frames requires a positive integer per camera", value);
  for (const char* value :
       {"--seconds=0", "--seconds=-1", "--seconds=", "--seconds=2.5", "--seconds=+5", "--seconds=60s"})
    expect(refusal({"game", value}) == "--seconds requires a positive integer", value);
  for (const char* value : {"--warmup=-1", "--warmup=", "--warmup=0.5", "--warmup=soon"})
    expect(refusal({"game", value}) == "--warmup requires a whole number of seconds", value);
  expect(refusal({"game", "--frames=5", "--seconds=5"}) == "Use --frames or --seconds, not both", "frames or seconds");
  expect(refusal({"game", "--seconds=5", "--frames=5"}) == "Use --frames or --seconds, not both", "seconds or frames");
  for (const char* warmup : {"--warmup=5", "--warmup=6"})
    expect(
        refusal({"game", "--seconds=5", warmup}) == "--warmup must be shorter than --seconds",
        "a warmup that leaves nothing to measure");
  expect(refusal({"game", "--seconds=5", "--warmup=4"}).empty(), "a warmup one second short of the run");
}

void test_window_counts_between_the_looks_that_found_its_ends() {
  const Clock::time_point start{};
  DecodeOptions options;
  options.seconds = 60;
  options.warmup = 20;
  DecodeWindow window(start, options);
  expect(!window.open(), "a run with a warmup starts outside its window");
  expect(!window.Observe(start + milliseconds(10000), 3000), "ten seconds in, the run goes on");
  // During the warmup the counts are of the run so far, for the progress records.
  expect(!window.open() && window.frames() == 3000 && near(window.fps(), 300), "warmup progress is cumulative");
  expect(!window.Observe(start + milliseconds(19990), 5997) && !window.open(), "just short of the warmup's end");
  // The look that finds the warmup over comes 0.2 s late. The window opens there, not at 20 s.
  expect(!window.Observe(start + milliseconds(20200), 6060) && window.open(), "the first look past the warmup");
  expect(window.frames() == 0 && window.seconds() == 0 && window.fps() == 0, "an empty window has no rate");
  expect(!window.Observe(start + milliseconds(30200), 9060), "ten seconds into the window");
  expect(window.frames() == 3000 && near(window.seconds(), 10) && near(window.fps(), 300), "progress in the window");
  expect(!window.Observe(start + milliseconds(59990), 17997), "just short of the run's end");
  // The look that finds the time up is late too, by 0.1 s.
  expect(window.Observe(start + milliseconds(60100), 18030), "the first look past the run's end stops the camera");
  expect(window.frames() == 18030 - 6060, "the frames between the two looks");
  expect(near(window.seconds(), 39.9), "the time between the two looks, not the nominal forty seconds");
  expect(near(window.fps(), 300), "300 FPS throughout is reported as 300 FPS");
}

void test_window_without_a_warmup_is_the_whole_run() {
  const Clock::time_point start{};
  DecodeWindow window(start, DecodeOptions{});
  expect(window.open(), "no warmup: everything counts");
  expect(!window.Observe(start + milliseconds(500), 100), "no time limit: the run goes on");
  expect(!window.Observe(start + std::chrono::hours(5), 2000000), "for as long as the playlists last");
  expect(window.frames() == 2000000 && near(window.seconds(), 5 * 3600), "counted from the shared start");
  DecodeOptions timed;
  timed.seconds = 3;
  DecodeWindow bounded(start, timed);
  expect(bounded.open() && !bounded.Observe(start + milliseconds(2999), 900), "inside its three seconds");
  expect(bounded.Observe(start + milliseconds(3000), 901), "the instant the time is up");
  expect(bounded.frames() == 901 && near(bounded.seconds(), 3), "a timed run without a warmup counts from the start");
  // A look at the very instant the warmup ends opens the window.
  DecodeOptions warmed;
  warmed.warmup = 20;
  DecodeWindow exact(start, warmed);
  expect(!exact.Observe(start + milliseconds(20000), 6000) && exact.open(), "the warmup's last instant is its end");
  exact.Observe(start + milliseconds(21000), 6300);
  expect(exact.frames() == 300 && near(exact.seconds(), 1), "counted from that look");
  // A default window, as a camera has before the run starts, counts nothing.
  DecodeWindow idle;
  expect(idle.open() && idle.frames() == 0 && idle.fps() == 0, "a window nothing was observed in");
}

void test_window_that_never_opens() {
  const Clock::time_point start{};
  DecodeOptions options;
  options.warmup = 20;
  DecodeWindow window(start, options);
  // The camera's video ended five seconds in: that is its last look.
  expect(!window.Observe(start + milliseconds(5000), 1500) && !window.open(), "ended inside the warmup");
  // A last look after the warmup, with nothing decoded since, opens an empty window.
  DecodeWindow late(start, options);
  late.Observe(start + milliseconds(19000), 5700);
  late.Observe(start + milliseconds(20100), 5700);
  expect(late.open() && late.frames() == 0, "nothing after the warmup");
}

void test_wait_stops_at_the_next_instant() {
  const Clock::time_point start{};
  const auto longest = milliseconds(250);
  DecodeOptions options;
  options.seconds = 60;
  options.warmup = 20;
  DecodeWindow window(start, options);
  expect(window.Wait(start, longest) == longest, "far from the warmup's end, the usual wait");
  expect(window.Wait(start + milliseconds(19900), longest) == milliseconds(100), "no further than the warmup's end");
  expect(window.Wait(start + milliseconds(20050), longest) == Clock::duration::zero(), "overdue: look at once");
  window.Observe(start + milliseconds(20050), 1);
  expect(window.Wait(start + milliseconds(20050), longest) == longest, "then on towards the run's end");
  expect(window.Wait(start + milliseconds(59800), longest) == milliseconds(200), "no further than the run's end");
  expect(window.Wait(start + milliseconds(60000), longest) == Clock::duration::zero(), "time up: look at once");
  // Without a time limit there is no instant to wake for.
  DecodeWindow whole(start, DecodeOptions{});
  expect(whole.Wait(start + std::chrono::hours(100), longest) == longest, "complete playlists wait as usual");
}

} // namespace

int main() {
  test_options();
  test_window_counts_between_the_looks_that_found_its_ends();
  test_window_without_a_warmup_is_the_whole_run();
  test_window_that_never_opens();
  test_wait_stops_at_the_next_instant();
  return ok ? 0 : 1;
}
