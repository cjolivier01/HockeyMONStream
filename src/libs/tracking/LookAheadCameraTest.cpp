// The planned Program camera: its shortest path against a slow reference, the pieces a plan is made of, and what
// a plan does with a play that stays, drifts and rushes.
#include "hstream/src/libs/tracking/LookAheadCamera.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "yaml-cpp/yaml.h"

namespace {
using namespace hm::tracking;
using Values = std::vector<double>;
constexpr double kRate = 60.0;

void Check(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
template <typename T>
std::string Show(const T& value) {
  std::ostringstream text;
  text << value;
  return text.str();
}
void Near(double actual, double expected, double tolerance, const std::string& what) {
  if (!(std::abs(actual - expected) <= tolerance))
    throw std::runtime_error(
        what + ": " + Show(actual) + ", expected " + Show(expected) + " within " + Show(tolerance));
}

// The baseline's settings.
LookAheadSettings Settings() {
  return {0.12, 1.0, 0.15, 0.35, 2.0, 0.4, 0.25, 0.45, 0.2, 0.35, 0.5, 0.25, 1.0, 8};
}
Values Times(size_t count) {
  Values t(count);
  for (size_t i = 0; i < count; ++i)
    t[i] = static_cast<double>(i) / kRate;
  return t;
}
double Length(const Values& x, const Values& y) {
  double length = 0;
  for (size_t i = 1; i < x.size(); ++i)
    length += std::hypot(x[i] - x[i - 1], y[i] - y[i - 1]);
  return length;
}
// The shortest path by relaxation: each point goes to the chord of its neighbours, kept inside its door, until
// nothing moves. Slow, and only for a few doors.
Values Reference(const Values& x, const Values& lo, const Values& hi) {
  const int n = static_cast<int>(x.size());
  Values y(x.size());
  for (int i = 0; i < n; ++i)
    y[i] = 0.5 * (lo[i] + hi[i]);
  for (int pass = 0; pass < 200000; ++pass) {
    double moved = 0;
    const auto relax = [&](int i) {
      const double target = i == 0 ? y[1]
          : i == n - 1             ? y[n - 2]
                                   : y[i - 1] + (y[i + 1] - y[i - 1]) * (x[i] - x[i - 1]) / (x[i + 1] - x[i - 1]);
      const double next = std::min(std::max(target, lo[i]), hi[i]);
      moved = std::max(moved, std::abs(next - y[i]));
      y[i] = next;
    };
    for (int i = 0; i < n; ++i)
      relax(i);
    for (int i = n - 2; i >= 0; --i)
      relax(i);
    if (moved < 1e-11)
      break;
  }
  return y;
}

void ShortestPath() {
  std::mt19937 random(7);
  std::uniform_real_distribution<double> step(-1.0, 1.0), gap(0.05, 1.5), stride(0.5, 2.0);
  for (int round = 0; round < 300; ++round) {
    const int n = 2 + round % 40;
    Values x(n), lo(n), hi(n);
    double at = 0, middle = 0;
    for (int i = 0; i < n; ++i) {
      at += stride(random);
      middle += step(random) * (round % 3 == 0 ? 3.0 : 1.0);
      const double half = gap(random);
      x[i] = at;
      lo[i] = middle - half;
      hi[i] = middle + half;
    }
    const Values path = look_ahead::TautString(x, lo, hi);
    Check(path.size() == x.size(), "a corridor has a path");
    for (int i = 0; i < n; ++i)
      Check(path[i] >= lo[i] - 1e-9 && path[i] <= hi[i] + 1e-9, "the path goes through every door");
    Near(Length(x, path), Length(x, Reference(x, lo, hi)), 1e-6, "the path is the shortest, round " + Show(round));
  }
  // One level fits every door: the path is that level, the middle of what fits.
  const Values level = look_ahead::TautString({0, 1, 2, 3}, {0, 1, 0.5, 0}, {4, 3, 5, 2});
  Check(level == Values({1.5, 1.5, 1.5, 1.5}), "one level through doors that share one");
  Check(look_ahead::TautString({0, 1}, {0, 3}, {1, 2}).empty(), "a door with its floor above its ceiling has no path");
  Check(look_ahead::TautString({}, {}, {}).empty(), "no doors, no path");
  const Values single = look_ahead::TautString({0}, {2}, {4});
  Check(single == Values({3}), "one door");
}

void Holds() {
  // Doors at 0..1 for five samples, at 2..3 for four, at 0..1 for two.
  const Values lo = {0, 0, 0, 0, 0, 2, 2, 2, 2, 0, 0}, hi = {1, 1, 1, 1, 1, 3, 3, 3, 3, 1, 1};
  const auto holds = look_ahead::FindHolds(lo, hi, 3);
  Check(holds.size() == 2, "stretches shorter than the minimum are no holds");
  Check(holds[0].first == 0 && holds[0].last == 4 && holds[0].level == 1, "a hold waits nearest the door above it");
  Check(holds[1].first == 5 && holds[1].last == 8 && holds[1].level == 2, "and nearest the door below it");
  const auto all = look_ahead::FindHolds(lo, hi, 1);
  Check(
      all.size() == 3 && all[2].first == 9 && all[2].level == 1,
      "the last hold keeps the level nearest the one before");
  const auto one = look_ahead::FindHolds({0, 0}, {2, 2}, 1);
  Check(one.size() == 1 && one[0].level == 1, "a lone hold takes the middle");
}

// A plan for a play target of the given centres, 1000 wide and 400 high, in an arena 8000 by 2600.
LookAheadInput Input(const Values& centres) {
  LookAheadInput input;
  input.time_s = Times(centres.size());
  for (const double centre : centres)
    input.target.push_back({centre - 500, 1100, centre + 500, 1500});
  input.arena = {0, 0, 8000, 2600};
  input.min_width = 800;
  input.max_width = 8000;
  input.scale = 1.4;
  return input;
}
double StillShare(const std::vector<CameraBox>& plan) {
  size_t still = 0;
  for (size_t i = 1; i < plan.size(); ++i)
    still += plan[i].left == plan[i - 1].left && plan[i].top == plan[i - 1].top && plan[i].right == plan[i - 1].right;
  return static_cast<double>(still) / static_cast<double>(plan.size() - 1);
}
// The fastest zoom, pan and tilt of a plan between two samples, as shares of the settings' fastest. A step's frame
// width is the mean of its two samples' widths.
struct Speeds {
  double zoom = 0, pan = 0, tilt = 0;
};
Speeds SpeedsOf(const LookAheadInput& input, const std::vector<CameraBox>& plan, const LookAheadSettings& settings) {
  Speeds speeds;
  for (size_t i = 1; i < plan.size(); ++i) {
    const double seconds = input.time_s[i] - input.time_s[i - 1];
    const double width = 0.5 * (plan[i].width() + plan[i - 1].width());
    const double pan = 0.5 * (plan[i].left + plan[i].right - plan[i - 1].left - plan[i - 1].right);
    const double tilt = 0.5 * (plan[i].top + plan[i].bottom - plan[i - 1].top - plan[i - 1].bottom);
    speeds.zoom = std::max(
        speeds.zoom, std::abs(std::log(plan[i].width() / plan[i - 1].width())) / seconds / settings.zoom_max_speed);
    speeds.pan = std::max(speeds.pan, std::abs(pan) / seconds / width / settings.pan_max_speed);
    speeds.tilt = std::max(speeds.tilt, std::abs(tilt) / seconds / width / settings.pan_max_speed);
  }
  return speeds;
}
// What every plan is: a frame for each sample, of the Program's shape, inside the arena, and no step of it faster
// than the settings' fastest.
void CheckFrames(const LookAheadInput& input, const std::vector<CameraBox>& plan, const LookAheadSettings& settings) {
  Check(plan.size() == input.target.size(), "one frame for each sample");
  for (const auto& frame : plan) {
    Near(frame.width() / frame.height(), input.aspect, 1e-9, "the frame has the Program's shape");
    Check(
        frame.left >= input.arena.left - 1e-6 && frame.right <= input.arena.right + 1e-6 &&
            frame.top >= input.arena.top - 1e-6 && frame.bottom <= input.arena.bottom + 1e-6,
        "the frame stays in the arena");
  }
  const auto speeds = SpeedsOf(input, plan, settings);
  Check(speeds.zoom <= 1 + 1e-9, "no step zooms faster than the fastest zoom: " + Show(speeds.zoom) + " of it");
  Check(speeds.pan <= 1 + 1e-9, "no step pans faster than the fastest pan: " + Show(speeds.pan) + " of it");
  Check(speeds.tilt <= 1 + 1e-9, "no step tilts faster than the fastest pan: " + Show(speeds.tilt) + " of it");
}

// A box seen in a mirror: left for right and top for bottom, about the arena's centre.
CameraBox Mirrored(const CameraBox& arena, const CameraBox& box) {
  const double across = arena.left + arena.right, down = arena.top + arena.bottom;
  return {across - box.right, down - box.bottom, across - box.left, down - box.top};
}
// The same play seen in a mirror. A move to the right becomes one to the left and a tilt downwards one upwards,
// which go through the other two passes of the speed limit and come to the arena's other two edges.
LookAheadInput Mirrored(LookAheadInput input) {
  for (auto& box : input.target)
    box = Mirrored(input.arena, box);
  return input;
}

// Every plan this test makes comes through here, so each is checked for the frame's shape, the arena and the three
// fastest speeds, and so is the plan of the same play seen in a mirror. A mirror changes the side and nothing
// else: the plan of the play seen in it has to be the play's own plan seen in it, frame for frame, so that a move
// to the left or upwards is planned as the same move to the right or downwards is. Of the plans made here the two
// are within 3e-10 px of each other. The inputs that are no input make no plan, and are given to PlanLookAhead
// itself.
std::vector<CameraBox> Plan(const LookAheadInput& input, const LookAheadSettings& settings) {
  auto plan = PlanLookAhead(input, settings);
  CheckFrames(input, plan, settings);
  const auto mirrored = Mirrored(input);
  try {
    const auto reflection = PlanLookAhead(mirrored, settings);
    CheckFrames(mirrored, reflection, settings);
    double apart = 0;
    size_t at = 0;
    for (size_t i = 0; i < plan.size(); ++i) {
      const CameraBox seen = Mirrored(input.arena, plan[i]);
      const double here = std::max(
          {std::abs(reflection[i].left - seen.left),
           std::abs(reflection[i].top - seen.top),
           std::abs(reflection[i].right - seen.right),
           std::abs(reflection[i].bottom - seen.bottom)});
      if (here > apart) {
        apart = here;
        at = i;
      }
    }
    Check(
        apart <= 1e-6,
        "its plan is not the play's own plan seen in the mirror: " + Show(apart) + " px away at sample " + Show(at));
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string("seen in a mirror, ") + error.what());
  }
  return plan;
}

void StandsWhilePlayStaysNear() {
  // The target wanders five percent of the frame's width either way for twenty seconds.
  Values centres;
  for (int i = 0; i < 20 * 60; ++i)
    centres.push_back(4000 + 70 * std::sin(i * 0.05) + 40 * std::sin(i * 0.31));
  const auto input = Input(centres);
  const auto plan = Plan(input, Settings());
  Near(StillShare(plan), 1.0, 0, "a play that stays in the hold zone moves the camera nowhere");
  // The play needs 1400. The frame may be 15% narrower and 35% wider, and stands in the middle of that.
  Near(plan[0].width(), 1400 * std::sqrt(0.85 * 1.35), 1e-6, "the frame is the middle of the play's zoom band");
}

void LeavesEarlyAndArrivesEased() {
  // The play stands for ten seconds, crosses 1500 in three seconds, which a pan at its cap can follow, and stands
  // for ten.
  Values centres;
  for (int i = 0; i < 23 * 60; ++i) {
    const double second = i / kRate;
    centres.push_back(second < 10 ? 2000 : second < 13 ? 2000 + 500 * (second - 10) : 3500);
  }
  const auto input = Input(centres);
  const auto plan = Plan(input, Settings());
  const auto centre = [&](double second) {
    const auto& frame = plan[static_cast<size_t>(second * kRate)];
    return 0.5 * (frame.left + frame.right);
  };
  Check(centre(2) == centre(5), "the camera stands while the play stands");
  Check(centre(10) > centre(5) + 1, "it has left by the time the play does: it knew");
  Check(centre(22) == centre(18) && centre(22) > 3200, "it stands again where the play went");
  double fastest = 0, roughest = 0;
  Values speeds;
  for (size_t i = 1; i < plan.size(); ++i)
    speeds.push_back((plan[i].left + plan[i].right - plan[i - 1].left - plan[i - 1].right) / 2 * kRate);
  for (size_t i = 0; i < speeds.size(); ++i) {
    fastest = std::max(fastest, std::abs(speeds[i]) / plan[i].width());
    if (i)
      roughest = std::max(roughest, std::abs(speeds[i] - speeds[i - 1]) * kRate / plan[i].width());
  }
  Check(fastest <= 0.45 + 1e-6, "it never pans faster than its cap: " + Show(fastest));
  // A move that started at once at the cap would change speed by 27 frame widths a second per second.
  Check(roughest < 4, "its moves start and stop eased: " + Show(roughest));
  // The play's box is in the frame all along, but for the ease's rounding at the ends of the rush.
  double worst = 0;
  for (size_t i = 0; i < plan.size(); ++i)
    worst = std::max({worst, plan[i].left - input.target[i].left, input.target[i].right - plan[i].right});
  Check(worst < 0.05 * plan[0].width(), "the play stays in the frame: " + Show(worst));
}

// The fastest pan and the sharpest change of pan speed of a plan, in frame widths a second and a second squared.
struct Motion {
  double fastest = 0, roughest = 0;
};
Motion MotionOf(const std::vector<CameraBox>& plan) {
  Motion motion;
  Values speeds;
  for (size_t i = 1; i < plan.size(); ++i)
    speeds.push_back((plan[i].left + plan[i].right - plan[i - 1].left - plan[i - 1].right) / 2 * kRate);
  for (size_t i = 0; i < speeds.size(); ++i) {
    motion.fastest = std::max(motion.fastest, std::abs(speeds[i]) / plan[i].width());
    if (i)
      motion.roughest = std::max(motion.roughest, std::abs(speeds[i] - speeds[i - 1]) * kRate / plan[i].width());
  }
  return motion;
}

void HoldsThroughSlowDrift() {
  // The play drifts 600 across twenty seconds: slower than any move, and further than one frame can stand for. The
  // shortest path through that corridor is one glide from end to end. With its holds pinned first, the camera
  // stands, moves once and stands.
  Values centres;
  for (int i = 0; i < 20 * 60; ++i)
    centres.push_back(3000 + 600.0 * i / (20 * 60));
  const auto input = Input(centres);
  const auto plan = Plan(input, Settings());
  Check(StillShare(plan) > 0.8, "a slow drift is followed in holds, not in one glide: " + Show(StillShare(plan)));
  Check(plan.front().left != plan.back().left, "and the camera did follow it");
}

void KeepsToItsCapThroughARush() {
  // The play crosses 3000 in two seconds, twice what a pan may do, to the right and then to the left. The camera
  // leaves before the play does, never pans faster than its cap, and the play runs ahead of it for a moment.
  for (const bool leftwards : {false, true}) {
    Values centres;
    for (int i = 0; i < 24 * 60; ++i) {
      const double second = i / kRate;
      const double along = second < 10 ? 0 : second < 12 ? 1500 * (second - 10) : 3000;
      centres.push_back(leftwards ? 5000 - along : 2000 + along);
    }
    const auto input = Input(centres);
    const auto plan = Plan(input, Settings());
    const auto centre = [&](double second) {
      const auto& frame = plan[static_cast<size_t>(second * kRate)];
      const double at = 0.5 * (frame.left + frame.right);
      return leftwards ? 7000 - at : at; // mirrored, a move to the left reads as the one to the right
    };
    const auto speeds = SpeedsOf(input, plan, Settings());
    Check(speeds.pan > 0.9, "a rush faster than the cap is followed at the cap: " + Show(speeds.pan));
    Check(centre(9.5) > centre(5) + 50, "the camera has left before the play does");
    Check(centre(23) == centre(20) && centre(23) > 4700, "and stands where the play went");
  }
}

void StaysInTheArenaWhileItWidens() {
  // A play at the arena's edge spreads to three times its width. The frame widens with it and has to move away
  // from the edge as it does: its centre follows the edge of where it may be, which curves where the zoom
  // starts and stops, and the ease must not carry the frame over the edge there. At each of the four edges: by
  // the left one the frame's pan follows the edge and by the top one its tilt, and the right and the bottom are
  // those two plays seen in a mirror. That no frame is over the edge is what the helper holds every plan to.
  for (const bool sideways : {true, false})
    for (const bool far : {false, true}) {
      auto input = Input(Values(30 * 60, 4000));
      for (size_t i = 0; i < input.target.size(); ++i) {
        const double second = static_cast<double>(i) / kRate;
        const double grown = 1 + 2 * std::min(std::max((second - 10) / 3, 0.0), 1.0);
        input.target[i] = sideways ? CameraBox{600 - 500 * grown, 1100, 600 + 500 * grown, 1500}
                                   : CameraBox{4000 - 300 * grown, 100, 4000 + 300 * grown, 500};
      }
      if (far)
        input = Mirrored(input);
      const std::string edge =
          std::string("by the ") + (sideways ? (far ? "right" : "left") : (far ? "bottom" : "top")) + " edge";
      std::vector<CameraBox> plan;
      try {
        plan = Plan(input, Settings());
      } catch (const std::exception& error) {
        throw std::runtime_error(edge + ", " + error.what());
      }
      Check(plan[25 * 60].width() > 1.5 * plan[5 * 60].width(), "the frame widened, " + edge);
      const auto& wide = plan[25 * 60];
      Near(
          sideways ? (far ? input.arena.right - wide.right : wide.left - input.arena.left)
                   : (far ? input.arena.bottom - wide.bottom : wide.top - input.arena.top),
          0,
          1e-6,
          "the widened frame is at the arena's edge, " + edge);
    }
}

// A play that moves 700 a second for five seconds, to the right or to the left, while it draws together from 1700
// wide to 700 or spreads from 700 to 1700.
LookAheadInput RushWhileThePlayChanges(bool leftwards, bool spreads) {
  Values centres;
  for (int i = 0; i < 26 * 60; ++i) {
    const double second = i / kRate;
    const double along = second < 10 ? 0 : second < 15 ? 700 * (second - 10) : 3500;
    centres.push_back(leftwards ? 5500 - along : 2000 + along);
  }
  auto input = Input(centres);
  for (size_t i = 0; i < input.target.size(); ++i) {
    const double second = static_cast<double>(i) / kRate;
    const double changed = second < 10 ? 0 : second < 15 ? (second - 10) / 5 : 1;
    const double reach = spreads ? 350 + 500 * changed : 850 - 500 * changed;
    input.target[i].left = centres[i] - reach;
    input.target[i].right = centres[i] + reach;
  }
  return input;
}

void KeepsToItsCapWhileTheFrameNarrows() {
  // The play moves 700 a second for five seconds while it draws together, from 1700 wide to 700. A glide that is
  // level in pixels is inside the cap of the wide frame it starts in and past the cap of the narrow one it ends
  // in: the pan keeps to the cap of the frame it has, to the right and to the left.
  for (const bool leftwards : {false, true}) {
    const std::string way = leftwards ? ", to the left" : ", to the right";
    const auto input = RushWhileThePlayChanges(leftwards, false);
    const auto plan = Plan(input, Settings());
    Check(plan[9 * 60].width() > 1.4 * plan[20 * 60].width(), "the frame narrowed with the play" + way);
    const auto speeds = SpeedsOf(input, plan, Settings());
    Check(speeds.pan > 0.99, "and the pan went as fast as it may" + way + ": " + Show(speeds.pan));
  }
}

void KeepsToItsCapWhileTheFrameWidens() {
  // The same rush while the play spreads, from 700 wide to 1700: the glide is past the cap of the narrow frame
  // it starts in and inside the cap of the wide one it ends in. To the right and to the left.
  for (const bool leftwards : {false, true}) {
    const std::string way = leftwards ? ", to the left" : ", to the right";
    const auto input = RushWhileThePlayChanges(leftwards, true);
    const auto plan = Plan(input, Settings());
    Check(plan[20 * 60].width() > 1.4 * plan[9 * 60].width(), "the frame widened with the play" + way);
    const auto speeds = SpeedsOf(input, plan, Settings());
    Check(speeds.pan > 0.99, "and the pan went as fast as it may" + way + ": " + Show(speeds.pan));
  }
}

void KeepsItsZoomToItsCap() {
  // The play spreads to three times its width in half a second and draws together again as fast. The frame
  // widens and narrows no faster than its cap, which takes it three seconds each way.
  auto input = Input(Values(40 * 60, 4000));
  for (size_t i = 0; i < input.target.size(); ++i) {
    const double second = static_cast<double>(i) / kRate;
    const double grown =
        std::min(std::max((second - 10) / 0.5, 0.0), 1.0) - std::min(std::max((second - 25) / 0.5, 0.0), 1.0);
    input.target[i].left = 4000 - 500 * (1 + 2 * grown);
    input.target[i].right = 4000 + 500 * (1 + 2 * grown);
  }
  const auto plan = Plan(input, Settings());
  const auto speeds = SpeedsOf(input, plan, Settings());
  Check(speeds.zoom > 0.9, "a play that spreads at once is followed at the zoom's cap: " + Show(speeds.zoom));
  Check(plan[20 * 60].width() > 1.8 * plan[5 * 60].width(), "the frame widened for the play");
  Check(plan[39 * 60].width() < 0.6 * plan[20 * 60].width(), "and narrowed again");
  Check(plan[5 * 60].width() == plan[2 * 60].width(), "from a frame that stood");
  // A move of the zoom between two holds that leave it no room goes at the move's speed, which is slower.
  double ramp = 0;
  for (size_t i = 26 * 60; i < plan.size(); ++i)
    ramp = std::max(ramp, std::abs(std::log(plan[i].width() / plan[i - 1].width())) * kRate);
  Check(ramp <= Settings().zoom_max_speed * (1 + 1e-9), "the zoom back is inside the cap: " + Show(ramp));
}

void TiltsWithThePlay() {
  // An arena that does not begin at nothing and is not the frame's shape. The play wanders a little near the top
  // for ten seconds, goes down to the bottom edge in eight, and stays.
  LookAheadInput input;
  const size_t count = 30 * 60;
  input.time_s = Times(count);
  input.arena = {1000, 300, 9000, 3300};
  input.min_width = 800;
  input.max_width = 8000;
  input.scale = 1.4;
  for (size_t i = 0; i < count; ++i) {
    const double second = static_cast<double>(i) / kRate;
    const double middle = second < 10 ? 700 + 30 * std::sin(second * 2.0)
        : second < 18                 ? 700 + (3100 - 700) * (second - 10) / 8
                                      : 3100;
    input.target.push_back({4550, middle - 250, 5450, middle + 250});
  }
  const auto plan = Plan(input, Settings());
  const auto middle = [&](double second) {
    const auto& frame = plan[static_cast<size_t>(second * kRate)];
    return 0.5 * (frame.top + frame.bottom);
  };
  Check(middle(2) == middle(8), "the tilt stands while the play wanders inside its hold zone");
  const auto& early = plan[5 * 60];
  Check(
      early.top <= input.target[5 * 60].top + 1e-6 && early.bottom >= input.target[5 * 60].bottom - 1e-6,
      "the frame holds the play near the arena's top: " + Show(early.top) + " to " + Show(early.bottom));
  Check(early.top >= 300 - 1e-6, "inside the arena");
  // At rest by the bottom edge: the play's box reaches past the arena, and the frame stops at the edge.
  const auto& late = plan[29 * 60];
  Near(late.bottom, 3300, 1e-6, "the frame comes to rest at the arena's bottom edge");
  Check(middle(29) == middle(25), "and stands there");
  // All the way down, until the arena's bottom edge stops the frame in the move's last second, the tilt aims
  // where the play will be a quarter of a second later, and stays inside its hold zone around that place, which
  // is a share of the frame's height. A tilt that aimed at the play itself would trail some 75 px further
  // behind, 70 px outside the zone.
  const size_t lead = 15; // a quarter of a second
  double room = Settings().hold * plan[10 * 60].height(); // the least the frame has left of its zone
  for (size_t i = 10 * 60; i <= 17 * 60; ++i) {
    const double ahead = 0.5 * (input.target[i + lead].top + input.target[i + lead].bottom);
    const double from = 0.5 * (plan[i].top + plan[i].bottom) - ahead;
    const double zone = Settings().hold * plan[i].height();
    Check(
        std::abs(from) <= zone,
        "the tilt keeps to a hold zone of the frame's height around where the play will be: " + Show(from) +
            " from it at sample " + Show(i));
    room = std::min(room, zone - std::abs(from));
  }
  // And no further ahead than that. The play leaves the frame behind as it sets off, and the frame comes within
  // 4 px of the zone's edge: aimed one sample further ahead, which is 5 px, it would stay 10 px inside.
  Check(room < 6, "the tilt comes to the edge of its hold zone as the play sets off: " + Show(room) + " px from it");
}

void KeepsItsTiltToItsCap() {
  // The play drops 1500 in half a second, and in another play rises as far as fast: 4.4 times what a tilt may do
  // in its frame, which is 1500 wide and 844 high. The tilt has the pan's fastest speed in the pan's unit, frame
  // widths a second, though it moves the frame along its height: 675 a second here, 0.8 of the frame's height.
  // No step tilts faster than that, which the helper holds every plan to: SpeedsOf measures a tilt against the
  // frame's width, as it does a pan. The tilt goes as fast as that, and the camera leaves before the play does.
  for (const bool upwards : {false, true}) {
    const std::string way = upwards ? ", upwards" : ", downwards";
    auto input = Input(Values(30 * 60, 4000));
    input.arena = {0, 0, 8000, 6000};
    for (size_t i = 0; i < input.target.size(); ++i) {
      const double along = 1500 * std::min(std::max((static_cast<double>(i) / kRate - 10) / 0.5, 0.0), 1.0);
      const double middle = upwards ? 4000 - along : 2000 + along;
      input.target[i] = {3500, middle - 200, 4500, middle + 200};
    }
    const auto plan = Plan(input, Settings());
    const auto middle = [&](double second) {
      const auto& frame = plan[static_cast<size_t>(second * kRate)];
      const double at = 0.5 * (frame.top + frame.bottom);
      return upwards ? 6000 - at : at; // mirrored, a move upwards reads as the one downwards
    };
    const auto speeds = SpeedsOf(input, plan, Settings());
    Check(
        speeds.tilt > 0.9,
        "a drop faster than the cap is followed at the cap, which is in frame widths" + way + ": " + Show(speeds.tilt));
    Check(middle(5) == middle(2), "the tilt stands while the play stands" + way);
    Check(middle(9.5) > middle(5) + 50, "the camera has left before the play does" + way);
    Check(middle(29) == middle(20), "and stands again" + way);
    Check(
        std::abs(middle(29) - 3500) <= Settings().hold * plan.back().height() + 1e-6,
        "where the play went, inside a hold zone of the frame's height" + way + ": " + Show(middle(29)));
  }
}

void PlansAFrameOfAnotherShape() {
  // A Program frame that is not sixteen by nine: four by three, square, and 2.39 to one. Every frame of every
  // plan has the shape asked for and is inside the arena; the helper holds each plan to that.
  for (const double aspect : {4.0 / 3.0, 1.0, 2.39}) {
    const std::string shape = ", for a frame " + Show(aspect) + " times as wide as it is high";
    // A play higher than it is wide, 400 by 900, that stands. The frame is as high as the play needs, in the
    // middle of its zoom band, and as wide as its shape makes that.
    auto tall = Input(Values(10 * 60, 4000));
    tall.aspect = aspect;
    for (auto& box : tall.target)
      box = {3800, 850, 4200, 1750};
    const auto framed = Plan(tall, Settings());
    const double needed = 900 * 1.4 * std::sqrt(0.85 * 1.35);
    Near(framed[300].height(), needed, 1e-6, "the play's height sets the frame's" + shape);
    Near(framed[300].width(), needed * aspect, 1e-6, "and the frame's shape its width" + shape);
    // A play that crosses the arena, across and down, in twenty seconds: the pan and the tilt both follow.
    auto crossing = Input(Values(20 * 60, 4000));
    crossing.aspect = aspect;
    for (size_t i = 0; i < crossing.target.size(); ++i) {
      const double along = static_cast<double>(i) / static_cast<double>(crossing.target.size());
      crossing.target[i] = {1500 + 3000 * along, 500 + 700 * along, 2500 + 3000 * along, 1300 + 700 * along};
    }
    const auto followed = Plan(crossing, Settings());
    Check(
        followed.back().left > followed.front().left + 2000 && followed.back().top > followed.front().top + 300,
        "the frame follows a play across and down" + shape);
    // A play larger than any frame: the widest frame is as high as the arena, and its shape makes its width.
    auto large = Input(Values(300, 4000));
    large.aspect = aspect;
    large.max_width = 0;
    for (auto& box : large.target)
      box = {500, 200, 7500, 2400};
    const auto widest = Plan(large, Settings());
    Near(widest[150].height(), 2600, 1e-6, "the widest frame is as high as the arena" + shape);
    Near(widest[150].width(), 2600 * aspect, 1e-6, "and as wide as its shape makes that" + shape);
  }
}

void StandsInWhatTheArenaLeavesOfItsHoldZone() {
  // A play stands with its centre 800 from a side of the arena, or 450 from its top or its bottom: nearer than
  // half a frame and the frame's hold zone together, so the zone around the play reaches past where the centre of
  // a frame inside the arena may be. The corridor is what the arena leaves of the zone, and a frame that stands
  // does so in the middle of its corridor: half-way between the nearest its centre may come to the edge, which is
  // half the frame, and the far end of the zone. By a side that is 865 from the edge, 65 past the play's centre,
  // with the frame's own edge 115 inside the arena's. By each of the four edges.
  for (const bool sideways : {true, false})
    for (const bool far : {false, true}) {
      auto input = Input(Values(10 * 60, 4000));
      for (auto& box : input.target)
        box = sideways ? CameraBox{300, 1100, 1300, 1500} : CameraBox{3500, 250, 4500, 650};
      if (far)
        input = Mirrored(input);
      const std::string edge =
          std::string("by the ") + (sideways ? (far ? "right" : "left") : (far ? "bottom" : "top")) + " edge";
      std::vector<CameraBox> plan;
      try {
        plan = Plan(input, Settings());
      } catch (const std::exception& error) {
        throw std::runtime_error(edge + ", " + error.what());
      }
      Near(StillShare(plan), 1.0, 0, "a play that stands is framed by a frame that stands, " + edge);
      // How far a box's centre is from that edge, along the axis that meets it.
      const auto from_edge = [&](const CameraBox& box) {
        const double centre = sideways ? 0.5 * (box.left + box.right) : 0.5 * (box.top + box.bottom);
        if (sideways)
          return far ? input.arena.right - centre : centre - input.arena.left;
        return far ? input.arena.bottom - centre : centre - input.arena.top;
      };
      const double extent = sideways ? plan[300].width() : plan[300].height();
      const double zone = Settings().hold * extent, play = from_edge(input.target[300]);
      Check(play - zone < extent / 2 && extent / 2 < play + zone, "the arena cuts the play's hold zone short, " + edge);
      Near(
          from_edge(plan[300]),
          0.5 * (extent / 2 + play + zone),
          1e-6,
          "the frame stands in the middle of what the arena leaves of its hold zone, " + edge);
    }
}

void NoFrameNarrowerThanAPixel() {
  // An input that leaves its narrowest frame at the default, nothing, and a play target of no size: at every
  // sample, and at a third of the samples of a play 1000 wide. Such a target needs a frame of no width. No frame
  // is narrower than a pixel all the same, and every sample has its frame, which the helper holds every plan to.
  // Without that floor the first play would have 600 frames of no width, which have no shape, and the second no
  // plan at all.
  for (const bool throughout : {true, false}) {
    const std::string what = throughout ? ", of no size throughout" : ", of no size for a third of its samples";
    Values centres;
    for (int i = 0; i < 600; ++i)
      centres.push_back(3000 + 2.0 * i);
    auto input = Input(centres);
    input.min_width = 0;
    for (size_t i = 0; i < input.target.size(); ++i)
      if (throughout || (i >= 200 && i < 400))
        input.target[i] = {centres[i], 1300, centres[i], 1300};
    const auto plan = Plan(input, Settings());
    double narrowest = plan[0].width(), widest = plan[0].width();
    for (const auto& frame : plan) {
      narrowest = std::min(narrowest, frame.width());
      widest = std::max(widest, frame.width());
    }
    Check(narrowest >= 1 - 1e-9, "no frame is narrower than a pixel, for a play" + what + ": " + Show(narrowest));
    if (throughout)
      Near(widest, 1, 1e-9, "a play of no size is framed by a frame one pixel wide");
  }
}

void StopsAtTheArenasEdgeEased() {
  // The play runs into the corner and stays. The frame cannot follow past the arena's edge: it comes to rest
  // there as it does anywhere, not against a wall.
  Values centres;
  for (int i = 0; i < 20 * 60; ++i) {
    const double second = i / kRate;
    centres.push_back(second < 5 ? 3000 : second < 13 ? 3000 - 362.5 * (second - 5) : 100);
  }
  const auto input = Input(centres);
  const auto plan = Plan(input, Settings());
  Near(plan.back().left, 0, 1e-6, "the frame ends at the arena's edge");
  const auto motion = MotionOf(plan);
  // A frame stopped by the edge alone would lose its whole speed between two samples: 14 a second squared.
  Check(motion.roughest < 2, "it comes to rest at the edge eased: " + Show(motion.roughest));
}

void KeepsAPlayThatFillsItsFrame() {
  // A play nearly as wide as its frame wanders a tenth of its width either way. The hold zone alone would let the
  // frame stand and the play's ends leave it; the frame holds the play's box, so it moves with the play.
  Values centres;
  for (int i = 0; i < 30 * 60; ++i)
    centres.push_back(4000 + 100 * std::sin(i * 0.02));
  auto input = Input(centres);
  input.scale = 1;
  const auto plan = Plan(input, Settings());
  Check(plan[0].width() < 1000 * 1.2, "the frame is little wider than the play: " + Show(plan[0].width()));
  double worst = 0;
  for (size_t i = 0; i < plan.size(); ++i)
    worst = std::max({worst, plan[i].left - input.target[i].left, input.target[i].right - plan[i].right});
  Check(worst < 0.01 * plan[0].width(), "the play's box stays in the frame: " + Show(worst));
  Check(StillShare(plan) < 0.9, "so the frame moved with it");
}

void KeepsTheShareOfThePlayItIsTold() {
  // The play of KeepsAPlayThatFillsItsFrame. Told to hold only the middle half of the play's box, the frame has
  // room to stand while the play wanders: the box's ends may leave it.
  Values centres;
  for (int i = 0; i < 30 * 60; ++i)
    centres.push_back(4000 + 100 * std::sin(i * 0.02));
  auto input = Input(centres);
  input.scale = 1;
  auto settings = Settings();
  settings.contain = 0.5;
  const auto half = Plan(input, settings);
  Near(StillShare(half), 1.0, 0, "a frame that holds half the play's box stands while the play wanders");
  settings.contain = 0;
  const auto none = Plan(input, settings);
  Near(StillShare(none), 1.0, 0, "and so does one with no such rule");
}

void TheBoxWinsOverTheHoldZone() {
  // The camera is told to aim ten seconds ahead of a play that moves 100 a second: a thousand ahead of it, where
  // a frame 1500 wide cannot also hold the play's box. The box wins: the frame leads as far as the box lets it,
  // with the box at its trailing edge.
  Values centres;
  for (int i = 0; i < 30 * 60; ++i)
    centres.push_back(2000 + 100.0 * i / kRate);
  const auto input = Input(centres);
  auto settings = Settings();
  settings.lead_seconds = 10;
  const auto plan = Plan(input, settings);
  for (size_t i = 5 * 60; i < 15 * 60; ++i)
    Near(plan[i].left, input.target[i].left, 2.0, "the play's box is at the frame's trailing edge, sample " + Show(i));

  // A play wider than the widest frame cannot be held: the frame is centred on it, not on where it will be.
  LookAheadInput wide = Input(centres);
  for (size_t i = 0; i < wide.target.size(); ++i) {
    wide.target[i].left = centres[i] - 1700;
    wide.target[i].right = centres[i] + 1700;
  }
  wide.max_width = 3000;
  settings.lead_seconds = 2;
  const auto centred = Plan(wide, settings);
  for (size_t i = 5 * 60; i < 25 * 60; ++i)
    Near(0.5 * (centred[i].left + centred[i].right), centres[i], 2.0, "centred on the play, sample " + Show(i));
}

void MovesBetweenHoldsAtTheMovesSpeed() {
  // The play grows 2% a second for forty seconds, further than one zoom can stand for: two holds, 0.34 apart in
  // the logarithm of the width. The zoom between them goes at the move's speed, here a quarter of its usual one.
  auto input = Input(Values(40 * 60, 4000));
  for (size_t i = 0; i < input.target.size(); ++i) {
    const double reach = 500 * std::exp(0.02 * static_cast<double>(i) / kRate);
    input.target[i].left = 4000 - reach;
    input.target[i].right = 4000 + reach;
  }
  auto settings = Settings();
  settings.zoom_speed = 0.05;
  // The same play run backwards shrinks 2% a second. Its zoom band is this play's turned upside down, and so is
  // its zoom, sample for sample: the move between two holds is the same move whichever way it goes. Every zoom of
  // this case is planned for both plays.
  auto shrinking = input;
  std::reverse(shrinking.target.begin(), shrinking.target.end());
  const auto zooms = [&](const LookAheadSettings& with) {
    const auto grows = Plan(input, with), shrinks = Plan(shrinking, with);
    const double both = std::log(grows[0].width() * shrinks[0].width());
    double apart = 0;
    for (size_t i = 0; i < grows.size(); ++i)
      apart = std::max(apart, std::abs(std::log(grows[i].width() * shrinks[i].width()) - both));
    Check(
        apart <= 1e-9,
        "a play that shrinks is zoomed as the one that grows, turned upside down: " + Show(apart) +
            " apart in the logarithm of the width");
    return grows;
  };
  const auto plan = zooms(settings);
  const double grown = 0.02 * static_cast<double>(input.target.size() - 1) / kRate;
  Near(std::log(plan.back().width() / plan.front().width()), grown - std::log(1.35 / 0.85), 1e-6, "the two holds");
  const double fastest = SpeedsOf(input, plan, settings).zoom * settings.zoom_max_speed;
  Near(fastest, 0.05, 0.005, "the zoom between two holds goes at the move's speed");

  // Each hold gives the move the share of its length the settings name, the zoom's holds like the pan's. A move
  // too slow for the holds to give it all its time takes that share and no more.
  settings.zoom_speed = 0.005;
  const auto level = [&](double give) {
    settings.hold_give = give;
    const auto slow = zooms(settings);
    size_t leaves = 0;
    while (leaves + 1 < slow.size() && slow[leaves + 1].width() == slow[0].width())
      ++leaves;
    return static_cast<double>(leaves + 1) / kRate;
  };
  // The first hold lasts until the play needs more than the widest frame the hold began with allows: 23.1 s.
  const double first = std::log(1.35 / 0.85) / 0.02;
  Near(level(0.4), 0.6 * first, 0.4, "a zoom's hold gives four tenths of its length");
  Near(level(0.1), 0.9 * first, 0.4, "or a tenth");

  // The pan's move is a share of the frame's width a second: 375 a second in a frame 1500 wide. The helper plans
  // the same drift to the left with each of these plans, and holds it to the plan's mirror image.
  Values centres;
  for (int i = 0; i < 20 * 60; ++i)
    centres.push_back(3000 + 600.0 * i / (20 * 60));
  const auto drift = Input(centres);
  const auto followed = Plan(drift, Settings());
  const double pan = SpeedsOf(drift, followed, Settings()).pan * Settings().pan_max_speed;
  Near(pan, Settings().pan_speed, 0.03, "the pan between two holds goes at the move's speed, in frame widths");
  const auto pan_level = [&](double give) {
    auto slow = Settings();
    slow.pan_speed = 0.005;
    slow.hold_give = give;
    const auto plan = Plan(drift, slow);
    size_t leaves = 0;
    while (leaves + 1 < plan.size() && plan[leaves + 1].left == plan[0].left)
      ++leaves;
    return static_cast<double>(leaves + 1) / kRate;
  };
  Check(pan_level(0.1) > pan_level(0.4) + 2, "a pan's hold gives the share the settings name");
}

void KeepsRecordedZoom() {
  Values centres;
  for (int i = 0; i < 30 * 60; ++i)
    centres.push_back(3000 + 1500 * std::sin(i / 200.0));
  auto input = Input(centres);
  for (size_t i = 0; i < input.target.size(); ++i) {
    const double grow = 1 + 0.5 * std::sin(i / 90.0);
    const double centre = 0.5 * (input.target[i].left + input.target[i].right);
    input.target[i].left = centre - 500 * grow;
    input.target[i].right = centre + 500 * grow;
  }
  std::vector<bool> counted(input.target.size(), true);
  for (const double width : {1500.0, 2200.0}) {
    input.scale = CalibrateLookAheadScale({{input, counted}}, Settings(), width);
    const auto plan = Plan(input, Settings());
    double sum = 0;
    for (const auto& frame : plan)
      sum += std::log(frame.width());
    Near(std::exp(sum / plan.size()) / width, 1.0, 0.002, "the plan's average width is the one asked for");
  }
  // Only the samples that count set the zoom: here the first half, of a play a third as wide as in the second.
  auto halves = Input(Values(40 * 60, 4000));
  const size_t half = halves.target.size() / 2;
  for (size_t i = 0; i < halves.target.size(); ++i) {
    const double reach = i < half ? 300 : 900;
    halves.target[i].left = 4000 - reach;
    halves.target[i].right = 4000 + reach;
  }
  std::vector<bool> first(halves.target.size(), false);
  std::fill(first.begin(), first.begin() + static_cast<std::ptrdiff_t>(half), true);
  halves.scale = CalibrateLookAheadScale({{halves, first}}, Settings(), 1500);
  const auto plan = Plan(halves, Settings());
  double sum_first = 0, sum_all = 0;
  for (size_t i = 0; i < plan.size(); ++i) {
    sum_all += std::log(plan[i].width());
    if (i < half)
      sum_first += std::log(plan[i].width());
  }
  Near(
      std::exp(sum_first / static_cast<double>(half)) / 1500,
      1.0,
      0.002,
      "the average over the samples that count is the one asked for");
  Check(
      std::exp(sum_all / static_cast<double>(plan.size())) > 1500 * 1.2, "and the samples that do not count are wider");

  // A run of several stretches has one scale, set by the samples that count wherever they are: here all of them
  // are in the shorter stretch, of a play a third as wide as the longer one's.
  LookAheadInput longer = Input(Values(40 * 60, 4000)), shorter = Input(Values(10 * 60, 4000));
  for (auto& box : longer.target) {
    box.left = 4000 - 900;
    box.right = 4000 + 900;
  }
  for (auto& box : shorter.target) {
    box.left = 4000 - 300;
    box.right = 4000 + 300;
  }
  const std::vector<LookAheadStretch> stretches = {
      {longer, std::vector<bool>(longer.target.size(), false)},
      {shorter, std::vector<bool>(shorter.target.size(), true)}};
  const double scale = CalibrateLookAheadScale(stretches, Settings(), 1500);
  shorter.scale = longer.scale = scale;
  Near(Plan(shorter, Settings())[300].width() / 1500, 1.0, 0.002, "the stretch that counts has the width");
  Check(Plan(longer, Settings())[300].width() > 1500 * 2, "and the other one the same scale");
  // Both counted: the width is the average over the two.
  const std::vector<LookAheadStretch> both = {
      {longer, std::vector<bool>(longer.target.size(), true)},
      {shorter, std::vector<bool>(shorter.target.size(), true)}};
  shorter.scale = longer.scale = CalibrateLookAheadScale(both, Settings(), 1500);
  const double wide = Plan(longer, Settings())[300].width(), narrow = Plan(shorter, Settings())[300].width();
  Near(
      std::exp((std::log(wide) * 40 + std::log(narrow) * 10) / 50) / 1500,
      1.0,
      0.002,
      "the average over every stretch's samples is the one asked for");
  Near(
      CalibrateLookAheadScale({{longer, std::vector<bool>(longer.target.size(), false)}}, Settings(), 1500),
      1,
      0,
      "with no sample that counts the scale is 1");

  // The scale is whatever the width asked for takes, however far the frame is from its play's size: a frame of
  // 1500 for a play 100 wide, a scale of 14, and one of 300 for a play 3000 wide, a scale of less than a tenth.
  // A play that stands is framed in the middle of its zoom band.
  struct Asked {
    double play, width;
  };
  for (const Asked& asked : {Asked{100, 1500}, Asked{3000, 300}}) {
    auto sized = Input(Values(10 * 60, 4000));
    for (auto& box : sized.target)
      box = {4000 - asked.play / 2, 1280, 4000 + asked.play / 2, 1320};
    sized.min_width = 100;
    const std::vector<bool> all(sized.target.size(), true);
    sized.scale = CalibrateLookAheadScale({{sized, all}}, Settings(), asked.width);
    Near(
        sized.scale * asked.play * std::sqrt(0.85 * 1.35) / asked.width,
        1.0,
        0.002,
        "the scale that gives the width asked for, for a play " + Show(asked.play) + " wide");
    Near(Plan(sized, Settings())[300].width() / asked.width, 1.0, 0.002, "and the frame has that width");
  }
  // A width no scale gives, wider than the arena lets a frame be or narrower than the narrowest frame: the plan
  // comes as near as a frame can, with every frame the widest or every frame the narrowest.
  for (const double width : {1e6, 100.0}) {
    input.scale = CalibrateLookAheadScale({{input, counted}}, Settings(), width);
    const double nearest = width > 1000 ? 2600 * 16.0 / 9.0 : 800;
    for (const auto& frame : Plan(input, Settings()))
      Near(frame.width(), nearest, 1e-6, "every frame is the nearest a frame can be to a width of " + Show(width));
  }
}

void BoundsAndOddInputs() {
  auto settings = Settings();
  // A target wider than the widest frame: the frame is the widest, centred on it.
  LookAheadInput wide = Input(Values(300, 4000));
  for (auto& box : wide.target)
    box = {500, 200, 7500, 2400};
  wide.max_width = 3000;
  const auto framed = Plan(wide, settings);
  Near(framed[150].width(), 3000, 1e-6, "the widest frame");
  Near(0.5 * (framed[150].left + framed[150].right), 4000, 1e-6, "centred on a target it cannot hold");
  // No bound of its own: the arena's height is the frame's, where that is the narrower bound.
  wide.max_width = 0;
  const auto tall = Plan(wide, settings);
  Near(tall[150].width(), 2600 * 16.0 / 9.0, 1e-6, "the widest frame is as high as the arena");
  // An arena narrower than that: its width is.
  wide.arena = {0, 0, 3000, 2600};
  for (auto& box : wide.target)
    box = {200, 200, 2800, 2400};
  const auto narrow = Plan(wide, settings);
  Near(narrow[150].width(), 3000, 1e-6, "the widest frame is as wide as the arena");
  // A target at the arena's edge: the frame stops at the edge.
  LookAheadInput edge = Input(Values(300, 200));
  const auto at_edge = Plan(edge, settings);
  Near(at_edge[150].left, 0, 1e-6, "the frame stops at the arena's edge");
  // Short stretches plan too.
  for (const size_t count : {size_t(1), size_t(2), size_t(5), size_t(30)}) {
    const auto input = Input(Values(count, 4000));
    Plan(input, settings);
  }
  // What is no input plans nothing.
  LookAheadInput unordered = Input(Values(10, 4000));
  unordered.time_s[5] = unordered.time_s[4];
  Check(PlanLookAhead(unordered, settings).empty(), "times that do not increase are no input");
  LookAheadInput mismatched = Input(Values(10, 4000));
  mismatched.target.pop_back();
  Check(PlanLookAhead(mismatched, settings).empty(), "a target for every time");
  Check(PlanLookAhead(LookAheadInput{}, settings).empty(), "nothing plans nothing");
  const double nan = std::numeric_limits<double>::quiet_NaN(), infinite = std::numeric_limits<double>::infinity();
  for (const double bad : {nan, infinite, -infinite}) {
    for (int field = 0; field < 10; ++field) {
      LookAheadInput odd = Input(Values(120, 4000));
      for (size_t i = 0; i < odd.target.size(); ++i)
        odd.target[i].left = 3500 + 2.0 * static_cast<double>(i); // a play that moves, so every axis plans a path
      switch (field) {
        case 0:
          odd.target[60].left = bad;
          break;
        case 1:
          odd.target[60].top = bad;
          break;
        case 2:
          odd.target[60].right = bad;
          break;
        case 3:
          odd.target[60].bottom = bad;
          break;
        case 4:
          odd.time_s.back() = bad;
          break;
        case 5:
          odd.arena.right = bad;
          break;
        case 6:
          odd.min_width = bad;
          break;
        case 7:
          odd.max_width = bad;
          break;
        case 8:
          odd.scale = bad;
          break;
        default:
          odd.aspect = bad;
          break;
      }
      Check(PlanLookAhead(odd, settings).empty(), "a value that is no number is no input, field " + Show(field));
    }
  }
  LookAheadInput upright = Input(Values(10, 4000));
  upright.aspect = 0.5;
  Check(PlanLookAhead(upright, settings).empty(), "a frame higher than it is wide is no input");
  // An arena of no width or of no height, one that is inside out, and a scale of nothing or less.
  for (const CameraBox& arena :
       {CameraBox{0, 0, 0, 2600}, CameraBox{0, 0, 8000, 0}, CameraBox{8000, 0, 0, 2600}, CameraBox{0, 2600, 8000, 0}}) {
    LookAheadInput flat = Input(Values(10, 4000));
    flat.arena = arena;
    Check(
        PlanLookAhead(flat, settings).empty(),
        "an arena " + Show(arena.width()) + " wide and " + Show(arena.height()) + " high is no input");
  }
  for (const double scale : {0.0, -1.4}) {
    LookAheadInput unscaled = Input(Values(10, 4000));
    unscaled.scale = scale;
    Check(PlanLookAhead(unscaled, settings).empty(), "a scale of " + Show(scale) + " is no input");
  }
  // More samples a second than a frame rate has: the ease would be a window of millions.
  LookAheadInput dense = Input(Values(600, 4000));
  for (size_t i = 0; i < dense.time_s.size(); ++i)
    dense.time_s[i] = static_cast<double>(i) * 1e-9;
  Check(PlanLookAhead(dense, settings).empty(), "a thousand million samples a second are no input");
  // A thousand samples a second is the most, and is planned wherever in a recording the stretch is and however
  // short it is. The stretch's length is the difference of two rounded times, and some of these stretches read
  // shorter than they are, too short for their samples at a thousand a second: three samples that begin seven
  // samples into a recording, or two samples ten hours in. Each stretch is planned a second time with its times
  // turned round to end at nothing, where the first time is the larger one.
  size_t read_short = 0;
  for (const size_t start : {size_t(0), size_t(1), size_t(7), size_t(999), size_t(123457), size_t(36000000)})
    for (const size_t count : {size_t(2), size_t(3), size_t(10), size_t(600), size_t(1001)}) {
      LookAheadInput fast = Input(Values(count, 4000));
      for (size_t i = 0; i < count; ++i)
        fast.time_s[i] = static_cast<double>(start + i) / 1000;
      read_short +=
          !(static_cast<double>(count - 1) <= kMaximumLookAheadRate * (fast.time_s.back() - fast.time_s.front()));
      LookAheadInput before = fast;
      for (size_t i = 0; i < count; ++i)
        before.time_s[i] = -fast.time_s[count - 1 - i];
      for (const LookAheadInput* stretch : {&fast, &before})
        try {
          Plan(*stretch, settings);
        } catch (const std::exception& error) {
          throw std::runtime_error(
              Show(count) + " samples at a thousand a second that " +
              (stretch == &fast ? "begin " + Show(start) + " ms into a recording: "
                                : "end " + Show(start) + " ms before time nothing: ") +
              error.what());
        }
      // A millionth more than a thousand a second is more, by far more than the rounding of the times.
      for (size_t i = 0; i < count; ++i)
        fast.time_s[i] = static_cast<double>(start) / 1000 + static_cast<double>(i) / 1000.001;
      Check(
          PlanLookAhead(fast, settings).empty(),
          Show(count) + " samples at 1000.001 a second that begin " + Show(start) +
              " ms into a recording are no input");
    }
  Check(read_short > 0, "some of the stretches at a thousand samples a second read shorter than they are");

  // Samples that are not evenly spaced keep to the fastest speeds all the same: through a rush to the right
  // and a play that then spreads at once, and through a rush to the left and a play that then draws together at
  // once, where the pan and the zoom come down.
  for (const bool falling : {false, true}) {
    LookAheadInput uneven;
    double at = 0;
    std::mt19937 random(11);
    std::uniform_real_distribution<double> step(0.004, 0.05);
    for (int i = 0; i < 1500; ++i) {
      at += step(random);
      uneven.time_s.push_back(at);
      const double along = at < 15 ? 0 : at < 17 ? 1500 * (at - 15) : 3000;
      const double centre = falling ? 5000 - along : 2000 + along;
      const double before = falling ? 1500 : 500, after = falling ? 500 : 1500;
      const double reach = at < 20 ? before : after;
      uneven.target.push_back({centre - reach, 1100, centre + reach, 1500});
    }
    uneven.arena = {0, 0, 8000, 2600};
    uneven.min_width = 800;
    uneven.max_width = 8000;
    uneven.scale = 1.4;
    const auto speeds = SpeedsOf(uneven, Plan(uneven, settings), settings);
    Check(
        speeds.pan > 0.99 && speeds.zoom > 0.99,
        std::string("the pan and the zoom went as fast as they may, ") + (falling ? "down" : "up") + ": " +
            Show(speeds.pan) + " and " + Show(speeds.zoom));
  }
}

void LimitsSpeed() {
  // A leg of 10 that is too fast, at most 2 a second. The limit is the mean of the lowest path above the leg and
  // the highest below it that keep to the rate: the one climbs for the 5 s before the leg's end, the other for
  // the 5 s after its start. Where both climb, which is the leg's own time, their mean goes at the rate; where
  // one does it goes at half the rate. So the move takes twice the 5 s a move at the rate takes, less the leg's
  // time, and only the leg's own time goes at the rate.
  //   A step, which is a leg of one sample: 299 samples at 1 a second, the step itself at 2, and 299 more at 1.
  //     That is 599 samples, 9.98 s.
  //   A leg of one second, five times the rate: 4 s at 1 a second, the leg's second at 2, and 4 s more at 1.
  // Upwards and downwards.
  const size_t n = 20 * static_cast<size_t>(kRate), middle = n / 2, whole = 5 * static_cast<size_t>(kRate);
  const Values t = Times(n), rate(n, 2.0);
  for (const double direction : {1.0, -1.0})
    for (const size_t leg : {size_t(1), static_cast<size_t>(kRate)}) {
      // The leg ends at the middle sample.
      Values path(n);
      for (size_t i = 0; i < n; ++i)
        path[i] = i + leg <= middle ? 0
            : i < middle            ? direction * 10 * static_cast<double>(i + leg - middle) / static_cast<double>(leg)
                                    : direction * 10;
      const std::string what = std::string(direction > 0 ? "up" : "down") + ", a leg of " + Show(leg) + " samples";
      const Values limited = look_ahead::LimitSpeed(t, path, rate);
      Check(limited.size() == n, "a path for every sample");
      for (size_t i = 1; i < n; ++i) {
        // The step into sample i.
        const double expected = i <= middle - whole || i > middle + whole - leg ? 0
            : i > middle - leg && i <= middle                                   ? 2
                                                                                : 1;
        Near(
            direction * (limited[i] - limited[i - 1]) * kRate,
            expected,
            1e-9,
            "the rate for the leg's own time, half the rate before and after it, and no move beyond: " + what +
                ", the step into sample " + Show(i));
      }
      for (size_t i = 0; i < n; ++i)
        Check(
            (i >= middle - whole && i <= middle + whole - leg) || limited[i] == path[i],
            "away from the move the path is the one it was, to the bit: " + what + ", sample " + Show(i));
      Near(limited[middle - leg] + limited[middle], direction * 10, 1e-9, "the move is centred on the leg: " + what);
    }
  // Beside a path that itself moves, the mean goes midway between the rate and the path's own speed before and
  // after the leg. Here the path moves at 1 a second, the leg's way or against it, and the leg adds 10 in its one
  // second: 11 or 9 in that second, of which the rate allows 2. One side makes up the rest at the rate less the
  // path's speed, so the mean goes at 1.5 a second for 9 s before the leg and for 9 s after it, or at 0.5 a second
  // for 7/3 s each.
  for (const double direction : {1.0, -1.0})
    for (const double beside : {1.0, -1.0}) {
      const size_t leg = static_cast<size_t>(kRate);
      Values path(n);
      for (size_t i = 0; i < n; ++i) {
        const double climbed = i + leg <= middle ? 0
            : i < middle                         ? 10 * static_cast<double>(i + leg - middle) / static_cast<double>(leg)
                                                 : 10;
        path[i] = direction * (beside * t[i] + climbed);
      }
      const double spread = (8 + beside) / (2 - beside), from = t[middle - leg] - spread, until = t[middle] + spread;
      const double sample = 1 / kRate;
      const std::string what = std::string(direction > 0 ? "up" : "down") + ", beside a path that moves " +
          (beside > 0 ? "the leg's way" : "against the leg");
      const Values limited = look_ahead::LimitSpeed(t, path, rate);
      Check(limited.size() == n, "a path for every sample");
      for (size_t i = 1; i < n; ++i) {
        // The step into sample i, but for the two that hold an end of the move.
        const bool beyond = t[i] < from - sample || t[i - 1] > until + sample;
        const bool inside = t[i - 1] > from + sample && t[i] < until - sample;
        if (!beyond && !inside)
          continue;
        const bool in_leg = i > middle - leg && i <= middle;
        const double expected = in_leg ? 2 : (2 + beside) / 2;
        Near(
            direction * (limited[i] - limited[i - 1]) * kRate,
            beyond ? beside : expected,
            1e-9,
            "the rate for the leg's own time, and midway between the rate and the path's speed before and after: " +
                what + ", the step into sample " + Show(i));
      }
    }
  // A path inside the rate is returned as it is, to the bit.
  Values slow(n);
  for (size_t i = 0; i < n; ++i)
    slow[i] = 3 * std::sin(t[i] * 0.5) + 0.1 * t[i];
  Check(look_ahead::LimitSpeed(t, slow, rate) == slow, "a path inside the rate is unchanged");
  // A rate that changes along the path, and a ramp too fast for it everywhere: the path goes as fast as it may
  // where it is, each step at the mean of its two samples' rates for the step's own time. Upwards and downwards,
  // under a rate that grows along the path and one that dies away, on samples evenly spaced and not.
  Values spaced(n);
  std::mt19937 random(5);
  std::uniform_real_distribution<double> spacing(0.004, 0.05);
  double at = 0;
  for (double& time : spaced)
    time = at += spacing(random);
  const Values& uneven = spaced;
  for (const Values* clock : {&t, &uneven})
    for (const double direction : {1.0, -1.0})
      for (const bool grows : {true, false}) {
        Values rates(n), ramp(n);
        for (size_t i = 0; i < n; ++i) {
          const double along = static_cast<double>(i) / static_cast<double>(n);
          rates[i] = grows ? 1.0 + 3.0 * along : 4.0 - 3.0 * along;
          ramp[i] = direction * 5.0 * (*clock)[i];
        }
        const Values held = look_ahead::LimitSpeed(*clock, ramp, rates);
        Check(held.size() == n, "a path for every sample");
        for (size_t i = 1; i < n; ++i)
          Near(
              direction * (held[i] - held[i - 1]),
              0.5 * (rates[i] + rates[i - 1]) * ((*clock)[i] - (*clock)[i - 1]),
              1e-10,
              std::string("a step goes at the mean of its two rates for its own time, ") +
                  (direction > 0 ? "up" : "down") + ", under a rate that " + (grows ? "grows" : "dies away") +
                  ", on samples " + (clock == &t ? "evenly spaced" : "not evenly spaced") + ", sample " + Show(i));
      }
  Check(look_ahead::LimitSpeed(t, slow, Values(n - 1, 2.0)).empty(), "arrays of one size");
  Check(look_ahead::LimitSpeed({}, {}, {}).empty(), "no path, none");
}

void PlansTheSamePlayAtAnotherRate() {
  // The settings are in seconds, and a stretch's seconds become samples at its own rate. A play that stands for
  // ten seconds, runs 2400 px to the right in eight and stands again is read at sixty samples a second and at
  // ten: the two plans are the same camera.
  const auto play = [](int rate) {
    Values centres;
    for (int i = 0; i <= 28 * rate; ++i)
      centres.push_back(2000 + 2400 * std::min(std::max((static_cast<double>(i) / rate - 10) / 8, 0.0), 1.0));
    LookAheadInput input = Input(centres);
    for (size_t i = 0; i < centres.size(); ++i)
      input.time_s[i] = static_cast<double>(i) / rate;
    return input;
  };
  const LookAheadInput fine = play(60), coarse = play(10);
  const auto a = Plan(fine, Settings()), b = Plan(coarse, Settings());
  const auto centre = [](const CameraBox& frame) { return 0.5 * (frame.left + frame.right); };
  // When a plan's centre has left where it stood by a pixel, and when it is within a pixel of where it ends.
  const auto leaves = [&](const LookAheadInput& input, const std::vector<CameraBox>& plan) {
    for (size_t i = 0; i < plan.size(); ++i)
      if (std::abs(centre(plan[i]) - centre(plan[0])) > 1)
        return input.time_s[i];
    return -1.0;
  };
  const auto arrives = [&](const LookAheadInput& input, const std::vector<CameraBox>& plan) {
    for (size_t i = plan.size(); i-- > 0;)
      if (std::abs(centre(plan[i]) - centre(plan.back())) > 1)
        return input.time_s[i];
    return -1.0;
  };
  // The coarser plan's ease is five samples wide where the finer one's is thirty, so the two are not the same to
  // the pixel: they leave 0.2 s apart and arrive 0.1 s apart, and are at most 43 px apart over a move of 2400. A
  // plan made as if every stretch had sixty samples a second leaves three seconds early and is 344 px away.
  Near(leaves(coarse, b), leaves(fine, a), 0.5, "the camera leaves its hold at the same time at either rate");
  Near(arrives(coarse, b), arrives(fine, a), 0.5, "and arrives at the same time");
  double furthest = 0;
  for (size_t i = 0; i < b.size(); ++i)
    furthest = std::max(furthest, std::abs(centre(b[i]) - centre(a[6 * i])));
  Check(furthest < 100, "the two plans are the same camera, at most " + Show(furthest) + " px apart");
  Near(b[0].width(), a[0].width(), 1e-6, "at the same zoom");

  // A stretch's rate is its samples over its length, wherever in a recording the stretch is. The finer play read
  // from 10 s, from 28 s and from an hour into a recording plans the same frames as it does from time nothing. A
  // rate taken from the stretch's last time, which is its length where it begins at nothing, would plan frames 50,
  // 217 and 225 px away.
  for (const double origin : {10.0, 28.0, 3600.0}) {
    LookAheadInput later = fine;
    for (size_t i = 0; i < later.time_s.size(); ++i)
      later.time_s[i] = origin + static_cast<double>(i) / 60;
    const auto c = Plan(later, Settings());
    double apart = 0;
    for (size_t i = 0; i < a.size(); ++i)
      apart = std::max(
          {apart,
           std::abs(c[i].left - a[i].left),
           std::abs(c[i].top - a[i].top),
           std::abs(c[i].right - a[i].right),
           std::abs(c[i].bottom - a[i].bottom)});
    Check(
        apart <= 1e-6,
        "a play that begins " + Show(origin) +
            " s into a recording is planned as it is from time nothing: " + Show(apart) + " px away");
  }
}

void EasesWithItsWindow() {
  // A path that is level and then rises at 6 a second, with no room either side of it. The ease rounds the corner
  // with a Hann window half a second wide: nothing moves more than a quarter of a second before the corner, and
  // at the corner the path has risen by the window's first moment, 0.1487 of its half width times the slope.
  const size_t n = 20 * static_cast<size_t>(kRate);
  const Values t = Times(n), none(n, 0.0);
  Values corner(n);
  for (size_t i = 0; i < n; ++i)
    corner[i] = t[i] < 10 ? 0 : 6 * (t[i] - 10);
  const Values eased = look_ahead::PlanAxis(t, corner, corner, kRate, 0.5, 0, 0.4, none, none);
  Check(eased.size() == n, "a path");
  const size_t at = 10 * static_cast<size_t>(kRate);
  Check(eased[at - 18] == 0, "the ease reaches no further back than half its window");
  Check(eased[at - 12] > 0, "and that far it does reach");
  Near(eased[at], 0.1487 * 0.25 * 6, 0.02, "the corner is rounded by a Hann window, not a box");
  Near(eased[at + 60], 6.0, 1e-9, "past the window the path is the one it was");
  // No ease: the corner stays.
  const Values sharp = look_ahead::PlanAxis(t, corner, corner, kRate, 0, 0, 0.4, none, none);
  Check(sharp.size() == n, "a path");
  for (size_t i = 0; i < n; ++i)
    Near(sharp[i], corner[i], 1e-9, "without an ease the path is the string, sample " + Show(i));
  // A stretch shorter than the window is eased with a window of the stretch's own length, so it still follows
  // its play: one as long as the settings ask would flatten it to its middle. Two samples take the three
  // weights a quarter, a half and a quarter, each end standing in for what is past it: each sample keeps three
  // quarters of itself. With the half-second window the two would come out at 0.47 and 0.53.
  const Values pair = look_ahead::PlanAxis({0, 1 / kRate}, {0, 1}, {0, 1}, kRate, 0.5, 0, 0.4, {0, 0}, {0, 0});
  Check(pair.size() == 2, "a path of two samples");
  Near(pair[0], 0.25, 1e-12, "the ease of two samples is a window of three");
  Near(pair[1], 0.75, 1e-12, "at both of them");
  // Five samples, a ramp of one a sample, take a window of seven, whose weights either side of the middle
  // quarter are 0.2134, an eighth and 0.0366: the first sample comes out at 3/4 - sqrt(2)/8, which is 0.573. A
  // window one sample shorter, of five weights, would leave it at 5/12.
  const Values ramp = {0, 1, 2, 3, 4}, still(5, 0.0);
  const Values five = look_ahead::PlanAxis(Times(5), ramp, ramp, kRate, 0.5, 0, 0.4, still, still);
  Check(five.size() == 5, "a path of five samples");
  Near(five[0], 0.75 - std::sqrt(2.0) / 8, 1e-12, "the ease of five samples is a window of seven");
  Near(five[2], 2, 1e-12, "which leaves the middle of a ramp where it is");
  Near(five[4], 3.25 + std::sqrt(2.0) / 8, 1e-12, "and brings the other end in as far");
}

void EasesWhatTheLimitBends() {
  // A move of 105 between two places 28 s apart, through a stretch where the fastest speed dips smoothly from 10
  // to 1 and back. The shortest path is one straight line at 3.75, which is far too fast in the dip: the limit
  // bends it there and where it leaves early to make up for it. The ease comes after that, so the bends are
  // rounded, and what the ease moves past the limit is little. Upwards and downwards.
  const size_t n = 30 * static_cast<size_t>(kRate);
  const Values t = Times(n);
  for (const double direction : {1.0, -1.0}) {
    const std::string way = direction > 0 ? ", upwards" : ", downwards";
    Values rate(n), lo(n, -1000.0), hi(n, 1000.0);
    for (size_t i = 0; i < n; ++i) {
      rate[i] = 10 - 9 * std::exp(-std::pow((t[i] - 15) / 3, 2));
      if (t[i] < 1)
        lo[i] = hi[i] = 0;
      if (t[i] >= 29)
        lo[i] = hi[i] = direction * 105;
    }
    const Values path = look_ahead::PlanAxis(t, lo, hi, kRate, 0.5, 0, 0.4, rate, rate);
    Check(path.size() == n, "a path");
    Near(path[0], 0, 1e-9, "the move begins where it has to" + way);
    Near(path[n - 1], direction * 105, 1e-9, "and ends where it has to" + way);
    double sharpest = 0;
    for (size_t i = 1; i < n; ++i) {
      Check(
          std::abs(path[i] - path[i - 1]) <= 0.5 * (rate[i] + rate[i - 1]) / kRate + 1e-9,
          "no step is faster than the fastest speed where it is" + way + ", sample " + Show(i));
      if (i + 1 < n)
        sharpest = std::max(sharpest, std::abs(path[i + 1] - 2 * path[i] + path[i - 1]) * kRate * kRate);
    }
    // A bend left as the limit makes it changes the speed by 3 between two samples: 190 a second squared.
    Check(sharpest < 40, "the bends of the limit are eased" + way + ": " + Show(sharpest));
    const size_t dip = 15 * static_cast<size_t>(kRate);
    Near(
        direction * (path[dip + 1] - path[dip]) * kRate,
        1.0,
        0.05,
        "in the dip the path goes as fast as it may there" + way);
  }
}

void LeavesAHoldForALegThatIsTooFast() {
  // What the fastest speed does to a hold, on one axis: 60 samples a second, at most 2 a second, an ease of
  // half a second, which is 15 samples either side. The play stands within 1 of 0 for twenty seconds and then
  // stands within 1 of 12: one hold at 1, the top of the first zone, and one at 11, the bottom of the second.
  const size_t n = 40 * static_cast<size_t>(kRate), jump = n / 2;
  const Values t = Times(n), rate(n, 2.0);
  const auto plan = [&](size_t leg) {
    // The play takes `leg` samples from the one zone to the other, with no room either side on the way.
    Values lo(n), hi(n);
    for (size_t i = 0; i < n; ++i) {
      if (i < jump) {
        lo[i] = -1;
        hi[i] = 1;
      } else if (i < jump + leg) {
        lo[i] = hi[i] = 1 + 10 * static_cast<double>(i + 1 - jump) / static_cast<double>(leg + 1);
      } else {
        lo[i] = 11;
        hi[i] = 13;
      }
    }
    const Values path = look_ahead::PlanAxis(t, lo, hi, kRate, 0.5, 2.0, 0.4, rate, rate);
    Check(path.size() == n, "a path");
    return path;
  };
  // The first sample that is off the first hold's level, and the first that is on the second's.
  const auto leaves = [&](const Values& path) {
    size_t at = 0;
    while (at < n && std::abs(path[at] - 1) <= 1e-12)
      ++at;
    return at;
  };
  const auto arrives = [&](const Values& path) {
    size_t at = n;
    while (at > 0 && std::abs(path[at - 1] - 11) <= 1e-12)
      --at;
    return at;
  };

  // No leg near the holds is too fast. The play goes from the one to the other in 399 samples, 1.5 a second.
  // The path is inside the fastest speed, the limit leaves it as it is, and each hold stays level but for half
  // an ease window at the end the move is at: the first hold, samples 0 to 1199, is level up to sample 1184,
  // and the second, from sample 1599, is level from sample 1614.
  const Values glide = plan(399);
  Check(leaves(glide) == jump - 15, "a hold is level to half an ease window before its end: " + Show(leaves(glide)));
  Check(arrives(glide) == jump + 399 + 15, "and from half a window after its start: " + Show(arrives(glide)));
  Near((glide[jump + 200] - glide[jump + 199]) * kRate, 1.5, 1e-9, "between them the path is the play's own");

  // A leg beside the holds is too fast. The play is in the second zone at once, so the two holds abut and the
  // shortest path between them is one step of 10. The limit spreads the step over the 5 s before it and the 5 s
  // after it, at 1 a second, half the fastest speed: the path leaves the first hold at 15 s, a quarter of the
  // hold before its end, is half-way at the step, and is on the second hold's level at 25 s. The ease starts
  // the move 15 samples earlier still and ends it 15 later, so the first hold is level up to sample 885 where
  // it would be level up to sample 1184, and the second from sample 1514 where it would be from 1215.
  const Values spread = plan(0);
  Check(leaves(spread) == jump - 300 - 14, "a hold beside a leg too fast is left early: " + Show(leaves(spread)));
  Check(arrives(spread) == jump + 300 + 14, "and the next is reached late: " + Show(arrives(spread)));
  // More than half a window from where the move begins, from the step and from where the move ends, the path is
  // the limit's own: 1 a second, from 1 at 15 s through 6 at the step to 11 at 25 s.
  for (size_t i = jump - 300 + 15; i < jump + 300 - 15; ++i) {
    if (i + 15 >= jump && i < jump + 15)
      continue;
    const double limited = i < jump ? 1 + (static_cast<double>(i) - static_cast<double>(jump - 300)) / kRate
                                    : 11 - (static_cast<double>(jump + 299) - static_cast<double>(i)) / kRate;
    Near(spread[i], limited, 1e-9, "the move goes at half the fastest speed, sample " + Show(i));
  }
  Near(spread[jump - 1] + spread[jump], 12, 1e-9, "and is half-way at the step");
  // The step itself the limit takes at the fastest speed, for one sample. The ease spreads that sample over
  // its window, whose middle weight is a sixteenth: the fastest step of the path is 1 + 1/16 a second.
  double fastest = 0;
  for (size_t i = 1; i < n; ++i)
    fastest = std::max(fastest, (spread[i] - spread[i - 1]) * kRate);
  Near(fastest, 1.0625, 1e-9, "no step of a move the limit spread goes at the fastest speed");
}

void HoldsGiveWayToTheMoveBetweenThem() {
  // A zone of 168 either side of a centre that drifts 30 a second for twenty seconds. One level fits the first
  // 11.2 s, the zone's top where it began, and another the rest, its bottom where it ends: two holds that abut,
  // 264 apart. A move between them at 20 a second would take 13.2 s, more than the holds may give.
  const size_t n = 20 * static_cast<size_t>(kRate);
  const Values t = Times(n), speed(n, 20.0), uncapped(n, 0.0);
  Values lo(n), hi(n);
  for (size_t i = 0; i < n; ++i) {
    lo[i] = 30 * t[i] - 168;
    hi[i] = 30 * t[i] + 168;
  }
  const size_t first_length = 673, second_length = n - first_length; // the two holds, in samples
  // Every path of this case is planned a second time through its corridor turned upside down, where the move
  // between the two holds falls. The holds give way to a move whichever way it goes: the path comes out turned
  // upside down, sample for sample.
  const auto axis = [&](const Values& floor, const Values& ceiling, double give, const Values& rates) {
    const Values path = look_ahead::PlanAxis(t, floor, ceiling, kRate, 0, 2.0, give, rates, uncapped);
    Check(path.size() == n, "a path");
    Values under(n), over(n);
    for (size_t i = 0; i < n; ++i) {
      under[i] = -ceiling[i];
      over[i] = -floor[i];
    }
    const Values falling = look_ahead::PlanAxis(t, under, over, kRate, 0, 2.0, give, rates, uncapped);
    Check(falling.size() == n, "a path through the corridor turned upside down");
    for (size_t i = 0; i < n; ++i)
      Near(falling[i], -path[i], 1e-9, "a move that falls is planned as the same move rising, sample " + Show(i));
    return path;
  };
  const auto plan = [&](double give) { return axis(lo, hi, give, speed); };
  // The share of the first hold that stays level, and of the second.
  const auto level = [&](const Values& path) {
    size_t leaves = 0, arrives = n - 1;
    while (leaves + 1 < n && path[leaves + 1] == path[0])
      ++leaves;
    while (arrives > 0 && path[arrives - 1] == path[n - 1])
      --arrives;
    return std::make_pair(
        static_cast<double>(leaves + 1) / static_cast<double>(first_length),
        static_cast<double>(n - arrives) / static_cast<double>(second_length));
  };
  for (const double give : {0.4, 0.1}) {
    const auto [first, second] = level(plan(give));
    Near(first, 1 - give, 0.01, "the earlier hold gives up the share of its length the setting names: " + Show(give));
    Near(second, 1 - give, 0.01, "and so does the later one");
  }
  const auto whole = level(plan(0));
  Near(whole.first, 1, 0.01, "a hold that gives nothing stays whole");
  Near(whole.second, 1, 0.01, "and so does the one after it: the move between them is a step");
  Near(plan(0.4)[0], 168, 1e-9, "the earlier hold waits at the zone's top where it began");
  Near(plan(0.4)[n - 1], 600 - 30.0 / kRate - 168, 1e-9, "and the later one at its bottom where it ends");

  // A move the holds have time for takes only what it needs: at 200 a second it takes 1.32 s, 0.66 s of each.
  const Values quick = axis(lo, hi, 0.4, Values(n, 200.0));
  const auto taken = level(quick);
  Near((1 - taken.first) * static_cast<double>(first_length) / kRate, 0.66, 0.04, "the earlier hold gives 0.66 s");
  Near((1 - taken.second) * static_cast<double>(second_length) / kRate, 0.66, 0.04, "and the later one the same");
  double fastest = 0;
  for (size_t i = 1; i < n; ++i)
    fastest = std::max(fastest, std::abs(quick[i] - quick[i - 1]) * kRate);
  Near(fastest, 200, 6, "and the move goes at the move's speed");

  // Time between two holds counts towards the move. The centre stands for five seconds, goes 800 in two, and
  // stands: the holds are 0.83 s apart and 464 apart, which at 400 a second takes 1.16 s. Each hold gives the
  // 0.17 s that is missing, not the 0.58 s the whole move would take of it.
  Values apart_lo(n), apart_hi(n);
  for (size_t i = 0; i < n; ++i) {
    const double centre = t[i] < 5 ? 0 : t[i] < 7 ? 400 * (t[i] - 5) : 800;
    apart_lo[i] = centre - 168;
    apart_hi[i] = centre + 168;
  }
  const Values apart = axis(apart_lo, apart_hi, 0.4, Values(n, 400.0));
  // The earlier hold ends at 5.84 s. It is level until 0.17 s before that, and has left 0.1 s before it.
  Check(apart[static_cast<size_t>(5.60 * kRate)] == apart[0], "a hold keeps what the time between the holds covers");
  Check(apart[static_cast<size_t>(5.78 * kRate)] != apart[0], "and gives what is missing");

  // Arrays that are not of one size plan nothing.
  Check(look_ahead::PlanAxis(t, lo, hi, kRate, 0, 2.0, 0.4, Values(n - 1, 1.0), uncapped).empty(), "one size");
}

void ResolvesSettings() {
  const auto baseline = hm::baseline_config::load();
  Check(baseline.ok(), baseline.status().ToString());
  const auto enabled = LookAheadEnabled(baseline->values);
  Check(enabled.ok() && !*enabled, "the baseline plans no camera");
  const auto resolved = ResolveLookAheadSettings(baseline->values);
  Check(resolved.ok(), resolved.status().ToString());
  const auto expected = Settings();
  Check(
      resolved->hold == expected.hold && resolved->contain == expected.contain &&
          resolved->zoom_tight == expected.zoom_tight && resolved->zoom_wide == expected.zoom_wide &&
          resolved->min_hold_seconds == expected.min_hold_seconds && resolved->hold_give == expected.hold_give &&
          resolved->pan_speed == expected.pan_speed && resolved->pan_max_speed == expected.pan_max_speed &&
          resolved->zoom_speed == expected.zoom_speed && resolved->zoom_max_speed == expected.zoom_max_speed &&
          resolved->ease_seconds == expected.ease_seconds && resolved->lead_seconds == expected.lead_seconds &&
          resolved->zoom == expected.zoom && resolved->active_play_tracks == expected.active_play_tracks,
      "the baseline's settings are the ones these cases plan with");
  const auto with = [&](const char* key, const char* value) {
    YAML::Node config = YAML::Clone(baseline->values);
    if (*value)
      config["rink"]["camera"]["look_ahead"][key] = YAML::Load(value);
    else
      config["rink"]["camera"]["look_ahead"].remove(key);
    return ResolveLookAheadSettings(config);
  };
  const auto names = [](const absl::StatusOr<LookAheadSettings>& refused, const std::string& key) {
    return !refused.ok() && refused.status().message().find("look_ahead." + key + " ") != std::string::npos;
  };
  for (const char* key :
       {"hold",
        "contain",
        "zoom_tight",
        "zoom_wide",
        "min_hold_seconds",
        "hold_give",
        "pan_speed",
        "pan_max_speed",
        "zoom_speed",
        "zoom_max_speed",
        "ease_seconds",
        "lead_seconds",
        "zoom",
        "active_play_tracks"}) {
    for (const char* value : {"", "-1", "wide", "100000", "[1]"})
      Check(names(with(key, value), key), std::string("names ") + key + " for " + (*value ? value : "a missing key"));
  }
  // A speed is above nothing; what is a share or a time can be nothing.
  for (const char* key : {"pan_speed", "pan_max_speed", "zoom_speed", "zoom_max_speed"})
    Check(names(with(key, "0"), key), std::string("a speed of nothing: ") + key);
  for (const char* key :
       {"hold", "contain", "zoom_tight", "zoom_wide", "min_hold_seconds", "hold_give", "ease_seconds", "lead_seconds"})
    Check(with(key, "0").ok(), std::string("nothing is a value of ") + key);
  // A move between two holds is no faster than the fastest move, and the zoom no faster than twice the pan.
  Check(names(with("pan_speed", "0.5"), "pan_speed"), "a pan between holds faster than the fastest pan");
  Check(with("pan_speed", "0.45").ok(), "as fast as the fastest");
  Check(names(with("zoom_speed", "0.4"), "zoom_speed"), "a zoom between holds faster than the fastest zoom");
  Check(with("zoom_speed", "0.35").ok(), "as fast as the fastest");
  Check(names(with("zoom_max_speed", "0.95"), "zoom_max_speed"), "a zoom faster than twice the pan");
  Check(with("zoom_max_speed", "0.9").ok(), "twice the pan");
  // Whole players.
  Check(names(with("active_play_tracks", "2.5"), "active_play_tracks"), "half a player");
  Check(names(with("active_play_tracks", "0"), "active_play_tracks"), "no players");
  const auto three = with("active_play_tracks", "3");
  Check(three.ok() && three->active_play_tracks == 3, "three players");

  const auto switched = [&](const char* value) {
    YAML::Node config = YAML::Clone(baseline->values);
    if (*value)
      config["rink"]["camera"]["look_ahead"]["enabled"] = YAML::Load(value);
    else
      config["rink"]["camera"]["look_ahead"].remove("enabled");
    return LookAheadEnabled(config);
  };
  for (const char* value : {"", "maybe", "2", "[]", "null", "-1"})
    Check(!switched(value).ok(), std::string("refuses enabled: ") + value);
  for (const char* value : {"true", "1", "yes", "on"})
    Check(switched(value).ok() && *switched(value), std::string("a camera that is planned, spelled ") + value);
  for (const char* value : {"false", "0", "no", "off"})
    Check(switched(value).ok() && !*switched(value), std::string("a camera that is not, spelled ") + value);
}

void ResolvesTheLaunch() {
  const auto config = [](const char* enabled, const char* tracker, const char* framing) {
    YAML::Node node;
    if (enabled)
      node["rink"]["camera"]["look_ahead"]["enabled"] = YAML::Load(enabled);
    if (tracker)
      node["pipeline"]["ds-playtracker"]["enable"] = YAML::Load(tracker);
    if (framing)
      node["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-enable"] = YAML::Load(framing);
    return node;
  };
  const auto refused = [](const absl::StatusOr<bool>& result, const std::string& text) {
    return !result.ok() && result.status().message().find(text) != std::string::npos;
  };
  // A Program launch that replays tracks, with the key on and rink framing off or not named, plans. Each switch
  // is spelled as a boolean or as the 1 and 0 the native properties are written with.
  for (const char* enabled : {"true", "1"})
    for (const char* tracker : {"true", "1"})
      for (const char* framing : {static_cast<const char*>(nullptr), "false", "0"}) {
        const auto planned = ResolveLookAheadLaunch(config(enabled, tracker, framing), true, true);
        Check(
            planned.ok() && *planned,
            std::string("plans with ") + enabled + ", " + tracker + ", " + (framing ? framing : "no framing key") +
                ": " + planned.status().ToString());
      }
  // With the key off nothing else is asked.
  for (const char* enabled : {"false", "0"}) {
    const auto off = ResolveLookAheadLaunch(config(enabled, "maybe", "maybe"), true, false);
    Check(off.ok() && !*off, std::string("a launch without the planned camera, spelled ") + enabled);
  }
  // Nor for a graph that is not the Program's, or one without the play tracker: its switch off, not named, or
  // named with no value, which is a switch that is not set.
  const auto calibration = ResolveLookAheadLaunch(config("true", "maybe", "true"), false, false);
  Check(calibration.ok() && !*calibration, "a calibration plans no camera");
  for (const char* tracker : {static_cast<const char*>(nullptr), "false", "0", "null", "~"}) {
    const auto untracked = ResolveLookAheadLaunch(config("true", tracker, "true"), true, false);
    Check(
        untracked.ok() && !*untracked,
        std::string("a graph without the play tracker plans no camera, its switch ") +
            (tracker ? tracker : "not named") + ": " + untracked.status().ToString());
  }
  // A plan needs a recording's tracks, and takes the follower's place, which rink framing adjusts.
  Check(
      refused(ResolveLookAheadLaunch(config("true", "1", nullptr), true, false), "telemetry.reuse.mode to tracks"),
      "a launch that replays no tracks is refused by name");
  for (const char* framing : {"true", "1"})
    Check(
        refused(ResolveLookAheadLaunch(config("true", "1", framing), true, true), "rink-aware framing"),
        std::string("a launch with rink framing is refused, spelled ") + framing);
  // A value that is no switch is refused under its own name.
  Check(
      refused(ResolveLookAheadLaunch(config("maybe", "1", nullptr), true, true), "rink.camera.look_ahead.enabled"),
      "the key");
  Check(
      refused(ResolveLookAheadLaunch(config(nullptr, "1", nullptr), true, true), "rink.camera.look_ahead.enabled"),
      "the key, missing");
  Check(
      refused(ResolveLookAheadLaunch(config("true", "maybe", nullptr), true, true), "pipeline.ds-playtracker.enable"),
      "the play tracker's switch");
  Check(
      refused(ResolveLookAheadLaunch(config("true", "1", "maybe"), true, true), "rink-camera-enable"),
      "rink framing's switch");
  // The play tracker reads its settings' names with `_` and `-` alike: rink framing is refused under each.
  for (const char* name : {"rink_camera_enable", "rink-camera_enable", "rink_camera-enable"}) {
    for (const char* framing : {"true", "1"}) {
      YAML::Node node = config("true", "1", nullptr);
      node["pipeline"]["ds-playtracker"]["private-properties"][name] = YAML::Load(framing);
      Check(
          refused(ResolveLookAheadLaunch(node, true, true), "rink-aware framing"),
          std::string("a launch with rink framing is refused, named ") + name + " and spelled " + framing);
    }
    YAML::Node off = config("true", "1", nullptr);
    off["pipeline"]["ds-playtracker"]["private-properties"][name] = YAML::Load("0");
    const auto planned = ResolveLookAheadLaunch(off, true, true);
    Check(planned.ok() && *planned, std::string("rink framing off plans, named ") + name);
    YAML::Node odd = config("true", "1", nullptr);
    odd["pipeline"]["ds-playtracker"]["private-properties"][name] = "maybe";
    Check(refused(ResolveLookAheadLaunch(odd, true, true), name), std::string("no switch, named ") + name);
  }
  // Another setting of the play tracker is not rink framing's switch, and a null one is not set.
  YAML::Node other = config("true", "1", nullptr);
  other["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-anticipate"] = true;
  other["pipeline"]["ds-playtracker"]["private-properties"]["rink_camera_enable"] = YAML::Node();
  const auto unframed = ResolveLookAheadLaunch(other, true, true);
  Check(unframed.ok() && *unframed, "another rink setting and a null switch do not refuse the plan");
  // Private settings that are no map hold no switch.
  YAML::Node flat = config("true", "1", nullptr);
  flat["pipeline"]["ds-playtracker"]["private-properties"] = "rink-camera-enable=1";
  const auto unread = ResolveLookAheadLaunch(flat, true, true);
  Check(unread.ok() && *unread, "private settings that are no map are not read");

  // Nor are private settings that are a sequence, which cannot be walked for names and values: of two strings,
  // of one map, of nothing. The check answers and throws nothing. A setting whose name is no text, a sequence, a
  // map or nothing, is passed by.
  for (const char* written :
       {"[rink-camera-enable, 1]",
        "[{rink-camera-enable: 1}]",
        "[]",
        "{[rink-camera-enable]: 1}",
        "{{rink-camera-enable: 1}: 1}",
        "{~: 1}"}) {
    YAML::Node shaped = config("true", "1", nullptr);
    shaped["pipeline"]["ds-playtracker"]["private-properties"] = YAML::Load(written);
    absl::StatusOr<bool> planned = false;
    try {
      planned = ResolveLookAheadLaunch(shaped, true, true);
    } catch (const std::exception& error) {
      throw std::runtime_error(
          std::string("the launch check throws on private settings written ") + written + ": " + error.what());
    }
    Check(
        planned.ok() && *planned,
        std::string("private settings written ") + written + " hold no switch: " + planned.status().ToString());
  }

  // A graph that is not the Program's plans no camera, and its launch reads the key all the same, with the play
  // tracker or without it: a boolean, a 1 or a 0 lets it start, and a value that is no switch, or no key at all,
  // is refused by the key's name.
  for (const char* tracker : {static_cast<const char*>(nullptr), "0", "1"}) {
    const std::string with = std::string(", its play tracker ") + (tracker ? tracker : "not named");
    for (const char* enabled : {"true", "1", "false", "0"}) {
      const auto pass = ResolveLookAheadLaunch(config(enabled, tracker, nullptr), false, true);
      Check(
          pass.ok() && !*pass,
          std::string("a graph that is not the Program's starts and plans no camera, the key spelled ") + enabled +
              with);
    }
    for (const char* enabled : {static_cast<const char*>(nullptr), "maybe", "2", "[true]", "null"})
      Check(
          refused(
              ResolveLookAheadLaunch(config(enabled, tracker, nullptr), false, true), "rink.camera.look_ahead.enabled"),
          std::string("a graph that is not the Program's is refused a key that is no switch: ") +
              (enabled ? enabled : "not there") + with);
  }
}

void RefusesTheTypedPrivateString() {
  const auto launch = [](const char* name, const YAML::Node& value) {
    YAML::Node node;
    node["rink"]["camera"]["look_ahead"]["enabled"] = true;
    node["pipeline"]["ds-playtracker"]["enable"] = 1;
    node["pipeline"]["ds-playtracker"]["properties"][name] = value;
    return node;
  };
  // The play tracker's typed private string takes the place of its private settings, where a launch that plans
  // switches the planned camera on and where rink framing's switch is read: such a launch is refused it by name,
  // under either spelling, whatever it holds.
  for (const char* name : {"plugin-private-config", "plugin_private_config"})
    for (const char* text : {"rink-camera-enable=1", "show=1", "''", "~"}) {
      const YAML::Node node = launch(name, YAML::Load(text));
      const auto refused = ResolveLookAheadLaunch(node, true, true);
      Check(
          !refused.ok() &&
              refused.status().message().find(std::string("pipeline.ds-playtracker.properties.") + name) !=
                  std::string::npos,
          std::string("a launch that plans is refused the typed private string, named ") + name + " and holding " +
              text + ": " + refused.status().ToString());
      // A launch that plans nothing is not asked: a graph that is not the Program's, a run that replays nothing,
      // which is refused for that, and one with the key off.
      const auto calibration = ResolveLookAheadLaunch(node, false, true);
      Check(calibration.ok() && !*calibration, "a calibration with the typed private string plans nothing");
      const auto replays_nothing = ResolveLookAheadLaunch(node, true, false);
      Check(
          !replays_nothing.ok() &&
              replays_nothing.status().message().find("telemetry.reuse.mode to tracks") != std::string::npos,
          "a launch that replays no tracks is refused for that first");
      YAML::Node off = YAML::Clone(node);
      off["rink"]["camera"]["look_ahead"]["enabled"] = false;
      const auto unplanned = ResolveLookAheadLaunch(off, true, true);
      Check(unplanned.ok() && !*unplanned, "a launch with the key off is not asked about the typed private string");
    }
  // The typed string is applied after the private settings, so one that names the planned camera's own switch
  // would set it whatever the launch decides: any launch is refused it by name, with the key off or on, a
  // calibration too, under each spelling of either name, whatever the pair's value and wherever it stands.
  for (const char* name : {"plugin-private-config", "plugin_private_config"})
    for (const char* text :
         {"look-ahead-camera=1",
          "look_ahead_camera=true",
          "look-ahead_camera=0",
          "look_ahead-camera=1",
          "show=0;look-ahead-camera=1",
          "look_ahead_camera=1;color-players=0",
          "show=0;look-ahead-camera=1;color-players=0",
          "look-ahead-camera",
          "look-ahead-camera=1=2"})
      for (const bool key : {false, true})
        for (const bool program : {false, true}) {
          YAML::Node node = launch(name, YAML::Node(text));
          node["rink"]["camera"]["look_ahead"]["enabled"] = key;
          const auto refused = ResolveLookAheadLaunch(node, program, true);
          Check(
              !refused.ok() &&
                  refused.status().message().find(std::string("pipeline.ds-playtracker.properties.") + name) !=
                      std::string::npos &&
                  refused.status().message().find("look-ahead-camera") != std::string::npos,
              std::string("a typed private string that names the switch is refused, written ") + name + ": " + text +
                  (key ? ", the key on" : ", the key off") + (program ? "" : ", a calibration") + ": " +
                  refused.status().ToString());
        }
  // A value written as a sequence or a map reaches the element as the YAML it is written as, which the element
  // splits at every `;`: one whose text holds the switch's pair is refused all the same, with the key off or on.
  // The text is the value's in the style it is written in and on all its lines: a map in block style begins with
  // its first key, with no brace before it, and a sequence or a map of several entries has each on a line of its
  // own, with the pair on the first line, on the last, or on one between.
  for (const char* name : {"plugin-private-config", "plugin_private_config"})
    for (const char* shape :
         {"- show=0;look-ahead-camera=1;draw=0",
          "[show=0;look_ahead_camera=true;draw=0]",
          "{a: x=0;look-ahead-camera=1;y=0}",
          "look-ahead-camera=1;x: =0",
          "- x=0;look-ahead-camera=1;a\n- =1;z=0",
          "- x=0;a\n- =1;look-ahead-camera=1;z=0",
          "- a\n- x=0;look-ahead-camera=1;b\n- c",
          "x=0;look-ahead-camera=1;a: =1\nb: z",
          "a: b\nx=0;look-ahead-camera=1;c: =1",
          "a: b\nx=0;look-ahead-camera=1;c: =1\nd: e"})
      for (const bool key : {false, true}) {
        YAML::Node node = launch(name, YAML::Load(shape));
        node["rink"]["camera"]["look_ahead"]["enabled"] = key;
        const auto refused = ResolveLookAheadLaunch(node, true, true);
        Check(
            !refused.ok() &&
                refused.status().message().find(std::string("pipeline.ds-playtracker.properties.") + name) !=
                    std::string::npos &&
                refused.status().message().find("look-ahead-camera") != std::string::npos,
            std::string("a typed value that is no scalar and names the switch is refused, written ") + name + ": " +
                shape + (key ? ", the key on" : ", the key off") + ": " + refused.status().ToString());
      }
  // Such a value whose text holds the switch's name only inside another name sets nothing, and is taken: a map
  // in flow style keeps its brace, which a name behind it begins with.
  for (const char* shape :
       {"[look-ahead-camera=1]", "[show=0]", "{look-ahead-camera: 1}", "{look-ahead-camera=1;x: =0}"}) {
    YAML::Node node = launch("plugin-private-config", YAML::Load(shape));
    node["rink"]["camera"]["look_ahead"]["enabled"] = false;
    const auto taken = ResolveLookAheadLaunch(node, true, true);
    Check(taken.ok() && !*taken, std::string("a typed value that is no scalar, without the switch, is taken ") + shape);
  }
  // The string is found wherever it stands among the typed properties, under either spelling where both are
  // written, and with the play tracker switched off: the refusal is of the configuration, for any launch.
  for (const char* properties :
       {"{gpu-id: 0, plugin-private-config: 'look-ahead-camera=1'}",
        "{plugin-private-config: 'show=0', plugin_private_config: 'look-ahead-camera=1'}",
        "{plugin_private_config: 'look-ahead-camera=1', plugin-private-config: 'show=0'}"})
    for (const int tracker : {0, 1}) {
      YAML::Node node;
      node["rink"]["camera"]["look_ahead"]["enabled"] = false;
      node["pipeline"]["ds-playtracker"]["enable"] = tracker;
      node["pipeline"]["ds-playtracker"]["properties"] = YAML::Load(properties);
      const auto refused = ResolveLookAheadLaunch(node, true, true);
      Check(
          !refused.ok() && refused.status().message().find("look-ahead-camera") != std::string::npos,
          std::string("a typed private string that names the switch is refused among ") + properties +
              (tracker ? ", the play tracker on" : ", the play tracker off") + ": " + refused.status().ToString());
    }
  // A name that only contains the switch's, or holds it as a value, names another setting.
  for (const char* text : {"look-ahead-camera-2=1", "my-look-ahead-camera=1", "show=look-ahead-camera", ""}) {
    YAML::Node node = launch("plugin-private-config", YAML::Node(text));
    node["rink"]["camera"]["look_ahead"]["enabled"] = false;
    const auto taken = ResolveLookAheadLaunch(node, true, true);
    Check(taken.ok() && !*taken, std::string("a typed private string without the switch is taken: ") + text);
  }
  // Another typed property is none of this, and typed properties that are no map hold none.
  const auto other = ResolveLookAheadLaunch(launch("plugin-private-configuration", YAML::Node("a=1")), true, true);
  Check(other.ok() && *other, "another typed property does not refuse the plan: " + other.status().ToString());
  for (const char* shape : {"plugin-private-config=a", "[plugin-private-config, a]", "[{plugin-private-config: a}]"}) {
    YAML::Node node;
    node["rink"]["camera"]["look_ahead"]["enabled"] = true;
    node["pipeline"]["ds-playtracker"]["enable"] = 1;
    node["pipeline"]["ds-playtracker"]["properties"] = YAML::Load(shape);
    absl::StatusOr<bool> planned = false;
    try {
      planned = ResolveLookAheadLaunch(node, true, true);
    } catch (const std::exception& error) {
      Check(false, std::string("the launch check throws on typed properties written ") + shape + ": " + error.what());
    }
    Check(planned.ok() && *planned, std::string("typed properties that are no map are not read: ") + shape);
  }
}

void ClearsThePlayTrackersSwitch() {
  // The play tracker reads a setting's name with `_` for `-`, so its switch has four spellings. Each is taken out,
  // and nothing else.
  YAML::Node node;
  YAML::Node settings = node["pipeline"]["ds-playtracker"]["private-properties"];
  for (const char* name : {"look-ahead-camera", "look_ahead_camera", "look-ahead_camera", "look_ahead-camera"})
    settings[name] = 1;
  settings["rink-camera-enable"] = 0;
  settings["look-ahead-cameras"] = 1;
  settings["Look-Ahead-Camera"] = 1;
  node["pipeline"]["ds-playtracker"]["look-ahead-camera"] = 1;
  ClearLookAheadSwitch(node);
  std::vector<std::string> left;
  for (const auto& setting : node["pipeline"]["ds-playtracker"]["private-properties"])
    left.push_back(setting.first.Scalar());
  std::sort(left.begin(), left.end());
  Check(
      left == std::vector<std::string>({"Look-Ahead-Camera", "look-ahead-cameras", "rink-camera-enable"}),
      "the switch is taken out under each of its four spellings, and no other setting is");
  Check(
      node["pipeline"]["ds-playtracker"]["look-ahead-camera"].as<int>() == 1,
      "a key beside the private settings is not one of them");
  // A configuration, a pipeline, a play tracker or private settings that are no map are left as they are.
  for (const char* text :
       {"~",
        "text",
        "[a, b]",
        "{other: 1}",
        "{pipeline: text}",
        "{pipeline: {other: 1}}",
        "{pipeline: {ds-playtracker: text}}",
        "{pipeline: {ds-playtracker: {enable: 1}}}",
        "{pipeline: {ds-playtracker: {private-properties: look-ahead-camera=1}}}",
        "{pipeline: {ds-playtracker: {private-properties: [look-ahead-camera]}}}",
        "{pipeline: {ds-playtracker: {private-properties: {[look-ahead-camera]: 1}}}}"}) {
    YAML::Node shape = YAML::Load(text);
    const std::string before = YAML::Dump(shape);
    try {
      ClearLookAheadSwitch(shape);
    } catch (const std::exception& error) {
      Check(false, std::string("clearing the switch throws on ") + text + ": " + error.what());
    }
    Check(YAML::Dump(shape) == before, std::string("nothing changes in ") + text + ": " + YAML::Dump(shape));
  }
}
} // namespace

