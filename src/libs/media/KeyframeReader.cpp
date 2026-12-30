#include "hstream/src/libs/media/KeyframeReader.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <new>
#include <string>
#include <utility>

namespace hm::media {
namespace {

// The largest picture a level of HEVC or of H.264 states (level 6.2 of either), in luma samples.
constexpr int64_t kMaximumPicturePixels = 35651584;
// A coded picture is its shown picture padded to whole coding blocks, of 64 samples at most a side.
constexpr int kLargestCodingBlock = 64;
// The most bytes of a sample the reader takes, for each pixel of the picture size the index states. It
// is the reader's own bound on what an index may make it and its decoder hold, and no bound of the
// formats: an encoder asked for next to no loss writes more for noise (libx264 at QP 0: 2.4 bytes a
// pixel at eight bits and 3.6 at ten, where the pictures have 1.5 and 1.875 uncompressed), and the
// reader refuses such a sample though it decodes. The archives are far below it: the largest key
// sample of 72 published ones is 0.21 bytes a pixel.
constexpr int64_t kMostBytesAPixel = 2;

std::string LibavError(int code) {
  char text[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(code, text, sizeof(text));
  return text;
}

// libavcodec's first decoder for a codec that decodes on the CPU. `others` gets the names of the
// decoders it has for the codec that do not.
const AVCodec* SoftwareDecoder(AVCodecID id, std::string* others) {
  void* place = nullptr;
  while (const AVCodec* codec = av_codec_iterate(&place)) {
    if (!av_codec_is_decoder(codec) || codec->id != id)
      continue;
    if (!(codec->capabilities & (AV_CODEC_CAP_HARDWARE | AV_CODEC_CAP_HYBRID)))
      return codec;
    others->append(others->empty() ? "" : ", ").append(codec->name);
  }
  return nullptr;
}

} // namespace

struct KeyframeReader::State {
  std::string name;
  int fd = -1;
  // Of the index: where each video sample lies, its bytes, and which samples are sync samples.
  Mp4SampleTable table;
  uint64_t file_size = 0;
  int width = 0, height = 0;
  AVCodecContext* decoder = nullptr;
  AVPacket* packet = nullptr;
  AVFrame* frame = nullptr;
  // The picture the converter writes, and the converter for the format the decoder's pictures have.
  AVFrame* rgb = nullptr;
  SwsContext* scaler = nullptr;
  int scaler_format = AV_PIX_FMT_NONE;

