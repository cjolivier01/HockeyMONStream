#pragma once

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace hm::benchmark {

inline constexpr char kDecodeUsage[] = "Usage: hstream-cli --benchmark-decode GAME_ID [--frames=N | --seconds=S]";

// The part of a timed run, at its start, that no camera's result counts: its
// first quarter. It is not an option: a run's length is.
inline constexpr double kDecodeWarmupFraction = 0.25;
// A week: longer than any recording, and far inside what the clock can hold.
inline constexpr double kLongestDecodeSeconds = 604800;

// What `hstream-cli --benchmark-decode` was asked for. With neither a frame
// count nor a time, each camera decodes its playlist to the end.
struct DecodeOptions {
  std::string game;
  int frames = 0; // Frames per camera, counted from its first.
  double seconds = 0; // Wall seconds from the shared start, after which every camera stops.

  // Wall seconds from the shared start that no camera's result counts. Only a
  // timed run has them: a frame count and complete playlists are measured whole.
  double warmup() const {
    return seconds * kDecodeWarmupFraction;
  }
};

// A number of seconds written in full: the fewest digits that read back as the
// same number, without an exponent. 60, 7.5, 1234.567, 0.000075.
inline std::string DecodeSeconds(double seconds) {
  char text[512]; // The smallest double has 324 places after its point.
  const auto written = std::to_chars(text, text + sizeof text, seconds, std::chars_format::fixed);
  return written.ec == std::errc() ? std::string(text, written.ptr) : std::to_string(seconds);
}

// What a timed run says once, as its decoders start: its length and the part
// of it that the results leave out.
inline std::string DecodeTimingLine(const DecodeOptions& options) {
  return "Timing: " + DecodeSeconds(options.seconds) + " s per camera, the first " + DecodeSeconds(options.warmup()) +
      " s not counted (warmup)";
}

// Reads the command line of `hstream-cli --benchmark-decode GAME_ID ...`.
// Throws std::invalid_argument saying what is wrong with it.
inline DecodeOptions ParseDecodeOptions(int argc, const char* const* argv) {
  DecodeOptions options;
  const std::filesystem::path game = argc >= 3 ? argv[2] : "";
  // A game is one directory name under the game root.
  if (game.empty() || game != game.filename() || game == "." || game == "..")
    throw std::invalid_argument(kDecodeUsage);
  options.game = game.string();
  bool frames = false, seconds = false;
  for (int i = 3; i < argc; ++i) {
    const std::string_view argument = argv[i];
    const char* const end = argument.data() + argument.size();
    // The text after `name`, the first time that option is given; nullptr for anything else.
    const auto value = [&](std::string_view name, bool& given) -> const char* {
      if (given || argument.substr(0, name.size()) != name)
        return nullptr;
      given = true;
      return argument.data() + name.size();
    };
    if (const char* text = value("--frames=", frames)) {
      const auto parsed = std::from_chars(text, end, options.frames);
      if (parsed.ec != std::errc() || parsed.ptr != end || options.frames < 1)
        throw std::invalid_argument("--frames requires a positive integer per camera");
    } else if (const char* text = value("--seconds=", seconds)) {
      // Written plainly, as 60 or 7.5: no sign and no exponent. The comparison also refuses "nan".
      const auto parsed = std::from_chars(text, end, options.seconds, std::chars_format::fixed);
      if (parsed.ec != std::errc() || parsed.ptr != end ||
          !(options.seconds > 0 && options.seconds <= kLongestDecodeSeconds))
        throw std::invalid_argument("--seconds requires a number of seconds above 0 and no more than 604800");
    } else {
      throw std::invalid_argument(kDecodeUsage);
    }
  }
  if (frames && seconds)
    throw std::invalid_argument("Use --frames or --seconds, not both");
  return options;
}

// The part of one camera's run that its result counts: from the end of the
// warmup to its last frame or to the end of the run's time.
//
// A camera is looked at between waits, so both of those instants are seen
// late. Each end of the window keeps the count and the time of the look that
// found it, and the rate is the frames between the two looks over the time
// between them, never over the nominal length.
class DecodeWindow {
 public:
  using Clock = std::chrono::steady_clock;

  DecodeWindow() = default;
  DecodeWindow(Clock::time_point start, const DecodeOptions& options)
      : opens_(start + Length(options.warmup())),
        ends_(options.seconds > 0 ? start + Length(options.seconds) : Clock::time_point::max()),
        open_(options.seconds <= 0),
        opened_(start),
        closed_(start) {}

  // Notes what the camera had decoded at `now`. True once its time is up.
  bool Observe(Clock::time_point now, uint64_t decoded) {
    if (!open_ && now >= opens_) {
      open_ = true;
      opened_ = now;
      first_ = decoded;
    }
    closed_ = now;
    last_ = decoded;
    return now >= ends_;
  }

  // How long the owner may wait before it looks again: no longer than
  // `longest`, and not past the next instant that matters, so that every
  // camera sees it at nearly the same moment.
  Clock::duration Wait(Clock::time_point now, Clock::duration longest) const {
    const auto next = open_ ? ends_ : opens_;
    return next <= now ? Clock::duration::zero() : std::min(longest, next - now);
  }

  // False during the warmup, when the counts below are of the run so far.
  bool open() const {
    return open_;
  }
  uint64_t frames() const {
    return last_ - first_;
  }
  double seconds() const {
    return std::chrono::duration<double>(closed_ - opened_).count();
  }
  double fps() const {
    const double elapsed = seconds();
    return elapsed > 0 ? frames() / elapsed : 0;
  }

 private:
  static Clock::duration Length(double seconds) {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
  }

  Clock::time_point opens_{}, ends_ = Clock::time_point::max();
  bool open_ = true;
  Clock::time_point opened_{}, closed_{};
  uint64_t first_ = 0, last_ = 0;
};

} // namespace hm::benchmark