int main() {
  struct Case {
    const char* name;
    void (*run)();
  };
  const Case cases[] = {
      {"ShortestPath", ShortestPath},
      {"Holds", Holds},
      {"StandsWhilePlayStaysNear", StandsWhilePlayStaysNear},
      {"LeavesEarlyAndArrivesEased", LeavesEarlyAndArrivesEased},
      {"HoldsThroughSlowDrift", HoldsThroughSlowDrift},
      {"KeepsToItsCapThroughARush", KeepsToItsCapThroughARush},
      {"StaysInTheArenaWhileItWidens", StaysInTheArenaWhileItWidens},
      {"KeepsToItsCapWhileTheFrameNarrows", KeepsToItsCapWhileTheFrameNarrows},
      {"KeepsToItsCapWhileTheFrameWidens", KeepsToItsCapWhileTheFrameWidens},
      {"KeepsItsZoomToItsCap", KeepsItsZoomToItsCap},
      {"TiltsWithThePlay", TiltsWithThePlay},
      {"KeepsItsTiltToItsCap", KeepsItsTiltToItsCap},
      {"PlansAFrameOfAnotherShape", PlansAFrameOfAnotherShape},
      {"StandsInWhatTheArenaLeavesOfItsHoldZone", StandsInWhatTheArenaLeavesOfItsHoldZone},
      {"NoFrameNarrowerThanAPixel", NoFrameNarrowerThanAPixel},
      {"StopsAtTheArenasEdgeEased", StopsAtTheArenasEdgeEased},
      {"KeepsAPlayThatFillsItsFrame", KeepsAPlayThatFillsItsFrame},
      {"KeepsTheShareOfThePlayItIsTold", KeepsTheShareOfThePlayItIsTold},
      {"TheBoxWinsOverTheHoldZone", TheBoxWinsOverTheHoldZone},
      {"MovesBetweenHoldsAtTheMovesSpeed", MovesBetweenHoldsAtTheMovesSpeed},
      {"KeepsRecordedZoom", KeepsRecordedZoom},
      {"BoundsAndOddInputs", BoundsAndOddInputs},
      {"LimitsSpeed", LimitsSpeed},
      {"PlansTheSamePlayAtAnotherRate", PlansTheSamePlayAtAnotherRate},
      {"EasesWithItsWindow", EasesWithItsWindow},
      {"EasesWhatTheLimitBends", EasesWhatTheLimitBends},
      {"LeavesAHoldForALegThatIsTooFast", LeavesAHoldForALegThatIsTooFast},
      {"HoldsGiveWayToTheMoveBetweenThem", HoldsGiveWayToTheMoveBetweenThem},
      {"ResolvesSettings", ResolvesSettings},
      {"ResolvesTheLaunch", ResolvesTheLaunch},
      {"RefusesTheTypedPrivateString", RefusesTheTypedPrivateString},
      {"ClearsThePlayTrackersSwitch", ClearsThePlayTrackersSwitch},
  };
  int failed = 0;
  for (const auto& test : cases) {
    try {
      test.run();
    } catch (const std::exception& error) {
      std::cerr << test.name << ": " << error.what() << "\n";
      ++failed;
    }
  }
  return failed ? 1 : 0;
}
