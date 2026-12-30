#include "hstream/src/libs/media/Mp4Splice.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace hm::media {
namespace {
using Wide = __int128;

// A movie box is read whole. A recorded game's is 8 MB; this bounds what a file can ask for.
constexpr uint64_t kMaximumMovieBoxBytes = uint64_t{1} << 30;
constexpr uint64_t kMaximumFileTypeBoxBytes = 4096;
// Boxes looked at before the movie box is found. A plain MP4 has a handful.
constexpr int kMaximumBoxesBeforeMovie = 1024;
// Samples of one track, of a source and of a cut alike. A day of 120 pictures a second is 10 million;
// a table of samples of one size can claim any number in twelve bytes, and every sample costs 28
// bytes here. With it a cut's index stays far below what a box's 32-bit size can state.
constexpr uint32_t kMaximumSamples = uint32_t{1} << 24;
constexpr size_t kCopyBufferBytes = size_t{4} << 20;
constexpr int64_t kSecond = 1000000000;
constexpr uint64_t kWidest32 = std::numeric_limits<uint32_t>::max();
// HEVC's end of sequence: NAL unit type 36 in layer 0.
constexpr char kEndOfSequence[2] = {0x48, 0x01};

// Every way a call ends without its result.
struct Failure {
  absl::Status status;
};
// What is wrong with a box of the index. ReadMp4Index says of which file.
struct BadBox {
  std::string what;
};
[[noreturn]] void Refuse(const std::string& message) {
  throw Failure{absl::FailedPreconditionError(message)};
}
[[noreturn]] void Damage(const std::string& message) {
  throw Failure{absl::DataLossError(message)};
}
[[noreturn]] void Reject(const std::string& message) {
  throw Failure{absl::InvalidArgumentError(message)};
}
template <typename Work>
auto Guarded(Work&& work) -> decltype(work()) {
  try {
    return work();
  } catch (const Failure& failure) {
    return failure.status;
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("The MP4 index does not fit in memory");
  }
}

int64_t Floor(Wide numerator, Wide denominator) {
  Wide quotient = numerator / denominator;
  if (numerator % denominator != 0 && numerator < 0)
    --quotient;
  return static_cast<int64_t>(quotient);
}
// To the nearest whole number, a half upward.
int64_t Nearest(Wide numerator, Wide denominator) {
  return Floor(2 * numerator + denominator, 2 * denominator);
}
// A track's length on the movie's time scale. Up, as ffmpeg writes it: an edit that ended a fraction
// of a tick early would cut the last picture short.
uint64_t MovieTicks(uint64_t ticks, uint32_t timescale, uint32_t movie_timescale) {
  return static_cast<uint64_t>(-Floor(-(Wide{ticks} * movie_timescale), timescale));
}
int64_t Nanoseconds(int64_t ticks, uint32_t timescale) {
  return Floor(Wide{ticks} * kSecond, timescale);
}
// The last tick at or before a time, and the first at or after it.
int64_t TickAtOrBefore(int64_t ns, uint32_t timescale) {
  return Floor(Wide{ns} * timescale, kSecond);
}
int64_t TickAtOrAfter(int64_t ns, uint32_t timescale) {
  return -Floor(-Wide{ns} * timescale, kSecond);
}

std::string Digits(int64_t value, size_t width) {
  const std::string text = std::to_string(value);
  return text.size() < width ? std::string(width - text.size(), '0') + text : text;
}
// A time at or after zero as hours, minutes, seconds and milliseconds.
std::string Clock(int64_t ns) {
  const int64_t ms = ns / 1000000;
  return Digits(ms / 3600000, 2) + ":" + Digits(ms / 60000 % 60, 2) + ":" + Digits(ms / 1000 % 60, 2) + "." +
      Digits(ms % 1000, 3);
}
// A box's four characters as a message can show them.
std::string Shown(const std::string& type) {
  std::string hexadecimal = "0x";
  bool printable = true;
  for (const unsigned char character : type) {
    printable = printable && character > 0x20 && character < 0x7f;
    hexadecimal += "0123456789abcdef"[character >> 4];
    hexadecimal += "0123456789abcdef"[character & 15];
  }
  return printable ? type : hexadecimal;
}

// A bounded stretch of the index. A read past its end is a damaged file.
class View {
 public:
  View() = default;
  View(const char* data, size_t size) : data_(data), size_(size) {}
  size_t size() const {
    return size_;
  }
  View part(size_t at, size_t count) const {
    Need(at, count);
    return {data_ + at, count};
  }
  View from(size_t at) const {
    Need(at, 0);
    return {data_ + at, size_ - at};
  }
  uint64_t number(size_t at, size_t width) const {
    Need(at, width);
    uint64_t value = 0;
    for (size_t i = 0; i < width; ++i)
      value = (value << 8) | static_cast<unsigned char>(data_[at + i]);
    return value;
  }
  uint32_t u8(size_t at) const {
    return static_cast<uint32_t>(number(at, 1));
  }
  uint32_t u16(size_t at) const {
    return static_cast<uint32_t>(number(at, 2));
  }
  uint32_t u32(size_t at) const {
    return static_cast<uint32_t>(number(at, 4));
  }
  uint64_t u64(size_t at) const {
    return number(at, 8);
  }
  std::string text(size_t at, size_t count) const {
    Need(at, count);
    return std::string(data_ + at, count);
  }
  std::string bytes() const {
    return std::string(data_, size_);
  }

 private:
  void Need(size_t at, size_t count) const {
    if (at > size_ || count > size_ - at)
      throw BadBox{"ends inside one of its boxes"};
  }
  const char* data_ = nullptr;
  size_t size_ = 0;
};

struct Box {
  std::string type;
  View whole, payload;
};
std::vector<Box> Children(View parent) {
  std::vector<Box> boxes;
  size_t at = 0;
  // Fewer than eight bytes left is padding, which players pass over too.
  while (parent.size() - at >= 8) {
    uint64_t size = parent.u32(at);
    const std::string type = parent.text(at + 4, 4);
    size_t header = 8;
    if (size == 1) {
      size = parent.u64(at + 8);
      header = 16;
    } else if (size == 0) {
      size = parent.size() - at;
    }
    if (size < header || size > parent.size() - at)
      throw BadBox{"holds a box (" + Shown(type) + ") that does not fit the box around it"};
    boxes.push_back({type, parent.part(at, size), parent.part(at + header, size - header)});
    at += size;
  }
  return boxes;
}
// The one box of a type among siblings; nullptr where there is none.
const Box* Find(const std::vector<Box>& boxes, const char* type) {
  const Box* found = nullptr;
  for (const auto& box : boxes)
    if (box.type == type) {
      if (found)
        throw BadBox{std::string("holds two ") + type + " boxes where one belongs"};
      found = &box;
    }
  return found;
}
const Box& Need(const std::vector<Box>& boxes, const char* type) {
  const Box* found = Find(boxes, type);
  if (!found)
    throw BadBox{std::string("lacks its ") + type + " box"};
  return *found;
}
// Whether a box that begins with a version has the wide layout. The splice knows versions 0 and 1.
bool IsWide(View payload, const char* type) {
  const uint32_t version = payload.u8(0);
  if (version > 1)
    throw BadBox{std::string("holds a ") + type + " box of a version the splice does not know"};
  return version == 1;
}

uint64_t Number(const std::string& bytes) {
  uint64_t value = 0;
  for (const unsigned char byte : bytes)
    value = (value << 8) | byte;
  return value;
}

// The bits of a parameter set's payload. A unit holds a byte of 3 after two bytes of zero wherever
// its payload would otherwise look like the start of a unit; those bytes are no payload.
class Bits {
 public:
  explicit Bits(View payload) {
    int zeros = 0;
    for (size_t at = 0; at < payload.size(); ++at) {
      const uint32_t byte = payload.u8(at);
      if (zeros >= 2 && byte == 3) {
        zeros = 0;
        continue;
      }
      zeros = byte == 0 ? zeros + 1 : 0;
      bytes_.push_back(static_cast<unsigned char>(byte));
    }
  }
  // The next bits as a number: of more than 32 bits, which Skip passes over, the last 32.
  uint32_t Take(int count) {
    uint32_t value = 0;
    for (; count > 0; --count, ++at_) {
      if (at_ / 8 >= bytes_.size())
        throw BadBox{"holds a sequence parameter set that ends early"};
      // A checked read: what these bytes hold comes from a file.
      value = (value << 1) | ((bytes_.at(at_ / 8) >> (7 - at_ % 8)) & 1u);
    }
    return value;
  }
  void Skip(int count) {
    Take(count);
  }
  // A number in the code that writes small ones short: as many zero bits as the number plus one has
  // bits after its first, then the number plus one.
  uint32_t Counted() {
    int zeros = 0;
    while (Take(1) == 0)
      if (++zeros > 31)
        throw BadBox{"holds a sequence parameter set with a number the splice does not read"};
    return (uint32_t{1} << zeros) - 1 + Take(zeros);
  }

