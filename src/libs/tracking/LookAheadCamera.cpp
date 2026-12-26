#include "hstream/src/libs/tracking/LookAheadCamera.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>

#include "absl/strings/str_cat.h"
#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::tracking {
namespace {
using Values = std::vector<double>;

void Fill(const Values& x, Values& y, int from, double y_from, int to, double y_to) {
  if (to == from) {
    y[from] = y_from;
    return;
  }
  const double span = x[to] - x[from];
  for (int i = from; i <= to; ++i)
    y[i] = y_from + (y_to - y_from) * ((x[i] - x[from]) / span);
}

// The smallest function above v that changes by at most rate a unit of t in either direction: a floor that has to
// be reached is raised ahead of time, so a path held above it leaves early enough at that speed.
Values ConeAbove(const Values& t, const Values& v, const Values& rate) {
  Values out(v.size());
  out[0] = v[0];
  for (size_t i = 1; i < v.size(); ++i) {
    const double step = 0.5 * (rate[i] + rate[i - 1]) * (t[i] - t[i - 1]);
    out[i] = std::max(v[i], out[i - 1] - step);
  }
  for (size_t i = v.size() - 1; i-- > 0;) {
    const double step = 0.5 * (rate[i] + rate[i + 1]) * (t[i + 1] - t[i]);
    out[i] = std::max(out[i], out[i + 1] - step);
  }
  return out;
}
// The largest function below v that changes by at most rate in either direction.
Values ConeBelow(const Values& t, const Values& v, const Values& rate) {
  Values out(v.size());
  out[0] = v[0];
  for (size_t i = 1; i < v.size(); ++i) {
    const double step = 0.5 * (rate[i] + rate[i - 1]) * (t[i] - t[i - 1]);
    out[i] = std::min(v[i], out[i - 1] + step);
  }
  for (size_t i = v.size() - 1; i-- > 0;) {
    const double step = 0.5 * (rate[i] + rate[i + 1]) * (t[i + 1] - t[i]);
    out[i] = std::min(out[i], out[i + 1] + step);
  }
  return out;
}

// A normalised Hann window of odd length. Its support is compact, so the ease leaves a level stretch of the path it
// is given level but for half a window at each of the stretch's ends.
Values Hann(double samples) {
  const long half = std::max(std::lround(samples / 2.0), 0L);
  if (half == 0)
    return {1.0};
  Values window;
  double sum = 0;
  for (long k = -half; k <= half; ++k) {
    window.push_back(0.5 * (1.0 + std::cos(M_PI * static_cast<double>(k) / static_cast<double>(half + 1))));
    sum += window.back();
  }
  for (double& weight : window)
    weight /= sum;
  return window;
}
// The series convolved with the window, its first and last values repeated past its ends.
Values Smooth(const Values& values, const Values& window) {
  if (window.size() == 1 || values.size() < 2)
    return values;
  const long half = static_cast<long>(window.size() / 2), n = static_cast<long>(values.size());
  Values out(values.size());
  for (long i = 0; i < n; ++i) {
    double sum = 0;
    for (long k = -half; k <= half; ++k)
      sum += window[static_cast<size_t>(k + half)] * values[static_cast<size_t>(std::clamp<long>(i + k, 0, n - 1))];
    out[static_cast<size_t>(i)] = sum;
  }
  return out;
}

double Clamp(double value, double low, double high) {
  return std::min(std::max(value, low), high);
}

absl::StatusOr<double> Number(const YAML::Node& node, const char* key, double low, double high, bool above_low) {
  const std::string name = absl::StrCat("rink.camera.look_ahead.", key);
  double value = std::numeric_limits<double>::quiet_NaN();
  try {
    const auto item = node[key];
    if (item.IsDefined() && item.IsScalar())
      value = item.as<double>();
  } catch (const YAML::Exception&) {
  }
  if (!(value >= low) || !(value <= high) || (above_low && value == low))
    return absl::InvalidArgumentError(
        absl::StrCat(name, " must be a number ", above_low ? "above " : "from ", low, " to ", high));
  return value;
}

// A switch as a configuration spells one: a YAML boolean, or the 1 and 0 the native properties are written with.
std::optional<bool> Switch(const YAML::Node& node) {
  if (!node.IsDefined() || !node.IsScalar())
    return std::nullopt;
  const std::string& text = node.Scalar();
  if (text == "1")
    return true;
  if (text == "0")
    return false;
  bool value = false;
  if (YAML::convert<bool>::decode(node, value))
    return value;
  return std::nullopt;
}
// The switch at a dotted path of an effective configuration: nothing where the path has no value, an error
// naming the path where the value is no switch.
absl::StatusOr<std::optional<bool>> SwitchAt(const YAML::Node& config, const std::string& path) {
  std::optional<YAML::Node> node;
  try {
    node = hm::get_node(config, path);
  } catch (const YAML::Exception&) {
  }
  if (!node || !node->IsDefined() || node->IsNull())
    return std::optional<bool>();
  const auto value = Switch(*node);
  if (!value)
    return absl::InvalidArgumentError(path + " must be a boolean");
  return value;
}
} // namespace

