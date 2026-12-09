#include "VideoPlayerUtils.h"

#include <glib.h>

#include <cmath>
#include <iostream>
#include <string>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

void expect_near(double actual, double expected, const char* message) {
  expect(std::abs(actual - expected) < 1e-9, message);
}

} // namespace

int main() {
  using namespace hm::video_player;

  expect(format_time_ns(-1) == "--:--", "Unknown time has a placeholder");
  expect(format_time_ns(0) == "00:00", "Zero time");
  expect(format_time_ns(65LL * 1000000000LL) == "01:05", "Minutes and seconds");
  expect(format_time_ns(3661LL * 1000000000LL) == "1:01:01", "Hours are retained");

  expect(media_uri_from_input("rtsp://camera/live") == "rtsp://camera/live", "Network URIs pass through");
  expect(media_uri_from_input("https://example.test/a.mp4") == "https://example.test/a.mp4", "HTTP URIs pass through");
  expect(media_uri_from_input("/tmp/a b.mp4") == "file:///tmp/a%20b.mp4", "Local paths are escaped");
  gchar* cwd = g_get_current_dir();
  gchar* absolute = g_build_filename(cwd, "clip.mp4", nullptr);
  gchar* relative_uri = g_filename_to_uri(absolute, nullptr, nullptr);
  expect(relative_uri != nullptr, "Expected absolute URI conversion succeeds");
  if (relative_uri) {
    expect(media_uri_from_input("clip.mp4") == relative_uri, "Relative paths resolve from the working directory");
  }
  g_free(relative_uri);
  g_free(absolute);
  g_free(cwd);
  std::string error;
  expect(media_uri_from_input("", &error).empty() && !error.empty(), "Empty input reports an error");
  expect(media_title_from_uri("file:///tmp/a%20b.mp4") == "a b.mp4", "File titles use the basename");
  expect(
      media_title_from_uri("https://example.test/media/a%20b.mp4?token=x") == "a b.mp4",
      "Network titles omit the query");

  expect(nearest_playback_rate_index(1.0) == 3, "Normal rate index");
  expect(nearest_playback_rate_index(1.3) == 4, "Nearest rate index");
  expect(adjacent_playback_rate_index(1.0, 1) == 4, "Increase rate");
  expect(adjacent_playback_rate_index(1.0, -1) == 2, "Decrease rate");
  expect(adjacent_playback_rate_index(0.25, -1) == 0, "Minimum rate is bounded");
  expect(adjacent_playback_rate_index(4.0, 1) == 7, "Maximum rate is bounded");

  expect_near(clamped_seek_position(20.0, -5.0, 60.0), 15.0, "Backward seek");
  expect_near(clamped_seek_position(1.0, -5.0, 60.0), 0.0, "Seek cannot precede the start");
  expect_near(clamped_seek_position(58.0, 10.0, 60.0), 60.0, "Seek cannot pass the duration");
  expect_near(clamped_seek_position(10.0, 5.0, -1.0), 15.0, "Unknown duration still allows forward seek");

  if (failures != 0) {
    std::cerr << failures << " video player utility checks failed\n";
    return 1;
  }
  std::cout << "All video player utility checks passed\n";
  return 0;
}
