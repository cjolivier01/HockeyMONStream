#include "hstream/src/libs/stitching/GoproFrameMetadata.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/stitching/GoproFrameDocument.h"
#include "tools/cpp/runfiles/runfiles.h"

extern char** environ;

// Unit test without arguments: synthetic recordings built here, compared with the pinned ExifTool.
//
//   gopro_frame_metadata_test --compare VIDEO [--reference CACHE.json] [--full [--probes N]] SECONDS...
//       For each time, prints the tags from the native reader and from ExifTool and exits 1 on any difference
//       (3 when the reader leaves the file to ExifTool). --full also compares every sample of the chapter, then
//       reads N frames (20000 unless given, 0 for all) at packet and GPS fix edges one at a time, and then ranges
//       of several lengths. CACHE.json keeps ExifTool's output between runs; it is created when missing.
//   gopro_frame_metadata_test --time VIDEO SECONDS [REPEATS] [--evict]
//       Times the native reader; --evict first asks the kernel to drop the file's cached pages.
//   gopro_frame_metadata_test --random COUNT [SEED]
//       Compares COUNT randomly filled synthetic recordings with ExifTool.
//   gopro_frame_metadata_test --damaged COUNT [SEED]
//       Damages COUNT synthetic recordings at one place each and compares those the reader still takes.
//   --random and --damaged exit 1 on a difference and 4 when ExifTool stopped on a recording the reader took.
//
// HSTREAM_TEST_EXIFTOOL names the ExifTool script when the binary runs without its runfiles.
// HSTREAM_TEST_TIMING_RECORDS=1 keeps the reader's timing records, which say why a recording was declined.

namespace {
using namespace hm::stitching::frame_exif;

// ---- bytes -----------------------------------------------------------------------------------------------------

std::string be(uint64_t value, size_t width) {
  std::string bytes;
  for (size_t i = 0; i < width; ++i)
    bytes += static_cast<char>(value >> (8 * (width - 1 - i)));
  return bytes;
}
uint32_t be32(const std::string& bytes, size_t at) {
  uint32_t value = 0;
  for (size_t i = 0; i < 4; ++i)
    value = (value << 8) | static_cast<unsigned char>(bytes.at(at + i));
  return value;
}
std::string hex(const std::string& digits) {
  std::string bytes;
  for (size_t i = 0; i + 1 < digits.size(); i += 2)
    bytes += static_cast<char>(std::stoi(digits.substr(i, 2), nullptr, 16));
  return bytes;
}
std::string atom(const std::string& type, const std::string& payload) {
  return be(payload.size() + 8, 4) + type + payload;
}
std::string wide_atom(const std::string& type, const std::string& payload) {
  return be(1, 4) + type + be(payload.size() + 16, 8) + payload;
}

// One GPMF record: key, type, sample size, repeat, payload padded to four bytes.
std::string klv(const std::string& key, char type, unsigned width, unsigned count, std::string payload) {
  payload.resize((payload.size() + 3) & ~size_t(3));
  return key + type + be(width, 1) + be(count, 2) + payload;
}
std::string klv(const std::string& key, char type, unsigned width, const std::string& payload) {
  return klv(key, type, width, static_cast<unsigned>(payload.size() / width), payload);
}
std::string nest(const std::string& key, const std::string& records) {
  return records.size() <= 65535 ? klv(key, '\0', 1, static_cast<unsigned>(records.size()), records)
                                 : klv(key, '\0', 4, static_cast<unsigned>(records.size() / 4), records);
}
std::string floats(const std::vector<float>& values) {
  std::string bytes;
  for (const float value : values) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    bytes += be(bits, 4);
  }
  return bytes;
}
template <typename Values>
std::string integers(const Values& values, size_t width) {
  std::string bytes;
  for (const auto value : values)
    bytes += be(static_cast<uint64_t>(static_cast<int64_t>(value)), width);
  return bytes;
}

// ---- GPMF streams as the cameras write them --------------------------------------------------------------------

std::string stream(const std::string& name, const std::string& records) {
  return nest(
      "STRM",
      klv("STMP", 'J', 8, be(1049526, 8)) + klv("TSMP", 'L', 4, be(60, 4)) +
          klv("STNM", 'c', static_cast<unsigned>(name.size()), 1, name) + records);
}
std::string exposure_stream(const std::vector<float>& seconds) {
  return stream("Exposure time (shutter speed)", klv("SIUN", 'c', 1, 1, "s") + klv("SHUT", 'f', 4, floats(seconds)));
}
std::string iso_stream(const std::vector<uint16_t>& values) {
  return stream("Sensor ISO", klv("ISOE", 'S', 2, integers(values, 2)));
}

struct Fix {
  int32_t latitude, longitude, altitude, speed, speed3d, days, milliseconds;
  uint16_t dop, fix;
};
const std::vector<int32_t> kScale9{10000000, 10000000, 1000, 1000, 100, 1, 1000, 100, 1};
const std::vector<int32_t> kScale5{10000000, 10000000, 1000, 1000, 100};

std::string gps9_stream(const std::vector<Fix>& fixes, const std::vector<int32_t>& scale = kScale9) {
  std::string rows;
  for (const auto& fix : fixes)
    rows += integers(
                std::vector<int32_t>{
                    fix.latitude, fix.longitude, fix.altitude, fix.speed, fix.speed3d, fix.days, fix.milliseconds},
                4) +
        integers(std::vector<uint16_t>{fix.dop, fix.fix}, 2);
  return stream(
      "GPS (Lat., Long., Alt., 2D, 3D, days, secs, DOP, fix)",
      klv("UNIT", 'c', 3, 9, std::string("degdegm\0\0m/sm/s\0\0\0s\0\0\0\0\0\0\0\0", 27)) +
          klv("TYPE", 'c', 9, 1, "lllllllSS") + klv("SCAL", 'l', 4, integers(scale, 4)) +
          klv("GPSA", 'F', 4, 1, "MSLV") + klv("GPS9", '?', 32, static_cast<unsigned>(fixes.size()), rows));
}
// The older stream: one fix mode, precision and time for the packet, then five values per fix.
std::string gps5_stream(
    const std::vector<Fix>& fixes,
    uint32_t mode,
    uint16_t precision,
    const std::string& stamp,
    const std::vector<int32_t>& scale = kScale5) {
  std::string rows;
  for (const auto& fix : fixes)
    rows += integers(std::vector<int32_t>{fix.latitude, fix.longitude, fix.altitude, fix.speed, fix.speed3d}, 4);
  return stream(
      "GPS (Lat., Long., Alt., 2D speed, 3D speed)",
      klv("GPSF", 'L', 4, be(mode, 4)) + klv("GPSU", 'U', 16, 1, stamp) + klv("GPSP", 'S', 2, be(precision, 2)) +
          klv("UNIT", 'c', 3, 5, std::string("degdegm\0\0m/sm/s", 15)) + klv("SCAL", 'l', 4, integers(scale, 4)) +
          klv("GPSA", 'F', 4, 1, "MSLV") + klv("GPS5", 'l', 20, static_cast<unsigned>(fixes.size()), rows));
}
// Nine scales and a structure, like the cameras' face stream; no requested tag.
std::string face_stream(const std::vector<uint16_t>& scale = {1, 1, 1, 65535, 65535, 65535, 65535, 1, 1}) {
  return stream(
      "Face Coordinates and details",
      klv("TYPE", 'c', 9, 1, "BBSSSSSBB") + klv("SCAL", 'S', 2, integers(scale, 2)) + klv("PRJT", 'F', 4, 1, "GPRO") +
          klv("FACE", '?', 14, 2, std::string(28, '\x21')));
}
std::string gyro_stream() {
  return stream(
      "Gyroscope",
      klv("SIUN", 'c', 5, 1, "rad/s") + klv("SCAL", 's', 2, be(939, 2)) +
          klv("GYRO", 's', 6, integers(std::vector<int16_t>{-5, 1, 13, 7, -3, -10}, 2)));
}
std::string packet(const std::string& model, const std::vector<std::string>& streams) {
  std::string records = klv("DVID", 'L', 4, be(1, 4)) + klv("DVNM", 'c', static_cast<unsigned>(model.size()), 1, model);
  for (const auto& one : streams)
    records += one;
  return nest("DEVC", records);
}

struct Settings {
  std::string model{"MISSION 1 PRO"};
  std::string serial{"C0000000000001"};
  std::string firmware{"H26.01.02.02.70"};
  std::string white_balance{"AUTO"};
  std::string sharpness{"MED"};
  std::string exposure_compensation{"0.0"};
  uint32_t rate{60000}, rate_base{1001};
  bool with_rate{true};
  std::string extra; // further records of the global settings

  std::string Bytes() const {
    const auto padded = [](std::string value, size_t size) {
      value.resize(std::max(size, value.size()), '\0');
      return value;
    };
    const auto string_record = [&](const std::string& key, const std::string& value, size_t size) {
      return klv(key, 'c', 1, padded(value, size));
    };
    std::string global = klv("DVID", 'L', 4, be(1, 4)) + klv("DVNM", 'c', 15, 1, "Global Settings") +
        klv("VERS", 'B', 1, std::string("\x08\x02\x04", 3)) + string_record("FMWR", firmware, 15) +
        string_record("LINF", "LENS000000000001", 16) + string_record("CASN", serial, 15) +
        string_record("MINF", model, 30) + klv("ZOOM", 'f', 4, floats({1.0f})) +
        string_record("PTWB", white_balance, 8) + string_record("PTSH", sharpness, 6) +
        string_record("PTCL", "NATURAL", 10) + string_record("PTEV", exposure_compensation, 6) +
        klv("VRES", 'L', 4, be(7680, 4) + be(4320, 4));
    if (with_rate)
      global += klv("VFPS", 'L', 4, be(rate, 4) + be(rate_base, 4));
    global += extra;
    const std::string lens = klv("DVID", 'F', 4, 1, "FOVL") + klv("DVNM", 'c', 9, 1, "Large FOV") +
        klv("ZFOV", 'f', 4, floats({135.5f})) + klv("PYCF", 'c', 8, 2, std::string("r0\0\0\0\0\0\0r1\0\0\0\0\0\0", 16));
    const std::string user = klv("DVID", 'F', 4, 1, "USRM") + klv("DVNM", 'c', 13, 1, "User Metadata") +
        nest("STRM", klv("WAKE", 'L', 4, be(2, 4)) + klv("BOOT", 'c', 1, 0, ""));
    // The camera reserves a fixed atom and leaves the rest zero.
    return nest("DEVC", global) + nest("DEVC", lens) + nest("DEVC", user) + std::string(64, '\0');
  }
};

// ---- a recording laid out like a camera's -----------------------------------------------------------------------

// Atom payloads as a camera writes them, in hex: structure only, with no serial number and no picture.
const char kMovieHeader[] =
    "00000000e57c8525e57c85250000ea6002bfd4000001000001000000000000000000000000010000000000000000000000000000"
    "000100000000000000000000000000004000000000000000000000000000000000000000000000000000000000000005";
const char kObjectDescriptor[] = "000000001080808007004fffff0000ff";
// For the video, audio, time code and GPMF tracks, in that order.
const char* const kTrackHeaders[] = {
    "0000000fe57c8525e57c8525000000010000000002bfd40000000000000000000000000000000000000100000000000000000000"
    "0000000000010000000000000000000000000000400000001e00000010e00000",
    "0000000fe57c8525e57c8525000000020000000002bfd40000000000000000000000000100640000000100000000000000000000"
    "0000000000010000000000000000000000000000400000000000000000000000",
    "0000000fe57c8525e57c8525000000030000000002bfd40000000000000000000000000000000000000100000000000000000000"
    "0000000000010000000000000000000000000000400000000000000000000000",
    "0000000fe57c8525e57c8525000000040000000002bfd40000000000000000000000000000000000000100000000000000000000"
    "0000000000010000000000000000000000000000400000000000000000000000"};
