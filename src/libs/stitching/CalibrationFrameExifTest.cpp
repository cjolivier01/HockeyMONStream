#include "hstream/src/libs/stitching/CalibrationFrameExif.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <thread>

#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/stitching/GoproFrameMetadata.h"
#include "hstream/src/libs/stitching/TestCameraChapter.h"
#include "hstream/src/libs/stitching/TestGoproChapter.h"
#include "tools/cpp/runfiles/runfiles.h"
#include "yaml-cpp/yaml.h"

namespace {
bool expect(bool ok, const char* message) {
  if (!ok)
    std::cerr << message << '\n';
  return ok;
}
std::string read(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
// What a call prints on stdout, the writer's and the native reader's timing records, or on stderr, the writer's
// notices.
std::string printed_by(const std::function<void()>& call, int stream = STDOUT_FILENO) {
  std::FILE* capture = std::tmpfile();
  if (!capture)
    return "cannot capture the stream";
  const auto flush = [] {
    std::cout.flush();
    std::cerr.flush();
    std::fflush(stdout);
    std::fflush(stderr);
  };
  flush();
  const int saved = dup(stream);
  dup2(fileno(capture), stream);
  call();
  flush();
  dup2(saved, stream);
  close(saved);
  std::string records;
  std::rewind(capture);
  char buffer[4096];
  for (size_t got; (got = std::fread(buffer, 1, sizeof(buffer), capture)) > 0;)
    records.append(buffer, got);
  std::fclose(capture);
  (stream == STDOUT_FILENO ? std::cout : std::cerr) << records << std::flush;
  return records;
}
size_t count(const std::string& text, const std::string& what) {
  size_t found = 0;
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size()))
    ++found;
  return found;
}
const char kNativeRead[] = "step=frame-exif-native";
const char kExifToolRead[] = "step=frame-exif-read";
const char kNativeReadFailed[] = "could not be read from the chapter's own track";

// One PNG chunk: its length, its type and data, and the CRC-32 of those two.
std::string png_chunk(const std::string& type, const std::string& data) {
  const std::string body = type + data;
  uint32_t crc = 0xffffffffu;
  for (const unsigned char byte : body) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  std::string chunk;
  hm::stitching::test::append_be(chunk, data.size(), 4);
  chunk += body;
  hm::stitching::test::append_be(chunk, ~crc, 4);
  return chunk;
}
} // namespace

