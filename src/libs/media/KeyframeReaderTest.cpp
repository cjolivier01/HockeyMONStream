// Reads key pictures of files the test makes and holds each to the whole stream. On files ffmpeg
// encodes, where this host's ffmpeg can: every sync sample, decoded alone, is the picture a decode of
// the whole file gives at that index, converted as ffmpeg's scale filter converts it; the conversion
// is held to the matrix and range each stream names, and reads of pictures whose pixel format has the
// full-range name do not make libswscale say that the name is deprecated; a sample is the picture its
// own file gives also after a read of a sample that brought parameter sets of its own, whether those
// differ from the configuration record's under one id, name other colours or none, or at ten bits name
// another range or none, and such a sample is its own file's picture after the others; what the reader
// does not take is refused by name, a picture of which libavcodec's H.264 decoder painted a part among
// it; an HEVC picture stated without all but its first slice, which libavcodec does not report, is the
// same picture whatever the reader read before; and a reader starts no thread, keeps no descriptor,
// holds no decoder and no converter between two reads, holds no more after three reads than after one,
// and leaves no memory behind. On an MP4 written by hand, on every host: no picture comes of made-up
// bytes, and a build without a software decoder says that it has none.
#include "hstream/src/libs/media/KeyframeReader.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/media/TestMp4.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <fcntl.h>
#include <malloc.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace hm::media;
using test::Check;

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

// ---- What this build's libavcodec has, asked of libavcodec and not of the reader.

// The names of its decoders for a codec, in its order, and whether the first of them decodes on the CPU.
struct Decoders {
  std::vector<std::string> names;
  bool software = false;
};
Decoders DecodersFor(AVCodecID id) {
  Decoders found;
  void* place = nullptr;
  while (const AVCodec* codec = av_codec_iterate(&place))
    if (av_codec_is_decoder(codec) && codec->id == id) {
      if (!(codec->capabilities & (AV_CODEC_CAP_HARDWARE | AV_CODEC_CAP_HYBRID)))
        found.software = true;
      found.names.push_back(codec->name);
    }
  return found;
}

// ---- A decode of the whole file: libavformat's packets through libavcodec, every picture converted
// ---- twice. Once as ffmpeg's scale filter converts a frame when its command is asked for rgb24,
// ---- written here as that filter is written (libavfilter/vf_scale.c of FFmpeg 6.1) and not as the
// ---- reader writes it. And once in floating point from the matrix and range the test names.

// What the test expects a stream's colours to be read as.
struct Colours {
  double kr = 0.2126, kb = 0.0722; // BT.709
  bool full = false;
};
const Colours kBt709{0.2126, 0.0722, false}, kBt601{0.299, 0.114, false}, kBt709Full{0.2126, 0.0722, true};

std::string Rows(const AVFrame* picture) {
  std::string rows;
  for (int y = 0; y < picture->height; ++y)
    rows.append(
        reinterpret_cast<const char*>(picture->data[0]) + static_cast<ptrdiff_t>(y) * picture->linesize[0],
        static_cast<size_t>(picture->width) * 3);
  return rows;
}
std::string Filtered(const AVFrame* frame) {
  const AVPixFmtDescriptor* layout = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
  SwsContext* scaler = sws_alloc_context();
  Check(scaler && layout, "The filter's converter");
  // The filter gives its converter one thread a processor. Any number makes the same picture.
  av_opt_set_int(scaler, "threads", 3, 0);
  av_opt_set_int(scaler, "srcw", frame->width, 0);
  av_opt_set_int(scaler, "srch", frame->height, 0);
  av_opt_set_int(scaler, "src_format", frame->format, 0);
  av_opt_set_int(scaler, "dstw", frame->width, 0);
  av_opt_set_int(scaler, "dsth", frame->height, 0);
  av_opt_set_int(scaler, "dst_format", AV_PIX_FMT_RGB24, 0);
  if (frame->color_range != AVCOL_RANGE_UNSPECIFIED)
    av_opt_set_int(scaler, "src_range", frame->color_range == AVCOL_RANGE_JPEG, 0);
  av_opt_set_int(scaler, "src_h_chr_pos", -513, 0);
  av_opt_set_int(scaler, "src_v_chr_pos", layout->log2_chroma_h == 1 ? 128 : -513, 0);
  av_opt_set_int(scaler, "dst_h_chr_pos", -513, 0);
  av_opt_set_int(scaler, "dst_v_chr_pos", -513, 0);
  Check(sws_init_context(scaler, nullptr, nullptr) >= 0, "The filter's converter does not start");
  int *inverse = nullptr, *forward = nullptr;
  int source_full = 0, target_full = 0, brightness = 0, contrast = 0, saturation = 0;
  sws_getColorspaceDetails(scaler, &inverse, &source_full, &forward, &target_full, &brightness, &contrast, &saturation);
  int matrix = frame->colorspace;
  if (matrix < 1 || matrix > 10 || matrix == 8)
    matrix = AVCOL_SPC_BT470BG;
  if (frame->color_range != AVCOL_RANGE_UNSPECIFIED)
    source_full = frame->color_range == AVCOL_RANGE_JPEG;
  sws_setColorspaceDetails(
      scaler,
      sws_getCoefficients(matrix),
      source_full,
      sws_getCoefficients(matrix),
      target_full,
      brightness,
      contrast,
      saturation);
  AVFrame* out = av_frame_alloc();
  out->format = AV_PIX_FMT_RGB24;
  out->width = frame->width;
  out->height = frame->height;
  Check(av_frame_get_buffer(out, 0) >= 0, "The filter's picture");
  Check(sws_scale_frame(scaler, out, frame) >= 0, "The filter does not convert");
  const std::string rows = Rows(out);
  av_frame_free(&out);
  sws_freeContext(scaler);
  return rows;
}
// An eight-bit 4:2:0 picture as RGB in floating point: each chroma sample for its block of four.
std::string InFloatingPoint(const AVFrame* frame, const Colours& colours) {
  const double kg = 1 - colours.kr - colours.kb;
  std::string rows;
  for (int y = 0; y < frame->height; ++y)
    for (int x = 0; x < frame->width; ++x) {
      const double luma = frame->data[0][y * frame->linesize[0] + x];
      const double blue = frame->data[1][(y / 2) * frame->linesize[1] + x / 2] - 128.0;
      const double red = frame->data[2][(y / 2) * frame->linesize[2] + x / 2] - 128.0;
      const double light = colours.full ? luma / 255 : (luma - 16) / 219;
      const double pb = blue / (colours.full ? 255 : 224), pr = red / (colours.full ? 255 : 224);
      const double r = light + 2 * (1 - colours.kr) * pr, b = light + 2 * (1 - colours.kb) * pb;
      const double g = (light - colours.kr * r - colours.kb * b) / kg;
      for (const double value : {r, g, b})
        rows.push_back(static_cast<char>(std::lround(std::clamp(value, 0.0, 1.0) * 255)));
    }
  return rows;
}
// How often libswscale says, while a call runs, that a pixel format's name is deprecated, which it says with
// every converter it makes for the full-range name of a format. libavutil's log goes to this count for the call.
int deprecated_names = 0;
void CountDeprecatedNames(void*, int, const char* format, va_list) {
  if (format && std::strstr(format, "deprecated pixel format"))
    ++deprecated_names;
}
template <typename Call>
int DeprecatedNames(Call&& call) {
  deprecated_names = 0;
  av_log_set_callback(&CountDeprecatedNames);
  call();
  av_log_set_callback(&av_log_default_callback);
  return deprecated_names;
}
// The largest difference in a channel between two pictures of one size.
int Apart(const std::string& one, const std::string& other) {
  Check(one.size() == other.size(), "Two pictures of different sizes");
  int most = 0;
  for (size_t i = 0; i < one.size(); ++i)
    most = std::max(most, std::abs(static_cast<unsigned char>(one[i]) - static_cast<unsigned char>(other[i])));
  return most;
}

struct Whole {
  int width = 0, height = 0;
  AVPixelFormat format = AV_PIX_FMT_NONE;
  AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
  AVColorSpace matrix = AVCOL_SPC_UNSPECIFIED;
  // The bytes of the buffers libavcodec allocated for the planes of a picture, and of the largest of them.
  int64_t memory = 0, plane = 0;
  std::vector<std::string> filtered; // every picture as the filter makes it, in the file's order
  std::vector<std::string> named; // and from the colours the test names, for eight-bit streams
};
Whole DecodeWhole(const fs::path& path, const Colours& colours) {
  Whole whole;
  AVFormatContext* format = nullptr;
  Check(avformat_open_input(&format, path.c_str(), nullptr, nullptr) == 0, "libavformat cannot open " + path.string());
  Check(avformat_find_stream_info(format, nullptr) >= 0, "libavformat cannot read " + path.string());
  const int video = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  Check(video >= 0, path.string() + " shows no video to libavformat");
  const AVCodec* codec = avcodec_find_decoder(format->streams[video]->codecpar->codec_id);
  Check(codec != nullptr, "libavcodec has no decoder for " + path.string());
  AVCodecContext* decoder = avcodec_alloc_context3(codec);
  Check(decoder && avcodec_parameters_to_context(decoder, format->streams[video]->codecpar) >= 0, "decoder setup");
  // Several threads, as a player has them: the reader's one thread has to give the same pictures.
  decoder->thread_count = 3;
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
      whole.width = frame->width;
      whole.height = frame->height;
      whole.format = static_cast<AVPixelFormat>(frame->format);
      whole.range = frame->color_range;
      whole.matrix = frame->colorspace;
      if (whole.memory == 0)
        for (int plane = 0; plane < AV_NUM_DATA_POINTERS && frame->buf[plane]; ++plane) {
          whole.memory += static_cast<int64_t>(frame->buf[plane]->size);
          whole.plane = std::max(whole.plane, static_cast<int64_t>(frame->buf[plane]->size));
        }
      whole.filtered.push_back(Filtered(frame));
      if (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P)
        whole.named.push_back(InFloatingPoint(frame, colours));
    }
  };
  while (av_read_frame(format, packet) == 0) {
    if (packet->stream_index == video) {
      Check(avcodec_send_packet(decoder, packet) == 0, "A picture of " + path.string() + " is refused by its decoder");
      take();
    }
    av_packet_unref(packet);
  }
  avcodec_send_packet(decoder, nullptr);
  take();
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&decoder);
  avformat_close_input(&format);
  return whole;
}

