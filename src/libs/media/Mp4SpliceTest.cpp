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
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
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
    const size_t size = Number(bytes, at, 4);
    Check(size >= 8 && size <= bytes.size() - at, "A fixture holds a box the test cannot walk");
    Node node{bytes.substr(at + 4, 4), bytes.substr(at + 8, size - 8), {}};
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
    const size_t size = Number(bytes, at, 4);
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
Node& Table(Node& track, const std::string& type) {
  return In(In(In(In(track, "mdia"), "minf"), "stbl"), type);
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
void Refused(const absl::Status& status, absl::StatusCode code, const std::string& words, const std::string& what) {
  Check(
      status.code() == code && status.message().find(words) != std::string::npos,
      what + ": wanted " + std::string(absl::StatusCodeToString(code)) + " with \"" + words + "\", got " +
          status.ToString());
}
void RefusedRead(const fs::path& path, absl::StatusCode code, const std::string& words, const std::string& what) {
  Refused(ReadMp4Index(path).status(), code, words, what);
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
      if (piece.end_of_sequence && i + 1 == piece.video_count)
        bytes += "\0\0\0\x02\x48\x01"s;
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

// A copy of a file with its movie box changed by hand.
using Edit = std::function<void(Fixture&)>;
fs::path Variant(const fs::path& directory, const fs::path& from, const std::string& name, const Edit& edit) {
  Fixture fixture = Load(from);
  edit(fixture);
  const fs::path path = directory / (name + ".mp4");
  Save(fixture, path);
  return path;
}
std::string Words(const std::vector<uint64_t>& values) {
  std::string bytes;
  for (const uint64_t value : values)
    bytes += Big(value, 4);
  return bytes;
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
Node& Tables(Node& track) {
  return In(In(In(track, "mdia"), "minf"), "stbl");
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
      "Range 1 (00:00:12.000 to 00:00:13.000) holds no picture",
      "after the end");
  Check(status.message().find("from 00:00:00.000 to 00:00:12.000") != std::string::npos, "the refusal says the length");
}

// What a plan and a write refuse of their own arguments.
void Arguments(const fs::path& directory, const fs::path& published) {
  const Mp4Index index = IndexOf(published);
  const auto invalid = absl::StatusCode::kInvalidArgument;
  const auto plan_of = [&](const std::vector<SpliceRange>& ranges, const SpliceOptions& options = {}) {
    return PlanMp4Splice(published, index, ranges, options);
  };
  Edges(published, index);
  Refused(plan_of({}).status(), invalid, "no range to cut", "No range");
  Refused(plan_of({{kSecond, kSecond}}).status(), invalid, "Range 1 (00:00:01.000 to 00:00:01.000) is empty", "Empty");
  Refused(plan_of({{0, kSecond}, {2 * kSecond, kSecond}}).status(), invalid, "Range 2 (", "Reversed");
  Refused(plan_of({{-1, kSecond}}).status(), invalid, "before the source's start", "A negative start");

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
  options.chapters.assign(kMaximumSpliceChapters, {kSecond, "one"});
  Check(plan_of({{kSecond, 2 * kSecond}}, options).ok(), "As many chapters as a list holds");
  options.chapters.push_back({kSecond, "one too many"});
  Refused(plan_of({{kSecond, 2 * kSecond}}, options).status(), invalid, "255 chapters at most", "One chapter too many");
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
  const char* not_read = "not one that was read from a file";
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
        "is not a sequence of NAL units",
        "A NAL length the samples do not have");
  const auto emptied = [](Mp4Index& i) {
    i.video.offset.clear();
    i.video.size.clear();
    i.video.duration.clear();
    i.video.sync.clear();
    i.video.decode_time.assign(1, 0);
  };
  Refused(with_index(emptied), invalid, not_read, "No pictures");
  const char* no_headers = "does not hold the headers";
  Refused(with_index([](Mp4Index& i) { i.video.track_header.clear(); }), invalid, no_headers, "No track header");
  Refused(
      with_index([](Mp4Index& i) { i.video.media_header.resize(19); }), invalid, no_headers, "A short media header");
  Refused(with_index([](Mp4Index& i) { i.movie_header.resize(19); }), invalid, no_headers, "A short movie header");
  Check(with_index([](Mp4Index& i) { i.movie_header.resize(20); }).ok(), "A movie header that just holds its duration");

  const fs::path scratch = directory / "refused-write.mp4";
  const auto write = [&](const SplicePlan& plan, const std::function<bool()>& cancelled, int flags = O_WRONLY) {
    fs::remove(scratch);
    WriteFile(scratch, "");
    const int fd = ::open(scratch.c_str(), flags | O_CLOEXEC);
    Check(fd >= 0, "Cannot open the scratch output");
    const auto status = SpliceMp4(published, index, plan, fd, cancelled);
    ::close(fd);
    return status;
  };
  const auto with_plan = [&](const std::function<void(SplicePlan&)>& change) {
    SplicePlan changed = *good;
    change(changed);
    return write(changed, {});
  };
  const char* not_its = "does not belong to this index";
  Check(write(*good, {}).ok() && fs::file_size(scratch) == good->bytes, "A write without a way to stop it");
  Refused(with_plan([](SplicePlan& p) { p.pieces.clear(); }), invalid, not_its, "No pieces");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].video_count = 0; }), invalid, not_its, "A piece without pictures");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].video_first = -1; }), invalid, not_its, "A piece before the start");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].video_first = 331; }), invalid, not_its, "A piece past the end");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].audio_first = -1; }), invalid, not_its, "Sound before the start");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].audio_count = -1; }), invalid, not_its, "A negative sound count");
  Refused(with_plan([](SplicePlan& p) { p.pieces[0].audio_first = 600; }), invalid, not_its, "Sound past the end");
  Refused(
      with_plan([](SplicePlan& p) { p.pieces[0].end_of_sequence = true; }),
      invalid,
      not_its,
      "An H.264 end of sequence");
  Refused(
      with_plan([](SplicePlan& p) { p.chapters.assign(256, {0, "x"}); }),
      invalid,
      not_its,
      "Too many planned chapters");
  Refused(
      with_plan([](SplicePlan& p) { p.chapters = {{0, std::string(256, 'x')}}; }),
      invalid,
      not_its,
      "A long planned title");
  Refused(with_plan([](SplicePlan& p) { ++p.bytes; }), invalid, not_its, "Another size");

  // Stopping: before anything is written, and between two reads.
  Check(
      absl::IsCancelled(write(*good, [] { return true; })) && fs::file_size(scratch) == 0,
      "A stop before the first byte");
  int asked = 0;
  Check(absl::IsCancelled(write(*good, [&] { return ++asked == 3; })), "A stop at the third question");
  Check(asked == 3 && fs::file_size(scratch) > 0 && fs::file_size(scratch) < good->bytes, "A stopped cut is a part");
  asked = 0;
  Check(write(*good, [&] { return ++asked < 0; }).ok() && asked > 3, "The question is asked before every read");

  // The file is written from its start, and a write that fails is an error.
  WriteFile(scratch, "x");
  int fd = ::open(scratch.c_str(), O_WRONLY | O_CLOEXEC);
  Check(fd >= 0 && ::lseek(fd, 1, SEEK_SET) == 1, "Cannot place the scratch output");
  Refused(SpliceMp4(published, index, *good, fd, {}), invalid, "written from its start", "An output in mid-file");
  ::close(fd);
  Refused(
      write(*good, {}, O_RDONLY),
      absl::StatusCode::kUnavailable,
      "Cannot write the cut file",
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

  // A source that changed after its index was read is not cut.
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
      "changed since its index was read",
      "A plan of a changed file");
  fd = ::open(scratch.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
  Refused(
      SpliceMp4(grown, before, *planned, fd, {}),
      aborted,
      "changed since its index was read",
      "A write of a changed file");
  ::close(fd);
  Check(fs::file_size(scratch) == 0, "Nothing is written of a changed file");
  fs::remove(grown);
  Refused(
      PlanMp4Splice(grown, before, {{kSecond, 2 * kSecond}}, {}).status(),
      absl::StatusCode::kNotFound,
      "is not there",
      "A plan of a file that went away");
}