const char* const kMediaHeaders[] = {
    "00000000e57c8525e57c85250000ea6002bfd40000000000",
    "00000000e57c8525e57c85250000bb80023310007fff0000",
    "00000000e57c8525e57c85250000ea6002bfd40000000000",
    "00000000e57c8525e57c8525000003e8000bbb0000000000"};
const char* const kHandlers[] = {
    "000000006d686c7276696465000000000000000000000000476f50726f20482e323635000000",
    "000000006d686c72736f756e000000000000000000000000476f50726f204141430000000000",
    "000000006d686c72746d6364000000000000000000000000476f50726f205443440000000000",
    "000000006d686c726d657461000000000000000000000000476f50726f204d45540000000000"};
const char* const kDescriptions[] = {
    "0000000000000001000000d3687663310000000000000001000000000000000000000000000000001e0010e00048000000480000"
    "00000000000113476f50726f20482e32363520656e636f6465720000000000000000000000000018ffff0000007d687663430102"
    "20000000000000000000b4f000fcfdfafa00000f03a00001002140010c01ffff022000000300000300000300000300b4ac0c0000"
    "0fa00003a89140a100010027420101022000000300000300000300000300b4a000f008004384d96b924c9ae59602dc04040402a2"
    "000100074401e0769b0264",
    "0000000000000001000000566d7034610000000000000001000000000000000000020018fffe0000bb8000000000003265736473"
    "00000000038080220000000480801640150020000000bb800000bb800580800511900000000680800102",
    "000000000000000100000022746d6364000000000000000100000000000000020000ea60000003e93c00",
    "00000000000000010000001467706d64000000000000000100000000"};
const char kEditList[] = "000000000000000102bfd4000000000000010000";
const char kDataReference[] = "00000000000000010000000c616c697300000001";
const char kVideoMediaInformation[] = "000000010000000000000000";
const char kSoundMediaInformation[] = "0000000000000000";
const char kTimeCodeInformation[] = "00000000004080008000800000000000";
const char kTimeCodeMediaInformation[] =
    "0000002a74636d690000000100150000000a0000000000000000ffffffffffff0948656c766574696361";

struct Recording {
  Settings settings;
  std::string firmware{"H26.01.02.02.70"}; // udta FIRM
  std::string lens{"LENS000000000001"}; // udta LENS
  uint32_t created{3850167845u}; // 2026-01-02 03:04:05 UTC, counted from 1904
  uint32_t timescale{1000};
  std::vector<std::string> packets;
  std::vector<uint32_t> deltas; // one per packet; 1001 when short
  unsigned per_chunk{1};
  bool wide_offsets{true};
  bool uniform_sizes{false}; // the GPMF track gives one size and a count
  bool empty_time_run{false}; // a zero-count entry in the time table
  bool leading_free{false};
  bool movie_first{false}; // moov before mdat
  bool narrow_media{false}; // a 32-bit mdat size, as in a chapter under 4 GiB
  std::string video_format{"hvc1"};
  std::string metadata_format{"gpmd"};
  std::string extra_user_data;
  std::string extra_movie;
  std::string extra_track_atoms; // in the GPMF track
  std::string extra_table_atoms; // in the GPMF track's sample table
  std::string settings_override; // udta GPMF payload instead of `settings`
  bool with_settings{true};

  std::string Bytes() const {
    const std::string head = atom("ftyp", "mp41" + hex("20131018") + "mp41") + (leading_free ? atom("free", "") : "");
    std::string media;
    uint64_t media_start = head.size() + (narrow_media ? 8 : 16);
    if (movie_first)
      media_start += Movie(0, media).size(); // its size does not depend on where the samples are
    const std::string movie = Movie(media_start, media);
    const std::string media_atom = narrow_media ? atom("mdat", media) : wide_atom("mdat", media);
    return head + (movie_first ? movie + media_atom : media_atom + movie);
  }

 private:
  // The moov atom for samples that start at `media_start`, and those samples.
  std::string Movie(uint64_t media_start, std::string& media) const {
    media.assign(16, '\x11'); // stands in for the video, audio and time code samples
    std::vector<uint64_t> offsets;
    std::vector<uint32_t> sizes;
    for (const auto& one : packets) {
      offsets.push_back(media_start + media.size());
      sizes.push_back(static_cast<uint32_t>(one.size()));
      media += one;
    }
    const auto table = [&](const std::string& description,
                           const std::vector<uint32_t>& durations,
                           const std::vector<uint64_t>& starts,
                           const std::vector<uint32_t>& lengths,
                           unsigned samples_per_chunk,
                           bool sync,
                           bool uniform = false,
                           const std::string& more = {}) {
      // stts: runs of equal durations
      std::string times;
      uint32_t runs = 0;
      if (empty_time_run && !durations.empty()) {
        times += be(0, 4) + be(77, 4);
        ++runs;
      }
      for (size_t i = 0; i < durations.size();) {
        size_t end = i;
        while (end < durations.size() && durations[end] == durations[i])
          ++end;
        times += be(end - i, 4) + be(durations[i], 4);
        ++runs;
        i = end;
      }
      // stsc and chunk offsets: samples_per_chunk samples in each chunk, fewer in the last
      std::string chunk_runs, chunk_offsets;
      uint32_t chunk_run_count = 0, chunks = 0;
      for (size_t i = 0; i < starts.size(); i += samples_per_chunk) {
        chunk_offsets += wide_offsets ? be(starts[i], 8) : be(starts[i], 4);
        ++chunks;
        const size_t here = std::min<size_t>(samples_per_chunk, starts.size() - i);
        if (i == 0 || here != samples_per_chunk) {
          chunk_runs += be(chunks, 4) + be(here, 4) + be(1, 4);
          ++chunk_run_count;
        }
      }
      std::string size_table = be(0, 4);
      if (uniform && !lengths.empty())
        size_table += be(lengths.front(), 4) + be(lengths.size(), 4);
      else
        size_table += be(0, 4) + be(lengths.size(), 4) + integers(lengths, 4);
      return atom(
          "stbl",
          atom("stsd", description) + atom("stts", be(0, 4) + be(runs, 4) + times) +
              atom("stsc", be(0, 4) + be(chunk_run_count, 4) + chunk_runs) + atom("stsz", size_table) +
              atom(wide_offsets ? "co64" : "stco", be(0, 4) + be(chunks, 4) + chunk_offsets) +
              (sync ? atom("stss", be(0, 4) + be(1, 4) + be(1, 4)) : "") + more);
    };
    const auto track = [&](size_t kind,
                           const std::string& before_media,
                           const std::string& media_header,
                           const std::string& information,
                           const std::string& sample_table,
                           const std::string& more) {
      return atom(
          "trak",
          atom("tkhd", hex(kTrackHeaders[kind])) + before_media +
              atom(
                  "mdia",
                  atom("mdhd", media_header) + atom("hdlr", hex(kHandlers[kind])) +
                      atom("minf", information + atom("dinf", atom("dref", hex(kDataReference))) + sample_table)) +
              more);
    };
    const std::string time_code_reference = atom("tref", atom("tmcd", be(3, 4)));
    std::string video_description = hex(kDescriptions[0]);
    video_description.replace(12, 4, video_format);
    std::string metadata_description = hex(kDescriptions[3]);
    metadata_description.replace(12, 4, metadata_format);
    std::vector<uint32_t> durations = deltas;
    durations.resize(packets.size(), 1001);
    std::string movie_header = hex(kMovieHeader);
    movie_header.replace(4, 8, be(created, 4) + be(created, 4));
    std::string metadata_header = hex(kMediaHeaders[3]);
    metadata_header.replace(12, 4, be(timescale, 4));

    const std::string movie = atom("mvhd", movie_header) +
        atom("udta",
             atom("free", std::string(22, '\0')) + (firmware.empty() ? "" : atom("FIRM", firmware)) +
                 (lens.empty() ? "" : atom("LENS", lens)) + atom("CAME", hex("000102030405060708090a0b0c0d0e0f")) +
                 atom("HMMT", std::string(324, '\0')) + atom("GUMI", hex("101112131415161718191a1b1c1d1e1f")) +
                 (with_settings ? atom("GPMF", settings_override.empty() ? settings.Bytes() : settings_override) : "") +
                 extra_user_data + atom("free", std::string(124, '\0'))) +
        atom("iods", hex(kObjectDescriptor)) +
        track(0,
              time_code_reference + atom("edts", atom("elst", hex(kEditList))),
              hex(kMediaHeaders[0]),
              atom("vmhd", hex(kVideoMediaInformation)),
              table(video_description, {1001}, {media_start}, {4}, 1, true),
              "") +
        track(1,
              time_code_reference,
              hex(kMediaHeaders[1]),
              atom("smhd", hex(kSoundMediaInformation)),
              table(hex(kDescriptions[1]), {1024}, {media_start + 4}, {4}, 1, false),
              "") +
        track(2,
              "",
              hex(kMediaHeaders[2]),
              atom("gmhd", atom("gmin", hex(kTimeCodeInformation)) + atom("tmcd", hex(kTimeCodeMediaInformation))),
              table(hex(kDescriptions[2]), {46126080}, {media_start + 8}, {4}, 1, false),
              "") +
        track(3,
              "",
              metadata_header,
              atom("gmhd", atom("gmin", std::string(16, '\0')) + atom("gpmd", std::string(4, '\0'))),
              table(
                  metadata_description, durations, offsets, sizes, per_chunk, false, uniform_sizes, extra_table_atoms),
              extra_track_atoms) +
        extra_movie;
    return atom("moov", movie);
  }
};

// ---- ExifTool ---------------------------------------------------------------------------------------------------

// The tags and options CalibrationFrameExifWriter::WriteAll asks ExifTool for. Keep in step with kTags there.
const char* const kRequested[] = {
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

std::string g_exiftool; // path of the pinned ExifTool

absl::StatusOr<std::string> exiftool_json(const std::filesystem::path& video) {
  const auto perl = hm::findExecutable("perl", {"PATH"});
  if (!perl || g_exiftool.empty())
    return absl::NotFoundError("perl or the pinned ExifTool is missing");
  std::vector<std::string> arguments{
      *perl,
      g_exiftool,
      "-config",
      "",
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
  for (const char* tag : kRequested) {
    arguments.push_back("-" + std::string(tag));
    requested += (requested.empty() ? "" : ",") + std::string(tag);
  }
  arguments.insert(arguments.end(), {"-api", "RequestTags=" + requested, "--", std::filesystem::absolute(video)});
  std::map<std::string, std::string> environment;
  for (char** entry = environ; entry && *entry; ++entry) {
    const std::string value(*entry);
    const size_t separator = value.find('=');
    if (separator != std::string::npos)
      environment[value.substr(0, separator)] = value.substr(separator + 1);
  }
  environment["LC_ALL"] = "C";
  std::string output, errors;
  const int code = hm::run_command(arguments, "", environment, [&](const std::string& error, const std::string& line) {
    if (!error.empty())
      errors += error + "\n";
    if (!line.empty())
      output += line + "\n";
  });
  if (code != 0)
    return absl::InternalError("ExifTool failed: " + errors);
  return output;
}

absl::StatusOr<Metadata> exiftool_metadata(const std::filesystem::path& video, const std::string& json) {
  return Parse(json, ReadInsta360Clock(video).value_or(std::nullopt));
}

// ---- comparison -------------------------------------------------------------------------------------------------

std::string describe(const Tags& tags) {
  std::ostringstream out;
  for (const auto& [key, value] : tags)
    out << "    " << key << " = " << value << "\n";
  return out.str();
}
std::string describe(const Sample& sample) {
  std::ostringstream out;
  out.precision(17);
  out << "  at " << sample.seconds << " for " << sample.duration << "\n" << describe(sample.tags);
  return out.str();
}
// Parse orders samples by time alone; give equal times one order.
std::vector<Sample> ordered(std::vector<Sample> samples) {
  std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) {
    return std::tie(a.seconds, a.duration, a.tags) < std::tie(b.seconds, b.duration, b.tags);
  });
  return samples;
}
bool same(const Sample& a, const Sample& b) {
  return a.seconds == b.seconds && a.duration == b.duration && a.tags == b.tags;
}
// Empty when the two are the same; otherwise the first differences.
std::string difference(const GoproRangeMetadata& native, const Metadata& reference) {
  std::ostringstream out;
  if (native.camera() != reference.camera)
    out << "camera, native:\n" << describe(native.camera()) << "camera, ExifTool:\n" << describe(reference.camera);
  const auto a = ordered(native.samples()), b = ordered(reference.samples);
  if (a.size() != b.size())
    out << "samples: native " << a.size() << ", ExifTool " << b.size() << "\n";
  size_t shown = 0;
  for (size_t i = 0; i < std::min(a.size(), b.size()) && shown < 5; ++i) {
    if (same(a[i], b[i]))
      continue;
    ++shown;
    out << "sample " << i << ", native:\n" << describe(a[i]) << "sample " << i << ", ExifTool:\n" << describe(b[i]);
  }
  return out.str();
}