// ---- Fixtures: a moving test picture at 30 pictures a second with a tone, no B frames and a key
// ---- picture every ten pictures, as the splice's test makes them.

void Encode(
    const fs::path& path,
    const std::vector<std::string>& video_codec,
    const std::string& size = "160x96",
    const std::string& seconds = "3") {
  std::vector<std::string> arguments = {
      "-f",
      "lavfi",
      "-i",
      "testsrc2=s=" + size + ":r=30:d=" + seconds,
      "-f",
      "lavfi",
      "-i",
      "sine=frequency=440:sample_rate=48000:d=" + seconds,
      "-map",
      "0:v",
      "-map",
      "1:a"};
  arguments.insert(arguments.end(), video_codec.begin(), video_codec.end());
  arguments.insert(arguments.end(), {"-c:a", "aac", path.string()});
  test::Ffmpeg(arguments);
}
std::vector<std::string> H264(const std::vector<std::string>& more) {
  std::vector<std::string> arguments = {
      "-c:v", "libx264", "-preset", "ultrafast", "-bf", "0", "-g", "10", "-keyint_min", "10", "-sc_threshold", "0"};
  arguments.insert(arguments.end(), more.begin(), more.end());
  return arguments;
}
// `also`: more of the encoder's own parameters, each ending with a colon.
std::vector<std::string> Hevc(const std::vector<std::string>& more, const std::string& also = "") {
  std::vector<std::string> arguments = {
      "-c:v",
      "libx265",
      "-preset",
      "ultrafast",
      "-tag:v",
      "hvc1",
      "-x265-params",
      "bframes=0:keyint=10:min-keyint=10:scenecut=0:" + also + "log-level=error"};
  arguments.insert(arguments.end(), more.begin(), more.end());
  return arguments;
}
const std::vector<std::string> kTagged = {"-pix_fmt", "yuv420p", "-color_range", "tv", "-colorspace", "bt709"};
std::vector<std::string> Tagged(const std::vector<std::string>& more) {
  std::vector<std::string> arguments = kTagged;
  arguments.insert(arguments.end(), more.begin(), more.end());
  return arguments;
}
// Whether this host's ffmpeg makes such a file at all: it needs generated inputs and the encoders.
bool CanEncode(const std::vector<std::string>& video_codec) {
  try {
    std::vector<std::string> arguments = {
        "-f", "lavfi", "-i", "testsrc2=s=64x64:r=30:d=0.1", "-f", "lavfi", "-i", "sine=sample_rate=48000:d=0.1"};
    arguments.insert(arguments.end(), video_codec.begin(), video_codec.end());
    arguments.insert(arguments.end(), {"-c:a", "aac", "-f", "null", "-"});
    test::Ffmpeg(arguments);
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
std::unique_ptr<KeyframeReader> Opened(const fs::path& path, const Mp4Index& index) {
  auto reader = KeyframeReader::Open(path, index);
  Check(reader.ok(), "A reader of " + path.string() + ": " + reader.status().ToString());
  return std::move(*reader);
}
// A call that was refused: with this code and this message, the whole of it.
void Refused(const absl::Status& status, absl::StatusCode code, const std::string& message, const std::string& what) {
  Check(
      status.code() == code && status.message() == message,
      what + ": wanted " + std::string(absl::StatusCodeToString(code)) + " \"" + message + "\", got " +
          status.ToString());
}
// A refusal that ends with what libavcodec said, in brackets: the words before it are held, and that
// libavcodec said something.
void RefusedByDecoder(
    const absl::Status& status,
    absl::StatusCode code,
    const std::string& message,
    const std::string& what) {
  const std::string got(status.message());
  Check(
      status.code() == code && got.size() > message.size() + 3 && got.compare(0, message.size(), message) == 0 &&
          got[message.size()] == ' ' && got[message.size() + 1] == '(' && got.back() == ')',
      what + ": wanted " + std::string(absl::StatusCodeToString(code)) + " \"" + message + " (...)\", got " +
          status.ToString());
}
// A stream of which no decoder makes a picture. Where a decoder finds that out is the decoder's: at its
// configuration record, in the sample, or by giving no picture. The reader's part is that it has no
// picture then, and that it says so in words of its own.
void NoPicture(const fs::path& source, const Mp4Index& index, int64_t sample, const std::string& what) {
  const auto reader = KeyframeReader::Open(source, index);
  if (!reader.ok()) {
    RefusedByDecoder(
        reader.status(),
        absl::StatusCode::kFailedPrecondition,
        source.string() + " has a codec configuration its decoder does not take",
        what);
    return;
  }
  const std::string which = source.string() + ": video sample " + std::to_string(sample);
  const absl::Status read = (*reader)->Read(sample).status();
  if (read.code() == absl::StatusCode::kFailedPrecondition)
    Refused(read, absl::StatusCode::kFailedPrecondition, which + " gives no picture when it is decoded alone", what);
  else
    RefusedByDecoder(read, absl::StatusCode::kDataLoss, which + " does not decode", what);
}
void Same(const absl::StatusOr<RgbPicture>& picture, const Whole& whole, size_t sample, const std::string& what) {
  Check(picture.ok(), what + ", sample " + std::to_string(sample) + ": " + picture.status().ToString());
  Check(
      picture->width == whole.width && picture->height == whole.height && picture->stride == whole.width * 3 &&
          picture->pixels.size() == static_cast<size_t>(whole.width) * 3 * static_cast<size_t>(whole.height),
      what + ", sample " + std::to_string(sample) + ": the picture's shape");
  const std::string& wanted = whole.filtered.at(sample);
  Check(
      wanted.size() == picture->pixels.size() && std::memcmp(wanted.data(), picture->pixels.data(), wanted.size()) == 0,
      what + ": sample " + std::to_string(sample) + " decoded alone is not the picture the whole stream gives there");
}
std::string Pixels(const RgbPicture& picture) {
  return std::string(picture.pixels.begin(), picture.pixels.end());
}

// ---- A sample taken apart, as the fixtures hold one: units, each behind its length in four bytes.

struct Unit {
  size_t begin = 0, end = 0; // where the unit lies in its sample, its length included
  int type = 0;
};
std::vector<Unit> UnitsOf(const std::string& sample, bool hevc) {
  std::vector<Unit> units;
  size_t at = 0;
  while (at < sample.size()) {
    Check(sample.size() - at >= 5, "A sample's last unit has no room for its length and a byte");
    const auto byte = [&](size_t i) { return static_cast<uint32_t>(static_cast<unsigned char>(sample[at + i])); };
    const size_t length = byte(0) << 24 | byte(1) << 16 | byte(2) << 8 | byte(3);
    Check(length >= 1 && length <= sample.size() - at - 4, "A sample's unit is longer than what is left of the sample");
    units.push_back({at, at + 4 + length, static_cast<int>(hevc ? byte(4) >> 1 & 0x3f : byte(4) & 0x1f)});
    at += 4 + length;
  }
  return units;
}
bool IsParameterSet(int type, bool hevc) {
  return hevc ? type >= 32 && type <= 34 : type == 7 || type == 8;
}
// The parameter sets of a configuration record (avcC, hvcC), each as a unit of a sample.
std::string SetsOf(const Mp4Index& index) {
  const bool hevc = index.codec == Mp4Index::Codec::kHevc;
  const std::string& record = index.codec_configuration;
  std::string units;
  size_t at = hevc ? 22 : 5;
  const auto number = [&](size_t bytes) {
    Check(record.size() >= bytes && at <= record.size() - bytes, "A configuration record ends early");
    uint32_t value = 0;
    for (size_t i = 0; i < bytes; ++i)
      value = value << 8 | static_cast<unsigned char>(record[at++]);
    return value;
  };
  const auto sets = [&](uint32_t count, bool wanted) {
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t length = number(2);
      Check(length <= record.size() - at, "A configuration record ends early");
      if (wanted) {
        for (const int shift : {24, 16, 8, 0})
          units.push_back(static_cast<char>(length >> shift));
        units.append(record, at, length);
      }
      at += length;
    }
  };
  if (hevc) {
    // Arrays of units, each array of one type; a record can hold arrays that are no parameter sets.
    for (uint32_t arrays = number(1); arrays > 0; --arrays) {
      const bool wanted = IsParameterSet(static_cast<int>(number(1) & 0x3f), true);
      sets(number(2), wanted);
    }
  } else {
    sets(number(1) & 0x1f, true); // sequence parameter sets
    sets(number(1), true); // picture parameter sets
  }
  return units;
}

// ---- The cases.

// Every sync sample of a file, alone, is the whole stream's picture at that index; in any order, more
// than once, and from two readers in turn.
Whole EverySyncSample(const fs::path& path, const Colours& colours, const std::string& what) {
  const Mp4Index index = IndexOf(path);
  const Whole whole = DecodeWhole(path, colours);
  Check(whole.filtered.size() == index.video.samples(), what + ": the whole stream's pictures");
  Check(whole.width == index.width && whole.height == index.height, what + ": the whole stream's size");
  const std::vector<uint32_t>& sync = index.video.sync;
  Check(!index.video.every_sample_syncs && sync.size() >= 3, what + ": the fixture's sync samples");
  auto reader = Opened(path, index), second = Opened(path, index);
  for (const uint32_t sample : sync)
    Same(reader->Read(sample), whole, sample, what);
  for (size_t i = sync.size(); i-- > 0;) {
    Same(second->Read(sync[i]), whole, sync[i], what + ", backwards");
    Same(reader->Read(sync[i]), whole, sync[i], what + ", backwards, the first reader");
  }
  // One sample twice, and the first after the last.
  Same(reader->Read(sync[1]), whole, sync[1], what + ", again");
  Same(reader->Read(sync[1]), whole, sync[1], what + ", and again");
  Same(reader->Read(sync.back()), whole, sync.back(), what + ", the last");
  Same(reader->Read(sync.front()), whole, sync.front(), what + ", the first after the last");
  // The pictures differ from one sync sample to the next: a reader that answered with one picture
  // for all of them would not pass.
  for (size_t i = 1; i < sync.size(); ++i)
    Check(whole.filtered[sync[i]] != whole.filtered[sync[i - 1]], what + ": the fixture's pictures do not differ");
  return whole;
}

// The colours of an eight-bit stream: the reader's picture lies within `near` of the picture worked
// out in floating point from the matrix and range the test names, and further than that from the
// picture another matrix or range would give.
void HeldToColours(
    const fs::path& path,
    const Colours& colours,
    const std::vector<Colours>& others,
    const std::string& what) {
  const int near = 4;
  const Mp4Index index = IndexOf(path);
  const Whole whole = EverySyncSample(path, colours, what);
  Check(whole.named.size() == whole.filtered.size(), what + " is not an eight-bit stream");
  auto reader = Opened(path, index);
  for (const uint32_t sample : index.video.sync) {
    const auto picture = reader->Read(sample);
    Check(picture.ok(), what + ": " + picture.status().ToString());
    const int apart = Apart(Pixels(*picture), whole.named[sample]);
    Check(
        apart <= near,
        what + ": sample " + std::to_string(sample) + " is " + std::to_string(apart) +
            " from the colours the stream names");
  }
  // The same pictures from other colours lie far off: the bound above tells them apart.
  for (const Colours& other : others) {
    const Whole wrong = DecodeWhole(path, other);
    const auto picture = reader->Read(index.video.sync[1]);
    Check(picture.ok(), what + ": " + picture.status().ToString());
    Check(
        Apart(Pixels(*picture), wrong.named[index.video.sync[1]]) > 2 * near,
        what + ": the fixture does not tell its colours from others");
  }
}

void Refusals(const fs::path& directory, const fs::path& source, const std::string& codec_name) {
  const Mp4Index index = IndexOf(source);
  const Whole whole = DecodeWhole(source, kBt709);
  const std::string name = source.string();
  const auto invalid = absl::StatusCode::kInvalidArgument, refused = absl::StatusCode::kFailedPrecondition,
             lost = absl::StatusCode::kDataLoss;
  auto reader = Opened(source, index);
  const uint32_t key = index.video.sync[1];
  Check(key == 10 && index.video.samples() == 90, "the fixture's key pictures");

  // A sample the track does not have.
  Refused(reader->Read(-1).status(), invalid, name + " has no video sample -1: it has 90", "A sample before the first");
  Refused(reader->Read(90).status(), invalid, name + " has no video sample 90: it has 90", "A sample after the last");
  Same(reader->Read(89 - 9), whole, 80, codec_name + ": the last key picture");
  // A sample the index does not list as a sync sample.
  for (const int64_t sample : {1, 9, 11, 89})
    Refused(
        reader->Read(sample).status(),
        refused,
        name + ": video sample " + std::to_string(sample) +
            " is not a sync sample, and the key-frame reader decodes a sample alone",
        "A sample that is no sync sample");
  // After a refusal the reader reads on.
  Same(reader->Read(key), whole, key, codec_name + ": after refusals");

  // A picture that is no key picture, listed as a sync sample: no picture comes of it alone.
  Mp4Index listed = index;
  listed.video.sync.insert(listed.video.sync.begin() + 1, 3);
  auto of_listed = Opened(source, listed);
  Refused(
      of_listed->Read(3).status(),
      refused,
      name + ": video sample 3 gives no picture when it is decoded alone",
      "A picture that is no key picture");
  Same(of_listed->Read(key), whole, key, codec_name + ": after a picture that is no key picture");
  // The same of a track without a sync table, where every sample counts as one.
  Mp4Index unlisted = index;
  unlisted.video.sync.clear();
  unlisted.video.every_sample_syncs = true;
  auto of_unlisted = Opened(source, unlisted);
  Refused(
      of_unlisted->Read(89).status(),
      refused,
      name + ": video sample 89 gives no picture when it is decoded alone",
      "The last picture of a track without a sync table");
  Same(of_unlisted->Read(key), whole, key, codec_name + ": a track without a sync table");

  // A sample cut short, so that its last unit is longer than what is left of it: the decoder reports it.
  Mp4Index cut = index;
  cut.video.size[key] -= 5;
  auto of_cut = Opened(source, cut);
  Refused(
      of_cut->Read(key).status(),
      lost,
      name + ": video sample 10 does not decode (Invalid data found when processing input)",
      "A sample cut short");
  Same(of_cut->Read(index.video.sync[2]), whole, index.video.sync[2], codec_name + ": after a sample cut short");
  // A sample of no bytes, one larger than the reader takes, and one that lies past the file's end.
  Mp4Index empty = index;
  empty.video.size[key] = 0;
  Refused(Opened(source, empty)->Read(key).status(), lost, name + ": video sample 10 is empty", "An empty sample");
  // A sample of more than two bytes a pixel of the size the index states, which is the reader's own bound
  // on a sample; and the largest sample that is taken, here one the file does not hold.
  Mp4Index huge = index;
  huge.video.size[key] = 2 * 160 * 96 + 1;
  Refused(
      Opened(source, huge)->Read(key).status(),
      lost,
      name +
          ": video sample 10 is 30721 bytes: the key-frame reader takes 30720 at most for a picture of 160x96, "
          "2 bytes a pixel",
      "A sample larger than the reader takes");
  huge.video.size[key] = 2 * 160 * 96;
  huge.video.offset[key] = index.file_size - 100;
  Refused(
      Opened(source, huge)->Read(key).status(),
      lost,
      name + " ends before the bytes its index names",
      "The largest sample, in a file that does not hold it");
  Mp4Index beyond = index;
  beyond.video.offset[key] = index.file_size - index.video.size[key] + 1;
  Refused(
      Opened(source, beyond)->Read(key).status(),
      lost,
      name + " ends before the bytes its index names",
      "A sample that ends past the file's end");
  for (const uint64_t offset : {index.file_size + 1, uint64_t{1} << 63, ~uint64_t{0}}) {
    beyond.video.offset[key] = offset;
    Refused(
        Opened(source, beyond)->Read(key).status(),
        lost,
        name + " ends before the bytes its index names",
        "A sample that begins past the file's end");
  }

  // Bytes of the sample changed inside its slice, where its units still have their lengths. In this
  // fixture, whose pictures are one slice each without arithmetic coding, libavcodec's H.264 decoder meets
  // an error in these changed bytes, and the reader has no picture. That is this fixture's and this
  // damage's: changed bytes that still read as valid syntax come back as a picture, in H.264 as in HEVC.
  // The same damage to a key sample of the HEVC fixture does (with FFmpeg 6.1 each of its nine gives
  // another picture, with no error and no mark), so there the case is not held. A picture libavcodec
  // paints over and says so is MissingSlices' case.
  if (index.codec == Mp4Index::Codec::kH264) {
    std::string bytes = ReadFile(source);
    const size_t at = index.video.offset[key], size = index.video.size[key];
    for (size_t i = size / 2; i < size - 8; ++i)
      bytes[at + i] = static_cast<char>(0x55 ^ (i * 37));
    const fs::path damaged = directory / (codec_name + "-damaged.mp4");
    WriteFile(damaged, bytes);
    auto of_damaged = Opened(damaged, IndexOf(damaged));
    RefusedByDecoder(
        of_damaged->Read(key).status(),
        lost,
        damaged.string() + ": video sample 10 does not decode",
        "A sample with damaged bytes");
    Same(of_damaged->Read(index.video.sync[2]), whole, index.video.sync[2], codec_name + ": after a damaged sample");
  }

  // The index states another size than the stream's pictures have.
  Mp4Index wider = index;
  wider.width = 161;
  Refused(
      Opened(source, wider)->Read(key).status(),
      refused,
      name + ": video sample 10 decodes to a picture of 160x96 where the track states 161x96",
      "An index of another width");
  Mp4Index taller = index;
  taller.height = 95;
  Refused(
      Opened(source, taller)->Read(key).status(),
      refused,
      name + ": video sample 10 decodes to a picture of 160x96 where the track states 160x95",
      "An index of another height");

  // What Open refuses.
  const auto open = [&](const fs::path& path, const Mp4Index& of) { return KeyframeReader::Open(path, of).status(); };
  const std::string not_an_index = "The index is not one that was read from a file";
  Refused(open(source, Mp4Index{}), invalid, not_an_index, "An index of nothing");
  Mp4Index shape = index;
  shape.video.offset.pop_back();
  Refused(open(source, shape), invalid, not_an_index, "An index with an offset too few");
  shape = index;
  shape.video.size.clear();
  shape.video.offset.clear();
  shape.video.sync.clear();
  Refused(open(source, shape), invalid, not_an_index, "An index without a sample");
  shape = index;
  shape.video.size.resize(1);
  shape.video.offset.resize(1);
  shape.video.sync.resize(1);
  Check(open(source, shape).ok(), "An index of one sample");
  shape = index;
  shape.video.sync.back() = 90;
  Refused(open(source, shape), invalid, not_an_index, "An index with a sync sample it does not have");
  shape.video.sync.back() = 89;
  Check(open(source, shape).ok(), "An index whose last sample is a sync sample");
  shape = index;
  shape.video.sync[1] = 90;
  Refused(open(source, shape), invalid, not_an_index, "An index with a sync sample it does not have, not its last");
  shape = index;
  shape.codec_configuration.clear();
  Refused(open(source, shape), invalid, not_an_index, "An index without a configuration record");
  shape = index;
  shape.width = 0;
  Refused(open(source, shape), invalid, not_an_index, "An index of no width");
  shape = index;
  shape.height = 0;
  Refused(open(source, shape), invalid, not_an_index, "An index of no height");
  // Pictures larger than any level of either codec states: 8192x4352 is the largest.
  shape = index;
  shape.width = 8192;
  shape.height = 4353;
  Refused(
      open(source, shape),
      refused,
      name + " has pictures of 8192x4353: the key-frame reader takes pictures of 35651584 pixels at most",
      "An index of pictures too large");
  shape.height = 4352;
  Check(open(source, shape).ok(), "An index of the largest pictures");
  // A configuration record that is none, and one of the other codec.
  shape = index;
  shape.codec_configuration = "not a record";
  NoPicture(source, shape, key, "A configuration record that is none");
  shape = index;
  shape.codec = index.codec == Mp4Index::Codec::kHevc ? Mp4Index::Codec::kH264 : Mp4Index::Codec::kHevc;
  NoPicture(source, shape, key, "A configuration record of the other codec");
  // A source that is not there, one below a file, one that is a directory, one that may not be
  // opened, and one that changed since its index was read.
  const fs::path nowhere = directory / "nowhere.mp4", below = source / "below.mp4";
  Refused(open(nowhere, index), absl::StatusCode::kNotFound, nowhere.string() + " is not there", "No source");
  Refused(open(below, index), absl::StatusCode::kNotFound, below.string() + " is not there", "A path through a file");
  Refused(open(directory, index), refused, directory.string() + " is not a regular file", "A directory");
  if (::geteuid() != 0) {
    const fs::path locked = directory / (codec_name + "-locked.mp4");
    WriteFile(locked, ReadFile(source));
    fs::permissions(locked, fs::perms::none);
    Refused(
        open(locked, index),
        absl::StatusCode::kUnavailable,
        "Cannot open " + locked.string() + ": Permission denied",
        "A source that may not be opened");
  }
  const fs::path grown = directory / (codec_name + "-grown.mp4");
  WriteFile(grown, ReadFile(source) + "x");
  Refused(
      open(grown, index),
      absl::StatusCode::kAborted,
      grown.string() + " changed since its index was read",
      "A source that grew");

  // A source that loses its end after the reader opened it.
  const fs::path shrinks = directory / (codec_name + "-shrinks.mp4");
  WriteFile(shrinks, ReadFile(source));
  auto of_shrinks = Opened(shrinks, index);
  Same(of_shrinks->Read(key), whole, key, codec_name + ": a source before it shrinks");
  fs::resize_file(shrinks, index.video.offset[key] + 10);
  Refused(
      of_shrinks->Read(key).status(),
      lost,
      shrinks.string() + " ends before the bytes its index names",
      "A source that shrank under its reader");
  Same(of_shrinks->Read(0), whole, 0, codec_name + ": what is left of a source that shrank");

  // Every reader closes its file again, the ones that were refused after they had opened it too:
  // more of each than this process may hold descriptors.
  for (int i = 0; i < 200; ++i) {
    Check(open(source, index).ok(), "A reader opened two hundred times");
    Refused(open(directory, index), refused, directory.string() + " is not a regular file", "A directory, again");
    Refused(
        open(grown, index),
        absl::StatusCode::kAborted,
        grown.string() + " changed since its index was read",
        "A source that grew, again");
    Mp4Index other = index;
    other.codec_configuration = std::string("\x01\x02\x03", 3);
    if (index.codec == Mp4Index::Codec::kH264)
      RefusedByDecoder(
          open(source, other),
          refused,
          name + " has a codec configuration its decoder does not take",
          "A configuration record of three bytes");
  }

  // The reader keeps what it needs of the index: the index may go.
  auto short_lived = std::make_unique<Mp4Index>(index);
  auto outlives = Opened(source, *short_lived);
  short_lived.reset();
  Same(outlives->Read(key), whole, key, codec_name + ": a reader whose index is gone");
}

// Samples that bring parameter sets of their own. A decoder that goes from one sample to the next keeps
// what a sample brought, past a flush too: the sets, under their ids, so that the next sample that relies on
// its track's configuration record is decoded with them; and, in libavcodec's H.264 decoder, the colours a
// sequence parameter set named, so that the next picture whose set names none is converted with them. A
// converter that goes from one picture to the next keeps the range the last picture named, for a picture
// that names none. A file joined of two encodes can be such a file: the first's sets are in the record, the
// second's in the second's key samples, under the ids the first's have. The source here is one made by hand,
// because what a muxer leaves in a sample differs between versions of ffmpeg: the first file whole, and after
// it each key sample of the second file behind the second file's parameter sets as units of that sample; its
// index is the first file's with those samples added. One reader reads samples of both kinds back and forth,
// and each is the picture its own file gives there, which is the picture of a decoder that was opened for
// that sample and of a converter that was made for that picture.
void OwnParameterSets(
    const fs::path& directory,
    const fs::path& first,
    const fs::path& second,
    const std::string& codec_name,
    const std::string& what) {
  const Mp4Index of_first = IndexOf(first), of_second = IndexOf(second);
  const Whole whole_first = DecodeWhole(first, kBt709), whole_second = DecodeWhole(second, kBt709);
  const bool hevc = of_first.codec == Mp4Index::Codec::kHevc;
  Check(
      of_second.codec == of_first.codec && of_second.width == of_first.width && of_second.height == of_first.height &&
          of_first.nal_length_size == 4 && of_second.nal_length_size == 4,
      what + ": the two fixtures are not of one kind");
  const std::vector<uint32_t>& sync = of_first.video.sync;
  const std::vector<uint32_t>& sync_second = of_second.video.sync;
  Check(sync.size() == 3 && sync_second.size() == 3, what + ": the fixtures' sync samples");
  const std::string sets = SetsOf(of_second);
  Check(!sets.empty() && sets != SetsOf(of_first), what + ": the two fixtures have the same parameter sets");
  std::string bytes = ReadFile(first);
  const std::string bytes_second = ReadFile(second);
  // The first file's key samples bring no parameter sets: they are decoded with the record's.
  for (const uint32_t sample : sync)
    for (const Unit& unit : UnitsOf(bytes.substr(of_first.video.offset[sample], of_first.video.size[sample]), hevc))
      Check(!IsParameterSet(unit.type, hevc), what + ": a key sample of the first fixture brings parameter sets");
  Mp4Index joined = of_first;
  const auto first_samples = static_cast<uint32_t>(of_first.video.samples());
  for (const uint32_t sample : sync_second) {
    const std::string own = sets + bytes_second.substr(of_second.video.offset[sample], of_second.video.size[sample]);
    joined.video.sync.push_back(static_cast<uint32_t>(joined.video.samples()));
    joined.video.offset.push_back(bytes.size());
    joined.video.size.push_back(static_cast<uint32_t>(own.size()));
    bytes += own;
  }
  joined.file_size = bytes.size();
  const fs::path source = directory / (codec_name + "-joined.mp4");
  WriteFile(source, bytes);

  auto reader = Opened(source, joined);
  const auto of_the_first = [&](size_t i, const std::string& when) {
    Same(reader->Read(sync[i]), whole_first, sync[i], what + ", a sample of the first file " + when);
  };
  const auto of_the_second = [&](size_t i) {
    Same(reader->Read(first_samples + i), whole_second, sync_second[i], what + ", a sample with sets of its own");
  };
  of_the_first(0, "before any sample with sets of its own");
  of_the_first(1, "before any sample with sets of its own");
  of_the_second(0);
  of_the_first(0, "after a sample with sets of its own");
  of_the_first(1, "after a sample with sets of its own");
  of_the_second(1);
  of_the_first(2, "after two samples with sets of their own");
  of_the_second(2);
  of_the_second(0);
  of_the_first(0, "after every sample with sets of its own");
  // The pictures of the two files differ: a reader that answered with one file's for the other's would not pass.
  for (size_t i = 0; i < sync.size(); ++i)
    Check(
        whole_first.filtered[sync[i]] != whole_second.filtered[sync_second[i]],
        what + ": the two fixtures' pictures do not differ");
}

// A key picture of four slices, with its size in the index cut so that slices are missing: every slice after
// the first, and the last alone. libavcodec's H.264 decoder gives a picture all the same, with the missing
// parts painted from what it has, returns no error, and says what it did in the frame's error flags. The
// reader has no picture then.
void MissingSlices(const fs::path& source, const std::string& what) {
  const Mp4Index index = IndexOf(source);
  const Whole whole = DecodeWhole(source, kBt709);
  Check(index.codec == Mp4Index::Codec::kH264 && index.video.sync.size() == 3, what + ": the fixture");
  const uint32_t key = index.video.sync[1];
  const std::string sample = ReadFile(source).substr(index.video.offset[key], index.video.size[key]);
  std::vector<Unit> slices;
  for (const Unit& unit : UnitsOf(sample, false))
    if (unit.type == 5)
      slices.push_back(unit);
  Check(slices.size() == 4, what + ": the fixture's key picture has " + std::to_string(slices.size()) + " slices");
  for (const size_t kept : {slices.front().end, slices.back().begin}) {
    Mp4Index cut = index;
    cut.video.size[key] = static_cast<uint32_t>(kept);
    auto reader = Opened(source, cut);
    RefusedByDecoder(
        reader->Read(key).status(),
        absl::StatusCode::kDataLoss,
        source.string() + ": video sample " + std::to_string(key) +
            " decodes to a picture its decoder reports a fault in",
        what + ", the sample cut after " + std::to_string(kept) + " of its " + std::to_string(sample.size()) +
            " bytes");
    Same(reader->Read(index.video.sync[2]), whole, index.video.sync[2], what + ": after a picture with slices missing");
  }
  Same(Opened(source, index)->Read(key), whole, key, what + ": the picture with its four slices");
}

// An HEVC key picture of several slices, stated without all but its first. libavcodec's HEVC decoder does not
// say that slices are missing, and the rows no slice decoded are what the picture's memory held before. The
// reader's decoders take that memory from the reader, which clears it for every picture, as a decoder that
// was just opened has its own cleared. So the picture is the same whatever the reader read before it, and
// the one a reader of its own gives. That is so where the slices that are missing are the picture's last, as
// here. With a slice missing above one that is there, in a stream that filters across the edges of its
// slices, FFmpeg 6.1's HEVC decoder filters that edge by quantisers it reads from a table it never cleared,
// and the rows there differ from read to read: no case holds such a picture to anything. Where a libavcodec
// does report the missing slices, every such read is refused alike.
void UndecodedPart(const fs::path& source, const std::string& what) {
  const Mp4Index index = IndexOf(source);
  const Whole whole = DecodeWhole(source, kBt709);
  Check(index.codec == Mp4Index::Codec::kHevc && index.video.sync.size() == 3, what + ": the fixture");
  const std::vector<uint32_t>& sync = index.video.sync;
  const uint32_t key = sync[1];
  const std::string sample = ReadFile(source).substr(index.video.offset[key], index.video.size[key]);
  std::vector<Unit> slices;
  for (const Unit& unit : UnitsOf(sample, true))
    if (unit.type < 32)
      slices.push_back(unit);
  Check(slices.size() >= 2, what + ": the fixture's key picture has " + std::to_string(slices.size()) + " slices");
  Mp4Index cut = index;
  cut.video.size[key] = static_cast<uint32_t>(slices.front().end);
  const auto alone = Opened(source, cut)->Read(key);
  auto reader = Opened(source, cut);
  Same(reader->Read(sync[0]), whole, sync[0], what + ": the first key picture");
  const auto after_first = reader->Read(key);
  Same(reader->Read(sync[2]), whole, sync[2], what + ": the last key picture");
  const auto after_last = reader->Read(key);
  const auto again = reader->Read(key);
  for (const auto* read : {&after_first, &after_last, &again}) {
    if (!alone.ok()) {
      Check(read->status() == alone.status(), what + ": refused by a reader of its own and not after other reads");
      continue;
    }
    Check(
        read->ok(), what + ": a reader of its own has a picture, and after other reads: " + read->status().ToString());
    Check(
        (*read)->pixels == alone->pixels,
        what + ": the rows that no slice decoded are not those a reader of its own gives: an earlier read shows");
  }
  if (alone.ok())
    Check(Pixels(*alone) != whole.filtered[key], what + ": the picture without its slices is the whole picture");
  else
    std::cout << "NOTE: this libavcodec reports an HEVC picture with slices missing (" << alone.status()
              << "); that its undecoded rows show no earlier read was not checked\n";
}

// Pictures of two sizes through one reader. The memory of the decoders' pictures is laid out for pictures of
// one size, and anew when a picture of another size comes. The source here is made by hand: a file whole,
// and after it a key sample of another file, of smaller pictures, behind that file's parameter sets; its
// index is the first file's with that sample added. The smaller picture is read first, so that the memory
// laid out for it is too little for the pictures read after it. It is refused as a picture of another size
// than the index states, and the samples read after it and around its next read are their pictures.
void TwoSizes(
    const fs::path& directory,
    const fs::path& first,
    const fs::path& smaller,
    const std::string& codec_name,
    const std::string& what) {
  const Mp4Index index = IndexOf(first), of_smaller = IndexOf(smaller);
  const Whole whole = DecodeWhole(first, kBt709), whole_smaller = DecodeWhole(smaller, kBt709);
  Check(
      of_smaller.codec == index.codec && index.nal_length_size == 4 && of_smaller.nal_length_size == 4 &&
          index.video.sync.size() >= 3 && of_smaller.video.sync.size() >= 2,
      what + ": the two fixtures");
  // A picture of the smaller file takes less memory than one of the first, as libavcodec lays it out.
  Check(
      whole_smaller.memory > 0 && whole_smaller.memory < whole.memory,
      what + ": the second fixture's pictures take no less memory than the first's");
  std::string bytes = ReadFile(first);
  const std::string bytes_smaller = ReadFile(smaller);
  const uint32_t key = of_smaller.video.sync[1];
  const std::string own =
      SetsOf(of_smaller) + bytes_smaller.substr(of_smaller.video.offset[key], of_smaller.video.size[key]);
  Mp4Index joined = index;
  const auto added = static_cast<uint32_t>(joined.video.samples());
  joined.video.sync.push_back(added);
  joined.video.offset.push_back(bytes.size());
  joined.video.size.push_back(static_cast<uint32_t>(own.size()));
  bytes += own;
  joined.file_size = bytes.size();
  const fs::path source = directory / (codec_name + "-two-sizes.mp4");
  WriteFile(source, bytes);
  auto reader = Opened(source, joined);
  const std::vector<uint32_t>& sync = index.video.sync;
  for (int round = 0; round < 2; ++round) {
    Refused(
        reader->Read(added).status(),
        absl::StatusCode::kFailedPrecondition,
        source.string() + ": video sample " + std::to_string(added) + " decodes to a picture of " +
            std::to_string(of_smaller.width) + "x" + std::to_string(of_smaller.height) + " where the track states " +
            std::to_string(index.width) + "x" + std::to_string(index.height),
        what);
    Same(reader->Read(sync[round]), whole, sync[round], what + ", after a smaller picture");
    Same(reader->Read(sync[round + 1]), whole, sync[round + 1], what + ", after a smaller picture and another");
  }
}

// A reader decodes on its caller's thread and starts none: it leaves none behind when it has read, and it
// opens and reads where this process may start no thread at all, which is what tells of a thread that a
// decoder starts and ends inside a read. And its file can be any descriptor, 0 among them, which it closes
// like any other.
void OneThreadAnyDescriptor(const fs::path& source) {
  const Mp4Index index = IndexOf(source);
  const auto threads = [] {
    return std::distance(fs::directory_iterator("/proc/self/task"), fs::directory_iterator());
  };
  const auto before = threads();
  {
    auto reader = Opened(source, index);
    Check(reader->Read(0).ok() && threads() == before, "A reader started a thread");
  }
  // No thread and no process more for this user: a thread that is started now fails, unless this process is
  // one the limit does not hold, as root's are.
  struct rlimit allowed {};
  Check(::getrlimit(RLIMIT_NPROC, &allowed) == 0, "Cannot read how many threads this process may start");
  const struct rlimit none {
    0, allowed.rlim_max
  };
  Check(::setrlimit(RLIMIT_NPROC, &none) == 0, "Cannot bound this process's threads");
  bool starts = true;
  try {
    std::thread([] {}).join();
  } catch (const std::system_error&) {
    starts = false;
  }
  absl::Status without_threads = absl::OkStatus();
  if (!starts) {
    const auto reader = KeyframeReader::Open(source, index);
    without_threads = reader.ok() ? (*reader)->Read(0).status() : reader.status();
  }
  Check(::setrlimit(RLIMIT_NPROC, &allowed) == 0, "Cannot lift the bound on this process's threads");
  if (starts)
    std::cout << "SKIPPED: this process starts threads whatever its limit says; that a reader starts no thread "
                 "inside a read was not checked\n";
  Check(without_threads.ok(), "A reader where this process may start no thread: " + without_threads.ToString());
  const int kept = ::dup(STDIN_FILENO);
  Check(kept > STDIN_FILENO && ::close(STDIN_FILENO) == 0, "Cannot set the test's standard input aside");
  bool read = false, was_zero = false;
  {
    const auto reader = KeyframeReader::Open(source, index);
    was_zero = ::fcntl(STDIN_FILENO, F_GETFD) != -1;
    read = reader.ok() && (*reader)->Read(0).ok();
  }
  const bool closed = ::fcntl(STDIN_FILENO, F_GETFD) == -1;
  Check(::dup2(kept, STDIN_FILENO) == STDIN_FILENO && ::close(kept) == 0, "Cannot put the test's standard input back");
  Check(was_zero, "The reader's file was not descriptor 0");
  Check(read, "A reader whose file is descriptor 0 does not read");
  Check(closed, "A reader whose file was descriptor 0 left it open");
}

// What the decoder may allocate follows the size the index states: an index of far smaller pictures
// than the stream's leaves the decoder no room for one. The index here states the smallest square
// pictures whose two bytes a pixel still let the sample through.
void SmallerIndex(const fs::path& source, const std::string& what) {
  Mp4Index index = IndexOf(source);
  const uint32_t key = index.video.sync[1];
  int side = 1;
  while (2 * side * side < static_cast<int>(index.video.size[key]))
    ++side;
  Check((side + 64) * (side + 64) < index.width * index.height, what + ": the fixture's key picture is too large");
  index.width = side;
  index.height = side;
  NoPicture(source, index, key, what);
}

// A read asks libavutil for more than its sample: it opens a decoder, and the decoder's pictures take
// their memory from the reader. Whatever block libavutil refuses on the way, the read ends by name and the
// process goes on: under each of a row of limits on one block, from next to nothing to more than a read of
// this file asks for, a first read of a reader gives the picture, or says that it does not fit in memory,
// or that the sample does not decode, with libavcodec's words for no memory; and with the limit lifted the
// same reader reads the picture. Under a limit one byte below the largest plane of a picture, which
// libavcodec's H.264 decoder answers with no picture and no error, the read says that the picture does not
// fit in memory.
void RefusedBlocks(const fs::path& source, const std::string& what) {
  const Mp4Index index = IndexOf(source);
  const Whole whole = DecodeWhole(source, kBt709);
  const uint32_t key = index.video.sync[1];
  int pictures = 0, no_room = 0, no_decode = 0;
  // The first limit is the byte below the largest plane, the row follows.
  std::vector<size_t> limits = {static_cast<size_t>(whole.plane - 1)};
  for (size_t limit = 64; limit < (size_t{16} << 20); limit += limit / 4)
    limits.push_back(limit);
  for (size_t at = 0; at < limits.size(); ++at) {
    const size_t limit = limits[at];
    auto reader = Opened(source, index);
    av_max_alloc(limit);
    const auto picture = reader->Read(key);
    av_max_alloc(INT_MAX);
    const std::string under =
        what + ", a read where libavutil allocates no block above " + std::to_string(limit) + " bytes";
    if (at == 0)
      Refused(
          picture.status(),
          absl::StatusCode::kResourceExhausted,
          "A picture of the key-frame reader does not fit in memory",
          under + ", a byte less than the picture's largest plane");
    if (picture.ok()) {
      Same(picture, whole, key, under);
      ++pictures;
    } else if (picture.status().code() == absl::StatusCode::kResourceExhausted) {
      Refused(
          picture.status(),
          absl::StatusCode::kResourceExhausted,
          "A picture of the key-frame reader does not fit in memory",
          under);
      ++no_room;
    } else {
      Refused(
          picture.status(),
          absl::StatusCode::kDataLoss,
          source.string() + ": video sample " + std::to_string(key) + " does not decode (Cannot allocate memory)",
          under);
      ++no_decode;
    }
    Same(reader->Read(key), whole, key, under + ", once it allocates again");
  }
  std::cout << what << ": under a row of limits on one block of libavutil's, " << no_room
            << " first reads do not fit in memory, " << no_decode << " do not decode for no memory, and " << pictures
            << " give the picture\n";
  // The row reaches from limits no read fits under to limits every read fits under.
  Check(pictures >= 3 && no_room >= 20, what + ": the limits on one block do not reach from too little to enough");
}

#if !defined(__SANITIZE_ADDRESS__)
// How far this process may grow, held to `more` bytes beyond its size now for one call.
template <typename Call>
auto Tight(uint64_t more, Call&& call) {
  struct rlimit before {};
  Check(::getrlimit(RLIMIT_AS, &before) == 0, "Cannot read how far this process may grow");
  uint64_t pages = 0;
  std::ifstream("/proc/self/statm") >> pages;
  Check(pages > 0, "Cannot read this process's size");
  const uint64_t size = pages * static_cast<uint64_t>(::sysconf(_SC_PAGESIZE));
  const struct rlimit tight {
    static_cast<rlim_t>(size + more), before.rlim_max
  };
  Check(::setrlimit(RLIMIT_AS, &tight) == 0, "Cannot bound this process's size");
  auto result = call();
  Check(::setrlimit(RLIMIT_AS, &before) == 0, "Cannot lift the bound on this process's size");
  return result;
}
// What does not fit in memory is an error, not the end of the process.
void NoRoom(const fs::path& directory, const fs::path& source) {
  const auto exhausted = absl::StatusCode::kResourceExhausted;
  const std::string reader_words = "The key-frame reader does not fit in memory";
  const std::string picture_words = "A picture of the key-frame reader does not fit in memory";
  const Mp4Index index = IndexOf(source);
  const uint64_t room = uint64_t{32} << 20;
  // The picture the converter writes: 104 MiB for the largest pictures.
  Mp4Index large = index;
  large.width = 8192;
  large.height = 4352;
  Check(KeyframeReader::Open(source, large).ok(), "A reader for the largest pictures");
  Refused(
      Tight(room, [&] { return KeyframeReader::Open(source, large).status(); }),
      exhausted,
      reader_words,
      "No room for the converter's picture");
  // What the reader keeps of the index: 96 MiB for eight million samples.
  Mp4Index many = index;
  many.video.offset.resize(size_t{1} << 23, index.video.offset.back());
  many.video.size.resize(size_t{1} << 23, index.video.size.back());
  Check(KeyframeReader::Open(source, many).ok(), "A reader for eight million samples");
  Refused(
      Tight(room, [&] { return KeyframeReader::Open(source, many).status(); }),
      exhausted,
      reader_words,
      "No room for the index");
  // libavutil's own limit on one block. With next to nothing allowed, the first things a reader
  // asks libavutil for are refused; with two megabytes allowed and a configuration record of four,
  // the copy of the record alone is.
  av_max_alloc(64);
  const absl::Status no_block = KeyframeReader::Open(source, index).status();
  av_max_alloc(INT_MAX);
  Refused(no_block, exhausted, reader_words, "No block from libavutil");
  Mp4Index long_record = index;
  long_record.codec_configuration.resize(size_t{4} << 20);
  av_max_alloc(size_t{2} << 20);
  const absl::Status no_record = KeyframeReader::Open(source, long_record).status();
  av_max_alloc(INT_MAX);
  Refused(no_record, exhausted, reader_words, "No room for a configuration record of four megabytes");
  Check(KeyframeReader::Open(source, index).ok(), "A reader once libavutil allocates again");
  // A sample: 64 MiB, the largest a picture of 8192x4096 may be, in a file with a hole for it.
  const fs::path holed = directory / "holed.mp4";
  WriteFile(holed, ReadFile(source));
  fs::resize_file(holed, index.file_size + (uint64_t{80} << 20));
  Mp4Index roomy = index;
  roomy.file_size = index.file_size + (uint64_t{80} << 20);
  roomy.width = 8192;
  roomy.height = 4096;
  roomy.video.size[0] = 2 * 8192 * 4096;
  roomy.video.offset[0] = index.file_size;
  auto of_holed = Opened(holed, roomy);
  Refused(Tight(room, [&] { return of_holed->Read(0).status(); }), exhausted, picture_words, "No room for a sample");
  // With room, the reader goes on to find that the hole is no picture.
  Check(of_holed->Read(0).status().code() != exhausted, "A sample of a hole, with room for it");
}
#endif

#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
// The bytes this process holds from its allocator, the ones it mapped by themselves included.
size_t Held() {
  const struct mallinfo2 now = ::mallinfo2();
  return now.uordblks + now.hblkhd;
}
// Readers come and go and leave nothing behind: the ones that read, the ones that were refused when
// they opened their file, and the ones whose sample was refused. After fifty rounds of them, each of
// five readers, the process holds what it held before, to within what the allocator's own
// bookkeeping moves by (some hundred bytes in hundreds of rounds, measured: a block given out again
// for a smaller request). The least a reader could keep, one empty frame, is some hundred bytes each.
void LeavesNothing(const fs::path& source, const fs::path& grown) {
  const Mp4Index index = IndexOf(source);
  const uint32_t key = index.video.sync[1];
  Mp4Index listed = index, cut = index, other = index;
  listed.video.sync.insert(listed.video.sync.begin() + 1, 3);
  cut.video.size[key] -= 5;
  other.codec_configuration = std::string("\x01\x02\x03", 3);
  const auto round = [&] {
    bool as_expected = true;
    {
      const auto reader = KeyframeReader::Open(source, index);
      as_expected &= reader.ok() && (*reader)->Read(key).ok() && (*reader)->Read(key).ok() && (*reader)->Read(0).ok();
    }
    as_expected &= KeyframeReader::Open(grown, index).status().code() == absl::StatusCode::kAborted;
    as_expected &= !KeyframeReader::Open(source, other).ok() || index.codec != Mp4Index::Codec::kH264;
    {
      const auto reader = KeyframeReader::Open(source, listed);
      as_expected &= reader.ok() && !(*reader)->Read(3).ok() && (*reader)->Read(key).ok();
    }
    {
      const auto reader = KeyframeReader::Open(source, cut);
      as_expected &= reader.ok() && !(*reader)->Read(key).ok();
    }
    return as_expected;
  };
  // Twice first: what libavcodec and libswscale set up once for a process is set up.
  Check(round() && round(), "A round of readers");
  const size_t before = Held();
  bool as_expected = true;
  for (int i = 0; i < 50; ++i)
    as_expected &= round();
  const size_t after = Held();
  Check(as_expected, "Fifty rounds of readers");
  Check(
      after <= before + 16384,
      "Fifty rounds of readers left " + std::to_string(after - before) + " bytes behind in this process");
}
// A reader holds a decoder and a converter only inside a read: Read opens the one for its sample, makes the
// other for the decoder's picture, and lets both go before it returns, with a picture or with a refusal.
// What a reader keeps of its decoders is the memory their pictures lay in, which the next decoder takes
// again; of its converters it keeps nothing. So what this process holds does not grow from read to read:
// after three reads of a sample it holds what it held after one, and after a second read that was refused
// once its sample had decoded what it held after the first, which here is a read under an index of another
// width. And after its first read a reader holds one picture's memory more than before it, not a decoder
// with its tables as well: less than a picture and a half, on a stream whose key pictures name no other
// picture (for one that does, libavcodec makes that one up, a picture more). The memory itself is what
// libavcodec allocates for such a picture when it is left to: a reader's first read leaves the bytes of the
// buffers that libavcodec's own decoder gave a picture of this file, to within what three pools take for
// themselves, whether it was refused once its sample had decoded or gave a picture. A converter that is
// kept after the picture is about 61,000 bytes beside them, with FFmpeg 6.1. Says what is wrong, or nothing.
std::string NoDecoderBetweenReads(const fs::path& source, const std::string& what) {
  const Mp4Index index = IndexOf(source);
  // The bytes of the buffers that libavcodec's own decoder gave a picture of this file.
  const int64_t own = DecodeWhole(source, kBt709).memory;
  Check(index.video.sync.size() >= 2, what + ": the fixture's sync samples");
  const uint32_t key = index.video.sync[1];
  // A decoded picture of 4:2:0 at eight bits, without what the decoder lays around it.
  const int64_t decoded = int64_t{index.width} * index.height * 3 / 2;
  auto reader = Opened(source, index);
  const auto none = static_cast<int64_t>(Held());
  Check(reader->Read(key).ok(), what + ": a first read");
  const auto one = static_cast<int64_t>(Held());
  Check(reader->Read(key).ok() && reader->Read(key).ok(), what + ": two more reads");
  const auto three = static_cast<int64_t>(Held());
  Mp4Index wider = index;
  wider.width += 1;
  auto of_wider = Opened(source, wider);
  const auto before_refusal = static_cast<int64_t>(Held());
  const auto refusal = [&] {
    Refused(
        of_wider->Read(key).status(),
        absl::StatusCode::kFailedPrecondition,
        source.string() + ": video sample " + std::to_string(key) + " decodes to a picture of " +
            std::to_string(index.width) + "x" + std::to_string(index.height) + " where the track states " +
            std::to_string(wider.width) + "x" + std::to_string(index.height),
        what + ": a read under an index of another width");
    return static_cast<int64_t>(Held());
  };
  const int64_t refused_once = refusal(), refused_twice = refusal();
  std::cout << what << ": this process holds " << none << " bytes before a reader's first read, " << one
            << " after one read of a sample and " << three << " after three; " << refused_once - before_refusal
            << " more after a first read that was refused once its sample had decoded, where libavcodec's own "
               "buffers for a picture are "
            << own << ", and " << refused_twice - refused_once << " more after a second; a decoded picture is "
            << decoded << " bytes\n";
  std::string wrong;
  const auto held = [&](int64_t more, int64_t most, const std::string& when, const std::string& why) {
    if (more >= most)
      wrong += (wrong.empty() ? "" : " ") + what + ": " + when + " this process holds " + std::to_string(more) +
          " bytes more, where a decoded picture is " + std::to_string(decoded) + " bytes: " + why + ".";
  };
  // Half a picture tells growth from none: a picture of a decoder's more is the decoded picture and more.
  held(three - one, decoded / 2, "after three reads of a sample than after one", "what the reader keeps grows");
  held(
      refused_twice - refused_once,
      decoded / 2,
      "after a second read that was refused once its sample had decoded than after the first",
      "what the reader keeps grows");
  // A picture and a half tells one picture's memory from a decoder: a decoder that is kept holds that
  // memory and its own tables, a picture and four fifths at the least here.
  held(
      one - none,
      decoded * 3 / 2,
      "after a reader's first read than before it",
      "the reader keeps more than one picture's memory, a decoder with it");
  // The reader's memory for a picture against libavcodec's own: the pools' own few hundred bytes apart.
  const int64_t apart = refused_once - before_refusal - own;
  if (own <= 0 || apart < 0 || apart >= 4096)
    wrong += (wrong.empty() ? "" : " ") + what + ": a reader's first read leaves " +
        std::to_string(refused_once - before_refusal) + " bytes where the buffers libavcodec allocates for a picture " +
        "are " + std::to_string(own) + ": the memory of the reader's pictures is not laid out as libavcodec's.";
  // The same of a first read that gave a picture: that memory, and no converter beside it.
  const int64_t beside = one - none - own;
  if (beside < 0 || beside >= 4096)
    wrong += (wrong.empty() ? "" : " ") + what + ": a reader's first read that gave a picture leaves " +
        std::to_string(one - none) + " bytes where the buffers libavcodec allocates for a picture are " +
        std::to_string(own) + ": the reader keeps more than its pictures' memory, a converter with it.";
  return wrong;
}
#endif

// A stream written by hand, which no decoder takes: on every host.
void Made(const fs::path& directory, bool hevc) {
  const fs::path source = directory / (hevc ? "made-hevc.mp4" : "made-h264.mp4");
  test::SyntheticMp4 shape;
  shape.hevc = hevc;
  shape.index_first = true;
  WriteFile(source, test::MakeSyntheticMp4(shape));
  const Mp4Index index = IndexOf(source);
  const Decoders decoders = DecodersFor(hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264);
  const std::string codec = hevc ? "HEVC" : "H.264";
  // What the reader says of the build before anything is opened is what Open then does: a software decoder
  // or none, and the names of the decoders that are none.
  {
    std::string others;
    const Mp4Index::Codec asked = hevc ? Mp4Index::Codec::kHevc : Mp4Index::Codec::kH264;
    std::string hardware;
    for (const std::string& name : decoders.names)
      hardware += (hardware.empty() ? "" : ", ") + name;
    Check(
        KeyframeReader::DecodesInSoftware(asked, &others) == decoders.software &&
            KeyframeReader::DecodesInSoftware(asked) == decoders.software,
        "Whether this build decodes " + codec + " in software is not what libavcodec's decoders say");
    Check(
        decoders.software || others == hardware,
        "The decoders for " + codec + " that decode on hardware are said as \"" + others + "\", not as \"" + hardware +
            "\"");
  }
  if (decoders.software) {
    // Its parameter sets and its pictures are made-up bytes.
    NoPicture(source, index, 0, "A made-up " + codec + " stream");
    return;
  }
  const auto reader = KeyframeReader::Open(source, index);
  // This build's libavcodec decodes the codec on hardware or not at all: the reader says which.
  std::string names;
  for (const std::string& name : decoders.names)
    names += (names.empty() ? "" : ", ") + name;
  Refused(
      reader.status(),
      absl::StatusCode::kUnimplemented,
      "libavcodec here has no software decoder for " + codec + " (" +
          (names.empty() ? "it has no decoder for it at all" : "it has " + names + ", which decode on hardware") +
          "): the key-frame reader decodes on the CPU",
      "A build without a software decoder for " + codec);
  std::cout << "NOTE: this build's libavcodec has no software decoder for " << codec
            << " (its decoders for it: " << (names.empty() ? "none" : names) << "); the reader refuses by name\n";
}

} // namespace

