// The frames of a cut offset (CutFrameOffset.h), against the plan the AMD reader makes from a saved game's
// own offsets (StereoFramePlan.h): what comes back bit for bit, what comes back a part of a nanosecond
// lower, and the places where a plan made from that is another plan.
#include "hstream/src/libs/media/CutFrameOffset.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <utility>

#include "hstream/src/libs/media/StereoFramePlan.h"

namespace {
long checks = 0;
int failures = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

struct Rate {
  int n, d;
};
// The rates the project's recordings have, and twice the fastest.
constexpr Rate kRates[] = {{60000, 1001}, {30000, 1001}, {60, 1}, {30, 1}, {50, 1}, {25, 1}, {120000, 1001}};

std::string Name(Rate rate) {
  return std::to_string(rate.n) + "/" + std::to_string(rate.d);
}

bool SameBits(double first, double second) {
  return std::memcmp(&first, &second, sizeof(first)) == 0;
}

// One nanosecond of a camera's clock, in frames.
long double Nanosecond(Rate rate) {
  return static_cast<long double>(rate.n) / (static_cast<long double>(rate.d) * 1e9L);
}

uint64_t Cut(double frames, Rate rate) {
  const auto cut = hm::media::CutFrameOffset(frames, rate.n, rate.d);
  if (!cut) {
    Expect(false, "an offset of " + std::to_string(frames) + " frames was not cut at " + Name(rate));
    return 0;
  }
  return *cut;
}

// The frames a cut offset comes back as: what the reader is given in the place of `saved`.
hm::media::FramesOfCut Back(double saved, Rate rate) {
  const auto back = hm::media::FramesOfCutOffset(Cut(saved, rate), rate.n, rate.d);
  if (!back) {
    Expect(false, "the cut of " + std::to_string(saved) + " frames has no frames at " + Name(rate));
    return {0, false};
  }
  return *back;
}

// A saved offset as a game holds one: the application writes a synchronization's result with
// std::to_string, and a launch reads the text as a double.
double Saved(double synchronized) {
  return std::stod(std::to_string(synchronized));
}

// The first frame of each camera, as the reader plans a pair of one rate from two offsets.
std::pair<uint64_t, uint64_t> Plan(double left, double right, Rate rate) {
  const auto plan = hm::media::PlanStereoFrames(0, left, right, rate.n, rate.d);
  if (!plan.ok()) {
    Expect(false, "no plan for " + std::to_string(left) + " and " + std::to_string(right) + " at " + Name(rate));
    return {0, 0};
  }
  return {plan->left_frame, plan->right_frame};
}

// The first frame of a camera of a mixed-rate pair, as the reader takes it from that camera's offset.
uint64_t Begin(double offset) {
  return static_cast<uint64_t>(offset);
}

void TestTheStatement() {
  using hm::media::CutFrameOffset;
  using hm::media::FramesOfCutOffset;
  // The reference game's own offsets: 1.062687 frames for the left camera, none for the right.
  Expect(CutFrameOffset(1.062687, 60000, 1001) == 17729161, "1.062687 frames at 59.94 cut to 17,729,161 ns");
  const auto left = FramesOfCutOffset(17729161, 60000, 1001);
  Expect(left && SameBits(left->frames, 1.062687) && left->millionth, "17,729,161 ns are 1.062687 frames again");
  const auto right = FramesOfCutOffset(0, 60000, 1001);
  Expect(right && SameBits(right->frames, 0.0) && right->millionth, "no nanoseconds are no frames");
  Expect(Plan(1.062687, 0, {60000, 1001}) == std::make_pair<uint64_t, uint64_t>(2, 1), "the reference game's plan");
  // The double nearest 0.3 lies below it, and 0.3 frames are 5,005,000 ns exactly: the cut is the
  // nanosecond before. The frames that come back are that double, not the nanosecond's first value.
  Expect(CutFrameOffset(0.3, 60000, 1001) == 5004999, "0.3 frames at 59.94 cut to 5,004,999 ns");
  const auto third = FramesOfCutOffset(5004999, 60000, 1001);
  Expect(third && SameBits(third->frames, 0.3) && third->millionth, "5,004,999 ns are the double 0.3 again");
  // What is refused.
  Expect(!CutFrameOffset(1, 0, 1) && !CutFrameOffset(1, 30, 0) && !CutFrameOffset(1, -30, 1), "a cut at no rate");
  // A rate below nought is refused for itself. No frames would else cut to no nanoseconds, and frames below
  // nought to a time.
  Expect(!CutFrameOffset(0, -30, 1) && !CutFrameOffset(-1, -30, 1), "a cut at a rate below nought");
  Expect(!CutFrameOffset(0, 30, -1) && !CutFrameOffset(-1, 30, -1), "a cut at a rate whose seconds are below nought");
  Expect(!CutFrameOffset(-0.5, 30, 1), "a cut of an offset below zero");
  Expect(!CutFrameOffset(std::nan(""), 30, 1) && !CutFrameOffset(INFINITY, 30, 1), "a cut of no number");
  Expect(!CutFrameOffset(1e30, 30, 1), "a cut past the clock");
  Expect(CutFrameOffset(-0.0, 30, 1) == 0, "a cut of minus nothing");
  Expect(
      !FramesOfCutOffset(1, 0, 1) && !FramesOfCutOffset(1, 30, 0) && !FramesOfCutOffset(1, 30, -1),
      "frames at no rate");
}

// Every multiple of half a frame of a day comes back as itself.
void TestHalfFrames() {
  for (const Rate rate : kRates) {
    const uint64_t halves = 2 * (static_cast<uint64_t>(24) * 3600 * rate.n / rate.d);
    uint64_t other = 0, unsaved = 0;
    for (uint64_t half = 0; half <= halves; ++half) {
      const double frames = static_cast<double>(half) / 2;
      const auto cut = hm::media::CutFrameOffset(frames, rate.n, rate.d);
      const auto back = cut ? hm::media::FramesOfCutOffset(*cut, rate.n, rate.d) : std::nullopt;
      other += !back || !SameBits(back->frames, frames);
      unsaved += !back || !back->millionth;
    }
    Expect(
        other == 0 && unsaved == 0,
        Name(rate) + ": of " + std::to_string(halves + 1) + " multiples of half a frame in a day, " +
            std::to_string(other) + " came back as another value and " + std::to_string(unsaved) +
            " as no multiple of a millionth");
  }
}

// Every offset the application saves comes back as itself: every multiple of a millionth of the first
// four frames, a million of them anywhere in a day, and texts written and read as a game's are.
void TestMillionths() {
  std::mt19937_64 random(47);
  for (const Rate rate : kRates) {
    uint64_t other = 0;
    for (uint64_t multiple = 0; multiple < 4000000; ++multiple) {
      const double frames = static_cast<double>(multiple) / 1e6;
      const auto cut = hm::media::CutFrameOffset(frames, rate.n, rate.d);
      const auto back = cut ? hm::media::FramesOfCutOffset(*cut, rate.n, rate.d) : std::nullopt;
      other += !back || !back->millionth || !SameBits(back->frames, frames);
    }
    Expect(other == 0, Name(rate) + ": " + std::to_string(other) + " of the first four million millionths differ");
    const uint64_t day = static_cast<uint64_t>(24) * 3600 * rate.n / rate.d * 1000000;
    std::uniform_int_distribution<uint64_t> anywhere(0, day);
    other = 0;
    for (int sample = 0; sample < 1000000; ++sample) {
      const double frames = static_cast<double>(anywhere(random)) / 1e6;
      const auto cut = hm::media::CutFrameOffset(frames, rate.n, rate.d);
      const auto back = cut ? hm::media::FramesOfCutOffset(*cut, rate.n, rate.d) : std::nullopt;
      other += !back || !back->millionth || !SameBits(back->frames, frames);
    }
    Expect(other == 0, Name(rate) + ": " + std::to_string(other) + " of a million millionths of a day differ");
    for (const double synchronized :
         {0.0, 15.0492318, 2.8785360001, 1234.56789149, 0.0000004, 0.0000005, 86399.9999996, 1.0626873016357422}) {
      const double saved = Saved(synchronized);
      const auto back = Back(saved, rate);
      Expect(
          back.millionth && SameBits(back.frames, saved),
          Name(rate) + ": the saved text " + std::to_string(synchronized) + " came back as another double");
    }
  }
}

// A pair of saved offsets plans as the saved game does, the ties of the difference included.
void TestSavedPairs() {
  for (const Rate rate : kRates) {
    // The pairs the reader's own test names, whose difference is half a frame: neither offset of the
    // first two is a multiple of half a frame.
    const std::pair<double, double> ties[] = {{.6, .1}, {.1, .6}, {.5, 0}, {0, .5}, {3.25, 1.75}, {12.75, 3.25}};
    for (const auto& [left, right] : ties) {
      const auto saved = Plan(Saved(left), Saved(right), rate);
      const auto back = Plan(Back(Saved(left), rate).frames, Back(Saved(right), rate).frames, rate);
      Expect(
          saved == back,
          Name(rate) + ": the pair " + std::to_string(left) + ", " + std::to_string(right) + " plans otherwise");
    }
    Expect(
        Plan(Back(.6, rate).frames, Back(.1, rate).frames, rate) == std::make_pair<uint64_t, uint64_t>(1, 0),
        Name(rate) + ": 0.6 and 0.1 begin at frames 1 and 0");
    Expect(
        Plan(Back(.1, rate).frames, Back(.6, rate).frames, rate) == std::make_pair<uint64_t, uint64_t>(1, 2),
        Name(rate) + ": 0.1 and 0.6 begin at frames 1 and 2");
    // Every pair of quarter frames up to ten, and each camera's own first frame for a mixed-rate pair.
    int other = 0, pairs = 0;
    for (int left = 0; left <= 40; ++left) {
      for (int right = 0; right <= 40; ++right) {
        const double first = left / 4.0, second = right / 4.0;
        const double first_back = Back(first, rate).frames, second_back = Back(second, rate).frames;
        ++pairs;
        other += Plan(first, second, rate) != Plan(first_back, second_back, rate) ||
            Begin(first) != Begin(first_back) || Begin(second) != Begin(second_back);
      }
    }
    Expect(
        other == 0,
        Name(rate) + ": " + std::to_string(other) + " of " + std::to_string(pairs) +
            " pairs of quarter frames plan otherwise");
  }
}

// An offset with more decimals than a game saves comes back within its own nanosecond: the multiple of
// a millionth there, where the nanosecond has one, and else its least value.
void TestOtherOffsets() {
  std::mt19937_64 random(4747);
  std::uniform_real_distribution<double> anywhere(0, 600);
  for (const Rate rate : kRates) {
    const long double nanosecond = Nanosecond(rate);
    const auto within = [&](double saved, const hm::media::FramesOfCut& back) {
      const long double apart = static_cast<long double>(saved) - back.frames;
      // The values of one nanosecond lie less than a nanosecond apart, to a double's step at this size.
      const long double step = std::nextafter(saved, INFINITY) - saved;
      if (Cut(back.frames, rate) != Cut(saved, rate) || std::abs(apart) > nanosecond + 2 * step)
        return false;
      if (back.millionth)
        return true;
      // The least value: nothing below it has this cut, and the saved value is not below it.
      const double below = std::nextafter(back.frames, 0.0);
      return apart >= 0 && (back.frames == 0 || Cut(below, rate) != Cut(saved, rate));
    };
    for (const double saved : {0.599999999, 7.0000000001, 3.14159265358979, 1e-9, 123456.7890123, 599.99999995}) {
      const auto back = Back(saved, rate);
      Expect(within(saved, back), Name(rate) + ": " + std::to_string(saved) + " came back outside its nanosecond");
    }
    int outside = 0, least = 0, other = 0;
    constexpr int kPairs = 20000;
    for (int pair = 0; pair < kPairs; ++pair) {
      const double left = anywhere(random), right = anywhere(random);
      const auto left_back = Back(left, rate), right_back = Back(right, rate);
      outside += !within(left, left_back) + !within(right, right_back);
      least += !left_back.millionth + !right_back.millionth;
      other += Plan(left, right, rate) != Plan(left_back.frames, right_back.frames, rate) ||
          Begin(left) != Begin(left_back.frames) || Begin(right) != Begin(right_back.frames);
    }
    Expect(
        outside == 0,
        Name(rate) + ": " + std::to_string(outside) + " random offsets came back outside their nanosecond");
    // Most nanoseconds hold no multiple of a millionth: a nanosecond is 25 to 120 billionths of a frame.
    Expect(
        least > kPairs, Name(rate) + ": only " + std::to_string(least) + " of 40,000 random offsets were least values");
    Expect(other == 0, Name(rate) + ": " + std::to_string(other) + " of 20,000 random pairs plan otherwise");
  }
}

// Where a plan made from the frames that come back is another plan: an offset that shares its
// nanosecond with a whole frame, or a difference of the two within two nanoseconds of a tie. Each
// is an offset with more decimals than a game saves.
void TestWhereAPlanDiffers() {
  using Frames = std::pair<uint64_t, uint64_t>;
  for (const Rate rate : kRates) {
    const long double nanosecond = Nanosecond(rate);
    const auto past = [&](double frames, long double part) { return static_cast<double>(frames + part * nanosecond); };
    // Seven frames and a quarter of a nanosecond: the nanosecond is seven frames', which come back.
    const double above = past(7, .25L);
    Expect(
        above > 7 && Cut(above, rate) == Cut(7, rate),
        Name(rate) + ": a quarter nanosecond past 7 frames is in their nanosecond");
    Expect(SameBits(Back(above, rate).frames, 7.0), Name(rate) + ": it comes back as 7 frames");
    // The saved game begins its left camera at frame 8, the frames that come back at frame 7.
    Expect(
        Plan(above, 3, rate) == Frames(8, 4) &&
            Plan(Back(above, rate).frames, Back(3, rate).frames, rate) == Frames(7, 3),
        Name(rate) + ": the left camera begins one frame earlier");
    // A quarter of a nanosecond before seven frames. Where seven frames lie inside their nanosecond, it
    // shares it, and a camera of a mixed-rate pair begins at frame 7 where the saved game begins it at 6.
    // Where they are its first value, as at 50 and 25 frames a second, it lies in the nanosecond before.
    const double below = past(7, -.25L);
    const bool shares = Cut(below, rate) == Cut(7, rate);
    const bool whole_nanoseconds = static_cast<unsigned __int128>(7) * rate.d * 1000000000 % rate.n == 0;
    Expect(shares == !whole_nanoseconds, Name(rate) + ": whether 7 frames lie inside their nanosecond");
    Expect(
        whole_nanoseconds == (rate.d == 1 && (rate.n == 50 || rate.n == 25)), Name(rate) + ": which rates those are");
    Expect(
        Begin(below) == 6 && Begin(Back(below, rate).frames) == (shares ? 7u : 6u),
        Name(rate) + ": where a mixed-rate camera begins just before a whole frame");
    Expect(
        Plan(below, 3, rate) == Plan(Back(below, rate).frames, Back(3, rate).frames, rate),
        Name(rate) + ": a pair of one rate plans alike just before a whole frame");
    // A difference a quarter of a nanosecond short of three and a half frames rounds to three; the
    // frames that come back differ by three and a half, which rounds to four.
    const double tie = past(3.5, .25L);
    Expect(Cut(tie, rate) == Cut(3.5, rate) && SameBits(Back(tie, rate).frames, 3.5), Name(rate) + ": past 3.5 frames");
    Expect(
        Plan(7, tie, rate) == Frames(7, 4) && Plan(Back(7, rate).frames, Back(tie, rate).frames, rate) == Frames(7, 3),
        Name(rate) + ": the cameras' difference is one frame more");
    // Both at once: the right camera begins two frames earlier.
    const double tie_past = past(3.5, .3L);
    Expect(
        Plan(above, tie_past, rate) == Frames(8, 5) &&
            Plan(Back(above, rate).frames, Back(tie_past, rate).frames, rate) == Frames(7, 3),
        Name(rate) + ": both at once");
  }
}

// An offset so large that no double lies in its nanosecond has no frames.
void TestPastADouble() {
  // 2^62 ns at 59.94 are 276 billion frames, where a double's step is 61 millionths of a frame and a
  // nanosecond 60 billionths: of a thousand nanoseconds in a row there, at most a few hold a double.
  int none = 0;
  for (uint64_t ns = (UINT64_C(1) << 62); ns < (UINT64_C(1) << 62) + 1000; ++ns) {
    const auto back = hm::media::FramesOfCutOffset(ns, 60000, 1001);
    none += !back;
    if (back)
      Expect(hm::media::CutFrameOffset(back->frames, 60000, 1001) == ns, "frames that do not cut to their nanosecond");
  }
  Expect(
      none >= 990, "only " + std::to_string(none) + " of a thousand nanoseconds past a double's step have no frames");
  // Past 2^53 millionths a double does not hold each multiple of a millionth, and frames that come back are
  // named a least value whatever they are. 9.1 billion frames at 25 a second are 364,000,000,000,000,000 ns
  // exactly: they come back as themselves, and as no multiple of a millionth.
  constexpr uint64_t kLarge = UINT64_C(364000000000000000);
  Expect(hm::media::CutFrameOffset(9.1e9, 25, 1) == kLarge, "9.1 billion frames at 25 a second cut exactly");
  const auto large = hm::media::FramesOfCutOffset(kLarge, 25, 1);
  Expect(
      large && SameBits(large->frames, 9.1e9) && !large->millionth,
      "frames past 2^53 millionths come back as a least value");
}

// Where a nanosecond holds only a few doubles the search has little room to move in. Every nanosecond of a
// stretch there comes back as the least double that cuts to it, or as the multiple of a millionth it holds,
// and as nothing where no double cuts to it. The doubles are walked one by one beside the search.
void TestAFewDoublesInANanosecond() {
  // From 2^25 frames on a double's step is 7 billionths of a frame, from 2^26 on 15 and from 2^27 on 30; a
  // nanosecond is 25 to 120.
  int widths[6] = {};
  for (const double from : {33554432.0, 67108864.0, 134217728.0}) {
    for (const Rate rate : kRates) {
      double walked = from;
      const uint64_t first = Cut(walked, rate);
      while (Cut(walked, rate) == first)
        walked = std::nextafter(walked, INFINITY);
      constexpr int kNanoseconds = 20000;
      int other = 0, missing = 0, invented = 0;
      for (uint64_t ns = first + 1; ns <= first + kNanoseconds; ++ns) {
        // The walk stands at the first double past the nanosecond before: this one's least, where it has one.
        const double least = walked;
        int doubles = 0;
        for (; Cut(walked, rate) == ns; walked = std::nextafter(walked, INFINITY))
          ++doubles;
        ++widths[std::min(doubles, 5)];
        const auto back = hm::media::FramesOfCutOffset(ns, rate.n, rate.d);
        if (doubles == 0) {
          invented += back.has_value();
        } else if (!back) {
          ++missing;
        } else if (back->millionth) {
          const double multiple = std::round(back->frames * 1e6) / 1e6;
          other += Cut(back->frames, rate) != ns || !SameBits(multiple, back->frames);
        } else {
          other += !SameBits(back->frames, least);
        }
      }
      const std::string where = Name(rate) + " from " + std::to_string(static_cast<long long>(from)) + " frames: ";
      Expect(missing == 0, where + std::to_string(missing) + " nanoseconds that hold a double came back as nothing");
      Expect(invented == 0, where + std::to_string(invented) + " nanoseconds that hold no double came back as frames");
      Expect(other == 0, where + std::to_string(other) + " nanoseconds came back as another value than their least");
    }
  }
  // The stretches hold what they are walked for.
  Expect(
      widths[0] > 0 && widths[1] > 0 && widths[2] > 0 && widths[3] > 0 && widths[4] > 0,
      "the stretches hold nanoseconds of no double and of one, two, three and four: " + std::to_string(widths[0]) +
          ", " + std::to_string(widths[1]) + ", " + std::to_string(widths[2]) + ", " + std::to_string(widths[3]) +
          ", " + std::to_string(widths[4]));
}
} // namespace

int main() {
  TestTheStatement();
  TestHalfFrames();
  TestMillionths();
  TestSavedPairs();
  TestOtherOffsets();
  TestWhereAPlanDiffers();
  TestPastADouble();
  TestAFewDoublesInANanosecond();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
