#include "hstream/src/libs/stitching/CalibrationFrameExif.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>

#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/stitching/GoproFrameMetadata.h"
#include "tools/cpp/runfiles/runfiles.h"
#include "yaml-cpp/yaml.h"

extern char** environ;

namespace hm::stitching {
namespace {
// Only request useful EXIF counterparts and timing. In particular, do not retain
// the millions of gyro/accelerometer samples in long action-camera recordings.
// GoproFrameDocument.cpp writes what ExifTool prints for this list from a GoPro
// chapter: a tag added here has to be added there. frame_exif::ChapterReadArguments
// is the one place that asks ExifTool for the list.
const char* const kTags[] = {
    "Make",
    "Model",
    "CameraSerialNumber",
    "SerialNumber",
    "LensSerialNumber",
    "LensModel",
    "LensMake",
    "FirmwareVersion",
    "Firmware",
    "Software",
    "FNumber",
    "FocalLength",
    "FocalLengthIn35mmFormat",
    "ExposureTime",
    "ExposureTimes",
    "ISO",
    "ISOSpeeds",
    "ExposureCompensation",
    "WhiteBalance",
    "MeteringMode",
    "Sharpness",
    "Contrast",
    "Saturation",
    "ExposureProgram",
    "ExposureMode",
    "DateTimeOriginal",
    "CreateDate",
    "GPSLatitude",
    "GPSLongitude",
    "GPSAltitude",
    "GPSSpeed",
    "GPSTrack",
    "GPSTrackRef",
    "GPSDateTime",
    "GPSMeasureMode",
    "GPSDOP",
    "GPSHPositioningError",
    "SampleTime",
    "SampleDuration",
    "TimeCode",
    "VideoFrameRate"};

// Source PTS is rounded to nanoseconds, while metadata intervals may use a
// rational frame rate. Use the same bounded tolerance at packet and frame edges.
constexpr double kTimestampTolerance = 1e-6;

// Run each pair using one worker and the calling thread. If the runtime cannot
// create the worker, execute both items inline so callers still receive their
// normal status results instead of a std::system_error escaping WriteAll().
template <typename Work, typename Save>
void two_at_a_time(size_t count, Work work, Save save) {
  using Result = decltype(work(size_t{}));
  for (size_t begin = 0; begin < count; begin += 2) {
    std::optional<std::future<Result>> first;
    try {
      first.emplace(std::async(std::launch::async, [&, begin] { return work(begin); }));
    } catch (const std::system_error&) {
      // Thread-resource exhaustion is not a metadata failure. Preserve the
      // prior sequential behavior and let work return the per-item status.
    }
    if (!first) {
      save(begin, work(begin));
      if (begin + 1 < count)
        save(begin + 1, work(begin + 1));
      continue;
    }
    if (begin + 1 < count)
      save(begin + 1, work(begin + 1));
    save(begin, first->get());
  }
}

struct UtcTime {
  time_t seconds;
  double fraction;
};

std::optional<UtcTime> utc_time(const std::string& value, bool require_zone) {
  if (value.size() < 19)
    return std::nullopt;
  for (size_t i = 0; i < 19; ++i) {
    const char separator = i == 4 || i == 7 || i == 13 || i == 16 ? ':' : i == 10 ? ' ' : '\0';
    if (separator ? value[i] != separator : value[i] < '0' || value[i] > '9')
      return std::nullopt;
  }
  size_t end = 19;
  double fraction = 0;
  if (end < value.size() && value[end] == '.') {
    const size_t begin = ++end;
    double place = 0.1;
    while (end < value.size() && value[end] >= '0' && value[end] <= '9') {
      fraction += (value[end++] - '0') * place;
      place *= 0.1;
    }
    if (end == begin)
      return std::nullopt;
  }
  if (value.substr(end) != "Z" && (require_zone || end != value.size()))
    return std::nullopt;
  // No stream: std::get_time and std::put_time go through a facet of the locale every stream shares, which
  // libstdc++ fills in on first use without a lock, and two chapters are parsed at the same time. The loop above
  // left a digit wherever a field is.
  const auto field = [&value](size_t at, size_t digits) {
    int number = 0;
    for (size_t i = at; i < at + digits; ++i)
      number = number * 10 + (value[i] - '0');
    return number;
  };
  std::tm date{};
  date.tm_year = field(0, 4) - 1900;
  date.tm_mon = field(5, 2) - 1;
  date.tm_mday = field(8, 2);
  date.tm_hour = field(11, 2);
  date.tm_min = field(14, 2);
  date.tm_sec = field(17, 2);
  // 0000 is how a camera writes no date, and no year before 1000 was ever taken.
  if (date.tm_year < 1000 - 1900)
    return std::nullopt;
  const std::tm asked = date;
  const time_t epoch = timegm(&date);
  std::tm utc{};
  if (!gmtime_r(&epoch, &utc))
    return std::nullopt;
  // timegm normalizes impossible calendar dates and leap seconds; reject them.
  if (utc.tm_year != asked.tm_year || utc.tm_mon != asked.tm_mon || utc.tm_mday != asked.tm_mday ||
      utc.tm_hour != asked.tm_hour || utc.tm_min != asked.tm_min || utc.tm_sec != asked.tm_sec)
    return std::nullopt;
  return UtcTime{epoch, fraction};
}

std::optional<double> number(const std::string& value) {
  try {
    size_t end = 0;
    const double n = std::stod(value, &end);
    if (end == value.size() && std::isfinite(n))
      return n;
  } catch (const std::exception&) {
  }
  return std::nullopt;
}
std::optional<double> number(const frame_exif::Tags& tags, const std::string& key) {
  const auto found = tags.find(key);
  return found == tags.end() ? std::nullopt : number(found->second);
}
std::string decimal(double value) {
  std::ostringstream out;
  out << std::setprecision(15) << value;
  return out.str();
}

absl::StatusOr<std::string> exiftool(std::vector<std::string> arguments, const std::function<bool()>& cancelled) {
  const auto perl = hm::findExecutable("perl", {"PATH"});
  if (!perl)
    return absl::NotFoundError("PNG EXIF requires the Perl interpreter (Debian package perl)");
  std::error_code ec;
  const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
  std::filesystem::path executable = self.parent_path().parent_path() / "share/exiftool/exiftool";
  if (!std::filesystem::is_regular_file(executable, ec)) {
    std::string error;
    const std::unique_ptr<bazel::tools::cpp::runfiles::Runfiles> runfiles(
        bazel::tools::cpp::runfiles::Runfiles::Create(self.string(), &error));
    executable = runfiles ? runfiles->Rlocation("exiftool/exiftool") : "";
  }
  if (executable.empty() || !std::filesystem::is_regular_file(executable, ec))
    return absl::NotFoundError("Pinned ExifTool runtime is missing from the installation or Bazel runfiles");
  arguments.insert(arguments.begin(), {*perl, executable.string()});
  // Do not load a user's Perl configuration while reading arbitrary camera files.
  arguments.insert(arguments.begin() + 2, {"-config", ""});
  std::map<std::string, std::string> environment;
  for (char** entry = environ; entry && *entry; ++entry) {
    const std::string value(*entry);
    const size_t separator = value.find('=');
    if (separator != std::string::npos)
      environment[value.substr(0, separator)] = value.substr(separator + 1);
  }
  environment["LC_ALL"] = "C";
  std::string output, errors;
  bool oversized = false;
  const auto start = std::chrono::steady_clock::now();
  const auto timed_out = [&] { return std::chrono::steady_clock::now() - start > std::chrono::seconds(90); };
  const int code = hm::run_command(
      arguments,
      "",
      environment,
      [&](const std::string& error, const std::string& line) {
        if (errors.size() < 4096 && !error.empty())
          errors += error + "\n";
        if (!line.empty() && !oversized) {
          if (output.size() + line.size() > 64 * 1024 * 1024)
            oversized = true;
          else
            output += line + "\n";
        }
      },
      [&] { return oversized || timed_out() || (cancelled && cancelled()); });
  if (cancelled && cancelled())
    return absl::CancelledError("PNG EXIF extraction cancelled");
  if (oversized || timed_out())
    return absl::ResourceExhaustedError("PNG EXIF extraction exceeded its time or metadata size limit");
  if (code != 0)
    return absl::InternalError("ExifTool failed: " + errors);
  return output;
}

uint64_t little_endian(const unsigned char* bytes, size_t count) {
  uint64_t value = 0;
  for (size_t i = 0; i < count; ++i)
    value |= uint64_t(bytes[i]) << (8 * i);
  return value;
}

// Read just two scalar protobuf fields, skipping all others by wire type. These
// fields describe Insta360's clock, not image data. Layout documented by
// https://github.com/AdrianEddy/telemetry-parser/blob/master/src/insta360/extra_info.rs
std::optional<frame_exif::Insta360Clock> insta_clock(const std::vector<unsigned char>& data) {
  size_t position = 0;
  auto varint = [&](uint64_t& value) {
    value = 0;
    for (unsigned shift = 0; shift < 64 && position < data.size(); shift += 7) {
      const unsigned char byte = data[position++];
      if (shift == 63 && byte > 1)
        return false;
      value |= uint64_t(byte & 127) << shift;
      if (!(byte & 128))
        return true;
    }
    return false;
  };
  std::optional<uint64_t> first;
  bool raw = false;
  bool has_gyro_offset = false;
  double gyro_offset = 0;
  while (position < data.size()) {
    uint64_t key, value = 0;
    if (!varint(key) || key < 8)
      return std::nullopt;
    switch (key & 7) {
      case 0:
        if (!varint(value))
          return std::nullopt;
        if (key >> 3 == 24)
          first = value;
        if (key >> 3 == 62)
          raw = value != 0;
        if (key >> 3 == 29)
          has_gyro_offset = value != 0;
        continue;
      case 1:
        value = 8;
        break;
      case 2:
        if (!varint(value))
          return std::nullopt;
        break;
      case 5:
        value = 4;
        break;
      default:
        return std::nullopt;
    }
    if (value > data.size() - position)
      return std::nullopt;
    if (key == ((28 << 3) | 1)) {
      const uint64_t bits = little_endian(data.data() + position, 8);
      std::memcpy(&gyro_offset, &bits, sizeof(bits));
      if (!std::isfinite(gyro_offset))
        return std::nullopt;
    }
    position += value;
  }
  if (!first || *first > uint64_t(std::numeric_limits<int64_t>::max()))
    return std::nullopt;
  return frame_exif::Insta360Clock{
      static_cast<double>(*first) / 1000.0, raw ? 0.001 : 1.0, has_gyro_offset ? gyro_offset / 1000.0 : 0.0};
}
} // namespace

namespace frame_exif {
absl::StatusOr<std::optional<Insta360Record>> ReadInsta360Record(
    const std::filesystem::path& video,
    unsigned type,
    size_t max_bytes,
    size_t byte_offset) {
  std::ifstream input(video, std::ios::binary | std::ios::ate);
  if (!input)
    return absl::NotFoundError("Cannot open camera metadata source: " + video.string());
  const auto file_size = input.tellg();
  if (file_size < 78)
    return std::optional<Insta360Record>{};
  // Most recordings end in the trailer; MP4 also permits boxes after 'inst'.
  std::streamoff trailer_end = file_size;
  unsigned char footer[78];
  auto read_footer = [&] {
    input.seekg(trailer_end - std::streamoff(sizeof(footer)));
    return bool(input.read(reinterpret_cast<char*>(footer), sizeof(footer))) &&
        std::string(reinterpret_cast<char*>(footer + 46), 32) == "8db42d694ccc418790edff439fe026bf";
  };
  if (!read_footer()) {
    input.clear();
    bool found = false;
    std::streamoff position = 0;
    for (size_t boxes = 0; position + 8 <= file_size && boxes < 4096; ++boxes) {
      unsigned char header[16];
      input.seekg(position);
      if (!input.read(reinterpret_cast<char*>(header), 8))
        break;
      auto big_endian = [](const unsigned char* data, size_t count) {
        uint64_t value = 0;
        for (size_t i = 0; i < count; ++i)
          value = (value << 8) | data[i];
        return value;
      };
      uint64_t length = big_endian(header, 4);
      size_t header_size = 8;
      if (length == 1) {
        if (!input.read(reinterpret_cast<char*>(header + 8), 8))
          break;
        length = big_endian(header + 8, 8);
        header_size = 16;
      } else if (length == 0) {
        length = file_size - position;
      }
      if (length < header_size || length > static_cast<uint64_t>(file_size - position))
        break;
      if (std::string(reinterpret_cast<char*>(header + 4), 4) == "inst" && length >= header_size + 78) {
        trailer_end = position + static_cast<std::streamoff>(length);
        found = read_footer();
        break;
      }
      position += static_cast<std::streamoff>(length);
    }
    if (!found)
      return std::optional<Insta360Record>{};
  }
  const uint64_t trailer_size = little_endian(footer + 38, 4);
  if (trailer_size < 78 || trailer_size > static_cast<uint64_t>(trailer_end))
    return absl::DataLossError("Invalid Insta360 trailer size");
  const auto start = trailer_end - std::streamoff(trailer_size);
  auto end = trailer_end - std::streamoff(72);
  std::set<std::streamoff> visited;
  size_t directory_bytes = 0;
  constexpr size_t kMaxDirectoryBytes = 4 * 1024 * 1024;
  // Records end with a 2-byte type and 4-byte length. Seek over gyro/preview data.
  for (size_t records = 0; end - start >= 6 && records < 4096; ++records) {
    if (!visited.insert(end).second)
      return absl::DataLossError("Insta360 directory cycle");
    unsigned char header[6];
    input.seekg(end - std::streamoff(6));
    if (!input.read(reinterpret_cast<char*>(header), 6))
      return absl::DataLossError("Truncated Insta360 record header");
    const uint64_t length = little_endian(header + 2, 4);
    if (length > static_cast<uint64_t>(end - start - 6))
      return absl::DataLossError("Invalid Insta360 record length");
    end -= std::streamoff(6 + length);
    if (little_endian(header, 2) == 0 && length % 10 == 0 && length <= 40960) {
      // Ace Pro directory entries may point across padding between records.
      if (length > kMaxDirectoryBytes - directory_bytes)
        return absl::DataLossError("Insta360 directory read limit exceeded");
      directory_bytes += length;
      std::vector<unsigned char> directory(length);
      input.seekg(end);
      if (!input.read(reinterpret_cast<char*>(directory.data()), length))
        return absl::DataLossError("Truncated Insta360 directory");
      for (size_t offset = 0; offset < directory.size(); offset += 10) {
        if (directory[offset] != type)
          continue;
        const uint64_t size = little_endian(directory.data() + offset + 2, 4);
        const uint64_t location = little_endian(directory.data() + offset + 6, 4);
        if (size > trailer_size || location > trailer_size - size || trailer_size - location - size < 6)
          return absl::DataLossError("Invalid Insta360 directory entry");
        end = start + static_cast<std::streamoff>(location + size + 6);
        break;
      }
      continue;
    }
    if ((little_endian(header, 2) >> 8) != type)
      continue;
    if (byte_offset > length)
      return absl::OutOfRangeError("Insta360 metadata offset exceeds record size");
    std::vector<unsigned char> data(std::min<uint64_t>(length - byte_offset, max_bytes));
    input.seekg(end + static_cast<std::streamoff>(byte_offset));
    if (!input.read(reinterpret_cast<char*>(data.data()), data.size()))
      return absl::DataLossError("Truncated Insta360 metadata");
    return std::optional<Insta360Record>(Insta360Record{std::move(data), static_cast<size_t>(length)});
  }
  return std::optional<Insta360Record>{};
}

absl::StatusOr<std::optional<Insta360Clock>> ReadInsta360Clock(const std::filesystem::path& video) {
  const auto record = ReadInsta360Record(video, 1, 4 * 1024 * 1024);
  if (!record.ok())
    return record.status();
  if (!record->has_value())
    return std::optional<Insta360Clock>{};
  if (record->value().data.size() != record->value().full_size)
    return absl::ResourceExhaustedError("Insta360 clock metadata is too large");
  return insta_clock(record->value().data);
}

absl::StatusOr<Metadata> Parse(const std::string& json, const std::optional<Insta360Clock>& clock) {
  Metadata result;
  std::map<std::string, Tags> documents;
  bool gopro = false, insta = false;
  try {
    const YAML::Node root = YAML::Load(json);
    if (!root.IsSequence() || root.size() != 1 || !root[0].IsMap())
      return absl::DataLossError("Expected one ExifTool metadata object");
    for (const auto& entry : root[0]) {
      const std::string key = entry.first.as<std::string>();
      if (!entry.second.IsScalar())
        continue;
      const size_t separator = key.rfind(':');
      if (separator == std::string::npos)
        continue;
      const std::string group = key.substr(0, separator);
      const std::string tag = key.substr(separator + 1);
      const std::string value = entry.second.as<std::string>();
      gopro |= group.find("GoPro") != std::string::npos;
      insta |= group.find("Insta360") != std::string::npos;
      if (group.find(":Doc") != std::string::npos) {
        documents[group][tag] = value;
      } else if (group.find("Composite") == std::string::npos) {
        // Prefer camera metadata to generic track values when both exist.
        if (!result.camera.count(tag) || group.find("GoPro") != std::string::npos ||
            group.find("Insta360") != std::string::npos)
          result.camera[tag] = value;
      }
    }
  } catch (const YAML::Exception& error) {
    return absl::DataLossError("Invalid ExifTool JSON: " + std::string(error.what()));
  }
  const auto make = result.camera.find("Make"), model = result.camera.find("Model");
  const std::string identity =
      (make != result.camera.end() ? make->second : "") + (model != result.camera.end() ? model->second : "");
  gopro |= identity.find("GoPro") != std::string::npos;
  insta |= identity.find("Insta360") != std::string::npos;
  if (!gopro && !insta)
    return Metadata{};
  result.camera["Make"] = gopro ? "GoPro" : "Insta360";
  const auto fps = number(result.camera, "VideoFrameRate");
  const double frame_duration = fps && *fps > 0 ? 1.0 / *fps : 0;
  const auto created = result.camera.find("CreateDate");
  const auto chapter_utc = created != result.camera.end() ? utc_time(created->second, false) : std::nullopt;
  std::vector<Sample> insta_gps;
  // GPMF stores the first GPS fix in the parent document and further fixes as
  // DocN-1, DocN-2, etc. Divide the packet interval across the entire series.
  std::map<std::string, std::map<unsigned, Tags>> gps_series;
  for (const auto& [group, tags] : documents) {
    const size_t child = group.find('-', group.find(":Doc"));
    if (child == std::string::npos || !tags.count("GPSLatitude"))
      continue;
    const auto index = number(group.substr(child + 1));
    if (index && *index >= 1 && *index <= 100000 && std::floor(*index) == *index)
      gps_series[group.substr(0, child)][static_cast<unsigned>(*index)] = tags;
  }
  for (const auto& [group, tags] : documents) {
    auto time = number(tags, "SampleTime");
    double duration = number(tags, "SampleDuration").value_or(frame_duration);
    if (!time && clock && group.find("Insta360") != std::string::npos && tags.count("ExposureTime")) {
      if (const auto code = number(tags, "TimeCode")) {
        time = (*code - clock->origin) * clock->scale;
        duration = frame_duration;
      }
    }
    // Insta360 GPS records use absolute UTC, independently of the exposure
    // clock. Align them to the same chapter UTC origin used for capture time.
    if (!time && chapter_utc && group.find("Insta360") != std::string::npos && tags.count("GPSLatitude") &&
        tags.count("GPSDateTime")) {
      if (const auto gps_utc = utc_time(tags.at("GPSDateTime"), true)) {
        const double relative =
            std::difftime(gps_utc->seconds, chapter_utc->seconds) + gps_utc->fraction - chapter_utc->fraction;
        insta_gps.push_back({relative, 1.0, tags});
      }
    }
    if (!time || !std::isfinite(*time) || !std::isfinite(duration) || duration <= 0)
      continue;
    Tags parent = tags;
    const auto children = gps_series.find(group);
    if (children != gps_series.end() && tags.count("GPSLatitude")) {
      auto fixes = children->second;
      fixes[0] = tags;
      const unsigned count = fixes.rbegin()->first + 1;
      const double interval = duration / count;
      for (const auto& [index, fix] : fixes) {
        Tags gps;
        for (const auto& [key, value] : fix) {
          if (key.rfind("GPS", 0) == 0)
            gps[key] = value;
        }
        for (const char* key : {"GPSMeasureMode", "GPSDOP", "GPSHPositioningError"})
          if (!gps.count(key) && tags.count(key))
            gps[key] = tags.at(key);
        result.samples.push_back({*time + index * interval, interval, std::move(gps)});
      }
      for (auto item = parent.begin(); item != parent.end();) {
        if (item->first.rfind("GPS", 0) == 0)
          item = parent.erase(item);
        else
          ++item;
      }
    }
    result.samples.push_back({*time, duration, std::move(parent)});
  }
  std::sort(insta_gps.begin(), insta_gps.end(), [](const auto& a, const auto& b) { return a.seconds < b.seconds; });
  for (size_t i = 0; i < insta_gps.size(); ++i) {
    // A fix covers at most one second, shortened by the next fix. Never bridge
    // GPS outages or extrapolate the last fix through the rest of the chapter.
    if (i + 1 < insta_gps.size())
      insta_gps[i].duration = std::min(1.0, insta_gps[i + 1].seconds - insta_gps[i].seconds);
    if (insta_gps[i].duration > 0)
      result.samples.push_back(std::move(insta_gps[i]));
  }
  std::sort(
      result.samples.begin(), result.samples.end(), [](const auto& a, const auto& b) { return a.seconds < b.seconds; });
  return result;
}

Tags ForFrame(const Metadata& metadata, double seconds) {
  if (!std::isfinite(seconds) || seconds < 0 || metadata.camera.empty())
    return {};
  Tags values = metadata.camera;
  for (const auto& sample : metadata.samples) {
    if (sample.seconds > seconds + kTimestampTolerance)
      break;
    if (seconds + kTimestampTolerance >= sample.seconds + sample.duration)
      continue;
    for (const auto& [key, value] : sample.tags)
      values[key] = value;
    for (const auto& [plural, singular] : {std::pair{"ExposureTimes", "ExposureTime"}, {"ISOSpeeds", "ISO"}}) {
      const auto found = sample.tags.find(plural);
      if (found == sample.tags.end())
        continue;
      std::istringstream input(found->second);
      std::vector<std::string> entries;
      for (std::string item; input >> item;)
        entries.push_back(item);
      if (!entries.empty()) {
        const double fraction = std::max(0.0, (seconds + kTimestampTolerance - sample.seconds) / sample.duration);
        values[singular] = entries[std::min(entries.size() - 1, size_t(fraction * entries.size()))];
      }
    }
  }
  Tags out;
  for (const char* name : {"Make", "Model", "LensMake", "LensModel", "LensSerialNumber"}) {
    if (values.count(name))
      out[name] = values[name];
  }
  for (const char* name : {"SerialNumber", "CameraSerialNumber"})
    if (values.count(name))
      out["SerialNumber"] = values[name];
  for (const char* name : {"Software", "Firmware", "FirmwareVersion"})
    if (values.count(name))
      out["Software"] = values[name];
  for (const char* name :
       {"FNumber",
        "FocalLength",
        "FocalLengthIn35mmFormat",
        "ExposureTime",
        "ISO",
        "ExposureCompensation",
        "MeteringMode",
        "ExposureProgram",
        "ExposureMode",
        "GPSDOP",
        "GPSHPositioningError",
        "GPSMeasureMode"}) {
    if (const auto value = number(values, name)) {
      if (*value >= 0 && (std::string(name) != "ExposureTime" || *value > 0))
        out[name] = decimal(*value);
      else if (std::string(name) == "ExposureCompensation")
        out[name] = decimal(*value);
    }
  }
  // Vendor enums do not use EXIF's numeric codes. Map only unambiguous values.
  if (values.count("WhiteBalance")) {
    const auto& wb = values["WhiteBalance"];
    if (wb == "AUTO" || wb == "Auto" || wb == "0")
      out["WhiteBalance"] = "0";
    else if (wb == "MANUAL" || wb == "Manual" || (number(wb) && *number(wb) >= 2000))
      out["WhiteBalance"] = "1";
  }
  for (const char* name : {"Sharpness", "Contrast", "Saturation"}) {
    const auto found = values.find(name);
    if (found == values.end())
      continue;
    const std::string& value = found->second;
    if (value == "MED" || value == "Normal")
      out[name] = "0";
    if (value == "LOW" || value == "Soft" || value == "Low")
      out[name] = "1";
    if (value == "HIGH" || value == "Hard" || value == "High")
      out[name] = "2";
  }
  const auto latitude = number(values, "GPSLatitude"), longitude = number(values, "GPSLongitude");
  if (latitude && longitude && std::abs(*latitude) <= 90 && std::abs(*longitude) <= 180 &&
      number(values, "GPSMeasureMode").value_or(3) >= 2) {
    out["GPSLatitude"] = decimal(std::abs(*latitude));
    out["GPSLatitudeRef"] = *latitude < 0 ? "S" : "N";
    out["GPSLongitude"] = decimal(std::abs(*longitude));
    out["GPSLongitudeRef"] = *longitude < 0 ? "W" : "E";
    if (const auto altitude = number(values, "GPSAltitude")) {
      out["GPSAltitude"] = decimal(std::abs(*altitude));
      out["GPSAltitudeRef"] = *altitude < 0 ? "1" : "0";
    }
    // ExifTool reports speed in km/h for both formats.
    if (const auto speed = number(values, "GPSSpeed"); speed && *speed >= 0) {
      out["GPSSpeed"] = decimal(*speed);
      out["GPSSpeedRef"] = "K";
    }
    // ExifTool's timed GPS table defines course relative to true north unless
    // GPSTrackRef explicitly overrides it (Insta360 records use the default).
    if (const auto track = number(values, "GPSTrack"); track && *track >= 0 && *track < 360) {
      const std::string reference = values.count("GPSTrackRef") ? values["GPSTrackRef"] : "T";
      if (reference == "T" || reference == "M") {
        out["GPSTrack"] = decimal(*track);
        out["GPSTrackRef"] = reference;
      }
    }
    if (values.count("GPSDateTime") && utc_time(values["GPSDateTime"], false)) {
      const auto& date = values["GPSDateTime"];
      out["GPSDateStamp"] = date.substr(0, 10);
      // GPSTimeStamp is UTC by definition; ExifTool's numeric writer expects
      // the time only, without the trailing Z used by Insta360 GPSDateTime.
      out["GPSTimeStamp"] = date.substr(11, date.size() - 11 - (date.back() == 'Z' ? 1 : 0));
    }
  }
  // These camera formats store chapter creation time as QuickTime UTC. Add the
  // original chapter PTS, not the pipeline's zero-based synchronized time.
  const auto created = values.find("CreateDate");
  if (created != values.end() && seconds < 366 * 86400.0) {
    if (const auto origin = utc_time(created->second, false)) {
      const double elapsed = seconds + origin->fraction;
      const time_t epoch = origin->seconds + static_cast<time_t>(std::floor(elapsed));
      std::tm utc{};
      if (gmtime_r(&epoch, &utc)) {
        // What std::put_time prints for "%Y:%m:%d %H:%M:%S", without a stream's shared time facet.
        char timestamp[64];
        std::snprintf(
            timestamp,
            sizeof(timestamp),
            "%d:%02d:%02d %02d:%02d:%02d",
            utc.tm_year + 1900,
            utc.tm_mon + 1,
            utc.tm_mday,
            utc.tm_hour,
            utc.tm_min,
            utc.tm_sec);
        out["DateTimeOriginal"] = timestamp;
        out["OffsetTimeOriginal"] = "+00:00";
        std::ostringstream fraction;
        fraction << std::setw(6) << std::setfill('0') << static_cast<int>((elapsed - std::floor(elapsed)) * 1000000);
        out["SubSecTimeOriginal"] = fraction.str();
      }
    }
  }
  return out;
}

std::vector<std::string> ChapterReadArguments(const std::filesystem::path& video) {
  std::vector<std::string> arguments{
      "-ee",
      "-a",
      "-j",
      "-G1:3",
      "-n",
      "-api",
      "IgnoreTags=all",
      "-api",
      "LargeFileSupport=1",
      "-api",
      "MaxDataLen=268435456"};
  std::string requested;
  for (const char* tag : kTags) {
    arguments.push_back("-" + std::string(tag));
    if (!requested.empty())
      requested += ',';
    requested += tag;
  }
  arguments.insert(
      arguments.end(), {"-api", "RequestTags=" + requested, "--", std::filesystem::absolute(video).string()});
  return arguments;
}

std::vector<std::string> StillWriteArguments(const Tags& tags, const std::filesystem::path& png) {
  // ExifTool rewrites PNG chunks without re-encoding IDAT. Its temporary
  // file is renamed on success; -overwrite_original suppresses a backup.
  // Without -fast it checks the CRC of every chunk in Perl, five seconds
  // for an 8K still; for a still the file it writes is the same either way.
  std::vector<std::string> arguments{"-overwrite_original", "-fast", "-n"};
  for (const auto& [name, value] : tags)
    arguments.push_back("-EXIF:" + name + "=" + value);
  arguments.insert(arguments.end(), {"--", std::filesystem::absolute(png).string()});
  return arguments;
}

std::string NativeReadFailureNotice(const std::filesystem::path& video, const absl::Status& status) {
  return "Camera metadata of " + video.filename().string() + " could not be read from the chapter's own track (" +
      std::string(status.message()) + "); ExifTool reads the chapter instead\n";
}
} // namespace frame_exif

namespace {
// Live/test inputs have no physical recording, and an invalid timestamp selects no metadata.
bool in_a_chapter(const CalibrationFrameSource& source) {
  return !source.video.empty() && std::isfinite(source.seconds) && source.seconds >= 0;
}

// HSTREAM_FRAME_EXIF_READER=exiftool in the environment leaves every chapter to ExifTool, as before the native
// reader. It is for the tests that compare the two readers and for finding which of them a difference comes from.
// Nothing saves it and no configuration names it.
bool exiftool_only_requested() {
  const char* reader = std::getenv("HSTREAM_FRAME_EXIF_READER");
  return reader && std::string(reader) == "exiftool";
}

// One frame's tags from its chapter's own metadata track: what ForFrame gives for ExifTool's read of the chapter,
// where the chapter is a GoPro's laid out as the native reader knows it. nullopt leaves the chapter to ExifTool:
// when the reader declines the file, and on every error status as well. A reader error says nothing of what
// ExifTool would give, and ExifTool's read of the same file is what tagged the frame before the reader existed:
// asking it keeps the tags where it can read what the reader could not, and its own failure, which calibration
// reports and survives, where it cannot. So no reader status fails the tagging by itself. The reader's
// InvalidArgument cannot arise: the writer has already refused a frame whose time is not one.
//
// A decline is the reader's answer and is in its timing record. An error is not an answer, and ExifTool's read of
// the whole chapter then costs seconds where the reader takes milliseconds, so stderr says it: one line, and one
// for the chapter, because Read asks no reader again for a chapter that went to ExifTool.
std::optional<frame_exif::Tags> read_frame_natively(const CalibrationFrameSource& source) {
  const auto range = frame_exif::ReadGoproRangeMetadata(source.video, source.seconds, source.seconds);
  if (!range.ok()) {
    // One insertion: this may be the read-ahead thread, and the line must not be split by another thread's.
    std::cerr << frame_exif::NativeReadFailureNotice(source.video, range.status()) << std::flush;
    return std::nullopt;
  }
  if (!range->has_value())
    return std::nullopt;
  return (*range)->ForFrame(source.seconds);
}

// A whole chapter's metadata, from ExifTool. It walks the chapter's telemetry from end to end: seconds for a
// chapter in the page cache, tens of seconds for one that is not.
absl::StatusOr<frame_exif::Metadata> read_chapter_metadata(
    const std::filesystem::path& video,
    const std::function<bool()>& cancelled) {
  const auto json = exiftool(frame_exif::ChapterReadArguments(video), cancelled);
  return json.ok() ? frame_exif::Parse(*json, frame_exif::ReadInsta360Clock(video).value_or(std::nullopt))
                   : absl::StatusOr<frame_exif::Metadata>(json.status());
}
} // namespace

CalibrationFrameExifWriter::CalibrationFrameExifWriter(std::function<bool()> is_cancelled)
    : is_cancelled_(std::move(is_cancelled)), exiftool_only_(exiftool_only_requested()) {}

CalibrationFrameExifWriter::~CalibrationFrameExifWriter() {
  abandoned_.store(true, std::memory_order_release);
  if (read_ahead_.valid())
    read_ahead_.wait();
}

bool CalibrationFrameExifWriter::Cancelled() {
  if (abandoned_.load(std::memory_order_acquire))
    return true;
  std::lock_guard<std::mutex> lock(cancellation_mutex_);
  return is_cancelled_ && is_cancelled_();
}

void CalibrationFrameExifWriter::Read(const std::vector<CalibrationFrameSource>& sources) {
  // The chapters ExifTool has to read: once one is among them, its other frames wait for that read.
  std::vector<std::filesystem::path> chapters;
  for (const auto& source : sources) {
    if (!in_a_chapter(source) || chapters_.count(source.video) || frames_.count(Frame(source.video, source.seconds)) ||
        std::find(chapters.begin(), chapters.end(), source.video) != chapters.end())
      continue;
    // After cancellation nothing is read: ReadChapters gives the chapter the cancelled status.
    std::optional<frame_exif::Tags> tags;
    if (!exiftool_only_ && !Cancelled())
      tags = read_frame_natively(source);
    if (tags)
      frames_.emplace(Frame(source.video, source.seconds), std::move(*tags));
    else
      chapters.push_back(source.video);
  }
  ReadChapters(chapters);
}

void CalibrationFrameExifWriter::ReadChapters(const std::vector<std::filesystem::path>& chapters) {
  two_at_a_time(
      chapters.size(),
      [&](size_t i) -> absl::StatusOr<frame_exif::Metadata> {
        // Nothing uses a read that begins after the operation was cancelled or
        // left: the chapters that remain get no ExifTool process.
        if (Cancelled())
          return absl::CancelledError("PNG EXIF extraction cancelled");
        hm::ScopedStepTimer timer("calibration", "frame-exif-read", chapters[i].filename().string());
        return read_chapter_metadata(chapters[i], [this] { return Cancelled(); });
      },
      [&](size_t i, absl::StatusOr<frame_exif::Metadata> metadata) {
        chapters_.emplace(chapters[i], std::move(metadata));
      });
}

void CalibrationFrameExifWriter::ReadAhead(const std::vector<CalibrationFrameSource>& sources) {
  if (read_ahead_.valid())
    read_ahead_.get();
  const bool unread = std::any_of(sources.begin(), sources.end(), [this](const CalibrationFrameSource& source) {
    return in_a_chapter(source) && !chapters_.count(source.video) &&
        !frames_.count(Frame(source.video, source.seconds));
  });
  if (!unread)
    return;
  try {
    read_ahead_ = std::async(std::launch::async, [this, sources] { Read(sources); });
  } catch (const std::system_error&) {
    // No thread to spare is not a metadata failure: the write reads these frames itself.
  }
}

std::vector<absl::Status> CalibrationFrameExifWriter::WriteAll(
    const std::vector<std::pair<std::filesystem::path, CalibrationFrameSource>>& frames) {
  std::vector<absl::Status> statuses(frames.size());
  std::vector<CalibrationFrameSource> sources;
  for (size_t i = 0; i < frames.size(); ++i) {
    const auto& source = frames[i].second;
    if (source.video.empty())
      continue; // Live/test inputs have no physical recording.
    if (!std::isfinite(source.seconds) || source.seconds < 0) {
      statuses[i] = absl::InvalidArgumentError("Invalid calibration frame source timestamp");
      continue;
    }
    sources.push_back(source);
  }
  // The join comes first: a read that is still running owns both maps, and what it reads is not read again.
  if (read_ahead_.valid())
    read_ahead_.get();
  Read(sources);

  std::vector<size_t> writes;
  std::vector<frame_exif::Tags> tags(frames.size());
  for (size_t i = 0; i < frames.size(); ++i) {
    const auto& source = frames[i].second;
    if (!statuses[i].ok() || source.video.empty())
      continue;
    if (const auto frame = frames_.find(Frame(source.video, source.seconds)); frame != frames_.end()) {
      tags[i] = frame->second;
    } else {
      const auto chapter = chapters_.find(source.video);
      if (chapter == chapters_.end()) {
        statuses[i] = absl::InternalError("Calibration frame metadata was not read");
        continue;
      }
      if (!chapter->second.ok()) {
        statuses[i] = chapter->second.status();
        continue;
      }
      tags[i] = frame_exif::ForFrame(*chapter->second, source.seconds);
    }
    if (!tags[i].empty())
      writes.push_back(i);
  }
  two_at_a_time(
      writes.size(),
      [&](size_t position) {
        const size_t i = writes[position];
        hm::ScopedStepTimer timer("calibration", "frame-exif-write", frames[i].first.filename().string());
        const auto written =
            exiftool(frame_exif::StillWriteArguments(tags[i], frames[i].first), [this] { return Cancelled(); });
        return written.ok() ? absl::OkStatus() : written.status();
      },
      [&](size_t position, absl::Status status) { statuses[writes[position]] = std::move(status); });
  return statuses;
}

absl::Status CalibrationFrameExifWriter::Write(const std::filesystem::path& png, const CalibrationFrameSource& source) {
  return WriteAll({{png, source}}).front();
}
} // namespace hm::stitching