int main() {
  try {
    // Few descriptors, so that one left open at every reader is noticed.
    const struct rlimit descriptors {
      128, 128
    };
    Check(::setrlimit(RLIMIT_NOFILE, &descriptors) == 0, "Cannot bound the test's descriptors");
    // The refusals make libavcodec talk. What the reader makes of each is held below.
    av_log_set_level(AV_LOG_FATAL);
    test::Directory root;
    Made(root.path, false);
    Made(root.path, true);

    const bool h264 = DecodersFor(AV_CODEC_ID_H264).software && CanEncode(H264({}));
    const bool hevc = DecodersFor(AV_CODEC_ID_HEVC).software && CanEncode(Hevc({}));
    if (h264) {
      // A working file, its index last, as GStreamer leaves one.
      const fs::path working = root.path / "h264.mp4";
      Encode(working, H264(kTagged));
      HeldToColours(working, kBt709, {kBt601, kBt709Full}, "H.264");
      Refusals(root.path, working, "h264");
      // Two encodes whose picture parameter sets differ under one id: the quantiser a picture starts from.
      const fs::path sets_first = root.path / "h264-sets-first.mp4", sets_second = root.path / "h264-sets-second.mp4";
      Encode(sets_first, H264(Tagged({"-qp", "20"})), "160x96", "1");
      Encode(sets_second, H264(Tagged({"-qp", "35"})), "160x96", "1");
      OwnParameterSets(root.path, sets_first, sets_second, "h264", "H.264 with samples that bring parameter sets");
      // The same of two encodes that differ in what they name of their colours: the one above names BT.709
      // and limited range, this one names nothing and is read as BT.601. Each way round: the record names
      // nothing and the samples' own sets name BT.709, and the record names BT.709 and the samples' own
      // sets nothing.
      const fs::path sets_unnamed = root.path / "h264-sets-unnamed.mp4";
      Encode(sets_unnamed, H264({"-pix_fmt", "yuv420p", "-qp", "35"}), "160x96", "1");
      Check(
          DecodeWhole(sets_first, kBt709).matrix == AVCOL_SPC_BT709 &&
              DecodeWhole(sets_unnamed, kBt601).matrix == AVCOL_SPC_UNSPECIFIED,
          "The two H.264 fixtures that differ in what they name of their colours do not");
      OwnParameterSets(
          root.path,
          sets_unnamed,
          sets_first,
          "h264-unnamed-first",
          "H.264 whose record names no colours, with samples whose own sets name BT.709");
      OwnParameterSets(
          root.path,
          sets_first,
          sets_unnamed,
          "h264-named-first",
          "H.264 whose record names BT.709, with samples whose own sets name no colours");
      const fs::path sliced = root.path / "h264-sliced.mp4";
      Encode(sliced, H264(Tagged({"-slices", "4"})), "160x96", "1");
      MissingSlices(sliced, "H.264 of four slices");
      SmallerIndex(working, "H.264 under an index of smaller pictures");
      OneThreadAnyDescriptor(working);
      // A decoder asks for blocks of some hundred kilobytes whatever the picture's size; a picture of
      // 1920x1080 takes larger ones, so that there the picture's memory is what a limit refuses.
      RefusedBlocks(working, "H.264");
      const fs::path large = root.path / "h264-large.mp4";
      Encode(large, H264(kTagged), "1920x1080", "1");
      RefusedBlocks(large, "H.264 of 1920x1080");
#if !defined(__SANITIZE_ADDRESS__)
      NoRoom(root.path, working);
#endif
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
      LeavesNothing(working, root.path / "h264-grown.mp4");
#endif
      // A stream that names no matrix is read as BT.601, and so is one that names RGB's; a stream
      // of full range as that.
      const fs::path unnamed = root.path / "h264-unnamed.mp4";
      Encode(unnamed, H264({"-pix_fmt", "yuv420p"}), "160x96", "1");
      HeldToColours(unnamed, kBt601, {kBt709}, "H.264 that names no matrix");
      const fs::path identity = root.path / "h264-identity.mp4";
      Encode(identity, H264({"-pix_fmt", "yuv420p", "-color_range", "tv", "-colorspace", "rgb"}), "160x96", "1");
      HeldToColours(identity, kBt601, {kBt709}, "H.264 that names RGB's matrix");
      const fs::path full = root.path / "h264-full.mp4";
      Encode(full, H264({"-pix_fmt", "yuvj420p", "-color_range", "pc", "-colorspace", "bt709"}), "160x96", "1");
      HeldToColours(full, kBt709Full, {kBt709}, "H.264 of full range");
      // That fixture's pictures have the full-range name of their pixel format. libswscale says with every
      // converter it makes for such a name that the name is deprecated. The reader makes its converters for
      // the plain format and tells them the range, so reads of such pictures do not make libswscale say it.
      Check(
          DecodeWhole(full, kBt709Full).format == AV_PIX_FMT_YUVJ420P,
          "The full-range H.264 fixture's pixel format does not have the full-range name");
      const int of_the_name = DeprecatedNames([] {
        sws_freeContext(sws_getContext(
            64, 64, AV_PIX_FMT_YUVJ420P, 64, 64, AV_PIX_FMT_RGB24, SWS_BICUBIC, nullptr, nullptr, nullptr));
      });
      if (of_the_name == 0) {
        std::cout << "NOTE: this libswscale does not say that the full-range name of a pixel format is deprecated; "
                     "that reads of pictures of such a format do not make it say so was not checked\n";
      } else {
        const Mp4Index full_index = IndexOf(full);
        auto of_full = Opened(full, full_index);
        const int said = DeprecatedNames([&] {
          for (const uint32_t sample : full_index.video.sync)
            Check(of_full->Read(sample).ok(), "A read of the full-range H.264 fixture");
        });
        Check(
            said == 0,
            "In " + std::to_string(full_index.video.sync.size()) +
                " reads of pictures of a full-range pixel format libswscale said " + std::to_string(said) +
                " times that the format's name is deprecated");
      }
      // A width that is no multiple of eight or sixteen: the row's last pixels, and a coded picture
      // larger than the shown one.
      const fs::path odd = root.path / "h264-odd.mp4";
      Encode(odd, H264(kTagged), "166x90", "1");
      HeldToColours(odd, kBt709, {kBt601}, "H.264 of 166x90");
      const fs::path small = root.path / "h264-small.mp4";
      Encode(small, H264(kTagged), "96x64", "1");
      TwoSizes(root.path, working, small, "h264", "H.264 of two picture sizes through one reader");
      // A pixel format the reader does not take.
      const fs::path dense = root.path / "h264-444.mp4";
      Encode(dense, H264({"-pix_fmt", "yuv444p"}), "160x96", "1");
      const Mp4Index dense_index = IndexOf(dense);
      Refused(
          Opened(dense, dense_index)->Read(0).status(),
          absl::StatusCode::kFailedPrecondition,
          dense.string() +
              ": video sample 0 decodes to pixel format yuv444p: the key-frame reader takes 4:2:0 at eight or ten bits",
          "A stream of 4:4:4");
    } else {
      std::cout << "SKIPPED: this host cannot make or cannot decode an H.264 file (ffmpeg without a generated source, "
                   "libx264 or aac, or libavcodec without a software decoder); the H.264 cases that decode did not "
                   "run\n";
    }
    if (hevc) {
      // A published file, its index first: the working file remuxed, as publication does it.
      const fs::path working = root.path / "hevc-working.mp4", published = root.path / "hevc.mp4";
      Encode(working, Hevc(kTagged));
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
      HeldToColours(published, kBt709, {kBt601, kBt709Full}, "HEVC");
      Refusals(root.path, published, "hevc");
      // Two encodes whose sequence parameter sets differ under one id: the second has scaling lists.
      const fs::path sets_first = root.path / "hevc-sets-first.mp4", sets_second = root.path / "hevc-sets-second.mp4";
      Encode(sets_first, Hevc(kTagged), "160x96", "1");
      Encode(sets_second, Hevc(kTagged, "scaling-list=default:"), "160x96", "1");
      OwnParameterSets(root.path, sets_first, sets_second, "hevc", "HEVC with samples that bring parameter sets");
      SmallerIndex(published, "HEVC under an index of smaller pictures");
      const fs::path odd = root.path / "hevc-odd.mp4";
      Encode(odd, Hevc(kTagged), "166x90", "1");
      HeldToColours(odd, kBt709, {kBt601}, "HEVC of 166x90");
      const fs::path small = root.path / "hevc-small.mp4";
      Encode(small, Hevc(kTagged), "96x64", "1");
      TwoSizes(root.path, published, small, "hevc", "HEVC of two picture sizes through one reader");
      const fs::path sliced = root.path / "hevc-sliced.mp4";
      Encode(sliced, Hevc(kTagged, "slices=4:"), "320x192", "1");
      UndecodedPart(sliced, "HEVC of several slices, all but the first missing");
    } else {
      std::cout << "SKIPPED: this host cannot make or cannot decode an HEVC file (ffmpeg without libx265, or "
                   "libavcodec without a software decoder); the HEVC cases that decode did not run\n";
    }
    // Ten bits, where this host's encoders make them.
    const std::vector<std::string> deep = {"-pix_fmt", "yuv420p10le", "-color_range", "tv", "-colorspace", "bt709"};
    if (hevc && CanEncode(Hevc(deep))) {
      const fs::path source = root.path / "hevc-ten.mp4";
      Encode(source, Hevc(deep), "166x90", "1");
      const Whole whole = EverySyncSample(source, kBt709, "HEVC of ten bits");
      Check(whole.format == AV_PIX_FMT_YUV420P10, "The ten-bit HEVC fixture is not ten bits");
    } else {
      std::cout << "SKIPPED: this host cannot make or cannot decode an HEVC file of ten bits; that case did not run\n";
    }
    // Ten bits of full range: no pixel format says so, the frame's range alone does.
    const std::vector<std::string> deep_full = {
        "-pix_fmt", "yuv420p10le", "-color_range", "pc", "-colorspace", "bt709"};
    if (hevc && CanEncode(Hevc(deep_full))) {
      const fs::path source = root.path / "hevc-ten-full.mp4";
      Encode(source, Hevc(deep_full), "166x90", "1");
      const Whole whole = EverySyncSample(source, kBt709Full, "HEVC of ten bits and full range");
      Check(
          whole.format == AV_PIX_FMT_YUV420P10 && whole.range == AVCOL_RANGE_JPEG,
          "The ten-bit HEVC fixture of full range is not that");
    } else {
      std::cout << "SKIPPED: this host cannot make or cannot decode an HEVC file of ten bits and full range; that "
                   "case did not run\n";
    }
    if (h264 && CanEncode(H264(deep))) {
      const fs::path source = root.path / "h264-ten.mp4";
      Encode(source, H264(deep), "166x90", "1");
      const Whole whole = EverySyncSample(source, kBt709, "H.264 of ten bits");
      Check(whole.format == AV_PIX_FMT_YUV420P10, "The ten-bit H.264 fixture is not ten bits");
      // Two ten-bit encodes that differ in the range they name: the one names none, and libavcodec's H.264
      // decoder then gives its frames none; the other names full range. Their frames are of one pixel format,
      // so a converter that went from one sample to the next would keep the range the last frame named for a
      // frame that names none. Through one reader, each way round: a frame that names no range is converted
      // as limited range after a frame of full range too.
      const fs::path ten_unnamed = root.path / "h264-ten-unnamed.mp4", ten_full = root.path / "h264-ten-full.mp4";
      Encode(ten_unnamed, H264({"-pix_fmt", "yuv420p10le", "-qp", "35"}), "160x96", "1");
      Encode(
          ten_full,
          H264({"-pix_fmt", "yuv420p10le", "-color_range", "pc", "-colorspace", "bt709", "-qp", "20"}),
          "160x96",
          "1");
      const Whole of_unnamed = DecodeWhole(ten_unnamed, kBt601), of_full = DecodeWhole(ten_full, kBt709Full);
      Check(
          of_unnamed.format == AV_PIX_FMT_YUV420P10 && of_unnamed.range == AVCOL_RANGE_UNSPECIFIED &&
              of_full.format == AV_PIX_FMT_YUV420P10 && of_full.range == AVCOL_RANGE_JPEG,
          "The two ten-bit H.264 fixtures that differ in the range they name do not");
      OwnParameterSets(
          root.path,
          ten_unnamed,
          ten_full,
          "h264-ten-unnamed-first",
          "H.264 of ten bits whose record names no range, with samples whose own sets name full range");
      OwnParameterSets(
          root.path,
          ten_full,
          ten_unnamed,
          "h264-ten-full-first",
          "H.264 of ten bits whose record names full range, with samples whose own sets name no range");
    } else {
      std::cout << "SKIPPED: this host cannot make or cannot decode an H.264 file of ten bits; those cases did not "
                   "run\n";
    }
    // What a reader holds between two reads, on pictures of 1280x720 whose key pictures name no other
    // picture: a decoded picture is 1,382,400 bytes there, far above what the allocator's count moves by
    // between two reads.
    const std::string between =
        "that a reader holds no decoder and no converter between two reads, and no more after three reads than "
        "after one, was not checked";
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
    std::string kept;
    for (const bool of_hevc : {false, true}) {
      const std::string codec = of_hevc ? "HEVC" : "H.264";
      if (!(of_hevc ? hevc : h264)) {
        const bool decodes = DecodersFor(of_hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264).software;
        std::cout << "SKIPPED: "
                  << (decodes ? "this host's ffmpeg cannot make the " + codec + " fixtures"
                              : "this build's libavcodec has no software decoder for " + codec)
                  << "; " << between << " for " << codec << "\n";
        continue;
      }
      const fs::path source = root.path / (of_hevc ? "hevc-1280.mp4" : "h264-1280.mp4");
      Encode(source, of_hevc ? Hevc(kTagged, "open-gop=0:") : H264(kTagged), "1280x720", "1");
      const std::string wrong = NoDecoderBetweenReads(source, codec + " of 1280x720");
      if (!wrong.empty())
        kept += (kept.empty() ? "" : " ") + wrong;
    }
    Check(kept.empty(), kept);
#else
    std::cout << "SKIPPED: this build does not read its allocator's count (it is glibc's, and AddressSanitizer "
                 "puts its own allocator in glibc's place); "
              << between << "\n";
#endif
    std::cout << "Key-frame reader checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
