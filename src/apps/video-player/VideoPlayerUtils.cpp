#include "VideoPlayerUtils.h"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hm::video_player {

std::string format_time_ns(std::int64_t nanoseconds) {
  if (nanoseconds < 0) {
    return "--:--";
  }
  constexpr std::int64_t kNsPerSecond = 1000000000LL;
  const std::int64_t total_seconds = nanoseconds / kNsPerSecond;
  const std::int64_t hours = total_seconds / 3600;
  const std::int64_t minutes = (total_seconds % 3600) / 60;
  const std::int64_t seconds = total_seconds % 60;
  char buffer[32];
  if (hours > 0) {
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%lld:%02lld:%02lld",
        static_cast<long long>(hours),
        static_cast<long long>(minutes),
        static_cast<long long>(seconds));
  } else {
    std::snprintf(
        buffer, sizeof(buffer), "%02lld:%02lld", static_cast<long long>(minutes), static_cast<long long>(seconds));
  }
  return buffer;
}

std::string media_uri_from_input(const std::string& input, std::string* error) {
  if (input.empty()) {
    if (error) {
      *error = "The media location is empty";
    }
    return {};
  }
  gchar* scheme = g_uri_parse_scheme(input.c_str());
  if (scheme) {
    g_free(scheme);
    return input;
  }

  GError* uri_error = nullptr;
  gchar* absolute = g_canonicalize_filename(input.c_str(), nullptr);
  gchar* uri = g_filename_to_uri(absolute, nullptr, &uri_error);
  g_free(absolute);
  if (!uri) {
    if (error) {
      *error = uri_error ? uri_error->message : "Could not convert the path to a URI";
    }
    if (uri_error) {
      g_error_free(uri_error);
    }
    return {};
  }
  std::string result(uri);
  g_free(uri);
  return result;
}

std::string media_title_from_uri(const std::string& uri) {
  gchar* filename = g_filename_from_uri(uri.c_str(), nullptr, nullptr);
  if (filename) {
    gchar* basename = g_path_get_basename(filename);
    std::string result = basename ? basename : uri;
    g_free(basename);
    g_free(filename);
    return result;
  }

  const std::string without_query = uri.substr(0, uri.find_first_of("?#"));
  const std::size_t slash = without_query.find_last_of('/');
  if (slash != std::string::npos && slash + 1 < without_query.size()) {
    gchar* title = g_uri_unescape_string(without_query.substr(slash + 1).c_str(), nullptr);
    if (title) {
      std::string result(title);
      g_free(title);
      return result;
    }
  }
  return uri;
}

int nearest_playback_rate_index(double rate) {
  int best = kNormalPlaybackRateIndex;
  double best_distance = std::abs(rate - kPlaybackRates[best]);
  for (int i = 0; i < static_cast<int>(kPlaybackRates.size()); ++i) {
    const double distance = std::abs(rate - kPlaybackRates[i]);
    if (distance < best_distance) {
      best = i;
      best_distance = distance;
    }
  }
  return best;
}

int adjacent_playback_rate_index(double rate, int direction) {
  const int current = nearest_playback_rate_index(rate);
  return std::clamp(
      current +
          (direction > 0       ? 1
               : direction < 0 ? -1
                               : 0),
      0,
      static_cast<int>(kPlaybackRates.size()) - 1);
}

double clamped_seek_position(double current_seconds, double offset_seconds, double duration_seconds) {
  double target = std::max(0.0, current_seconds + offset_seconds);
  if (std::isfinite(duration_seconds) && duration_seconds >= 0.0) {
    target = std::min(target, duration_seconds);
  }
  return target;
}

} // namespace hm::video_player
