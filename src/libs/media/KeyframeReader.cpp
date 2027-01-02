#include "hstream/src/libs/media/KeyframeReader.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstring>
#include <memory>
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
// What libavcodec adds to each plane of a picture it allocates itself (get_buffer.c, FFmpeg 6.1 and 8.0): 16
// bytes, and one less than its widest line alignment, which is 64.
constexpr size_t kPlaneSlack = 16 + 63;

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

// What a read takes of libavcodec and of libswscale is its own, and goes back when the read returns.
struct FreeDecoder {
  void operator()(AVCodecContext* decoder) const {
    avcodec_free_context(&decoder);
  }
};
struct FreeConverter {
  void operator()(SwsContext* converter) const {
    sws_freeContext(converter);
  }
};
struct FreePacket {
  void operator()(AVPacket* packet) const {
    av_packet_free(&packet);
  }
};
struct FreeFrame {
  void operator()(AVFrame* frame) const {
    av_frame_free(&frame);
  }
};
using Decoder = std::unique_ptr<AVCodecContext, FreeDecoder>;

} // namespace

struct KeyframeReader::State {
  std::string name;
  int fd = -1;
  // Of the index: where each video sample lies, its bytes, and which samples are sync samples.
  Mp4SampleTable table;
  uint64_t file_size = 0;
  int width = 0, height = 0;
  // What a decoder is opened with: libavcodec's software decoder for the track's codec, the track's
  // configuration record, and the most pixels one of its pictures may have.
  const AVCodec* codec = nullptr;
  std::string record;
  int64_t most_pixels = 0;
  // The picture a read's converter writes. Every conversion writes each byte of it that a read returns.
  AVFrame* rgb = nullptr;
  // The memory the decoders' pictures lie in: a pool a plane, for pictures of one format and size. It is
  // the reader's and outlives every decoder, which takes its pictures' memory from it and gives it back.
  // Freed with its decoder and taken anew by the next, that memory went back to the system and came from it
  // again for some orders of reads and not for others, as glibc's allocator stood after the first ones:
  // 11,000 to 15,000 page faults a read of a 3840x2160 HEVC key picture whose headers name four earlier
  // pictures, each of which libavcodec makes up as a picture of its own, and 60 to 68 ms for such a read
  // where it takes 40.
  AVBufferPool* planes[4] = {};
  int line_sizes[4] = {};
  int pooled_format = AV_PIX_FMT_NONE, pooled_width = 0, pooled_height = 0;
  // Whether a picture of the read under way found no memory here. libavcodec does not always say so: its
  // H.264 decoder goes on without the picture and returns no error.
  bool no_picture_memory = false;

  ~State() {
    av_frame_free(&rgb);
    for (AVBufferPool*& plane : planes)
      av_buffer_pool_uninit(&plane);
    if (fd >= 0)
      ::close(fd);
  }

