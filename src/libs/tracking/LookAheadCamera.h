#pragma once

#include <cstdint>
#include <vector>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::tracking {
// A Program camera path planned over a whole recorded run.
//
// The live camera follows the play as it comes, so it has to choose between standing still and keeping up. A
// recording has the play's whole course. The plan takes the native policy's play target at every sample, the
// `fast` camera box of the recorded run, and finds for the zoom, the pan and the tilt in turn:
//
//   1. a corridor: the values the axis may take at each sample and still frame the play;
//   2. holds: stretches of at least `min_hold_seconds` over which one level fits the corridor are pinned to it;
//   3. the shortest path through what is left, level where it can be and a straight glide where it cannot;
//   4. the fastest speed, applied to that path: a play that moves faster is followed by leaving earlier and
//      arriving later, and a glide that is level in pixels is slowed where the frame narrows along it;
//   5. an ease: the path smoothed with a compact window, so a move starts and stops without a jerk, and the
//      fastest speed once more for what the ease moved.
//
// Nothing here reads video.

struct CameraBox {
  double left = 0, top = 0, right = 0, bottom = 0;
  double width() const {
    return right - left;
  }
  double height() const {
    return bottom - top;
  }
};

// rink.camera.look_ahead of the effective configuration. The baseline holds every value; there is no compiled-in
// fallback.
struct LookAheadSettings {
  // The frame's centre stays within this share of its width (of its height, for tilt) of where the play target's
  // centre will be `lead_seconds` later.
  double hold;
  // The frame holds this centred share of the play target's box, where it is wide enough to. 0: no such rule.
  double contain;
  // The frame may be this share narrower, and this share wider, than the play needs.
  double zoom_tight, zoom_wide;
  // A stretch that one level fits is held still when it is at least this long.
  double min_hold_seconds;
  // The share of its length a hold gives up, at either end, to the move that joins it to the next hold.
  double hold_give;
  // Frame widths a second: the speed of a move between two holds that leave it no room, and the most between any
  // two samples, where a frame width is the mean of the two samples' widths. The tilt has the pan's speeds.
  double pan_speed, pan_max_speed;
  // The same for the zoom, in the logarithm of the width a second. At most twice the pan's, so that a frame at
  // the arena's edge can stay inside it without its centre passing the pan's speed.
  double zoom_speed, zoom_max_speed;
  // The full width of the window a planned path is eased with.
  double ease_seconds;
  // The camera aims where the play target will be this much later.
  double lead_seconds;
  // The planned camera's average frame width as a share of the recorded camera's: 1 keeps the recording's zoom.
  double zoom;
  // The recorded camera's zoom is measured over the frames with at least this many tracked players, where the
  // recording has any.
  int active_play_tracks;
};
// rink.camera.look_ahead.enabled: a YAML boolean, or 1 or 0. Names the key it refuses.
absl::StatusOr<bool> LookAheadEnabled(const YAML::Node& config);
// Names the key it refuses: a value outside its range, a move's speed above the fastest, a zoom faster than twice
// the pan.
absl::StatusOr<LookAheadSettings> ResolveLookAheadSettings(const YAML::Node& config);

// Whether a launch plans its camera, from its effective configuration: the key is on, the graph is the Program's
// (`program_graph`: not a calibration, a scan or a sampler) and has the play tracker. Such a launch has to replay
// a recording's tracks (`replays_tracks`) and cannot also run rink-aware framing, which adjusts the follower the
// plan replaces; each is refused by name. So is the play tracker's typed `plugin-private-config`, which takes the
// place of its private settings, the planned camera's switch and rink framing's among them. The play tracker's
// switch and rink framing's are read as written, a boolean or 1 or 0. Any launch, planned or not, is refused a
// typed string that names the planned camera's own switch: the string is applied after the private settings. A
// value that is a sequence or a map is read as the YAML text the application's parser makes of it, in the style
// and on the lines it is written, which is what the element is handed with one pair of the bin's after it.
absl::StatusOr<bool> ResolveLookAheadLaunch(const YAML::Node& config, bool program_graph, bool replays_tracks);
// Takes the play tracker's own switch for a planned camera, `look-ahead-camera`, out of its private settings,
// under every spelling the play tracker reads it by, `_` for `-`: only a launch that planned sets it, since
// `ResolveLookAheadLaunch` refuses the one other place a configuration can name it, the typed private string.
// Settings that are no map are left as they are.
void ClearLookAheadSwitch(YAML::Node config);

// The most samples a second a plan takes: a frame rate, with room.
inline constexpr double kMaximumLookAheadRate = 1000;

