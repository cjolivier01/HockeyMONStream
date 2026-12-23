#pragma once

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>

#include <stdio.h>

#include <functional>
#include <iostream>
#include <optional>
#include <sstream>

namespace hm {
class GPrintStreamBuffer : public std::streambuf {
 public:
  GPrintStreamBuffer() {}

 protected:
  // Buffer size
  static constexpr std::size_t bufferSize = 256;
  char buffer[bufferSize];

  // Overriding the overflow method
  int overflow(int c) override {
    if (c != EOF) {
      buffer[0] = static_cast<char>(c);
      buffer[1] = '\0';
      g_print("%s", buffer);
    }
    return c;
  }

  // Overriding sync method
  int sync() override {
    return 0; // Always successful
  }
};

class GPrintOStream : public std::ostream {
 public:
  GPrintOStream() : std::ostream(&gprintBuffer) {}

 private:
  GPrintStreamBuffer gprintBuffer;
};
extern GPrintOStream gout;

#define STRSIZE(str$) (sizeof(str$) / sizeof(str$[0]))

std::optional<std::pair<int, int>> extract_width_height(GstCaps* caps);

template <typename T>
inline void glist_visitor(GList* list, const std::function<void(T*)>& pred) {
  while (list) {
    pred(static_cast<T*>(list->data));
    list = list->next;
  }
}

YAML::Node deep_copy(const YAML::Node& node);

std::tuple<size_t, size_t> resize_to_fit(size_t origWidth, size_t origHeight, size_t maxWidth, size_t maxHeight);

uint64_t hhmmss_to_nanoseconds(const std::string& hhmmss_string);
// The same time, and a time in seconds, read to the nearest nanosecond. hhmmss_to_nanoseconds works in floating
// point and cuts at the nanosecond, so a time written with decimals can come out a nanosecond short, and the
// difference of two such times a nanosecond long. Read to the nearest nanosecond, a time written with at most
// nine decimals is exact, and so is one saved as a double. A run takes its lengths from these (a clip's end less
// its start, a time limit); where it seeks, and everything else, keeps the times cut at the nanosecond.
uint64_t hhmmss_to_nearest_nanoseconds(const std::string& hhmmss_string);
uint64_t seconds_to_nearest_nanoseconds(long double seconds);
// Negative calibration references are relative to the synchronized recording end.
int64_t stitch_frame_time_to_nanoseconds(const std::string& stitch_frame_time);

inline std::string as_string_stream(const std::ostream& ss) {
  return static_cast<const std::stringstream&>(ss).str();
}

namespace utils {

size_t getenv(const std::string& name, const std::size_t& default_value);
long getenv(const std::string& name, const long& default_value);
int getenv(const std::string& name, const int& default_value);
bool getenv(const std::string& name, const bool& default_value);
std::string getenv(const std::string& name, const std::string& default_value);

} // namespace utils

// #define TO_STRING(_stuff$) (std::stringstream() << _stuff$).str()
#define TO_STRING(_stuff$) ::hm::as_string_stream(std::stringstream() << _stuff$)

} // namespace hm