 private:
  std::vector<unsigned char> bytes_;
  size_t at_ = 0;
};

// The reorder depth an HEVC sequence parameter set states: the most of its sps_max_num_reorder_pics.
// `unit` is the whole NAL unit. A set of another layer than the first says nothing of the stream a
// player decodes, and is laid out otherwise.
uint32_t ReorderDepth(View unit) {
  if (((unit.u16(0) >> 3) & 0x3f) != 0)
    return 0;
  Bits bits(unit.from(2));
  bits.Skip(4); // sps_video_parameter_set_id
  const uint32_t highest = bits.Take(3); // sps_max_sub_layers_minus1: the highest sub-layer's number
  bits.Skip(1); // sps_temporal_id_nesting_flag
  // The profile, tier and level: 88 bits of profile and tier and 8 of level for the stream as a
  // whole, then for each sub-layer two flags that say which of the two it states for itself.
  constexpr int kProfileBits = 88, kLevelBits = 8;
  bits.Skip(kProfileBits + kLevelBits);
  bool states_profile[8] = {}, states_level[8] = {};
  for (uint32_t layer = 0; layer < highest; ++layer) {
    states_profile[layer] = bits.Take(1) != 0;
    states_level[layer] = bits.Take(1) != 0;
  }
  // With sub-layers the flags are filled up to eight pairs.
  if (highest > 0)
    bits.Skip(2 * static_cast<int>(8 - highest));
  for (uint32_t layer = 0; layer < highest; ++layer) {
    if (states_profile[layer])
      bits.Skip(kProfileBits);
    if (states_level[layer])
      bits.Skip(kLevelBits);
  }
  bits.Counted(); // sps_seq_parameter_set_id
  if (bits.Counted() == 3) // chroma_format_idc
    bits.Skip(1); // separate_colour_plane_flag
  bits.Counted(); // pic_width_in_luma_samples
  bits.Counted(); // pic_height_in_luma_samples
  if (bits.Take(1) != 0) // conformance_window_flag
    for (int side = 0; side < 4; ++side)
      bits.Counted();
  bits.Counted(); // bit_depth_luma_minus8
  bits.Counted(); // bit_depth_chroma_minus8
  bits.Counted(); // log2_max_pic_order_cnt_lsb_minus4
  // The buffering of each sub-layer, or of the highest alone, which then holds for all.
  const bool each = bits.Take(1) != 0; // sps_sub_layer_ordering_info_present_flag
  uint32_t depth = 0;
  for (uint32_t layer = each ? 0 : highest; layer <= highest; ++layer) {
    bits.Counted(); // sps_max_dec_pic_buffering_minus1
    depth = std::max(depth, bits.Counted()); // sps_max_num_reorder_pics
    bits.Counted(); // sps_max_latency_increase_plus1
  }
  return depth;
}

// The source, open for reading.
class File {
 public:
  explicit File(const std::filesystem::path& path) : name_(path.string()) {
    fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) {
      const int code = errno;
      if (code == ENOENT || code == ENOTDIR)
        throw Failure{absl::NotFoundError(name_ + " is not there")};
      throw Failure{absl::UnavailableError("Cannot open " + name_ + ": " + std::strerror(code))};
    }
    struct stat status {};
    if (::fstat(fd_, &status) != 0 || !S_ISREG(status.st_mode)) {
      ::close(fd_);
      Refuse(name_ + " is not a regular file");
    }
    size_ = static_cast<uint64_t>(status.st_size);
  }
  ~File() {
    ::close(fd_);
  }
  File(const File&) = delete;
  File& operator=(const File&) = delete;
  uint64_t size() const {
    return size_;
  }
  const std::string& name() const {
    return name_;
  }
  // Exactly `count` bytes. A file that ends before them is not what its index says.
  void Read(uint64_t offset, char* data, size_t count) const {
    size_t done = 0;
    while (done < count) {
      const auto got = ::pread(fd_, data + done, count - done, static_cast<off_t>(offset + done));
      if (got < 0 && errno == EINTR)
        continue;
      if (got < 0)
        throw Failure{absl::UnavailableError("Cannot read " + name_ + ": " + std::strerror(errno))};
      if (got == 0)
        Damage(name_ + " ends before the bytes its index names");
      done += static_cast<size_t>(got);
    }
  }
  std::string Read(uint64_t offset, size_t count) const {
    std::string bytes(count, '\0');
    Read(offset, bytes.data(), count);
    return bytes;
  }

 private:
  std::string name_;
  int fd_ = -1;
  uint64_t size_ = 0;
};

// What the file's top level holds for a splice: its file type box and its movie box, each whole.
struct TopLevel {
  std::string file_type, movie;
};
TopLevel ReadTopLevel(const File& file) {
  TopLevel top;
  // What is wrong with the file where its boxes end without a movie box. A file that has shown no
  // file type box by then is most likely no MP4 at all: a list of ranges given as the source, say.
  // The four bytes where a box has its name are then no name, and they are not repeated.
  const auto fault = [&](const std::string& what) {
    return file.name() +
        (top.file_type.empty() ? " is not an MP4: it holds neither a file type box nor a movie box" : what);
  };
  uint64_t at = 0;
  for (int boxes = 0; at < file.size(); ++boxes) {
    if (boxes >= kMaximumBoxesBeforeMovie)
      Damage(fault(" holds no movie box among its first boxes"));
    if (file.size() - at < 8)
      Damage(fault(" ends inside a box header"));
    const std::string head = file.Read(at, 8);
    uint64_t size = Number(head.substr(0, 4));
    const std::string type = head.substr(4);
    uint64_t header = 8;
    if (size == 1) {
      if (file.size() - at < 16)
        Damage(fault(" ends inside a box header"));
      size = Number(file.Read(at + 8, 8));
      header = 16;
    } else if (size == 0) {
      size = file.size() - at;
    }
    if (size < header)
      Damage(fault(" holds a box (" + Shown(type) + ") smaller than its own header"));
    if (type == "moof")
      Refuse(file.name() + " is a fragmented MP4: a splice takes a file with one index");
    const bool movie = type == "moov";
    if (movie || type == "ftyp") {
      if (size > file.size() - at)
        Damage(file.name() + " ends inside its " + type + " box");
      if (size > (movie ? kMaximumMovieBoxBytes : kMaximumFileTypeBoxBytes))
        Refuse(file.name() + " has a " + type + " box larger than the splice reads");
      (movie ? top.movie : top.file_type) = file.Read(at, static_cast<size_t>(size));
      if (movie)
        return top;
    }
    if (size > file.size() - at)
      Damage(fault(" ends inside its " + Shown(type) + " box, before any movie box"));
    at += size;
  }
  Damage(fault(" holds no movie box"));
}

