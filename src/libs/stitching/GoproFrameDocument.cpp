#include "hstream/src/libs/stitching/GoproFrameDocument.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <initializer_list>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

// This reader produces the part of ExifTool 13.50's `-ee -j -G1:3 -n` output that frame_exif::Parse reads, for the
// tags CalibrationFrameExif requests. It was written from the MP4 and GPMF formats
// (https://github.com/gopro/gpmf-parser) and checked against ExifTool's output for camera recordings and for
// recordings built in the test. It declines what it parses and finds unlike those recordings, so that the file goes
// to ExifTool instead. It does not parse everything: some atoms are accepted by name and never opened, and GPMF
// records with other keys are passed over. docs/calibration-frame-exif.md lists what is accepted and what is not
// looked at.
//
// Three rules come from neither format. They restate, in other code, what ExifTool 13.50's own source does, and
// have to be read again there when the ExifTool pin moves:
//   - looks_foreign: the four gpmd_* conditions that come before gpmd_GoPro in lib/Image/ExifTool/QuickTimeStream.pl,
//     under which ExifTool hands a gpmd sample to a dashcam's decoder;
//   - ends_like_a_trailer: IdentifyTrailers in lib/Image/ExifTool/QuickTime.pm, which looks at the last 40 bytes of
//     the file (the match here is wider than ExifTool's, so it only declines more);
//   - the GPS9 time: GPSDateTime in lib/Image/ExifTool/GoPro.pm, the days since 2000 plus 10957 as seconds, plus the
//     seconds of the day.
// What else the reader knows of ExifTool (which of a document's repeated keys its JSON keeps, how it prints numbers,
// which atoms it reads for tags) was learned from that source and from its output, and is held by the comparisons
// in the test.

namespace hm::stitching::frame_exif {
namespace {

// A chapter's moov is 0.1 to 3.6 MiB; it holds one GPMF packet a second, 2 to 170 KiB each. ExifTool skips a moov,
// or any atom in it, of more than 32 MiB.
constexpr uint64_t kMaxMovieBytes = 32ull << 20;
constexpr uint64_t kMaxPacketBytes = 4ull << 20;
constexpr uint64_t kMaxTelemetryBytes = 64ull << 20;
constexpr size_t kMaxDocumentBytes = 16u << 20; // ExifTool prints up to 6 MiB for a whole chapter
constexpr uint32_t kMaxPackets = 1u << 20;
constexpr size_t kMaxTopLevelAtoms = 16;
constexpr size_t kMaxChildAtoms = 64;
constexpr unsigned kMaxNesting = 4;
constexpr size_t kMaxTextBytes = 256;
constexpr size_t kMaxEntries = 16384; // tags in one GPMF block; a packet has about 80
// Integers below this are exact in a double, which is how Perl divides them. A track's sample times stay below it:
// they are the sum of at most kMaxPackets durations of 32 bits.
constexpr uint64_t kExactIntegers = 1ull << 53;
static_assert(uint64_t{kMaxPackets} * UINT32_MAX < kExactIntegers);
// ForFrame accepts a frame up to 1 us outside a packet (kTimestampTolerance in CalibrationFrameExif.cpp). Packets are
// selected a little more widely than that; the test probes frames up to 1 ms around every packet edge.
constexpr double kSelectionSlack = 1e-5;

// What one call may look at, read and print. The range asked for decides it, not the file: a frame falls into one
// packet, or two at an edge, and ExifTool prints at most 4 KiB for a packet. So each allowance starts at several
// times what one frame needs, grows with the range at several times the cameras' rate, and stops at what a whole
// chapter may take. A file that needs more for the range is not laid out like a camera's and is declined.
struct Allowance {
  uint64_t packets; // GPMF packets within a second of the range
  uint64_t packet_bytes; // of the packets a frame in the range can fall into
  size_t document_bytes; // of one GPMF block's values, and of the document
};
Allowance allowance_for(double seconds) {
  const auto grown = [&](double base, double per_second, double most) {
    return static_cast<uint64_t>(std::min(most, base + per_second * seconds));
  };
  return {
      grown(64, 16, kMaxPackets),
      grown(2.0 * kMaxPacketBytes, 1u << 20, kMaxTelemetryBytes),
      static_cast<size_t>(grown(256u << 10, 64u << 10, kMaxDocumentBytes))};
}

// The file goes to ExifTool, and `why` says for what. It is one of this file's string literals or names an atom.
struct Declined {
  std::string why;
};
struct ReadFailure {
  std::string message;
};

void expect(bool condition, const char* why) {
  if (!condition)
    throw Declined{why};
}

constexpr uint32_t fourcc(const char (&name)[5]) {
  return (uint32_t(static_cast<unsigned char>(name[0])) << 24) | (uint32_t(static_cast<unsigned char>(name[1])) << 16) |
      (uint32_t(static_cast<unsigned char>(name[2])) << 8) | uint32_t(static_cast<unsigned char>(name[3]));
}
[[noreturn]] void decline_atom(uint32_t type, const char* where) {
  std::string name;
  for (int shift = 24; shift >= 0; shift -= 8) {
    const unsigned char c = static_cast<unsigned char>(type >> shift);
    name += c >= 0x20 && c <= 0x7e ? static_cast<char>(c) : '?';
  }
  throw Declined{"an unexpected '" + name + "' atom in " + where};
}

// A checked view of bytes that are already in memory.
struct Bytes {
  const unsigned char* data{nullptr};
  size_t size{0};

