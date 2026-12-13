#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// GoPro chapters for tests: recordings built here byte by byte and laid out like a camera's, with the GPMF settings
// and telemetry that frame_exif::ReadGoproRangeMetadata and the pinned ExifTool both read. No camera footage is
// involved: the atoms' payloads are structure only, and the picture and sound samples are placeholders.
// gopro_frame_metadata_test compares the two readers on these recordings and on variations of them; the tests of
// the frame EXIF writer and of calibration's stills tag stills from the newer camera's.
namespace hm::stitching::test::gopro {

// ---- bytes -----------------------------------------------------------------------------------------------------

inline std::string be(uint64_t value, size_t width) {
  std::string bytes;
  for (size_t i = 0; i < width; ++i)
    bytes += static_cast<char>(value >> (8 * (width - 1 - i)));
  return bytes;
}
inline uint32_t be32(const std::string& bytes, size_t at) {
  uint32_t value = 0;
  for (size_t i = 0; i < 4; ++i)
    value = (value << 8) | static_cast<unsigned char>(bytes.at(at + i));
  return value;
}
inline std::string hex(const std::string& digits) {
  std::string bytes;
  for (size_t i = 0; i + 1 < digits.size(); i += 2)
    bytes += static_cast<char>(std::stoi(digits.substr(i, 2), nullptr, 16));
  return bytes;
}
inline std::string atom(const std::string& type, const std::string& payload) {
  return be(payload.size() + 8, 4) + type + payload;
}
inline std::string wide_atom(const std::string& type, const std::string& payload) {
  return be(1, 4) + type + be(payload.size() + 16, 8) + payload;
}

// One GPMF record: key, type, sample size, repeat, payload padded to four bytes.
inline std::string klv(const std::string& key, char type, unsigned width, unsigned count, std::string payload) {
  payload.resize((payload.size() + 3) & ~size_t(3));
  return key + type + be(width, 1) + be(count, 2) + payload;
}
inline std::string klv(const std::string& key, char type, unsigned width, const std::string& payload) {
  return klv(key, type, width, static_cast<unsigned>(payload.size() / width), payload);
}
inline std::string nest(const std::string& key, const std::string& records) {
  return records.size() <= 65535 ? klv(key, '\0', 1, static_cast<unsigned>(records.size()), records)
                                 : klv(key, '\0', 4, static_cast<unsigned>(records.size() / 4), records);
}
inline std::string floats(const std::vector<float>& values) {
  std::string bytes;
  for (const float value : values) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    bytes += be(bits, 4);
  }
  return bytes;
}
template <typename Values>
inline std::string integers(const Values& values, size_t width) {
  std::string bytes;
  for (const auto value : values)
    bytes += be(static_cast<uint64_t>(static_cast<int64_t>(value)), width);
  return bytes;
}

// ---- GPMF streams as the cameras write them --------------------------------------------------------------------

inline std::string stream(const std::string& name, const std::string& records) {
  return nest(
      "STRM",
      klv("STMP", 'J', 8, be(1049526, 8)) + klv("TSMP", 'L', 4, be(60, 4)) +
          klv("STNM", 'c', static_cast<unsigned>(name.size()), 1, name) + records);
}
inline std::string exposure_stream(const std::vector<float>& seconds) {
  return stream("Exposure time (shutter speed)", klv("SIUN", 'c', 1, 1, "s") + klv("SHUT", 'f', 4, floats(seconds)));
}
inline std::string iso_stream(const std::vector<uint16_t>& values) {
  return stream("Sensor ISO", klv("ISOE", 'S', 2, integers(values, 2)));
}

struct Fix {
  int32_t latitude, longitude, altitude, speed, speed3d, days, milliseconds;
  uint16_t dop, fix;
};
inline const std::vector<int32_t> kScale9{10000000, 10000000, 1000, 1000, 100, 1, 1000, 100, 1};
inline const std::vector<int32_t> kScale5{10000000, 10000000, 1000, 1000, 100};