namespace look_ahead {
Values LimitSpeed(const Values& t, const Values& path, const Values& rate) {
  if (path.empty() || t.size() != path.size() || rate.size() != path.size())
    return {};
  // The lowest path above and the highest below that keep to the rate. Where no leg faster than the rate is near
  // enough to reach, both are the path itself, and so is their mean, to the bit. A leg that is faster is spread
  // over the time before and after it: one of the two goes at the rate there and the other follows the path, so
  // the mean goes at the rate for the leg's own time and, before and after it, midway between the rate and the
  // path's own speed: half the rate beside a level path. It takes that time from what is beside the leg, a hold
  // included.
  const Values above = ConeAbove(t, path, rate), below = ConeBelow(t, path, rate);
  Values out(path.size());
  for (size_t i = 0; i < path.size(); ++i)
    out[i] = 0.5 * (above[i] + below[i]);
  return out;
}

Values TautString(const Values& x, const Values& lo, const Values& hi) {
  const int n = static_cast<int>(x.size());
  if (n == 0 || lo.size() != x.size() || hi.size() != x.size())
    return {};
  for (int i = 0; i < n; ++i)
    if (!(lo[i] <= hi[i]))
      return {};
  Values y(x.size());
  // A free start: the longest level leg. `floor` is the highest floor and `ceiling` the lowest ceiling so far.
  double floor = lo[0], ceiling = hi[0];
  int floor_at = 0, ceiling_at = 0, apex = -1;
  double level = 0;
  for (int j = 1; j < n; ++j) {
    if (lo[j] > ceiling) { // It has to climb: start as high as the lowest ceiling allows, and leave there.
      level = ceiling;
      apex = ceiling_at;
      break;
    }
    if (hi[j] < floor) {
      level = floor;
      apex = floor_at;
      break;
    }
    if (lo[j] >= floor) {
      floor = lo[j];
      floor_at = j;
    }
    if (hi[j] <= ceiling) {
      ceiling = hi[j];
      ceiling_at = j;
    }
  }
  if (apex < 0) { // One level fits every door.
    std::fill(y.begin(), y.end(), 0.5 * (floor + ceiling));
    return y;
  }
  for (int i = 0; i <= apex; ++i)
    y[i] = level;
  // The funnel: from the apex, the steepest and the shallowest straight leg that still fit. A door whose ceiling
  // falls below the shallowest leg bends the path at that leg's floor contact, and a door whose floor rises above
  // the steepest leg bends it at the ceiling contact. The walk starts again at the bend.
  while (apex < n - 1) {
    double steepest = std::numeric_limits<double>::infinity(), shallowest = -steepest;
    int upper = -1, lower = -1;
    bool bent = false;
    for (int i = apex + 1; i < n; ++i) {
      const double dx = x[i] - x[apex];
      const double up = (hi[i] - level) / dx, down = (lo[i] - level) / dx;
      if (up <= steepest) {
        if (up < shallowest) {
          Fill(x, y, apex, level, lower, lo[lower]);
          apex = lower;
          level = lo[lower];
          bent = true;
          break;
        }
        steepest = up;
        upper = i;
      }
      if (down >= shallowest) {
        if (down > steepest) {
          Fill(x, y, apex, level, upper, hi[upper]);
          apex = upper;
          level = hi[upper];
          bent = true;
          break;
        }
        shallowest = down;
        lower = i;
      }
    }
    if (bent)
      continue;
    // A free end. A level leg is the shortest when it fits; otherwise the leg nearest to level, which ends at a
    // contact from where the walk goes on.
    if (shallowest <= 0 && 0 <= steepest) {
      for (int i = apex + 1; i < n; ++i)
        y[i] = level;
      break;
    }
    const int contact = shallowest > 0 ? lower : upper;
    const double at = shallowest > 0 ? lo[lower] : hi[upper];
    Fill(x, y, apex, level, contact, at);
    apex = contact;
    level = at;
  }
  return y;
}

std::vector<Hold> FindHolds(const Values& lo, const Values& hi, int minimum) {
  std::vector<Hold> holds;
  const int n = static_cast<int>(lo.size());
  double previous = std::numeric_limits<double>::quiet_NaN();
  for (int first = 0; first < n;) {
    double floor = lo[first], ceiling = hi[first];
    int last = first;
    while (last + 1 < n) {
      const double next_floor = std::max(lo[last + 1], floor), next_ceiling = std::min(hi[last + 1], ceiling);
      if (next_floor > next_ceiling)
        break;
      floor = next_floor;
      ceiling = next_ceiling;
      ++last;
    }
    double level;
    if (last + 1 < n)
      level = lo[last + 1] > ceiling ? ceiling : floor;
    else if (std::isnan(previous))
      level = 0.5 * (floor + ceiling);
    else
      level = Clamp(previous, floor, ceiling);
    previous = level;
    if (last - first + 1 >= std::max(minimum, 1))
      holds.push_back({first, last, level});
    first = last + 1;
  }
  return holds;
}

Values PlanAxis(
    const Values& t,
    Values lo,
    Values hi,
    double samples_per_second,
    double ease_seconds,
    double min_hold_seconds,
    double hold_give,
    const Values& speed,
    const Values& max_speed) {
  const size_t n = t.size();
  if (n == 0 || lo.size() != n || hi.size() != n || speed.size() != n || max_speed.size() != n)
    return {};
  const bool capped = std::all_of(max_speed.begin(), max_speed.end(), [](double rate) { return rate > 0; });
  if (min_hold_seconds > 0) {
    const auto holds = FindHolds(lo, hi, static_cast<int>(std::lround(min_hold_seconds * samples_per_second)));
    // A hold is pinned over its whole stretch. Two holds with less time between them than a straight move at
    // `speed` takes each give up half of what is missing, so the move from one level to the next is a ramp at
    // that speed with eased ends. Without this, two holds that abut are a step, which the ease turns into a move
    // one window long whatever its size. The fastest speed, further down, can still take the end of a hold: a
    // leg beside it that is too fast leaves earlier and arrives later.
    std::vector<long> trim_start(holds.size(), 0), trim_end(holds.size(), 0);
    for (size_t j = 0; j + 1 < holds.size(); ++j) {
      const double rate = speed[static_cast<size_t>(holds[j].last)];
      if (!(rate > 0))
        continue;
      const double gap = holds[j + 1].first - holds[j].last - 1;
      const double samples = std::abs(holds[j + 1].level - holds[j].level) / rate * samples_per_second;
      // No more than the stretch has, however slow the move.
      const long need =
          static_cast<long>(std::min(std::ceil(0.5 * std::max(samples - gap, 0.0)), static_cast<double>(n)));
      trim_end[j] = std::max(trim_end[j], need);
      trim_start[j + 1] = std::max(trim_start[j + 1], need);
    }
    for (size_t j = 0; j < holds.size(); ++j) {
      const long length = holds[j].last - holds[j].first + 1;
      const long most = static_cast<long>(hold_give * static_cast<double>(length));
      const long first = holds[j].first + std::min(trim_start[j], most);
      const long last = holds[j].last - std::min(trim_end[j], most);
      for (long i = first; i <= last; ++i)
        lo[static_cast<size_t>(i)] = hi[static_cast<size_t>(i)] = holds[j].level;
    }
  }
  Values path = TautString(t, lo, hi);
  if (path.empty())
    return {};
  // The string knows no speed. A play that moves faster than the axis may is followed by a leg that is too fast,
  // and a leg that is level in the axis's own units is faster in frame widths where the frame narrows along it.
  // The limit brings both back, by leaving earlier and arriving later; the ease then rounds what the limit bent,
  // and what the ease moved past the limit is taken back, which is little. No step of the path that leaves here
  // is faster than the fastest speed.
  const Values window = Hann(std::min(ease_seconds * samples_per_second, static_cast<double>(n)));
  if (!capped)
    return Smooth(path, window);
  return LimitSpeed(t, Smooth(LimitSpeed(t, path, max_speed), window), max_speed);
}
} // namespace look_ahead