// One continuous stretch of a run. A plan never bridges a seek, a reset or a change of geometry.
struct LookAheadInput {
  // Strictly increasing, and evenly spaced: the settings' seconds become samples at the stretch's mean rate. The
  // fastest speeds hold between any two samples whatever their spacing.
  std::vector<double> time_s;
  // The play target at each sample: the native policy's fast box.
  std::vector<CameraBox> target;
  // The frame stays inside it.
  CameraBox arena;
  // Width over height of the Program frame: at least 1.
  double aspect = 16.0 / 9.0;
  // Bounds of the frame's width. The arena bounds it too, and no frame is narrower than one pixel where the widest
  // may be that wide.
  double min_width = 0, max_width = 0;
  // The frame the play needs is the target scaled by this about its centre, grown to the aspect.
  double scale = 1;
};
// One frame for each sample: the aspect's shape, inside the arena, with no step of its zoom, pan or tilt faster
// than the settings' fastest, for settings ResolveLookAheadSettings takes: where the zoom may go faster than
// twice the pan, the arena's edge moves a frame that widens against it faster than the pan may. Empty for an
// input that is not one: sizes that do not agree, a time, a box or a bound that is not finite, times that do not
// increase, more than kMaximumLookAheadRate samples a second by more than the rounding of the stretch's two end
// times can account for, an aspect that is no number or below 1, an arena or a scale that is not positive.
std::vector<CameraBox> PlanLookAhead(const LookAheadInput& input, const LookAheadSettings& settings);

// A stretch with the samples of it that count towards the recorded camera's zoom.
struct LookAheadStretch {
  LookAheadInput input;
  std::vector<bool> counted;
};
// The scale a bisection ends on, between scales whose plans' geometric-mean width, over the samples every stretch
// counts, lies under `width` and over it. That is how a plan keeps the recorded camera's zoom: a frame held still
// must not be bought with a wider shot. Where that mean rises steadily with the scale, it is `width` at the scale
// returned, to a thousandth, as over a whole game. It does not rise steadily everywhere: a hold takes one end or the
// other of what its doors share, and the mean jumps at the scale where one changes ends. A recording of seconds can
// have no scale that gives `width`, and the answer is then a scale beside the jump. Where the plan of every scale
// from a thousandth to a thousand is narrower than `width`, or every one wider, as with a width the arena cannot
// give, the answer is the end of that range the bisection runs to: the largest scale or the smallest. 1 where no
// sample counts.
double CalibrateLookAheadScale(
    std::vector<LookAheadStretch> stretches,
    const LookAheadSettings& settings,
    double width);

namespace look_ahead {
// The pieces of a plan, for its tests.

// The shortest path through the doors [lo[i], hi[i]] at x[i]: level where one level fits, a straight leg from one
// contact to the next where none does, with both ends free. Empty when a door has lo above hi. The time it takes
// grows with the square of the longest stretch over which the path bends at every door.
std::vector<double> TautString(
    const std::vector<double>& x,
    const std::vector<double>& lo,
    const std::vector<double>& hi);

struct Hold {
  int first, last; // Inclusive.
  double level;
};
// The stretches of at least `minimum` doors that one level fits, found left to right, each as long as it can be.
// A stretch keeps the level nearest the door that ended it, which is where the path goes next.
std::vector<Hold> FindHolds(const std::vector<double>& lo, const std::vector<double>& hi, int minimum);

// A path that changes by at most `rate` a unit of `t` between any two samples, the rate of a step being the mean
// of its two samples': the mean of the lowest such path above `path` and the highest below it. A path inside the
// rate comes back as it is, to the bit. A leg that is faster is spread over the time before and after it: the
// result goes at the rate for the leg's own time, and before and after it midway between the rate and the path's
// own speed there, which is half the rate where the path beside the leg is level. Empty for arrays that are not
// of one size.
std::vector<double> LimitSpeed(
    const std::vector<double>& t,
    const std::vector<double>& path,
    const std::vector<double>& rate);

// One axis: the corridor's holds, the string through them, the fastest speed, the ease, and the speed again.
// `speed` and `max_speed` are in the axis's units a second at each sample; `samples_per_second` turns the
// settings' seconds into samples. With every `max_speed` above 0, no step of the path is faster than the mean of
// its two samples' `max_speed`; otherwise nothing is capped. Empty for arrays that are not of one size and for a
// door with its floor above its ceiling.
std::vector<double> PlanAxis(
    const std::vector<double>& t,
    std::vector<double> lo,
    std::vector<double> hi,
    double samples_per_second,
    double ease_seconds,
    double min_hold_seconds,
    double hold_give,
    const std::vector<double>& speed,
    const std::vector<double>& max_speed);
} // namespace look_ahead
} // namespace hm::tracking
