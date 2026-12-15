#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <utility>

// A source chapter that carries camera metadata, for tests: an MP4 written
// here box by box that ends in an Insta360 trailer. The pinned ExifTool reads
// the camera identity, two exposure samples and two GPS fixes from it, and
// CalibrationFrameExifWriter turns them into EXIF. No camera footage, encoder
// or ffmpeg is involved.
namespace hm::stitching::test {

inline void append_le(std::string& bytes, uint64_t value, size_t count) {
  for (size_t i = 0; i < count; ++i)
    bytes += static_cast<char>(value >> (8 * i));
}

inline void append_double(std::string& bytes, double value) {
  uint64_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  append_le(bytes, bits, 8);
}

inline void append_be(std::string& bytes, uint64_t value, size_t count) {
  for (size_t i = count; i-- > 0;)
    bytes += static_cast<char>(value >> (8 * i));
}

inline std::string atom(const std::string& type, const std::string& data) {
  std::string bytes;
  append_be(bytes, data.size() + 8, 4);
  return bytes + type + data;
}

// A box whose fields follow a version of zero and its flags.
inline std::string full_atom(const std::string& type, uint32_t flags, const std::string& fields) {
  std::string data;
  append_be(data, flags, 4);
  return atom(type, data + fields);
}

inline std::string be_words(std::initializer_list<uint32_t> values) {
  std::string bytes;
  for (uint32_t value : values)
    append_be(bytes, value, 4);
  return bytes;
}

// The movie ahead of the trailer: the headers of one second of 25 fps MPEG-4
// video of the given size, created at 2026-09-04 12:00:00 UTC. The 25 pictures
// are four zero bytes each; nothing decodes them.
inline std::string camera_chapter_movie(int width, int height) {
  constexpr uint32_t kCreated = 3871368000u; // Seconds since 1904.
  constexpr uint32_t kFrames = 25, kFrameBytes = 4;
  const std::string matrix = be_words({0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000});

  // Created, modified, timescale, duration, rate; volume; next track.
  std::string mvhd = be_words({kCreated, kCreated, 1000, 1000, 0x10000});
  append_be(mvhd, 0x100, 2);
  mvhd += std::string(10, '\0') + matrix + std::string(24, '\0') + be_words({2});

  // Created, modified, track, reserved, duration; layer, group and volume; size.
  const std::string tkhd = be_words({kCreated, kCreated, 1, 0, 1000}) + std::string(16, '\0') + matrix +
      be_words({static_cast<uint32_t>(width) << 16, static_cast<uint32_t>(height) << 16});

  // Created, modified, timescale, duration; language.
  std::string mdhd = be_words({kCreated, kCreated, kFrames, kFrames});
  append_be(mdhd, 0x55c4, 2);
  append_be(mdhd, 0, 2);
  const std::string hdlr = std::string(4, '\0') + "vide" + std::string(12, '\0') + std::string("VideoHandler", 13);

  std::string entry(6, '\0');
  append_be(entry, 1, 2); // Data reference.
  entry += std::string(16, '\0');
  append_be(entry, width, 2);
  append_be(entry, height, 2);
  entry += be_words({0x480000, 0x480000, 0}); // 72 dpi.
  append_be(entry, 1, 2); // Pictures per sample.
  entry += std::string(32, '\0'); // Compressor name.
  append_be(entry, 24, 2); // Depth.
  append_be(entry, 0xffff, 2);

  const std::string ftyp = atom("ftyp", std::string("isom\0\0\2\0isomiso2mp41", 20));
  const std::string mdat = atom("mdat", std::string(kFrames * kFrameBytes, '\0'));
  const std::string stbl = atom(
      "stbl",
      full_atom("stsd", 0, be_words({1}) + atom("mp4v", entry)) +
          full_atom("stts", 0, be_words({1, kFrames, 1})) + // One run: each picture lasts one unit.
          full_atom("stsc", 0, be_words({1, 1, kFrames, 1})) + // One chunk holds every picture.
          full_atom("stsz", 0, be_words({kFrameBytes, kFrames})) +
          full_atom("stco", 0, be_words({1, static_cast<uint32_t>(ftyp.size() + 8)})));
  const std::string minf = atom(
      "minf",
      full_atom("vmhd", 1, std::string(8, '\0')) +
          atom("dinf", full_atom("dref", 0, be_words({1}) + full_atom("url ", 1, ""))) + stbl);
  const std::string trak = atom(
      "trak",
      full_atom("tkhd", 3, tkhd) + atom("mdia", full_atom("mdhd", 0, mdhd) + full_atom("hdlr", 0, hdlr) + minf));
  return ftyp + mdat + atom("moov", full_atom("mvhd", 0, mvhd) + trak);
}

// Protobuf fields 24 (first-frame timestamp, 1000), 62 (raw clock units) and an
// unknown length-delimited field for a reader to skip.
inline constexpr unsigned char kInsta360ClockFields[] = {0xc0, 1, 0xc0, 0x84, 0x3d, 0xf0, 3, 1, 0x12, 2, 0x61, 0x62};

// The chapter starts at 2026-09-04 12:00:00 UTC. Exposure is 0.005 s from its
// first frame and 0.01 s from 40 ms; the GPS fixes are 25 ms and 500 ms in.
inline std::string insta360_metadata_atom() {
  std::string exposure;
  for (uint64_t time : {1000000, 1040000}) {
    append_le(exposure, time, 8);
    append_double(exposure, time == 1000000 ? 0.005 : 0.01);
  }
  append_le(exposure, 0x400, 2);
  append_le(exposure, 32, 4);
  // Actual 53-byte Insta360 GPS records use Unix seconds and milliseconds,
  // not SampleTime or the exposure clock. ExifTool must recover these fixes.
  std::string gps_records;
  for (int milliseconds : {25, 500}) {
    append_le(gps_records, 1788523200, 8); // 2026-09-04 12:00:00 UTC
    append_le(gps_records, milliseconds, 2);
    gps_records += 'A';
    append_double(gps_records, milliseconds == 25 ? 40 : 41);
    gps_records += 'N';
    append_double(gps_records, 70);
    gps_records += 'W';
    append_double(gps_records, 10); // m/s
    append_double(gps_records, 180); // track
    append_double(gps_records, -2.5); // altitude
  }
  append_le(gps_records, 0x700, 2);
  append_le(gps_records, 106, 4);
  std::string camera;
  for (const auto& [field, value] :
       {std::pair{0x0a, std::string("serial-test")},
        std::pair{0x12, std::string("Insta360 Ace Pro 2")},
        std::pair{0x1a, std::string("firmware-test")}}) {
    camera += char(field);
    camera += char(value.size());
    camera += value;
  }
  camera.append(reinterpret_cast<const char*>(kInsta360ClockFields), sizeof(kInsta360ClockFields) - 4);
  std::string trailer = exposure + gps_records + camera;
  append_le(trailer, 0x101, 2);
  append_le(trailer, camera.size(), 4);
  trailer += std::string(32, '\0');
  append_le(trailer, trailer.size() + 40, 4);
  append_le(trailer, 1, 4);
  trailer += "8db42d694ccc418790edff439fe026bf";
  return atom("inst", trailer);
}

// Writes that movie with the trailer after it. False when the file cannot be written.
inline bool write_camera_chapter(const std::filesystem::path& path, int width = 16, int height = 16) {
  const std::string chapter = camera_chapter_movie(width, height) + insta360_metadata_atom();
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(chapter.data(), static_cast<std::streamsize>(chapter.size()));
  return static_cast<bool>(output.flush());
}

} // namespace hm::stitching::test