  Bytes sub(size_t offset, size_t length) const {
    expect(offset <= size && length <= size - offset, "a size exceeds its container");
    return {data + offset, length};
  }
  uint64_t be(size_t offset, size_t width) const {
    expect(offset <= size && width <= size - offset, "a field exceeds its container");
    uint64_t value = 0;
    for (size_t i = 0; i < width; ++i)
      value = (value << 8) | data[offset + i];
    return value;
  }
  uint32_t u32(size_t offset) const {
    return static_cast<uint32_t>(be(offset, 4));
  }
};

class File {
 public:
  // O_NONBLOCK: opening a FIFO must not wait for a writer. It has no effect on a regular file.
  explicit File(const std::filesystem::path& path) : fd_(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)) {
    struct stat info{};
    if (fd_ < 0 || fstat(fd_, &info) != 0)
      error_ = std::generic_category().message(errno);
    else if (!S_ISREG(info.st_mode) || info.st_size < 0)
      error_ = "not a regular file";
    else
      size_ = static_cast<uint64_t>(info.st_size);
    if (fd_ >= 0 && !error_.empty()) {
      close(fd_);
      fd_ = -1;
    }
  }
  ~File() {
    if (fd_ >= 0)
      close(fd_);
  }
  File(const File&) = delete;
  File& operator=(const File&) = delete;

  bool is_open() const {
    return fd_ >= 0;
  }
  // Why the file is not open: the system's message, or that it is not a regular file.
  const std::string& error() const {
    return error_;
  }
  uint64_t size() const {
    return size_;
  }
  // The caller bounds `length`.
  std::vector<unsigned char> Read(uint64_t offset, uint64_t length) const {
    expect(offset <= size_ && length <= size_ - offset, "data lies outside the file");
    std::vector<unsigned char> bytes(length);
    for (uint64_t done = 0; done < length;) {
      const ssize_t got = pread(fd_, bytes.data() + done, length - done, static_cast<off_t>(offset + done));
      if (got < 0 && errno == EINTR)
        continue;
      if (got <= 0)
        throw ReadFailure{got < 0 ? std::strerror(errno) : "the file ended early"};
      done += static_cast<uint64_t>(got);
    }
    return bytes;
  }