// Composition offsets that keep presentation order, as the older masters have them: each picture's
// offset is its own duration, of two values, and the edit begins at the first picture's.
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
      "starts on a picture with a negative composition offset",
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
      "does not belong",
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
      "Range 2 (00:00:00.000 to 00:00:01.000) cannot follow the range before it",
      "A join that would reorder");
  Check(
      PlanMp4Splice(growing, growing_index, {{early, early + kSecond}, {late, late + kSecond}}, {}).ok(),
      "The other order");
  // The least a join needs: the picture after it is presented one tick after the picture before it.
  for (const uint32_t offset : {511u, 512u}) {
    const fs::path edge = Variant(directory, working, "join-" + std::to_string(offset), [&](Fixture& fixture) {
      std::vector<uint32_t> offsets(360, 0);
      std::fill(offsets.begin() + 59, offsets.end(), offset);
      Tables(TrackOf(fixture.movie, "vide")).inside.push_back({"ctts", Runs(0, offsets), {}});
    });
    const auto joined = PlanMp4Splice(edge, IndexOf(edge), {{kSecond, 2100 * kMillisecond}, {0, kSecond / 10}}, {});
    Check(joined.ok() == (offset == 511), "A join whose pictures are one tick apart, or none");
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
    RefusedRead(reordered, refused, "presents its pictures in another order than it decodes them", "B frames");
    RefusedRead(
        made("encoded-fragmented", {"-c", "copy", "-movflags", "+frag_keyframe+empty_moov"}),
        refused,
        "is a fragmented MP4",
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
        "has video of a kind the splice does not take (mp4v)",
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
      "is a fragmented MP4",
      "A fragment before the index");
  RefusedRead(
      file("cut-in-index", index_first.substr(0, 200)), damaged, "ends inside its moov box", "A file cut in its index");
  RefusedRead(file("no-index", whole.before), damaged, "holds no movie box", "A file without an index");
  RefusedRead(file("empty", ""), damaged, "holds no movie box", "An empty file");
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
      "holds a box (0x01020304)",
      "A box without a printable name");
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
  RefusedRead(directory, refused, "is not a regular file", "A directory");
  RefusedRead(directory / "absent.mp4", absl::StatusCode::kNotFound, "is not there", "A file that is not there");
  RefusedRead(working / "below-a-file.mp4", absl::StatusCode::kNotFound, "is not there", "A path through a file");
  if (::geteuid() != 0) {
    const fs::path locked = file("locked", bytes);
    fs::permissions(locked, fs::perms::none);
    RefusedRead(locked, absl::StatusCode::kUnavailable, "Cannot open", "A file that cannot be opened");
  }
  // How many boxes are passed over before the index, and how large the first box may be.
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
      "A first box of 4096 bytes");
  RefusedRead(
      with_front("larger-type", typed(4097)),
      refused,
      "has a ftyp box larger than the splice reads",
      "A first box of 4097 bytes");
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
       "is a fragmented MP4",
       [](Fixture& f) { f.movie.inside.push_back({"mvex", "", {}}); }},
      {"reordered",
       refused,
       "presents its pictures in another order than it decodes them",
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
       "has video of a kind the splice does not take (mp4v)",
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
       "holds a elst box of a version the splice does not know",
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
       "lacks its avcC box",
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
       "ends inside one of its boxes",
       [&](Fixture& f) { Table(video(f), "stsz").payload.resize(12 + 4 * 359); }},
      {"short-track-header",
       damaged,
       "ends inside one of its boxes",
       [&](Fixture& f) { In(video(f), "tkhd").payload.resize(23); }},
      {"short-media-header",
       damaged,
       "ends inside one of its boxes",
       [&](Fixture& f) { In(In(video(f), "mdia"), "mdhd").payload.resize(19); }},
      {"short-movie-header",
       damaged,
       "ends inside one of its boxes",
       [](Fixture& f) { In(f.movie, "mvhd").payload.resize(19); }},
      {"box-past-its-parent",
       damaged,
       "holds a box (elst) that does not fit the box around it",
       [&](Fixture& f) { In(video(f), "edts") = Node{"edts", Big(100, 4) + "elst" + Words({0, 0}), {}}; }},
      {"two-sample-tables",
       damaged,
       "holds two stts boxes where one belongs",
       [&](Fixture& f) { Tables(video(f)).inside.push_back(Table(video(f), "stts")); }},
      {"no-sizes", damaged, "lacks its stsz box", [&](Fixture& f) { Table(video(f), "stsz").type = "free"; }},
      {"media-header-version",
       damaged,
       "holds a mdhd box of a version the splice does not know",
       [&](Fixture& f) { In(In(video(f), "mdia"), "mdhd").payload[0] = 2; }},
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
  // The headers in their wide layout are read as the narrow ones are.
  const fs::path wide_headers = Variant(directory, working, "wide-headers", [&](Fixture& f) {
    // Version 1: the creation and modification times and the duration take eight bytes each.
    const auto times = [](const std::string& narrow) { return "\x01"s + narrow.substr(1, 3) + Big(0, 8) + Big(0, 8); };
    for (std::string* header : {&In(f.movie, "mvhd").payload, &In(In(video(f), "mdia"), "mdhd").payload})
      *header = times(*header) + header->substr(12, 4) + Big(Number(*header, 16, 4), 8) + header->substr(20);
    std::string& track = In(video(f), "tkhd").payload;
    track = times(track) + track.substr(12, 8) + Big(Number(track, 20, 4), 8) + track.substr(24);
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
      "has no IDR picture at or before its start",
      "No IDR picture before a range");
  // A sample that is not a sequence of NAL units cannot be asked what it is.
  std::string broken = ReadFile(listed);
  const fs::path garbled = directory / "scene-garbled.mp4";
  const auto garbled_plan = [&] {
    WriteFile(garbled, broken);
    return PlanMp4Splice(garbled, IndexOf(garbled), {{at, at + kSecond / 2}}, {});
  };
  const char* no_units = "has a video sample that is not a sequence of NAL units";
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
    const char* too_many = "would hold more samples in a track than the splice takes";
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
  const Cut soundless = CutTo(brief, brief_index, {{5 * kSecond, 6 * kSecond}}, {}, directory / "brief-none.mp4");
  Check(
      !IndexOf(soundless.path).audio && soundless.plan.audio_duration_ns == 0,
      "a cut that got no sound has no sound track");
  Same(soundless, brief, brief_index, "A cut past the sound's end");

  // A third track, here the sound's copy under another handler: it is counted and left out.
  const fs::path third = Variant(directory, working, "third-track", [](Fixture& fixture) {
    Node other = TrackOf(fixture.movie, "soun");
    In(In(other, "mdia"), "hdlr").payload.replace(8, 4, "text");
    Put(&In(other, "tkhd").payload, 12, 3, 4);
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
      "holds no picture: the video runs from 00:00:00.500 to 00:00:12.500",
      "A range before a late start");
  Check(PlanMp4Splice(late, late_index, {{0, kSecond / 2 + 1}}, {}).ok(), "A range that just reaches a late start");
  Refused(
      PlanMp4Splice(late, late_index, {{0, kSecond / 2}}, {}).status(),
      absl::StatusCode::kInvalidArgument,
      "holds no picture",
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
      "holds a box (elst) that does not fit the box around it",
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
      "longer than the source's headers can state",
      "Four such pictures");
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

  const std::vector<SpliceRange> ranges = {
      {4 * kSecond + 100 * kMillisecond, 5 * kSecond},
      {700 * kMillisecond, kSecond},
      {9 * kSecond, 9500 * kMillisecond}};
  const Cut closed = CutTo(source, index, ranges, {}, directory / "hevc-closed.mp4");
  Same(closed, source, index, "HEVC");
  Check(
      closed.plan.pieces[0].video_first == 120 && closed.plan.pieces[1].video_first == 20,
      "HEVC starts on any key picture");
  const Mp4Index closed_index = IndexOf(closed.path);
  size_t at = 0;
  for (const auto& piece : closed.plan.pieces) {
    Check(piece.end_of_sequence, "each HEVC range is closed");
    for (int64_t i = 0; i < piece.video_count; ++i, ++at)
      Check(
          (UnitTypes(closed.path, closed_index, at).back() == 36) == (i + 1 == piece.video_count),
          "an end of sequence after a range's last picture and nowhere else");
  }

  SpliceOptions open;
  open.end_of_sequence = false;
  const Cut unclosed = CutTo(source, index, ranges, open, directory / "hevc-open.mp4");
  Same(unclosed, source, index, "HEVC without an end of sequence");
  Check(unclosed.plan.bytes + 18 == closed.plan.bytes && !unclosed.plan.pieces[0].end_of_sequence, "nothing is added");

  SpliceOptions idr;
  idr.idr_only = true;
  const Cut on_idr = CutTo(source, index, ranges, idr, directory / "hevc-idr.mp4");
  Same(on_idr, source, index, "HEVC from IDR pictures");
  for (const auto& piece : on_idr.plan.pieces) {
    const int type = slice(source, index, static_cast<size_t>(piece.video_first));
    Check(type == 19 || type == 20, "with idr_only a range starts on an IDR picture");
  }
  if (has_cra)
    Check(
        on_idr.plan.pieces[0].video_first == 0 && on_idr.plan.pieces[0].video_count == 150,
        "back to the one IDR picture");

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
  // Without its parameter sets in the description it is refused: here the record cut after some of them.
  const auto without = [&](const std::string& name, int kept_arrays) {
    return Variant(directory, working, name, [&](Fixture& fixture) {
      std::string& stsd = Table(TrackOf(fixture.movie, "vide"), "stsd").payload;
      const auto [place, size] = InEntry(stsd, "hvcC");
      const std::string record = stsd.substr(place + 8, size - 8);
      size_t stop = 23;
      for (int array = 0; array < kept_arrays; ++array) {
        const size_t units = Number(record, stop + 1, 2);
        stop += 3;
        for (size_t unit_at = 0; unit_at < units; ++unit_at)
          stop += 2 + Number(record, stop, 2);
      }
      std::string cut_record = record.substr(0, stop);
      cut_record[22] = static_cast<char>(kept_arrays);
      SetInEntry(&stsd, "hvcC", cut_record);
    });
  };
  const auto precondition = absl::StatusCode::kFailedPrecondition;
  const char* no_sets = "has video whose parameter sets are not in its sample description";
  // The video, sequence and picture parameter sets come first in the record, in that order.
  Check(
      Number(index.codec_configuration, 22, 1) >= 3 && (Number(index.codec_configuration, 23, 1) & 0x3f) == 32,
      "The HEVC fixture's record does not begin with its parameter sets");
  RefusedRead(without("hevc-no-sets", 0), precondition, no_sets, "HEVC without parameter sets");
  RefusedRead(without("hevc-one-set", 1), precondition, no_sets, "HEVC with its video parameter set alone");
  RefusedRead(without("hevc-two-sets", 2), precondition, no_sets, "HEVC without its picture parameter set");
  Check(IndexOf(without("hevc-all-sets", 3)).video.samples() == 360, "HEVC with its three sets");
  // An array that names a set and holds none does not count.
  RefusedRead(
      Variant(
          directory,
          working,
          "hevc-empty-array",
          [&](Fixture& fixture) {
            std::string& stsd = Table(TrackOf(fixture.movie, "vide"), "stsd").payload;
            const auto [place, size] = InEntry(stsd, "hvcC");
            std::string record = stsd.substr(place + 8, size - 8);
            // The first array is the video parameter set's: no unit in it, and its unit's bytes taken out.
            const size_t unit = Number(record, 26, 2);
            record.erase(26, 2 + unit);
            Put(&record, 24, 0, 2);
            SetInEntry(&stsd, "hvcC", record);
          }),
      precondition,
      no_sets,
      "HEVC with an empty array for a parameter set");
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
      PlanMp4Splice(headless, headless_index, {{0, kSecond / 4}}, {}).status(),
      precondition,
      "has no key frame at or before its start",
      "No key picture before a range");
  Check(PlanMp4Splice(headless, headless_index, {{kSecond / 2, kSecond}}, {}).ok(), "A later range of the same file");
  if (has_cra)
    Refused(
        PlanMp4Splice(headless, headless_index, {{kSecond / 2, kSecond}}, idr).status(),
        precondition,
        "has no IDR picture at or before its start",
        "No IDR picture before a range");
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
    // A splice that went wrong could write without end. The largest file here is a hole of a gigabyte.
    const struct rlimit largest_file {
      rlim_t{3} << 30, rlim_t{3} << 30
    };
    Check(::setrlimit(RLIMIT_FSIZE, &largest_file) == 0, "Cannot bound the size of the test's files");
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