inline std::string gps9_stream(const std::vector<Fix>& fixes, const std::vector<int32_t>& scale = kScale9) {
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
inline std::string gps5_stream(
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
inline std::string face_stream(const std::vector<uint16_t>& scale = {1, 1, 1, 65535, 65535, 65535, 65535, 1, 1}) {
  return stream(
      "Face Coordinates and details",
      klv("TYPE", 'c', 9, 1, "BBSSSSSBB") + klv("SCAL", 'S', 2, integers(scale, 2)) + klv("PRJT", 'F', 4, 1, "GPRO") +
          klv("FACE", '?', 14, 2, std::string(28, '\x21')));
}
inline std::string gyro_stream() {
  return stream(
      "Gyroscope",
      klv("SIUN", 'c', 5, 1, "rad/s") + klv("SCAL", 's', 2, be(939, 2)) +
          klv("GYRO", 's', 6, integers(std::vector<int16_t>{-5, 1, 13, 7, -3, -10}, 2)));
}
inline std::string packet(const std::string& model, const std::vector<std::string>& streams) {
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
inline constexpr char kMovieHeader[] =
    "00000000e57c8525e57c85250000ea6002bfd4000001000001000000000000000000000000010000000000000000000000000000"
    "000100000000000000000000000000004000000000000000000000000000000000000000000000000000000000000005";
inline constexpr char kObjectDescriptor[] = "000000001080808007004fffff0000ff";
// For the video, audio, time code and GPMF tracks, in that order.
inline constexpr const char* kTrackHeaders[] = {
    "0000000fe57c8525e57c8525000000010000000002bfd40000000000000000000000000000000000000100000000000000000000"
    "0000000000010000000000000000000000000000400000001e00000010e00000",
    "0000000fe57c8525e57c8525000000020000000002bfd40000000000000000000000000100640000000100000000000000000000"
    "0000000000010000000000000000000000000000400000000000000000000000",
    "0000000fe57c8525e57c8525000000030000000002bfd40000000000000000000000000000000000000100000000000000000000"
    "0000000000010000000000000000000000000000400000000000000000000000",
    "0000000fe57c8525e57c8525000000040000000002bfd40000000000000000000000000000000000000100000000000000000000"
    "0000000000010000000000000000000000000000400000000000000000000000"};
inline constexpr const char* kMediaHeaders[] = {
    "00000000e57c8525e57c85250000ea6002bfd40000000000",
    "00000000e57c8525e57c85250000bb80023310007fff0000",
    "00000000e57c8525e57c85250000ea6002bfd40000000000",
    "00000000e57c8525e57c8525000003e8000bbb0000000000"};
inline constexpr const char* kHandlers[] = {
    "000000006d686c7276696465000000000000000000000000476f50726f20482e323635000000",
    "000000006d686c72736f756e000000000000000000000000476f50726f204141430000000000",
    "000000006d686c72746d6364000000000000000000000000476f50726f205443440000000000",
    "000000006d686c726d657461000000000000000000000000476f50726f204d45540000000000"};
inline constexpr const char* kDescriptions[] = {
    "0000000000000001000000d3687663310000000000000001000000000000000000000000000000001e0010e00048000000480000"
    "00000000000113476f50726f20482e32363520656e636f6465720000000000000000000000000018ffff0000007d687663430102"
    "20000000000000000000b4f000fcfdfafa00000f03a00001002140010c01ffff022000000300000300000300000300b4ac0c0000"
    "0fa00003a89140a100010027420101022000000300000300000300000300b4a000f008004384d96b924c9ae59602dc04040402a2"
    "000100074401e0769b0264",
    "0000000000000001000000566d7034610000000000000001000000000000000000020018fffe0000bb8000000000003265736473"
    "00000000038080220000000480801640150020000000bb800000bb800580800511900000000680800102",
    "000000000000000100000022746d6364000000000000000100000000000000020000ea60000003e93c00",
    "00000000000000010000001467706d64000000000000000100000000"};
inline constexpr char kEditList[] = "000000000000000102bfd4000000000000010000";
inline constexpr char kDataReference[] = "00000000000000010000000c616c697300000001";
inline constexpr char kVideoMediaInformation[] = "000000010000000000000000";
inline constexpr char kSoundMediaInformation[] = "0000000000000000";
inline constexpr char kTimeCodeInformation[] = "00000000004080008000800000000000";
inline constexpr char kTimeCodeMediaInformation[] =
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
  bool video_configuration{true}; // hvcC, the one atom of the video sample description
  std::string extra_video_atoms; // further atoms of the video sample description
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
    if (!video_configuration)
      video_description.resize(8 + 86); // the entry's fixed fields
    video_description += extra_video_atoms;
    video_description.replace(8, 4, be(video_description.size() - 8, 4)); // the one entry fills the description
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

// ---- recordings -------------------------------------------------------------------------------------------------

inline Fix fix_at(int index, uint16_t mode = 3) {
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
inline std::vector<Fix> fixes(int first, int count, uint16_t mode = 3) {
  std::vector<Fix> all;
  for (int i = 0; i < count; ++i)
    all.push_back(fix_at(first + i, mode));
  return all;
}
inline std::vector<float> exposures(int count, float first) {
  std::vector<float> all;
  for (int i = 0; i < count; ++i)
    all.push_back(first + 0.00001f * static_cast<float>(i));
  return all;
}
inline std::vector<uint16_t> isos(int count, uint16_t first) {
  std::vector<uint16_t> all;
  for (int i = 0; i < count; ++i)
    all.push_back(static_cast<uint16_t>(first + i / 7));
  return all;
}

// GPS9 only, as the newer cameras record.
inline Recording newer_camera() {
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
inline Recording older_camera() {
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

// Writes the newer camera's chapter: four packets of 1.001 s with exposure, ISO and GPS, created at
// 2026-01-02 03:04:05 UTC. False when the file cannot be written.
inline bool write_chapter(const std::filesystem::path& path) {
  const std::string chapter = newer_camera().Bytes();
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(chapter.data(), static_cast<std::streamsize>(chapter.size()));
  return static_cast<bool>(output.flush());
}

} // namespace hm::stitching::test::gopro