// The tables of a sample table box as one row a sample.
void ReadSamples(const std::vector<Box>& stbl, const std::string& name, Mp4SampleTable* table) {
  const View sizes = Need(stbl, "stsz").payload;
  const uint32_t fixed = sizes.u32(4), count = sizes.u32(8);
  if (count > kMaximumSamples)
    Refuse(name + " has more samples in a track than the splice takes");
  table->size.resize(count);
  for (uint32_t i = 0; i < count; ++i)
    table->size[i] = fixed ? fixed : sizes.u32(12 + size_t{4} * i);

  const View times = Need(stbl, "stts").payload;
  for (uint32_t entry = 0, entries = times.u32(4); entry < entries; ++entry) {
    const uint32_t run = times.u32(8 + size_t{8} * entry), delta = times.u32(12 + size_t{8} * entry);
    if (run > count - table->duration.size())
      Damage(name + " states more sample durations than it has samples");
    table->duration.insert(table->duration.end(), run, delta);
  }
  if (table->duration.size() != count)
    Damage(name + " states fewer sample durations than it has samples");
  table->decode_time.resize(size_t{count} + 1);
  for (uint32_t i = 0; i < count; ++i)
    table->decode_time[i + 1] = table->decode_time[i] + table->duration[i];

  if (const Box* offsets = Find(stbl, "ctts")) {
    for (uint32_t entry = 0, entries = offsets->payload.u32(4); entry < entries; ++entry) {
      const uint32_t run = offsets->payload.u32(8 + size_t{8} * entry);
      // Signed in both versions of the box, as players read it.
      const auto offset = static_cast<int32_t>(offsets->payload.u32(12 + size_t{8} * entry));
      if (run > count - table->composition_offset.size())
        Damage(name + " states more composition offsets than it has samples");
      table->composition_offset.insert(table->composition_offset.end(), run, offset);
    }
    if (table->composition_offset.size() != count)
      Damage(name + " states fewer composition offsets than it has samples");
  }

  if (const Box* sync = Find(stbl, "stss")) {
    const uint32_t entries = sync->payload.u32(4);
    if (entries > count)
      Damage(name + " lists more sync samples than it has samples");
    for (uint32_t entry = 0; entry < entries; ++entry) {
      const uint32_t number = sync->payload.u32(8 + size_t{4} * entry);
      if (number < 1 || number > count || (!table->sync.empty() && number - 1 <= table->sync.back()))
        Damage(name + " lists its sync samples out of order or outside the track");
      table->sync.push_back(number - 1);
    }
  } else {
    table->every_sample_syncs = true;
  }

  const Box* wide = Find(stbl, "co64");
  const View chunks = wide ? wide->payload : Need(stbl, "stco").payload;
  const size_t width = wide ? 8 : 4;
  const uint32_t chunk_count = chunks.u32(4);
  const View runs = Need(stbl, "stsc").payload;
  const uint32_t run_count = runs.u32(4);
  table->offset.resize(count);
  uint32_t sample = 0, previous_first = 0;
  for (uint32_t run = 0; run < run_count; ++run) {
    const size_t at = 8 + size_t{12} * run;
    const uint32_t first = runs.u32(at), per_chunk = runs.u32(at + 4);
    if (first <= previous_first || per_chunk == 0)
      Damage(name + " places its samples in chunks that are out of order or empty");
    if (runs.u32(at + 8) != 1)
      Refuse(name + " has more than one sample description in a track");
    previous_first = first;
    const uint32_t last = run + 1 < run_count ? runs.u32(at + 12) - 1 : chunk_count;
    for (uint32_t chunk = first; chunk <= last && chunk <= chunk_count && sample < count; ++chunk) {
      uint64_t where = chunks.number(8 + width * (chunk - 1), width);
      for (uint32_t i = 0; i < per_chunk && sample < count; ++i, ++sample) {
        table->offset[sample] = where;
        where += table->size[sample];
      }
    }
  }
  if (sample != count)
    Damage(name + " does not place every sample in a chunk");
}

// The track's place on the movie's timeline: nothing, or one edit that plays the media as it is,
// with or without an empty edit before it.
void ReadEdits(const std::vector<Box>& trak, uint32_t movie_timescale, const std::string& name, Mp4SampleTable* table) {
  const Box* edits = Find(trak, "edts");
  if (!edits)
    return;
  const auto in_edits = Children(edits->payload);
  const Box* list = Find(in_edits, "elst");
  if (!list)
    return;
  const bool wide = IsWide(list->payload, "elst");
  uint64_t empty = 0;
  int64_t media_time = 0;
  bool played = false;
  for (uint32_t entry = 0, entries = list->payload.u32(4); entry < entries; ++entry) {
    const size_t at = 8 + size_t{wide ? 20u : 12u} * entry;
    const uint64_t length = wide ? list->payload.u64(at) : list->payload.u32(at);
    const int64_t time =
        wide ? static_cast<int64_t>(list->payload.u64(at + 8)) : static_cast<int32_t>(list->payload.u32(at + 4));
    const uint32_t rate = list->payload.u32(at + (wide ? 16 : 8));
    if (played)
      Refuse(name + " has a track with more than one edit");
    if (time == -1) {
      empty += length;
      continue;
    }
    if (time < 0)
      Damage(name + " has an edit that begins before its media");
    if (rate != 0x00010000)
      Refuse(name + " has an edit that changes the speed");
    played = true;
    media_time = time;
  }
  table->timeline_origin = media_time - Nearest(Wide{empty} * table->timescale, movie_timescale);
}

struct Track {
  std::string handler, entry_type;
  View entry; // the payload of its one sample entry
  Mp4SampleTable table;
};
Track ReadTrack(const Box& trak, uint32_t movie_timescale, const std::string& name) {
  Track track;
  const auto in_track = Children(trak.payload);
  const auto in_media = Children(Need(in_track, "mdia").payload);
  const View handler = Need(in_media, "hdlr").payload;
  track.handler = handler.text(8, 4);
  if (track.handler != "vide" && track.handler != "soun")
    return track;
  // The two headers whose durations a cut file states anew: each has to hold its field.
  const View header = Need(in_track, "tkhd").payload;
  const bool wide_track = IsWide(header, "tkhd");
  header.part(wide_track ? 28 : 20, wide_track ? 8 : 4);
  const View media_header = Need(in_media, "mdhd").payload;
  const bool wide = IsWide(media_header, "mdhd");
  media_header.part(wide ? 24 : 16, wide ? 8 : 4);
  track.table.timescale = media_header.u32(wide ? 20 : 12);
  if (track.table.timescale == 0)
    Damage(name + " has a track without a time scale");
  track.table.track_header = header.bytes();
  track.table.media_header = media_header.bytes();
  track.table.handler = handler.bytes();
  const auto in_information = Children(Need(in_media, "minf").payload);
  for (const auto& box : in_information)
    if (box.type != "stbl")
      track.table.media_information += box.whole.bytes();
  const auto stbl = Children(Need(in_information, "stbl").payload);
  const Box& description = Need(stbl, "stsd");
  track.table.sample_description = description.whole.bytes();
  if (description.payload.u32(4) > 1)
    Refuse(name + " has more than one sample description in a track");
  const auto entries = Children(description.payload.from(8));
  if (entries.empty())
    Damage(name + " has a track without a sample description");
  track.entry_type = entries.front().type;
  track.entry = entries.front().payload;
  ReadSamples(stbl, name, &track.table);
  ReadEdits(in_track, movie_timescale, name, &track.table);
  return track;
}