absl::StatusOr<bool> LookAheadEnabled(const YAML::Node& config) {
  const auto enabled = SwitchAt(config, "rink.camera.look_ahead.enabled");
  if (!enabled.ok())
    return enabled.status();
  if (!*enabled)
    return absl::InvalidArgumentError("rink.camera.look_ahead.enabled must be a boolean");
  return **enabled;
}

namespace {
// The name the play tracker's typed private string is written under where that string names the planned camera's
// switch. The element takes the string pair by pair, each a name and a value around one `=`, and reads `_` in a
// name for `-`.
std::optional<std::string> TypedStringWithTheSwitch(const YAML::Node& config) {
  std::optional<YAML::Node> typed;
  try {
    typed = hm::get_node(config, "pipeline.ds-playtracker.properties");
  } catch (const YAML::Exception&) {
  }
  if (!typed || !typed->IsMap())
    return std::nullopt;
  for (const auto& setting : *typed) {
    if (!setting.first.IsScalar())
      continue;
    std::string name = setting.first.Scalar();
    std::replace(name.begin(), name.end(), '_', '-');
    if (name != "plugin-private-config")
      continue;
    // The text the application's parser makes of the value (`yaml_scalar_to_string`), which the bin builder hands
    // the element with one pair of its own after it: a scalar's own, and for a sequence or a map the YAML it is
    // written as, in its style and on its lines, which the element splits at every `;` all the same.
    std::string text;
    if (setting.second.IsScalar()) {
      text = setting.second.Scalar();
    } else {
      YAML::Emitter emitter;
      emitter << setting.second;
      text = emitter.c_str();
    }
    for (size_t begin = 0; begin <= text.size();) {
      const size_t end = std::min(text.find(';', begin), text.size());
      std::string pair = text.substr(begin, end - begin);
      pair = pair.substr(0, pair.find('='));
      std::replace(pair.begin(), pair.end(), '_', '-');
      if (pair == "look-ahead-camera")
        return setting.first.Scalar();
      begin = end + 1;
    }
  }
  return std::nullopt;
}
} // namespace

