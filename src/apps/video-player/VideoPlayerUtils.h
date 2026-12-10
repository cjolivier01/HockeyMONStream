#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace hm::video_player {

inline constexpr std::array<double, 8> kPlaybackRates{0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 4.0};
inline constexpr int kNormalPlaybackRateIndex = 3;

std::string format_time_ns(std::int64_t nanoseconds);
std::string media_uri_from_input(const std::string& input, std::string* error = nullptr);
std::string media_title_from_uri(const std::string& uri);
int nearest_playback_rate_index(double rate);
int adjacent_playback_rate_index(double rate, int direction);
double clamped_seek_position(double current_seconds, double offset_seconds, double duration_seconds);

} // namespace hm::video_player