  ~State() {
    sws_freeContext(scaler);
    av_frame_free(&rgb);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    if (fd >= 0)
      ::close(fd);
  }
};

KeyframeReader::KeyframeReader(std::unique_ptr<State> state) : state_(std::move(state)) {}
KeyframeReader::~KeyframeReader() = default;

absl::StatusOr<std::unique_ptr<KeyframeReader>> KeyframeReader::Open(
    const std::filesystem::path& source,
    const Mp4Index& index) try {
  const Mp4SampleTable& video = index.video;
  const auto absent = [&](uint32_t sample) { return sample >= video.samples(); };
  if (video.samples() == 0 || video.offset.size() != video.samples() ||
      std::any_of(video.sync.begin(), video.sync.end(), absent) || index.codec_configuration.empty() ||
      index.width < 1 || index.height < 1)
    return absl::InvalidArgumentError("The index is not one that was read from a file");
  const std::string name = source.string();
  if (int64_t{index.width} * index.height > kMaximumPicturePixels)
    return absl::FailedPreconditionError(
        name + " has pictures of " + std::to_string(index.width) + "x" + std::to_string(index.height) +
        ": the key-frame reader takes pictures of " + std::to_string(kMaximumPicturePixels) + " pixels at most");
  const bool hevc = index.codec == Mp4Index::Codec::kHevc;
  std::string others;
  const AVCodec* codec = SoftwareDecoder(hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264, &others);
  if (!codec)
    return absl::UnimplementedError(
        std::string("libavcodec here has no software decoder for ") + (hevc ? "HEVC" : "H.264") + " (" +
        (others.empty() ? "it has no decoder for it at all" : "it has " + others + ", which decode on hardware") +
        "): the key-frame reader decodes on the CPU");

  auto state = std::make_unique<State>();
  state->name = name;
  state->fd = ::open(source.c_str(), O_RDONLY | O_CLOEXEC);
  if (state->fd < 0) {
    const int code = errno;
    if (code == ENOENT || code == ENOTDIR)
      return absl::NotFoundError(name + " is not there");
    return absl::UnavailableError("Cannot open " + name + ": " + std::strerror(code));
  }
  struct stat status {};
  if (::fstat(state->fd, &status) != 0 || !S_ISREG(status.st_mode))
    return absl::FailedPreconditionError(name + " is not a regular file");
  state->file_size = static_cast<uint64_t>(status.st_size);
  if (state->file_size != index.file_size)
    return absl::AbortedError(name + " changed since its index was read");
  state->width = index.width;
  state->height = index.height;
  state->table.offset = video.offset;
  state->table.size = video.size;
  state->table.sync = video.sync;
  state->table.every_sample_syncs = video.every_sample_syncs;

  state->decoder = avcodec_alloc_context3(codec);
  state->packet = av_packet_alloc();
  state->frame = av_frame_alloc();
  state->rgb = av_frame_alloc();
  if (!state->decoder || !state->packet || !state->frame || !state->rgb)
    throw std::bad_alloc();
  // The picture the converter writes is laid out by libavutil, with room after each row: the
  // converter in assembly writes whole blocks of eight pixels, past a row's end where the row
  // leaves it the room, and leaves the row's last pixels unwritten where it does not.
  state->rgb->format = AV_PIX_FMT_RGB24;
  state->rgb->width = index.width;
  state->rgb->height = index.height;
  const size_t record = index.codec_configuration.size();
  state->decoder->extradata = static_cast<uint8_t*>(av_mallocz(record + AV_INPUT_BUFFER_PADDING_SIZE));
  if (!state->decoder->extradata || av_frame_get_buffer(state->rgb, 0) < 0)
    throw std::bad_alloc();
  std::memcpy(state->decoder->extradata, index.codec_configuration.data(), record);
  state->decoder->extradata_size = static_cast<int>(record);
  // One sample at a time on the caller's thread: who wants more pictures a second runs more readers.
  state->decoder->thread_count = 1;
  // A picture that is no key picture is not decoded at all, and the decoder stops at an error it
  // detects in a sample and returns it. That alone does not keep a painted-over picture out: Read
  // also looks at what the decoder says of the picture it gives.
  state->decoder->skip_frame = AVDISCARD_NONKEY;
  state->decoder->err_recognition |= AV_EF_EXPLODE;
  // What the decoder may allocate for a picture: the size the index states, padded.
  state->decoder->max_pixels =
      (int64_t{index.width} + kLargestCodingBlock) * (int64_t{index.height} + kLargestCodingBlock);
  const int opened = avcodec_open2(state->decoder, codec, nullptr);
  if (opened < 0)
    return absl::FailedPreconditionError(
        name + " has a codec configuration its decoder does not take (" + LibavError(opened) + ")");
  return std::unique_ptr<KeyframeReader>(new KeyframeReader(std::move(state)));
} catch (const std::bad_alloc&) {
  return absl::ResourceExhaustedError("The key-frame reader does not fit in memory");
}

absl::StatusOr<RgbPicture> KeyframeReader::Read(int64_t sample) try {
  State& state = *state_;
  const std::string& name = state.name;
  // A sample below zero is, without its sign, one far past the last.
  if (static_cast<uint64_t>(sample) >= state.table.samples())
    return absl::InvalidArgumentError(
        name + " has no video sample " + std::to_string(sample) + ": it has " + std::to_string(state.table.samples()));
  const std::string which = name + ": video sample " + std::to_string(sample);
  const auto at = static_cast<size_t>(sample);
  if (!state.table.syncs(at))
    return absl::FailedPreconditionError(
        which + " is not a sync sample, and the key-frame reader decodes a sample alone");
  const uint64_t offset = state.table.offset[at];
  const uint32_t size = state.table.size[at];
  if (size == 0)
    return absl::DataLossError(which + " is empty");
  const int64_t most = kMostBytesAPixel * state.width * state.height;
  if (size > most)
    return absl::DataLossError(
        which + " is " + std::to_string(size) + " bytes: the key-frame reader takes " + std::to_string(most) +
        " at most for a picture of " + std::to_string(state.width) + "x" + std::to_string(state.height) + ", " +
        std::to_string(kMostBytesAPixel) + " bytes a pixel");
  if (size > state.file_size || offset > state.file_size - size)
    return absl::DataLossError(name + " ends before the bytes its index names");

  av_packet_unref(state.packet);
  if (av_new_packet(state.packet, static_cast<int>(size)) < 0)
    throw std::bad_alloc();
  for (size_t done = 0; done < size;) {
    const auto got = ::pread(state.fd, state.packet->data + done, size - done, static_cast<off_t>(offset + done));
    if (got < 0 && errno == EINTR)
      continue;
    if (got < 0)
      return absl::UnavailableError("Cannot read " + name + ": " + std::strerror(errno));
    if (got == 0)
      return absl::DataLossError(name + " ends before the bytes its index names");
    done += static_cast<size_t>(got);
  }

  // A flush drops the decoder's pictures and keeps its parameter sets, the ones an earlier sample brought
  // among them, under their ids. So the sample goes to the decoder with the track's configuration record
  // as new extradata: the decoder reads that before the sample's own units, and the record's sets stand
  // again under their ids.
  const auto record_size = static_cast<size_t>(state.decoder->extradata_size);
  uint8_t* record = av_packet_new_side_data(state.packet, AV_PKT_DATA_NEW_EXTRADATA, record_size);
  if (!record)
    throw std::bad_alloc();
  std::memcpy(record, state.decoder->extradata, record_size);

  // The decoder takes the one sample and is told that nothing follows: its picture then comes out whatever
  // delay the stream states.
  avcodec_flush_buffers(state.decoder);
  int result = avcodec_send_packet(state.decoder, state.packet);
  if (result >= 0)
    result = avcodec_send_packet(state.decoder, nullptr);
  if (result >= 0)
    result = avcodec_receive_frame(state.decoder, state.frame);
  if (result == AVERROR_EOF)
    return absl::FailedPreconditionError(which + " gives no picture when it is decoded alone");
  if (result < 0)
    return absl::DataLossError(which + " does not decode (" + LibavError(result) + ")");

  const AVFrame& frame = *state.frame;
  // What the decoder says of the picture it gives. An error stops it (AV_EF_EXPLODE), but libavcodec's
  // H.264 decoder returns none for the parts of a frame that no slice decoded, a slice that is missing or
  // one that ends early: it paints them from what it has and sets the frame's error flags. The corrupt
  // mark is asked for with them; neither decoder sets it on a picture this reader gets (FFmpeg 6.1 and 8.0).
  if (frame.decode_error_flags != 0 || (frame.flags & AV_FRAME_FLAG_CORRUPT) != 0)
    return absl::DataLossError(
        which + " decodes to a picture its decoder reports a fault in (decode_error_flags " +
        std::to_string(frame.decode_error_flags) + ")");
  if (frame.width != state.width || frame.height != state.height)
    return absl::FailedPreconditionError(
        which + " decodes to a picture of " + std::to_string(frame.width) + "x" + std::to_string(frame.height) +
        " where the track states " + std::to_string(state.width) + "x" + std::to_string(state.height));
  if (frame.format != AV_PIX_FMT_YUV420P && frame.format != AV_PIX_FMT_YUVJ420P &&
      frame.format != AV_PIX_FMT_YUV420P10) {
    const char* format = av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame.format));
    return absl::FailedPreconditionError(
        which + " decodes to pixel format " + (format ? format : "unknown") +
        ": the key-frame reader takes 4:2:0 at eight or ten bits");
  }