absl::StatusOr<bool> ResolveLookAheadLaunch(const YAML::Node& config, bool program_graph, bool replays_tracks) {
  const auto enabled = LookAheadEnabled(config);
  if (!enabled.ok())
    return enabled.status();
  // The typed private string is applied after the private settings, where a launch that plans sets the switch and
  // `ClearLookAheadSwitch` takes one a configuration carries out. A string that names the switch would set it
  // whatever this launch decides.
  if (const auto typed = TypedStringWithTheSwitch(config))
    return absl::InvalidArgumentError(
        "pipeline.ds-playtracker.properties." + *typed +
        " names look-ahead-camera, the play tracker's switch for a planned camera, which a launch sets for itself: "
        "take it out of the string");
  if (!*enabled || !program_graph)
    return false;
  const auto tracker = SwitchAt(config, "pipeline.ds-playtracker.enable");
  if (!tracker.ok())
    return tracker.status();
  if (!tracker->value_or(false))
    return false;
  if (!replays_tracks)
    return absl::InvalidArgumentError(
        "rink.camera.look_ahead.enabled plans the camera over a recorded run: record the game's telemetry, "
        "then set telemetry.reuse.mode to tracks and select that recording");
  // The play tracker's typed private string is applied after its private settings and takes their place, with
  // the switch this launch sets among them and whatever it says of rink framing unread.
  const std::string typed = "pipeline.ds-playtracker.properties";
  std::optional<YAML::Node> typed_settings;
  try {
    typed_settings = hm::get_node(config, typed);
  } catch (const YAML::Exception&) {
  }
  if (typed_settings && typed_settings->IsMap())
    for (const auto& setting : *typed_settings) {
      if (!setting.first.IsScalar())
        continue;
      std::string name = setting.first.Scalar();
      std::replace(name.begin(), name.end(), '_', '-');
      if (name == "plugin-private-config")
        return absl::InvalidArgumentError(
            typed + "." + setting.first.Scalar() +
            " takes the place of the play tracker's private settings, where a planned camera is switched on: "
            "name what it holds under pipeline.ds-playtracker.private-properties");
    }
  // Rink framing's switch among the play tracker's private settings. The play tracker reads a setting's name with
  // `_` and `-` alike, so every spelling of the name is looked at.
  const std::string properties = "pipeline.ds-playtracker.private-properties";
  std::optional<YAML::Node> settings;
  try {
    settings = hm::get_node(config, properties);
  } catch (const YAML::Exception&) {
  }
  if (settings && settings->IsMap())
    for (const auto& setting : *settings) {
      if (!setting.first.IsScalar())
        continue;
      std::string name = setting.first.Scalar();
      std::replace(name.begin(), name.end(), '_', '-');
      if (name != "rink-camera-enable" || setting.second.IsNull())
        continue;
      const auto framing = Switch(setting.second);
      if (!framing)
        return absl::InvalidArgumentError(properties + "." + setting.first.Scalar() + " must be a boolean");
      if (*framing)
        return absl::InvalidArgumentError(
            "The look-ahead camera and rink-aware framing both decide the Program frame: turn one of them off");
    }
  return true;
}