// What the video's sample entry says: the codec, the picture's size, and the configuration record
// with its parameter sets.
void ReadVideoDescription(const Track& track, const std::string& name, Mp4Index* index) {
  const bool h264 = track.entry_type == "avc1" || track.entry_type == "avc3";
  if (!h264 && track.entry_type != "hvc1" && track.entry_type != "hev1")
    Refuse(
        name + " has video of a kind the splice does not take (" + Shown(track.entry_type) +
        "): it takes HEVC and H.264");
  index->codec = h264 ? Mp4Index::Codec::kH264 : Mp4Index::Codec::kHevc;
  index->width = static_cast<int>(track.entry.u16(24));
  index->height = static_cast<int>(track.entry.u16(26));
  const auto in_entry = Children(track.entry.from(78));
  const View record = Need(in_entry, h264 ? "avcC" : "hvcC").payload;
  index->codec_configuration = record.bytes();
  bool has_sets = false;
  if (h264) {
    index->nal_length_size = static_cast<int>(record.u8(4) & 3) + 1;
    const uint32_t sequence_sets = record.u8(5) & 0x1f;
    size_t at = 6;
    for (uint32_t i = 0; i < sequence_sets; ++i)
      at += 2 + record.u16(at);
    has_sets = sequence_sets > 0 && record.u8(at) > 0;
  } else {
    index->nal_length_size = static_cast<int>(record.u8(21) & 3) + 1;
    bool video_set = false, sequence_set = false, picture_set = false;
    size_t at = 23;
    for (uint32_t arrays = record.u8(22); arrays > 0; --arrays) {
      const uint32_t type = record.u8(at) & 0x3f, units = record.u16(at + 1);
      at += 3;
      for (uint32_t i = 0; i < units; ++i) {
        const uint32_t length = record.u16(at);
        if (type == 33)
          index->reorder_depth = std::max(index->reorder_depth, ReorderDepth(record.part(at + 2, length)));
        at += 2 + length;
      }
      video_set |= type == 32 && units > 0;
      sequence_set |= type == 33 && units > 0;
      picture_set |= type == 34 && units > 0;
    }
    has_sets = video_set && sequence_set && picture_set;
  }
  if (index->nal_length_size == 3)
    Damage(name + " states a NAL unit length of three bytes");
  if (!has_sets)
    Refuse(name + " has video whose parameter sets are not in its sample description");
}

// The plan places pictures by their times, so the track's times have to rise with its samples. (What
// the stream does beyond what the times say is `reorder_depth`.)
void CheckOrder(const Mp4Index& index, const std::string& name) {
  const Mp4SampleTable& video = index.video;
  for (size_t sample = 1; sample < video.samples(); ++sample) {
    if (video.presentation(sample) < video.presentation(sample - 1))
      Refuse(
          name +
          " presents its pictures in another order than it decodes them (B frames), which the splice does not take");
    if (video.presentation(sample) == video.presentation(sample - 1))
      Refuse(name + " presents two pictures at one time");
  }
  if (index.audio)
    for (const int32_t offset : index.audio->composition_offset)
      if (offset != 0)
        Refuse(name + " has sound with composition offsets");
}
void CheckExtents(const Mp4SampleTable& table, uint64_t file_size, const std::string& name) {
  for (size_t sample = 0; sample < table.samples(); ++sample)
    if (table.size[sample] > file_size || table.offset[sample] > file_size - table.size[sample])
      Damage(name + " ends before the bytes its index names");
}

// An index is a plain struct: one a caller hands in is held to the shape ReadMp4Index gives it.
bool Holds(const Mp4SampleTable& table) {
  const size_t samples = table.size.size();
  return table.timescale != 0 && table.offset.size() == samples && table.duration.size() == samples &&
      table.decode_time.size() == samples + 1 &&
      (table.composition_offset.empty() || table.composition_offset.size() == samples) &&
      (table.sync.empty() || table.sync.back() < samples);
}
void CheckIndex(const Mp4Index& index) {
  if (!Holds(index.video) || index.video.samples() == 0 || (index.audio && !Holds(*index.audio)) ||
      (index.nal_length_size != 1 && index.nal_length_size != 2 && index.nal_length_size != 4))
    Reject("The index is not one that was read from a file");
}

// The first sample presented at or after a media time; the sample count where none is.
size_t FirstAtOrAfter(const Mp4SampleTable& table, int64_t ticks) {
  size_t low = 0, high = table.samples();
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (table.presentation(middle) < ticks)
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}
// The sync sample at or before a sample; -1 where none is, as before the first sample.
int64_t SyncAtOrBefore(const Mp4SampleTable& table, int64_t sample) {
  if (table.every_sample_syncs || sample < 0)
    return std::max<int64_t>(sample, -1);
  const auto after = std::upper_bound(table.sync.begin(), table.sync.end(), static_cast<uint32_t>(sample));
  return after == table.sync.begin() ? -1 : static_cast<int64_t>(*(after - 1));
}
// The first sync sample at or after a sample; the sample count where none is.
size_t SyncAtOrAfter(const Mp4SampleTable& table, size_t sample) {
  if (table.every_sample_syncs)
    return sample;
  const auto found = std::lower_bound(table.sync.begin(), table.sync.end(), sample);
  return found == table.sync.end() ? table.samples() : *found;
}
// The boundary between two frames nearest a media time, from 0 to the frame count: before the first
// frame it is 0, after the last one the frame count, and halfway between two the later one.
size_t NearestBoundary(const std::vector<uint64_t>& boundaries, int64_t ticks) {
  const uint64_t time = std::min(static_cast<uint64_t>(std::max<int64_t>(ticks, 0)), boundaries.back());
  // The first boundary at or after the time; the one before it may be nearer.
  const auto after =
      static_cast<size_t>(std::lower_bound(boundaries.begin(), boundaries.end(), time) - boundaries.begin());
  return after > 0 && time - boundaries[after - 1] < boundaries[after] - time ? after - 1 : after;
}