  // What libavcodec calls for the memory of each picture a decoder makes (get_buffer2). The picture gets a
  // buffer a plane out of the reader's pools, laid out as libavcodec lays out its own (update_frame_pool
  // in get_buffer.c): the size the decoder wants, line sizes that are multiples of what it asks for each
  // plane, and the slack after each plane. A buffer is cleared before every use. A decoder that was just
  // opened has its pictures in cleared memory, and so has this one: where libavcodec leaves a part of a
  // picture undecoded, no pixel of an earlier read's picture is there. That is all the clearing does. What
  // a decoder reads of tables of its own is libavcodec's: FFmpeg 6.1's HEVC decoder filters the edge between
  // an undecoded part and a slice below it by quantisers it reads from a table it never cleared (the header
  // says what comes of that).
  static int PictureMemory(AVCodecContext* decoder, AVFrame* picture, int /*flags*/) {
    State& state = *static_cast<State*>(decoder->opaque);
    if (picture->format != state.pooled_format || picture->width != state.pooled_width ||
        picture->height != state.pooled_height) {
      int width = picture->width, height = picture->height, alignment[AV_NUM_DATA_POINTERS] = {};
      avcodec_align_dimensions2(decoder, &width, &height, alignment);
      int lines[4] = {};
      for (bool aligned = false; !aligned;) {
        const int filled = av_image_fill_linesizes(lines, decoder->pix_fmt, width);
        if (filled < 0)
          return filled;
        // The next width to try: this one and its lowest set bit.
        width += width & ~(width - 1);
        aligned = true;
        for (int plane = 0; plane < 4; ++plane)
          aligned = aligned && lines[plane] % alignment[plane] == 0;
      }
      const ptrdiff_t wide[4] = {lines[0], lines[1], lines[2], lines[3]};
      size_t sizes[4] = {};
      const int sized = av_image_fill_plane_sizes(sizes, decoder->pix_fmt, height, wide);
      if (sized < 0)
        return sized;
      for (int plane = 0; plane < 4; ++plane) {
        av_buffer_pool_uninit(&state.planes[plane]);
        state.line_sizes[plane] = lines[plane];
      }
      state.pooled_format = AV_PIX_FMT_NONE;
      for (int plane = 0; plane < 4 && sizes[plane] > 0; ++plane) {
        if (sizes[plane] > size_t{INT_MAX} - kPlaneSlack)
          return AVERROR(EINVAL);
        state.planes[plane] = av_buffer_pool_init(sizes[plane] + kPlaneSlack, nullptr);
        if (!state.planes[plane]) {
          state.no_picture_memory = true;
          return AVERROR(ENOMEM);
        }
      }
      state.pooled_format = picture->format;
      state.pooled_width = picture->width;
      state.pooled_height = picture->height;
    }
    // libavcodec lets go of what a picture has when this fails.
    for (int plane = 0; plane < 4 && state.planes[plane]; ++plane) {
      picture->buf[plane] = av_buffer_pool_get(state.planes[plane]);
      if (!picture->buf[plane]) {
        state.no_picture_memory = true;
        return AVERROR(ENOMEM);
      }
      std::memset(picture->buf[plane]->data, 0, picture->buf[plane]->size);
      picture->data[plane] = picture->buf[plane]->data;
      picture->linesize[plane] = state.line_sizes[plane];
    }
    picture->extended_data = picture->data;
    return 0;
  }

  // Opens a decoder that has seen the track's configuration record and nothing else. The answer is
  // libavcodec's, below zero for a record its decoder does not take; `decoder` gets the decoder otherwise.
  int OpenDecoder(Decoder* decoder) {
    Decoder opening(avcodec_alloc_context3(codec));
    if (!opening)
      throw std::bad_alloc();
    opening->extradata = static_cast<uint8_t*>(av_mallocz(record.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!opening->extradata)
      throw std::bad_alloc();
    std::memcpy(opening->extradata, record.data(), record.size());
    opening->extradata_size = static_cast<int>(record.size());
    // One sample at a time on the caller's thread: who wants more pictures a second runs more readers.
    opening->thread_count = 1;
    // A picture that is no key picture is not decoded at all, and the decoder is asked to stop at an
    // error it detects in a sample and to return it. libavcodec does not do that for every error (the
    // header has what was seen), and it does not keep a painted-over picture out: Read also looks at
    // what the decoder says of the picture it gives.
    opening->skip_frame = AVDISCARD_NONKEY;
    opening->err_recognition |= AV_EF_EXPLODE;
    // What the decoder may allocate for a picture: the size the index states, padded.
    opening->max_pixels = most_pixels;
    // Its pictures lie in the reader's memory.
    opening->opaque = this;
    opening->get_buffer2 = &State::PictureMemory;
    const int opened = avcodec_open2(opening.get(), codec, nullptr);
    if (opened >= 0)
      *decoder = std::move(opening);
    return opened;
  }
};

KeyframeReader::KeyframeReader(std::unique_ptr<State> state) : state_(std::move(state)) {}
KeyframeReader::~KeyframeReader() = default;

bool KeyframeReader::DecodesInSoftware(Mp4Index::Codec codec, std::string* others) {
  std::string unused;
  return SoftwareDecoder(
             codec == Mp4Index::Codec::kHevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264, others ? others : &unused) !=
      nullptr;
}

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
  state->codec = codec;
  state->record = index.codec_configuration;
  state->most_pixels = (int64_t{index.width} + kLargestCodingBlock) * (int64_t{index.height} + kLargestCodingBlock);