void ClearLookAheadSwitch(YAML::Node config) {
  if (!config.IsMap())
    return;
  YAML::Node pipeline = config["pipeline"];
  if (!pipeline.IsMap())
    return;
  YAML::Node tracker = pipeline["ds-playtracker"];
  if (!tracker.IsMap())
    return;
  YAML::Node settings = tracker["private-properties"];
  if (!settings.IsMap())
    return;
  std::vector<std::string> spelled;
  for (const auto& setting : settings) {
    if (!setting.first.IsScalar())
      continue;
    std::string name = setting.first.Scalar();
    std::replace(name.begin(), name.end(), '_', '-');
    if (name == "look-ahead-camera")
      spelled.push_back(setting.first.Scalar());
  }
  for (const auto& name : spelled)
    settings.remove(name);
}

absl::StatusOr<LookAheadSettings> ResolveLookAheadSettings(const YAML::Node& config) {
  YAML::Node node;
  try {
    node = config["rink"]["camera"]["look_ahead"];
  } catch (const YAML::Exception&) {
  }
  if (!node.IsDefined() || !node.IsMap())
    return absl::InvalidArgumentError("rink.camera.look_ahead is missing");
  LookAheadSettings settings{};
  struct Item {
    const char* key;
    double low, high;
    bool above_low;
    double* value;
  };
  double active_play_tracks = 0;
  for (const Item& item : {
           Item{"hold", 0, 0.5, false, &settings.hold},
           Item{"contain", 0, 1, false, &settings.contain},
           Item{"zoom_tight", 0, 0.9, false, &settings.zoom_tight},
           Item{"zoom_wide", 0, 4, false, &settings.zoom_wide},
           Item{"min_hold_seconds", 0, 60, false, &settings.min_hold_seconds},
           Item{"hold_give", 0, 0.5, false, &settings.hold_give},
           Item{"pan_speed", 0, 10, true, &settings.pan_speed},
           Item{"pan_max_speed", 0, 10, true, &settings.pan_max_speed},
           Item{"zoom_speed", 0, 10, true, &settings.zoom_speed},
           Item{"zoom_max_speed", 0, 10, true, &settings.zoom_max_speed},
           Item{"ease_seconds", 0, 10, false, &settings.ease_seconds},
           Item{"lead_seconds", 0, 10, false, &settings.lead_seconds},
           Item{"zoom", 0.25, 4, false, &settings.zoom},
           Item{"active_play_tracks", 1, 1000, false, &active_play_tracks},
       }) {
    const auto value = Number(node, item.key, item.low, item.high, item.above_low);
    if (!value.ok())
      return value.status();
    *item.value = *value;
  }
  if (active_play_tracks != std::floor(active_play_tracks))
    return absl::InvalidArgumentError(
        "rink.camera.look_ahead.active_play_tracks must be a whole number from 1 to 1000");
  settings.active_play_tracks = static_cast<int>(active_play_tracks);
  // A move between two holds is no faster than the most a move may be.
  if (settings.pan_speed > settings.pan_max_speed)
    return absl::InvalidArgumentError(
        "rink.camera.look_ahead.pan_speed must be at most rink.camera.look_ahead.pan_max_speed");
  if (settings.zoom_speed > settings.zoom_max_speed)
    return absl::InvalidArgumentError(
        "rink.camera.look_ahead.zoom_speed must be at most rink.camera.look_ahead.zoom_max_speed");
  // A frame at the arena's edge moves its centre by half of what its width changes by. With a zoom faster than
  // twice the pan, staying inside the arena would take a pan past its cap.
  if (settings.zoom_max_speed > 2 * settings.pan_max_speed)
    return absl::InvalidArgumentError(
        "rink.camera.look_ahead.zoom_max_speed must be at most twice rink.camera.look_ahead.pan_max_speed");
  return settings;
}