// The NAL unit type of a video sample's first slice; -1 where it holds none.
int FirstSlice(const File& file, const Mp4Index& index, size_t sample) {
  const bool hevc = index.codec == Mp4Index::Codec::kHevc;
  const uint64_t begin = index.video.offset[sample], size = index.video.size[sample];
  const uint64_t prefix = static_cast<uint64_t>(index.nal_length_size), header = hevc ? 2 : 1;
  for (uint64_t at = 0; at + prefix + header <= size;) {
    const std::string head = file.Read(begin + at, static_cast<size_t>(prefix + header));
    const uint64_t length = Number(head.substr(0, static_cast<size_t>(prefix)));
    if (length < header || length > size - at - prefix)
      Damage(file.name() + " has a video sample that is not a sequence of NAL units");
    const auto first = static_cast<unsigned char>(head[static_cast<size_t>(prefix)]);
    const int type = hevc ? (first >> 1) & 0x3f : first & 0x1f;
    if (hevc ? type < 32 : (type >= 1 && type <= 5))
      return type;
    at += prefix + length;
  }
  return -1;
}
// Whether a first slice of that type starts a coded video sequence: an IDR picture.
bool IsIdr(int type, bool hevc) {
  return hevc ? type == 19 || type == 20 : type == 5;
}
std::string EndOfSequenceUnit(const Mp4Index& index) {
  std::string unit(static_cast<size_t>(index.nal_length_size), '\0');
  unit.back() = static_cast<char>(sizeof(kEndOfSequence));
  return unit.append(kEndOfSequence, sizeof(kEndOfSequence));
}
// Whether a sample already ends with that unit, as the last sample of a range of an earlier cut does.
bool EndsSequence(const File& file, const Mp4Index& index, size_t sample) {
  const std::string unit = EndOfSequenceUnit(index);
  const uint64_t size = index.video.size[sample];
  return size >= unit.size() && file.Read(index.video.offset[sample] + size - unit.size(), unit.size()) == unit;
}

// Samples that lie one after another in the cut file: a chunk of it.
struct Run {
  bool video = false;
  size_t first = 0;
  uint32_t count = 0;
  bool end_of_sequence = false; // the unit follows the run's last sample
  uint64_t bytes = 0;
};
// The cut file: everything before its first sample, then the runs.
struct Layout {
  std::string head;
  std::vector<Run> runs;
  uint64_t media = 0;
};

class Out {
 public:
  void u8(uint64_t value) {
    Put(value, 1);
  }
  void u32(uint64_t value) {
    Put(value, 4);
  }
  void u64(uint64_t value) {
    Put(value, 8);
  }
  void raw(const std::string& bytes) {
    bytes_ += bytes;
  }
  size_t Begin(const char* type) {
    const size_t at = bytes_.size();
    u32(0);
    bytes_.append(type, 4);
    return at;
  }
  void End(size_t at) {
    Out size;
    size.u32(bytes_.size() - at);
    bytes_.replace(at, 4, size.bytes_);
  }
  void Whole(const char* type, const std::string& payload) {
    const size_t at = Begin(type);
    raw(payload);
    End(at);
  }
  size_t size() const {
    return bytes_.size();
  }
  std::string Take() {
    return std::move(bytes_);
  }

 private:
  void Put(uint64_t value, int width) {
    for (int i = width - 1; i >= 0; --i)
      bytes_.push_back(static_cast<char>(value >> (8 * i)));
  }
  std::string bytes_;
};

// A header box's payload with its duration stated anew, in the layout the source wrote it in.
std::string WithDuration(std::string payload, size_t narrow, size_t wide, uint64_t duration) {
  // An empty payload reads as a zero here, and is then too short for either layout.
  const bool is_wide = payload[0] == 1;
  const size_t at = is_wide ? wide : narrow, width = is_wide ? 8 : 4;
  if (payload.size() < at + width)
    Reject("The index does not hold the headers of the file it was read from");
  if (!is_wide && duration > kWidest32)
    Reject("The cut is longer than the source's headers can state");
  Out stated;
  if (is_wide)
    stated.u64(duration);
  else
    stated.u32(duration);
  return payload.replace(at, width, stated.Take());
}

// A table of (count, value) runs, as stts and ctts are.
class Runs {
 public:
  void Add(uint32_t value) {
    if (!runs_.empty() && runs_.back().second == value)
      ++runs_.back().first;
    else
      runs_.emplace_back(1, value);
  }
  void Write(Out* out) const {
    out->u32(runs_.size());
    for (const auto& run : runs_) {
      out->u32(run.first);
      out->u32(run.second);
    }
  }

 private:
  std::vector<std::pair<uint32_t, uint32_t>> runs_;
};

// One track of the cut file. `media_ticks` is the length of what it holds; `first_sample_at` where
// the cut file's first sample lies.
void WriteTrack(
    Out* out,
    const Mp4Index& index,
    const SplicePlan& plan,
    const std::vector<Run>& runs,
    bool video,
    uint64_t media_ticks,
    uint64_t first_sample_at) {
  const Mp4SampleTable& table = video ? index.video : *index.audio;
  const uint64_t unit = EndOfSequenceUnit(index).size();
  // What the cut holds of the track, in order: each sample and the bytes added behind it.
  const auto each = [&](const auto& visit) {
    for (const auto& piece : plan.pieces) {
      const auto first = static_cast<size_t>(video ? piece.video_first : piece.audio_first);
      const auto count = static_cast<size_t>(video ? piece.video_count : piece.audio_count);
      for (size_t i = 0; i < count; ++i)
        visit(first + i, video && piece.end_of_sequence && i + 1 == count ? unit : 0);
    }
  };
  const uint64_t movie_ticks = MovieTicks(media_ticks, table.timescale, index.movie_timescale);
  // One edit: all of the cut's media. The video's begins where its first picture is presented, the
  // sound's with its first frame.
  const int64_t media_time = video && !index.video.composition_offset.empty()
      ? index.video.composition_offset[static_cast<size_t>(plan.pieces.front().video_first)]
      : 0;
  const size_t trak = out->Begin("trak");
  out->Whole("tkhd", WithDuration(table.track_header, 20, 28, movie_ticks));
  const size_t edts = out->Begin("edts"), elst = out->Begin("elst");
  if (movie_ticks > kWidest32) {
    out->u32(0x01000000);
    out->u32(1);
    out->u64(movie_ticks);
    out->u64(static_cast<uint64_t>(media_time));
  } else {
    out->u32(0);
    out->u32(1);
    out->u32(movie_ticks);
    out->u32(static_cast<uint64_t>(media_time));
  }
  out->u32(0x00010000);
  out->End(elst);
  out->End(edts);
  const size_t mdia = out->Begin("mdia");
  out->Whole("mdhd", WithDuration(table.media_header, 16, 24, media_ticks));
  out->Whole("hdlr", table.handler);
  const size_t minf = out->Begin("minf");
  out->raw(table.media_information);
  const size_t stbl = out->Begin("stbl");
  out->raw(table.sample_description);

  Runs durations, offsets;
  std::vector<uint32_t> sizes, sync;
  bool has_offsets = false, has_negative_offsets = false;
  each([&](size_t sample, uint64_t added) {
    durations.Add(table.duration[sample]);
    const int32_t offset = table.composition_offset.empty() ? 0 : table.composition_offset[sample];
    offsets.Add(static_cast<uint32_t>(offset));
    has_offsets |= offset != 0;
    has_negative_offsets |= offset < 0;
    // With the unit a sample still fits 32 bits: CheckPlan refuses a plan in which one would not.
    sizes.push_back(static_cast<uint32_t>(table.size[sample] + added));
    if (!table.every_sample_syncs && table.syncs(sample))
      sync.push_back(static_cast<uint32_t>(sizes.size()));
  });
  size_t box = out->Begin("stts");
  out->u32(0);
  durations.Write(out);
  out->End(box);
  if (has_offsets) {
    box = out->Begin("ctts");
    out->u32(has_negative_offsets ? 0x01000000 : 0);
    offsets.Write(out);
    out->End(box);
  }
  if (!table.every_sample_syncs) {
    box = out->Begin("stss");
    out->u32(0);
    out->u32(sync.size());
    for (const uint32_t number : sync)
      out->u32(number);
    out->End(box);
  }
  // Which chunks hold how many samples, and where each chunk lies.
  std::vector<std::pair<uint32_t, uint32_t>> chunk_runs;
  std::vector<uint64_t> chunk_at;
  uint64_t at = first_sample_at;
  for (const Run& run : runs) {
    if (run.video == video) {
      chunk_at.push_back(at);
      if (chunk_runs.empty() || chunk_runs.back().second != run.count)
        chunk_runs.emplace_back(static_cast<uint32_t>(chunk_at.size()), run.count);
    }
    at += run.bytes;
  }
  box = out->Begin("stsc");
  out->u32(0);
  out->u32(chunk_runs.size());
  for (const auto& run : chunk_runs) {
    out->u32(run.first);
    out->u32(run.second);
    out->u32(1);
  }
  out->End(box);
  box = out->Begin("stsz");
  out->u32(0);
  out->u32(0);
  out->u32(sizes.size());
  for (const uint32_t size : sizes)
    out->u32(size);
  out->End(box);
  box = out->Begin("co64");
  out->u32(0);
  out->u32(chunk_at.size());
  for (const uint64_t chunk : chunk_at)
    out->u64(chunk);
  out->End(box);
  out->End(stbl);
  out->End(minf);
  out->End(mdia);
  out->End(trak);
}

