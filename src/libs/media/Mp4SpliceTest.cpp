// Cuts files the test makes and holds every cut to its source. Twice: on an MP4 written by hand, whose
// every byte the test knows, where a cut has to hold each sample of its source byte for byte; and on
// files ffmpeg encodes, where this host's ffmpeg can, whose cuts libavformat reads and libavcodec
// decodes: each picture decodes to the picture of the source it was copied from, and packet times
// increase and keep their durations. Both ways the sound follows the video within half a frame, and
// what the splice does not take is refused by name.
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/media/TestMp4.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
}

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace hm::media;
using namespace std::string_literals;
using test::Check;

constexpr int64_t kSecond = 1000000000;
constexpr int64_t kMillisecond = 1000000;

// ---- Bytes and boxes: the test reads and rewrites movie boxes by hand, without the code under test.

std::string ReadFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  Check(in.good(), "Cannot open " + path.string());
  std::ostringstream bytes;
  bytes << in.rdbuf();
  return bytes.str();
}
void WriteFile(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  Check(out.good(), "Cannot write " + path.string());
}
uint64_t Number(const std::string& bytes, size_t at, size_t width) {
  Check(at + width <= bytes.size(), "A fixture is shorter than the test reads");
  uint64_t value = 0;
  for (size_t i = 0; i < width; ++i)
    value = (value << 8) | static_cast<unsigned char>(bytes[at + i]);
  return value;
}
std::string Big(uint64_t value, size_t width) {
  std::string bytes(width, '\0');
  for (size_t i = 0; i < width; ++i)
    bytes[i] = static_cast<char>(value >> (8 * (width - 1 - i)));
  return bytes;
}
void Put(std::string* bytes, size_t at, uint64_t value, size_t width) {
  Check(at + width <= bytes->size(), "A fixture is shorter than the test writes");
  bytes->replace(at, width, Big(value, width));
}

// A box with either a payload or boxes inside it.
struct Node {
  std::string type, payload;
  std::vector<Node> inside;
};
bool HoldsBoxes(const std::string& type) {
  for (const char* parent : {"moov", "trak", "mdia", "minf", "stbl", "edts"})
    if (type == parent)
      return true;
  return false;
}
std::vector<Node> Nodes(const std::string& bytes) {
  std::vector<Node> nodes;
  for (size_t at = 0; at + 8 <= bytes.size();) {
    // A size of one is followed by the size in eight bytes; a size of none runs to the end.
    size_t size = Number(bytes, at, 4), header = 8;
    if (size == 1 && at + 16 <= bytes.size()) {
      size = Number(bytes, at + 8, 8);
      header = 16;
    } else if (size == 0) {
      size = bytes.size() - at;
    }
    Check(size >= header && size <= bytes.size() - at, "A fixture holds a box the test cannot walk");
    Node node{bytes.substr(at + 4, 4), bytes.substr(at + header, size - header), {}};
    if (HoldsBoxes(node.type)) {
      node.inside = Nodes(node.payload);
      node.payload.clear();
    }
    nodes.push_back(std::move(node));
    at += size;
  }
  return nodes;
}
std::string Bytes(const Node& node) {
  std::string body = node.payload;
  for (const Node& child : node.inside)
    body += Bytes(child);
  return Big(body.size() + 8, 4) + node.type + body;
}
std::string Boxed(const std::string& type, const std::string& payload) {
  return Bytes(Node{type, payload, {}});
}
Node* Find(Node& node, const std::string& type) {
  for (Node& child : node.inside)
    if (child.type == type)
      return &child;
  return nullptr;
}
Node& In(Node& node, const std::string& type) {
  Node* found = Find(node, type);
  Check(found != nullptr, "A fixture lacks its " + type + " box");
  return *found;
}

// A file as the bytes before its movie box, the movie box and the bytes after it.
struct Fixture {
  std::string before, after;
  Node movie;
};
Fixture Load(const fs::path& path) {
  const std::string bytes = ReadFile(path);
  for (size_t at = 0; at + 8 <= bytes.size();) {
    uint64_t size = Number(bytes, at, 4);
    if (size == 1)
      size = Number(bytes, at + 8, 8);
    Check(size >= 8 && size <= bytes.size() - at, "A fixture holds a box the test cannot walk");
    if (bytes.substr(at + 4, 4) == "moov")
      return {bytes.substr(0, at), bytes.substr(at + size), Nodes(bytes.substr(at, size)).front()};
    at += size;
  }
  throw std::runtime_error("A fixture has no movie box");
}
void Save(const Fixture& fixture, const fs::path& path) {
  WriteFile(path, fixture.before + Bytes(fixture.movie) + fixture.after);
}
Node& TrackOf(Node& movie, const std::string& handler) {
  for (Node& child : movie.inside)
    if (child.type == "trak" && In(In(child, "mdia"), "hdlr").payload.substr(8, 4) == handler)
      return child;
  throw std::runtime_error("A fixture has no " + handler + " track");
}
Node& Tables(Node& track) {
  return In(In(In(track, "mdia"), "minf"), "stbl");
}
Node& Table(Node& track, const std::string& type) {
  return In(Tables(track), type);
}
// Numbers of four bytes each.
std::string Words(const std::vector<uint64_t>& values) {
  std::string bytes;
  for (const uint64_t value : values)
    bytes += Big(value, 4);
  return bytes;
}
// Moves where every sample is said to lie, for a fixture whose bytes before the media grow or shrink.
void MoveSamples(Node* movie, int64_t by) {
  for (Node& child : movie->inside) {
    if (child.type != "trak")
      continue;
    std::string& offsets = Table(child, "stco").payload;
    for (size_t entry = 0, entries = Number(offsets, 4, 4); entry < entries; ++entry)
      Put(&offsets,
          8 + 4 * entry,
          static_cast<uint64_t>(static_cast<int64_t>(Number(offsets, 8 + 4 * entry, 4)) + by),
          4);
  }
}
// The names of a file's top-level boxes, in order.
std::vector<std::string> TopLevel(const fs::path& path) {
  const std::string bytes = ReadFile(path);
  std::vector<std::string> names;
  for (size_t at = 0; at + 8 <= bytes.size();) {
    uint64_t size = Number(bytes, at, 4);
    if (size == 1)
      size = Number(bytes, at + 8, 8);
    Check(size >= 8 && size <= bytes.size() - at, "A cut file's boxes do not fill it");
    names.push_back(bytes.substr(at + 4, 4));
    at += size;
  }
  return names;
}

// ---- What a player sees of a file: libavformat's packets and libavcodec's pictures.

struct Seen {
  std::vector<uint64_t> pictures; // a hash of each decoded picture, in order
  std::vector<int64_t> video_pts, video_dts, video_duration; // of each video packet, in the track's ticks
  std::vector<int64_t> audio_dts;
  std::vector<std::pair<int64_t, std::string>> chapters; // where each begins in ns, and its title
  unsigned streams = 0;
  int held_back = 0; // how many pictures libavcodec says the stream may hold back to reorder them
};
uint64_t HashOf(const AVFrame* frame) {
  const auto format = static_cast<AVPixelFormat>(frame->format);
  const int size = av_image_get_buffer_size(format, frame->width, frame->height, 1);
  Check(size > 0, "A decoded picture has no size");
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  Check(
      av_image_copy_to_buffer(
          bytes.data(), size, frame->data, frame->linesize, format, frame->width, frame->height, 1) == size,
      "A decoded picture cannot be copied");
  uint64_t hash = 1469598103934665603ull;
  for (const uint8_t byte : bytes)
    hash = (hash ^ byte) * 1099511628211ull;
  return hash;
}
Seen See(const fs::path& path) {
  Seen seen;
  AVFormatContext* format = nullptr;
  Check(avformat_open_input(&format, path.c_str(), nullptr, nullptr) == 0, "libavformat cannot open " + path.string());
  Check(avformat_find_stream_info(format, nullptr) >= 0, "libavformat cannot read " + path.string());
  seen.streams = format->nb_streams;
  int video = -1, audio = -1;
  for (unsigned i = 0; i < format->nb_streams; ++i) {
    const auto type = format->streams[i]->codecpar->codec_type;
    if (type == AVMEDIA_TYPE_VIDEO && video < 0)
      video = static_cast<int>(i);
    if (type == AVMEDIA_TYPE_AUDIO && audio < 0)
      audio = static_cast<int>(i);
  }
  Check(video >= 0, path.string() + " shows no video to libavformat");
  seen.held_back = format->streams[video]->codecpar->video_delay;
  const AVCodec* codec = avcodec_find_decoder(format->streams[video]->codecpar->codec_id);
  Check(codec != nullptr, "libavcodec has no decoder for " + path.string());
  AVCodecContext* decoder = avcodec_alloc_context3(codec);
  Check(decoder && avcodec_parameters_to_context(decoder, format->streams[video]->codecpar) >= 0, "decoder setup");
  decoder->thread_count = 1;
  // A picture that does not decode cleanly is an error here, not something to conceal.
  decoder->err_recognition |= AV_EF_EXPLODE;
  Check(avcodec_open2(decoder, codec, nullptr) == 0, "libavcodec cannot open its decoder");
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  const auto take = [&] {
    for (;;) {
      const int got = avcodec_receive_frame(decoder, frame);
      if (got == AVERROR(EAGAIN) || got == AVERROR_EOF)
        return;
      Check(got == 0, "A picture of " + path.string() + " does not decode");
      seen.pictures.push_back(HashOf(frame));
    }
  };
  while (av_read_frame(format, packet) == 0) {
    if (packet->stream_index == video) {
      seen.video_pts.push_back(packet->pts);
      seen.video_dts.push_back(packet->dts);
      seen.video_duration.push_back(packet->duration);
      Check(avcodec_send_packet(decoder, packet) == 0, "A picture of " + path.string() + " is refused by its decoder");
      take();
    } else if (packet->stream_index == audio) {
      seen.audio_dts.push_back(packet->dts);
    }
    av_packet_unref(packet);
  }
  avcodec_send_packet(decoder, nullptr);
  take();
  for (unsigned i = 0; i < format->nb_chapters; ++i) {
    const AVChapter* chapter = format->chapters[i];
    const AVDictionaryEntry* title = av_dict_get(chapter->metadata, "title", nullptr, 0);
    seen.chapters.emplace_back(
        av_rescale_q(chapter->start, chapter->time_base, AVRational{1, 1000000000}), title ? title->value : "");
  }
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&decoder);
  avformat_close_input(&format);
  return seen;
}

// ---- Fixtures.

// Whether the stream at hand was made by an encoder. Then libavformat and libavcodec are asked about
// it and about its cuts; a stream written by hand they cannot read.
bool encoded = false;

// Twelve seconds of a moving test picture at 30 pictures a second with a tone, no B frames and a key
// picture every ten pictures: written by ffmpeg with its index last, as GStreamer leaves a working file.
void Encode(const fs::path& path, const std::vector<std::string>& video_codec, const char* seconds = "12") {
  std::vector<std::string> arguments = {
      "-f",
      "lavfi",
      "-i",
      std::string("testsrc2=s=160x96:r=30:d=") + seconds,
      "-f",
      "lavfi",
      "-i",
      std::string("sine=frequency=440:sample_rate=48000:d=") + seconds,
      "-map",
      "0:v",
      "-map",
      "1:a"};
  arguments.insert(arguments.end(), video_codec.begin(), video_codec.end());
  arguments.insert(arguments.end(), {"-pix_fmt", "yuv420p", "-c:a", "aac", path.string()});
  test::Ffmpeg(arguments);
}
const std::vector<std::string> kH264 =
    {"-c:v", "libx264", "-preset", "ultrafast", "-bf", "0", "-g", "10", "-keyint_min", "10", "-sc_threshold", "0"};
const std::vector<std::string> kHevc = {
    "-c:v",
    "libx265",
    "-preset",
    "ultrafast",
    "-tag:v",
    "hvc1",
    "-x265-params",
    "bframes=0:keyint=10:min-keyint=10:scenecut=0:log-level=error"};