// Frame times that probe every packet and GPS fix of a chapter: both sides of each edge and two places inside.
// With a limit, an even selection of them.
std::vector<double> probe_times(const Metadata& reference, size_t limit = 0) {
  std::vector<double> times{0, 1e-7};
  for (const auto& sample : reference.samples) {
    for (const double edge : {sample.seconds, sample.seconds + sample.duration})
      for (const double offset :
           {-1e-3,
            -1e-4,
            -2e-5,
            -3e-6,
            -1.5e-6,
            -1e-6,
            -9e-7,
            -1e-9,
            0.0,
            1e-9,
            9e-7,
            1e-6,
            1.5e-6,
            3e-6,
            2e-5,
            1e-4,
            1e-3})
        if (edge + offset >= 0)
          times.push_back(edge + offset);
    times.push_back(sample.seconds + sample.duration / 2);
    times.push_back(sample.seconds + sample.duration / 3);
  }
  if (limit == 0 || times.size() <= limit)
    return times;
  std::vector<double> selected;
  for (size_t i = 0; i < limit; ++i)
    selected.push_back(times[i * times.size() / limit]);
  return selected;
}

// The reader prints one timing record per call on stdout. Thousands of calls would bury this program's own lines.
class QuietStdout {
 public:
  QuietStdout() {
    std::cout.flush();
    std::fflush(stdout);
    if (std::getenv("HSTREAM_TEST_TIMING_RECORDS")) // keep them, to see why a recording was left to ExifTool
      return;
    saved_ = dup(STDOUT_FILENO);
    const int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (null >= 0) {
      dup2(null, STDOUT_FILENO);
      close(null);
    }
  }
  ~QuietStdout() {
    std::fflush(stdout);
    if (saved_ >= 0) {
      dup2(saved_, STDOUT_FILENO);
      close(saved_);
    }
  }

 private:
  int saved_{-1};
};

int g_failures = 0;
bool expect(bool ok, const std::string& message) {
  if (!ok) {
    std::cerr << "FAILED: " << message << "\n";
    ++g_failures;
  }
  return ok;
}

// Where the recordings are written. Under Bazel that is the test's own directory (TEST_TMPDIR), which Bazel removes:
// a run killed before the destructors then leaves nothing in /tmp. Run by hand, it is the system's.
std::filesystem::path temporary_directory() {
  const char* directory = std::getenv("TEST_TMPDIR");
  return directory && *directory ? std::filesystem::path(directory) : std::filesystem::temp_directory_path();
}