std::string WriteMovie(
    const Mp4Index& index,
    const SplicePlan& plan,
    const std::vector<Run>& runs,
    uint64_t first_sample_at) {
  const Mp4SampleTable& video = index.video;
  uint64_t video_ticks = 0, audio_ticks = 0;
  for (const auto& piece : plan.pieces) {
    const auto first = static_cast<size_t>(piece.video_first), count = static_cast<size_t>(piece.video_count);
    video_ticks += video.decode_time[first + count] - video.decode_time[first];
    if (piece.audio_count > 0) {
      const auto frame = static_cast<size_t>(piece.audio_first), frames = static_cast<size_t>(piece.audio_count);
      audio_ticks += index.audio->decode_time[frame + frames] - index.audio->decode_time[frame];
    }
  }
  const bool has_sound = std::any_of(runs.begin(), runs.end(), [](const Run& run) { return !run.video; });
  // The movie is as long as its longer track.
  uint64_t movie_ticks = MovieTicks(video_ticks, video.timescale, index.movie_timescale);
  if (has_sound)
    movie_ticks = std::max(movie_ticks, MovieTicks(audio_ticks, index.audio->timescale, index.movie_timescale));
  Out out;
  const size_t movie = out.Begin("moov");
  out.Whole("mvhd", WithDuration(index.movie_header, 16, 24, movie_ticks));
  WriteTrack(&out, index, plan, runs, true, video_ticks, first_sample_at);
  if (has_sound)
    WriteTrack(&out, index, plan, runs, false, audio_ticks, first_sample_at);
  if (!plan.chapters.empty()) {
    // A Nero chapter list: times in units of 100 ns.
    const size_t user = out.Begin("udta"), list = out.Begin("chpl");
    out.u32(0x01000000);
    out.u32(0);
    out.u8(plan.chapters.size());
    for (const auto& chapter : plan.chapters) {
      out.u64(static_cast<uint64_t>(std::max<int64_t>(chapter.at_ns, 0)) / 100);
      out.u8(chapter.title.size());
      out.raw(chapter.title);
    }
    out.End(list);
    out.End(user);
  }
  out.End(movie);
  return out.Take();
}

// Holds a plan to its index. A plan may come from a caller, and a write follows it sample by sample:
// each thing that is wrong with one has its own name.
void CheckPlan(const Mp4Index& index, const SplicePlan& plan) {
  CheckIndex(index);
  const Mp4SampleTable& video = index.video;
  const uint64_t frames_there = index.audio ? index.audio->samples() : 0;
  if (plan.pieces.empty())
    Reject("The plan holds no range");
  if (plan.chapters.size() > kMaximumSpliceChapters)
    Reject("The plan holds more chapters than a chapter list takes");
  for (const auto& chapter : plan.chapters)
    if (chapter.title.size() > kMaximumSpliceChapterTitleBytes)
      Reject("The plan holds a chapter title longer than a chapter list takes");
  const uint64_t unit = EndOfSequenceUnit(index).size();
  uint64_t pictures = 0, frames = 0;
  for (size_t number = 0; number < plan.pieces.size(); ++number) {
    const auto& piece = plan.pieces[number];
    if (piece.video_first < 0 || piece.video_count < 1 ||
        static_cast<uint64_t>(piece.video_first) + static_cast<uint64_t>(piece.video_count) > video.samples())
      Reject("The plan names pictures the index does not hold");
    if (piece.audio_first < 0 || piece.audio_count < 0 ||
        static_cast<uint64_t>(piece.audio_first) + static_cast<uint64_t>(piece.audio_count) > frames_there)
      Reject("The plan names sound frames the index does not hold");
    if (piece.end_of_sequence && index.codec != Mp4Index::Codec::kHevc)
      Reject("The plan closes a range of a stream that is not HEVC");
    // The unit that closes a range becomes part of the range's last sample, and a cut states a sample's
    // size in 32 bits as its source does: a sample that large is no picture, and is not made larger.
    if (piece.end_of_sequence &&
        video.size[static_cast<size_t>(piece.video_first + piece.video_count - 1)] > kWidest32 - unit)
      Reject(
          "Range " + std::to_string(number + 1) + " ends with a picture too large for the " + std::to_string(unit) +
          " bytes that close an HEVC range: a cut states a sample's size in 32 bits");
    pictures += static_cast<uint64_t>(piece.video_count);
    frames += static_cast<uint64_t>(piece.audio_count);
    // A cut is no larger than a file the splice reads.
    if (pictures > kMaximumSamples || frames > kMaximumSamples)
      Reject("The cut would hold more samples in a track than the splice takes");
  }
  // The cut's one video edit begins where its first picture is presented, which an edit states unsigned.
  if (!video.composition_offset.empty() &&
      video.composition_offset[static_cast<size_t>(plan.pieces.front().video_first)] < 0)
    Reject("The plan begins on a picture with a negative composition offset");
}