std::vector<CameraBox> PlanLookAhead(const LookAheadInput& input, const LookAheadSettings& settings) {
  const size_t n = input.time_s.size();
  const auto finite = [](const CameraBox& box) {
    return std::isfinite(box.left) && std::isfinite(box.top) && std::isfinite(box.right) && std::isfinite(box.bottom);
  };
  if (n == 0 || input.target.size() != n || !(input.aspect >= 1) || !std::isfinite(input.aspect) ||
      !finite(input.arena) || !(input.arena.width() > 0) || !(input.arena.height() > 0) || !(input.scale > 0) ||
      !std::isfinite(input.scale) || !std::isfinite(input.min_width) || !std::isfinite(input.max_width))
    return {};
  for (size_t i = 0; i < n; ++i)
    if (!std::isfinite(input.time_s[i]) || !finite(input.target[i]) || (i && !(input.time_s[i] > input.time_s[i - 1])))
      return {};
  const Values& t = input.time_s;
  const double rate = n > 1 ? static_cast<double>(n - 1) / (t.back() - t.front()) : 1.0;
  // At most kMaximumLookAheadRate samples a second. The stretch's length is the difference of two rounded times,
  // so a stretch at exactly that rate can read a hair too short for its samples: it is refused when it is too
  // short by more than that rounding can be, a few times the spacing of the larger of its two times.
  const double rounding =
      4 * std::numeric_limits<double>::epsilon() * std::max(std::abs(t.front()), std::abs(t.back()));
  if (!(static_cast<double>(n - 1) <= kMaximumLookAheadRate * (t.back() - t.front() + rounding)))
    return {};
  const double widest = std::min(
      {input.max_width > 0 ? input.max_width : std::numeric_limits<double>::infinity(),
       input.arena.width(),
       input.arena.height() * input.aspect});
  const double narrowest = std::min(std::max(input.min_width, 1.0), widest);

  // The zoom, in the logarithm of the width. The band comes from what the play needs before the frame's limits:
  // a need far above the widest frame pins the band to that frame.
  Values lo(n), hi(n), zoom_speed(n, settings.zoom_speed), zoom_max(n, settings.zoom_max_speed);
  for (size_t i = 0; i < n; ++i) {
    const auto& box = input.target[i];
    const double need = std::max(box.width(), box.height() * input.aspect) * input.scale;
    lo[i] = std::log(Clamp(need * (1.0 - settings.zoom_tight), narrowest, widest));
    hi[i] = std::log(Clamp(need * (1.0 + settings.zoom_wide), narrowest, widest));
  }
  const Values zoom = look_ahead::PlanAxis(
      t, lo, hi, rate, settings.ease_seconds, settings.min_hold_seconds, settings.hold_give, zoom_speed, zoom_max);
  if (zoom.size() != n)
    return {};
  Values width(n), height(n), speed(n), max_speed(n);
  for (size_t i = 0; i < n; ++i) {
    width[i] = std::exp(Clamp(zoom[i], std::log(narrowest), std::log(widest)));
    height[i] = width[i] / input.aspect;
    speed[i] = settings.pan_speed * width[i];
    max_speed[i] = settings.pan_max_speed * width[i];
  }

  // The pan, then the tilt, for that zoom: the centre within the hold zone around where the target will be
  // `lead_seconds` on, with the frame holding the target's box, inside the arena.
  const size_t lead = static_cast<size_t>(std::max(std::lround(settings.lead_seconds * rate), 0L));
  const auto axis = [&](bool horizontal) {
    const Values& extent = horizontal ? width : height;
    const double arena_low = horizontal ? input.arena.left : input.arena.top;
    const double arena_high = horizontal ? input.arena.right : input.arena.bottom;
    Values axis_lo(n), axis_hi(n), bound_lo(n), bound_hi(n);
    const auto centre = [&](size_t i) {
      const auto& box = input.target[i];
      return horizontal ? 0.5 * (box.left + box.right) : 0.5 * (box.top + box.bottom);
    };
    for (size_t i = 0; i < n; ++i) {
      const auto& box = input.target[i];
      const double size = horizontal ? box.width() : box.height();
      const double middle = centre(i), aim = centre(std::min(i + lead, n - 1));
      double low = aim - settings.hold * extent[i], high = aim + settings.hold * extent[i];
      if (settings.contain > 0) {
        const double contain_low = middle + settings.contain * size / 2 - extent[i] / 2;
        const double contain_high = middle - settings.contain * size / 2 + extent[i] / 2;
        if (contain_low > contain_high) {
          // The target is wider than the frame: its centre.
          low = high = middle;
        } else if (std::max(low, contain_low) > std::min(high, contain_high)) {
          // The hold zone and the box do not meet: the box wins.
          low = high = Clamp(aim, contain_low, contain_high);
        } else {
          low = std::max(low, contain_low);
          high = std::min(high, contain_high);
        }
      }
      // The frame stays in the arena, whatever else.
      bound_lo[i] = arena_low + extent[i] / 2;
      bound_hi[i] = std::max(arena_high - extent[i] / 2, bound_lo[i]);
      axis_lo[i] = Clamp(low, bound_lo[i], bound_hi[i]);
      axis_hi[i] = Clamp(high, bound_lo[i], bound_hi[i]);
    }
    Values path = look_ahead::PlanAxis(
        t,
        axis_lo,
        axis_hi,
        rate,
        settings.ease_seconds,
        settings.min_hold_seconds,
        settings.hold_give,
        speed,
        max_speed);
    // The ease can round a path past the arena's edge. The edge of where the centre may be moves with the frame's
    // width, at half the zoom's speed, which is inside the pan's cap for settings the resolver takes: bringing
    // the path back inside keeps it to the cap.
    for (size_t i = 0; i < path.size(); ++i)
      path[i] = Clamp(path[i], bound_lo[i], bound_hi[i]);
    return path;
  };
  const Values x = axis(true), y = axis(false);
  if (x.size() != n || y.size() != n)
    return {};
  std::vector<CameraBox> plan(n);
  for (size_t i = 0; i < n; ++i)
    plan[i] = {x[i] - width[i] / 2, y[i] - height[i] / 2, x[i] + width[i] / 2, y[i] + height[i] / 2};
  return plan;
}

double CalibrateLookAheadScale(
    std::vector<LookAheadStretch> stretches,
    const LookAheadSettings& settings,
    double width) {
  // A bracket, not a setting: wider than any scale a frame's own limits leave room for.
  double low = 1e-3, high = 1e3, scale = 1;
  for (int pass = 0; pass < 60; ++pass) {
    scale = std::sqrt(low * high);
    double sum = 0;
    size_t count = 0;
    for (auto& stretch : stretches) {
      stretch.input.scale = scale;
      const auto plan = PlanLookAhead(stretch.input, settings);
      for (size_t i = 0; i < plan.size(); ++i) {
        if (i < stretch.counted.size() && !stretch.counted[i])
          continue;
        sum += std::log(plan[i].width());
        ++count;
      }
    }
    if (!count)
      return 1;
    const double planned = std::exp(sum / static_cast<double>(count));
    if (std::abs(planned / width - 1.0) < 0.001)
      break;
    (planned > width ? high : low) = scale;
  }
  return scale;
}
} // namespace hm::tracking