class TemporaryFile {
 public:
  explicit TemporaryFile(const std::string& bytes) {
    static int counter = 0;
    path_ = temporary_directory() /
        ("hstream-gopro-metadata-" + std::to_string(getpid()) + "-" + std::to_string(counter++) + ".MP4");
    std::ofstream(path_, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  ~TemporaryFile() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }
  const std::filesystem::path& path() const {
    return path_;
  }

 private:
  std::filesystem::path path_;
};

// Later than any sample of any track: the reader takes at most 2^20 samples, each of a 32-bit duration.
constexpr double kWholeChapter = 1e16;

// One read of [first, last], compared with ExifTool's metadata at those of `times` that lie in it. The result must
// also refuse a frame on either side of its range.
bool range_agrees(
    const std::string& name,
    const std::filesystem::path& video,
    double first,
    double last,
    const Metadata& reference,
    const std::vector<double>& times,
    size_t* compared_frames) {
  const auto range = ReadGoproRangeMetadata(video, first, last);
  if (!expect(range.ok() && range->has_value(), name + ": the reader must take a range as it took the chapter"))
    return false;
  const GoproRangeMetadata& native = **range;
  if (!expect(
          native.first_seconds() == first && native.last_seconds() == last && native.Covers(first) &&
              native.Covers(last) && !native.ForFrame(std::nextafter(last, INFINITY)).has_value() &&
              !native.ForFrame(std::nextafter(first, -INFINITY)).has_value(),
          name + ": a result answers for its own range and for nothing outside it"))
    return false;
  for (const double seconds : times) {
    if (seconds < first || seconds > last)
      continue;
    const auto tags = native.ForFrame(seconds);
    const auto expected = ForFrame(reference, seconds);
    if (compared_frames)
      ++*compared_frames;
    if (!tags || *tags != expected) {
      std::ostringstream message;
      message.precision(17);
      message << name << ": frame at " << seconds << " of the range " << first << " to " << last
              << " differs\nnative:\n"
              << (tags ? describe(*tags) : std::string("    nothing\n")) << "ExifTool:\n"
              << describe(expected);
      expect(false, message.str());
      return false;
    }
  }
  return true;
}

// kExifToolStopped: the reader took the recording and ExifTool gave no output at all. ExifTool reads every packet
// and stops for the whole file when it divides by a zero scale in one of them. The reader checks the packets it
// reads: those a frame in the range can fall into, none of which has no duration, and the track's first packet when
// one of those repeats a tag.
enum class Outcome { kAgreed, kLeftToExifTool, kExifToolStopped, kFailed };

// Compares the reader with ExifTool on one recording: on everything when asked for the whole chapter, on every
// probed frame when asked for that frame alone, and on the probed frames of a few ranges. `stopped_with` receives
// what ExifTool said when it stopped.
Outcome compare_with_exiftool(
    const std::string& name,
    const std::string& bytes,
    size_t* compared_frames,
    std::string* stopped_with = nullptr) {
  const TemporaryFile file(bytes);
  const auto whole = ReadGoproRangeMetadata(file.path(), 0, kWholeChapter);
  if (!expect(whole.ok(), name + ": the recording must be readable"))
    return Outcome::kFailed;
  if (!whole->has_value())
    return Outcome::kLeftToExifTool;
  const auto json = exiftool_json(file.path());
  if (absl::IsInternal(json.status())) {
    if (stopped_with)
      *stopped_with = std::string(json.status().message());
    return Outcome::kExifToolStopped;
  }
  if (!expect(json.ok(), name + ": " + std::string(json.status().message())))
    return Outcome::kFailed;
  const auto reference = exiftool_metadata(file.path(), *json);
  if (!expect(reference.ok(), name + ": ExifTool output must parse"))
    return Outcome::kFailed;
  const std::string differences = difference(**whole, *reference);
  if (!expect(differences.empty(), name + ": differs from ExifTool\n" + differences))
    return Outcome::kFailed;
  const std::vector<double> times = probe_times(*reference);
  for (const double seconds : times)
    if (!range_agrees(name, file.path(), seconds, seconds, *reference, {seconds}, compared_frames))
      return Outcome::kFailed;
  // Ranges between two probed times, of any length the recording has: compared at their two ends and at up to 64
  // of the probed times between them.
  std::mt19937 random(static_cast<uint32_t>(times.size()));
  for (int i = 0; i < 12; ++i) {
    double first = times[random() % times.size()], last = times[random() % times.size()];
    if (first > last)
      std::swap(first, last);
    std::vector<double> inside;
    for (const double seconds : times)
      if (seconds >= first && seconds <= last)
        inside.push_back(seconds);
    std::vector<double> chosen{first, last};
    for (size_t pick = 0; pick < 64 && pick < inside.size(); ++pick)
      chosen.push_back(inside[pick * inside.size() / std::min<size_t>(64, inside.size())]);
    if (!range_agrees(name, file.path(), first, last, *reference, chosen, compared_frames))
      return Outcome::kFailed;
  }
  return Outcome::kAgreed;
}

bool agrees_with_exiftool(const std::string& name, const std::string& bytes, size_t* compared_frames = nullptr) {
  std::string stopped_with;
  const Outcome outcome = compare_with_exiftool(name, bytes, compared_frames, &stopped_with);
  expect(outcome != Outcome::kLeftToExifTool, name + ": the reader must take this recording");
  expect(outcome != Outcome::kExifToolStopped, name + ": ExifTool must read this recording: " + stopped_with);
  return outcome == Outcome::kAgreed;
}

// For the modes that compare many recordings: says which one ExifTool stopped on.
bool exiftool_stopped(const std::string& name, Outcome outcome, const std::string& stopped_with) {
  if (outcome == Outcome::kExifToolStopped)
    std::cerr << name << ": ExifTool stopped on a recording the reader takes: " << stopped_with << "\n";
  return outcome == Outcome::kExifToolStopped;
}

// Why the reader leaves a recording to ExifTool for a range; empty when it takes it.
std::string decline_reason(const std::filesystem::path& video, double first = 0, double last = kWholeChapter) {
  const auto document = ReadGoproFrameDocument(video, first, last);
  if (!document.ok())
    return "error: " + std::string(document.status().message());
  if (document->declined.empty() == document->json.empty())
    return "neither a document nor a reason";
  return document->declined;
}

bool declined(
    const std::string& name,
    const std::string& bytes,
    const std::string& reason,
    double first = 0,
    double last = kWholeChapter) {
  const TemporaryFile file(bytes);
  const std::string actual = decline_reason(file.path(), first, last);
  return expect(actual == reason, name + ": must be left to ExifTool for \"" + reason + "\", got \"" + actual + "\"");
}

bool taken(const std::string& name, const std::string& bytes, double first = 0, double last = kWholeChapter) {
  const TemporaryFile file(bytes);
  const std::string actual = decline_reason(file.path(), first, last);
  return expect(actual.empty(), name + ": must be taken, was left to ExifTool for \"" + actual + "\"");
}

// What the pinned ExifTool said when it stopped on a recording; empty when it read it.
std::string exiftool_error(const std::string& bytes) {
  const TemporaryFile file(bytes);
  const auto json = exiftool_json(file.path());
  return json.ok() ? std::string() : std::string(json.status().message());
}

// ---- recordings -------------------------------------------------------------------------------------------------

Fix fix_at(int index, uint16_t mode = 3) {
  return {
      123456789 + index * 11,
      -987654321 - index * 7,
      123485 + index * 44,
      115 + index * 36,
      250 + index,
      9500,
      37230000 + index * 100,
      static_cast<uint16_t>(209 + index),
      mode};
}
std::vector<Fix> fixes(int first, int count, uint16_t mode = 3) {
  std::vector<Fix> all;
  for (int i = 0; i < count; ++i)
    all.push_back(fix_at(first + i, mode));
  return all;
}
std::vector<float> exposures(int count, float first) {
  std::vector<float> all;
  for (int i = 0; i < count; ++i)
    all.push_back(first + 0.00001f * static_cast<float>(i));
  return all;
}
std::vector<uint16_t> isos(int count, uint16_t first) {
  std::vector<uint16_t> all;
  for (int i = 0; i < count; ++i)
    all.push_back(static_cast<uint16_t>(first + i / 7));
  return all;
}

// GPS9 only, as the newer cameras record.
Recording newer_camera() {
  Recording recording;
  for (int i = 0; i < 4; ++i)
    recording.packets.push_back(packet(
        "MISSION 1 PRO",
        {gyro_stream(),
         face_stream(),
         exposure_stream(exposures(30, 0.01644907519221306f)),
         iso_stream(isos(30, static_cast<uint16_t>(57 + i))),
         gps9_stream(fixes(i * 10, i == 2 ? 1 : 10, i == 1 ? 2 : 3))}));
  return recording;
}

// GPS5 and GPS9 together, as a HERO11 records: every fix is in the packet twice, and the two disagree here so
// that the test sees which one is kept.
Recording older_camera() {
  Recording recording;
  recording.settings.model = "HERO11 Black";
  recording.settings.serial = "C0000000000002";
  recording.settings.firmware = recording.firmware = "H22.01.02.32.00";
  recording.settings.exposure_compensation = "+1.0";
  recording.settings.white_balance = "4500K";
  recording.settings.rate = 30000;
  recording.lens = "LENS000000000002";
  for (int i = 0; i < 4; ++i) {
    auto newer = fixes(i * 10, i == 3 ? 7 : 10);
    auto older = fixes(i * 10 + 100, i == 2 ? 11 : i == 3 ? 9 : 10);
    recording.packets.push_back(packet(
        "HERO11 Black",
        {exposure_stream(exposures(30, 0.004172729793936014f)),
         iso_stream(isos(30, 329)),
         gps5_stream(older, 3, static_cast<uint16_t>(186 + i), "260104102030.599"),
         gps9_stream(newer)}));
  }
  return recording;
}

// ---- tests ------------------------------------------------------------------------------------------------------

void test_agreement() {
  size_t frames = 0;
  agrees_with_exiftool("newer camera", newer_camera().Bytes(), &frames);
  agrees_with_exiftool("older camera", older_camera().Bytes(), &frames);
  {
    Recording recording = older_camera();
    for (auto& one : recording.packets)
      one = packet("HERO11 Black", {exposure_stream(exposures(30, 0.0041f)), iso_stream(isos(30, 100))});
    agrees_with_exiftool("no GPS stream", recording.Bytes(), &frames);
  }
  {
    // Sample tables other than one packet a chunk, every 1.001 s.
    Recording recording = newer_camera();
    recording.per_chunk = 3;
    recording.wide_offsets = false;
    recording.deltas = {1001, 1001, 500, 2002};
    recording.empty_time_run = true;
    recording.leading_free = true;
    recording.timescale = 30000;
    recording.created = 86400 * 365; // too small for the 1904 epoch
    agrees_with_exiftool("irregular sample tables", recording.Bytes(), &frames);
  }
  {
    // moov before the samples, a chapter under 4 GiB, and packets of one size.
    Recording recording = newer_camera();
    recording.packets.assign(3, recording.packets[0]);
    recording.uniform_sizes = true;
    recording.movie_first = true;
    recording.narrow_media = true;
    recording.leading_free = true;
    agrees_with_exiftool("other atom order", recording.Bytes(), &frames);
  }
  {
    // A packet without telemetry, an empty packet, a packet of no duration and fixes without a GPS lock.
    Recording recording = newer_camera();
    recording.packets[0] = packet("MISSION 1 PRO", {gyro_stream()});
    recording.packets[1].clear();
    recording.packets.push_back(packet("MISSION 1 PRO", {gps9_stream(fixes(70, 3, 0))}));
    recording.deltas = {1001, 1001, 0, 1001, 1001};
    recording.created = 0;
    recording.firmware.clear();
    recording.lens.clear();
    agrees_with_exiftool("sparse packets", recording.Bytes(), &frames);
  }
  {
    // Values at the edges of their ranges, and a GPS stream with scales of its own.
    Recording recording;
    recording.settings.exposure_compensation = "-2.0";
    recording.settings.sharpness = "HIGH";
    recording.settings.white_balance = "MANUAL";
    recording.packets.push_back(packet(
        "MISSION 1 PRO",
        {exposure_stream({0.0f, -0.0f, 1e-30f, 3.4e38f, 1.0f / 3.0f, 1e15f, 123456792.0f, 1.17549435e-38f}),
         iso_stream({0, 65535, 100}),
         gps9_stream(
             {{2147483647, -2147483647 - 1, -1, 2147483647, 0, 9500, 86399999, 65535, 3},
              {-900000000, 1800000000, 8848000, 1, 0, 0, 0, 0, 2},
              {1, -1, 0, 0, 0, 20000, 1, 1, 3}},
             {10000000, 10000000, 1000, 1000, 100, 1, 1000, 100, 1})}));
    recording.packets.push_back(packet(
        "MISSION 1 PRO",
        {gps9_stream({{123456789, -123456789, 5, 7, 0, 9000, 43200000, 150, 3}}, {3, -7, 9, 11, 13, 1, 1000, 17, 1})}));
    agrees_with_exiftool("extreme values", recording.Bytes(), &frames);
  }
  {
    // GPS5 alone, as cameras before the HERO11 record.
    Recording recording = older_camera();
    for (int i = 0; i < 4; ++i)
      recording.packets[i] = packet(
          "HERO9 Black",
          {exposure_stream(exposures(24, 0.004f)),
           iso_stream(isos(24, 400)),
           gps5_stream(fixes(i * 18, i == 1 ? 1 : 18, 2), i == 3 ? 0 : 2, 9999, "200102030405.000")});
    agrees_with_exiftool("GPS5 alone", recording.Bytes(), &frames);
  }
  {
    // The first packet has no GPS5 stream and a single GPS9 fix: nothing repeats there.
    Recording recording = older_camera();
    recording.packets[0] = packet(
        "HERO11 Black", {exposure_stream(exposures(1, 0.004f)), iso_stream(isos(1, 329)), gps9_stream(fixes(0, 1))});
    agrees_with_exiftool("first packet without GPS5", recording.Bytes(), &frames);
  }
  {
    // Day and second scales that do not divide. In the first packet the printed fraction of a second rounds up into
    // the next second, or lies on the edge between two milliseconds. In the second the day is a fraction too, and
    // the time is ExifTool's only when the days' seconds and the seconds of the day are added in an operation of
    // their own: a fused multiply-add gives each of these fixes another millisecond.
    const auto fix = [](int32_t days, int32_t seconds) {
      return Fix{123456789, -987654321, 123485, 115, 250, days, seconds, 209, 3};
    };
    Recording recording;
    recording.packets.push_back(packet(
        "MISSION 1 PRO",
        {gps9_stream(
            {fix(9500, 5999), fix(9500, 5997), fix(9500, 3), fix(9500, 2), fix(9500, 2999), fix(9500, 518399999)},
            {10000000, 10000000, 1000, 1000, 100, 1, 6000, 100, 1})}));
    recording.packets.push_back(packet(
        "MISSION 1 PRO",
        {gps9_stream(
            {fix(9549072, 72461273), fix(9650698, 34719501), fix(9708803, 32223353), fix(9724263, 7787665)},
            {10000000, 10000000, 1000, 1000, 100, 1000, 2000, 100, 1})}));
    agrees_with_exiftool("GPS scales that do not divide", recording.Bytes(), &frames);
  }
  {
    // Records without a value, which ExifTool passes by.
    Recording recording = newer_camera();
    recording.packets[1] = packet(
        "MISSION 1 PRO",
        {stream("Exposure time (shutter speed)", klv("SIUN", 'c', 1, 1, "s") + klv("SHUT", 'f', 4, 0, "")),
         stream("Sensor ISO", klv("ISOE", 'S', 2, 0, "")),
         gps9_stream(fixes(10, 10))});
    agrees_with_exiftool("records without a value", recording.Bytes(), &frames);
  }
  std::cerr << "compared " << frames << " frames of synthetic recordings with ExifTool\n";
}

// What a call prints on stdout: the reader's timing record.
std::string printed_by(const std::function<void()>& call) {
  std::FILE* capture = std::tmpfile();
  if (!capture)
    return "cannot capture stdout";
  std::cout.flush();
  std::fflush(stdout);
  const int saved = dup(STDOUT_FILENO);
  dup2(fileno(capture), STDOUT_FILENO);
  call();
  std::fflush(stdout);
  dup2(saved, STDOUT_FILENO);
  close(saved);
  std::string record(4096, '\0');
  std::rewind(capture);
  record.resize(std::fread(record.data(), 1, record.size(), capture));
  std::fclose(capture);
  return record;
}

void test_selection() {
  const Recording recording = newer_camera();
  const TemporaryFile file(recording.Bytes());
  const auto count = [&](double first, double last) -> int {
    const auto result = ReadGoproRangeMetadata(file.path(), first, last);
    if (!result.ok() || !result->has_value())
      return -1;
    int packets = 0;
    for (const auto& sample : (**result).samples())
      packets += sample.tags.count("SampleTime") ? 1 : 0;
    return packets;
  };
  expect(count(0.5, 0.5) == 1, "a frame inside a packet reads that packet only");
  expect(count(1.5, 2.5) == 2, "a range reads the packets it touches");
  expect(count(1.001, 1.001) == 2, "a frame on a packet edge reads both sides");
  expect(count(1.00098, 1.00098) == 1, "20 us before an edge is inside one packet");
  expect(count(0, kWholeChapter) == 4, "the whole chapter has four packets");
  expect(count(100, 200) == 0, "a range after the chapter has no packet");
  const auto after = ReadGoproRangeMetadata(file.path(), 100, 100);
  if (expect(after.ok() && after->has_value(), "the reader must take a frame after the last packet")) {
    const auto tags = (**after).ForFrame(100);
    expect(
        tags && tags->count("Model") == 1 && tags->count("ISO") == 0,
        "a frame after the last packet keeps the camera fields and no telemetry");
  }

  // Literal values, so that a failure here does not need ExifTool to be read.
  const auto frame = ReadGoproRangeMetadata(file.path(), 0.5, 0.5);
  if (expect(frame.ok() && frame->has_value(), "the reader must take the recording")) {
    auto tags = (**frame).ForFrame(0.5).value_or(Tags{});
    expect(
        tags["Make"] == "GoPro" && tags["Model"] == "MISSION 1 PRO" && tags["SerialNumber"] == "C0000000000001" &&
            tags["Software"] == "H26.01.02.02.70" && tags["LensSerialNumber"] == "LENS000000000001",
        "camera identity");
    expect(
        tags["ExposureTime"] == "0.0165890753269196" && tags["ISO"] == "59" && tags["WhiteBalance"] == "0" &&
            tags["Sharpness"] == "0" && tags["ExposureCompensation"] == "0",
        "exposure of the frame's place in its packet: " + describe(tags));
    expect(
        tags["GPSLatitude"] == "12.3456833" && tags["GPSLatitudeRef"] == "N" && tags["GPSLongitude"] == "98.7654349" &&
            tags["GPSLongitudeRef"] == "W" && tags["GPSAltitude"] == "123.661" && tags["GPSSpeed"] == "0.9324" &&
            tags["GPSDOP"] == "2.13" && tags["GPSMeasureMode"] == "3" && tags["GPSDateStamp"] == "2026:01:04" &&
            tags["GPSTimeStamp"] == "10:20:30.400",
        "the GPS fix of the frame's place in its packet: " + describe(tags));
    expect(
        tags["DateTimeOriginal"] == "2026:01:02 03:04:05" && tags["SubSecTimeOriginal"] == "500000",
        "capture time from the chapter's creation time");

    // The result is that frame's, not the chapter's: it has the camera fields, and no answer for a frame of
    // another packet, although the chapter has telemetry there.
    const GoproRangeMetadata& one = **frame;
    const auto whole = ReadGoproRangeMetadata(file.path(), 0, kWholeChapter);
    expect(
        one.first_seconds() == 0.5 && one.last_seconds() == 0.5 && one.Covers(0.5) && !one.Covers(0.4999) &&
            !one.Covers(1.5) && !one.Covers(std::nan("")) && !one.ForFrame(1.5).has_value() &&
            !one.ForFrame(0).has_value() && one.camera().count("Model") == 1,
        "a frame's result answers for that frame only");
    expect(
        whole.ok() && whole->has_value() && (**whole).Covers(1.5) && (**whole).ForFrame(1.5).has_value() &&
            (**whole).ForFrame(1.5)->count("ISO") == 1 && (**whole).samples().size() > one.samples().size(),
        "the chapter has telemetry where the frame's result has none");
  }
  expect(
      absl::IsInvalidArgument(ReadGoproRangeMetadata(file.path(), -1, 0).status()) &&
          absl::IsInvalidArgument(ReadGoproRangeMetadata(file.path(), 2, 1).status()) &&
          absl::IsInvalidArgument(ReadGoproRangeMetadata(file.path(), 0, std::nan("")).status()) &&
          absl::IsInvalidArgument(ReadGoproFrameDocument(file.path(), 2, 1).status()),
      "an invalid range is an error");
  expect(
      absl::IsNotFound(ReadGoproRangeMetadata(file.path().string() + ".missing", 0, 1).status()) &&
          absl::IsNotFound(ReadGoproRangeMetadata(std::filesystem::temp_directory_path(), 0, 1).status()),
      "a missing file and a directory are errors");

  // One timing record for each call that reaches the file, with the reason when the file is declined.
  const std::string name = file.path().filename().string();
  const std::string record = "\nHSTREAM_TIMING scope=calibration step=frame-exif-native ms=";
  const std::string taken = printed_by([&] { (void)ReadGoproRangeMetadata(file.path(), 0.5, 0.5); });
  expect(
      taken.rfind(record, 0) == 0 && taken.find(record, 1) == std::string::npos &&
          taken.find(" detail=" + name + "\n") != std::string::npos,
      "a read prints one timing record with the file name: " + taken);
  const TemporaryFile other(std::string(4096, 'x'));
  const std::string left = printed_by([&] {
    const auto result = ReadGoproRangeMetadata(other.path(), 0.5, 0.5);
    expect(result.ok() && !result->has_value(), "a file that is not an MP4 is left to ExifTool");
  });
  expect(
      left.rfind(record, 0) == 0 &&
          left.find(
              " detail=" + other.path().filename().string() +
              " left to ExifTool: a top-level atom leaves the file\n") != std::string::npos,
      "the timing record says why a file is left to ExifTool: " + left);
  expect(
      printed_by([&] {
        (void)ReadGoproRangeMetadata(file.path(), 2, 1);
        (void)ReadGoproRangeMetadata(file.path().string() + ".missing", 0, 1);
      }).empty(),
      "a call that reads nothing prints no timing record");
}

// Layouts the reader must leave to ExifTool, and why. Each differs from the camera's in one thing.
void test_declined() {
  const auto with = [](const std::function<void(Recording&)>& change) {
    Recording recording = newer_camera();
    change(recording);
    return recording.Bytes();
  };
  const auto with_packet = [](const std::string& one) {
    Recording recording = newer_camera();
    recording.packets[1] = one;
    return recording.Bytes();
  };
  const auto with_stream = [&](const std::string& records) { return with_packet(packet("X", {stream("s", records)})); };
  // A recording's bytes with one field replaced, found from the end of the file: the GPMF track is the last one.
  const auto patch = [](std::string bytes, const std::string& pattern, long offset, const std::string& replacement) {
    const size_t at = bytes.rfind(pattern);
    if (!expect(at != std::string::npos, "fixture pattern " + pattern + " is missing"))
      return bytes;
    bytes.replace(static_cast<size_t>(static_cast<long>(at) + offset), replacement.size(), replacement);
    return bytes;
  };
  const auto patched = [&](const std::string& pattern, long offset, const std::string& replacement) {
    return patch(newer_camera().Bytes(), pattern, offset, replacement);
  };
  const std::string good = newer_camera().Bytes();

  // The file.
  declined("not an MP4", std::string(4096, 'x'), "a top-level atom leaves the file");
  declined("empty file", "", "no moov or mdat atom");
  declined("truncated file", good.substr(0, good.size() - 9), "a top-level atom leaves the file");
  declined("trailer", good + std::string(100, '\x7f'), "a top-level atom leaves the file");
  declined("short trailer", good + "abc", "unexpected data at the top level");
  declined(
      "unknown top-level atom", good + atom("uuid", std::string(32, 'u')), "an unexpected 'uuid' atom in the file");
  declined(
      "filled top-level free atom",
      good + atom("free", std::string("\0\0\0\x01Seri", 8)),
      "data in a top-level free atom");
  declined("second moov", good + atom("moov", ""), "two moov atoms");
  declined("64-bit size on another atom", good + wide_atom("free", ""), "a 64-bit atom size outside mdat");
  declined("another brand", patched("ftyp", 4, "crx "), "another file type");
  declined("another compatible brand", patched("ftyp", 12, "qt  "), "another file type");
  declined("free before ftyp", atom("free", "") + good, "a file that does not start with its one ftyp");
  {
    // The file ends with the last packet here, and that with what an Insta360 trailer ends with.
    Recording recording = newer_camera();
    recording.movie_first = true;
    recording.packets.back() =
        packet("X", {stream("s", klv("XXXX", 'c', 1, "abcd00008db42d694ccc418790edff439fe026bf"))});
    declined("end like an Insta360 trailer", recording.Bytes(), "an end that reads as another format's trailer");
  }

  // moov and its tracks.
  declined(
      "metadata atom in udta",
      with([](Recording& r) { r.extra_user_data = atom("meta", std::string(12, '\0')); }),
      "an unexpected 'meta' atom in udta");
  declined(
      "metadata atom in moov",
      with([](Recording& r) { r.extra_movie = atom("meta", std::string(12, '\0')); }),
      "an unexpected 'meta' atom in moov");
  declined(
      "user data in the track",
      with([](Recording& r) { r.extra_track_atoms = atom("udta", atom("FIRM", "x")); }),
      "an unexpected 'udta' atom in a track");
  declined("no GPMF settings", with([](Recording& r) { r.with_settings = false; }), "no GPMF settings");
  declined(
      "moov above the 32 MiB at which ExifTool skips an atom",
      with([](Recording& r) { r.extra_user_data = atom("free", std::string(33u << 20, '\0')); }),
      "an oversized moov atom");
  declined("H.264 video", with([](Recording& r) { r.video_format = "avc1"; }), "video that is not HEVC");
  {
    // ExifTool runs out of memory on this one: four thousand million video samples of one size.
    std::string bytes = good;
    const size_t at = bytes.find("stsz");
    if (expect(at != std::string::npos, "fixture has no video sample sizes"))
      bytes.replace(at + 8, 8, be(4, 4) + be(0xff000001u, 4));
    declined("video samples of one size", bytes, "video samples of one size");
  }
  declined(
      "another metadata format",
      with([](Recording& r) { r.metadata_format = "fdsc"; }),
      "a metadata track that is not GPMF");
  declined("another kind of track", patched("meta", 0, "text"), "an unexpected track type");
  declined("zero time scale", with([](Recording& r) { r.timescale = 0; }), "no media time scale");
  declined("64-bit movie header", patched("mvhd", 4, std::string(1, '\1')), "an unsupported movie header");
  declined("64-bit media header", patched("mdhd", 4, std::string(1, '\1')), "an unsupported media header");
  declined("media header with a flag", patched("mdhd", 7, std::string(1, '\1')), "an unsupported media header");
  declined("movie header with a flag", patched("mvhd", 7, std::string(1, '\1')), "an unsupported movie header");
  declined(
      "sample description of another size",
      patched("gpmd", -1, std::string(1, '\x18')),
      "an unexpected GPMF sample description");
  declined(
      "atom after the sample format", patched("gpmd", 4, be(12, 4) + "keys"), "an unexpected GPMF sample description");
  declined("child atom larger than its parent", patched("mdia", -4, be(0x7fffffff, 4)), "an atom leaves its container");
  declined("atom smaller than its header", patched("iods", -4, be(4, 4)), "an atom leaves its container");
  declined("two sample descriptions", patched("stsd", 8, be(2, 4)), "several sample descriptions");
  declined("another atom beside the sample table", patched("dinf", 0, "meta"), "an unexpected 'meta' atom in minf");
  declined(
      "another atom in the sample table",
      with([](Recording& r) { r.extra_table_atoms = atom("sbgp", std::string(8, '\0')); }),
      "an unexpected 'sbgp' atom in stbl");
  declined(
      "more atoms than a camera writes",
      with([](Recording& r) {
        for (int i = 0; i < 70; ++i)
          r.extra_user_data += atom("free", "");
      }),
      "too many atoms");
  {
    // The GPMF track a second time. Its samples are where the first one's are: mdat comes before moov.
    const size_t at = good.rfind("trak");
    if (expect(at != std::string::npos && at >= 4, "fixture has no track"))
      declined(
          "two GPMF tracks",
          with([&](Recording& r) { r.extra_movie = good.substr(at - 4, be32(good, at - 4)); }),
          "not one video and one GPMF track");
  }
  {
    // The handler after the sample tables: ExifTool needs it before it reaches them.
    std::string bytes = good;
    const size_t media = bytes.rfind("mdia");
    if (expect(media != std::string::npos, "fixture has no media atom")) {
      const size_t handler = media + 4 + be32(bytes, media + 4), tables = handler + be32(bytes, handler);
      const std::string moved = bytes.substr(tables, be32(bytes, tables)) + bytes.substr(handler, tables - handler);
      bytes.replace(handler, moved.size(), moved);
    }
    declined("handler after the sample tables", bytes, "an unexpected media layout");
  }

  // Sample tables that disagree, or point outside the samples.
  declined("sample count beyond the table", patched("stsz", 12, be(5, 4)), "a short sample size table");
  declined("huge sample count", patched("stsz", 12, be(0x7fffffff, 4)), "too many GPMF packets");
  declined("fewer sizes than chunk samples", patched("stsz", 12, be(3, 4)), "more chunk samples than sizes");
  declined("more chunks than offsets", patched("co64", 8, be(400, 4)), "a short offset table");
  declined("fewer chunks than samples", patched("co64", 8, be(3, 4)), "fewer chunk samples than sizes");
  declined("chunk run starting late", patched("stsc", 12, be(2, 4)), "chunk runs out of order");
  declined("empty chunk run", patched("stsc", 16, be(0, 4)), "an empty chunk run");
  declined("fewer times than samples", patched("stts", 12, be(3, 4)), "fewer sample times than samples");
  declined("packet beyond the file", patched("co64", 12, be(0x7fffffffffffull, 8)), "a GPMF packet outside mdat");
  declined("packet outside mdat", patched("co64", 12, be(0, 8)), "a GPMF packet outside mdat");
  declined("oversized packet", patched("stsz", 16, be(0x7fffffff, 4)), "an oversized GPMF packet");
  declined("no sample times", patched("stts", 0, "stss"), "a missing atom");
  declined(
      "two time tables",
      with([](Recording& r) { r.extra_table_atoms = atom("stts", be(0, 4) + be(0, 4)); }),
      "a repeated atom");
  declined(
      "both kinds of chunk offsets",
      with([](Recording& r) { r.extra_table_atoms = atom("stco", be(0, 4) + be(0, 4)); }),
      "not one chunk offset table");
  declined("no chunk offsets", patched("co64", 0, "stss"), "not one chunk offset table");
  declined("more time runs than the table holds", patched("stts", 8, be(500, 4)), "a short time table");
  declined("more chunk runs than the table holds", patched("stsc", 8, be(500, 4)), "a short chunk table");
  declined(
      "packet at the end of the address space",
      patched("co64", 12, be(0xffffffffffffffffull, 8)),
      "a sample offset too large");
  {
    // A size table too short for its own header, in place of the camera's.
    std::string bytes = with([](Recording& r) { r.extra_table_atoms = atom("stsz", be(0, 4)); });
    const size_t added = bytes.rfind("stsz");
    if (expect(added != std::string::npos && added > 0, "fixture has no added size table"))
      bytes = patch(bytes.substr(0, added), "stsz", 0, "stss") + bytes.substr(added);
    declined("size table shorter than its header", bytes, "a field exceeds its container");
  }

  // What one call may read and print: it follows the range asked for, up to a chapter's.
  {
    // Twenty packets of 4 MiB by their sizes. Nothing is read before the sum is known.
    Recording recording = newer_camera();
    recording.packets.assign(20, recording.packets[0]);
    std::string bytes = recording.Bytes();
    const size_t sizes = bytes.rfind("stsz");
    if (expect(sizes != std::string::npos, "fixture has no packet sizes"))
      for (size_t i = 0; i < 20; ++i)
        bytes.replace(sizes + 16 + 4 * i, 4, be(4u << 20, 4));
    declined("more telemetry than a chapter's", bytes, "too much telemetry in the range");
  }
  {
    // A frame at the edge of three packets, the middle one 5 us long, each of 4 MiB by its size: a frame is
    // allowed two. The whole chapter is allowed them, and then finds that they are not in the file.
    Recording recording = newer_camera();
    recording.timescale = 1000000;
    recording.deltas = {1001000, 5, 1001000, 1001000};
    std::string bytes = recording.Bytes();
    const size_t sizes = bytes.rfind("stsz");
    if (expect(sizes != std::string::npos, "fixture has no packet sizes"))
      for (size_t i = 0; i < 3; ++i)
        bytes.replace(sizes + 16 + 4 * i, 4, be(4u << 20, 4));
    declined("more telemetry than a frame's", bytes, "too much telemetry in the range", 1.001, 1.001);
    declined("the same telemetry for the chapter", bytes, "a GPMF packet outside mdat");
  }
  {
    // A hundred packets of 10 ms: more around one frame than a camera writes there. Three seconds may hold them.
    Recording recording = newer_camera();
    recording.packets.assign(100, packet("MISSION 1 PRO", {exposure_stream(exposures(2, 0.01f))}));
    recording.deltas.assign(100, 10);
    const std::string bytes = recording.Bytes();
    declined("a hundred packets around a frame", bytes, "too many GPMF packets around the range", 0.5, 0.5);
    taken("a hundred packets in three seconds", bytes, 0, 3);
    taken("a hundred packets in the chapter", bytes);
  }
  {
    // Two packets of 10000 exposures, about 180 KiB of text each. A frame's document holds one, not both; four
    // seconds' holds both.
    Recording recording = newer_camera();
    recording.packets.assign(2, packet("MISSION 1 PRO", {exposure_stream(exposures(10000, 0.01f))}));
    const std::string bytes = recording.Bytes();
    taken("a long packet for a frame inside it", bytes, 0.5, 0.5);
    declined("two long packets for a frame at their edge", bytes, "too much metadata in the range", 1.001, 1.001);
    taken("two long packets in four seconds", bytes, 0, 4);
  }
  {
    // One packet of 20000 exposures: more text than a frame's packet may give, and a chapter's may.
    Recording recording = newer_camera();
    recording.packets.assign(1, packet("MISSION 1 PRO", {exposure_stream(exposures(20000, 0.01f))}));
    const std::string bytes = recording.Bytes();
    declined("a very long packet for a frame", bytes, "too many tags in a GPMF block", 0.5, 0.5);
    taken("a very long packet for the chapter", bytes);
  }
  {
    // Twenty packets of 60000 exposures, about 1 MiB of text each: more than the 16 MiB a chapter's document may
    // take.
    Recording recording = newer_camera();
    recording.packets.assign(20, packet("MISSION 1 PRO", {exposure_stream(exposures(60000, 0.01f))}));
    declined("more text than a chapter's", recording.Bytes(), "too much metadata in the range");
  }

  // Camera settings.
  declined("no frame rate setting", with([](Recording& r) { r.settings.with_rate = false; }), "no GPMF frame rate");
  declined(
      "non-ASCII model", with([](Recording& r) { r.settings.model = "HERO\xc3\xa9"; }), "text that JSON would escape");
  declined(
      "model that JSON prints as a boolean",
      with([](Recording& r) { r.settings.model = "True"; }),
      "text that JSON prints as a boolean");
  declined("quoted firmware", with([](Recording& r) { r.firmware = "H26\"01"; }), "text that JSON would escape");
  declined(
      "firmware atom with a terminator",
      with([](Recording& r) { r.firmware = std::string("H26.01\0", 7); }),
      "text that JSON would escape");
  declined("empty serial number", with([](Recording& r) { r.settings.serial = ""; }), "empty or oversized text");
  declined(
      "repeated setting",
      with([](Recording& r) { r.settings.extra = klv("PTSH", 'c', 1, "LOW"); }),
      "a repeated camera setting");
  declined(
      "setting as a list of strings",
      with([](Recording& r) {
        r.settings_override =
            nest("DEVC", klv("VFPS", 'L', 4, be(60000, 4) + be(1001, 4)) + klv("PTSH", 'c', 4, 2, "HIGHLOW"));
      }),
      "a setting that is not one string");
  declined(
      "frame rate as one number",
      with([](Recording& r) { r.settings_override = nest("DEVC", klv("VFPS", 'L', 4, be(60, 4))); }),
      "an unexpected frame rate layout");
  declined(
      "scaled setting",
      with([](Recording& r) {
        r.settings_override =
            nest("DEVC", klv("SCAL", 'l', 4, be(10, 4)) + klv("VFPS", 'L', 4, be(60000, 4) + be(1001, 4)));
      }),
      "a scaled setting");
  declined(
      "telemetry among the settings",
      with([](Recording& r) { r.settings.extra = klv("ISOE", 'S', 2, integers(std::vector<uint16_t>{100}, 2)); }),
      "telemetry in the camera settings");

  // Telemetry packets.
  declined("settings in a packet", with_stream(klv("MINF", 'c', 1, "HERO")), "camera settings in a telemetry packet");
  declined(
      "exposure as doubles", with_stream(klv("SHUT", 'd', 8, std::string(16, '\0'))), "an unexpected exposure layout");
  declined("ISO as bytes", with_stream(klv("ISOE", 'B', 1, "abc")), "an unexpected ISO layout");
  declined(
      "scaled exposure",
      with_stream(klv("SCAL", 'l', 4, be(1000, 4)) + klv("SHUT", 'f', 4, floats({1.0f}))),
      "a scaled telemetry value");
  declined("infinite exposure", with_packet(packet("X", {exposure_stream({INFINITY})})), "a value is not finite");
  declined("Karma GPS", with_stream(klv("GLPI", 'l', 4, be(1, 4))), "a Karma GPS stream");
  // A scale that is zero, or not stored as a number, is declined wherever the reader comes to it: it does not work
  // out what ExifTool does with it. ExifTool divides the values of a container's last record by the container's
  // scales when it has a tag for that record, and stops with "Illegal division by zero" when one it divides by is
  // zero. It stops on the first and the last of these three. It reads the second, whose text Perl takes for the
  // number 1000.
  const std::string zero_face_scale = with_packet(packet("X", {face_stream({1, 1, 1, 0, 65535, 65535, 65535, 1, 1})}));
  const std::string text_scale = with_stream(klv("SCAL", 'c', 1, "1000") + klv("GYRO", 's', 2, be(5, 2)));
  const std::string zero_gps_scale = with_packet(packet("X", {gps9_stream(fixes(0, 2), {1, 1, 1, 0, 1, 1, 1, 1, 1})}));
  declined("zero among another stream's scales", zero_face_scale, "a scale that is zero or not a number");
  declined("scale as text", text_scale, "a scale that is zero or not a number");
  declined("GPS9 with a zero scale", zero_gps_scale, "a scale that is zero or not a number");
  expect(
      exiftool_error(zero_face_scale).find("Illegal division by zero") != std::string::npos &&
          exiftool_error(zero_gps_scale).find("Illegal division by zero") != std::string::npos,
      "ExifTool stops with a division by zero on a zero scale it divides by");
  expect(exiftool_error(text_scale).empty(), "ExifTool reads a scale stored as the text of a number");
  declined(
      "GPS9 with five scales",
      with_packet(packet("X", {gps9_stream(fixes(0, 2), kScale5)})),
      "an unexpected GPS scale");
  declined(
      "GPS9 before 1970",
      with_packet(packet("X", {gps9_stream({{0, 0, 0, 0, 0, -20000, 0, 0, 0}})})),
      "a GPS time outside 1970-2099");
  declined(
      "GPS9 with another structure",
      with_stream(
          klv("TYPE", 'c', 9, 1, "llllllLSS") + klv("SCAL", 'l', 4, integers(kScale9, 4)) +
          klv("GPS9", '?', 32, 1, std::string(32, '\1'))),
      "an unexpected GPS9 layout");
  declined(
      "GPS9 that is not the last record",
      with_stream(
          klv("TYPE", 'c', 9, 1, "lllllllSS") + klv("SCAL", 'l', 4, integers(kScale9, 4)) +
          klv("GPS9", '?', 32, 1, std::string(32, '\1')) + klv("GPSA", 'F', 4, 1, "MSLV")),
      "a GPS stream that is not scaled");
  declined(
      "GPS5 as 16-bit values",
      with_stream(klv("SCAL", 'l', 4, integers(kScale5, 4)) + klv("GPS5", 's', 10, 1, std::string(10, '\1'))),
      "an unexpected GPS5 layout");
  declined(
      "GPS time that is not a date",
      with_packet(packet("X", {gps5_stream(fixes(0, 2), 3, 200, "2503012325AB.599")})),
      "an unexpected GPS time");
  declined(
      "GPS fix as two values", with_stream(klv("GPSF", 'L', 4, be(3, 4) + be(3, 4))), "an unexpected GPS fix layout");
  declined(
      "GPS time as characters",
      with_stream(klv("GPSU", 'c', 16, 1, "260104102030.599")),
      "an unexpected GPS time layout");
  declined(
      "GPS precision as a 32-bit value",
      with_stream(klv("GPSP", 'L', 4, be(100, 4))),
      "an unexpected GPS precision layout");
  declined(
      "more GPS fixes than a packet may give tags",
      with_packet(packet("X", {gps9_stream(fixes(0, 2341))})),
      "too many tags in a GPMF block");
  declined(
      "record leaving its container",
      with_packet(nest("DEVC", klv("SHUT", 'f', 4, 9, floats({1.0f})))),
      "a GPMF record leaves its container");
  declined(
      "unexpected key bytes",
      with_packet(nest("DEVC", klv("SH\x01T", 'f', 4, floats({1.0f})))),
      "an unexpected GPMF key");
  declined(
      "container with a value type",
      with_packet(klv("DEVC", 'c', 1, klv("SHUT", 'f', 4, floats({1.0f})))),
      "a container with a value type");
  {
    std::string deep = klv("SHUT", 'f', 4, floats({1.0f}));
    for (int i = 0; i < 8; ++i)
      deep = nest("STRM", deep);
    declined("deep nesting", with_packet(deep), "GPMF nested too deeply");
  }
  // Bytes 21 to 26 of the packet as a Kingslim dashcam writes them.
  declined(
      "packet read as another camera's",
      with_packet(nest("DEVC", klv("DVID", 'L', 4, be(1, 4)) + std::string("X\0\0\0ANE\0", 8) + std::string(64, 'a'))),
      "a packet ExifTool reads as another camera's");
  // A first packet without the stream that later packets hold twice: which copy ExifTool keeps depends on
  // packets outside the range.
  {
    Recording recording = older_camera();
    recording.packets[0] = packet("HERO11 Black", {exposure_stream(exposures(30, 0.004f))});
    declined(
        "repeated tags that the first packet does not have", recording.Bytes(), "a repeated tag first found elsewhere");
  }
}

// What the reader does not read, it does not check. ExifTool reads every packet and stops for the whole file when it
// divides by a zero scale in one of them, which today leaves that chapter's stills without EXIF. The reader reads the
// packets a frame in the range can fall into, none of which has no duration, and the track's first packet when one of
// those repeats a tag. A zero scale in a packet it does not read changes nothing: it gives what ExifTool gives for
// the same recording without the fault. No packet of the recordings here repeats a tag, so the first packet is not
// read for a frame of another.
void test_unread_faults() {
  const std::string fault = packet("MISSION 1 PRO", {face_stream({1, 1, 1, 0, 65535, 65535, 65535, 1, 1})});
  {
    Recording sound = newer_camera(), faulty = newer_camera();
    sound.packets.push_back(packet("MISSION 1 PRO", {gyro_stream()}));
    faulty.packets.push_back(fault);
    sound.deltas = faulty.deltas = {1001, 1001, 1001, 1001, 0};
    agrees_with_exiftool("a packet of no duration", sound.Bytes());
    expect(
        compare_with_exiftool("a zero scale in a packet of no duration", faulty.Bytes(), nullptr) ==
            Outcome::kExifToolStopped,
        "ExifTool stops on a zero scale in a packet of no duration, and the reader takes the recording");
    const TemporaryFile sound_file(sound.Bytes()), faulty_file(faulty.Bytes());
    const auto expected = ReadGoproRangeMetadata(sound_file.path(), 0, kWholeChapter);
    const auto actual = ReadGoproRangeMetadata(faulty_file.path(), 0, kWholeChapter);
    if (expect(
            expected.ok() && expected->has_value() && actual.ok() && actual->has_value(),
            "the reader takes a recording with a packet of no duration")) {
      const auto a = ordered((**actual).samples()), b = ordered((**expected).samples());
      expect(
          (**actual).camera() == (**expected).camera() && a.size() == b.size() &&
              std::equal(a.begin(), a.end(), b.begin(), same),
          "a fault in a packet of no duration does not change what the reader gives");
    }
  }
  {
    Recording recording = newer_camera();
    recording.packets[3] = fault;
    const TemporaryFile file(recording.Bytes());
    expect(
        decline_reason(file.path()) == "a scale that is zero or not a number",
        "the whole chapter includes the faulty packet and is left to ExifTool");
    expect(absl::IsInternal(exiftool_json(file.path()).status()), "ExifTool stops on a zero scale");
    const auto frame = ReadGoproRangeMetadata(file.path(), 0.5, 0.5);
    expect(
        frame.ok() && frame->has_value() && (**frame).ForFrame(0.5).value_or(Tags{}).count("ISO") == 1,
        "a frame of another packet is read all the same");
  }
}

// Whatever the bytes, the reader returns: a value, nothing, or a status. Run under a sanitizer this also shows that
// it stays inside its buffers.
void test_damaged() {
  const std::string good = older_camera().Bytes();
  const size_t media_end = good.rfind("moov") - 4;
  std::mt19937 random(20261212);
  size_t read = 0, left = 0, errors = 0;
  const auto run = [&](const std::string& bytes) {
    const TemporaryFile file(bytes);
    for (const auto& range : {std::pair<double, double>{0, kWholeChapter}, {1.2, 1.3}}) {
      const auto result = ReadGoproRangeMetadata(file.path(), range.first, range.second);
      ++(result.ok() ? (result->has_value() ? read : left) : errors);
    }
  };
  for (int i = 0; i < 1500; ++i) {
    std::string bytes = good;
    // Mostly in moov and the packets, where every byte is read.
    const size_t at = (i % 4 == 0 ? random() % media_end : media_end + random() % (bytes.size() - media_end));
    switch (i % 5) {
      case 0:
        bytes[at] = static_cast<char>(random());
        break;
      case 1:
        bytes[at] = static_cast<char>(bytes[at] ^ (1 << (random() % 8)));
        break;
      case 2:
        bytes.replace(
            at,
            std::min<size_t>(4, bytes.size() - at),
            std::string("\xff\xff\xff\xff", 4),
            0,
            std::min<size_t>(4, bytes.size() - at));
        break;
      case 3:
        bytes.resize(at);
        break;
      default:
        bytes.replace(
            at,
            std::min<size_t>(4, bytes.size() - at),
            std::string(4, '\0'),
            0,
            std::min<size_t>(4, bytes.size() - at));
        break;
    }
    run(bytes);
  }
  std::cerr << "damaged recordings: " << read << " read, " << left << " left to ExifTool, " << errors << " errors\n";
  expect(left > 0 && errors == 0, "damage is declined, not reported as a read error");
}

// ---- randomly filled recordings ---------------------------------------------------------------------------------

Recording random_recording(std::mt19937& random) {
  const auto pick = [&](int64_t low, int64_t high) {
    return static_cast<int64_t>(low + static_cast<int64_t>(random() % static_cast<uint64_t>(high - low + 1)));
  };
  const auto word = [&](size_t max) {
    // Printable ASCII but for the two characters JSON escapes; digits and signs often, to make numbers.
    static const char number_like[] = "0123456789.+-eE ";
    std::string value;
    const size_t length = static_cast<size_t>(pick(1, static_cast<int64_t>(max)));
    const bool numeric = pick(0, 3) == 0;
    for (size_t i = 0; i < length; ++i) {
      char c = numeric ? number_like[random() % (sizeof(number_like) - 1)] : static_cast<char>(pick(0x20, 0x7e));
      if (c == '"' || c == '\\')
        c = '_';
      value += c;
    }
    return value;
  };
  const auto any_float = [&]() {
    for (;;) {
      const uint32_t bits = random();
      float value;
      std::memcpy(&value, &bits, sizeof(value));
      if (std::isfinite(value))
        return value;
    }
  };
  const auto any_fix = [&]() {
    return Fix{
        static_cast<int32_t>(random()),
        static_cast<int32_t>(random()),
        static_cast<int32_t>(random()),
        static_cast<int32_t>(pick(0, 1) ? random() : pick(0, 400000)),
        static_cast<int32_t>(random()),
        static_cast<int32_t>(pick(0, 30000)),
        static_cast<int32_t>(pick(0, 86399999)),
        static_cast<uint16_t>(random()),
        static_cast<uint16_t>(pick(0, 3))};
  };
  Recording recording;
  const int64_t camera = pick(0, 2); // GPS9 alone, GPS5 and GPS9, GPS5 alone
  const bool older = camera != 0, newer = camera != 2;
  recording.settings.model = word(20);
  recording.settings.serial = word(14);
  recording.settings.firmware = word(15);
  recording.settings.white_balance = pick(0, 2) ? word(8) : "AUTO";
  recording.settings.sharpness = pick(0, 2) ? word(6) : "HIGH";
  recording.settings.exposure_compensation = pick(0, 2) ? word(6) : "-0.5";
  recording.settings.rate = static_cast<uint32_t>(random());
  recording.settings.rate_base = static_cast<uint32_t>(random());
  recording.firmware = pick(0, 4) ? word(15) : "";
  recording.lens = pick(0, 4) ? word(16) : "";
  recording.created = pick(0, 9) ? static_cast<uint32_t>(random()) : 0;
  recording.timescale = static_cast<uint32_t>(pick(0, 3) ? pick(1, 100000) : 1000);
  recording.per_chunk = static_cast<unsigned>(pick(1, 3));
  recording.wide_offsets = pick(0, 1) == 1;
  recording.empty_time_run = pick(0, 5) == 0;
  recording.leading_free = pick(0, 1) == 1;
  // Scales other than the camera's, sometimes.
  std::vector<int32_t> scale9 = kScale9, scale5 = kScale5;
  if (pick(0, 3) == 0)
    for (auto& scale : scale9)
      scale = static_cast<int32_t>(pick(0, 1) ? pick(1, 100000000) : -pick(1, 1000));
  if (pick(0, 3) == 0)
    for (auto& scale : scale5)
      scale = static_cast<int32_t>(pick(0, 1) ? pick(1, 100000000) : -pick(1, 1000));
  const int packets = static_cast<int>(pick(1, 5));
  for (int i = 0; i < packets; ++i) {
    std::vector<std::string> streams{gyro_stream()};
    if (pick(0, 9)) {
      std::vector<float> seconds;
      for (int64_t n = pick(1, 40); n > 0; --n)
        seconds.push_back(any_float());
      streams.push_back(exposure_stream(seconds));
    }
    if (pick(0, 9)) {
      std::vector<uint16_t> values;
      for (int64_t n = pick(1, 40); n > 0; --n)
        values.push_back(static_cast<uint16_t>(random()));
      streams.push_back(iso_stream(values));
    }
    // The first packet always has both GPS streams, so that every later repeat can be decided.
    if (older && (i == 0 || pick(0, 5))) {
      std::vector<Fix> rows;
      for (int64_t n = pick(1, 12); n > 0; --n)
        rows.push_back(any_fix());
      // yymmddhhmmss.sss
      const auto digits = [&](int64_t low, int64_t high, size_t width) {
        std::string text = std::to_string(pick(low, high));
        return std::string(width - text.size(), '0') + text;
      };
      const std::string stamp = digits(0, 99, 2) + digits(1, 12, 2) + digits(1, 28, 2) + digits(0, 23, 2) +
          digits(0, 59, 2) + digits(0, 59, 2) + "." + digits(0, 999, 3);
      streams.push_back(
          gps5_stream(rows, static_cast<uint32_t>(pick(0, 3)), static_cast<uint16_t>(random()), stamp, scale5));
    }
    if (newer && (i == 0 || pick(0, 5))) {
      std::vector<Fix> rows;
      for (int64_t n = pick(1, 12); n > 0; --n)
        rows.push_back(any_fix());
      streams.push_back(gps9_stream(rows, scale9));
    }
    recording.packets.push_back(pick(0, 15) ? packet(recording.settings.model, streams) : std::string());
    recording.deltas.push_back(static_cast<uint32_t>(pick(0, 9) ? pick(1, 5000) : 0));
  }
  return recording;
}

// What a comparing mode exits with. ExifTool stopping on a recording the reader took is not a difference: it is a
// fault in a packet the reader had no reason to read (docs/calibration-frame-exif.md), or a hole in what the reader
// checks, and somebody has to look which.
int exit_code(int failures_before, size_t stopped) {
  return g_failures != failures_before ? 1 : stopped ? 4 : 0;
}

// A recording the reader leaves to ExifTool is not a difference, but most must be compared.
int run_random(int count, uint32_t seed) {
  const QuietStdout quiet;
  const int failures_before = g_failures;
  std::mt19937 random(seed);
  size_t frames = 0, agreed = 0, left = 0, stopped = 0;
  for (int i = 0; i < count; ++i) {
    const std::string name = "random recording " + std::to_string(i) + " of seed " + std::to_string(seed);
    std::string stopped_with;
    const Outcome outcome = compare_with_exiftool(name, random_recording(random).Bytes(), &frames, &stopped_with);
    agreed += outcome == Outcome::kAgreed;
    left += outcome == Outcome::kLeftToExifTool;
    stopped += exiftool_stopped(name, outcome, stopped_with);
  }
  std::cerr << "random recordings, seed " << seed << ": " << agreed << " of " << count << " agree with ExifTool on "
            << frames << " frames, " << left << " left to ExifTool, " << stopped << " where ExifTool stopped, "
            << count - agreed - left - stopped << " differ\n";
  expect(agreed * 2 >= static_cast<size_t>(count), "most random recordings must be compared");
  return exit_code(failures_before, stopped);
}

// Damaged copies of the two cameras' recordings: whatever the reader still takes must still be what ExifTool gives.
// This looks for a way to change ExifTool's answer that the reader does not notice.
int run_damaged(int count, uint32_t seed) {
  const QuietStdout quiet;
  const int failures_before = g_failures;
  const std::string bases[] = {newer_camera().Bytes(), older_camera().Bytes()};
  std::mt19937 random(seed);
  size_t frames = 0, agreed = 0, left = 0, stopped = 0, differ = 0;
  for (int i = 0; i < count; ++i) {
    std::string bytes = bases[random() % 2];
    const size_t at = random() % bytes.size();
    const size_t run = std::min<size_t>(4, bytes.size() - at);
    const unsigned kind = random() % 6;
    switch (kind) {
      case 0:
        bytes[at] = static_cast<char>(random());
        break;
      case 1:
        bytes[at] = static_cast<char>(bytes[at] ^ (1 << (random() % 8)));
        break;
      case 2:
        bytes.replace(at, run, std::string(run, '\xff'));
        break;
      case 3:
        bytes.replace(at, run, std::string(run, '\0'));
        break;
      case 4:
        bytes[at] = static_cast<char>(bytes[at] + 1);
        break;
      default:
        bytes.replace(at, run, bytes.substr(random() % (bytes.size() - run), run)); // bytes from elsewhere
        break;
    }
    const int before = g_failures;
    const std::string name = "damage " + std::to_string(i) + " of seed " + std::to_string(seed) + " (kind " +
        std::to_string(kind) + " at byte " + std::to_string(at) + " of " + std::to_string(bytes.size()) + ")";
    std::string stopped_with;
    const Outcome outcome = compare_with_exiftool(name, bytes, &frames, &stopped_with);
    agreed += outcome == Outcome::kAgreed;
    left += outcome == Outcome::kLeftToExifTool;
    stopped += exiftool_stopped(name, outcome, stopped_with);
    differ += g_failures != before;
  }
  std::cerr << "damaged recordings, seed " << seed << ": " << agreed << " of " << count
            << " still agree with ExifTool on " << frames << " frames, " << left << " left to ExifTool, " << stopped
            << " where ExifTool stopped, " << differ << " differ\n";
  return exit_code(failures_before, stopped);
}

// ---- real recordings --------------------------------------------------------------------------------------------

std::string read_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int run_compare(const std::vector<std::string>& arguments) {
  std::filesystem::path video, cache;
  bool full = false;
  size_t probes = 20000;
  std::vector<double> times;
  for (size_t i = 0; i < arguments.size(); ++i) {
    if (arguments[i] == "--reference" && i + 1 < arguments.size())
      cache = arguments[++i];
    else if (arguments[i] == "--probes" && i + 1 < arguments.size())
      probes = std::stoul(arguments[++i]);
    else if (arguments[i] == "--full")
      full = true;
    else if (video.empty())
      video = arguments[i];
    else
      times.push_back(std::stod(arguments[i]));
  }
  if (video.empty() || (times.empty() && !full)) {
    std::cerr << "usage: --compare VIDEO [--reference CACHE.json] [--full [--probes N]] SECONDS...\n";
    return 2;
  }
  std::string json;
  if (!cache.empty() && std::filesystem::exists(cache)) {
    json = read_file(cache);
  } else {
    const auto start = std::chrono::steady_clock::now();
    const auto output = exiftool_json(video);
    if (!output.ok()) {
      std::cerr << output.status() << "\n";
      return 2;
    }
    json = *output;
    std::cout << "ExifTool read " << video.string() << " in "
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << " s\n";
    if (!cache.empty())
      std::ofstream(cache, std::ios::binary).write(json.data(), static_cast<std::streamsize>(json.size()));
  }
  const auto reference = exiftool_metadata(video, json);
  if (!reference.ok()) {
    std::cerr << reference.status() << "\n";
    return 2;
  }
  bool different = false, left = false;
  std::cout.precision(12);
  for (const double seconds : times) {
    const auto start = std::chrono::steady_clock::now();
    const auto native = ReadGoproRangeMetadata(video, seconds, seconds);
    const double milliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (!native.ok()) {
      std::cerr << native.status() << "\n";
      return 2;
    }
    const auto expected = ForFrame(*reference, seconds);
    std::cout << video.filename().string() << " at " << seconds << " s (native read " << milliseconds << " ms)\n";
    if (!native->has_value()) {
      std::cout << "  left to ExifTool\n  ExifTool:\n" << describe(expected);
      left = true;
      continue;
    }
    const auto tags = (**native).ForFrame(seconds).value_or(Tags{});
    std::cout << "  native:\n" << describe(tags) << "  ExifTool:\n" << describe(expected);
    std::cout << (tags == expected ? "  identical (" : "  DIFFERENT (") << tags.size() << " tags)\n";
    different |= tags != expected;
  }
  if (full) {
    const auto start = std::chrono::steady_clock::now();
    const auto native = ReadGoproRangeMetadata(video, 0, kWholeChapter);
    const double milliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (!native.ok()) {
      std::cerr << native.status() << "\n";
      return 2;
    }
    if (!native->has_value()) {
      std::cout << video.filename().string() << ": whole chapter left to ExifTool\n";
      left = true;
    } else {
      const std::string differences = difference(**native, *reference);
      std::cout << video.filename().string() << ": whole chapter, " << (**native).camera().size()
                << " camera fields and " << (**native).samples().size() << " samples (native read " << milliseconds
                << " ms): " << (differences.empty() ? "identical" : "DIFFERENT") << "\n"
                << differences;
      different |= !differences.empty();
    }
    // The frames and ranges, also of a chapter with more telemetry than one call may read, when the reader takes
    // frames of this file at all.
    const QuietStdout quiet;
    const auto any = ReadGoproRangeMetadata(video, 0, 0);
    if (any.ok() && any->has_value()) {
      // Every packet edge, GPS fix edge and middle, each read on its own as calibration reads one frame.
      size_t frames = 0, wrong = 0;
      const std::vector<double> probed = probe_times(*reference, probes);
      for (const double seconds : probed) {
        const auto one = ReadGoproRangeMetadata(video, seconds, seconds);
        ++frames;
        if (!one.ok() || !one->has_value() || (**one).ForFrame(seconds) != ForFrame(*reference, seconds)) {
          if (++wrong <= 3)
            std::cerr << "  frame at " << seconds << " s DIFFERENT\n";
        }
      }
      std::cerr << video.filename().string() << ": " << frames << " single-frame reads at packet and fix edges, "
                << wrong << " different\n";
      different |= wrong != 0;
      // Ranges as a writer asks for them: the span of a few frames, a second, and up to two minutes, from places
      // spread over the chapter, each compared at the probed times inside it and at its two ends.
      double end = 0;
      for (const auto& sample : reference->samples)
        end = std::max(end, sample.seconds + sample.duration);
      size_t ranges = 0, range_frames = 0, range_wrong = 0;
      for (const double length : {0.05, 1.0, 5.0, 30.0, 120.0})
        for (const double place : {0.0, 0.11, 0.37, 0.5, 0.73, 0.999}) {
          const double first = std::max(0.0, place * end - length / 2), last = first + length;
          const auto range = ReadGoproRangeMetadata(video, first, last);
          ++ranges;
          if (!range.ok() || !range->has_value()) {
            if (++range_wrong <= 3)
              std::cerr << "  range " << first << " to " << last << " s NOT READ\n";
            continue;
          }
          std::vector<double> inside{first, last};
          for (const double seconds : probed)
            if (seconds >= first && seconds <= last)
              inside.push_back(seconds);
          for (const double seconds : inside) {
            ++range_frames;
            if ((**range).ForFrame(seconds) != ForFrame(*reference, seconds) && ++range_wrong <= 3)
              std::cerr << "  frame at " << seconds << " s of the range " << first << " to " << last
                        << " s DIFFERENT\n";
          }
        }
      std::cerr << video.filename().string() << ": " << ranges << " ranges of 0.05 to 120 s, " << range_frames
                << " frames in them, " << range_wrong << " different\n";
      different |= range_wrong != 0;
    }
  }
  return different ? 1 : left ? 3 : 0;
}

int run_time(const std::vector<std::string>& arguments) {
  if (arguments.size() < 2) {
    std::cerr << "usage: --time VIDEO SECONDS [REPEATS] [--evict]\n";
    return 2;
  }
  const std::filesystem::path video = arguments[0];
  const double seconds = std::stod(arguments[1]);
  int repeats = 1;
  bool evict = false;
  for (size_t i = 2; i < arguments.size(); ++i) {
    if (arguments[i] == "--evict")
      evict = true;
    else
      repeats = std::stoi(arguments[i]);
  }
  if (evict) {
    // Advice only: the kernel drops what it can of this file's cached pages.
    const int fd = open(video.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0 || posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED) != 0)
      std::cerr << "cannot evict cached pages\n";
    if (fd >= 0)
      close(fd);
  }
  std::cout.precision(4);
  for (int i = 0; i < repeats; ++i) {
    const auto start = std::chrono::steady_clock::now();
    const auto native = ReadGoproRangeMetadata(video, seconds, seconds);
    const double milliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (!native.ok()) {
      std::cerr << native.status() << "\n";
      return 2;
    }
    std::cout << "read " << i + 1 << ": " << milliseconds << " ms, "
              << (native->has_value() ? std::to_string((**native).ForFrame(seconds).value_or(Tags{}).size()) + " tags"
                                      : std::string("left to ExifTool"))
              << "\n";
  }
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  std::string error;
  const std::unique_ptr<bazel::tools::cpp::runfiles::Runfiles> runfiles(
      bazel::tools::cpp::runfiles::Runfiles::Create(argv[0], &error));
  if (runfiles)
    g_exiftool = runfiles->Rlocation("exiftool/exiftool");
  if (const char* override_path = std::getenv("HSTREAM_TEST_EXIFTOOL"))
    g_exiftool = override_path;
  const std::vector<std::string> arguments(argv + std::min(argc, 2), argv + argc);
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "--compare")
    return run_compare(arguments);
  if (mode == "--time")
    return run_time(arguments);
  if (mode == "--damaged")
    return run_damaged(
        arguments.empty() ? 200 : std::stoi(arguments[0]),
        arguments.size() > 1 ? static_cast<uint32_t>(std::stoul(arguments[1])) : 1);
  if (mode == "--random")
    return run_random(
        arguments.empty() ? 20 : std::stoi(arguments[0]),
        arguments.size() > 1 ? static_cast<uint32_t>(std::stoul(arguments[1])) : 1);
  if (!mode.empty()) {
    std::cerr << "unknown mode " << mode << "\n";
    return 2;
  }
  if (g_exiftool.empty() || !hm::findExecutable("perl", {"PATH"})) {
    std::cerr << "this test compares with the pinned ExifTool and needs perl on PATH\n";
    return 1;
  }
  {
    const QuietStdout quiet;
    test_agreement();
    test_selection();
    test_declined();
    test_unread_faults();
    test_damaged();
  }
  // With these seeds ExifTool reads every recording the reader takes.
  expect(run_random(6, 20261212) != 4, "ExifTool must read the random recordings the reader takes");
  expect(run_damaged(40, 20261212) != 4, "ExifTool must read the damaged recordings the reader takes");
  if (g_failures)
    std::cerr << g_failures << " checks failed\n";
  return g_failures ? 1 : 0;
}
