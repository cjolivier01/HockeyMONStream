#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/media/Mp4Splice.h"

// Reads single key pictures of an MP4 as RGB, each from its own sample and nothing else of the file.
namespace hm::media {

// A picture in eight-bit RGB: rows from the top, three bytes a pixel in the order red, green, blue,
// `stride` bytes from one row's start to the next's.
struct RgbPicture {
  int width = 0, height = 0, stride = 0;
  std::vector<uint8_t> pixels;
};

// One software decoder for the video track of one MP4. There is no demuxer: Read takes the sample's
// bytes at the place the index names and hands that one sample to libavcodec, with the track's
// configuration record (avcC or hvcC) as the decoder's extradata. So the sample asked for is the
// picture returned, by construction, and which samples are key pictures is the index's answer.
//
// A reader is for one thread at a time, and decodes on that thread. Readers side by side, each on
// its own thread, share nothing.
class KeyframeReader {
 public:
  // Opens the source and a decoder for its codec. What it needs of the index it keeps: the index may
  // go. An index that is not one ReadMp4Index gave is InvalidArgument. A build whose libavcodec has
  // no software decoder for the codec is Unimplemented, with the decoders it does have by name: the
  // Jetson's has hardware decoders alone, and the reader takes none of those. A configuration record
  // the decoder refuses, and pictures larger than the largest that a level of either codec states
  // (35,651,584 pixels), are FailedPrecondition. A source that is not there is NotFound, and one that
  // changed since its index was read is Aborted.
  static absl::StatusOr<std::unique_ptr<KeyframeReader>> Open(
      const std::filesystem::path& source,
      const Mp4Index& index);
  ~KeyframeReader();
  KeyframeReader(const KeyframeReader&) = delete;
  KeyframeReader& operator=(const KeyframeReader&) = delete;

  // Decodes video sample `sample` (from 0) alone and returns its picture, of the size the index
  // states, rows packed (a stride of three times the width). Nothing of an earlier call is in it:
  // the decoder starts anew at every sample.
  //
  // Refused by name: a sample the track does not have (InvalidArgument); one the index does not
  // list as a sync sample; one that gives no picture when it is decoded alone, which is what a
  // picture that is no key picture does, whatever the index lists it as; a picture of another size
  // than the index states, or of a pixel format other than 4:2:0 at eight or ten bits (each
  // FailedPrecondition); a sample of more bytes than its picture has uncompressed, one the file
  // does not hold, and one the decoder reports a fault in (each DataLoss). The decoder is told to
  // stop at a fault and not to paint over it. A fault it does not notice it cannot stop at: the
  // slice data of HEVC has no check of its own, and bytes changed there decode to a wrong picture.
  //
  // The picture is the one `ffmpeg -pix_fmt rgb24` gives of that frame (FFmpeg 6.1; on x86-64 byte
  // for byte). That is libswscale with its default flags (bicubic, without accurate rounding and
  // without full chroma interpolation), the stream's own matrix (BT.709 in the archives; BT.601
  // where a stream names none, or names RGB's) and range (limited where it names none), onto
  // full-range RGB. An eight-bit picture goes through libswscale's converter without a scaler:
  // each chroma sample colours its block of two by two pixels, and the stream's chroma siting plays
  // no part. That converter is assembly on x86-64 and C elsewhere, and the two differ by up to
  // three in a channel. A ten-bit picture goes through the scaler: chroma is repeated across two
  // pixels and interpolated down the picture by the bicubic filter, taken to lie midway between two
  // rows of luma.
  absl::StatusOr<RgbPicture> Read(int64_t sample);

 private:
  struct State;
  explicit KeyframeReader(std::unique_ptr<State> state);
  std::unique_ptr<State> state_;
};

} // namespace hm::media