// Lays the planned file out, once the plan is held to the index.
Layout Lay(const Mp4Index& index, const SplicePlan& plan) {
  CheckPlan(index, plan);
  const Mp4SampleTable& video = index.video;
  Layout layout;
  const uint64_t unit = EndOfSequenceUnit(index).size();
  for (const auto& piece : plan.pieces) {
    auto picture = static_cast<size_t>(piece.video_first), frame = static_cast<size_t>(piece.audio_first);
    const size_t pictures_end = picture + static_cast<size_t>(piece.video_count);
    const size_t frames_end = frame + static_cast<size_t>(piece.audio_count);
    while (picture < pictures_end) {
      // Pictures up to the one that brings them to half a second, then the sound that plays under them.
      Run shown;
      shown.video = true;
      shown.first = picture;
      for (uint64_t span = 0; picture < pictures_end && span * 2 < video.timescale; ++picture) {
        span += video.duration[picture];
        shown.bytes += video.size[picture];
        ++shown.count;
      }
      if (picture == pictures_end && piece.end_of_sequence) {
        shown.end_of_sequence = true;
        shown.bytes += unit;
      }
      layout.runs.push_back(shown);
      Run heard;
      heard.first = frame;
      const uint64_t played = video.decode_time[picture] - video.decode_time[static_cast<size_t>(piece.video_first)];
      // A frame goes with the pictures it begins under; after the range's last picture, all that is left.
      const auto begins = [&](size_t sample) {
        return index.audio->decode_time[sample] - index.audio->decode_time[static_cast<size_t>(piece.audio_first)];
      };
      while (
          frame < frames_end &&
          (picture == pictures_end || Wide{begins(frame)} * video.timescale < Wide{played} * index.audio->timescale)) {
        heard.bytes += index.audio->size[frame];
        ++heard.count;
        ++frame;
      }
      if (heard.count > 0)
        layout.runs.push_back(heard);
    }
  }
  for (const Run& run : layout.runs)
    layout.media += run.bytes;
  // The index stands before the media, and its size does not depend on where the media lies.
  Out head;
  if (index.file_type.empty())
    head.Whole("ftyp", std::string("isom\0\0\x02\0isomiso2mp41", 20));
  else
    head.raw(index.file_type);
  const uint64_t first_sample_at = head.size() + WriteMovie(index, plan, layout.runs, 0).size() + 16;
  head.raw(WriteMovie(index, plan, layout.runs, first_sample_at));
  head.u32(1);
  head.raw("mdat");
  head.u64(layout.media + 16);
  layout.head = head.Take();
  return layout;
}

void Write(int fd, const char* data, size_t count) {
  size_t done = 0;
  while (done < count) {
    const auto put = ::write(fd, data + done, count - done);
    if (put < 0 && errno == EINTR)
      continue;
    if (put <= 0)
      throw Failure{absl::UnavailableError(std::string("Cannot write the cut file: ") + std::strerror(errno))};
    done += static_cast<size_t>(put);
  }
}
} // namespace

std::string SpliceClock(int64_t ns) {
  return Clock(ns);
}

int64_t Mp4SampleTable::presentation_ns(size_t sample) const {
  return Nanoseconds(presentation(sample) - timeline_origin, timescale);
}
bool Mp4SampleTable::syncs(size_t sample) const {
  return every_sample_syncs || std::binary_search(sync.begin(), sync.end(), sample);
}

namespace {
Mp4Index ReadIndex(const File& file) {
  const std::string& name = file.name();
  const TopLevel top = ReadTopLevel(file);
  const auto whole = Children(View(top.movie.data(), top.movie.size()));
  const auto in_movie = Children(whole.front().payload);
  if (Find(in_movie, "mvex"))
    Refuse(name + " is a fragmented MP4: a splice takes a file with one index");
  const View movie_header = Need(in_movie, "mvhd").payload;
  const bool wide = IsWide(movie_header, "mvhd");
  movie_header.part(wide ? 24 : 16, wide ? 8 : 4);
  Mp4Index index;
  index.file_size = file.size();
  index.file_type = top.file_type;
  index.movie_header = movie_header.bytes();
  index.movie_timescale = movie_header.u32(wide ? 20 : 12);
  if (index.movie_timescale == 0)
    Damage(name + " has no time scale");
  bool has_video = false, has_sound = false;
  for (const auto& box : in_movie) {
    if (box.type != "trak")
      continue;
    Track track = ReadTrack(box, index.movie_timescale, name);
    if (track.handler == "vide") {
      if (has_video)
        Refuse(name + " has more than one video track");
      has_video = true;
      ReadVideoDescription(track, name, &index);
      index.video = std::move(track.table);
    } else if (track.handler == "soun") {
      if (has_sound)
        Refuse(name + " has more than one sound track");
      has_sound = true;
      if (track.entry_type != "mp4a")
        Refuse(name + " has sound that is not AAC (" + Shown(track.entry_type) + ")");
      // A sound track without a frame is no sound.
      if (track.table.samples() > 0)
        index.audio = std::move(track.table);
    } else {
      ++index.other_tracks;
    }
  }
  if (!has_video)
    Refuse(name + " has no video track");
  if (index.video.samples() == 0)
    Damage(name + " has a video track without pictures");
  CheckOrder(index, name);
  CheckExtents(index.video, file.size(), name);
  if (index.audio)
    CheckExtents(*index.audio, file.size(), name);
  return index;
}
} // namespace

absl::StatusOr<Mp4Index> ReadMp4Index(const std::filesystem::path& source) {
  return Guarded([&]() -> absl::StatusOr<Mp4Index> {
    const File file(source);
    try {
      return ReadIndex(file);
    } catch (const BadBox& box) {
      Damage(file.name() + " has an index that " + box.what);
    }
  });
}