  // The conversion ffmpeg's command makes when it is asked for rgb24 (its scale filter, FFmpeg 6.1):
  // libswscale with its default flags, and the frame's own matrix and range.
  if (state.scaler_format != frame.format) {
    SwsContext* scaler = sws_getContext(
        frame.width,
        frame.height,
        static_cast<AVPixelFormat>(frame.format),
        frame.width,
        frame.height,
        AV_PIX_FMT_RGB24,
        SWS_BICUBIC,
        nullptr,
        nullptr,
        nullptr);
    if (!scaler)
      throw std::bad_alloc();
    sws_freeContext(state.scaler);
    state.scaler = scaler;
    state.scaler_format = frame.format;
  }
  int *inverse = nullptr, *forward = nullptr;
  int source_full = 0, target_full = 0, brightness = 0, contrast = 0, saturation = 0;
  sws_getColorspaceDetails(
      state.scaler, &inverse, &source_full, &forward, &target_full, &brightness, &contrast, &saturation);
  // The stream's matrix. A stream that names none is read as BT.601, and so is one that names RGB's.
  const int* matrix =
      sws_getCoefficients(frame.colorspace == AVCOL_SPC_RGB ? static_cast<int>(AVCOL_SPC_BT470BG) : frame.colorspace);
  if (frame.color_range != AVCOL_RANGE_UNSPECIFIED)
    source_full = frame.color_range == AVCOL_RANGE_JPEG;
  sws_setColorspaceDetails(state.scaler, matrix, source_full, matrix, target_full, brightness, contrast, saturation);
  if (sws_scale(state.scaler, frame.data, frame.linesize, 0, frame.height, state.rgb->data, state.rgb->linesize) !=
      frame.height)
    return absl::DataLossError(which + " does not convert to RGB");

  RgbPicture picture;
  picture.width = frame.width;
  picture.height = frame.height;
  picture.stride = frame.width * 3;
  const auto row_bytes = static_cast<size_t>(picture.stride);
  picture.pixels.reserve(row_bytes * static_cast<size_t>(frame.height));
  for (int row = 0; row < frame.height; ++row) {
    const uint8_t* from = state.rgb->data[0] + static_cast<ptrdiff_t>(row) * state.rgb->linesize[0];
    picture.pixels.insert(picture.pixels.end(), from, from + row_bytes);
  }
  // The decoder's picture goes back now and not at the next read. Kept until then, it makes the decoder
  // take one more picture from its pool for the next sample, and the pool stays that much deeper: a
  // decoded picture a reader, 12.5 MB at 3840x2160 and eight bits.
  av_frame_unref(state.frame);
  return picture;
} catch (const std::bad_alloc&) {
  return absl::ResourceExhaustedError("A picture of the key-frame reader does not fit in memory");
}

} // namespace hm::media
