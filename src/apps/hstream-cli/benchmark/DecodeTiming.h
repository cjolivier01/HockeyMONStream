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

inline constexpr char kDecodeUsage[] =
    "Usage: hstream-cli --benchmark-decode GAME_ID [--frames=N | --seconds=N] [--warmup=N]";

// What `hstream-cli --benchmark-decode` was asked for. With neither a frame
// count nor a time, each camera decodes its playlist to the end.
struct DecodeOptions {
  std::string game;
  int frames = 0; // Frames per camera, counted from its first.
  int seconds = 0; // Wall seconds from the shared start, after which every camera stops.
  int warmup = 0; // Wall seconds from the shared start that no camera's result counts.
};

// Reads the command line of `hstream-cli --benchmark-decode GAME_ID ...`.
// Throws std::invalid_argument saying what is wrong with it.
inline DecodeOptions ParseDecodeOptions(int argc, const char* const* argv) {
  DecodeOptions options;
  const std::filesystem::path game = argc >= 3 ? argv[2] : "";
  // A game is one directory name under the game root.
  if (game.empty() || game != game.filename() || game == "." || game == "..")
    throw std::invalid_argument(kDecodeUsage);
  options.game = game.string();
  struct Option {
    std::string_view name;
    int* value;
    int minimum;
    const char* problem;
    bool given = false;
  };
  Option known[] = {
      {"--frames=", &options.frames, 1, "--frames requires a positive integer per camera"},
      {"--seconds=", &options.seconds, 1, "--seconds requires a positive integer"},
      {"--warmup=", &options.warmup, 0, "--warmup requires a whole number of seconds"},
  };
  for (int i = 3; i < argc; ++i) {
    const std::string_view argument = argv[i];
    const auto option = std::find_if(std::begin(known), std::end(known), [&](const Option& candidate) {
      return argument.substr(0, candidate.name.size()) == candidate.name;
    });
    if (option == std::end(known) || option->given)
      throw std::invalid_argument(kDecodeUsage);
    const auto text = argument.substr(option->name.size());
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), *option->value);
    if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size() || *option->value < option->minimum)
      throw std::invalid_argument(option->problem);
    option->given = true;
  }
  if (options.frames && options.seconds)
    throw std::invalid_argument("Use --frames or --seconds, not both");
  if (options.seconds && options.warmup >= options.seconds)
    throw std::invalid_argument("--warmup must be shorter than --seconds");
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
      : opens_(start + std::chrono::seconds(options.warmup)),
        ends_(options.seconds ? start + std::chrono::seconds(options.seconds) : Clock::time_point::max()),
        open_(options.warmup == 0),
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
  Clock::time_point opens_{}, ends_ = Clock::time_point::max();
  bool open_ = true;
  Clock::time_point opened_{}, closed_{};
  uint64_t first_ = 0, last_ = 0;
};

} // namespace hm::benchmark