absl::StatusOr<SplicePlan> PlanMp4Splice(
    const std::filesystem::path& source,
    const Mp4Index& index,
    const std::vector<SpliceRange>& wanted,
    const SpliceOptions& options) {
  return Guarded([&]() -> absl::StatusOr<SplicePlan> {
    CheckIndex(index);
    const Mp4SampleTable& video = index.video;
    const Mp4SampleTable* audio = index.audio ? &*index.audio : nullptr;
    if (wanted.empty())
      Reject("There is no range to cut");
    if (options.chapters.size() > kMaximumSpliceChapters)
      Reject("A cut file's chapter list holds " + std::to_string(kMaximumSpliceChapters) + " chapters at most");
    const File file(source);
    if (file.size() != index.file_size)
      throw Failure{absl::AbortedError(file.name() + " changed since its index was read")};
    const bool hevc = index.codec == Mp4Index::Codec::kHevc;
    // A stream that may reorder is cut in whole groups of pictures: a range that ended after any
    // other picture could lack one that is decoded after its last and shown before it.
    const bool whole_groups = index.reorder_depth > 0;
    // H.264 starts a range on an IDR picture alone: a picture after another kind of I picture may
    // refer to pictures before it. HEVC's other sync pictures are places to start by the codec's
    // rules, but not for every decoder (SpliceOptions::idr_only); and in a stream that reorders,
    // pictures decoded after such a picture may be shown before it and need what was cut away.
    const bool on_idr = !hevc || options.idr_only || whole_groups;
    const auto is_idr = [&](int64_t sample) {
      return IsIdr(FirstSlice(file, index, static_cast<size_t>(sample)), hevc);
    };
    const auto offset_of = [&](size_t sample) {
      return video.composition_offset.empty() ? 0 : video.composition_offset[sample];
    };
    const size_t last_picture = video.samples() - 1;
    const int64_t video_end = video.presentation(last_picture) + video.duration[last_picture];
    SplicePlan plan;
    // The cut file's running lengths, each in its track's ticks, and its first picture's offset.
    int64_t video_ticks = 0, audio_ticks = 0, first_offset = 0;
    for (size_t number = 0; number < wanted.size(); ++number) {
      const SpliceRange& range = wanted[number];
      if (range.start_ns < 0)
        Reject("Range " + std::to_string(number + 1) + " begins before the source's start");
      const std::string label =
          "Range " + std::to_string(number + 1) + " (" + Clock(range.start_ns) + " to " + Clock(range.end_ns) + ")";
      if (range.end_ns <= range.start_ns)
        Reject(label + " is empty or reversed");
      const int64_t from = TickAtOrBefore(range.start_ns, video.timescale) + video.timeline_origin;
      const int64_t to = TickAtOrAfter(range.end_ns, video.timescale) + video.timeline_origin;
      size_t stop = FirstAtOrAfter(video, to);
      if (stop == 0 || from >= video_end)
        Reject(
            label + " holds no picture: the video runs from " + Clock(video.presentation_ns(0)) + " to " +
            Clock(Nanoseconds(video_end - video.timeline_origin, video.timescale)));
      // The picture on the screen at the range's start, or the first one where the range begins before
      // the pictures do; then back to one a decoder can start on.
      const size_t after = std::max<size_t>(FirstAtOrAfter(video, from + 1), 1);
      int64_t start = SyncAtOrBefore(video, static_cast<int64_t>(after) - 1);
      while (start >= 0 && on_idr && !is_idr(start))
        start = SyncAtOrBefore(video, start - 1);
      if (start < 0)
        Refuse(
            label +
            (on_idr ? " has no IDR picture at or before its start" : " has no key frame at or before its start"));
      const auto first = static_cast<size_t>(start);
      if (whole_groups)
        stop = SyncAtOrAfter(video, stop);
      const size_t last = stop - 1;
      SplicePlan::Piece piece;
      piece.video_first = start;
      piece.video_count = static_cast<int64_t>(stop - first);
      piece.end_of_sequence = hevc && !EndsSequence(file, index, last);
      if (plan.pieces.empty()) {
        if (offset_of(first) < 0)
          Refuse(label + " starts on a picture with a negative composition offset, which an edit cannot state");
        first_offset = offset_of(first);
      } else {
        // Across the join the pictures still have to be presented in the order they are decoded.
        const auto before = static_cast<size_t>(plan.pieces.back().video_first + plan.pieces.back().video_count - 1);
        if (int64_t{offset_of(first)} + video.duration[before] <= offset_of(before))
          Refuse(label + " cannot follow the range before it: its first picture would be presented too early");
      }
      // Where the range's first picture is presented in the cut file.
      const int64_t at = video_ticks + offset_of(first) - first_offset;
      const int64_t length = static_cast<int64_t>(video.decode_time[stop] - video.decode_time[first]);
      plan.ranges.push_back(
          {video.presentation_ns(first),
           Nanoseconds(video.presentation(last) + video.duration[last] - video.timeline_origin, video.timescale)});
      plan.range_at_ns.push_back(Nanoseconds(at, video.timescale));
      if (audio) {
        // The frame that begins nearest the sound of the range's first picture: that picture's time
        // in the source, moved by how far the cut's sound stands from its video so far.
        const int64_t source = video.presentation(first) - video.timeline_origin;
        const size_t begin = NearestBoundary(
            audio->decode_time,
            Nearest(Wide{source - at} * audio->timescale, video.timescale) + audio_ticks + audio->timeline_origin);
        // Then the frames that bring the sound's length nearest the video's after this range.
        const int64_t owed = Nearest(Wide{video_ticks + length} * audio->timescale, video.timescale) - audio_ticks;
        const size_t end = std::max(
            begin, NearestBoundary(audio->decode_time, static_cast<int64_t>(audio->decode_time[begin]) + owed));
        piece.audio_first = static_cast<int64_t>(begin);
        piece.audio_count = static_cast<int64_t>(end - begin);
        audio_ticks += static_cast<int64_t>(audio->decode_time[end] - audio->decode_time[begin]);
      }
      video_ticks += length;
      plan.pieces.push_back(piece);
    }
    plan.duration_ns = Nanoseconds(video_ticks, video.timescale);
    plan.audio_duration_ns = audio ? Nanoseconds(audio_ticks, audio->timescale) : 0;
    plan.whole_groups = whole_groups;
    for (size_t number = 0; number < options.chapters.size(); ++number) {
      const SpliceChapter& chapter = options.chapters[number];
      const std::string label = "Chapter " + std::to_string(number + 1);
      if (chapter.title.size() > kMaximumSpliceChapterTitleBytes)
        Reject(label + " has a title longer than " + std::to_string(kMaximumSpliceChapterTitleBytes) + " bytes");
      const auto holds = [&](size_t range) {
        return chapter.source_ns >= plan.ranges[range].start_ns && chapter.source_ns < plan.ranges[range].end_ns;
      };
      size_t in = 0;
      if (chapter.range) {
        // The chapter's own range: its time may lie in ranges before that one too.
        in = *chapter.range;
        if (in >= plan.ranges.size())
          Reject(
              label + " names range " + std::to_string(in + 1) + ", and the cut has " +
              std::to_string(plan.ranges.size()));
        if (!holds(in))
          Reject(
              label + " (" + Clock(chapter.source_ns) + ") lies outside range " + std::to_string(in + 1) +
              ", which it names");
      } else {
        while (in < plan.ranges.size() && !holds(in))
          ++in;
        if (in == plan.ranges.size())
          Reject(label + " (" + Clock(chapter.source_ns) + ") lies in no range");
      }
      plan.chapters.push_back({plan.range_at_ns[in] + chapter.source_ns - plan.ranges[in].start_ns, chapter.title});
    }
    std::stable_sort(
        plan.chapters.begin(), plan.chapters.end(), [](const auto& a, const auto& b) { return a.at_ns < b.at_ns; });
    const Layout layout = Lay(index, plan);
    plan.bytes = layout.head.size() + layout.media;
    return plan;
  });
}

absl::Status SpliceMp4(
    const std::filesystem::path& source,
    const Mp4Index& index,
    const SplicePlan& plan,
    int output_fd,
    const std::function<bool()>& cancelled,
    const std::function<void(uint64_t)>& written) {
  return Guarded([&]() -> absl::Status {
    const Layout layout = Lay(index, plan);
    if (layout.head.size() + layout.media != plan.bytes)
      Reject("The plan states another size than its cut file has");
    const File file(source);
    if (file.size() != index.file_size)
      throw Failure{absl::AbortedError(file.name() + " changed since its index was read")};
    // The index names places in the file, so the file is written from its start. A pipe has no place.
    if (::lseek(output_fd, 0, SEEK_CUR) > 0)
      Reject("The cut file has to be written from its start");
    const auto stop_if_asked = [&] {
      if (cancelled && cancelled())
        throw Failure{absl::CancelledError("The cut was stopped")};
    };
    uint64_t done = 0;
    const auto put = [&](const char* data, size_t count) {
      Write(output_fd, data, count);
      done += count;
      if (written)
        written(done);
    };
    stop_if_asked();
    put(layout.head.data(), layout.head.size());
    const std::string unit = EndOfSequenceUnit(index);
    std::vector<char> buffer(kCopyBufferBytes);
    for (const Run& run : layout.runs) {
      const Mp4SampleTable& table = run.video ? index.video : *index.audio;
      for (size_t sample = run.first, stop = run.first + run.count; sample < stop;) {
        // Samples that lie one after another in the source are read as one stretch.
        uint64_t begin = table.offset[sample], length = table.size[sample];
        for (++sample; sample < stop && table.offset[sample] == begin + length; ++sample)
          length += table.size[sample];
        while (length > 0) {
          stop_if_asked();
          const auto block = static_cast<size_t>(std::min<uint64_t>(length, buffer.size()));
          file.Read(begin, buffer.data(), block);
          put(buffer.data(), block);
          begin += block;
          length -= block;
        }
      }
      if (run.end_of_sequence)
        put(unit.data(), unit.size());
    }
    return absl::OkStatus();
  });
}
} // namespace hm::media