 private:
  int fd_;
  uint64_t size_{0};
  std::string error_;
};

// Perl prints a number with 15 significant digits and zero without a sign. Not printf: the answer must not
// depend on the process locale.
std::string number(double value) {
  expect(std::isfinite(value), "a value is not finite");
  if (value == 0)
    return "0";
  char text[32];
  const auto end = std::to_chars(text, text + sizeof(text), value, std::chars_format::general, 15);
  expect(end.ec == std::errc(), "a value cannot be printed");
  return std::string(text, end.ptr);
}
// The number Perl, and later Parse, reads back from that text.
double parsed(const std::string& text) {
  double value = 0;
  const auto end = std::from_chars(text.data(), text.data() + text.size(), value);
  expect(end.ec == std::errc() && end.ptr == text.data() + text.size(), "a value cannot be read back");
  return value;
}
// Perl divides two integers of this size as doubles.
std::string quotient(int64_t value, int64_t divisor) {
  return number(static_cast<double>(value) / static_cast<double>(divisor));
}

std::string utc_text(uint64_t unix_seconds) {
  const time_t time = static_cast<time_t>(unix_seconds);
  std::tm utc{};
  expect(gmtime_r(&time, &utc) != nullptr, "a date cannot be converted");
  char text[32];
  const int length = std::snprintf(
      text,
      sizeof(text),
      "%4d:%02d:%02d %02d:%02d:%02d",
      utc.tm_year + 1900,
      utc.tm_mon + 1,
      utc.tm_mday,
      utc.tm_hour,
      utc.tm_min,
      utc.tm_sec);
  expect(length == 19, "a date cannot be printed");
  return text;
}

// A value that ExifTool's JSON and yaml-cpp both hand to Parse byte for byte: printable ASCII with nothing either
// of them escapes, and not a word JSON prints as a boolean.
std::string text(Bytes bytes, bool terminated) {
  size_t length = bytes.size;
  if (terminated)
    length = static_cast<size_t>(std::find(bytes.data, bytes.data + bytes.size, 0) - bytes.data);
  expect(length > 0 && length <= kMaxTextBytes, "empty or oversized text");
  std::string value(reinterpret_cast<const char*>(bytes.data), length);
  std::string lower;
  for (const unsigned char c : value) {
    expect(c >= 0x20 && c <= 0x7e && c != '"' && c != '\\', "text that JSON would escape");
    lower += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  expect(lower != "true" && lower != "false", "text that JSON prints as a boolean");
  return value;
}

// ---- MP4 ----------------------------------------------------------------------------------------------------

struct Extent {
  uint64_t offset{0};
  uint64_t size{0};
};
struct Layout {
  Extent movie;
  std::vector<Extent> media;
};

// GoPro writes ftyp, an empty `free` before a 32-bit mdat, mdat and moov, and nothing after them. ExifTool reads
// other top-level atoms and trailers for tags of the same names, and treats other brands of file differently, so
// those are declined. In which order mdat, moov and free come, and how many mdat and free atoms there are, is not
// checked.
Layout read_layout(const File& file) {
  Layout layout;
  bool has_movie = false;
  uint64_t position = 0;
  for (size_t atoms = 0; position < file.size(); ++atoms) {
    expect(atoms < kMaxTopLevelAtoms && file.size() - position >= 8, "unexpected data at the top level");
    const auto header = file.Read(position, std::min<uint64_t>(20, file.size() - position));
    const Bytes bytes{header.data(), header.size()};
    uint64_t size = bytes.u32(0), header_size = 8;
    if (size == 1) {
      // The camera gives a chapter of 4 GiB or more a 64-bit mdat size, and no other atom one.
      expect(bytes.u32(4) == fourcc("mdat"), "a 64-bit atom size outside mdat");
      size = bytes.be(8, 8);
      header_size = 16;
    }
    expect(size >= header_size && size <= file.size() - position, "a top-level atom leaves the file");
    const Extent payload{position + header_size, size - header_size};
    expect((position == 0) == (bytes.u32(4) == fourcc("ftyp")), "a file that does not start with its one ftyp");
    switch (bytes.u32(4)) {
      case fourcc("ftyp"):
        // The brand, a version, and the same brand as the only compatible one.
        expect(size == 20 && bytes.u32(8) == fourcc("mp41") && bytes.u32(16) == fourcc("mp41"), "another file type");
        break;
      case fourcc("mdat"):
        layout.media.push_back(payload);
        break;
      case fourcc("moov"):
        expect(!has_movie, "two moov atoms");
        has_movie = true;
        layout.movie = payload;
        break;
      case fourcc("free"):
        expect(payload.size == 0, "data in a top-level free atom");
        break;
      default:
        decline_atom(bytes.u32(4), "the file");
    }
    position += size;
  }
  expect(has_movie && !layout.media.empty(), "no moov or mdat atom");
  return layout;
}

// ExifTool takes the end of the file for another format's trailer when it ends like one, whatever atom holds
// those bytes: Insta360's, LigoGPS's or MIE's.
bool ends_like_a_trailer(const File& file) {
  if (file.size() < 40)
    return false;
  const auto tail = file.Read(file.size() - 40, 40);
  const std::string text(tail.begin(), tail.end());
  return text.compare(8, 32, "8db42d694ccc418790edff439fe026bf") == 0 || text.find("&&&&", 28) != std::string::npos ||
      text.find("zmie") != std::string::npos;
}

struct Atom {
  uint32_t type{0};
  Bytes payload;
};

std::vector<Atom> children(Bytes parent) {
  std::vector<Atom> atoms;
  for (size_t position = 0; position < parent.size;) {
    expect(atoms.size() < kMaxChildAtoms, "too many atoms");
    const uint32_t size = parent.u32(position), type = parent.u32(position + 4);
    // Sizes 0 and 1 mean "to the end" and "64-bit": nothing in a camera's moov uses them.
    expect(size >= 8 && size <= parent.size - position, "an atom leaves its container");
    atoms.push_back({type, parent.sub(position + 8, size - 8)});
    position += size;
  }
  return atoms;
}

const Atom& only(const std::vector<Atom>& atoms, uint32_t type) {
  const Atom* found = nullptr;
  for (const auto& atom : atoms) {
    if (atom.type != type)
      continue;
    expect(!found, "a repeated atom");
    found = &atom;
  }
  expect(found != nullptr, "a missing atom");
  return *found;
}

void expect_only(const std::vector<Atom>& atoms, std::initializer_list<uint32_t> allowed, const char* where) {
  for (const auto& atom : atoms)
    if (std::find(allowed.begin(), allowed.end(), atom.type) == allowed.end())
      decline_atom(atom.type, where);
}

struct Tables {
  Bytes times; // stts
  Bytes chunks; // stsc
  Bytes sizes; // stsz
  Bytes offsets; // stco or co64
  unsigned offset_width{0};
};
struct Movie {
  std::string created; // QuickTime:Main:CreateDate
  std::string firmware; // udta FIRM, empty when absent
  std::string lens; // udta LENS, empty when absent
  Bytes settings; // udta GPMF
  unsigned track{0}; // 1-based position of the GPMF track
  uint32_t timescale{0};
  Tables tables;
};

// Seconds since 1904, or since 1970 when the value is too small for that.
std::string creation_date(Bytes header) {
  expect(header.size >= 100 && header.u32(0) == 0, "an unsupported movie header");
  constexpr uint64_t kTo1970 = (66 * 365 + 17) * 86400ull;
  uint64_t seconds = header.u32(4);
  if (seconds >= kTo1970)
    seconds -= kTo1970;
  return seconds ? utc_text(seconds) : "0000:00:00 00:00:00";
}

void read_user_data(Bytes user_data, Movie& movie) {
  bool has_firmware = false, has_lens = false, has_settings = false;
  for (const auto& atom : children(user_data)) {
    switch (atom.type) {
      case fourcc("FIRM"):
        expect(!has_firmware, "a repeated atom");
        has_firmware = true;
        movie.firmware = text(atom.payload, false);
        break;
      case fourcc("LENS"):
        expect(!has_lens, "a repeated atom");
        has_lens = true;
        movie.lens = text(atom.payload, false);
        break;
      case fourcc("GPMF"):
        expect(!has_settings, "a repeated atom");
        has_settings = true;
        movie.settings = atom.payload;
        break;
      // None of these gives a requested tag.
      case fourcc("CAME"):
      case fourcc("SETT"):
      case fourcc("MUID"):
      case fourcc("HMMT"):
      case fourcc("BCID"):
      case fourcc("GUMI"):
      case fourcc("\xa9xyz"):
      case fourcc("free"):
        break;
      default:
        decline_atom(atom.type, "udta");
    }
  }
  expect(has_settings, "no GPMF settings");
}

void read_track(Bytes track, unsigned number, Movie& movie, unsigned& videos, unsigned& telemetry) {
  const auto atoms = children(track);
  expect_only(atoms, {fourcc("tkhd"), fourcc("tref"), fourcc("edts"), fourcc("mdia")}, "a track");
  // ExifTool needs the time scale and the handler before it reaches the sample tables.
  const auto media = children(only(atoms, fourcc("mdia")).payload);
  expect(
      media.size() == 3 && media[0].type == fourcc("mdhd") && media[1].type == fourcc("hdlr") &&
          media[2].type == fourcc("minf"),
      "an unexpected media layout");
  // Version 0 without flags: ExifTool reads the two together as the version, and then looks for 64-bit times.
  const Bytes header = media[0].payload;
  expect(header.size >= 24 && header.u32(0) == 0, "an unsupported media header");
  const uint32_t handler = media[1].payload.u32(8);
  const auto information = children(media[2].payload);
  expect_only(information, {fourcc("vmhd"), fourcc("smhd"), fourcc("gmhd"), fourcc("dinf"), fourcc("stbl")}, "minf");
  const auto table = children(only(information, fourcc("stbl")).payload);
  expect_only(
      table,
      {fourcc("stsd"), fourcc("stts"), fourcc("stsc"), fourcc("stsz"), fourcc("stco"), fourcc("co64"), fourcc("stss")},
      "stbl");
  const Bytes description = only(table, fourcc("stsd")).payload;
  expect(description.u32(4) == 1, "several sample descriptions");
  const uint32_t format = description.u32(12);
  switch (handler) {
    case fourcc("vide"): {
      // Only the description of the recordings that were compared: HEVC, and after the picture's fields the decoder
      // configuration, hvcC, and no other atom. ExifTool reads the atoms there. With a JPEG atom among them it makes
      // a document of every video sample under -ee and numbers the GPMF documents after those. ExifTool also loads
      // this track's sample sizes, and makes its own list of them, however long, when they are given as one size
      // and a count.
      expect(format == fourcc("hvc1"), "video that is not HEVC");
      // The one entry fills the description: its size and format, six reserved bytes, the data reference, 70 bytes
      // for the picture, and its atoms.
      constexpr size_t kPictureFields = 86;
      expect(
          description.u32(8) == description.size - 8 && description.size - 8 >= kPictureFields,
          "an unexpected video sample description");
      const auto configuration = children(description.sub(8 + kPictureFields, description.size - 8 - kPictureFields));
      expect_only(configuration, {fourcc("hvcC")}, "the video sample description");
      (void)only(configuration, fourcc("hvcC"));
      expect(only(table, fourcc("stsz")).payload.u32(4) == 0, "video samples of one size");
      ++videos;
      break;
    }
    case fourcc("soun"):
    case fourcc("tmcd"):
      break;
    case fourcc("meta"): {
      // The camera's description to the byte: flags, one entry of 20 bytes, the format, six reserved bytes, the
      // data reference and four more zeros. ExifTool searches whatever follows the format for further atoms.
      static const char kDescription[] = "\0\0\0\0\0\0\0\1\0\0\0\24gpmd\0\0\0\0\0\0\0\1\0\0\0\0";
      expect(format == fourcc("gpmd"), "a metadata track that is not GPMF");
      expect(
          description.size == sizeof(kDescription) - 1 &&
              std::memcmp(description.data, kDescription, sizeof(kDescription) - 1) == 0,
          "an unexpected GPMF sample description");
      ++telemetry;
      movie.track = number;
      movie.timescale = header.u32(12);
      movie.tables.times = only(table, fourcc("stts")).payload;
      movie.tables.chunks = only(table, fourcc("stsc")).payload;
      movie.tables.sizes = only(table, fourcc("stsz")).payload;
      const auto has = [&](uint32_t type) {
        return std::any_of(table.begin(), table.end(), [&](const Atom& atom) { return atom.type == type; });
      };
      const bool wide = has(fourcc("co64"));
      expect(wide != has(fourcc("stco")), "not one chunk offset table");
      movie.tables.offsets = only(table, wide ? fourcc("co64") : fourcc("stco")).payload;
      movie.tables.offset_width = wide ? 8 : 4;
      break;
    }
    default:
      throw Declined{"an unexpected track type"};
  }
}

Movie read_movie(Bytes movie_atom) {
  Movie movie;
  unsigned tracks = 0, videos = 0, telemetry = 0;
  bool has_header = false, has_user_data = false;
  for (const auto& atom : children(movie_atom)) {
    switch (atom.type) {
      case fourcc("mvhd"):
        expect(!has_header, "a repeated atom");
        has_header = true;
        movie.created = creation_date(atom.payload);
        break;
      case fourcc("udta"):
        expect(!has_user_data, "a repeated atom");
        has_user_data = true;
        read_user_data(atom.payload, movie);
        break;
      case fourcc("iods"):
        break;
      case fourcc("trak"):
        read_track(atom.payload, ++tracks, movie, videos, telemetry);
        break;
      default:
        decline_atom(atom.type, "moov");
    }
  }
  expect(has_header && has_user_data && videos == 1 && telemetry == 1, "not one video and one GPMF track");
  expect(movie.timescale != 0, "no media time scale");
  return movie;
}

struct Packet {
  uint32_t index{0};
  std::string time; // as ExifTool prints SampleTime
  std::string duration; // as ExifTool prints SampleDuration
  uint64_t offset{0};
  uint32_t size{0};
};
struct Selection {
  std::vector<Packet> packets; // those a frame in the range can fall into
  Packet first; // the first packet of the track; there is one when `packets` is not empty
};

// Walks the sample tables the way a player does. ExifTool tolerates tables that disagree with each other in its
// own ways, so those are declined.
Selection select_packets(const Movie& movie, double first_seconds, double last_seconds, const Allowance& allowance) {
  const Tables& tables = movie.tables;
  const uint32_t uniform_size = tables.sizes.u32(4), total = tables.sizes.u32(8);
  expect(total <= kMaxPackets, "too many GPMF packets");
  expect(uniform_size != 0 || tables.sizes.size >= 12 + 4ull * total, "a short sample size table");
  const uint32_t time_entries = tables.times.u32(4);
  expect(tables.times.size >= 8 + 8ull * time_entries, "a short time table");
  const uint32_t runs = tables.chunks.u32(4);
  expect(runs >= 1 && tables.chunks.size >= 8 + 12ull * runs, "a short chunk table");
  const uint32_t chunk_count = tables.offsets.u32(4);
  expect(tables.offsets.size >= 8 + uint64_t(tables.offset_width) * chunk_count, "a short offset table");
  for (uint32_t run = 0, previous = 0; run < runs; ++run) {
    const uint32_t first_chunk = tables.chunks.u32(8 + 12ull * run);
    expect(run == 0 ? first_chunk == 1 : first_chunk > previous, "chunk runs out of order");
    expect(tables.chunks.u32(12 + 12ull * run) >= 1, "an empty chunk run");
    previous = first_chunk;
  }

  Selection selection;
  uint64_t telemetry_bytes = 0, around = 0;
  uint32_t sample = 0, run = 0, per_chunk = 0, time_entry = 0, time_left = 0, delta = 0;
  uint64_t ticks = 0;
  for (uint32_t chunk = 1; chunk <= chunk_count; ++chunk) {
    if (run < runs && tables.chunks.u32(8 + 12ull * run) == chunk)
      per_chunk = tables.chunks.u32(12 + 12ull * run++);
    uint64_t offset = tables.offsets.be(8 + uint64_t(tables.offset_width) * (chunk - 1), tables.offset_width);
    for (uint32_t in_chunk = 0; in_chunk < per_chunk; ++in_chunk, ++sample) {
      expect(sample < total, "more chunk samples than sizes");
      const uint32_t size = uniform_size ? uniform_size : tables.sizes.u32(12 + 4ull * sample);
      while (time_left == 0) {
        expect(time_entry < time_entries, "fewer sample times than samples");
        time_left = tables.times.u32(8 + 8ull * time_entry);
        delta = tables.times.u32(12 + 8ull * time_entry);
        ++time_entry;
      }
      --time_left;
      // A cheap test first: printing and reading back every packet's time is not needed to rule most out.
      const double start = static_cast<double>(ticks) / movie.timescale;
      const double length = static_cast<double>(delta) / movie.timescale;
      const bool near = start <= last_seconds + 1 && start + length >= first_seconds - 1;
      if (near)
        expect(++around <= allowance.packets, "too many GPMF packets around the range");
      if (sample == 0 || near) {
        Packet packet{sample, number(start), number(length), offset, size};
        // The numbers Parse reads, in the test ForFrame applies.
        const double time = parsed(packet.time), duration = parsed(packet.duration);
        if (sample == 0)
          selection.first = packet;
        if (near && duration > 0 && time <= last_seconds + kSelectionSlack &&
            first_seconds - kSelectionSlack < time + duration) {
          expect(size <= kMaxPacketBytes, "an oversized GPMF packet");
          telemetry_bytes += size;
          expect(telemetry_bytes <= allowance.packet_bytes, "too much telemetry in the range");
          selection.packets.push_back(std::move(packet));
        }
      }
      ticks += delta; // exact in a double: see kExactIntegers
      expect(offset <= UINT64_MAX - size, "a sample offset too large");
      offset += size;
    }
  }
  expect(sample == total, "fewer chunk samples than sizes");
  return selection;
}

// ---- GPMF ---------------------------------------------------------------------------------------------------

// One tag ExifTool extracts from a GPMF block. `record` is 0 for the block's own document (for a packet, DocN)
// and n for its n-th sub-document (DocN-n): GPS streams put each further fix in one.
struct Entry {
  unsigned record{0};
  const char* tag{nullptr};
  std::string value;
};
using Entries = std::vector<Entry>;

enum class Block { kSettings, kPacket };

class Gpmf {
 public:
  Gpmf(Block block, size_t text_limit) : block_(block), text_limit_(text_limit) {}

  void Walk(Bytes container, unsigned depth = 0);
  Entries entries; // in the order ExifTool finds them

 private:
  // What a stream's earlier records say about its later ones.
  struct Stream {
    bool has_scale{false};
    std::vector<int32_t> scale; // empty unless SCAL holds 32-bit signed integers
    std::string type; // empty unless TYPE is one string
  };

  void Setting(uint32_t key, unsigned type, unsigned width, unsigned count, Bytes payload);
  void Telemetry(uint32_t key, unsigned type, unsigned width, unsigned count, Bytes payload, const Stream& stream);
  void Add(unsigned record, const char* tag, std::string value) {
    text_bytes_ += value.size();
    expect(entries.size() < kMaxEntries && text_bytes_ <= text_limit_, "too many tags in a GPMF block");
    entries.push_back({record, tag, std::move(value)});
  }

  Block block_;
  size_t text_limit_;
  size_t text_bytes_{0};
};

// Whether every value of a SCAL record is a number other than zero.
bool divides(unsigned type, Bytes values) {
  size_t width = 0;
  switch (type) {
    case 'b':
    case 'B':
      width = 1;
      break;
    case 's':
    case 'S':
      width = 2;
      break;
    case 'l':
    case 'L':
    case 'f':
      width = 4;
      break;
    case 'd':
    case 'j':
    case 'J':
      width = 8;
      break;
    default:
      return false;
  }
  const bool real = type == 'f' || type == 'd';
  for (size_t at = 0; at + width <= values.size; at += width) {
    uint64_t bits = values.be(at, width);
    if (real)
      bits &= ~(uint64_t(1) << (8 * width - 1)); // minus zero is zero
    if (bits == 0)
      return false;
  }
  return values.size >= width;
}

void Gpmf::Walk(Bytes container, unsigned depth) {
  expect(depth <= kMaxNesting, "GPMF nested too deeply");
  Stream stream;
  for (size_t position = 0; position <= container.size && container.size - position >= 8;) {
    const uint32_t key = container.u32(position);
    if (key == 0)
      break; // zero padding ends a container
    for (size_t i = 0; i < 4; ++i) {
      const unsigned char c = container.data[position + i];
      expect(
          (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
              c == ' ',
          "an unexpected GPMF key");
    }
    const unsigned type = container.data[position + 4], width = container.data[position + 5];
    const unsigned count = static_cast<unsigned>(container.be(position + 6, 2));
    const size_t size = size_t(width) * count;
    position += 8;
    expect(size <= container.size - position, "a GPMF record leaves its container");
    const Bytes payload = container.sub(position, size);
    // ExifTool applies a stream's scale to its last record only.
    const bool last = position + size + 3 >= container.size;
    position += (size + 3) & ~size_t(3);
    if (size == 0)
      continue;
    switch (key) {
      case fourcc("TYPE"):
        stream.type = type == 'c' && (width == 1 || count == 1) ? text(payload, true) : std::string();
        continue;
      case fourcc("SCAL"):
        // ExifTool divides the values of the container's last record by these when it has a tag for that record,
        // requested or not, and stops for the whole file when one it divides by is zero. Which ones it divides by
        // is not worked out here: any scale that is zero or not stored as a number is declined, and with it some
        // files that ExifTool reads.
        expect(divides(type, payload), "a scale that is zero or not a number");
        stream.has_scale = true;
        stream.scale.clear();
        if (type == 'l' && width == 4)
          for (unsigned i = 0; i < count; ++i)
            stream.scale.push_back(static_cast<int32_t>(payload.u32(4 * size_t(i))));
        continue;
      case fourcc("DEVC"):
      case fourcc("STRM"):
        expect(type == 0, "a container with a value type");
        Walk(payload, depth + 1);
        continue;
      // A requested tag with nothing but its own bytes: only as stored, never scaled.
      case fourcc("MINF"):
      case fourcc("CASN"):
      case fourcc("FMWR"):
      case fourcc("PTEV"):
      case fourcc("PTSH"):
      case fourcc("PTWB"):
      case fourcc("VFPS"):
        expect(block_ == Block::kSettings, "camera settings in a telemetry packet");
        expect(!(stream.has_scale && last), "a scaled setting");
        Setting(key, type, width, count, payload);
        continue;
      case fourcc("SHUT"):
      case fourcc("ISOE"):
      case fourcc("GPSF"):
      case fourcc("GPSP"):
      case fourcc("GPSU"):
        expect(block_ == Block::kPacket, "telemetry in the camera settings");
        expect(!(stream.has_scale && last), "a scaled telemetry value");
        Telemetry(key, type, width, count, payload, stream);
        continue;
      case fourcc("GPS5"):
      case fourcc("GPS9"):
        expect(block_ == Block::kPacket, "telemetry in the camera settings");
        expect(last, "a GPS stream that is not scaled");
        Telemetry(key, type, width, count, payload, stream);
        continue;
      case fourcc("GLPI"):
        throw Declined{"a Karma GPS stream"};
      default:
        continue; // no requested tag
    }
  }
}

void Gpmf::Setting(uint32_t key, unsigned type, unsigned width, unsigned count, Bytes payload) {
  const char* tag = nullptr;
  switch (key) {
    case fourcc("MINF"):
      tag = "Model";
      break;
    case fourcc("CASN"):
      tag = "CameraSerialNumber";
      break;
    case fourcc("FMWR"):
      tag = "FirmwareVersion";
      break;
    case fourcc("PTEV"):
      tag = "ExposureCompensation";
      break;
    case fourcc("PTSH"):
      tag = "Sharpness";
      break;
    case fourcc("PTWB"):
      tag = "WhiteBalance";
      break;
    default:
      expect(type == 'L' && width == 4 && count == 2, "an unexpected frame rate layout");
      Add(0, "VideoFrameRate", std::to_string(payload.u32(0)) + " " + std::to_string(payload.u32(4)));
      return;
  }
  // Several strings in one record would be a list, which Parse skips.
  expect(type == 'c' && (width == 1 || count == 1), "a setting that is not one string");
  Add(0, tag, text(payload, true));
}

void Gpmf::Telemetry(uint32_t key, unsigned type, unsigned width, unsigned count, Bytes payload, const Stream& stream) {
  const auto field = [&](size_t offset, size_t index) {
    return quotient(static_cast<int32_t>(payload.u32(offset)), stream.scale[index]);
  };
  // Stored in m/s; ExifTool multiplies the printed number by 3.6.
  const auto speed = [](const std::string& meters_per_second) { return number(parsed(meters_per_second) * 3.6); };
  switch (key) {
    case fourcc("SHUT"): {
      expect(type == 'f' && width == 4, "an unexpected exposure layout");
      std::string values;
      for (unsigned i = 0; i < count; ++i) {
        const uint32_t bits = payload.u32(4 * size_t(i));
        float seconds;
        std::memcpy(&seconds, &bits, sizeof(seconds));
        values += (i ? " " : "") + number(seconds);
      }
      Add(0, "ExposureTimes", std::move(values));
      return;
    }
    case fourcc("ISOE"): {
      expect(type == 'S' && width == 2, "an unexpected ISO layout");
      std::string values;
      for (unsigned i = 0; i < count; ++i)
        values += (i ? " " : "") + std::to_string(payload.be(2 * size_t(i), 2));
      Add(0, "ISOSpeeds", std::move(values));
      return;
    }
    case fourcc("GPSF"):
      expect(type == 'L' && width == 4 && count == 1, "an unexpected GPS fix layout");
      Add(0, "GPSMeasureMode", std::to_string(payload.u32(0)));
      return;
    case fourcc("GPSP"):
      expect(type == 'S' && width == 2 && count == 1, "an unexpected GPS precision layout");
      Add(0, "GPSHPositioningError", quotient(static_cast<int64_t>(payload.be(0, 2)), 100));
      return;
    case fourcc("GPSU"): {
      // yymmddhhmmss.sss
      expect(type == 'U' && width == 16 && count == 1, "an unexpected GPS time layout");
      const std::string stamp = text(payload, false);
      for (size_t i = 0; i < stamp.size(); ++i)
        expect(i == 12 ? stamp[i] == '.' : stamp[i] >= '0' && stamp[i] <= '9', "an unexpected GPS time");
      Add(0,
          "GPSDateTime",
          "20" + stamp.substr(0, 2) + ":" + stamp.substr(2, 2) + ":" + stamp.substr(4, 2) + " " + stamp.substr(6, 2) +
              ":" + stamp.substr(8, 2) + ":" + stamp.substr(10));
      return;
    }
    case fourcc("GPS5"):
      // latitude, longitude, altitude, speed, 3D speed
      expect(type == 'l' && width == 20, "an unexpected GPS5 layout");
      expect(stream.scale.size() == 5, "an unexpected GPS scale");
      for (unsigned record = 0; record < count; ++record) {
        const size_t at = 20 * size_t(record);
        Add(record, "GPSLatitude", field(at, 0));
        Add(record, "GPSLongitude", field(at + 4, 1));
        Add(record, "GPSAltitude", field(at + 8, 2));
        Add(record, "GPSSpeed", speed(field(at + 12, 3)));
      }
      return;
    default: {
      // GPS9: latitude, longitude, altitude, speed, 3D speed, days since 2000, seconds of the day, DOP, fix
      expect(type == '?' && width == 32 && stream.type == "lllllllSS", "an unexpected GPS9 layout");
      expect(stream.scale.size() == 9, "an unexpected GPS scale");
      for (unsigned record = 0; record < count; ++record) {
        const size_t at = 32 * size_t(record);
        Add(record, "GPSLatitude", field(at, 0));
        Add(record, "GPSLongitude", field(at + 4, 1));
        Add(record, "GPSAltitude", field(at + 8, 2));
        Add(record, "GPSSpeed", speed(field(at + 12, 3)));
        // ExifTool adds the two printed numbers as doubles and prints the fraction with three decimals.
        const double time = (parsed(field(at + 20, 5)) + 10957) * 24 * 3600 + parsed(field(at + 24, 6));
        expect(time > 0 && time < 4102444800.0, "a GPS time outside 1970-2099");
        double seconds = std::trunc(time);
        char fraction[16];
        const auto end =
            std::to_chars(fraction, fraction + sizeof(fraction), time - seconds, std::chars_format::fixed, 3);
        expect(end.ec == std::errc() && end.ptr == fraction + 5, "a GPS time cannot be printed");
        if (fraction[0] == '1')
          seconds += 1;
        Add(record, "GPSDateTime", utc_text(static_cast<uint64_t>(seconds)) + std::string(fraction + 1, end.ptr));
        Add(record, "GPSDOP", quotient(static_cast<int64_t>(payload.be(at + 28, 2)), stream.scale[7]));
        Add(record, "GPSMeasureMode", quotient(static_cast<int64_t>(payload.be(at + 30, 2)), stream.scale[8]));
      }
      return;
    }
  }
}

// ExifTool hands a gpmd sample to another camera's decoder when it starts like that camera's data.
bool looks_foreign(Bytes packet) {
  const auto starts = [&](size_t at, const char* bytes, size_t length) {
    return packet.size >= at + length && std::memcmp(packet.data + at, bytes, length) == 0;
  };
  const auto among = [&](size_t at, const char* choices) {
    return packet.size > at && std::strchr(choices, packet.data[at]) != nullptr && packet.data[at] != 0;
  };
  if (starts(21, "\0\0\0A", 4) && among(25, "NS") && among(26, "EW"))
    return true; // Kingslim
  if (starts(0, "\0\0\xf2\xe1\xf0\xeeTT", 8) || starts(0, "FMAS\0\0\0\0", 8))
    return true; // Rove, Vantrue
  if (starts(136, "https://www", 11) && starts(148, "redtiger\0", 9))
    return true; // Redtiger
  if (starts(136, "0000000000000000", 16) && packet.size >= 156 &&
      std::all_of(packet.data + 152, packet.data + 156, [](unsigned char c) { return c >= 'A' && c <= 'Z'; }))
    return true; // Wolfbox
  return false;
}

Entries read_packet(const File& file, const Layout& layout, const Packet& packet, size_t text_limit) {
  if (packet.size == 0)
    return {}; // ExifTool still makes a document, with the sample time alone
  expect(
      std::any_of(
          layout.media.begin(),
          layout.media.end(),
          [&](const Extent& media) {
            return packet.offset >= media.offset && packet.offset - media.offset <= media.size &&
                packet.size <= media.size - (packet.offset - media.offset);
          }),
      "a GPMF packet outside mdat");
  const auto bytes = file.Read(packet.offset, packet.size);
  const Bytes view{bytes.data(), bytes.size()};
  expect(!looks_foreign(view), "a packet ExifTool reads as another camera's");
  Gpmf gpmf(Block::kPacket, text_limit);
  gpmf.Walk(view);
  return std::move(gpmf.entries);
}

using Key = std::pair<unsigned, std::string>; // record, tag

bool repeats(const Entries& entries) {
  std::map<Key, bool> seen;
  for (const auto& entry : entries)
    if (!seen.emplace(Key(entry.record, entry.tag), true).second)
      return true;
  return false;
}

// The record in which each tag of a block is first found.
std::map<std::string, unsigned> first_records(const Entries& entries) {
  std::map<std::string, unsigned> records;
  for (const auto& entry : entries)
    records.emplace(entry.tag, entry.record);
  return records;
}

class Document {
 public:
  explicit Document(size_t limit) : limit_(limit) {}
  void Add(const std::string& group, const char* tag, const std::string& value) {
    json_ += json_.empty() ? "[{\n  \"" : ",\n  \"";
    json_ += group;
    json_ += ':';
    json_ += tag;
    json_ += "\": \"";
    json_ += value;
    json_ += '"';
    expect(json_.size() <= limit_, "too much metadata in the range");
  }
  std::string Finish() {
    return json_.empty() ? "[{}]" : json_ + "\n}]";
  }

 private:
  size_t limit_;
  std::string json_;
};

// A HERO11 with GPS writes each fix twice, as GPS5 and as GPS9, so a document can hold a tag more than once and
// ExifTool's JSON keeps one of them: the first found, except in the one document where the tag was first found
// in the file, where it keeps the last. That document is looked for in the track's first packet only, whose
// tags `first_packet` maps to the record they were first found in.
void add_packet(
    Document& document,
    const std::string& group,
    const Packet& packet,
    const Entries& entries,
    const std::map<std::string, unsigned>* first_packet) {
  document.Add(group, "SampleTime", packet.time);
  document.Add(group, "SampleDuration", packet.duration);
  std::map<Key, std::string> kept;
  for (const auto& entry : entries) {
    const auto inserted = kept.emplace(Key(entry.record, entry.tag), entry.value);
    if (inserted.second)
      continue;
    expect(first_packet != nullptr, "a repeated tag without the first packet");
    const auto first = first_packet->find(entry.tag);
    expect(first != first_packet->end() && first->second == 0, "a repeated tag first found elsewhere");
    if (packet.index == 0 && entry.record == 0)
      inserted.first->second = entry.value;
  }
  for (const auto& [key, value] : kept)
    document.Add(key.first ? group + "-" + std::to_string(key.first) : group, key.second.c_str(), value);
}

std::string read_document(const File& file, double first_seconds, double last_seconds) {
  const Allowance allowance = allowance_for(last_seconds - first_seconds);
  const Layout layout = read_layout(file);
  expect(layout.movie.size <= kMaxMovieBytes, "an oversized moov atom");
  const auto movie_bytes = file.Read(layout.movie.offset, layout.movie.size);
  // After moov, which a camera writes last: these bytes are then already in the page cache.
  expect(!ends_like_a_trailer(file), "an end that reads as another format's trailer");
  const Movie movie = read_movie({movie_bytes.data(), movie_bytes.size()});

  Gpmf settings(Block::kSettings, allowance.document_bytes);
  settings.Walk(movie.settings);
  const auto setting = [&](const char* tag) -> const std::string* {
    const std::string* found = nullptr;
    for (const auto& entry : settings.entries) {
      if (std::strcmp(entry.tag, tag) != 0)
        continue;
      expect(!found, "a repeated camera setting");
      found = &entry.value;
    }
    return found;
  };
  // Parse takes the camera for a GoPro from these, and the frame rate from the GPMF one when there is one.
  expect(setting("VideoFrameRate") != nullptr, "no GPMF frame rate");

  Document document(allowance.document_bytes);
  const auto add_setting = [&](const char* tag) {
    if (const auto* value = setting(tag))
      document.Add("GoPro:Main", tag, *value);
  };
  add_setting("Model");
  add_setting("CameraSerialNumber");
  if (!movie.lens.empty())
    document.Add("UserData:Main", "LensSerialNumber", movie.lens);
  if (!movie.firmware.empty())
    document.Add("UserData:Main", "FirmwareVersion", movie.firmware);
  add_setting("FirmwareVersion");
  add_setting("ExposureCompensation");
  add_setting("WhiteBalance");
  add_setting("Sharpness");
  document.Add("QuickTime:Main", "CreateDate", movie.created);
  add_setting("VideoFrameRate");

  // One packet at a time: the document is the only thing that grows with the range.
  const Selection selection = select_packets(movie, first_seconds, last_seconds, allowance);
  std::map<std::string, unsigned> first_packet;
  bool has_first_packet = false;
  for (const auto& packet : selection.packets) {
    const Entries entries = read_packet(file, layout, packet, allowance.document_bytes);
    if (!has_first_packet && repeats(entries)) {
      expect(selection.first.size <= kMaxPacketBytes, "an oversized GPMF packet");
      first_packet = first_records(
          packet.index == 0 ? entries : read_packet(file, layout, selection.first, allowance.document_bytes));
      has_first_packet = true;
    }
    add_packet(
        document,
        "Track" + std::to_string(movie.track) + ":Doc" + std::to_string(packet.index + 1),
        packet,
        entries,
        has_first_packet ? &first_packet : nullptr);
  }
  return document.Finish();
}

} // namespace

absl::StatusOr<GoproFrameDocument> ReadGoproFrameDocument(
    const std::filesystem::path& video,
    double first_seconds,
    double last_seconds) {
  if (!std::isfinite(first_seconds) || !std::isfinite(last_seconds) || first_seconds < 0 ||
      last_seconds < first_seconds)
    return absl::InvalidArgumentError("Invalid calibration frame time range");
  const File file(video);
  if (!file.is_open())
    return absl::NotFoundError("Cannot open camera metadata source: " + video.string() + ": " + file.error());
  try {
    return GoproFrameDocument{read_document(file, first_seconds, last_seconds), {}};
  } catch (const Declined& declined) {
    return GoproFrameDocument{{}, declined.why};
  } catch (const ReadFailure& failure) {
    return absl::DataLossError("Cannot read camera metadata from " + video.string() + ": " + failure.message);
  } catch (const std::exception& error) {
    // Out of memory, for one. Calibration runs this beside other work and expects a status.
    return absl::InternalError("Cannot read camera metadata from " + video.string() + ": " + error.what());
  }
}

} // namespace hm::stitching::frame_exif