  state->rgb = av_frame_alloc();
  if (!state->rgb)
    throw std::bad_alloc();
  // The picture the converter writes is laid out by libavutil, with room after each row: the
  // converter in assembly writes whole blocks of eight pixels, past a row's end where the row
  // leaves it the room, and leaves the row's last pixels unwritten where it does not.
  state->rgb->format = AV_PIX_FMT_RGB24;
  state->rgb->width = index.width;
  state->rgb->height = index.height;
  if (av_frame_get_buffer(state->rgb, 0) < 0)
    throw std::bad_alloc();
  // The record is tried here, on a decoder that is closed again: every read opens its own.
  Decoder tried;
  const int opened = state->OpenDecoder(&tried);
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

  // What this call takes of libavcodec and of libswscale is its own and goes back before the call returns: the
  // decoder's picture, the sample's bytes, the decoder and the converter. At a refusal that is as the call
  // returns; where the sample gives a picture, as soon as that picture is converted (below). The memory the
  // decoder's pictures lay in goes back to the reader's pools.
  Decoder decoder;
  std::unique_ptr<AVPacket, FreePacket> packet(av_packet_alloc());
  std::unique_ptr<AVFrame, FreeFrame> decoded(av_frame_alloc());
  if (!packet || !decoded || av_new_packet(packet.get(), static_cast<int>(size)) < 0)
    throw std::bad_alloc();
  for (size_t done = 0; done < size;) {
    const auto got = ::pread(state.fd, packet->data + done, size - done, static_cast<off_t>(offset + done));
    if (got < 0 && errno == EINTR)
      continue;
    if (got < 0)
      return absl::UnavailableError("Cannot read " + name + ": " + std::strerror(errno));
    if (got == 0)
      return absl::DataLossError(name + " ends before the bytes its index names");
    done += static_cast<size_t>(got);
  }

  // The sample gets a decoder of its own, which has seen the track's configuration record and nothing
  // else. A decoder kept from one sample to the next carries over what libavcodec keeps across a flush,
  // and that is libavcodec's to decide, by codec and by version: the parameter sets an earlier sample
  // brought, under their ids; in its H.264 decoder the colours an earlier sequence parameter set named,
  // for a later set that names none; in FFmpeg 6.1's HEVC decoder the film grain an earlier sample's
  // message described. Open saw the record open a decoder, so one that does not open now found no room.
  if (state.OpenDecoder(&decoder) < 0)
    throw std::bad_alloc();

  // The decoder takes the one sample and is told that nothing follows: its picture then comes out whatever
  // delay the stream states.
  state.no_picture_memory = false;
  int result = avcodec_send_packet(decoder.get(), packet.get());
  if (result >= 0)
    result = avcodec_send_packet(decoder.get(), nullptr);
  if (result >= 0)
    result = avcodec_receive_frame(decoder.get(), decoded.get());
  // Whatever libavcodec made of it, a picture that found no memory is why this read has none.
  if (state.no_picture_memory)
    throw std::bad_alloc();
  if (result == AVERROR_EOF)
    return absl::FailedPreconditionError(which + " gives no picture when it is decoded alone");
  if (result < 0)
    return absl::DataLossError(which + " does not decode (" + LibavError(result) + ")");