int main(int argc, char** argv) {
  using namespace hm::stitching;
  using namespace hm::stitching::frame_exif;
  using namespace hm::stitching::test;
  // Optional real-recording smoke check: test_binary [video png original_pts_seconds]...
  if (argc >= 4 && (argc - 1) % 3 == 0) {
    CalibrationFrameExifWriter writer;
    std::vector<std::pair<std::filesystem::path, CalibrationFrameSource>> frames;
    for (int i = 1; i < argc; i += 3)
      frames.push_back({argv[i + 1], {argv[i], std::stod(argv[i + 2])}});
    bool success = true;
    for (const auto& status : writer.WriteAll(frames)) {
      std::cout << status << '\n';
      success &= status.ok();
    }
    return success ? 0 : 1;
  }
  bool ok = true;
  const auto gopro = Parse(
      R"([{
    "GoPro:Main:Model": "HERO11 Black",
    "GoPro:Main:CameraSerialNumber": "camera-one",
    "GoPro:Main:WhiteBalance": "AUTO",
    "GoPro:Main:Sharpness": "MED",
    "GoPro:Main:ExposureCompensation": -0.5,
    "GoPro:Main:FirmwareVersion": "H22.01.02.30",
    "QuickTime:Main:CreateDate": "2026:09:04 23:59:59",
    "Track4:Doc1:SampleTime": 0,
    "Track4:Doc1:SampleDuration": 1,
    "Track4:Doc1:ExposureTimes": "0.01 0.02 0.03 0.04",
    "Track4:Doc1:ISOSpeeds": "100 200 400 800",
    "Track4:Doc1:GPSLatitude": -33.5,
    "Track4:Doc1:GPSLongitude": -70.25,
    "Track4:Doc1:GPSAltitude": -2.5,
    "Track4:Doc1:GPSMeasureMode": 3,
    "Track4:Doc1:GPSSpeed": 36,
    "Track4:Doc1:GPSTrack": 123.5,
    "Track4:Doc1:GPSTrackRef": "M",
    "Track4:Doc2:SampleTime": 1,
    "Track4:Doc2:SampleDuration": 1,
    "Track4:Doc2:ExposureTimes": "0.005 0.006",
    "Track4:Doc2:ISOSpeeds": "1600 3200"
  }])",
      std::nullopt);
  ok &= expect(gopro.ok(), "GoPro JSON must parse");
  if (gopro.ok()) {
    auto tags = ForFrame(*gopro, 0.75);
    ok &= expect(tags["ExposureTime"] == "0.04" && tags["ISO"] == "800", "Must choose the frame's in-packet values");
    ok &= expect(
        tags["Make"] == "GoPro" && tags["SerialNumber"] == "camera-one" && tags["Software"] == "H22.01.02.30",
        "Must map camera identity and firmware");
    ok &= expect(
        tags["Sharpness"] == "0" && tags["WhiteBalance"] == "0" && tags["ExposureCompensation"] == "-0.5",
        "Must translate vendor enums and signed exposure bias");
    ok &= expect(
        tags["GPSLatitudeRef"] == "S" && tags["GPSLongitudeRef"] == "W" && tags["GPSAltitudeRef"] == "1" &&
            tags["GPSSpeedRef"] == "K",
        "GPS signs and units must survive");
    ok &= expect(
        tags["GPSTrack"] == "123.5" && tags["GPSTrackRef"] == "M",
        "GPS course must preserve an explicit magnetic reference");
    tags = ForFrame(*gopro, 1);
    ok &= expect(
        tags["ExposureTime"] == "0.005" && tags["ISO"] == "1600" && !tags.count("GPSLatitude") &&
            !tags.count("GPSTrack"),
        "Sample boundaries must not retain stale exposure or GPS");
    ok &= expect(
        tags["DateTimeOriginal"] == "2026:09:05 00:00:00" && tags["OffsetTimeOriginal"] == "+00:00",
        "Capture time must include chapter PTS across day boundaries");
    tags = ForFrame(*gopro, 2.25);
    ok &= expect(!tags.count("ISO") && tags["SubSecTimeOriginal"] == "250000", "Do not extrapolate stale telemetry");
    ok &= expect(
        ForFrame(*gopro, -1).empty() && ForFrame(*gopro, std::numeric_limits<double>::quiet_NaN()).empty(),
        "Invalid timestamps must not select metadata");
  }
  for (int count : {30, 60}) {
    Metadata rational;
    rational.camera["Make"] = "GoPro";
    Tags arrays;
    for (int i = 0; i < count; ++i) {
      arrays["ISOSpeeds"] += std::to_string((i + 1) * 100) + " ";
      arrays["ExposureTimes"] += std::to_string((i + 1) * 0.0001) + " ";
    }
    for (double start : {0.0, 13 * 1.001}) {
      rational.samples = {{start, 1.001, arrays}};
      for (int i = 0; i < count; ++i) {
        const double pts = std::floor((start + 1.001 * i / count) * 1e9) / 1e9;
        const auto tags = ForFrame(rational, pts);
        ok &= expect(
            tags.at("ISO") == std::to_string((i + 1) * 100) &&
                std::abs(std::stod(tags.at("ExposureTime")) - (i + 1) * 0.0001) < 1e-10,
            "Nanosecond-rounded 29.97/59.94 fps PTS must select the matching exposure and ISO");
        if (i > 0)
          ok &= expect(
              ForFrame(rational, pts - 2e-6).at("ISO") == std::to_string(i * 100),
              "Times outside the rounding tolerance must still select the earlier sample");
      }
    }
  }
  const auto gps = Parse(
      R"([{
    "GoPro:Main:Model": "HERO13 Black",
    "Track4:Doc1:SampleTime": 0, "Track4:Doc1:SampleDuration": 1,
    "Track4:Doc1:GPSLatitude": 40, "Track4:Doc1:GPSLongitude": 50,
    "Track4:Doc1:GPSMeasureMode": 3,
    "Track4:Doc1-1:GPSLatitude": 41, "Track4:Doc1-1:GPSLongitude": 51,
    "Track4:Doc1-2:GPSLatitude": 42, "Track4:Doc1-2:GPSLongitude": 52
  }])",
      std::nullopt);
  ok &= expect(
      gps.ok() && ForFrame(*gps, 0.5).at("GPSLatitude") == "41" && ForFrame(*gps, 0.9).at("GPSLongitude") == "52",
      "GPS must use the fix for this part of the packet");
  const std::string insta_json = R"([{
    "Insta360:Main:Model": "Insta360 Ace Pro 2",
    "Insta360:Main:SerialNumber": "camera-two",
    "Track1:Main:VideoFrameRate": 25,
    "Insta360:Doc1:TimeCode": 985000,
    "Insta360:Doc2:TimeCode": 985040,
    "Insta360:Doc2:ExposureTime": 0.004,
    "Insta360:Doc3:TimeCode": 985080,
    "Insta360:Doc3:ExposureTime": 0.008
  }])";
  const auto insta = Parse(insta_json, Insta360Clock{985000, 0.001});
  ok &= expect(insta.ok(), "Insta360 metadata must parse");
  if (insta.ok()) {
    auto tags = ForFrame(*insta, 0.085);
    ok &= expect(
        tags["Make"] == "Insta360" && tags["SerialNumber"] == "camera-two" && tags["ExposureTime"] == "0.008",
        "Must align Insta360's raw clock to physical frame PTS");
  }
  const auto no_clock = Parse(insta_json, std::nullopt);
  ok &= expect(
      no_clock.ok() && !ForFrame(*no_clock, 0.085).count("ExposureTime"),
      "Must not guess the origin or units of an undocumented clock");
  const auto utc_gps = [](const std::string& created, const std::string& first = "2026:09:04 12:00:00.5Z") {
    return Parse(
        R"([{"Insta360:Main:Model":"Insta360 Ace Pro 2", "QuickTime:Main:CreateDate":")" + created +
            R"(", "Insta360:Doc1:GPSDateTime":")" + first + R"(",
        "Insta360:Doc1:GPSLatitude":40, "Insta360:Doc1:GPSLongitude":-70,
        "Insta360:Doc2:GPSDateTime":"2026:09:04 12:00:00.75Z",
        "Insta360:Doc2:GPSLatitude":41, "Insta360:Doc2:GPSLongitude":-71,
        "Insta360:Doc3:GPSDateTime":"2026:09:04 12:00:03.5Z",
        "Insta360:Doc3:GPSLatitude":42, "Insta360:Doc3:GPSLongitude":-72}])",
        std::nullopt);
  };
  const auto insta_gps = utc_gps("2026:09:04 12:00:00");
  ok &= expect(insta_gps.ok(), "Insta360 UTC GPS must parse without an exposure clock");
  if (insta_gps.ok()) {
    ok &= expect(!ForFrame(*insta_gps, 0.49).count("GPSLatitude"), "Do not use a future GPS fix");
    ok &= expect(
        ForFrame(*insta_gps, 0.5).at("GPSLatitude") == "40" && ForFrame(*insta_gps, 0.75).at("GPSLatitude") == "41" &&
            ForFrame(*insta_gps, 3.5).at("GPSLongitude") == "72",
        "UTC GPS fixes must align to chapter PTS, ending at the next fix");
    ok &= expect(
        !ForFrame(*insta_gps, 1.75).count("GPSLatitude") && !ForFrame(*insta_gps, 4.5).count("GPSLatitude"),
        "UTC GPS fixes must expire after one second, including gaps and the final fix");
  }
  for (const char* invalid :
       {"", "0000:00:00 00:00:00", "2026:02:30 12:00:00", "2026:09:04 12:00:00+02:00", "2026:09:04 12:00:00junk"}) {
    const auto missing_origin = utc_gps(invalid);
    ok &= expect(
        missing_origin.ok() && !ForFrame(*missing_origin, 0.5).count("GPSLatitude") &&
            !ForFrame(*missing_origin, 0.5).count("DateTimeOriginal"),
        "Missing, invalid or non-UTC chapter origins must not produce timed GPS or capture time");
  }
  for (const char* invalid :
       {"2026:09:04 12:00:00.5", "2026:09:04 12:00:00.Z", "2026:02:30 12:00:00.5Z", "2026:09:04 12:00:00.5+02:00"}) {
    const auto invalid_fix = utc_gps("2026:09:04 12:00:00", invalid);
    ok &= expect(
        invalid_fix.ok() && !ForFrame(*invalid_fix, 0.5).count("GPSLatitude"),
        "Invalid or unzoned GPS timestamps must be skipped");
  }
  const auto fractional_origin = utc_gps("2026:09:04 12:00:00.25Z");
  ok &= expect(
      fractional_origin.ok() && ForFrame(*fractional_origin, 0.25).at("GPSLatitude") == "40" &&
          ForFrame(*fractional_origin, 0.25).at("SubSecTimeOriginal") == "500000",
      "GPS selection and capture time must agree for fractional UTC origins");
  ok &= expect(!Parse("[broken", std::nullopt).ok(), "Malformed metadata must be rejected");
  const auto ordinary = Parse(R"([{"QuickTime:Main:Model":"Other camera"}])", std::nullopt);
  ok &= expect(ordinary.ok() && ForFrame(*ordinary, 0).empty(), "Ordinary videos must remain untouched");

  // Tiny Insta360 trailer with protobuf fields 24 (first-frame timestamp),
  // 62 (raw clock units) and an unknown length-delimited field to skip.
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / ("hstream-insta-clock-" + std::to_string(getpid()) + ".mp4");
  const auto& proto = kInsta360ClockFields;
  std::string bytes(reinterpret_cast<const char*>(proto), sizeof(proto));
  bytes.append("\1\1", 2);
  bytes.append({char(sizeof(proto)), 0, 0, 0});
  const size_t footer = bytes.size();
  bytes.resize(footer + 72, 0);
  bytes[footer + 32] = static_cast<char>(bytes.size());
  bytes.replace(footer + 40, 32, "8db42d694ccc418790edff439fe026bf");
  std::ofstream(path, std::ios::binary).write(bytes.data(), bytes.size());
  auto clock = ReadInsta360Clock(path);
  ok &= expect(
      clock.ok() && clock->has_value() && (**clock).origin == 1000 && (**clock).scale == 0.001,
      "Must read Insta360 clock origin and units from its bounded trailer");
  // The same trailer inside an inst atom followed by another MP4 box.
  const std::string enclosed =
      atom("ftyp", std::string("mp42\0\0\0\0mp42isom", 16)) + atom("inst", bytes) + atom("free", std::string(100, ' '));
  std::ofstream(path, std::ios::binary).write(enclosed.data(), enclosed.size());
  clock = ReadInsta360Clock(path);
  ok &= expect(
      clock.ok() && clock->has_value() && (**clock).origin == 1000,
      "Must find an inst atom even when it is not the last MP4 box");
  bytes[sizeof(proto) + 2] = static_cast<char>(255);
  std::ofstream(path, std::ios::binary).write(bytes.data(), bytes.size());
  ok &= expect(!ReadInsta360Clock(path).ok(), "Invalid trailer record lengths must be rejected");
  std::string cycle;
  append_le(cycle, 1, 2); // Directory points to itself as the requested metadata record.
  append_le(cycle, 10, 4);
  append_le(cycle, 0, 4);
  append_le(cycle, 0, 2);
  append_le(cycle, 10, 4);
  cycle.resize(cycle.size() + 32);
  append_le(cycle, cycle.size() + 40, 4);
  append_le(cycle, 1, 4);
  cycle += "8db42d694ccc418790edff439fe026bf";
  std::ofstream(path, std::ios::binary).write(cycle.data(), cycle.size());
  const auto cyclic_record = ReadInsta360Record(path, 1, 1024);
  ok &= expect(!cyclic_record.ok() && cyclic_record.status().message() == "Insta360 directory cycle",
               "Reject repeated directory offsets before exhausting the record budget");
  // Exercise the actual pinned runtime, including EXIF tag names and a PNG
  // eXIf chunk. No camera footage, GPU, ffmpeg or separately installed ExifTool needed.
  const auto perl = hm::findExecutable("perl", {"PATH"});
  if (!perl) {
    std::cerr << "PNG integration test requires perl on PATH\n";
    ok = false;
  } else {
    const auto command = [](const std::vector<std::string>& args, std::string* output) {
      return hm::run_command(args, "", {{"LC_ALL", "C"}}, [&](const std::string& error, const std::string& line) {
        if (output && !line.empty())
          *output += line + "\n";
        if (!error.empty())
          std::cerr << error << "\n";
      });
    };
    ok &= expect(write_camera_chapter(path), "Must create a tiny MP4 fixture");
    const unsigned char png_bytes[] = {
        137, 80, 78, 71, 13, 10, 26,  10,  0,   0,   0,   13, 73, 72, 68, 82, 0,  0,  0,   1,   0,  0,   0,
        1,   8,  2,  0,  0,  0,  144, 119, 83,  222, 0,   0,  0,  12, 73, 68, 65, 84, 120, 156, 99, 104, 112,
        248, 15, 0,  3,  3,  1,  192, 254, 135, 91,  228, 0,  0,  0,  0,  73, 69, 78, 68,  174, 66, 96,  130};
    const auto png = path.parent_path() / ("-calibration image " + std::to_string(getpid()) + ".png");
    std::ofstream(png, std::ios::binary).write(reinterpret_cast<const char*>(png_bytes), sizeof(png_bytes));
    CalibrationFrameExifWriter writer;
    const auto status = writer.Write(png, {path, 0.05});
    ok &= expect(status.ok(), "Pinned ExifTool must annotate the PNG");
    if (!status.ok())
      std::cerr << status << "\n";
    const auto annotated = read(png);
    ok &= expect(
        annotated.find("eXIf") != std::string::npos &&
            annotated.find(std::string(reinterpret_cast<const char*>(png_bytes + 33), 24)) != std::string::npos,
        "PNG must contain native EXIF and preserve the exact IDAT chunk");
    std::string error;
    const std::unique_ptr<bazel::tools::cpp::runfiles::Runfiles> runfiles(
        bazel::tools::cpp::runfiles::Runfiles::Create(argv[0], &error));
    if (!runfiles) {
      std::cerr << error << "\n";
      ok = false;
    } else {
      std::string json;
      ok &= expect(
          command(
              {*perl,
               runfiles->Rlocation("exiftool/exiftool"),
               "-config",
               "",
               "-j",
               "-G1",
               "-n",
               "-EXIF:all",
               "--",
               png.string()},
              &json) == 0,
          "PNG EXIF must be independently readable");
      try {
        const auto tags = YAML::Load(json)[0];
        ok &= expect(
            tags["IFD0:Make"].as<std::string>() == "Insta360" &&
                tags["ExifIFD:SerialNumber"].as<std::string>() == "serial-test" &&
                std::abs(tags["ExifIFD:ExposureTime"].as<double>() - 0.01) < 1e-8,
            "Written EXIF must contain camera serial and the selected frame exposure");
        ok &= expect(
            tags["GPS:GPSLatitude"].as<double>() == 40 && tags["GPS:GPSLongitude"].as<double>() == 70 &&
                tags["GPS:GPSLongitudeRef"].as<std::string>() == "W" && tags["GPS:GPSSpeed"].as<double>() == 36 &&
                tags["GPS:GPSTrack"].as<double>() == 180 && tags["GPS:GPSTrackRef"].as<std::string>() == "T" &&
                tags["GPS:GPSAltitudeRef"].as<int>() == 1 &&
                tags["GPS:GPSDateStamp"].as<std::string>() == "2026:09:04" &&
                tags["GPS:GPSTimeStamp"].as<std::string>() == "12:00:00.025",
            "Written EXIF must recover the UTC GPS record with fractional timestamp, signs, speed units and course");
      } catch (const YAML::Exception& e) {
        std::cerr << e.what() << "\n";
        ok = false;
      }
    }
    // All sampled frames from a chapter reuse one metadata read.
    const auto second_video = path.parent_path() / ("second-camera-" + std::to_string(getpid()) + ".mp4");
    const auto batch_left = path.parent_path() / ("batch-left-" + std::to_string(getpid()) + ".png");
    const auto batch_right = path.parent_path() / ("batch-right-" + std::to_string(getpid()) + ".png");
    std::filesystem::copy_file(path, second_video, std::filesystem::copy_options::overwrite_existing);
    std::ofstream(batch_left, std::ios::binary).write(reinterpret_cast<const char*>(png_bytes), sizeof(png_bytes));
    std::ofstream(batch_right, std::ios::binary).write(reinterpret_cast<const char*>(png_bytes), sizeof(png_bytes));
    CalibrationFrameExifWriter batch_writer;
    const auto batch_statuses =
        batch_writer.WriteAll({{batch_left, {path, 0.05}}, {batch_right, {second_video, 0.05}}});
    ok &= expect(
        batch_statuses.size() == 2 && batch_statuses[0].ok() && batch_statuses[1].ok() &&
            read(batch_left).find("eXIf") != std::string::npos && read(batch_right).find("eXIf") != std::string::npos,
        "Batched independent camera frames must both receive EXIF");
    // A read started ahead of the stills is the one their write uses. The
    // write for a missing chapter only waits for it here: the chapter read
    // ahead is gone before anything is written from it.
    const auto ahead_png = path.parent_path() / ("ahead-" + std::to_string(getpid()) + ".png");
    std::ofstream(ahead_png, std::ios::binary).write(reinterpret_cast<const char*>(png_bytes), sizeof(png_bytes));
    {
      CalibrationFrameExifWriter ahead;
      ahead.ReadAhead({{second_video, 0.05}});
      const bool missing_failed = !ahead.Write(ahead_png, {path.parent_path() / "no-such-chapter.mp4", 0.05}).ok();
      std::filesystem::remove(second_video);
      ok &= expect(
          missing_failed && ahead.Write(ahead_png, {second_video, 0.05}).ok() &&
              read(ahead_png).find("eXIf") != std::string::npos,
          "A write must use the metadata that was read ahead of it");
    }
    // A write of a chapter that is being read ahead waits for that read: the
    // chapter is read once, however long the read takes.
    {
      bool written = false;
      const std::string records = printed_by([&] {
        CalibrationFrameExifWriter once;
        once.ReadAhead({{path, 0.05}});
        written = once.Write(ahead_png, {path, 0.05}).ok();
      });
      ok &= expect(
          written && count(records, kExifToolRead) == 1,
          "A chapter that is being read ahead must not be read again by the write that needs it");
    }
    // A GoPro chapter gives each frame's tags itself, without ExifTool's read of
    // the chapter. HSTREAM_FRAME_EXIF_READER=exiftool asks for that read, and
    // the still must come out the same byte for byte.
    const auto gopro_chapter = path.parent_path() / ("gopro-chapter-" + std::to_string(getpid()) + ".MP4");
    const auto native_png = path.parent_path() / ("native-" + std::to_string(getpid()) + ".png");
    const auto exiftool_png = path.parent_path() / ("exiftool-" + std::to_string(getpid()) + ".png");
    ok &= expect(gopro::write_chapter(gopro_chapter), "Must create a GoPro chapter fixture");
    for (const auto& still : {native_png, exiftool_png})
      std::ofstream(still, std::ios::binary).write(reinterpret_cast<const char*>(png_bytes), sizeof(png_bytes));
    {
      bool written = false;
      const std::string native = printed_by([&] {
        CalibrationFrameExifWriter writer;
        written = writer.Write(native_png, {gopro_chapter, 1.5}).ok();
      });
      ok &= expect(
          written && count(native, kNativeRead) == 1 && count(native, kExifToolRead) == 0,
          "A frame of a GoPro chapter must be read from the chapter, without ExifTool's read");
      ::setenv("HSTREAM_FRAME_EXIF_READER", "exiftool", 1);
      const std::string fallback = printed_by([&] {
        CalibrationFrameExifWriter writer;
        written = writer.Write(exiftool_png, {gopro_chapter, 1.5}).ok();
      });
      ::unsetenv("HSTREAM_FRAME_EXIF_READER");
      ok &= expect(
          written && count(fallback, kNativeRead) == 0 && count(fallback, kExifToolRead) == 1,
          "HSTREAM_FRAME_EXIF_READER=exiftool must leave a GoPro chapter to ExifTool");
      const std::string tagged = read(native_png);
      ok &= expect(
          tagged.find("eXIf") != std::string::npos && tagged.find("GoPro") != std::string::npos &&
              tagged.find("MISSION 1 PRO") != std::string::npos && tagged == read(exiftool_png),
          "Both readers must give a still the same bytes");
    }
    {
      // Frames read ahead are not read again, and what was read for one frame
      // answers for no other: a frame that was not read ahead is read when its
      // still is tagged.
      bool written = false;
      const std::string records = printed_by([&] {
        CalibrationFrameExifWriter ahead;
        ahead.ReadAhead({{gopro_chapter, 0.5}, {gopro_chapter, 1.5}});
        written = ahead.Write(native_png, {gopro_chapter, 1.5}).ok() &&
            ahead.Write(exiftool_png, {gopro_chapter, 2.5}).ok() && ahead.Write(native_png, {gopro_chapter, 2.5}).ok();
      });
      ok &= expect(
          written && count(records, kNativeRead) == 3 && count(records, kExifToolRead) == 0,
          "Each frame of a GoPro chapter must be read once, ahead of its still or with it");
      ok &= expect(
          read(native_png) == read(exiftool_png) && read(native_png).find("2026:01:02 03:04:07") != std::string::npos,
          "A still must carry the tags of its own frame, not of a frame read earlier");
    }
    {
      // A chapter the native reader declines goes to ExifTool, whole and once:
      // its later frames ask neither reader again. A GoPro frame in the same
      // write is still read from its chapter.
      bool written = false;
      const std::string records = printed_by([&] {
        CalibrationFrameExifWriter mixed;
        const auto statuses = mixed.WriteAll({{native_png, {gopro_chapter, 0.5}}, {exiftool_png, {path, 0.05}}});
        written = statuses[0].ok() && statuses[1].ok() && mixed.Write(exiftool_png, {path, 0.01}).ok();
      });
      ok &= expect(
          written && count(records, kNativeRead) == 2 && count(records, "left to ExifTool: ") == 1 &&
              count(records, kExifToolRead) == 1,
          "A chapter the native reader declines must be read by ExifTool, once");
      ok &= expect(
          read(native_png).find("GoPro") != std::string::npos &&
              read(exiftool_png).find("Insta360") != std::string::npos,
          "Each still must be tagged from its own chapter");
    }
    {
      // The writer passes -fast: ExifTool then copies each chunk of the PNG as it reads it and does not check
      // the chunk's CRC, which took five seconds for an 8K still. The file has to be the one ExifTool writes
      // without the option. A still is a header, a run of IDAT chunks and the end chunk as OpenCV writes it,
      // and has four chunks that describe the picture ahead of the image data as FFmpeg writes it. Both are
      // rewritten here, with the image data in three IDAT chunks.
      const std::string single(reinterpret_cast<const char*>(png_bytes), sizeof(png_bytes));
      const std::string image_data = single.substr(41, 12);
      ok &=
          expect(png_chunk("IDAT", image_data) == single.substr(33, 24), "The test must build a chunk as a PNG has it");
      std::string image_chunks;
      for (size_t at = 0; at < image_data.size(); at += 4)
        image_chunks += png_chunk("IDAT", image_data.substr(at, 4));
      std::string pixel_size, chromaticities, gamma;
      append_be(pixel_size, 3780, 4);
      append_be(pixel_size, 3780, 4);
      pixel_size += '\1';
      for (const uint32_t value : {31270u, 32900u, 64000u, 33000u, 30000u, 60000u, 15000u, 6000u})
        append_be(chromaticities, value, 4);
      append_be(gamma, 45455, 4);
      const std::string described = png_chunk("pHYs", pixel_size) + png_chunk("cICP", std::string("\1\15\0\1", 4)) +
          png_chunk("cHRM", chromaticities) + png_chunk("gAMA", gamma);
      const auto fast_png = path.parent_path() / ("fast-" + std::to_string(getpid()) + ".png");
      const auto full_png = path.parent_path() / ("full-" + std::to_string(getpid()) + ".png");
      const auto range = ReadGoproRangeMetadata(gopro_chapter, 1.5, 1.5);
      const auto tags = range.ok() && range->has_value() ? (*range)->ForFrame(1.5) : std::optional<Tags>();
      ok &= expect(tags.has_value() && !tags->empty(), "The GoPro chapter fixture must give the frame's tags");
      if (tags && runfiles) {
        std::vector<std::string> full{*perl, runfiles->Rlocation("exiftool/exiftool"), "-config", ""};
        size_t fast_options = 0;
        for (const std::string& argument : StillWriteArguments(*tags, full_png)) {
          if (argument == "-fast")
            ++fast_options;
          else
            full.push_back(argument);
        }
        ok &= expect(fast_options == 1, "The writer must pass -fast once");
        CalibrationFrameExifWriter fast_writer;
        for (const std::string& ahead_of_image : {std::string(), described}) {
          const std::string still = single.substr(0, 33) + ahead_of_image + image_chunks + single.substr(57);
          for (const auto& file : {fast_png, full_png})
            std::ofstream(file, std::ios::binary).write(still.data(), still.size());
          ok &= expect(
              fast_writer.Write(fast_png, {gopro_chapter, 1.5}).ok() && command(full, nullptr) == 0,
              "Both rewrites of the PNG must succeed");
          const std::string fast = read(fast_png);
          ok &= expect(
              count(fast, "IDAT") == 3 && count(fast, "eXIf") == 1 && fast.size() > still.size() &&
                  (ahead_of_image.empty() || fast.find(ahead_of_image) != std::string::npos) && fast == read(full_png),
              "The PNG ExifTool writes with -fast must be, byte for byte, the one it writes without");
        }
      }
      std::filesystem::remove(fast_png);
      std::filesystem::remove(full_png);
    }
    {
      // A chapter the native reader cannot read is not one it declines. ExifTool's read of the whole chapter
      // then costs seconds, so the writer says why on stderr: once for a chapter, however many of its frames
      // are tagged and whether they are read ahead or with their stills. A chapter the reader declines says
      // nothing there, nor does one the environment leaves to ExifTool.
      const auto missing = path.parent_path() / ("missing-chapter-" + std::to_string(getpid()) + ".MP4");
      const auto other = path.parent_path() / ("absent-chapter-" + std::to_string(getpid()) + ".MP4");
      const auto notice = [](const std::filesystem::path& chapter) {
        return NativeReadFailureNotice(chapter, ReadGoproRangeMetadata(chapter, 0.5, 0.5).status());
      };
      const std::string missing_notice = notice(missing), other_notice = notice(other);
      ok &= expect(
          missing_notice.find(missing.filename().string()) != std::string::npos &&
              missing_notice.find("No such file or directory") != std::string::npos &&
              count(missing_notice, "\n") == 1 && missing_notice.back() == '\n' && other_notice != missing_notice,
          "The notice must be one line that names the chapter and gives the reader's reason");
      const std::string notices = printed_by(
          [&] {
            CalibrationFrameExifWriter writer;
            writer.ReadAhead({{missing, 0.5}, {missing, 1.5}});
            // ExifTool cannot read the two missing chapters either: their statuses are not what this looks at.
            (void)writer.WriteAll(
                {{native_png, {missing, 0.5}},
                 {exiftool_png, {missing, 1.5}},
                 {native_png, {other, 0.5}},
                 {exiftool_png, {path, 0.05}},
                 {native_png, {gopro_chapter, 0.5}}});
            (void)writer.Write(native_png, {missing, 2.5});
            (void)writer.Write(native_png, {other, 1.5});
          },
          STDERR_FILENO);
      ok &= expect(
          count(notices, missing_notice) == 1 && count(notices, other_notice) == 1 &&
              count(notices, kNativeReadFailed) == 2,
          "A chapter the native reader cannot read must be reported once, and a declined chapter not at all");
      ::setenv("HSTREAM_FRAME_EXIF_READER", "exiftool", 1);
      const std::string unasked = printed_by(
          [&] {
            CalibrationFrameExifWriter writer;
            (void)writer.Write(native_png, {missing, 0.5});
          },
          STDERR_FILENO);
      ::unsetenv("HSTREAM_FRAME_EXIF_READER");
      ok &= expect(
          count(unasked, kNativeReadFailed) == 0,
          "A chapter the native reader was not asked for must not be reported as one it could not read");
    }
    std::filesystem::remove(gopro_chapter);
    std::filesystem::remove(native_png);
    std::filesystem::remove(exiftool_png);
    // ExifTool blocks opening a FIFO: a chapter whose metadata never arrives.
    // The native reader does not wait for one: it takes regular files only.
    const auto blocked_chapter = path.parent_path() / ("blocked-chapter-" + std::to_string(getpid()) + ".mp4");
    ok &= expect(::mkfifo(blocked_chapter.c_str(), 0600) == 0, "Must create a FIFO fixture");
    {
      std::atomic<bool> stop{false};
      CalibrationFrameExifWriter blocked([&stop] { return stop.load(); });
      blocked.ReadAhead({{blocked_chapter, 0.0}});
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      stop = true;
      const auto began = std::chrono::steady_clock::now();
      ok &= expect(
          absl::IsCancelled(blocked.Write(ahead_png, {blocked_chapter, 0.0})) &&
              std::chrono::steady_clock::now() - began < std::chrono::seconds(10),
          "Cancellation must stop a metadata read that was started ahead");
    }
    {
      const auto began = std::chrono::steady_clock::now();
      {
        CalibrationFrameExifWriter abandoned;
        abandoned.ReadAhead({{blocked_chapter, 0.0}});
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
      }
      ok &= expect(
          std::chrono::steady_clock::now() - began < std::chrono::seconds(10),
          "Dropping the writer must stop its metadata read instead of waiting it out");
    }
    std::filesystem::remove(blocked_chapter);
    std::filesystem::remove(ahead_png);
    std::filesystem::remove(batch_left);
    std::filesystem::remove(batch_right);
    std::filesystem::remove(path);
    ok &= expect(writer.Write(png, {path, 0.01}).ok(), "Further frame writes must use the chapter metadata cache");
    const auto preserved = read(png);
    CalibrationFrameExifWriter missing_source;
    ok &= expect(
        !missing_source.Write(png, {path, 0.01}).ok() && read(png) == preserved,
        "Unavailable source metadata must preserve the already saved PNG");
    CalibrationFrameExifWriter cancelled([] { return true; });
    ok &= expect(absl::IsCancelled(cancelled.Write(png, {path, 0.01})), "Cancellation must remain observable");
    std::filesystem::remove(png);
  }
  std::filesystem::remove(path);
  return ok ? 0 : 1;
}