// Whether this host's ffmpeg makes such a file at all: it needs generated inputs and the encoders.
bool CanEncode(const char* video_encoder) {
  try {
    test::Ffmpeg(
        {"-f",
         "lavfi",
         "-i",
         "testsrc2=s=64x64:r=30:d=0.1",
         "-f",
         "lavfi",
         "-i",
         "sine=sample_rate=48000:d=0.1",
         "-c:v",
         video_encoder,
         "-c:a",
         "aac",
         "-f",
         "null",
         "-"});
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

Mp4Index IndexOf(const fs::path& path) {
  const auto index = ReadMp4Index(path);
  Check(index.ok(), "The index of " + path.string() + ": " + index.status().ToString());
  return *index;
}
// A call that was refused: with this code and this message, the whole of it.
void Refused(const absl::Status& status, absl::StatusCode code, const std::string& message, const std::string& what) {
  Check(
      status.code() == code && status.message() == message,
      what + ": wanted " + std::string(absl::StatusCodeToString(code)) + " \"" + message + "\", got " +
          status.ToString());
}
// A file whose index is not read: `rest` is what the message says after the file's name.
void RefusedRead(const fs::path& path, absl::StatusCode code, const std::string& rest, const std::string& what) {
  Refused(ReadMp4Index(path).status(), code, path.string() + " " + rest, what);
}

struct Cut {
  SplicePlan plan;
  fs::path path;
};
// Plans and writes a cut, and holds the written file to its plan's size.
Cut CutTo(
    const fs::path& source,
    const Mp4Index& index,
    const std::vector<SpliceRange>& ranges,
    const SpliceOptions& options,
    const fs::path& path) {
  const auto plan = PlanMp4Splice(source, index, ranges, options);
  Check(plan.ok(), "The plan for " + path.string() + ": " + plan.status().ToString());
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  Check(fd >= 0, "Cannot create " + path.string());
  uint64_t last = 0;
  bool grew = true;
  const auto status = SpliceMp4(
      source,
      index,
      *plan,
      fd,
      [] { return false; },
      [&](uint64_t done) {
        grew = grew && done > last;
        last = done;
      });
  ::close(fd);
  Check(status.ok(), "The cut " + path.string() + ": " + status.ToString());
  Check(grew && last == plan->bytes, "The bytes told while writing do not grow up to the plan's size");
  Check(fs::file_size(path) == plan->bytes, "The cut file is not the size its plan states");
  return {*plan, path};
}
// The source's samples a plan copies, in the cut's order.
std::vector<size_t> Copied(const SplicePlan& plan) {
  std::vector<size_t> samples;
  for (const auto& piece : plan.pieces)
    for (int64_t i = 0; i < piece.video_count; ++i)
      samples.push_back(static_cast<size_t>(piece.video_first + i));
  return samples;
}
// What a player sees of a file, looked at once.
const Seen& SeenOf(const fs::path& path) {
  static std::map<std::string, Seen> seen;
  const auto found = seen.find(path.string());
  return found != seen.end() ? found->second : seen.emplace(path.string(), See(path)).first->second;
}
// A player's view of a cut: its pictures are the source's, its packet times increase, and each packet
// keeps the duration its sample has in the source: the one libavformat reports for it, and the step
// to the next packet.
void SameToAPlayer(const Cut& cut, const Seen& source, const std::string& what) {
  const Seen seen = See(cut.path);
  const auto copied = Copied(cut.plan);
  Check(seen.pictures.size() == copied.size(), what + ": the cut decodes to another number of pictures than it holds");
  Check(seen.video_pts.size() == copied.size(), what + ": the cut shows another number of packets than it holds");
  for (size_t i = 0; i < copied.size(); ++i) {
    Check(
        seen.pictures[i] == source.pictures[copied[i]],
        what + ": picture " + std::to_string(i) + " of the cut is not picture " + std::to_string(copied[i]) +
            " of the source");
    Check(i == 0 || seen.video_pts[i] > seen.video_pts[i - 1], what + ": packet times do not increase");
    Check(
        seen.video_duration[i] == source.video_duration[copied[i]],
        what + ": packet " + std::to_string(i) + " does not keep its source's duration");
    Check(
        i == 0 || copied[i - 1] + 1 == source.video_dts.size() ||
            seen.video_dts[i] - seen.video_dts[i - 1] ==
                source.video_dts[copied[i - 1] + 1] - source.video_dts[copied[i - 1]],
        what + ": packet " + std::to_string(i) + " does not follow the one before it by that one's duration");
  }
  for (size_t i = 1; i < seen.audio_dts.size(); ++i)
    Check(seen.audio_dts[i] > seen.audio_dts[i - 1], what + ": the sound's packet times do not increase");
}
// The boxes of a cut's index, as the splice writes them: each states its own size in four bytes, and
// the boxes inside a box fill it. (A size of none, which runs to the end, and a wide size are for files
// the splice reads.)
void WellFormed(const std::string& bytes, const std::string& what) {
  size_t at = 0;
  while (at < bytes.size()) {
    Check(bytes.size() - at >= 8, what + ": bytes after a box of the cut's index");
    const size_t size = Number(bytes, at, 4);
    const std::string type = bytes.substr(at + 4, 4);
    Check(size >= 8 && size <= bytes.size() - at, what + ": the cut's " + type + " box does not state its size");
    if (HoldsBoxes(type) || type == "udta")
      WellFormed(bytes.substr(at + 8, size - 8), what);
    at += size;
  }
}

// The sample tables of a cut's track as the splice writes them: the description, the durations, the
// offsets where one is not zero, the sync samples where the source lists them, and where the samples
// lie. Each is of version 0 without flags, but offsets with one below zero, which are of version 1;
// and runs are as long as they can be, in the tables that have runs.
void Tidy(Node& track, bool negative_offsets, const std::string& what) {
  Node& tables = Tables(track);
  std::string types;
  for (const Node& table : tables.inside) {
    types += table.type + " ";
    if (table.type != "stsd")
      Check(
          Number(table.payload, 0, 4) == (table.type == "ctts" && negative_offsets ? 0x01000000u : 0u),
          what + " has a " + table.type + " table of another version or with flags");
  }
  const std::string offsets = Find(tables, "ctts") ? "ctts " : "", sync = Find(tables, "stss") ? "stss " : "";
  Check(types == "stsd stts " + offsets + sync + "stsc stsz co64 ", what + " has other tables: " + types);
  for (const char* type : {"stts", "ctts"}) {
    const Node* table = Find(tables, type);
    if (!table)
      continue;
    const std::string& runs = table->payload;
    const uint64_t count = Number(runs, 4, 4);
    Check(runs.size() == 8 + 8 * count, what + " has a " + type + " table of another size than its runs");
    for (uint64_t run = 0; run < count; ++run) {
      Check(Number(runs, 8 + 8 * run, 4) > 0, what + " has an empty run in its " + type + " table");
      Check(
          run == 0 || Number(runs, 12 + 8 * run, 4) != Number(runs, 4 + 8 * run, 4),
          what + " has two runs of one value in its " + type + " table");
    }
  }
  const std::string& chunks = In(tables, "stsc").payload;
  const uint64_t count = Number(chunks, 4, 4);
  Check(chunks.size() == 8 + 12 * count && count > 0, what + " has a chunk table of another size than its runs");
  for (uint64_t run = 0; run < count; ++run) {
    const size_t at = 8 + 12 * run;
    Check(Number(chunks, at + 8, 4) == 1, what + " names another sample description than its one");
    Check(
        run == 0 ? Number(chunks, at, 4) == 1 : Number(chunks, at, 4) > Number(chunks, at - 12, 4),
        what + " lists its runs of chunks out of order");
    Check(
        run == 0 || Number(chunks, at + 4, 4) != Number(chunks, at - 8, 4),
        what + " has two runs of chunks of one size");
  }
}

// A cut holds what its plan says: every sample is its source's sample byte for byte, with the six
// bytes that close an HEVC range behind the range's last picture and nowhere else; each keeps its
// duration, its composition offset and whether it is a sync sample; and the file is its type box,
// its index and its media, in that order.
void Same(
    const Cut& cut,
    const fs::path& source,
    const Mp4Index& index,
    const std::string& what,
    bool to_a_player = true) {
  const Mp4Index again = IndexOf(cut.path);
  const std::string from = ReadFile(source), to = ReadFile(cut.path);
  const auto offset_of = [](const Mp4SampleTable& table, size_t sample) {
    return table.composition_offset.empty() ? 0 : table.composition_offset[sample];
  };
  size_t picture = 0, frame = 0;
  for (const auto& piece : cut.plan.pieces) {
    for (int64_t i = 0; i < piece.video_count; ++i, ++picture) {
      Check(picture < again.video.samples(), what + ": the cut holds fewer pictures than its plan");
      const auto copied = static_cast<size_t>(piece.video_first + i);
      std::string bytes = from.substr(index.video.offset[copied], index.video.size[copied]);
      // The unit that closes an HEVC range: a length of two, then NAL unit type 36 in layer 0.
      if (piece.end_of_sequence && i + 1 == piece.video_count)
        bytes += std::string(static_cast<size_t>(index.nal_length_size) - 1, '\0') + "\x02\x48\x01"s;
      const std::string which = what + ": picture " + std::to_string(picture) + " of the cut";
      Check(
          to.substr(again.video.offset[picture], again.video.size[picture]) == bytes,
          which + " is not its source's bytes");
      Check(again.video.duration[picture] == index.video.duration[copied], which + " has another duration");
      Check(offset_of(again.video, picture) == offset_of(index.video, copied), which + " has another offset");
      Check(again.video.syncs(picture) == index.video.syncs(copied), which + " is listed otherwise as a sync sample");
    }
    for (int64_t i = 0; i < piece.audio_count; ++i, ++frame) {
      Check(again.audio && frame < again.audio->samples(), what + ": the cut holds fewer sound frames than its plan");
      const auto copied = static_cast<size_t>(piece.audio_first + i);
      Check(
          to.substr(again.audio->offset[frame], again.audio->size[frame]) ==
              from.substr(index.audio->offset[copied], index.audio->size[copied]),
          what + ": sound frame " + std::to_string(frame) + " of the cut is not its source's bytes");
      Check(again.audio->duration[frame] == index.audio->duration[copied], what + ": a sound frame's duration");
    }
  }
  Check(picture == again.video.samples(), what + ": the cut holds more pictures than its plan");
  Check(frame == (again.audio ? again.audio->samples() : 0), what + ": the cut holds more sound frames than its plan");
  Check(TopLevel(cut.path) == std::vector<std::string>({"ftyp", "moov", "mdat"}), what + ": not ftyp, moov, mdat");
  // The boxes a cut takes over as they are, read here without the code under test: each track's handler,
  // its media information but for the sample tables, and in those its sample description; and the three
  // headers, in which only the duration is the cut's own.
  Fixture from_boxes = Load(source), to_boxes = Load(cut.path);
  WellFormed(to.substr(to_boxes.before.size(), to.size() - to_boxes.before.size() - to_boxes.after.size()), what);
  const auto without_duration = [](std::string header, size_t narrow, size_t wide) {
    const bool is_wide = header.at(0) == 1;
    return header.replace(is_wide ? wide : narrow, is_wide ? 8 : 4, "");
  };
  const auto taken_over = [&](Node& track) {
    Node& media = In(track, "mdia");
    std::string bytes = without_duration(In(track, "tkhd").payload, 20, 28) + "|" +
        without_duration(In(media, "mdhd").payload, 16, 24) + "|" + Bytes(In(media, "hdlr")) + "|";
    for (const Node& box : In(media, "minf").inside)
      bytes += box.type == "stbl" ? std::string() : Bytes(box);
    return bytes + "|" + Bytes(Table(track, "stsd"));
  };
  Check(
      without_duration(In(to_boxes.movie, "mvhd").payload, 16, 24) ==
          without_duration(In(from_boxes.movie, "mvhd").payload, 16, 24),
      what + ": the cut's movie header is not its source's");
  // What the cut states anew: each track's length in its own ticks and, rounded up, in the movie's;
  // the movie's, which is the longer track's; and one edit a track, which plays all of it: the video
  // from where its first picture is presented, the sound from its first frame.
  const auto stated = [](const std::string& header, size_t narrow, size_t wide) {
    const bool is_wide = header.at(0) == 1;
    return Number(header, is_wide ? wide : narrow, is_wide ? 8 : 4);
  };
  uint64_t longest = 0;
  bool negative = false;
  for (const size_t copied : Copied(cut.plan))
    negative = negative || offset_of(index.video, copied) < 0;
  for (const char* handler : {"vide", "soun"}) {
    const bool is_video = handler == "vide"s;
    if (!is_video && !again.audio)
      continue;
    Node& track = TrackOf(to_boxes.movie, handler);
    Check(
        taken_over(track) == taken_over(TrackOf(from_boxes.movie, handler)),
        what + ": the cut's " + handler + " track does not take over its source's boxes");
    const Mp4SampleTable& table = is_video ? again.video : *again.audio;
    const uint64_t ticks = table.decode_time.back();
    const uint64_t in_movie = (ticks * index.movie_timescale + table.timescale - 1) / table.timescale;
    longest = std::max(longest, in_movie);
    Check(stated(In(In(track, "mdia"), "mdhd").payload, 16, 24) == ticks, what + ": a track's length in its ticks");
    Check(stated(In(track, "tkhd").payload, 20, 28) == in_movie, what + ": a track's length in the movie's ticks");
    const auto first = static_cast<size_t>(cut.plan.pieces.front().video_first);
    const auto begins = static_cast<uint64_t>(is_video ? offset_of(index.video, first) : 0);
    Check(
        In(In(track, "edts"), "elst").payload ==
            (in_movie <= 0xffffffff ? Words({0, 1, in_movie, begins, 0x10000})
                                    : Words({0x01000000, 1}) + Big(in_movie, 8) + Big(begins, 8) + Words({0x10000})),
        what + ": the cut's " + handler + " track does not have its one edit");
    Tidy(track, is_video && negative, what + ": the cut's " + handler + " track");
  }
  Check(stated(In(to_boxes.movie, "mvhd").payload, 16, 24) == longest, what + ": the movie's length");
  if (encoded && to_a_player)
    SameToAPlayer(cut, SeenOf(source), what);
}
// The types of the NAL units of a video sample, each behind its length.
std::vector<int> UnitTypes(const fs::path& path, const Mp4Index& index, size_t sample) {
  const std::string bytes = ReadFile(path).substr(index.video.offset[sample], index.video.size[sample]);
  const auto prefix = static_cast<size_t>(index.nal_length_size);
  std::vector<int> types;
  for (size_t at = 0; at + prefix < bytes.size();) {
    const auto first = static_cast<unsigned char>(bytes[at + prefix]);
    types.push_back(index.codec == Mp4Index::Codec::kHevc ? (first >> 1) & 0x3f : first & 0x1f);
    at += prefix + Number(bytes, at, prefix);
  }
  return types;
}
// The chapters of a file as its Nero list states them: where each begins in ns, and its title.
std::vector<std::pair<int64_t, std::string>> ChaptersOf(const fs::path& path) {
  Fixture fixture = Load(path);
  std::vector<std::pair<int64_t, std::string>> chapters;
  const Node* user = Find(fixture.movie, "udta");
  if (!user)
    return chapters;
  const std::string& list = user->payload;
  Check(
      list.substr(4, 4) == "chpl" && Number(list, 8, 4) == 0x01000000 && Number(list, 12, 4) == 0,
      "A chapter list's head");
  size_t at = 17;
  for (uint64_t left = Number(list, 16, 1); left > 0; --left) {
    const size_t length = Number(list, at + 8, 1);
    chapters.emplace_back(static_cast<int64_t>(Number(list, at, 8)) * 100, list.substr(at + 9, length));
    at += 9 + length;
  }
  Check(at == list.size() && Number(list, 0, 4) == list.size(), "A chapter list's length");
  return chapters;
}

// A header in its wide layout, version 1, from its narrow one: the creation and modification times and
// the duration take eight bytes each. A movie header and a media header are laid out alike; a track
// header has the track's number before its duration.
std::string WideTimes(const std::string& narrow) {
  return "\x01"s + narrow.substr(1, 3) + Big(0, 8) + Big(0, 8);
}
std::string WideMedia(const std::string& header) {
  return WideTimes(header) + header.substr(12, 4) + Big(Number(header, 16, 4), 8) + header.substr(20);
}
std::string WideTrack(const std::string& header) {
  return WideTimes(header) + header.substr(12, 8) + Big(Number(header, 20, 4), 8) + header.substr(24);
}

// A copy of a file with its movie box changed by hand.
using Edit = std::function<void(Fixture&)>;
fs::path Variant(const fs::path& directory, const fs::path& from, const std::string& name, const Edit& edit) {
  Fixture fixture = Load(from);
  edit(fixture);
  const fs::path path = directory / (name + ".mp4");
  Save(fixture, path);
  return path;
}
// A table of (count, value) runs with one run a value, as stts and ctts are.
std::string Runs(uint32_t version, const std::vector<uint32_t>& values) {
  std::string bytes = Words({uint64_t{version} << 24, values.size()});
  for (const uint32_t value : values)
    bytes += Words({1, value});
  return bytes;
}
// The place of a box inside a video track's one sample entry, as (offset, size) in the stsd payload.
std::pair<size_t, size_t> InEntry(const std::string& stsd, const std::string& type) {
  for (size_t at = 8 + 8 + 78; at + 8 <= stsd.size();) {
    const size_t size = Number(stsd, at, 4);
    if (stsd.substr(at + 4, 4) == type)
      return {at, size};
    at += size;
  }
  throw std::runtime_error("A fixture's sample entry has no " + type + " box");
}
// Puts another payload into such a box and restates the entry's size.
void SetInEntry(std::string* stsd, const std::string& type, const std::string& payload) {
  const auto [at, size] = InEntry(*stsd, type);
  stsd->replace(at, size, Boxed(type, payload));
  Put(stsd, 8, stsd->size() - 8, 4);
}
void DropTrack(Fixture& fixture, const std::string& handler) {
  auto& boxes = fixture.movie.inside;
  boxes.erase(std::find_if(boxes.begin(), boxes.end(), [&](Node& box) {
    return box.type == "trak" && In(In(box, "mdia"), "hdlr").payload.substr(8, 4) == handler;
  }));
}

// ---- The cases. Each takes a stream of 360 pictures with a key picture every ten, as a working file
// with its index last and as its published copy with the index first.

// Forty-one ranges of a published H.264 file: forty joins.
void FortyJoins(const fs::path& directory, const fs::path& source) {
  const Mp4Index index = IndexOf(source);
  Check(index.codec == Mp4Index::Codec::kH264 && index.width == 160 && index.height == 96, "codec and size");
  Check(index.nal_length_size == 4 && !index.codec_configuration.empty(), "the configuration record");
  Check(index.video.samples() == 360 && index.video.timescale == 15360, "the video's sample count and time scale");
  Check(index.audio && index.audio->timescale == 48000 && index.audio->every_sample_syncs, "the sound's table");
  Check(index.video.sync.size() == 36 && index.video.syncs(10) && !index.video.syncs(11), "the sync samples");
  Check(index.video.composition_offset.empty() && index.video.timeline_origin == 0, "offsets of a stream without");
  // The sound begins with one frame of priming, which its edit passes over.
  Check(index.audio->timeline_origin == 1024, "the sound's edit");
  Check(index.other_tracks == 0 && index.file_size == fs::file_size(source), "tracks and size");
  Check(index.video.presentation_ns(30) == kSecond, "a sample's place on the timeline");

  std::vector<SpliceRange> ranges;
  SpliceOptions options;
  for (int i = 0; i < 41; ++i) {
    // Starts that fall on every place between two key pictures, and lengths that differ.
    const int64_t start = i * 283 * kMillisecond + 5 * kMillisecond;
    ranges.push_back({start, start + (150 + 7 * (i % 9)) * kMillisecond});
    options.chapters.push_back({start, "Range " + std::to_string(i + 1)});
  }
  const Cut cut = CutTo(source, index, ranges, options, directory / "forty.mp4");
  Same(cut, source, index, "Forty joins");
  const SplicePlan& plan = cut.plan;
  Check(plan.ranges.size() == 41 && plan.range_at_ns.size() == 41 && plan.pieces.size() == 41, "one piece a range");

  const Mp4SampleTable& video = index.video;
  const Mp4SampleTable& audio = *index.audio;
  const double half_frame = 512.0 / 48000;
  int64_t video_ticks = 0, audio_ticks = 0;
  for (size_t i = 0; i < 41; ++i) {
    const auto& piece = plan.pieces[i];
    const auto first = static_cast<size_t>(piece.video_first), count = static_cast<size_t>(piece.video_count);
    // Back to the key picture at or before the start; on to the last picture that begins before the end.
    Check(video.syncs(first) && first % 10 == 0, "a range starts on a key picture");
    Check(
        video.presentation_ns(first) <= ranges[i].start_ns &&
            ranges[i].start_ns - video.presentation_ns(first) < kSecond / 3,
        "a range starts on the key picture at or before its start");
    Check(
        video.presentation_ns(first + count - 1) < ranges[i].end_ns &&
            (first + count == video.samples() || video.presentation_ns(first + count) >= ranges[i].end_ns),
        "a range ends with the last picture that begins before its end");
    Check(plan.ranges[i].start_ns == video.presentation_ns(first), "the planned range's start");
    Check(plan.ranges[i].end_ns == video.presentation_ns(first + count), "the planned range's end");
    Check(plan.range_at_ns[i] == video_ticks * kSecond / video.timescale, "where a range lands");
    Check(!piece.end_of_sequence, "an H.264 range takes no end of sequence");
    // The sound under a range: its first frame is the one nearest the range's first picture, moved by
    // how far the cut's sound stands from its video, and its length follows the video's.
    const double video_at = static_cast<double>(video_ticks) / video.timescale;
    const double audio_at = static_cast<double>(audio_ticks) / audio.timescale;
    const double picture = static_cast<double>(video.presentation(first) - video.timeline_origin) / video.timescale;
    const double frame =
        static_cast<double>(
            static_cast<int64_t>(audio.decode_time[static_cast<size_t>(piece.audio_first)]) - audio.timeline_origin) /
        audio.timescale;
    Check(
        std::fabs((audio_at - video_at) - (frame - picture)) <= half_frame + 1e-9,
        "the sound of range " + std::to_string(i + 1) + " is placed more than half a frame from its picture");
    video_ticks += static_cast<int64_t>(video.decode_time[first + count] - video.decode_time[first]);
    audio_ticks += piece.audio_count * 1024;
    Check(
        std::fabs(
            static_cast<double>(audio_ticks) / audio.timescale - static_cast<double>(video_ticks) / video.timescale) <=
            half_frame + 1e-9,
        "after range " + std::to_string(i + 1) + " the sound's length is more than half a frame from the video's");
  }
  Check(plan.duration_ns == video_ticks * kSecond / video.timescale, "the plan's length");
  Check(plan.audio_duration_ns == audio_ticks * kSecond / audio.timescale, "the plan's sound length");

  // The cut file read back: one edit a track, the tables of what was copied, and the chapters.
  const Mp4Index again = IndexOf(cut.path);
  Check(again.video.samples() == Copied(plan).size(), "the cut's picture count");
  Check(static_cast<int64_t>(again.video.decode_time.back()) == video_ticks, "the cut's video length");
  Check(again.audio && static_cast<int64_t>(again.audio->decode_time.back()) == audio_ticks, "the cut's sound length");
  Check(again.video.timeline_origin == 0 && again.audio->timeline_origin == 0, "the cut's edits");
  Check(again.video.sample_description == video.sample_description, "the video's sample description, byte for byte");
  Check(again.audio->sample_description == audio.sample_description, "the sound's sample description, byte for byte");
  Check(again.codec_configuration == index.codec_configuration && again.width == 160, "the configuration record");
  Check(again.file_type == index.file_type && again.movie_timescale == index.movie_timescale, "the file's type box");
  size_t keys = 0;
  for (const auto& piece : plan.pieces)
    keys += static_cast<size_t>(piece.video_count + 9) / 10;
  Check(again.video.sync.size() == keys && again.video.syncs(0), "the cut lists the key pictures it copied");
  const auto chapters = ChaptersOf(cut.path);
  Check(chapters.size() == 41 && plan.chapters.size() == 41, "the cut's chapters");
  for (size_t i = 0; i < 41; ++i) {
    // A chapter lands where the picture at its time lands: the range's place and the lead-in before it.
    const int64_t at = plan.range_at_ns[i] + ranges[i].start_ns - plan.ranges[i].start_ns;
    Check(
        plan.chapters[i].at_ns == at && plan.chapters[i].title == "Range " + std::to_string(i + 1),
        "a planned chapter");
    Check(chapters[i].second == plan.chapters[i].title && chapters[i].first == at / 100 * 100, "a chapter as written");
  }
  if (encoded) {
    const Seen shown = See(cut.path);
    Check(shown.streams == 2 && shown.chapters.size() == 41, "the cut's streams and chapters, to a player");
    for (size_t i = 0; i < 41; ++i)
      Check(
          shown.chapters[i].second == chapters[i].second &&
              std::llabs(shown.chapters[i].first - chapters[i].first) < 100,
          "a chapter as a player reads it");
  }
}

// The same cut from the working file, whose index stands last, and from its published copy.
void IndexLast(const fs::path& directory, const fs::path& working, const fs::path& published) {
  Check(TopLevel(working).back() == "moov" && TopLevel(published)[1] == "moov", "where the fixtures' indexes stand");
  const std::vector<SpliceRange> ranges = {{2 * kSecond, 3 * kSecond}, {500 * kMillisecond, 900 * kMillisecond}};
  const Mp4Index last_index = IndexOf(working), first_index = IndexOf(published);
  const Cut last = CutTo(working, last_index, ranges, {}, directory / "index-last.mp4");
  const Cut first = CutTo(published, first_index, ranges, {}, directory / "index-first.mp4");
  Same(last, working, last_index, "A file with its index last");
  Same(first, published, first_index, "A file with its index first");
  Check(Copied(last.plan) == Copied(first.plan), "the two layouts of one stream are cut alike");
  // Ranges are cut in the order they are asked for, here the later one first.
  Check(last.plan.pieces[0].video_first == 60 && last.plan.pieces[1].video_first == 10, "the order of the ranges");
  Check(last.plan.range_at_ns[0] == 0 && last.plan.range_at_ns[1] == kSecond, "where ranges asked out of order land");
}

// Where a range begins and ends, to the nanosecond, on a stream whose pictures begin at whole ticks.
void Edges(const fs::path& published, const Mp4Index& index) {
  const auto piece = [&](int64_t start, int64_t end) {
    const auto plan = PlanMp4Splice(published, index, {{start, end}}, {});
    Check(plan.ok(), "An edge plan: " + plan.status().ToString());
    return plan->pieces.front();
  };
  // Picture 30 begins at one second and is a key picture; picture 60 begins at two.
  Check(
      piece(kSecond, 2 * kSecond).video_first == 30 && piece(kSecond, 2 * kSecond).video_count == 30, "whole seconds");
  Check(piece(kSecond - 1, 2 * kSecond).video_first == 20, "a start a nanosecond before a key picture goes back");
  Check(piece(kSecond + 1, 2 * kSecond).video_first == 30, "a start inside a key picture stays on it");
  Check(piece(kSecond, 2 * kSecond + 1).video_count == 31, "an end a nanosecond into a picture holds it");
  Check(piece(kSecond, 2 * kSecond - 1).video_count == 30, "an end inside the last picture");
  // The source's last picture begins 33 ms before its end. A range that begins in it holds it, from
  // the key picture before; a range that runs past the end is cut at the end.
  const auto tail = piece(12 * kSecond - 1, 20 * kSecond);
  Check(tail.video_first == 350 && tail.video_count == 10, "a range that begins in the last picture");
  const auto status = PlanMp4Splice(published, index, {{12 * kSecond, 13 * kSecond}}, {}).status();
  Refused(
      status,
      absl::StatusCode::kInvalidArgument,
      "Range 1 (00:00:12.000 to 00:00:13.000) holds no picture: the video runs from 00:00:00.000 to 00:00:12.000",
      "after the end");
  // Times of an hour and more, and of a hundred hours, as the refusal writes them.
  Refused(
      PlanMp4Splice(published, index, {{3723004 * kMillisecond, 7384005 * kMillisecond}}, {}).status(),
      absl::StatusCode::kInvalidArgument,
      "Range 1 (01:02:03.004 to 02:03:04.005) holds no picture: the video runs from 00:00:00.000 to 00:00:12.000",
      "hours and minutes");
  Refused(
      PlanMp4Splice(published, index, {{360000 * kSecond, 360001 * kSecond}}, {}).status(),
      absl::StatusCode::kInvalidArgument,
      "Range 1 (100:00:00.000 to 100:00:01.000) holds no picture: the video runs from 00:00:00.000 to 00:00:12.000",
      "a hundred hours");
}

// A write that a signal interrupts is taken up where it stopped. The cut goes into a pipe that is full,
// so the write waits; a timer interrupts it every few milliseconds, and the pipe's reader starts once
// the timer has done so twenty times. What comes through the pipe is the cut, byte for byte.
volatile sig_atomic_t interruptions = 0;
int reader_may_start = -1;
void Interrupt(int) {
  if (++interruptions == 20) {
    const char go = 1;
    if (::write(reader_may_start, &go, 1) != 1)
      ::_exit(86);
  }
}
void Interrupted(const fs::path& source, const Mp4Index& index, const SplicePlan& plan, const std::string& cut) {
  int ends[2], start[2];
  Check(::pipe(ends) == 0 && ::pipe(start) == 0, "pipes");
  // Fill the pipe to the last byte it takes.
  Check(::fcntl(ends[1], F_SETFL, O_NONBLOCK) == 0, "A pipe that does not wait");
  const std::string filling(4096, 'f');
  size_t filled = 0;
  for (;;) {
    const auto put = ::write(ends[1], filling.data(), filling.size());
    if (put < 0)
      break;
    filled += static_cast<size_t>(put);
  }
  Check(errno == EAGAIN && filled > 0, "The pipe did not fill");
  Check(::fcntl(ends[1], F_SETFL, 0) == 0, "A pipe that waits");
  // The reader does not take the timer's signal: it is this thread's write that is to be interrupted.
  sigset_t timer, before;
  sigemptyset(&timer);
  sigaddset(&timer, SIGALRM);
  Check(::pthread_sigmask(SIG_BLOCK, &timer, &before) == 0, "Cannot hold the timer's signal");
  std::string received;
  std::thread reader([&] {
    char go = 0;
    if (::read(start[0], &go, 1) != 1)
      return;
    char block[65536];
    for (;;) {
      const auto got = ::read(ends[0], block, sizeof(block));
      if (got <= 0)
        break;
      received.append(block, static_cast<size_t>(got));
    }
  });
  interruptions = 0;
  reader_may_start = start[1];
  struct sigaction action {};
  action.sa_handler = Interrupt; // without SA_RESTART: the write returns
  sigemptyset(&action.sa_mask);
  Check(::sigaction(SIGALRM, &action, nullptr) == 0, "Cannot handle the timer's signal");
  const struct itimerval every {
    {0, 5000}, {
      0, 5000
    }
  };
  Check(::setitimer(ITIMER_REAL, &every, nullptr) == 0, "Cannot start the timer");
  Check(::pthread_sigmask(SIG_SETMASK, &before, nullptr) == 0, "Cannot let the timer's signal in");
  const auto status = SpliceMp4(source, index, plan, ends[1], {});
  const struct itimerval none {};
  ::setitimer(ITIMER_REAL, &none, nullptr);
  ::signal(SIGALRM, SIG_IGN);
  ::close(ends[1]);
  // A write that failed left the reader waiting for its start.
  const char go = 1;
  Check(::write(start[1], &go, 1) == 1, "Cannot start the reader");
  reader.join();
  for (const int fd : {ends[0], start[0], start[1]})
    ::close(fd);
  Check(status.ok(), "A cut whose writes are interrupted: " + status.ToString());
  Check(interruptions >= 20, "The timer did not interrupt the write");
  Check(received.size() == filled + cut.size() && received.substr(filled) == cut, "An interrupted cut is another cut");
}

// What a plan and a write refuse of their own arguments.
void Arguments(const fs::path& directory, const fs::path& published) {
  const Mp4Index index = IndexOf(published);
  const auto invalid = absl::StatusCode::kInvalidArgument;
  const auto plan_of = [&](const std::vector<SpliceRange>& ranges, const SpliceOptions& options = {}) {
    return PlanMp4Splice(published, index, ranges, options);
  };
  Edges(published, index);
  Refused(plan_of({}).status(), invalid, "There is no range to cut", "No range");
  Refused(
      plan_of({{kSecond, kSecond}}).status(),
      invalid,
      "Range 1 (00:00:01.000 to 00:00:01.000) is empty or reversed",
      "Empty");
  Refused(
      plan_of({{0, kSecond}, {2 * kSecond, kSecond}}).status(),
      invalid,
      "Range 2 (00:00:02.000 to 00:00:01.000) is empty or reversed",
      "Reversed");
  Refused(plan_of({{-1, kSecond}}).status(), invalid, "Range 1 begins before the source's start", "A negative start");

  // Chapters land where their pictures land, are refused outside every range, and come out in the cut's order.
  SpliceOptions options;
  options.chapters = {{1500 * kMillisecond, "second"}, {5500 * kMillisecond, "first"}};
  const auto ordered = plan_of({{5 * kSecond, 6 * kSecond}, {kSecond, 2 * kSecond}}, options);
  Check(ordered.ok(), ordered.status().ToString());
  Check(
      ordered->chapters.size() == 2 && ordered->chapters[0].title == "first" &&
          ordered->chapters[0].at_ns == 500 * kMillisecond && ordered->chapters[1].title == "second" &&
          ordered->chapters[1].at_ns == 1500 * kMillisecond,
      "chapters in the cut's order");
  options.chapters = {{2 * kSecond, "at the end"}};
  Refused(
      plan_of({{kSecond, 2 * kSecond}}, options).status(),
      invalid,
      "Chapter 1 (00:00:02.000) lies in no range",
      "A chapter at a range's end");
  options.chapters = {{kSecond - 1, "before the start"}};
  Refused(
      plan_of({{kSecond, 2 * kSecond}}, options).status(),
      invalid,
      "Chapter 1 (00:00:00.999) lies in no range",
      "A chapter before a range");
  options.chapters = {{kSecond, "at the start"}, {2 * kSecond - 1, "in the last picture"}};
  Check(plan_of({{kSecond, 2 * kSecond}}, options).ok(), "Chapters at a range's two ends");
  // A chapter that two ranges hold goes into the first of them.
  options.chapters = {{1500 * kMillisecond, "twice"}};
  const auto doubled = plan_of({{kSecond, 2 * kSecond}, {kSecond, 2 * kSecond}}, options);
  Check(doubled.ok() && doubled->chapters[0].at_ns == 500 * kMillisecond, "A chapter in two ranges");
  // Unless it names its range. Then it stands in that one, whichever range before it holds its time
  // too: ranges that overlap, a range asked for twice, ranges that touch inside a picture, and a range
  // whose lead-in reaches back over the start of the range asked for after it.
  using Placed = std::vector<std::pair<int64_t, std::string>>;
  const auto placed = [&](const std::vector<SpliceRange>& ranges, const std::vector<SpliceChapter>& chapters) {
    SpliceOptions with;
    with.chapters = chapters;
    const auto plan = plan_of(ranges, with);
    Check(plan.ok(), "A plan whose chapters name their ranges: " + plan.status().ToString());
    Placed where;
    for (const auto& chapter : plan->chapters)
      where.emplace_back(chapter.at_ns, chapter.title);
    return where;
  };
  const std::vector<SpliceRange> overlapping = {{kSecond, 3 * kSecond}, {2 * kSecond, 4 * kSecond}};
  Check(
      placed(overlapping, {{kSecond, "one", 0}, {2 * kSecond, "two", 1}}) == Placed{{0, "one"}, {2 * kSecond, "two"}},
      "The chapters of ranges that overlap");
  Check(
      placed({{kSecond, 2 * kSecond}, {kSecond, 2 * kSecond}}, {{kSecond, "one", 0}, {kSecond, "two", 1}}) ==
          Placed{{0, "one"}, {kSecond, "two"}},
      "The chapters of a range asked for twice");
  // The first range ends with picture 60, which begins at two seconds and is on the screen at 2.010 s;
  // the second begins on that picture, a key picture, 10 ms before its start.
  Check(
      placed(
          {{kSecond, 2010 * kMillisecond}, {2010 * kMillisecond, 3 * kSecond}},
          {{kSecond, "one", 0}, {2010 * kMillisecond, "two", 1}}) == Placed{{0, "one"}, {1043333333, "two"}},
      "The chapters of ranges that touch inside a picture");
  // Both ranges begin on the key picture at two seconds: the first holds the second's start in its lead-in.
  const std::vector<SpliceRange> backwards = {{2300 * kMillisecond, 3 * kSecond},
                                              {2100 * kMillisecond, 2200 * kMillisecond}};
  Check(
      placed(backwards, {{2300 * kMillisecond, "first", 0}, {2100 * kMillisecond, "second", 1}}) ==
          Placed{{300 * kMillisecond, "first"}, {1100 * kMillisecond, "second"}},
      "The chapters of ranges asked for against the source's order");
  Check(
      placed(backwards, {{2100 * kMillisecond, "second", 1}, {2300 * kMillisecond, "first", 0}}) ==
          Placed{{300 * kMillisecond, "first"}, {1100 * kMillisecond, "second"}},
      "Chapters that name their ranges, in the cut's order");
  Check(
      placed(backwards, {{2100 * kMillisecond, "anywhere"}}) == Placed{{100 * kMillisecond, "anywhere"}},
      "A chapter that names no range, in the first that holds it");
  // In its range a chapter may stand from the range's first picture to its last, the lead-in included.
  Check(
      placed(overlapping, {{2 * kSecond, "at the start", 1}, {4 * kSecond - 1, "in the last picture", 1}}) ==
          Placed{{2 * kSecond, "at the start"}, {4 * kSecond - 1, "in the last picture"}},
      "Chapters at the two ends of the range they name");
  Check(
      placed(backwards, {{2 * kSecond, "in the lead-in", 1}}) == Placed{{kSecond, "in the lead-in"}},
      "A chapter in the lead-in of the range it names");
  options.chapters = {{2 * kSecond, "fine", 1}, {2 * kSecond, "of a range that is not there", 2}};
  Refused(
      plan_of(overlapping, options).status(),
      invalid,
      "Chapter 2 names range 3, and the cut has 2",
      "A chapter of a range the cut does not have");
  options.chapters = {{1500 * kMillisecond, "in the range before"}, {1500 * kMillisecond, "in the range before", 1}};
  Refused(
      plan_of(overlapping, options).status(),
      invalid,
      "Chapter 2 (00:00:01.500) lies outside range 2, which it names",
      "A chapter before the range it names");
  options.chapters = {{3 * kSecond, "past the end", 0}};
  Refused(
      plan_of(overlapping, options).status(),
      invalid,
      "Chapter 1 (00:00:03.000) lies outside range 1, which it names",
      "A chapter at the end of the range it names");
  // As written: the chapter list of a cut whose ranges overlap.
  SpliceOptions titled;
  titled.chapters = {{kSecond, "one", 0}, {2 * kSecond, "two", 1}};
  const Cut twice = CutTo(published, index, overlapping, titled, directory / "overlapping.mp4");
  Check(
      ChaptersOf(twice.path) == Placed{{0, "one"}, {2 * kSecond, "two"}},
      "The chapters of ranges that overlap, as the cut states them");
  options.chapters.assign(kMaximumSpliceChapters, {kSecond, "one"});
  Check(plan_of({{kSecond, 2 * kSecond}}, options).ok(), "As many chapters as a list holds");
  options.chapters.push_back({kSecond, "one too many"});
  Refused(
      plan_of({{kSecond, 2 * kSecond}}, options).status(),
      invalid,
      "A cut file's chapter list holds 255 chapters at most",
      "One chapter too many");
  options.chapters = {{kSecond, std::string(kMaximumSpliceChapterTitleBytes, 'x')}};
  Check(plan_of({{kSecond, 2 * kSecond}}, options).ok(), "As long a title as a list holds");
  options.chapters = {{kSecond, "fine"}, {kSecond, std::string(kMaximumSpliceChapterTitleBytes + 1, 'x')}};
  Refused(
      plan_of({{kSecond, 2 * kSecond}}, options).status(),
      invalid,
      "Chapter 2 has a title longer than 255 bytes",
      "A long title");

  // An index or a plan that is not what the library made is refused, not followed.
  const auto good = plan_of({{kSecond, 2 * kSecond}});
  Check(good.ok(), good.status().ToString());
  const auto with_index = [&](const std::function<void(Mp4Index&)>& change) {
    Mp4Index changed = index;
    change(changed);
    return PlanMp4Splice(published, changed, {{kSecond, 2 * kSecond}}, {}).status();
  };
  const char* not_read = "The index is not one that was read from a file";
  Refused(with_index([](Mp4Index& i) { i.video.duration.pop_back(); }), invalid, not_read, "A short duration table");
  Refused(with_index([](Mp4Index& i) { i.video.offset.pop_back(); }), invalid, not_read, "A short offset table");
  Refused(with_index([](Mp4Index& i) { i.video.decode_time.pop_back(); }), invalid, not_read, "A short time table");
  Refused(with_index([](Mp4Index& i) { i.video.composition_offset.push_back(0); }), invalid, not_read, "Stray offsets");
  Refused(with_index([](Mp4Index& i) { i.video.sync.push_back(360); }), invalid, not_read, "A sync sample outside");
  Refused(with_index([](Mp4Index& i) { i.video.timescale = 0; }), invalid, not_read, "No time scale");
  Refused(with_index([](Mp4Index& i) { i.audio->size.pop_back(); }), invalid, not_read, "A short sound table");
  for (const int length : {0, 3, 5})
    Refused(
        with_index([&](Mp4Index& i) { i.nal_length_size = length; }), invalid, not_read, "A NAL length that is none");
  // Lengths of one and of two bytes are lengths: with them the plan goes on to the samples, which here are
  // not written that way.
  for (const int length : {1, 2})
    Refused(
        with_index([&](Mp4Index& i) { i.nal_length_size = length; }),
        absl::StatusCode::kDataLoss,
        published.string() + " has a video sample that is not a sequence of NAL units",
        "A NAL length the samples do not have");
  const auto emptied = [](Mp4Index& i) {
    i.video.offset.clear();
    i.video.size.clear();
    i.video.duration.clear();
    i.video.sync.clear();
    i.video.decode_time.assign(1, 0);
  };
  Refused(with_index(emptied), invalid, not_read, "No pictures");
  const char* no_headers = "The index does not hold the headers of the file it was read from";
  Refused(with_index([](Mp4Index& i) { i.video.track_header.clear(); }), invalid, no_headers, "No track header");
  Refused(
      with_index([](Mp4Index& i) { i.video.media_header.resize(19); }), invalid, no_headers, "A short media header");
  Refused(with_index([](Mp4Index& i) { i.movie_header.resize(19); }), invalid, no_headers, "A short movie header");
  Check(with_index([](Mp4Index& i) { i.movie_header.resize(20); }).ok(), "A movie header that just holds its duration");

  const fs::path scratch = directory / "refused-write.mp4";
  const auto write_of =
      [&](const Mp4Index& of, const SplicePlan& plan, const std::function<bool()>& cancelled, int flags) {
        fs::remove(scratch);
        WriteFile(scratch, "");
        const int fd = ::open(scratch.c_str(), flags | O_CLOEXEC);
        Check(fd >= 0, "Cannot open the scratch output");
        const auto status = SpliceMp4(published, of, plan, fd, cancelled);
        ::close(fd);
        return status;
      };
  const auto write = [&](const SplicePlan& plan, const std::function<bool()>& cancelled, int flags = O_WRONLY) {
    return write_of(index, plan, cancelled, flags);
  };
  const auto with_plan = [&](const std::function<void(SplicePlan&)>& change) {
    SplicePlan changed = *good;
    change(changed);
    return write(changed, {});
  };
  Check(write(*good, {}).ok() && fs::file_size(scratch) == good->bytes, "A write without a way to stop it");
  const fs::path scratch_copy = directory / "good-write.mp4";
  fs::copy_file(scratch, scratch_copy);
  // The good plan holds pictures 30 to 59 and the sound under them. Each thing wrong with a plan has
  // its name, and a plan that names what the index holds, but another file, is told by its size.
  const SplicePlan::Piece& piece = good->pieces[0];
  Check(piece.video_first == 30 && piece.video_count == 30 && piece.audio_count > 1, "The good plan");
  const int64_t frames = static_cast<int64_t>(index.audio->samples());
  const char* no_range = "The plan holds no range";
  const char* no_pictures = "The plan names pictures the index does not hold";
  const char* no_frames = "The plan names sound frames the index does not hold";
  const char* other_size = "The plan states another size than its cut file has";
  Refused(with_plan([](SplicePlan& p) { p.pieces.clear(); }), invalid, no_range, "No pieces");
  Refused(
      with_plan([](SplicePlan& p) { p.pieces[0].video_count = 0; }), invalid, no_pictures, "No pictures in a piece");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].video_count = -1; }), invalid, no_pictures, "Fewer than none");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].video_first = -1; }), invalid, no_pictures, "A piece before 0");
  Refused(
      with_plan([](SplicePlan& p) { p.pieces[0].video_first = 331; }), invalid, no_pictures, "A piece past the end");
  Refused(
      with_plan([](SplicePlan& p) { p.pieces[0].video_first = 330; }), invalid, other_size, "A piece up to the end");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].audio_first = -1; }), invalid, no_frames, "Sound before the start");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].audio_count = -1; }), invalid, no_frames, "A negative sound count");
  Refused(
      with_plan([&](SplicePlan& p) { p.pieces[0].audio_first = frames - p.pieces[0].audio_count + 1; }),
      invalid,
      no_frames,
      "Sound past the end");
  Refused(
      with_plan([&](SplicePlan& p) { p.pieces[0].audio_first = frames - p.pieces[0].audio_count; }),
      invalid,
      other_size,
      "Sound up to the end");
  // A piece without sound names no frame, wherever it says the sound would begin: up to the sound's end.
  Refused(
      with_plan([&](SplicePlan& p) {
        p.pieces[0].audio_first = frames + 1;
        p.pieces[0].audio_count = 0;
      }),
      invalid,
      no_frames,
      "No sound, past the end");
  Refused(
      with_plan([&](SplicePlan& p) {
        p.pieces[0].audio_first = frames;
        p.pieces[0].audio_count = 0;
      }),
      invalid,
      other_size,
      "No sound, at the end");
  Refused(
      with_plan([](SplicePlan& p) { p.pieces[0].end_of_sequence = true; }),
      invalid,
      "The plan closes a range of a stream that is not HEVC",
      "An H.264 end of sequence");
  Refused(
      with_plan([](SplicePlan& p) { p.chapters.assign(256, {0, "x"}); }),
      invalid,
      "The plan holds more chapters than a chapter list takes",
      "Too many planned chapters");
  Refused(with_plan([](SplicePlan& p) { p.chapters.assign(255, {0, "x"}); }), invalid, other_size, "255 chapters");
  Refused(
      with_plan([](SplicePlan& p) { p.chapters = {{0, "fine"}, {0, std::string(256, 'x')}}; }),
      invalid,
      "The plan holds a chapter title longer than a chapter list takes",
      "A long planned title");
  Refused(
      with_plan([](SplicePlan& p) { p.chapters = {{0, std::string(255, 'x')}}; }),
      invalid,
      other_size,
      "A planned title of 255 bytes");
  Refused(with_plan([](SplicePlan& p) { ++p.bytes; }), invalid, other_size, "Another size");
  // A write holds the index to its shape as a plan does, and sound that the index does not have is not there.
  Mp4Index short_index = index;
  short_index.video.duration.pop_back();
  Refused(write_of(short_index, *good, {}, O_WRONLY), invalid, not_read, "A write with an index that was not read");
  Mp4Index silent_index = index;
  silent_index.audio.reset();
  Refused(write_of(silent_index, *good, {}, O_WRONLY), invalid, no_frames, "A write of sound the index does not have");
  SplicePlan one_frame = *good;
  one_frame.pieces[0].audio_first = 0;
  one_frame.pieces[0].audio_count = 1;
  Refused(write_of(silent_index, one_frame, {}, O_WRONLY), invalid, no_frames, "A write of one such frame");
  // An index that names bytes the file does not have. A picture whose last bytes lie past the file's
  // end is read as far as the file goes, and then the file has ended; one said to lie where no file
  // has a place is a read the kernel refuses.
  Mp4Index past_index = index;
  past_index.video.offset[30] = index.file_size - 1;
  Refused(
      write_of(past_index, *good, {}, O_WRONLY),
      absl::StatusCode::kDataLoss,
      published.string() + " ends before the bytes its index names",
      "A write of bytes past the file's end");
  Mp4Index nowhere_index = index;
  nowhere_index.video.offset[30] = uint64_t{1} << 63;
  Refused(
      write_of(nowhere_index, *good, {}, O_WRONLY),
      absl::StatusCode::kUnavailable,
      "Cannot read " + published.string() + ": Invalid argument",
      "A write of bytes at a place no file has");
  // The most a cut holds is 16,777,216 samples a track, counted before anything is laid out: the whole
  // stream 46,603 times and 136 pictures more is that many pictures, and one picture more is one too many.
  // A piece that is wrong, after them, shows how far the count let the plan through.
  const char* too_many = "The cut would hold more samples in a track than the splice takes";
  const auto counted = [&](int64_t whole, const SplicePlan::Piece& all, const SplicePlan::Piece& rest) {
    SplicePlan plan = *good;
    plan.pieces.assign(static_cast<size_t>(whole), all);
    plan.pieces.push_back(rest);
    plan.pieces.push_back({-1, 1, 0, 0, false});
    return write(plan, {});
  };
  Refused(counted(46603, {0, 360, 0, 0, false}, {0, 136, 0, 0, false}), invalid, no_pictures, "16,777,216 pictures");
  Refused(counted(46603, {0, 360, 0, 0, false}, {0, 137, 0, 0, false}), invalid, too_many, "16,777,217 pictures");
  Check(frames > 16 && (int64_t{1} << 24) / frames > 1, "The count of sound frames needs a stream of some length");
  const int64_t times = (int64_t{1} << 24) / frames, left = (int64_t{1} << 24) % frames;
  Refused(counted(times, {0, 1, 0, frames, false}, {0, 1, 0, left, false}), invalid, no_pictures, "16,777,216 frames");
  Refused(counted(times, {0, 1, 0, frames, false}, {0, 1, 0, left + 1, false}), invalid, too_many, "16,777,217 frames");

  // Stopping: before anything is written, and between two reads.
  Refused(
      write(*good, [] { return true; }), absl::StatusCode::kCancelled, "The cut was stopped", "A stop before a byte");
  Check(fs::file_size(scratch) == 0, "A cut stopped before its first byte is no byte");
  int asked = 0;
  Check(absl::IsCancelled(write(*good, [&] { return ++asked == 3; })), "A stop at the third question");
  Check(asked == 3 && fs::file_size(scratch) > 0 && fs::file_size(scratch) < good->bytes, "A stopped cut is a part");
  asked = 0;
  Check(write(*good, [&] { return ++asked < 0; }).ok() && asked > 3, "The question is asked before every read");

  // The file is written from its start, and a write that fails is an error.
  WriteFile(scratch, "x");
  int fd = ::open(scratch.c_str(), O_WRONLY | O_CLOEXEC);
  Check(fd >= 0 && ::lseek(fd, 1, SEEK_SET) == 1, "Cannot place the scratch output");
  Refused(
      SpliceMp4(published, index, *good, fd, {}),
      invalid,
      "The cut file has to be written from its start",
      "An output in mid-file");
  ::close(fd);
  Refused(
      write(*good, {}, O_RDONLY),
      absl::StatusCode::kUnavailable,
      "Cannot write the cut file: Bad file descriptor",
      "A descriptor that takes no bytes");
  // A pipe has no place and takes the file as it comes.
  const auto tiny = plan_of({{kSecond, kSecond + 50 * kMillisecond}});
  Check(tiny.ok() && tiny->bytes < 60000, "The pipe case needs a cut smaller than a pipe");
  int ends[2];
  Check(::pipe(ends) == 0, "pipe");
  Check(SpliceMp4(published, index, *tiny, ends[1], {}).ok(), "A cut into a pipe");
  ::close(ends[1]);
  std::string piped(tiny->bytes + 1, '\0');
  const auto got = ::read(ends[0], piped.data(), piped.size());
  ::close(ends[0]);
  Check(got == static_cast<ssize_t>(tiny->bytes) && piped.substr(4, 4) == "ftyp", "What came through the pipe");
  Interrupted(published, index, *good, ReadFile(scratch_copy));

  // A source whose size changed after its index was read is not cut.
  const fs::path grown = directory / "grown.mp4";
  fs::copy_file(published, grown);
  const Mp4Index before = IndexOf(grown);
  const auto planned = PlanMp4Splice(grown, before, {{kSecond, 2 * kSecond}}, {});
  Check(planned.ok(), planned.status().ToString());
  std::ofstream(grown, std::ios::binary | std::ios::app) << 'x';
  const auto aborted = absl::StatusCode::kAborted;
  Refused(
      PlanMp4Splice(grown, before, {{kSecond, 2 * kSecond}}, {}).status(),
      aborted,
      grown.string() + " changed since its index was read",
      "A plan of a changed file");
  fd = ::open(scratch.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
  Refused(
      SpliceMp4(grown, before, *planned, fd, {}),
      aborted,
      grown.string() + " changed since its index was read",
      "A write of a changed file");
  ::close(fd);
  Check(fs::file_size(scratch) == 0, "Nothing is written of a changed file");
  fs::remove(grown);
  Refused(
      PlanMp4Splice(grown, before, {{kSecond, 2 * kSecond}}, {}).status(),
      absl::StatusCode::kNotFound,
      grown.string() + " is not there",
      "A plan of a file that went away");
}