  const AVFrame& frame = *decoded;
  // What the decoder says of the picture it gives. It was asked to stop at an error (AV_EF_EXPLODE), and
  // libavcodec's H.264 decoder still gives pictures of samples it found a fault in. Where a part of a
  // picture coded as a frame is left that no slice decoded, for a slice that is missing or one that ends
  // early, beside a slice that decoded, it can give the frame without an error, that part painted from
  // what it has, and it sets the frame's error flags: that is the picture this look refuses. The look does
  // not find every picture of a sample at fault (the header has what was seen). With FFmpeg 6.1 a frame of
  // which the decoder refuses every slice once it has begun the picture comes with no slice decoded and
  // without a flag. A picture coded as two fields gets neither the paint nor a flag for a slice that is
  // missing, where the pair gives a picture at all. The corrupt mark is asked for with the flags; neither
  // decoder sets it on a picture this reader gets (FFmpeg 6.1 and 8.0).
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
  // libswscale with its default flags, and the frame's own matrix and range. The converter is this call's
  // own, as the decoder is: made for this frame and let go once the frame is converted. One kept from call to
  // call would keep the range its last frame named and give it to a frame that names none. libavcodec's H.264
  // decoder gives a frame no range where the stream names none, and at ten bits one pixel format is of
  // limited and of full range: such a sample would come back converted as full range, with status OK, after
  // a sample of full range.
  //
  // libswscale takes the full-range name of a pixel format for the plain format at full range, and says with
  // every converter it makes for such a name that the name is deprecated. So the converter is made for the
  // plain format; the range it is told is the frame's, as for every frame.
  const AVPixelFormat layout =
      frame.format == AV_PIX_FMT_YUVJ420P ? AV_PIX_FMT_YUV420P : static_cast<AVPixelFormat>(frame.format);
  std::unique_ptr<SwsContext, FreeConverter> converter(sws_getContext(
      frame.width,
      frame.height,
      layout,
      frame.width,
      frame.height,
      AV_PIX_FMT_RGB24,
      SWS_BICUBIC,
      nullptr,
      nullptr,
      nullptr));
  if (!converter)
    throw std::bad_alloc();
  // What libswscale makes a converter with stays as it is: the range of its target, and no change of
  // brightness, contrast or saturation. The matrix and the source's range are the frame's.
  int *inverse = nullptr, *forward = nullptr;
  int as_made = 0, target_full = 0, brightness = 0, contrast = 0, saturation = 0;
  sws_getColorspaceDetails(
      converter.get(), &inverse, &as_made, &forward, &target_full, &brightness, &contrast, &saturation);
  // The stream's matrix. A stream that names none is read as BT.601, and so is one that names RGB's.
  const int* matrix =
      sws_getCoefficients(frame.colorspace == AVCOL_SPC_RGB ? static_cast<int>(AVCOL_SPC_BT470BG) : frame.colorspace);
  // The frame's range: full where the frame says so, limited where it says limited or names none.
  const int source_full = frame.color_range == AVCOL_RANGE_JPEG;
  sws_setColorspaceDetails(converter.get(), matrix, source_full, matrix, target_full, brightness, contrast, saturation);
  if (sws_scale(converter.get(), frame.data, frame.linesize, 0, frame.height, state.rgb->data, state.rgb->linesize) !=
      frame.height)
    return absl::DataLossError(which + " does not convert to RGB");

  // The decoder has done its part and goes now, with its picture and the sample's bytes, and the converter
  // after it, before the picture that is returned is laid out: a read then holds a decoder's own memory and
  // the returned picture one after the other and not side by side. Side by side, glibc's allocator gave
  // memory back to the system and took it anew at every read, for some orders of reads and not for others:
  // 6,000 page faults a read of a 3840x2160 HEVC picture, and a quarter more time. The converter goes after
  // the decoder for the same allocator: let go before it, a read of a 7680x4320 HEVC picture took 840 page
  // faults more than with a converter the reader kept, and 1% to 4% more time; let go after it, 130 more.
  decoded.reset();
  packet.reset();
  decoder.reset();
  converter.reset();
  RgbPicture picture;
  picture.width = state.width;
  picture.height = state.height;
  picture.stride = state.width * 3;
  const auto row_bytes = static_cast<size_t>(picture.stride);
  picture.pixels.reserve(row_bytes * static_cast<size_t>(state.height));
  for (int row = 0; row < state.height; ++row) {
    const uint8_t* from = state.rgb->data[0] + static_cast<ptrdiff_t>(row) * state.rgb->linesize[0];
    picture.pixels.insert(picture.pixels.end(), from, from + row_bytes);
  }
  return picture;
} catch (const std::bad_alloc&) {
  return absl::ResourceExhaustedError("A picture of the key-frame reader does not fit in memory");
}

} // namespace hm::media