// Composition offsets that keep presentation order, as the indexes of some older masters state them:
// each picture's offset is its own duration, of two values, and the edit begins at the first
// picture's. (What such a master's stream does behind that index is WholeGroups' and HiddenOrder's.)
void PresentationOffsets(const fs::path& directory, const fs::path& working) {
  std::vector<uint32_t> durations;
  for (int i = 0; i < 360; ++i)
    durations.push_back(i % 3 == 1 ? 544 : 496);
  const fs::path source = Variant(directory, working, "offsets", [&](Fixture& fixture) {
    Node& video = TrackOf(fixture.movie, "vide");
    Table(video, "stts").payload = Runs(0, durations);
    Tables(video).inside.push_back({"ctts", Runs(0, durations), {}});
    In(In(video, "edts"), "elst").payload = Words({0, 1, 12000, durations[0], 0x10000});
  });
  const Mp4Index index = IndexOf(source);
  Check(
      index.video.composition_offset == std::vector<int32_t>(durations.begin(), durations.end()), "an offset a sample");
  Check(index.video.timeline_origin == 496 && index.video.presentation_ns(0) == 0, "the edit of such a file");
  Check(
      index.video.presentation(1) == 496 + 544 && index.video.presentation(2) == 496 + 544 + 496, "presentation times");
  if (encoded) {
    const Seen& seen = SeenOf(source);
    Check(
        seen.pictures.size() == 360 && seen.video_dts[2] - seen.video_dts[1] == 544 && seen.video_pts[0] == 0,
        "libavformat's view of the offsets fixture");
  }
  // Key pictures 10 and 40 have the larger offset, 20 and 30 the smaller: a cut that begins with each.
  for (const int first : {10, 20}) {
    const int64_t at = index.video.presentation_ns(static_cast<size_t>(first));
    const Cut cut = CutTo(
        source,
        index,
        {{at + kMillisecond, at + 700 * kMillisecond}, {4 * kSecond, 5 * kSecond}, {at, at + kSecond}},
        {},
        directory / ("offsets-" + std::to_string(first) + ".mp4"));
    Same(cut, source, index, "Presentation offsets");
    const auto copied = Copied(cut.plan);
    Check(copied.front() == static_cast<size_t>(first), "the offsets cut begins on its key picture");
    const Mp4Index again = IndexOf(cut.path);
    Check(again.video.composition_offset.size() == copied.size(), "the cut states an offset a sample");
    // The edit begins where the first copied picture is presented, so the cut begins at zero.
    Check(again.video.timeline_origin == index.video.composition_offset[copied.front()], "the cut's edit");
    Check(again.video.presentation_ns(0) == 0, "the cut's first picture");
    // A range lands where its first picture is presented: its decode time and its own offset, less the cut's first.
    const auto second = static_cast<size_t>(cut.plan.pieces[1].video_first);
    const int64_t before = static_cast<int64_t>(
        index.video.decode_time[copied.front() + static_cast<size_t>(cut.plan.pieces[0].video_count)] -
        index.video.decode_time[copied.front()]);
    Check(
        cut.plan.range_at_ns[1] ==
            (before + index.video.composition_offset[second] - index.video.composition_offset[copied.front()]) *
                kSecond / index.video.timescale,
        "where a range lands in a cut with offsets");
  }
  // Without one offset that is not zero, the cut states none.
  const fs::path zeros = Variant(directory, working, "zero-offsets", [](Fixture& fixture) {
    Tables(TrackOf(fixture.movie, "vide")).inside.push_back({"ctts", Words({0, 1, 360, 0}), {}});
  });
  const Mp4Index zero_index = IndexOf(zeros);
  Check(zero_index.video.composition_offset.size() == 360, "offsets of zero are read");
  const Cut none = CutTo(zeros, zero_index, {{kSecond, 2 * kSecond}}, {}, directory / "zero-offsets-cut.mp4");
  Check(IndexOf(none.path).video.composition_offset.empty(), "offsets of zero are not written");

  // Offsets below zero, in order: read, and written with their sign where a cut does not begin on one.
  const fs::path signed_offsets = Variant(directory, working, "signed-offsets", [](Fixture& fixture) {
    std::vector<uint32_t> offsets(360, static_cast<uint32_t>(-5));
    std::fill(offsets.begin() + 30, offsets.begin() + 40, 7);
    Tables(TrackOf(fixture.movie, "vide")).inside.push_back({"ctts", Runs(1, offsets), {}});
  });
  const Mp4Index signed_index = IndexOf(signed_offsets);
  Check(
      signed_index.video.composition_offset[0] == -5 && signed_index.video.composition_offset[30] == 7,
      "signed offsets");
  const auto precondition = absl::StatusCode::kFailedPrecondition;
  Refused(
      PlanMp4Splice(signed_offsets, signed_index, {{0, kSecond}}, {}).status(),
      precondition,
      "Range 1 (00:00:00.000 to 00:00:01.000) starts on a picture with a negative composition offset, which an edit cannot state",
      "A cut that begins below zero");
  const int64_t above = signed_index.video.presentation_ns(30) + kMillisecond;
  const Cut below =
      CutTo(signed_offsets, signed_index, {{above, above + kSecond / 2}}, {}, directory / "signed-cut.mp4");
  Check(below.plan.pieces[0].video_first == 30, "the signed cut begins on a picture above zero");
  // Byte for byte only: libavformat does not take pictures that are presented before they are decoded.
  Same(below, signed_offsets, signed_index, "Signed offsets", false);
  const Mp4Index below_index = IndexOf(below.path);
  Check(
      below_index.video.composition_offset[0] == 7 && below_index.video.composition_offset[10] == -5, "signs are kept");
  // A plan that a caller makes to begin below zero is not written either.
  SplicePlan made = below.plan;
  made.pieces[0].video_first = 0;
  const fs::path scratch = directory / "signed-refused.mp4";
  const int fd = ::open(scratch.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
  Refused(
      SpliceMp4(signed_offsets, signed_index, made, fd, {}),
      absl::StatusCode::kInvalidArgument,
      "The plan begins on a picture with a negative composition offset",
      "A made plan below zero");
  ::close(fd);

  // Offsets that grow along the file keep its order, but a later range cannot stand before an earlier one.
  const fs::path growing = Variant(directory, working, "growing-offsets", [](Fixture& fixture) {
    std::vector<uint32_t> offsets;
    for (uint32_t i = 0; i < 360; ++i)
      offsets.push_back(i * 100);
    Tables(TrackOf(fixture.movie, "vide")).inside.push_back({"ctts", Runs(0, offsets), {}});
  });
  const Mp4Index growing_index = IndexOf(growing);
  const int64_t late = growing_index.video.presentation_ns(100), early = growing_index.video.presentation_ns(0);
  Refused(
      PlanMp4Splice(growing, growing_index, {{late, late + kSecond}, {early, early + kSecond}}, {}).status(),
      precondition,
      "Range 2 (00:00:00.000 to 00:00:01.000) cannot follow the range before it: its first picture would be presented too early",
      "A join that would reorder");
  Check(
      PlanMp4Splice(growing, growing_index, {{early, early + kSecond}, {late, late + kSecond}}, {}).ok(),
      "The other order");
  // Its first picture's offset is zero, which is no offset below zero: the cut states them unsigned.
  Same(
      CutTo(growing, growing_index, {{early, early + kSecond}}, {}, directory / "growing-cut.mp4"),
      growing,
      growing_index,
      "Offsets from zero up",
      false);
  // The least a join needs: the picture after it is presented one tick after the picture before it.
  for (const uint32_t offset : {511u, 512u}) {
    const fs::path edge = Variant(directory, working, "join-" + std::to_string(offset), [&](Fixture& fixture) {
      // Pictures 59 to 62 have the offset; the first range ends with picture 62, and the picture after
      // it, which is not the one a join is held to, has another.
      std::vector<uint32_t> offsets(360, 0);
      std::fill(offsets.begin() + 59, offsets.begin() + 63, offset);
      std::fill(offsets.begin() + 63, offsets.end(), 1);
      Tables(TrackOf(fixture.movie, "vide")).inside.push_back({"ctts", Runs(0, offsets), {}});
    });
    const auto joined =
        PlanMp4Splice(edge, IndexOf(edge), {{kSecond, 2100 * kMillisecond + 50000}, {0, kSecond / 10}}, {});
    Check(joined.ok() == (offset == 511), "A join whose pictures are one tick apart, or none");
    Check(!joined.ok() || joined->pieces[0].video_first + joined->pieces[0].video_count == 63, "where the join is");
  }
}

// What ReadMp4Index refuses of a whole file, each by its name, and what it calls damaged.
void Refusals(const fs::path& directory, const fs::path& working, const fs::path& published) {
  const auto refused = absl::StatusCode::kFailedPrecondition, damaged = absl::StatusCode::kDataLoss;
  if (encoded) {
    // Files as ffmpeg writes them.
    const auto made = [&](const std::string& name, const std::vector<std::string>& arguments) {
      const fs::path path = directory / (name + ".mp4");
      std::vector<std::string> all = {"-i", working.string()};
      all.insert(all.end(), arguments.begin(), arguments.end());
      all.push_back(path.string());
      test::Ffmpeg(all);
      return path;
    };
    const fs::path reordered = directory / "encoded-reordered.mp4";
    Encode(reordered, {"-c:v", "libx264", "-preset", "ultrafast", "-bf", "2"}, "2");
    RefusedRead(
        reordered,
        refused,
        "presents its pictures in another order than it decodes them (B frames), which the splice does not take",
        "B frames");
    RefusedRead(
        made("encoded-fragmented", {"-c", "copy", "-movflags", "+frag_keyframe+empty_moov"}),
        refused,
        "is a fragmented MP4: a splice takes a file with one index",
        "A fragmented file");
    RefusedRead(
        made("encoded-two-videos", {"-map", "0:v", "-map", "0:v", "-map", "0:a", "-c", "copy"}),
        refused,
        "has more than one video track",
        "Two video tracks");
    RefusedRead(
        made("encoded-two-sounds", {"-map", "0:v", "-map", "0:a", "-map", "0:a", "-c", "copy"}),
        refused,
        "has more than one sound track",
        "Two sound tracks");
    RefusedRead(made("encoded-sound-alone", {"-map", "0:a", "-c", "copy"}), refused, "has no video track", "No video");
    RefusedRead(
        made("encoded-other-sound", {"-c:v", "copy", "-c:a", "ac3"}),
        refused,
        "has sound that is not AAC (ac-3)",
        "AC-3 sound");
    RefusedRead(
        made("encoded-other-video", {"-c:v", "mpeg4", "-c:a", "copy"}),
        refused,
        "has video of a kind the splice does not take (mp4v): it takes HEVC and H.264",
        "MPEG-4 video");
  }

  // Files that are no MP4 a splice can read, made by hand.
  const std::string bytes = ReadFile(working), index_first = ReadFile(published);
  const Fixture whole = Load(working);
  const auto file = [&](const std::string& name, const std::string& content) {
    const fs::path path = directory / (name + ".mp4");
    WriteFile(path, content);
    return path;
  };
  RefusedRead(
      file("moof-first", bytes.substr(0, 32) + Boxed("moof", "") + bytes.substr(32)),
      refused,
      "is a fragmented MP4: a splice takes a file with one index",
      "A fragment before the index");
  RefusedRead(
      file("cut-in-index", index_first.substr(0, 200)), damaged, "ends inside its moov box", "A file cut in its index");
  RefusedRead(file("no-index", whole.before), damaged, "holds no movie box", "A file without an index");
  // A file whose boxes end before it has shown a file type box or a movie box is said to be no MP4, in
  // the same words wherever they end, and no bytes of it are repeated as the name of a box: an empty
  // file, a list of ranges, three bytes, half a wide header, a box smaller than its header, a file of
  // empty boxes, and one of more boxes than are passed over.
  std::string empty_boxes;
  for (int i = 0; i < 1025; ++i)
    empty_boxes += Boxed("free", "");
  for (const auto& [name, content] : std::vector<std::pair<std::string, std::string>>{
           {"empty", ""},
           {"a-list-of-ranges", "00:00:01 00:00:02\n00:00:03 00:00:04\n"},
           {"three-bytes", "abc"},
           {"half-a-wide-header", Big(1, 4) + "mdat" + "\0\0\0\0"s},
           {"a-small-box", Big(4, 4) + "junk"},
           {"one-empty-box", Boxed("free", "")},
           {"many-empty-boxes", empty_boxes}})
    RefusedRead(
        file("no-mp4-" + name, content),
        damaged,
        "is not an MP4: it holds neither a file type box nor a movie box",
        "A file that is no MP4: " + name);
  RefusedRead(
      file("half-header", whole.before + "\0\0\0"s), damaged, "ends inside a box header", "A file cut in a box header");
  RefusedRead(
      file("half-wide-header", whole.before + Big(1, 4) + "mdat" + "\0\0\0\0"s),
      damaged,
      "ends inside a box header",
      "A file cut in a wide box header");
  RefusedRead(
      file("small-box", whole.before + Big(4, 4) + "junk"),
      damaged,
      "holds a box (junk) smaller than its own header",
      "A box of four bytes");
  RefusedRead(
      file("small-wide-box", whole.before + Big(1, 4) + "junk" + Big(15, 8)),
      damaged,
      "holds a box (junk) smaller than its own header",
      "A wide box of fifteen bytes");
  RefusedRead(
      file("unnamed-box", whole.before + Big(4, 4) + "\x01\x02\x03\x04"s),
      damaged,
      "holds a box (0x01020304) smaller than its own header",
      "A box without a printable name");
  // A box's name is shown as it is where every character of it prints, and as its four bytes otherwise.
  for (const auto& [name, shown] : std::vector<std::pair<std::string, std::string>>{
           {"~!bc", "~!bc"},
           {"a bc", "0x61206263"},
           {"a\x7f"
            "bc",
            "0x617f6263"},
           {"\xff\xfe\x80\x90", "0xfffe8090"}})
    RefusedRead(
        file("box-" + shown, whole.before + Big(4, 4) + name),
        damaged,
        "holds a box (" + shown + ") smaller than its own header",
        "A box named " + shown);
  RefusedRead(
      file("cut-in-media", bytes.substr(0, 5000)),
      damaged,
      "ends inside its mdat box, before any movie box",
      "A file cut in its media");
  RefusedRead(
      file("cut-in-type", bytes.substr(0, 20)), damaged, "ends inside its ftyp box", "A file cut in its first box");
  // A media box that runs to the end of the file leaves no room for an index after it.
  std::string to_the_end = bytes;
  Put(&to_the_end, 40, 0, 4);
  Check(to_the_end.substr(44, 4) == "mdat", "The working fixture's media box is not where the test expects it");
  RefusedRead(
      file("media-to-the-end", to_the_end), damaged, "holds no movie box", "A media box to the end of the file");
  // A wide header that just fits the file's end is read: the box is empty and no index follows it.
  RefusedRead(
      file("wide-header-at-the-end", whole.before + Big(1, 4) + "free" + Big(16, 8)),
      damaged,
      "holds no movie box",
      "A wide box of sixteen bytes at the end");
  RefusedRead(directory, refused, "is not a regular file", "A directory");
  RefusedRead(directory / "absent.mp4", absl::StatusCode::kNotFound, "is not there", "A file that is not there");
  RefusedRead(working / "below-a-file.mp4", absl::StatusCode::kNotFound, "is not there", "A path through a file");
  if (::geteuid() != 0) {
    const fs::path locked = file("locked", bytes);
    fs::permissions(locked, fs::perms::none);
    Refused(
        ReadMp4Index(locked).status(),
        absl::StatusCode::kUnavailable,
        "Cannot open " + locked.string() + ": Permission denied",
        "A file that cannot be opened");
  }
  // How many boxes are passed over before the index, and how large the file type box may be.
  const auto with_front = [&](const std::string& name, const std::string& front) {
    Fixture fixture = whole;
    fixture.before = front + fixture.before.substr(32);
    MoveSamples(&fixture.movie, static_cast<int64_t>(front.size()) - 32);
    const fs::path path = directory / (name + ".mp4");
    Save(fixture, path);
    return path;
  };
  const std::string type = bytes.substr(0, 32);
  std::string spare;
  for (int i = 0; i < 1020; ++i)
    spare += Boxed("free", "");
  // The working file's own four boxes follow: its index is the 1024th box, or one further.
  Check(IndexOf(with_front("many-boxes", type + spare)).video.samples() == 360, "An index as the 1024th box");
  RefusedRead(
      with_front("too-many-boxes", type + spare + Boxed("free", "")),
      damaged,
      "holds no movie box among its first boxes",
      "An index as the 1025th box");
  const auto typed = [&](size_t size) { return Boxed("ftyp", type.substr(8) + std::string(size - 32, '\0')); };
  const Mp4Index large_type = IndexOf(with_front("large-type", typed(4096)));
  Check(
      large_type.file_type.size() == 4096 && large_type.video.offset[0] == IndexOf(working).video.offset[0] + 4064,
      "A file type box of 4096 bytes");
  RefusedRead(
      with_front("larger-type", typed(4097)),
      refused,
      "has a ftyp box larger than the splice reads",
      "A file type box of 4097 bytes");
  // An index of more than a gigabyte, as a file with a hole says it has.
  const fs::path huge = file("huge-index", type + Big(1, 4) + "moov" + Big((uint64_t{1} << 30) + 1, 8));
  fs::resize_file(huge, 32 + (uint64_t{1} << 30) + 1);
  RefusedRead(huge, refused, "has a moov box larger than the splice reads", "An index of more than a gigabyte");

  // The index changed by hand, one thing a case.
  struct Case {
    const char* name;
    absl::StatusCode code;
    const char* words;
    Edit edit;
  };
  const auto video = [](Fixture& fixture) -> Node& { return TrackOf(fixture.movie, "vide"); };
  const auto sound = [](Fixture& fixture) -> Node& { return TrackOf(fixture.movie, "soun"); };
  const auto edits = [&](Fixture& fixture) -> std::string& { return In(In(video(fixture), "edts"), "elst").payload; };
  const auto description = [&](Fixture& fixture) -> std::string& { return Table(video(fixture), "stsd").payload; };
  const std::vector<Case> cases = {
      {"fragments-declared",
       refused,
       "is a fragmented MP4: a splice takes a file with one index",
       [](Fixture& f) { f.movie.inside.push_back({"mvex", "", {}}); }},
      {"reordered",
       refused,
       "presents its pictures in another order than it decodes them (B frames), which the splice does not take",
       [&](Fixture& f) {
         std::vector<uint32_t> offsets;
         for (int i = 0; i < 360; ++i)
           offsets.push_back(i % 2 == 0 ? 1024 : 0);
         Tables(video(f)).inside.push_back({"ctts", Runs(0, offsets), {}});
       }},
      {"two-videos", refused, "has more than one video track", [&](Fixture& f) { f.movie.inside.push_back(video(f)); }},
      {"two-sounds", refused, "has more than one sound track", [&](Fixture& f) { f.movie.inside.push_back(sound(f)); }},
      {"sound-alone", refused, "has no video track", [](Fixture& f) { DropTrack(f, "vide"); }},
      {"other-sound",
       refused,
       "has sound that is not AAC (ac-3)",
       [&](Fixture& f) { Table(sound(f), "stsd").payload.replace(12, 4, "ac-3"); }},
      {"other-video",
       refused,
       "has video of a kind the splice does not take (mp4v): it takes HEVC and H.264",
       [&](Fixture& f) { description(f).replace(12, 4, "mp4v"); }},
      {"two-edits",
       refused,
       "has a track with more than one edit",
       [&](Fixture& f) { edits(f) = Words({0, 2, 6000, 0, 0x10000, 6000, 92160, 0x10000}); }},
      {"gap-after-edit",
       refused,
       "has a track with more than one edit",
       [&](Fixture& f) { edits(f) = Words({0, 2, 6000, 0, 0x10000, 6000, 0xffffffff, 0x10000}); }},
      {"fast-edit",
       refused,
       "has an edit that changes the speed",
       [&](Fixture& f) { edits(f) = Words({0, 1, 12000, 0, 0x20000}); }},
      {"edit-before-media",
       damaged,
       "has an edit that begins before its media",
       [&](Fixture& f) { edits(f) = Words({0, 1, 12000, 0xfffffffe, 0x10000}); }},
      {"edit-version",
       damaged,
       "has an index that holds a elst box of a version the splice does not know",
       [&](Fixture& f) { edits(f)[0] = 2; }},
      {"two-descriptions",
       refused,
       "has more than one sample description in a track",
       [&](Fixture& f) {
         std::string& stsd = description(f);
         stsd += stsd.substr(8);
         Put(&stsd, 4, 2, 4);
       }},
      {"second-description-used",
       refused,
       "has more than one sample description in a track",
       [&](Fixture& f) { Put(&Table(video(f), "stsc").payload, 16, 2, 4); }},
      {"no-description",
       damaged,
       "has a track without a sample description",
       [&](Fixture& f) { description(f) = Words({0, 0}); }},
      {"no-parameter-sets",
       refused,
       "has video whose parameter sets are not in its sample description",
       [&](Fixture& f) {
         const size_t at = InEntry(description(f), "avcC").first;
         SetInEntry(&description(f), "avcC", description(f).substr(at + 8, 5) + "\xe0"s + "\0"s);
       }},
      {"no-picture-set",
       refused,
       "has video whose parameter sets are not in its sample description",
       [&](Fixture& f) {
         // The record up to its sequence parameter set, then a count of no picture parameter sets.
         const auto [at, size] = InEntry(description(f), "avcC");
         const std::string record = description(f).substr(at + 8, size - 8);
         SetInEntry(&description(f), "avcC", record.substr(0, 8 + Number(record, 6, 2)) + "\0"s);
       }},
      {"no-sequence-set",
       refused,
       "has video whose parameter sets are not in its sample description",
       [&](Fixture& f) {
         // The record's head with a count of no sequence parameter sets, then its picture parameter sets.
         const auto [at, size] = InEntry(description(f), "avcC");
         const std::string record = description(f).substr(at + 8, size - 8);
         SetInEntry(&description(f), "avcC", record.substr(0, 5) + "\xe0"s + record.substr(8 + Number(record, 6, 2)));
       }},
      {"three-byte-lengths",
       damaged,
       "states a NAL unit length of three bytes",
       [&](Fixture& f) { description(f)[InEntry(description(f), "avcC").first + 8 + 4] = static_cast<char>(0xfe); }},
      {"no-configuration",
       damaged,
       "has an index that lacks its avcC box",
       [&](Fixture& f) { description(f).replace(InEntry(description(f), "avcC").first + 4, 4, "free"); }},
      {"too-many-samples",
       refused,
       "has more samples in a track than the splice takes",
       [&](Fixture& f) { Table(video(f), "stsz").payload = Words({0, 1, (1u << 24) + 1}); }},
      // As many samples as a track may have: the count is taken, and the tables do not hold that many.
      {"most-samples",
       damaged,
       "states fewer sample durations than it has samples",
       [&](Fixture& f) { Table(video(f), "stsz").payload = Words({0, 1, 1u << 24}); }},
      {"standing-picture",
       refused,
       "presents two pictures at one time",
       [&](Fixture& f) { Table(video(f), "stts").payload = Words({0, 3, 10, 512, 1, 0, 349, 512}); }},
      {"sound-offsets",
       refused,
       "has sound with composition offsets",
       [&](Fixture& f) {
         const uint64_t frames = Number(Table(sound(f), "stsz").payload, 8, 4);
         Tables(sound(f)).inside.push_back({"ctts", Words({0, 1, frames, 1}), {}});
       }},
      {"one-sound-offset",
       refused,
       "has sound with composition offsets",
       [&](Fixture& f) {
         const uint64_t frames = Number(Table(sound(f), "stsz").payload, 8, 4);
         Tables(sound(f)).inside.push_back({"ctts", Words({0, 2, frames - 1, 0, 1, 5}), {}});
       }},
      {"more-durations",
       damaged,
       "states more sample durations than it has samples",
       [&](Fixture& f) { Table(video(f), "stts").payload = Words({0, 1, 361, 512}); }},
      {"fewer-durations",
       damaged,
       "states fewer sample durations than it has samples",
       [&](Fixture& f) { Table(video(f), "stts").payload = Words({0, 1, 359, 512}); }},
      {"more-offsets",
       damaged,
       "states more composition offsets than it has samples",
       [&](Fixture& f) { Tables(video(f)).inside.push_back({"ctts", Words({0, 2, 360, 0, 1, 0}), {}}); }},
      {"fewer-offsets",
       damaged,
       "states fewer composition offsets than it has samples",
       [&](Fixture& f) { Tables(video(f)).inside.push_back({"ctts", Words({0, 1, 359, 0}), {}}); }},
      {"more-sync",
       damaged,
       "lists more sync samples than it has samples",
       [&](Fixture& f) { Put(&Table(video(f), "stss").payload, 4, 361, 4); }},
      {"sync-twice",
       damaged,
       "lists its sync samples out of order or outside the track",
       [&](Fixture& f) { Table(video(f), "stss").payload = Words({0, 2, 11, 11}); }},
      {"sync-zero",
       damaged,
       "lists its sync samples out of order or outside the track",
       [&](Fixture& f) { Table(video(f), "stss").payload = Words({0, 1, 0}); }},
      {"sync-outside",
       damaged,
       "lists its sync samples out of order or outside the track",
       [&](Fixture& f) { Table(video(f), "stss").payload = Words({0, 1, 361}); }},
      {"chunks-twice",
       damaged,
       "places its samples in chunks that are out of order or empty",
       [&](Fixture& f) { Table(video(f), "stsc").payload = Words({0, 2, 1, 1, 1, 1, 1, 1}); }},
      {"empty-chunks",
       damaged,
       "places its samples in chunks that are out of order or empty",
       [&](Fixture& f) { Table(video(f), "stsc").payload = Words({0, 1, 1, 0, 1}); }},
      {"chunk-zero",
       damaged,
       "places its samples in chunks that are out of order or empty",
       [&](Fixture& f) { Table(video(f), "stsc").payload = Words({0, 1, 0, 1, 1}); }},
      // The chunk table names 36 chunks; the runs speak of 39. No chunk past the table is looked for.
      {"chunks-past-the-table",
       damaged,
       "does not place every sample in a chunk",
       [&](Fixture& f) {
         Table(video(f), "stsc").payload = Words({0, 2, 1, 5, 1, 40, 5, 1});
         Put(&Table(video(f), "stco").payload, 4, 36, 4);
       }},
      {"unplaced-samples",
       damaged,
       "does not place every sample in a chunk",
       [&](Fixture& f) { Put(&Table(video(f), "stco").payload, 4, 1, 4); }},
      {"sample-outside",
       damaged,
       "ends before the bytes its index names",
       [&](Fixture& f) { Put(&Table(video(f), "stco").payload, 8, 0x7fffffff, 4); }},
      {"sound-outside",
       damaged,
       "ends before the bytes its index names",
       [&](Fixture& f) { Put(&Table(sound(f), "stco").payload, 8, 0x7fffffff, 4); }},
      {"short-sizes",
       damaged,
       "has an index that ends inside one of its boxes",
       [&](Fixture& f) { Table(video(f), "stsz").payload.resize(12 + 4 * 359); }},
      {"short-track-header",
       damaged,
       "has an index that ends inside one of its boxes",
       [&](Fixture& f) { In(video(f), "tkhd").payload.resize(23); }},
      {"short-media-header",
       damaged,
       "has an index that ends inside one of its boxes",
       [&](Fixture& f) { In(In(video(f), "mdia"), "mdhd").payload.resize(19); }},
      {"short-movie-header",
       damaged,
       "has an index that ends inside one of its boxes",
       [](Fixture& f) { In(f.movie, "mvhd").payload.resize(19); }},
      {"short-video-entry",
       damaged,
       "has an index that ends inside one of its boxes",
       [&](Fixture& f) { description(f) = description(f).substr(0, 8) + Boxed("avc1", std::string(40, '\0')); }},
      {"short-handler",
       damaged,
       "has an index that ends inside one of its boxes",
       [&](Fixture& f) { In(In(video(f), "mdia"), "hdlr").payload.resize(10); }},
      {"shorter-handler",
       damaged,
       "has an index that ends inside one of its boxes",
       [&](Fixture& f) { In(In(video(f), "mdia"), "hdlr").payload.resize(6); }},
      {"box-past-its-parent",
       damaged,
       "has an index that holds a box (elst) that does not fit the box around it",
       [&](Fixture& f) { In(video(f), "edts") = Node{"edts", Big(100, 4) + "elst" + Words({0, 0}), {}}; }},
      {"two-sample-tables",
       damaged,
       "has an index that holds two stts boxes where one belongs",
       [&](Fixture& f) { Tables(video(f)).inside.push_back(Table(video(f), "stts")); }},
      {"no-sizes",
       damaged,
       "has an index that lacks its stsz box",
       [&](Fixture& f) { Table(video(f), "stsz").type = "free"; }},
      {"media-header-version",
       damaged,
       "has an index that holds a mdhd box of a version the splice does not know",
       [&](Fixture& f) { In(In(video(f), "mdia"), "mdhd").payload[0] = 2; }},
      {"track-header-version",
       damaged,
       "has an index that holds a tkhd box of a version the splice does not know",
       [&](Fixture& f) { In(video(f), "tkhd").payload[0] = 2; }},
      {"movie-header-version",
       damaged,
       "has an index that holds a mvhd box of a version the splice does not know",
       [](Fixture& f) { In(f.movie, "mvhd").payload[0] = 2; }},
      // A size no file could hold, where the place alone would pass.
      {"sample-larger-than-the-file",
       damaged,
       "ends before the bytes its index names",
       [&](Fixture& f) {
         std::string& sizes = Table(video(f), "stsz").payload;
         Put(&sizes, sizes.size() - 4, 0xffffffff, 4);
       }},
      {"track-without-scale",
       damaged,
       "has a track without a time scale",
       [&](Fixture& f) { Put(&In(In(video(f), "mdia"), "mdhd").payload, 12, 0, 4); }},
      {"movie-without-scale",
       damaged,
       "has no time scale",
       [](Fixture& f) { Put(&In(f.movie, "mvhd").payload, 12, 0, 4); }},
      {"no-pictures",
       damaged,
       "has a video track without pictures",
       [&](Fixture& f) {
         for (const char* table : {"stts", "stss", "stsc", "stco"})
           Table(video(f), table).payload = Words({0, 0});
         Table(video(f), "stsz").payload = Words({0, 0, 0});
       }},
  };
  for (const Case& one : cases)
    RefusedRead(Variant(directory, working, one.name, one.edit), one.code, one.words, one.name);
  // Every file that is opened is closed again: more reads than this process may hold descriptors.
  for (int i = 0; i < 200; ++i) {
    Check(ReadMp4Index(published).ok(), "A file read two hundred times");
    RefusedRead(directory, refused, "is not a regular file", "A directory read two hundred times");
  }
#if !defined(__SANITIZE_ADDRESS__)
  // An index that does not fit in memory is an error, not the end of the process: here this process
  // may grow by 32 MiB, and the sizes of 16,777,216 samples take 64.
  {
    const fs::path crowded = Variant(
        directory, working, "no-room", [&](Fixture& f) { Table(video(f), "stsz").payload = Words({0, 1, 1u << 24}); });
    struct rlimit before {};
    Check(::getrlimit(RLIMIT_AS, &before) == 0, "Cannot read how far this process may grow");
    uint64_t pages = 0;
    std::ifstream("/proc/self/statm") >> pages;
    Check(pages > 0, "Cannot read this process's size");
    const struct rlimit tight {
      static_cast<rlim_t>(pages* static_cast<uint64_t>(::sysconf(_SC_PAGESIZE)) + (uint64_t{32} << 20)), before.rlim_max
    };
    Check(::setrlimit(RLIMIT_AS, &tight) == 0, "Cannot bound this process's size");
    const auto status = ReadMp4Index(crowded).status();
    Check(::setrlimit(RLIMIT_AS, &before) == 0, "Cannot lift the bound on this process's size");
    Refused(status, absl::StatusCode::kResourceExhausted, "The MP4 index does not fit in memory", "No room");
  }
#endif
  // Samples of one size are read without a table of sizes, and a chunk said to hold more samples than
  // the track has leaves the rest of its room unused. (No stream is so; the index is all that is read.)
  const Mp4Index plain_index = IndexOf(working);
  const size_t plain_pictures = plain_index.video.samples();
  const fs::path uniform = Variant(directory, working, "uniform-sizes", [&](Fixture& f) {
    const uint64_t frames = Number(Table(sound(f), "stsz").payload, 8, 4);
    const uint64_t first_frame = Number(Table(sound(f), "stco").payload, 8, 4);
    Table(sound(f), "stsz").payload = Words({0, 10, frames});
    Table(sound(f), "stsc").payload = Words({0, 1, 1, frames, 1});
    Table(sound(f), "stco").payload = Words({0, 1, first_frame});
    const uint64_t first_picture = Number(Table(video(f), "stco").payload, 8, 4);
    Table(video(f), "stsc").payload = Words({0, 1, 1, plain_pictures + 40, 1});
    // Three chunks are claimed and two are listed: the table is read as far as the samples need it.
    Table(video(f), "stco").payload = Words({0, 3, first_picture, first_picture + 1});
  });
  const Mp4Index uniform_index = IndexOf(uniform);
  Check(
      uniform_index.audio->samples() == plain_index.audio->samples() &&
          uniform_index.audio->size == std::vector<uint32_t>(plain_index.audio->samples(), 10),
      "sizes of one size");
  for (size_t frame = 0; frame < uniform_index.audio->samples(); ++frame)
    Check(
        uniform_index.audio->offset[frame] == plain_index.audio->offset[0] + 10 * frame,
        "where samples of one size lie");
  Check(uniform_index.video.samples() == plain_pictures, "the pictures of one roomy chunk");
  uint64_t expected_at = plain_index.video.offset[0];
  for (size_t sample = 0; sample < plain_pictures; ++sample) {
    Check(uniform_index.video.offset[sample] == expected_at, "where the pictures of one roomy chunk lie");
    expected_at += plain_index.video.size[sample];
  }
  // The headers in their wide layout are read as the narrow ones are.
  const fs::path wide_headers = Variant(directory, working, "wide-headers", [&](Fixture& f) {
    for (std::string* header : {&In(f.movie, "mvhd").payload, &In(In(video(f), "mdia"), "mdhd").payload})
      *header = WideMedia(*header);
    In(video(f), "tkhd").payload = WideTrack(In(video(f), "tkhd").payload);
  });
  const Mp4Index wide_index = IndexOf(wide_headers);
  Check(wide_index.movie_timescale == 1000 && wide_index.video.timescale == 15360, "time scales of wide headers");
  const Cut wide_cut =
      CutTo(wide_headers, wide_index, {{kSecond, 2 * kSecond}}, {}, directory / "wide-headers-cut.mp4");
  Fixture copy = Load(wide_cut.path);
  // One second of pictures, and 47 sound frames, which are 1002.7 ms: the movie is as long as its longer track.
  Check(
      Number(In(copy.movie, "mvhd").payload, 24, 8) == 1003 && Number(In(video(copy), "tkhd").payload, 28, 8) == 1000 &&
          Number(In(In(video(copy), "mdia"), "mdhd").payload, 24, 8) == 15360,
      "durations in wide headers");
  Same(wide_cut, wide_headers, wide_index, "A file with wide headers");

  // The movie's header and a track's two are read as far as the durations a cut states anew: the
  // shortest header that is taken ends with its duration, in either layout, and one a byte shorter is
  // damage.
  struct Length {
    const char* name;
    bool wide;
    const char* box;
    size_t bytes;
    bool taken;
  };
  for (const Length& one : std::vector<Length>{
           {"track-header-24", false, "tkhd", 24, true},
           {"track-header-23", false, "tkhd", 23, false},
           {"wide-track-header-36", true, "tkhd", 36, true},
           {"wide-track-header-35", true, "tkhd", 35, false},
           {"media-header-20", false, "mdhd", 20, true},
           {"media-header-19", false, "mdhd", 19, false},
           {"wide-media-header-32", true, "mdhd", 32, true},
           {"wide-media-header-31", true, "mdhd", 31, false},
           {"movie-header-20", false, "mvhd", 20, true},
           {"movie-header-19", false, "mvhd", 19, false},
           {"wide-movie-header-32", true, "mvhd", 32, true},
           {"wide-movie-header-31", true, "mvhd", 31, false}}) {
    const fs::path path = Variant(directory, working, one.name, [&](Fixture& f) {
      const bool track = one.box == "tkhd"s;
      std::string& header = track ? In(video(f), "tkhd").payload
          : one.box == "mdhd"s    ? In(In(video(f), "mdia"), "mdhd").payload
                                  : In(f.movie, "mvhd").payload;
      if (one.wide)
        header = track ? WideTrack(header) : WideMedia(header);
      header.resize(one.bytes);
    });
    if (one.taken)
      Check(IndexOf(path).video.samples() == plain_pictures, one.name);
    else
      RefusedRead(path, damaged, "has an index that ends inside one of its boxes", one.name);
  }

  // The same stream under the name that lets parameter sets travel in the stream: its description
  // holds them all the same, and it is H.264.
  const fs::path avc3 = Variant(directory, working, "avc3", [&](Fixture& f) { description(f).replace(12, 4, "avc3"); });
  Check(IndexOf(avc3).codec == Mp4Index::Codec::kH264, "an avc3 sample entry");

  // Sound whose composition offsets are all nothing has none: it is cut, and the cut states none.
  const fs::path idle_offsets = Variant(directory, working, "idle-sound-offsets", [&](Fixture& f) {
    const uint64_t frames = Number(Table(sound(f), "stsz").payload, 8, 4);
    Tables(sound(f)).inside.push_back({"ctts", Words({0, 1, frames, 0}), {}});
  });
  const Mp4Index idle_index = IndexOf(idle_offsets);
  const Cut idle_cut =
      CutTo(idle_offsets, idle_index, {{kSecond, 2 * kSecond}}, {}, directory / "idle-sound-offsets-cut.mp4");
  Same(idle_cut, idle_offsets, idle_index, "Sound with offsets of nothing");
  Fixture idle_boxes = Load(idle_cut.path);
  Check(Find(Tables(sound(idle_boxes)), "ctts") == nullptr, "a cut states no offsets where there are none");
}

// The first two values of an H.264 slice header, which are Exp-Golomb coded: the first macroblock and
// the slice type.
int SliceType(const std::string& unit) {
  size_t bit = 8;
  const auto next = [&] { return (static_cast<unsigned char>(unit[bit / 8]) >> (7 - bit % 8)) & 1; };
  const auto value = [&] {
    int zeros = 0;
    for (; next() == 0; ++bit)
      ++zeros;
    int read = 0;
    for (int i = 0; i <= zeros; ++i, ++bit)
      read = read * 2 + next();
    return read - 1;
  };
  value();
  return value() % 5;
}

// An H.264 stream with an I picture that is no IDR picture, listed as a sync sample, as a file is that
// GStreamer wrote and nothing remuxed. A range that wants to start there starts on the IDR before it.
void NotIdr(const fs::path& directory) {
  const fs::path scene = directory / "scene.mp4";
  if (encoded) {
    // A change of scene 30 pictures in, inside the encoder's smallest key interval: x264 codes an I
    // picture there, and its second IDR picture about 60 pictures in.
    test::Ffmpeg(
        {"-f",
         "lavfi",
         "-i",
         "testsrc2=s=160x96:r=30:d=1",
         "-f",
         "lavfi",
         "-i",
         "testsrc=s=160x96:r=30",
         "-filter_complex",
         "[0:v][1:v]concat=n=2:v=1,trim=duration=3[v]",
         "-map",
         "[v]",
         "-c:v",
         "libx264",
         "-preset",
         "ultrafast",
         "-bf",
         "0",
         "-x264-params",
         "keyint=60:min-keyint=60:scenecut=100",
         "-pix_fmt",
         "yuv420p",
         scene.string()});
  } else {
    test::SyntheticMp4 shape;
    shape.pictures = 90;
    shape.sound = false;
    shape.slice = [](uint32_t picture) { return picture == 0 || picture == 59 ? 5 : 1; };
    WriteFile(scene, test::MakeSyntheticMp4(shape));
  }
  const Mp4Index unlisted = IndexOf(scene);
  const std::string bytes = ReadFile(scene);
  Check(
      unlisted.video.sync.size() == 2 && unlisted.video.sync[0] == 0 && unlisted.video.sync[1] >= 50,
      "The scene fixture does not have its two IDR pictures where the test expects them");
  const uint32_t second_idr = unlisted.video.sync[1];
  const std::string unit = bytes.substr(unlisted.video.offset[30] + 4, 8);
  Check((unit[0] & 0x1f) == 1, "The scene fixture's picture 30 is an IDR picture");
  // The splice asks a sample only whether its first slice is an IDR slice, so the case holds with any
  // picture that is none. It says so where this host's encoder did not code an I picture.
  if (encoded && SliceType(unit) != 2)
    std::cout << "NOTE: this host's libx264 coded no I picture at the change of scene; the sample listed as a "
                 "sync sample is a P picture\n";
  const fs::path listed = Variant(directory, scene, "scene-listed", [&](Fixture& fixture) {
    Table(TrackOf(fixture.movie, "vide"), "stss").payload = Words({0, 3, 1, 31, second_idr + 1});
  });
  const Mp4Index index = IndexOf(listed);
  Check(index.video.sync == std::vector<uint32_t>({0, 30, second_idr}), "The I picture is listed");
  // A range that begins a little after the I picture, one that begins on it, and one after the next IDR.
  const int64_t at = index.video.presentation_ns(30), later = index.video.presentation_ns(second_idr);
  const Cut cut = CutTo(
      listed,
      index,
      {{at + 200 * kMillisecond, at + 600 * kMillisecond},
       {at, at + 100 * kMillisecond},
       {later + 100 * kMillisecond, later + 300 * kMillisecond}},
      {},
      directory / "scene-cut.mp4");
  Check(
      cut.plan.pieces[0].video_first == 0 && cut.plan.pieces[0].video_count == 48,
      "back to the IDR before the I picture");
  Check(
      cut.plan.pieces[1].video_first == 0 && cut.plan.pieces[1].video_count == 33,
      "a start on the I picture goes back too");
  Check(cut.plan.pieces[2].video_first == second_idr, "a start after the next IDR picture stays on it");
  Check(cut.plan.ranges[0].start_ns == 0 && cut.plan.ranges[2].start_ns == later, "the planned starts");
  Same(cut, listed, index, "An I picture that is not an IDR picture");
  // The cut keeps the list as the source has it.
  Check(IndexOf(cut.path).video.sync == std::vector<uint32_t>({0, 30, 48, 78, 81}), "the cut's sync samples");
  // A track that begins without an IDR picture has no place to start a range.
  const fs::path headless = Variant(directory, scene, "scene-headless", [&](Fixture& fixture) {
    Table(TrackOf(fixture.movie, "vide"), "stss").payload = Words({0, 2, 31, second_idr + 1});
  });
  Refused(
      PlanMp4Splice(headless, IndexOf(headless), {{at, at + kSecond / 2}}, {}).status(),
      absl::StatusCode::kFailedPrecondition,
      "Range 1 (00:00:01.000 to 00:00:01.500) has no IDR picture at or before its start",
      "No IDR picture before a range");
  // A sample that is not a sequence of NAL units cannot be asked what it is.
  std::string broken = ReadFile(listed);
  const fs::path garbled = directory / "scene-garbled.mp4";
  const auto garbled_plan = [&] {
    WriteFile(garbled, broken);
    return PlanMp4Splice(garbled, IndexOf(garbled), {{at, at + kSecond / 2}}, {});
  };
  const std::string no_units = garbled.string() + " has a video sample that is not a sequence of NAL units";
  const auto data_loss = absl::StatusCode::kDataLoss;
  const size_t place = index.video.offset[30], size = index.video.size[30];
  Put(&broken, place, size - 3, 4);
  Refused(garbled_plan().status(), data_loss, no_units, "A unit one byte longer than its sample");
  Put(&broken, place, 0, 4);
  Refused(garbled_plan().status(), data_loss, no_units, "A sample with an empty unit");
  // A sample with no slice in it is no IDR picture: here one unit of supplemental information alone,
  // and then two of them.
  Put(&broken, place, size - 4, 4);
  broken[place + 4] = 6;
  auto plan = garbled_plan();
  Check(plan.ok() && plan->pieces[0].video_first == 0, "A sample without a slice is passed over");
  Put(&broken, place, 1, 4);
  Put(&broken, place + 5, size - 9, 4);
  broken[place + 9] = 6;
  plan = garbled_plan();
  Check(plan.ok() && plan->pieces[0].video_first == 0, "A sample of two units without a slice is passed over");
  // The other unit types that are slices: only type 5 starts a range.
  for (const int type : {1, 2, 3, 4, 5}) {
    broken[place + 4] = static_cast<char>(0x60 | type);
    plan = garbled_plan();
    Check(plan.ok() && plan->pieces[0].video_first == (type == 5 ? 30 : 0), "Which unit types start a range");
  }
}

// A sync table taken away says that every sample is one. H.264 ranges still start on IDR pictures.
void WithoutSyncTable(const fs::path& directory, const fs::path& working) {
  const fs::path source = Variant(directory, working, "every-sample-syncs", [](Fixture& fixture) {
    Table(TrackOf(fixture.movie, "vide"), "stss").type = "free";
  });
  const Mp4Index index = IndexOf(source);
  Check(index.video.every_sample_syncs && index.video.sync.empty() && index.video.syncs(7), "no sync table");
  const Cut cut = CutTo(
      source, index, {{1500 * kMillisecond, 2 * kSecond}, {0, 100 * kMillisecond}}, {}, directory / "every-cut.mp4");
  Check(
      cut.plan.pieces[0].video_first == 40 && cut.plan.pieces[1].video_first == 0,
      "back to IDR pictures, one sample at a time");
  Same(cut, source, index, "No sync table");
  const Mp4Index again = IndexOf(cut.path);
  Check(again.video.every_sample_syncs, "the cut has no sync table either");
}

// Other shapes of a source: no sound, a track that is neither, a late start, no file type box, boxes
// with wide sizes, padding.
void Shapes(const fs::path& directory, const fs::path& working) {
  const std::vector<SpliceRange> ranges = {{kSecond, 2 * kSecond}, {5 * kSecond, 5500 * kMillisecond}};
  const Mp4Index reference = IndexOf(working);

  const fs::path silent = Variant(directory, working, "silent", [](Fixture& fixture) { DropTrack(fixture, "soun"); });
  const Mp4Index silent_index = IndexOf(silent);
  Check(!silent_index.audio, "a file without sound");
  const Cut silent_cut = CutTo(silent, silent_index, ranges, {}, directory / "silent-cut.mp4");
  Check(silent_cut.plan.audio_duration_ns == 0 && silent_cut.plan.pieces[0].audio_count == 0, "no sound is planned");
  Check(!IndexOf(silent_cut.path).audio, "the cut of a silent file has one track");
  Same(silent_cut, silent, silent_index, "A silent file");

  // A cut is no larger than a file the splice reads: 16,777,216 samples a track. The whole stream is 360
  // pictures under 562 or 563 sound frames; asked for often enough, first the frames are too many, and
  // without sound the pictures.
  if (!encoded) {
    const char* too_many = "The cut would hold more samples in a track than the splice takes";
    const std::vector<SpliceRange> often(46604, {0, 12 * kSecond});
    Refused(
        PlanMp4Splice(working, reference, {often.begin(), often.begin() + 30000}, {}).status(),
        absl::StatusCode::kInvalidArgument,
        too_many,
        "A cut of seventeen million sound frames");
    Refused(
        PlanMp4Splice(silent, silent_index, often, {}).status(),
        absl::StatusCode::kInvalidArgument,
        too_many,
        "A cut of 16,777,440 pictures");
  }

  // A sound track without a frame is no sound track.
  const fs::path mute = Variant(directory, working, "mute", [](Fixture& fixture) {
    Node& sound = TrackOf(fixture.movie, "soun");
    for (const char* table : {"stts", "stsc", "stco"})
      Table(sound, table).payload = Words({0, 0});
    Table(sound, "stsz").payload = Words({0, 0, 0});
  });
  Check(!IndexOf(mute).audio, "a sound track without frames");
  // Sound that ends before the video: the ranges after its end get none, and the cut has no sound track
  // when no range does. Here the sound is its first sixteen frames.
  const fs::path brief = Variant(directory, working, "brief-sound", [](Fixture& fixture) {
    Node& sound = TrackOf(fixture.movie, "soun");
    Table(sound, "stts").payload = Words({0, 1, 16, 1024});
    Table(sound, "stsz").payload.resize(12 + 4 * 16);
    Put(&Table(sound, "stsz").payload, 8, 16, 4);
  });
  const Mp4Index brief_index = IndexOf(brief);
  Check(brief_index.audio && brief_index.audio->samples() == 16, "sound of sixteen frames");
  const Cut brief_cut =
      CutTo(brief, brief_index, {{0, kSecond}, {5 * kSecond, 6 * kSecond}}, {}, directory / "brief-cut.mp4");
  Check(brief_cut.plan.pieces[0].audio_first == 1 && brief_cut.plan.pieces[0].audio_count == 15, "the sound there is");
  Check(
      brief_cut.plan.pieces[1].audio_first == 16 && brief_cut.plan.pieces[1].audio_count == 0,
      "no sound after its end");
  Same(brief_cut, brief, brief_index, "Sound that ends early");
  // The other way round, the second range owes the cut the sound the first did not have: it gets all
  // sixteen frames for its nine pictures, and the frame that begins after its last picture goes with them.
  const Cut owed_cut = CutTo(
      brief, brief_index, {{5 * kSecond, 6 * kSecond}, {0, 300 * kMillisecond}}, {}, directory / "brief-owed.mp4");
  Check(
      owed_cut.plan.pieces[1].video_count == 9 && owed_cut.plan.pieces[1].audio_first == 0 &&
          owed_cut.plan.pieces[1].audio_count == 16,
      "sound that a range owes");
  Same(owed_cut, brief, brief_index, "Sound that a range owes");
  // One frame of sound is sound.
  const fs::path lone = Variant(directory, working, "one-frame-of-sound", [](Fixture& fixture) {
    Node& sound = TrackOf(fixture.movie, "soun");
    Table(sound, "stts").payload = Words({0, 1, 1, 1024});
    Table(sound, "stsz").payload.resize(12 + 4);
    Put(&Table(sound, "stsz").payload, 8, 1, 4);
  });
  Check(IndexOf(lone).audio && IndexOf(lone).audio->samples() == 1, "a sound track of one frame");
  const Cut soundless = CutTo(brief, brief_index, {{5 * kSecond, 6 * kSecond}}, {}, directory / "brief-none.mp4");
  Check(
      !IndexOf(soundless.path).audio && soundless.plan.audio_duration_ns == 0,
      "a cut that got no sound has no sound track");
  Same(soundless, brief, brief_index, "A cut past the sound's end");

  // A third track, here the sound's copy under another handler: it is counted and left out. Nothing
  // but its handler is read, so it may lack what a track of pictures or of sound has to have.
  const fs::path third = Variant(directory, working, "third-track", [](Fixture& fixture) {
    Node other = TrackOf(fixture.movie, "soun");
    In(In(other, "mdia"), "hdlr").payload.replace(8, 4, "text");
    Put(&In(other, "tkhd").payload, 12, 3, 4);
    In(In(other, "mdia"), "minf").inside.clear();
    fixture.movie.inside.push_back(other);
  });
  const Mp4Index third_index = IndexOf(third);
  Check(third_index.other_tracks == 1 && third_index.audio, "a track that is neither video nor sound");
  const Cut third_cut = CutTo(third, third_index, ranges, {}, directory / "third-cut.mp4");
  Check(IndexOf(third_cut.path).other_tracks == 0, "the cut leaves that track out");
  Check(!encoded || See(third_cut.path).streams == 2, "the cut leaves that track out, to a player");
  Same(third_cut, third, third_index, "A file with a third track");

  // A video that starts half a second into the movie: an empty edit before the one that plays it.
  const fs::path late = Variant(directory, working, "late", [](Fixture& fixture) {
    In(In(TrackOf(fixture.movie, "vide"), "edts"), "elst").payload =
        Words({0, 2, 500, 0xffffffff, 0x10000, 12000, 0, 0x10000});
  });
  const Mp4Index late_index = IndexOf(late);
  Check(
      late_index.video.timeline_origin == -7680 && late_index.video.presentation_ns(0) == kSecond / 2, "a late start");
  const auto early = PlanMp4Splice(late, late_index, {{0, kSecond}}, {});
  Check(
      early.ok() && early->pieces[0].video_first == 0 && early->pieces[0].video_count == 15,
      "a range across a late start");
  Check(early->ranges[0].start_ns == kSecond / 2 && early->ranges[0].end_ns == kSecond, "what such a range copies");
  // The sound under it is the sound of the same moment: the frame nearest half a second, after the priming.
  Check(early->pieces[0].audio_first == (24000 + 1024 + 512) / 1024, "the sound of a late start");
  Refused(
      PlanMp4Splice(late, late_index, {{0, 400 * kMillisecond}}, {}).status(),
      absl::StatusCode::kInvalidArgument,
      "Range 1 (00:00:00.000 to 00:00:00.400) holds no picture: the video runs from 00:00:00.500 to 00:00:12.500",
      "A range before a late start");
  Check(PlanMp4Splice(late, late_index, {{0, kSecond / 2 + 1}}, {}).ok(), "A range that just reaches a late start");
  Refused(
      PlanMp4Splice(late, late_index, {{0, kSecond / 2}}, {}).status(),
      absl::StatusCode::kInvalidArgument,
      "Range 1 (00:00:00.000 to 00:00:00.500) holds no picture: the video runs from 00:00:00.500 to 00:00:12.500",
      "A range that ends where a late start begins");
  SpliceOptions options;
  options.chapters = {{0, "before the pictures"}};
  Refused(
      PlanMp4Splice(late, late_index, {{0, kSecond}}, options).status(),
      absl::StatusCode::kInvalidArgument,
      "Chapter 1 (00:00:00.000) lies in no range",
      "A chapter before a late start");
  // The same edit in the wide layout, with a time scale that leaves a remainder: 33 ms to the nearest tick.
  const fs::path wide_edit = Variant(directory, working, "wide-edit", [](Fixture& fixture) {
    In(In(TrackOf(fixture.movie, "vide"), "edts"), "elst").payload = Words({0x01000000, 2}) + Big(33, 8) +
        Big(~uint64_t{0}, 8) + Words({0x10000}) + Big(12000, 8) + Big(512, 8) + Words({0x10000});
  });
  Check(IndexOf(wide_edit).video.timeline_origin == 512 - 507, "a wide edit list");
  // An edit list without an edit, and a track without an edit box: the media plays from its start.
  const fs::path no_edit = Variant(directory, working, "no-edit", [](Fixture& fixture) {
    In(In(TrackOf(fixture.movie, "vide"), "edts"), "elst").payload = Words({0, 0});
    In(TrackOf(fixture.movie, "soun"), "edts").type = "free";
  });
  const Mp4Index no_edit_index = IndexOf(no_edit);
  Check(no_edit_index.video.timeline_origin == 0 && no_edit_index.audio->timeline_origin == 0, "no edits");
  // Its sound plays from its first frame, so a range from the start takes that frame.
  const auto from_start = PlanMp4Splice(no_edit, no_edit_index, {{0, kSecond}}, {});
  Check(
      from_start.ok() && from_start->pieces[0].audio_first == 0 && from_start->pieces[0].audio_count == 47,
      "the sound of a file without edits, from its start");
  const fs::path no_list = Variant(directory, working, "no-edit-list", [](Fixture& fixture) {
    In(TrackOf(fixture.movie, "vide"), "edts") = Node{"edts", Boxed("free", ""), {}};
  });
  Check(IndexOf(no_list).video.timeline_origin == 0, "an edit box without a list");

  // No file type box: the cut gets a plain one.
  Fixture bare = Load(working);
  bare.before = bare.before.substr(32);
  MoveSamples(&bare.movie, -32);
  const fs::path untyped = directory / "untyped.mp4";
  Save(bare, untyped);
  const Mp4Index untyped_index = IndexOf(untyped);
  Check(untyped_index.file_type.empty(), "a file without a file type box");
  const Cut untyped_cut = CutTo(untyped, untyped_index, ranges, {}, directory / "untyped-cut.mp4");
  Check(
      ReadFile(untyped_cut.path).substr(0, 28) == Boxed("ftyp", "isom\0\0\x02\0isomiso2mp41"s),
      "the cut's file type box");
  Same(untyped_cut, untyped, untyped_index, "A file without a file type box");

  // Wide sizes: the media box before the index, and a box inside the index; padding after a box.
  Fixture wide = Load(working);
  const size_t media = 40;
  Check(wide.before.substr(media + 4, 4) == "mdat", "The working fixture's media box is not where the test expects it");
  wide.before = wide.before.substr(0, media) + Big(1, 4) + "mdat" + Big(wide.before.size() - media + 8, 8) +
      wide.before.substr(media + 8);
  MoveSamples(&wide.movie, 8);
  Node& edits = In(TrackOf(wide.movie, "vide"), "edts");
  const std::string list = In(edits, "elst").payload;
  edits = Node{"edts", Big(1, 4) + "elst" + Big(list.size() + 16, 8) + list + "\0\0\0\0\0\0\0"s, {}};
  // A box whose size is zero runs to the end of the box around it.
  Node& sound_edits = In(TrackOf(wide.movie, "soun"), "edts");
  sound_edits = Node{"edts", Big(0, 4) + "elst" + In(sound_edits, "elst").payload, {}};
  const fs::path widened = directory / "wide.mp4";
  Save(wide, widened);
  const Mp4Index wide_index = IndexOf(widened);
  Check(wide_index.video.offset[0] == reference.video.offset[0] + 8, "a media box with a wide size");
  Check(
      wide_index.audio && wide_index.audio->timeline_origin == 1024 && wide_index.video.timeline_origin == 0,
      "edits in odd boxes");
  Same(
      CutTo(widened, wide_index, ranges, {}, directory / "wide-cut.mp4"),
      widened,
      wide_index,
      "A file with wide boxes");
  // A wide box that is smaller than its own header, inside the index.
  RefusedRead(
      Variant(
          directory,
          working,
          "small-wide-box-inside",
          [](Fixture& fixture) {
            In(TrackOf(fixture.movie, "vide"), "edts") = Node{"edts", Big(1, 4) + "elst" + Big(15, 8), {}};
          }),
      absl::StatusCode::kDataLoss,
      "has an index that holds a box (elst) that does not fit the box around it",
      "A wide box of fifteen bytes inside");

  // A cut longer than the source's headers can state is refused: here pictures that last 19 hours each.
  const fs::path slow = Variant(directory, working, "slow", [](Fixture& fixture) {
    Table(TrackOf(fixture.movie, "vide"), "stts").payload = Words({0, 1, 360, 0x40000000});
  });
  const Mp4Index slow_index = IndexOf(slow);
  const int64_t picture = slow_index.video.presentation_ns(1);
  Check(PlanMp4Splice(slow, slow_index, {{0, 3 * picture}}, {}).ok(), "Three such pictures fit a 32-bit duration");
  Refused(
      PlanMp4Splice(slow, slow_index, {{0, 4 * picture}}, {}).status(),
      absl::StatusCode::kInvalidArgument,
      "The cut is longer than the source's headers can state",
      "Four such pictures");
  // Under wide headers a cut of any length is stated: a hundred such pictures are 81 days, which the
  // video's media header takes in eight bytes, and the track's edit is a wide one.
  const fs::path slow_wide = Variant(directory, slow, "slow-wide", [](Fixture& fixture) {
    Node& video = TrackOf(fixture.movie, "vide");
    for (std::string* header : {&In(fixture.movie, "mvhd").payload, &In(In(video, "mdia"), "mdhd").payload})
      *header = WideMedia(*header);
    In(video, "tkhd").payload = WideTrack(In(video, "tkhd").payload);
  });
  const Mp4Index slow_wide_index = IndexOf(slow_wide);
  const Cut days = CutTo(slow_wide, slow_wide_index, {{0, 100 * picture}}, {}, directory / "slow-wide-cut.mp4");
  Check(
      days.plan.pieces[0].video_count == 100 && days.plan.duration_ns == slow_wide_index.video.presentation_ns(100),
      "A cut of 81 days");
  Fixture days_boxes = Load(days.path);
  Check(
      In(In(TrackOf(days_boxes.movie, "vide"), "edts"), "elst").payload.size() == 28 &&
          In(In(TrackOf(days_boxes.movie, "soun"), "edts"), "elst").payload.size() == 20,
      "A wide edit for the track that needs one");
  // Byte for byte only: a player is not asked about pictures that last 19 hours.
  Same(days, slow_wide, slow_wide_index, "A cut of 81 days", false);

  // The lengths a cut states are its own, whatever its source's headers said: here they said the most.
  const fs::path overlong = Variant(directory, working, "overlong", [](Fixture& fixture) {
    Put(&In(fixture.movie, "mvhd").payload, 16, 0xffffffff, 4);
    for (const char* handler : {"vide", "soun"}) {
      Put(&In(TrackOf(fixture.movie, handler), "tkhd").payload, 20, 0xffffffff, 4);
      Put(&In(In(TrackOf(fixture.movie, handler), "mdia"), "mdhd").payload, 16, 0xffffffff, 4);
    }
  });
  const Mp4Index overlong_index = IndexOf(overlong);
  Same(
      CutTo(overlong, overlong_index, ranges, {}, directory / "overlong-cut.mp4"),
      overlong,
      overlong_index,
      "Headers that state the longest length",
      false);

  // Sound that begins half a second into the movie. A cut's sound has no gap, so a range from the start
  // gets a second of sound from where the sound begins, half a second ahead of its pictures; the range
  // after it has its sound under its pictures again.
  const fs::path late_sound = Variant(directory, working, "late-sound", [](Fixture& fixture) {
    In(In(TrackOf(fixture.movie, "soun"), "edts"), "elst").payload =
        Words({0, 2, 500, 0xffffffff, 0x10000, 12000, 1024, 0x10000});
  });
  const Mp4Index late_sound_index = IndexOf(late_sound);
  Check(late_sound_index.audio->timeline_origin == 1024 - 24000, "sound that begins late");
  const Cut ahead = CutTo(
      late_sound, late_sound_index, {{0, kSecond}, {2 * kSecond, 3 * kSecond}}, {}, directory / "late-sound-cut.mp4");
  Check(ahead.plan.pieces[0].audio_first == 0 && ahead.plan.pieces[0].audio_count == 47, "sound from where it begins");
  // The picture at two seconds lands at one second; the sound of two seconds is frame 71.4 and lands at 1.003.
  Check(
      ahead.plan.pieces[1].audio_first == 71 && ahead.plan.pieces[1].audio_count == 47, "the sound of the next range");
  Same(ahead, late_sound, late_sound_index, "Sound that begins late");

  // The sound of a range begins with the frame that begins nearest the range's first picture: with 300
  // ticks of the sound before the movie's start that is the first frame, and with 600 the second.
  for (const uint64_t before_start : {300u, 600u}) {
    const fs::path primed = Variant(directory, working, "primed-" + std::to_string(before_start), [&](Fixture& f) {
      In(In(TrackOf(f.movie, "soun"), "edts"), "elst").payload = Words({0, 1, 12000, before_start, 0x10000});
    });
    const auto nearest = PlanMp4Splice(primed, IndexOf(primed), {{0, kSecond}}, {});
    Check(
        nearest.ok() && nearest->pieces[0].audio_first == (before_start == 300 ? 0 : 1),
        "the frame nearest a range's first picture");
  }

  // Ranges of one picture each: the first gets two frames of sound and the second one.
  const Cut single = CutTo(
      working, reference, {{0, kSecond / 30}, {kSecond, kSecond + kSecond / 30}}, {}, directory / "single-cut.mp4");
  Check(single.plan.pieces[0].video_count == 1 && single.plan.pieces[1].video_count == 1, "ranges of one picture");
  Check(single.plan.pieces[0].audio_count == 2 && single.plan.pieces[1].audio_count == 1, "the sound of one picture");
  Same(single, working, reference, "Ranges of one picture");

  // Sound frames of one byte each: the second range's one frame is one byte, and is copied.
  const fs::path tiny = Variant(directory, working, "one-byte-frames", [](Fixture& fixture) {
    Node& sound = TrackOf(fixture.movie, "soun");
    const uint64_t frames = Number(Table(sound, "stsz").payload, 8, 4);
    const uint64_t first = Number(Table(sound, "stco").payload, 8, 4);
    Table(sound, "stsz").payload = Words({0, 1, frames});
    Table(sound, "stsc").payload = Words({0, 1, 1, frames, 1});
    Table(sound, "stco").payload = Words({0, 1, first});
  });
  const Mp4Index tiny_index = IndexOf(tiny);
  const Cut tiny_cut = CutTo(
      tiny,
      tiny_index,
      {{0, kSecond / 30}, {kSecond, kSecond + kSecond / 30}},
      {},
      directory / "one-byte-frames-cut.mp4");
  Check(tiny_cut.plan.pieces[1].audio_count == 1 && tiny_index.audio->size[0] == 1, "one frame of one byte");
  Same(tiny_cut, tiny, tiny_index, "Sound frames of one byte", false);

  // Samples that lie one after another are read as one stretch, 4 MiB at a time. Here four sound frames
  // of 1.5 MiB each are such a stretch: their bytes stand in a box of their own before the index.
  if (!encoded) {
    const uint64_t frame_bytes = uint64_t{3} << 19;
    Fixture bulky = Load(working);
    const uint64_t bulk_at = bulky.before.size() + 8;
    std::string bulk(5 * frame_bytes, '\0');
    uint32_t state = 12345;
    for (char& byte : bulk) {
      state = state * 1664525u + 1013904223u;
      byte = static_cast<char>(state >> 24);
    }
    bulky.before += Boxed("free", bulk);
    Node& sound = TrackOf(bulky.movie, "soun");
    Table(sound, "stts").payload = Words({0, 1, 5, 1024});
    Table(sound, "stsz").payload = Words({0, frame_bytes, 5});
    Table(sound, "stsc").payload = Words({0, 1, 1, 5, 1});
    Table(sound, "stco").payload = Words({0, 1, bulk_at});
    const fs::path stretched = directory / "long-stretch.mp4";
    Save(bulky, stretched);
    const Mp4Index stretched_index = IndexOf(stretched);
    const Cut long_cut = CutTo(stretched, stretched_index, {{0, kSecond}}, {}, directory / "long-stretch-cut.mp4");
    Check(
        long_cut.plan.pieces[0].audio_first == 1 && long_cut.plan.pieces[0].audio_count == 4, "four frames of 1.5 MiB");
    Same(long_cut, stretched, stretched_index, "A stretch longer than one read");
  }

  // How a cut is laid out: pictures up to the one that brings them to half a second, then the sound
  // that begins under them, and so on; after a range's last pictures, the rest of its sound. A second
  // of this stream is 15 pictures, the 24 frames that begin in their half second, 15 pictures, and 23.
  const Cut second = CutTo(working, reference, {{kSecond, 2 * kSecond}}, {}, directory / "layout-cut.mp4");
  Fixture laid = Load(second.path);
  const auto chunks_of = [](Fixture& fixture, const char* handler) {
    return Table(TrackOf(fixture.movie, handler), "stsc").payload;
  };
  Check(chunks_of(laid, "vide") == Words({0, 1, 1, 15, 1}), "pictures in chunks of half a second");
  Check(chunks_of(laid, "soun") == Words({0, 2, 1, 24, 1, 2, 23, 1}), "sound in chunks under its pictures");
  const Mp4Index laid_index = IndexOf(second.path);
  const auto end_of = [](const Mp4SampleTable& table, size_t sample) {
    return table.offset[sample] + table.size[sample];
  };
  Check(
      laid_index.audio->offset[0] == end_of(laid_index.video, 14) &&
          laid_index.video.offset[15] == end_of(*laid_index.audio, 23) &&
          laid_index.audio->offset[24] == end_of(laid_index.video, 29) &&
          end_of(*laid_index.audio, 46) == fs::file_size(second.path),
      "pictures, their sound, pictures, their sound");
  // A chunk ends with the picture that brings it to half a second, not before: here the fifteenth
  // picture ends a tick short of it.
  const fs::path short_tick = Variant(directory, working, "short-tick", [](Fixture& fixture) {
    Table(TrackOf(fixture.movie, "vide"), "stts").payload = Words({0, 3, 14, 512, 1, 511, 345, 512});
  });
  const Cut edge = CutTo(short_tick, IndexOf(short_tick), {{0, kSecond}}, {}, directory / "short-tick-cut.mp4");
  Fixture edge_boxes = Load(edge.path);
  Check(edge.plan.pieces[0].video_count == 31, "A second of pictures that are a tick short");
  Check(chunks_of(edge_boxes, "vide") == Words({0, 2, 1, 16, 1, 2, 15, 1}), "a chunk reaches half a second");
}

// HEVC: a stream of 360 pictures whose first key picture is an IDR picture.
void Hevc(const fs::path& directory, const fs::path& working, const fs::path& source) {
  const Mp4Index index = IndexOf(source);
  Check(index.codec == Mp4Index::Codec::kHevc && index.nal_length_size == 4 && index.width == 160, "the HEVC index");
  Check(index.video.samples() == 360 && index.video.sync.size() == 36, "the HEVC fixture's samples");
  // x265 codes its first key picture as an IDR picture and, with an open group of pictures, the later
  // ones as CRA; the stream written by hand has it so.
  const auto slice = [&](const fs::path& path, const Mp4Index& of, size_t sample) {
    for (const int type : UnitTypes(path, of, sample))
      if (type < 32)
        return type;
    return -1;
  };
  Check(
      slice(source, index, 0) == 19 || slice(source, index, 0) == 20,
      "The HEVC fixture does not begin with an IDR picture");
  const bool has_cra = slice(source, index, 10) == 21;
  if (!has_cra)
    std::cout << "NOTE: this host's libx265 codes every key picture as an IDR picture; starting on IDR pictures "
                 "alone could not be told from starting on any key picture\n";

  Check(index.reorder_depth == 0, "The HEVC fixture's parameter set does not hold pictures back");
  if (encoded)
    Check(SeenOf(source).held_back == 0, "libavcodec reads the parameter set otherwise");

  const std::vector<SpliceRange> ranges = {
      {4 * kSecond + 100 * kMillisecond, 5 * kSecond},
      {700 * kMillisecond, kSecond},
      {9 * kSecond, 9500 * kMillisecond}};
  // A range begins on an IDR picture: every decoder takes one after a join. Here that is the stream's
  // first picture for every range, where the later key pictures are CRA pictures.
  const Cut closed = CutTo(source, index, ranges, {}, directory / "hevc-closed.mp4");
  Same(closed, source, index, "HEVC");
  Check(!closed.plan.whole_groups, "a stream that holds no picture back is cut after any picture");
  for (const auto& piece : closed.plan.pieces) {
    const int type = slice(source, index, static_cast<size_t>(piece.video_first));
    Check(type == 19 || type == 20, "an HEVC range starts on an IDR picture");
  }
  if (has_cra)
    Check(
        closed.plan.pieces[0].video_first == 0 && closed.plan.pieces[0].video_count == 150 &&
            closed.plan.pieces[1].video_first == 0 && closed.plan.pieces[1].video_count == 30 &&
            closed.plan.pieces[2].video_first == 0 && closed.plan.pieces[2].video_count == 285,
        "back to the one IDR picture");
  const Mp4Index closed_index = IndexOf(closed.path);
  size_t at = 0;
  for (const auto& piece : closed.plan.pieces) {
    Check(piece.end_of_sequence, "each HEVC range is closed");
    for (int64_t i = 0; i < piece.video_count; ++i, ++at)
      Check(
          (UnitTypes(closed.path, closed_index, at).back() == 36) == (i + 1 == piece.video_count),
          "an end of sequence after a range's last picture and nowhere else");
  }

  // Asked to, a range begins on the key picture before it, whatever kind that is. It is closed all the same.
  SpliceOptions any;
  any.idr_only = false;
  const Cut on_keys = CutTo(source, index, ranges, any, directory / "hevc-keys.mp4");
  Same(on_keys, source, index, "HEVC from any key picture");
  Check(
      on_keys.plan.pieces[0].video_first == 120 && on_keys.plan.pieces[0].video_count == 30 &&
          on_keys.plan.pieces[1].video_first == 20 && on_keys.plan.pieces[2].video_first == 270,
      "HEVC starts on any key picture where it is asked to");
  for (const auto& piece : on_keys.plan.pieces)
    Check(piece.end_of_sequence, "each HEVC range from a key picture is closed");

  // A range that ends a picture or two after a key picture, and then a range that begins at that key
  // picture again: when the second begins, a decoder still holds the first one's last pictures, and
  // they have the picture order counts of the second one's first pictures. FFmpeg 8's decoder then
  // drops a first picture that is no IDR picture, end of sequence or not; an IDR picture clears what
  // it holds. So these ranges go back to an IDR picture, and their cut decodes picture for picture:
  // at the stream's first picture, which is one, and at a later key picture, which here is none.
  const int64_t key = index.video.presentation_ns(120);
  const Cut again = CutTo(
      source,
      index,
      {{0, 50 * kMillisecond}, {0, kSecond / 2}, {key, key + 50 * kMillisecond}, {key, key + kSecond / 2}},
      {},
      directory / "hevc-again.mp4");
  Same(again, source, index, "A range that begins where the one before it began");
  Check(
      again.plan.pieces[0].video_first == 0 && again.plan.pieces[0].video_count == 2 &&
          again.plan.pieces[1].video_first == 0 && again.plan.pieces[1].video_count == 15,
      "a range repeated at the stream's first picture");
  for (const size_t piece : {size_t{2}, size_t{3}}) {
    const int type = slice(source, index, static_cast<size_t>(again.plan.pieces[piece].video_first));
    Check(type == 19 || type == 20, "a range repeated at a later key picture starts on an IDR picture");
  }

  // A cut of a cut: a range that ends where an earlier cut closed a range is not closed twice.
  const size_t end = static_cast<size_t>(closed.plan.pieces[0].video_count) - 1;
  const int64_t first_end = closed.plan.range_at_ns[1];
  const Cut twice = CutTo(
      closed.path,
      closed_index,
      {{0, first_end}, {first_end, first_end + 100 * kMillisecond}},
      {},
      directory / "hevc-twice.mp4");
  Check(
      !twice.plan.pieces[0].end_of_sequence && twice.plan.pieces[1].end_of_sequence, "a range that is closed already");
  Same(twice, closed.path, closed_index, "A cut of a cut");
  const Mp4Index twice_index = IndexOf(twice.path);
  Check(twice_index.video.size[end] == closed_index.video.size[end], "the closed range keeps its one unit");
  Check(UnitTypes(twice.path, twice_index, end).back() == 36, "the unit is still there");
  // A sample that is the unit and nothing else is closed already. One a byte shorter is not, whatever
  // byte stands before it: here the one that would complete the unit. Picture 9 ends the first chunk
  // of the working file, so its size can change without moving another sample.
  for (const uint32_t size : {6u, 5u}) {
    std::string bytes = ReadFile(working);
    bytes.replace(IndexOf(working).video.offset[9] + size - 6, 6, "\0\0\0\x02\x48\x01"s);
    const fs::path stub = directory / ("hevc-stub-" + std::to_string(size) + "-bytes.mp4");
    WriteFile(stub, bytes);
    const fs::path sized = Variant(directory, stub, "hevc-stub-" + std::to_string(size), [&](Fixture& fixture) {
      Put(&Table(TrackOf(fixture.movie, "vide"), "stsz").payload, 12 + 4 * 9, size, 4);
    });
    const Mp4Index stub_index = IndexOf(sized);
    const auto stub_plan = PlanMp4Splice(sized, stub_index, {{0, stub_index.video.presentation_ns(10)}}, {});
    Check(stub_plan.ok() && stub_plan->pieces[0].video_count == 10, "A range that ends with a very short sample");
    Check(stub_plan->pieces[0].end_of_sequence == (size == 5), "Which very short sample is a closed range's end");
  }

  // The same stream under the name that lets parameter sets travel in the stream.
  const fs::path renamed = Variant(directory, working, "hevc-hev1", [](Fixture& fixture) {
    Table(TrackOf(fixture.movie, "vide"), "stsd").payload.replace(12, 4, "hev1");
  });
  Check(IndexOf(renamed).codec == Mp4Index::Codec::kHevc, "an hev1 sample entry");
  // Without its parameter sets in the description it is refused. The record lists them in arrays, each
  // a type and its units; here it is taken apart, changed and put together again.
  struct Array {
    char head;
    std::vector<std::string> units;
  };
  const auto with_arrays = [&](const std::string& name, const std::function<void(std::vector<Array>&)>& edit) {
    return Variant(directory, working, name, [&](Fixture& fixture) {
      std::string& stsd = Table(TrackOf(fixture.movie, "vide"), "stsd").payload;
      const auto [place, size] = InEntry(stsd, "hvcC");
      const std::string record = stsd.substr(place + 8, size - 8);
      std::vector<Array> arrays;
      size_t next = 23;
      for (uint64_t left = Number(record, 22, 1); left > 0; --left) {
        Array array{record[next], {}};
        const size_t units = Number(record, next + 1, 2);
        next += 3;
        for (size_t unit = 0; unit < units; ++unit) {
          const size_t length = Number(record, next, 2);
          array.units.push_back(record.substr(next + 2, length));
          next += 2 + length;
        }
        arrays.push_back(array);
      }
      edit(arrays);
      std::string rebuilt = record.substr(0, 22) + Big(arrays.size(), 1);
      for (const Array& array : arrays) {
        rebuilt += array.head + Big(array.units.size(), 2);
        for (const std::string& unit : array.units)
          rebuilt += Big(unit.size(), 2) + unit;
      }
      SetInEntry(&stsd, "hvcC", rebuilt + record.substr(next));
    });
  };
  const auto precondition = absl::StatusCode::kFailedPrecondition;
  const char* no_sets = "has video whose parameter sets are not in its sample description";
  const auto type_of = [](const Array& array) { return array.head & 0x3f; };
  // Taken apart and put together unchanged, the record is the fixture's, and holds the three sets.
  const Mp4Index rebuilt_index = IndexOf(with_arrays("hevc-all-sets", [](std::vector<Array>&) {}));
  Check(rebuilt_index.codec_configuration == index.codec_configuration, "The HEVC record as the test rebuilds it");
  Check(rebuilt_index.video.samples() == 360, "HEVC with its three sets");
  // In another order they are the same sets.
  Check(
      IndexOf(with_arrays(
                  "hevc-sets-reversed", [](std::vector<Array>& arrays) { std::reverse(arrays.begin(), arrays.end()); }))
              .video.samples() == 360,
      "HEVC with its sets in another order");
  RefusedRead(
      with_arrays("hevc-no-sets", [](std::vector<Array>& arrays) { arrays.clear(); }),
      precondition,
      no_sets,
      "HEVC without parameter sets");
  // The video, the sequence and the picture parameter set: each has to be there, and an array that
  // names one and holds none does not count.
  for (const int type : {32, 33, 34}) {
    const std::string name = "hevc-set-" + std::to_string(type);
    RefusedRead(
        with_arrays(
            name + "-absent",
            [&](std::vector<Array>& arrays) {
              const auto absent =
                  std::remove_if(arrays.begin(), arrays.end(), [&](const Array& a) { return type_of(a) == type; });
              Check(absent != arrays.end(), "The HEVC fixture's record lacks a parameter set");
              arrays.erase(absent, arrays.end());
            }),
        precondition,
        no_sets,
        "HEVC without parameter set " + std::to_string(type));
    RefusedRead(
        with_arrays(
            name + "-empty",
            [&](std::vector<Array>& arrays) {
              for (Array& array : arrays)
                if (type_of(array) == type)
                  array.units.clear();
            }),
        precondition,
        no_sets,
        "HEVC with an empty array for parameter set " + std::to_string(type));
  }
  RefusedRead(
      Variant(
          directory,
          working,
          "hevc-three-byte-lengths",
          [&](Fixture& fixture) {
            std::string& stsd = Table(TrackOf(fixture.movie, "vide"), "stsd").payload;
            stsd[InEntry(stsd, "hvcC").first + 8 + 21] = 2;
          }),
      absl::StatusCode::kDataLoss,
      "states a NAL unit length of three bytes",
      "HEVC with three-byte lengths");

  // A track whose first key picture is not listed has no place to start an early range.
  const fs::path headless = Variant(directory, working, "hevc-headless", [](Fixture& fixture) {
    std::string& sync = Table(TrackOf(fixture.movie, "vide"), "stss").payload;
    sync = Words({0, 35}) + sync.substr(12);
  });
  const Mp4Index headless_index = IndexOf(headless);
  Check(headless_index.video.sync.front() == 10, "The headless HEVC fixture");
  Refused(
      PlanMp4Splice(headless, headless_index, {{0, kSecond / 4}}, any).status(),
      precondition,
      "Range 1 (00:00:00.000 to 00:00:00.250) has no key frame at or before its start",
      "No key picture before a range");
  Refused(
      PlanMp4Splice(headless, headless_index, {{0, kSecond / 4}}, {}).status(),
      precondition,
      "Range 1 (00:00:00.000 to 00:00:00.250) has no IDR picture at or before its start",
      "No IDR picture before a range at the start");
  Check(PlanMp4Splice(headless, headless_index, {{kSecond / 2, kSecond}}, any).ok(), "A later range of the same file");
  if (has_cra)
    Refused(
        PlanMp4Splice(headless, headless_index, {{kSecond / 2, kSecond}}, {}).status(),
        precondition,
        "Range 1 (00:00:00.500 to 00:00:01.000) has no IDR picture at or before its start",
        "No IDR picture before a range");
}

// What a range may start on is read from a sample's first slice, behind whatever units stand before
// it. Streams written by hand: no encoder here writes these shapes.
void Units(const fs::path& directory) {
  const auto precondition = absl::StatusCode::kFailedPrecondition;
  using Before = std::vector<std::pair<int, size_t>>;
  SpliceOptions any;
  any.idr_only = false;
  const auto made = [&](const std::string& name, const test::SyntheticMp4& shape) {
    const fs::path path = directory / (name + ".mp4");
    WriteFile(path, test::MakeSyntheticMp4(shape));
    return path;
  };
  // The picture a range starts on that is wanted from a little after a picture.
  const auto first_of = [&](const fs::path& path, size_t picture, const SpliceOptions& options) {
    const Mp4Index index = IndexOf(path);
    const int64_t at = index.video.presentation_ns(picture) + kMillisecond;
    const auto plan = PlanMp4Splice(path, index, {{at, at + 100 * kMillisecond}}, options);
    Check(plan.ok(), path.string() + ": " + plan.status().ToString());
    return plan->pieces[0].video_first;
  };

  // H.264: an IDR slice every 30 pictures. The one at 30 stands behind an access unit delimiter, both
  // parameter sets, supplemental information, a unit of the unspecified type 0 and filler data.
  test::SyntheticMp4 h264;
  h264.pictures = 90;
  h264.sound = false;
  h264.slice = [](uint32_t picture) { return picture % 30 == 0 ? 5 : 1; };
  h264.before = [](uint32_t picture) {
    return picture == 30 ? Before{{9, 1}, {7, 4}, {8, 2}, {6, 10}, {0, 3}, {12, 2}} : Before{};
  };
  const fs::path behind = made("units-h264", h264);
  Check(
      UnitTypes(behind, IndexOf(behind), 30) == std::vector<int>({9, 7, 8, 6, 0, 12, 5}),
      "The units of the H.264 stream written by hand");
  Check(first_of(behind, 35, {}) == 30 && first_of(behind, 65, {}) == 60, "An IDR slice behind other units");

  // H.264 whose first sync sample is no IDR picture: before it there is nothing to go back to.
  test::SyntheticMp4 headless;
  headless.pictures = 90;
  headless.sound = false;
  headless.slice = [](uint32_t picture) { return picture == 30 ? 5 : 1; };
  headless.sync = {0, 30};
  const fs::path no_idr = made("units-h264-headless", headless);
  Refused(
      PlanMp4Splice(no_idr, IndexOf(no_idr), {{0, kSecond / 2}}, {}).status(),
      precondition,
      "Range 1 (00:00:00.000 to 00:00:00.500) has no IDR picture at or before its start",
      "A first sync sample that is no IDR picture");
  Check(first_of(no_idr, 40, {}) == 30, "The IDR picture after such a start");

  // HEVC: IDR pictures of both kinds at 0, 100 and 200, clean random access pictures at the other tens.
  // Before the slices at 0 and 100 stand an access unit delimiter, the three parameter sets and
  // supplemental information, as in a stream that carries its sets; at 200 a unit that is its two
  // header bytes and nothing more.
  test::SyntheticMp4 hevc;
  hevc.hevc = true;
  hevc.pictures = 300;
  hevc.sound = false;
  hevc.slice = [](uint32_t picture) {
    return picture % 10 != 0 ? 1 : picture == 0 || picture == 200 ? 19 : picture == 100 ? 20 : 21;
  };
  hevc.before = [](uint32_t picture) {
    if (picture == 0 || picture == 100)
      return Before{{35, 1}, {32, 3}, {33, 3}, {34, 3}, {39, 5}};
    return picture == 200 ? Before{{41, 0}} : Before{};
  };
  const fs::path sets = made("units-hevc", hevc);
  const Mp4Index sets_index = IndexOf(sets);
  Check(
      UnitTypes(sets, sets_index, 100) == std::vector<int>({35, 32, 33, 34, 39, 20}) &&
          UnitTypes(sets, sets_index, 200) == std::vector<int>({41, 19}),
      "The units of the HEVC stream written by hand");
  Check(
      first_of(sets, 55, {}) == 0 && first_of(sets, 155, {}) == 100 && first_of(sets, 255, {}) == 200,
      "HEVC IDR pictures of both kinds, behind other units");
  // A range that is wanted from an IDR picture stays on it, and one from the picture before it goes back.
  Check(first_of(sets, 100, {}) == 100 && first_of(sets, 99, {}) == 0, "An HEVC range at an IDR picture");
  Check(
      first_of(sets, 55, any) == 50 && first_of(sets, 155, any) == 150 && first_of(sets, 105, any) == 100,
      "HEVC's other key pictures, where a range may start on any");
  // A unit of one byte is no HEVC unit: here the delimiter of picture 100 cut down to its first byte,
  // with the parameter set after it made as much longer, so that the units still fill the sample.
  std::string bytes = ReadFile(sets);
  const size_t place = sets_index.video.offset[100];
  Check(bytes.substr(place, 6) == "\0\0\0\x03\x46\x01"s, "The HEVC stream's picture 100 does not begin as expected");
  bytes.replace(place, 16, "\0\0\0\x01\x46"s + "\0\0\0\x07\x40\x01"s + "filler"s.substr(0, 5));
  const fs::path stub = directory / "units-hevc-one-byte.mp4";
  WriteFile(stub, bytes);
  const int64_t later = sets_index.video.presentation_ns(155);
  Refused(
      PlanMp4Splice(stub, IndexOf(stub), {{later, later + kSecond / 10}}, {}).status(),
      absl::StatusCode::kDataLoss,
      stub.string() + " has a video sample that is not a sequence of NAL units",
      "An HEVC unit of one byte");
  // Where a range may start on any key picture, none is read: the same range is planned.
  Check(
      PlanMp4Splice(stub, IndexOf(stub), {{later, later + kSecond / 10}}, any).ok(),
      "A key picture's units are not read where any starts a range");

  // HEVC without an IDR picture: nothing starts a range, unless any key picture may.
  test::SyntheticMp4 open;
  open.hevc = true;
  open.pictures = 90;
  open.sound = false;
  open.slice = [](uint32_t picture) { return picture % 10 == 0 ? 21 : 1; };
  const fs::path cra = made("units-hevc-open", open);
  Check(first_of(cra, 35, any) == 30, "HEVC without an IDR picture starts on its key pictures, where it may");
  Refused(
      PlanMp4Splice(cra, IndexOf(cra), {{kSecond, 2 * kSecond}}, {}).status(),
      precondition,
      "Range 1 (00:00:01.000 to 00:00:02.000) has no IDR picture at or before its start",
      "HEVC without an IDR picture");
  // The same stream without its sync table, and with pictures that begin half a second into the movie:
  // a range from the movie's start begins on the first picture, and one from inside a picture on that
  // picture.
  const fs::path every = Variant(directory, cra, "units-hevc-every", [](Fixture& fixture) {
    Node& video = TrackOf(fixture.movie, "vide");
    Table(video, "stss").type = "free";
    In(In(video, "edts"), "elst").payload = Words({0, 2, 500, 0xffffffff, 0x10000, 3000, 0, 0x10000});
  });
  const Mp4Index every_index = IndexOf(every);
  const auto early = PlanMp4Splice(every, every_index, {{0, kSecond}, {kSecond + kMillisecond, 2 * kSecond}}, any);
  Check(early.ok(), early.status().ToString());
  Check(early->pieces[0].video_first == 0 && early->pieces[0].video_count == 15, "From before the first picture");
  Check(early->pieces[1].video_first == 15 && early->pieces[1].video_count == 30, "From inside a picture");
}

// B pictures behind an index that hides them, as the masters of an older pipeline have them: x265
// codes I P B P B with an IDR picture every 15 pictures, each B picture decoded after the P picture
// it is shown before, and the index is rewritten by hand to say what those masters' indexes say:
// times in the samples' order, with no offsets at all, or with each picture's offset its own
// duration. A decoder shows the pictures in the stream's order whatever the index says, so a range
// that ended with a P picture would lack the B picture shown before it. Cut in whole groups, every
// picture a decoder shows of the cut is the picture it shows of the source at that place.
void HiddenOrder(const fs::path& directory) {
  const fs::path honest = directory / "b-pictures.mp4";
  Encode(
      honest,
      {"-c:v",
       "libx265",
       "-preset",
       "ultrafast",
       "-tag:v",
       "hvc1",
       "-x265-params",
       "bframes=1:b-adapt=0:b-pyramid=0:keyint=15:min-keyint=15:scenecut=0:open-gop=0:log-level=error"});
  // As ffmpeg writes it, the index says in which order the pictures are shown, and the file is refused.
  RefusedRead(
      honest,
      absl::StatusCode::kFailedPrecondition,
      "presents its pictures in another order than it decodes them (B frames), which the splice does not take",
      "B pictures with an index that shows them");
  for (const bool with_offsets : {false, true}) {
    const std::string name = with_offsets ? "hidden-by-offsets" : "hidden-without-offsets";
    const fs::path source = Variant(directory, honest, name, [&](Fixture& fixture) {
      Node& video = TrackOf(fixture.movie, "vide");
      auto& tables = Tables(video).inside;
      const auto offsets = std::find_if(tables.begin(), tables.end(), [](const Node& t) { return t.type == "ctts"; });
      Check(offsets != tables.end(), "The B picture fixture states no composition offsets");
      // Every picture lasts 512 ticks: an offset of that for each, or no offsets; and an edit that
      // begins where the first picture is then presented.
      if (with_offsets)
        offsets->payload = Words({0, 1, 360, 512});
      else
        tables.erase(offsets);
      std::string& edit = In(In(video, "edts"), "elst").payload;
      Check(Number(edit, 0, 4) == 0 && Number(edit, 4, 4) == 1, "The B picture fixture's edit is not one narrow edit");
      Put(&edit, 12, with_offsets ? 512 : 0, 4);
    });
    const Mp4Index index = IndexOf(source);
    Check(index.video.samples() == 360 && index.video.sync.size() == 24, "The hidden fixture's samples");
    Check(index.video.composition_offset.empty() == !with_offsets, "The hidden fixture's offsets");
    Check(index.video.presentation_ns(0) == 0, "The hidden fixture's first picture");
    Check(index.reorder_depth == 1, "The parameter set of a stream with B pictures");
    const Seen& seen = SeenOf(source);
    Check(seen.held_back == 1, "libavcodec reads the parameter set of a stream with B pictures otherwise");
    Check(seen.pictures.size() == 360, "The hidden fixture is not 360 pictures to a decoder");
    // In each group of 15 the samples are I, then seven times P and the B shown before it: the odd
    // ones P, the even ones B. These ranges end, by their times, on the P pictures 5 and 11 of a
    // group, on a B picture, and at a group's end.
    const auto at = [&](size_t picture) { return index.video.presentation_ns(picture); };
    const std::vector<SpliceRange> ranges = {
        {at(120) + kMillisecond, at(126)}, {at(30), at(42)}, {at(200), at(204)}, {at(300), at(315)}};
    const Cut cut = CutTo(source, index, ranges, {}, directory / (name + "-cut.mp4"));
    Check(cut.plan.whole_groups, "A stream with hidden B pictures is cut in whole groups");
    const std::vector<std::pair<int64_t, int64_t>> whole = {{120, 15}, {30, 15}, {195, 15}, {300, 15}};
    for (size_t i = 0; i < whole.size(); ++i)
      Check(
          cut.plan.pieces[i].video_first == whole[i].first && cut.plan.pieces[i].video_count == whole[i].second,
          "Range " + std::to_string(i + 1) + " of a stream with hidden B pictures is not its whole groups");
    Same(cut, source, index, "A stream whose index hides its B pictures");
  }
}

// What an HEVC stream's sequence parameter sets say of the pictures a decoder may hold back to show
// them later. Sets written by hand, field by field: no encoder here writes most of these shapes.
void ParameterSets(const fs::path& directory) {
  int number = 0;
  const auto read = [&](const std::vector<test::SyntheticSps>& sets) {
    test::SyntheticMp4 shape;
    shape.hevc = true;
    shape.pictures = 30;
    shape.sound = false;
    shape.sequence_sets = sets;
    const fs::path path = directory / ("sets-" + std::to_string(++number) + ".mp4");
    WriteFile(path, test::MakeSyntheticMp4(shape));
    return path;
  };
  const auto depth = [&](const test::SyntheticSps& set) { return IndexOf(read({set})).reorder_depth; };
  test::SyntheticSps set;
  Check(depth(set) == 0, "A set that lets no picture be held back");
  for (const uint32_t held : {1u, 2u, 5u, 15u}) {
    set.reorder = {held};
    Check(depth(set) == held, "A set whose reorder depth is " + std::to_string(held));
  }
  // With sub-layers, the most any of them states; where the set states the highest alone, that one's.
  set.reorder = {0, 5};
  Check(depth(set) == 5, "The second of two sub-layers");
  set.reorder = {0, 2, 1};
  Check(depth(set) == 2, "The most of three sub-layers");
  set.reorder = {3, 0, 0};
  Check(depth(set) == 3, "The first of three sub-layers");
  set.each_sub_layer = false;
  set.reorder = {7, 7, 1};
  Check(depth(set) == 1, "The highest sub-layer alone");
  set.each_sub_layer = true;
  // Sub-layers that state a profile or a level of their own: what follows them is still found.
  for (const uint32_t profiles : {0u, 1u, 2u, 3u})
    for (const uint32_t levels : {0u, 1u, 2u, 3u}) {
      set.reorder = {0, 0, 4};
      set.sub_layer_profiles = profiles;
      set.sub_layer_levels = levels;
      Check(depth(set) == 4, "Sub-layers with profiles and levels of their own");
    }
  // A cropping window, and each chroma format: the format with planes of their own has a flag more.
  set = {};
  set.reorder = {1};
  set.conformance_window = true;
  Check(depth(set) == 1, "A set with a cropping window");
  for (const uint32_t chroma : {0u, 1u, 2u, 3u}) {
    set = {};
    set.reorder = {2};
    set.chroma_format = chroma;
    Check(depth(set) == 2, "A set of chroma format " + std::to_string(chroma));
  }
  // Between the sub-layers' flags and their profiles stand as many bits as fill the flags up to eight
  // pairs. The numbers after them are in a code that falls back into step, so most sets read the same
  // with a few bits more or fewer passed over; with the chroma format that has a flag of its own
  // these do not.
  for (const std::vector<uint32_t>& sub_layers : {std::vector<uint32_t>{0, 5}, std::vector<uint32_t>{0, 0, 4}}) {
    set = {};
    set.reorder = sub_layers;
    set.chroma_format = 3;
    Check(depth(set) == sub_layers.back(), "Sub-layers and planes of their own");
  }
  // A unit holds a 3 after two zero bytes that is no payload. A 3 elsewhere is payload: one that the
  // payload has after two zero bytes, behind the 3 that guards them; after three zero bytes, of which
  // the second is guarded; after one zero byte, at the set's start and later; and after none.
  const auto with_bytes = [&](uint32_t held, const std::string& bytes, const std::string& what) {
    set.reorder = {held};
    Check(test::MakeSyntheticSps(set).find(bytes) != std::string::npos, "The fixture of " + what);
    Check(depth(set) == held, what);
  };
  set = {};
  set.compatibility = 0x60000003;
  with_bytes(6, "\x60\0\0\x03\x03\x90"s, "A set whose payload holds two zero bytes and a 3");
  set.compatibility = 0x00000003;
  with_bytes(5, "\x01\0\0\x03\0\x03\x90"s, "A set whose payload holds three zero bytes and a 3");
  set.compatibility = 0x60ff0003;
  with_bytes(4, "\x60\xff\0\x03\x90"s, "A set whose payload holds one zero byte and a 3");
  set.compatibility = 0x60ff0300;
  with_bytes(3, "\x60\xff\x03\0\x90"s, "A set whose payload holds a 3 after no zero byte");
  set = {};
  set.nesting = false;
  set.profile = 3;
  with_bytes(2, "\x42\x01\0\x03\x60"s, "A set that begins with a zero byte and a 3");

  // A set of another layer is not the stream a player decodes. Of several sets, the most counts.
  test::SyntheticSps one, three, other;
  one.reorder = {1};
  three.reorder = {3};
  for (const uint32_t layer : {1u, 32u, 63u}) {
    other.reorder = {4};
    other.layer = layer;
    Check(depth(other) == 0, "A set of layer " + std::to_string(layer));
    Check(IndexOf(read({one, other})).reorder_depth == 1, "A set of another layer beside the stream's own");
  }
  Check(IndexOf(read({one, three})).reorder_depth == 3, "Two sets, the second the larger");
  Check(IndexOf(read({three, one})).reorder_depth == 3, "Two sets, the first the larger");

  // A set that ends before what is read of it is a damaged file. What is read ends in the set's last
  // byte but one: every shorter set is refused, and the set without its last byte is read.
  const auto damaged = absl::StatusCode::kDataLoss;
  const std::string whole = test::MakeSyntheticSps(one);
  test::SyntheticSps cut_short;
  for (size_t length = 2; length + 1 < whole.size(); ++length) {
    cut_short.raw = whole.substr(0, length);
    RefusedRead(
        read({cut_short}),
        damaged,
        "has an index that holds a sequence parameter set that ends early",
        "A set of " + std::to_string(length) + " bytes");
  }
  cut_short.raw = whole.substr(0, whole.size() - 1);
  Check(depth(cut_short) == 1, "A set without its last byte");
  cut_short.raw = whole.substr(0, 1);
  RefusedRead(read({cut_short}), damaged, "has an index that ends inside one of its boxes", "A set of one byte");
  // A number may have 31 zero bits before its one. The set's first numbers follow its profile and
  // level, which end with the eighteenth byte of this one: 31 zero bits, a one and 31 bits are a
  // number, after which the set ends early; 32 zero bits are none.
  Check(whole.size() > 18 && whole[17] == 93, "The set's level is not where the test expects it");
  cut_short.raw = whole.substr(0, 18) + "\0\0\0\x01\xff\xff\xff\xfe"s;
  RefusedRead(
      read({cut_short}),
      damaged,
      "has an index that holds a sequence parameter set that ends early",
      "A set with a number of 32 bits");
  cut_short.raw = whole.substr(0, 18) + "\0\0\0\0\x80\xff\xff\xff\xff"s;
  RefusedRead(
      read({cut_short}),
      damaged,
      "has an index that holds a sequence parameter set with a number the splice does not read",
      "A set with a number of more than 32 bits");
}

// A stream whose parameter set lets a decoder hold a picture back, as the masters of an older pipeline
// are: the track's times are in the samples' order, with no offsets at all, and only the parameter set
// says that a decoder shows the pictures in another order. Such a stream is cut in whole groups of
// pictures, from an IDR picture to the picture before a key picture: after any other picture, the one
// that is decoded after it and shown before it would be missing.
void WholeGroups(const fs::path& directory) {
  const auto made = [&](const std::string& name, const test::SyntheticMp4& shape) {
    const fs::path path = directory / (name + ".mp4");
    WriteFile(path, test::MakeSyntheticMp4(shape));
    return path;
  };
  using Pieces = std::vector<std::pair<int64_t, int64_t>>;
  const auto pieces_of = [](const SplicePlan& plan) {
    Pieces pieces;
    for (const auto& piece : plan.pieces)
      pieces.emplace_back(piece.video_first, piece.video_count);
    return pieces;
  };
  SpliceOptions any;
  any.idr_only = false;

  // An IDR picture every 15 pictures, 90 in all, with sound.
  test::SyntheticMp4 master;
  master.hevc = true;
  master.pictures = 90;
  master.slice = [](uint32_t picture) { return picture % 15 == 0 ? 19 : 1; };
  master.sequence_sets[0].reorder = {1};
  const fs::path source = made("groups", master);
  const Mp4Index index = IndexOf(source);
  Check(index.reorder_depth == 1 && index.video.composition_offset.empty(), "The index of a stream that reorders");
  const auto at = [&](size_t picture) { return index.video.presentation_ns(picture); };
  const std::vector<SpliceRange> ranges = {
      {at(20) + kMillisecond, at(22)}, // inside the second group: all of it
      {at(30), at(45)}, // the third group to its end: nothing more
      {at(50), at(61)}, // from the fourth group into the fifth: both
      {at(44), at(46)}, // the last picture of a group and the first of the next: both groups
      {at(80), at(85)}}; // in the last group: to the stream's end
  const Pieces whole = {{15, 15}, {30, 15}, {45, 30}, {30, 30}, {75, 15}};
  const Cut cut = CutTo(source, index, ranges, {}, directory / "groups-cut.mp4");
  Check(cut.plan.whole_groups, "The plan of a stream that reorders says how it is cut");
  Check(pieces_of(cut.plan) == whole, "Ranges of a stream that reorders are whole groups of pictures");
  // Each planned range runs from its first picture to the end of its last group: to where the next
  // group begins, and for the last range to the stream's end, three seconds in.
  const std::vector<int64_t> ends = {at(30), at(45), at(75), at(60), 3 * kSecond};
  for (size_t i = 0; i < whole.size(); ++i) {
    Check(
        cut.plan.ranges[i].start_ns == at(static_cast<size_t>(whole[i].first)) && cut.plan.ranges[i].end_ns == ends[i],
        "A planned range runs to the end of its last group");
    Check(cut.plan.pieces[i].end_of_sequence, "A range of whole groups is closed");
  }
  Same(cut, source, index, "Whole groups");
  // The sound follows the longer ranges: after the last one it is within half a frame of the video.
  Check(
      std::llabs(cut.plan.audio_duration_ns - cut.plan.duration_ns) <= kSecond * 512 / 48000,
      "The sound of a cut in whole groups");
  // A chapter in the part a range gained lies in that range.
  SpliceOptions titled;
  titled.chapters = {{at(28), "in the group's rest"}};
  const auto with_chapter = PlanMp4Splice(source, index, {ranges[0]}, titled);
  Check(
      with_chapter.ok() && with_chapter->chapters.size() == 1 && with_chapter->chapters[0].at_ns == at(28) - at(15),
      "A chapter after a range's wanted end, in its group");
  // Whatever is asked about key pictures: it is the stream that decides.
  const auto asked = PlanMp4Splice(source, index, ranges, any);
  Check(asked.ok() && asked->whole_groups && pieces_of(*asked) == whole, "Whole groups, from any key picture");

  // The same stream with a parameter set that holds no picture back is cut after any picture.
  test::SyntheticMp4 plain = master;
  plain.sequence_sets[0].reorder = {0};
  const fs::path in_order = made("groups-in-order", plain);
  const auto after_any = PlanMp4Splice(in_order, IndexOf(in_order), ranges, {});
  Check(
      after_any.ok() && !after_any->whole_groups &&
          pieces_of(*after_any) == Pieces({{15, 7}, {30, 15}, {45, 16}, {30, 16}, {75, 10}}),
      "A stream that holds no picture back is not cut in groups");

  // Key pictures of two kinds: an IDR picture every 45 pictures and a CRA picture at the other
  // fifteens. A stream that reorders begins on an IDR picture even where any key picture is asked for:
  // pictures decoded after another kind may be shown before it. It ends before a key picture of
  // either kind.
  test::SyntheticMp4 mixed = master;
  mixed.slice = [](uint32_t picture) { return picture % 45 == 0 ? 19 : picture % 15 == 0 ? 21 : 1; };
  const fs::path two_kinds = made("groups-two-kinds", mixed);
  const Mp4Index two_kinds_index = IndexOf(two_kinds);
  for (const SpliceOptions& options : {SpliceOptions{}, any}) {
    const auto plan =
        PlanMp4Splice(two_kinds, two_kinds_index, {{at(20) + kMillisecond, at(22)}, {at(50), at(61)}}, options);
    Check(
        plan.ok() && plan->whole_groups && pieces_of(*plan) == Pieces({{0, 30}, {45, 30}}),
        "A stream that reorders begins on IDR pictures alone");
  }
  // Without the reordering, that stream begins where it is asked to.
  mixed.sequence_sets[0].reorder = {0};
  const fs::path two_kinds_in_order = made("groups-two-kinds-in-order", mixed);
  const auto nearer =
      PlanMp4Splice(two_kinds_in_order, IndexOf(two_kinds_in_order), {{at(20) + kMillisecond, at(22)}}, any);
  Check(nearer.ok() && pieces_of(*nearer) == Pieces({{15, 7}}), "The same stream in order, from any key picture");

  // A track without a list of its key pictures says that every picture is one: there a range ends
  // where it is asked to, and begins on the IDR picture before it, which the samples are read for.
  const fs::path unlisted = Variant(directory, source, "groups-unlisted", [](Fixture& fixture) {
    Table(TrackOf(fixture.movie, "vide"), "stss").type = "free";
  });
  const Mp4Index unlisted_index = IndexOf(unlisted);
  Check(unlisted_index.video.every_sample_syncs && unlisted_index.reorder_depth == 1, "The unlisted fixture");
  const auto every = PlanMp4Splice(unlisted, unlisted_index, {{at(20) + kMillisecond, at(22)}}, {});
  Check(every.ok() && every->whole_groups && pieces_of(*every) == Pieces({{15, 7}}), "Groups of one picture each");
}

// Lengths of one and two bytes before the NAL units, which no encoder here writes: what a range starts
// on is still read, and the unit that closes an HEVC range is as much shorter.
void ShortLengths(const fs::path& directory) {
  const std::vector<SpliceRange> ranges = {{1500 * kMillisecond, 2 * kSecond}, {kSecond / 2, kSecond}};
  // The HEVC stream's one IDR picture is its first: from any key picture, two ranges begin on two.
  SpliceOptions any;
  any.idr_only = false;
  for (const int size : {1, 2}) {
    for (const bool hevc : {false, true}) {
      test::SyntheticMp4 shape;
      shape.hevc = hevc;
      shape.nal_length_size = size;
      if (!hevc) {
        // Every tenth picture is listed as a sync sample, and one in three of those is an IDR picture.
        shape.slice = [](uint32_t picture) { return picture % 30 == 0 ? 5 : 1; };
        for (uint32_t picture = 0; picture < 360; picture += 10)
          shape.sync.push_back(picture);
      }
      const std::string name = std::string(hevc ? "hevc" : "h264") + "-lengths-" + std::to_string(size);
      const fs::path source = directory / (name + ".mp4");
      WriteFile(source, test::MakeSyntheticMp4(shape));
      const Mp4Index index = IndexOf(source);
      Check(index.nal_length_size == size && index.video.sync.size() == 36, "the index of a stream with short lengths");
      const Cut cut = CutTo(source, index, ranges, any, directory / (name + "-cut.mp4"));
      Check(cut.plan.pieces[0].video_first == (hevc ? 40 : 30), "where a range starts with short lengths");
      Check(cut.plan.pieces[1].video_first == (hevc ? 10 : 0), "where another starts with short lengths");
      Check(cut.plan.pieces[0].end_of_sequence == hevc, "which range is closed with short lengths");
      Same(cut, source, index, "Short lengths");
      // The unit that closes an HEVC range is its length and two bytes: the cut's pictures are that
      // much larger than the pictures it copied, a range.
      const Mp4Index cut_index = IndexOf(cut.path);
      uint64_t copied = 0, held = 0;
      for (const size_t sample : Copied(cut.plan))
        copied += index.video.size[sample];
      for (const uint32_t bytes : cut_index.video.size)
        held += bytes;
      Check(
          held == copied + (hevc ? 2 * (static_cast<uint64_t>(size) + 2) : 0),
          "what closing a range adds with short lengths");
      if (hevc) {
        // An IDR picture is told from another key picture with short lengths too.
        const auto on_idr = PlanMp4Splice(source, index, ranges, {});
        Check(
            on_idr.ok() && on_idr->pieces[0].video_first == 0 && on_idr->pieces[1].video_first == 0,
            "where a range starts on an IDR picture with short lengths");
        // The cut's ranges are closed; cut again, the first is found closed.
        const auto twice = PlanMp4Splice(cut.path, cut_index, {{0, cut.plan.range_at_ns[1]}}, any);
        Check(twice.ok() && !twice->pieces[0].end_of_sequence, "a closed range is found closed with short lengths");
      }
    }
  }
}

// The unit that closes an HEVC range becomes part of the range's last sample, and a cut states a
// sample's size in 32 bits, as its source does. No picture is near that size; a file can say that one
// is, and here such a file is a hole. A range is closed where its last sample and the unit still fit
// 32 bits, and refused by name where they do not: written all the same, the size would wrap around
// and the cut's index would state a few bytes for a sample of four gigabytes.
void LargeSamples(const fs::path& directory) {
  const auto invalid = absl::StatusCode::kInvalidArgument;
  // Twenty pictures without sound, the index first: the last picture is the file's last bytes, so its
  // size is restated and the file made as long as that.
  const auto made = [&](bool hevc, uint64_t last_size, const std::string& name) {
    test::SyntheticMp4 shape;
    shape.hevc = hevc;
    shape.index_first = true;
    shape.pictures = 20;
    shape.sound = false;
    const fs::path plain = directory / (name + "-plain.mp4");
    WriteFile(plain, test::MakeSyntheticMp4(shape));
    const uint64_t last_at = IndexOf(plain).video.offset[19];
    const fs::path path = Variant(directory, plain, name, [&](Fixture& fixture) {
      std::string& sizes = Table(TrackOf(fixture.movie, "vide"), "stsz").payload;
      Put(&sizes, sizes.size() - 4, last_size, 4);
    });
    fs::resize_file(path, last_at + last_size);
    return path;
  };
  const std::vector<SpliceRange> all = {{0, kSecond}};
  const uint64_t widest = 0xffffffff, unit = 6;

  // The largest sample that takes the unit: the cut states it as the largest size there is.
  const fs::path fits = made(true, widest - unit, "large-sample-closed");
  const Mp4Index fits_index = IndexOf(fits);
  const auto closed = PlanMp4Splice(fits, fits_index, all, {});
  Check(closed.ok(), "The plan of a range whose last sample just takes the unit: " + closed.status().ToString());
  Check(
      closed->pieces.size() == 1 && closed->pieces[0].video_count == 20 && closed->pieces[0].end_of_sequence,
      "A range that ends with a very large sample is closed");
  // The write is stopped at its second question, when the index is written and no sample is: the
  // index is read back from a file made as long as the plan says the cut is.
  const fs::path cut = directory / "large-sample-closed-cut.mp4";
  const int fd = ::open(cut.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  Check(fd >= 0, "Cannot create " + cut.string());
  int asked = 0;
  const auto stopped = SpliceMp4(fits, fits_index, *closed, fd, [&] { return ++asked == 2; });
  ::close(fd);
  Check(absl::IsCancelled(stopped) && fs::file_size(cut) > 0, "A cut stopped after its index: " + stopped.ToString());
  fs::resize_file(cut, closed->bytes);
  const Mp4Index cut_index = IndexOf(cut);
  Check(cut_index.video.samples() == 20, "The cut of a very large sample holds its twenty pictures");
  for (size_t sample = 0; sample < 19; ++sample)
    Check(cut_index.video.size[sample] == fits_index.video.size[sample], "The sizes before a very large sample");
  Check(cut_index.video.size[19] == widest, "A very large sample and the unit are stated as one size");
  Check(
      cut_index.video.offset[19] + widest == closed->bytes && closed->bytes > (uint64_t{1} << 32),
      "A cut ends with its last sample, the unit in it");

  // One byte more, and the size has no room for the unit: the range is refused by its number, by a
  // plan and by a write that is handed such a plan. A range that ends before that sample is planned
  // as any other, and so is a plan that does not close the range.
  const fs::path over = made(true, widest - unit + 1, "large-sample-refused");
  const Mp4Index over_index = IndexOf(over);
  const std::string too_large =
      " ends with a picture too large for the 6 bytes that close an HEVC range: a cut states a sample's size in 32 "
      "bits";
  Refused(PlanMp4Splice(over, over_index, all, {}).status(), invalid, "Range 1" + too_large, "A sample too large");
  Refused(
      PlanMp4Splice(over, over_index, {{0, 300 * kMillisecond}, {0, kSecond}}, {}).status(),
      invalid,
      "Range 2" + too_large,
      "A sample too large in a second range");
  const auto before = PlanMp4Splice(over, over_index, {{0, 300 * kMillisecond}}, {});
  Check(before.ok() && before->pieces[0].video_count == 9, "A range that ends before the sample that is too large");
  const fs::path scratch = directory / "large-sample-refused-cut.mp4";
  const auto write = [&](bool end_of_sequence) {
    SplicePlan plan;
    plan.pieces = {{0, 20, 0, 0, end_of_sequence}};
    fs::remove(scratch);
    const int out = ::open(scratch.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    Check(out >= 0, "Cannot create " + scratch.string());
    const auto status = SpliceMp4(over, over_index, plan, out, {});
    ::close(out);
    Check(fs::file_size(scratch) == 0, "A plan that is refused writes nothing");
    return status;
  };
  Refused(write(true), invalid, "Range 1" + too_large, "A plan that closes a sample too large");
  Refused(write(false), invalid, "The plan states another size than its cut file has", "A plan that does not close it");

  // An H.264 range takes no unit: its last sample may be the largest there is.
  const fs::path h264 = made(false, widest, "large-sample-h264");
  const auto open_ended = PlanMp4Splice(h264, IndexOf(h264), all, {});
  Check(
      open_ended.ok() && open_ended->pieces[0].video_count == 20 && !open_ended->pieces[0].end_of_sequence &&
          open_ended->bytes > (uint64_t{1} << 32),
      "An H.264 range that ends with the largest sample there is");
}

void H264(const fs::path& directory, const fs::path& working, const fs::path& published) {
  FortyJoins(directory, published);
  IndexLast(directory, working, published);
  Arguments(directory, published);
  PresentationOffsets(directory, working);
  Refusals(directory, working, published);
  NotIdr(directory);
  WithoutSyncTable(directory, working);
  Shapes(directory, working);
}
} // namespace

int main() {
  try {
    // A splice that went wrong could write without end. The largest files here are holes of a little
    // over four gigabytes: a sample of the largest size a table states, in a file that long.
    const struct rlimit largest_file {
      rlim_t{5} << 30, rlim_t{5} << 30
    };
    Check(::setrlimit(RLIMIT_FSIZE, &largest_file) == 0, "Cannot bound the size of the test's files");
    // And few descriptors, so that one left open at every read is noticed.
    const struct rlimit descriptors {
      128, 128
    };
    Check(::setrlimit(RLIMIT_NOFILE, &descriptors) == 0, "Cannot bound the test's descriptors");
    // Fixtures changed by hand make libavformat talk. What it reads of each file is held below.
    av_log_set_level(AV_LOG_FATAL);
    test::Directory root;
    // Streams written by hand, on every host.
    for (const bool hevc : {false, true}) {
      const fs::path directory = root.path / (hevc ? "made-hevc" : "made-h264");
      fs::create_directory(directory);
      const fs::path working = directory / "working.mp4", published = directory / "published.mp4";
      test::SyntheticMp4 shape;
      shape.hevc = hevc;
      WriteFile(working, test::MakeSyntheticMp4(shape));
      shape.index_first = true;
      WriteFile(published, test::MakeSyntheticMp4(shape));
      if (hevc)
        Hevc(directory, working, published);
      else
        H264(directory, working, published);
    }
    ShortLengths(root.path);
    LargeSamples(root.path);
    Units(root.path);
    ParameterSets(root.path);
    WholeGroups(root.path);
    // Streams an encoder made, where this host's ffmpeg has one: these a decoder takes.
    encoded = true;
    if (CanEncode("libx264")) {
      const fs::path directory = root.path / "encoded-h264";
      fs::create_directory(directory);
      const fs::path working = directory / "working.mp4", published = directory / "published.mp4";
      Encode(working, kH264);
      // The copy publication makes of a working file: the same samples with the index first.
      test::Ffmpeg({"-i", working.string(), "-map", "0", "-c", "copy", "-movflags", "+faststart", published.string()});
      const Seen& seen = SeenOf(published);
      Check(seen.pictures.size() == 360, "The H.264 fixture is not 360 pictures");
      for (size_t i = 1; i < seen.pictures.size(); ++i)
        Check(seen.pictures[i] != seen.pictures[i - 1], "The fixture's pictures do not differ from one to the next");
      H264(directory, working, published);
    } else {
      std::cout << "SKIPPED: this host's ffmpeg cannot encode H.264 from a generated source (no lavfi input, libx264 "
                   "or aac encoder); the cases that decode a cut did not run\n";
    }
    if (CanEncode("libx265")) {
      const fs::path directory = root.path / "encoded-hevc";
      fs::create_directory(directory);
      const fs::path working = directory / "working.mp4", published = directory / "published.mp4";
      Encode(working, kHevc);
      test::Ffmpeg(
          {"-i",
           working.string(),
           "-map",
           "0",
           "-c",
           "copy",
           "-tag:v",
           "hvc1",
           "-movflags",
           "+faststart",
           published.string()});
      Check(SeenOf(published).pictures.size() == 360, "The HEVC fixture is not 360 pictures");
      Hevc(directory, working, published);
      HiddenOrder(directory);
    } else {
      std::cout << "SKIPPED: this host's ffmpeg cannot encode HEVC (libx265); the HEVC cases that decode a cut did "
                   "not run\n";
    }
    std::cout << "MP4 splice checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
