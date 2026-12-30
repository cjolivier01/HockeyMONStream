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
// configuration record (avcC or hvcC). So the bytes that are decoded are those of the sample asked
// for, and which samples are key pictures is the index's answer.
//
// A reader is for one thread at a time, and decodes on that thread. Readers side by side, each on
// its own thread, share nothing.
class KeyframeReader {
 public:
  // Opens the source and a decoder for its codec. What it needs of the index it keeps: the index may
  // go. An index with no sample, with offsets and sizes of different counts, with a sync sample past
  // its last sample, without a configuration record, or without a width or a height is
  // InvalidArgument. A build whose libavcodec has no software decoder for the codec is
  // Unimplemented, with the decoders it does have by name: the Jetson's has hardware decoders alone,
  // and the reader takes none of those. A configuration record the decoder refuses, and pictures
  // larger than the largest that a level of either codec states (35,651,584 pixels), are
  // FailedPrecondition. A source that is not there is NotFound, and one whose size is not the size
  // its index recorded is Aborted; nothing else of a change to the source is looked for here.
  static absl::StatusOr<std::unique_ptr<KeyframeReader>> Open(
      const std::filesystem::path& source,
      const Mp4Index& index);
  ~KeyframeReader();
  KeyframeReader(const KeyframeReader&) = delete;
  KeyframeReader& operator=(const KeyframeReader&) = delete;

  // Decodes video sample `sample` (from 0) alone and returns its picture, of the size the index
  // states, rows packed (a stride of three times the width).
  //
  // Before every sample the decoder is flushed, which drops its pictures, and with the sample it is
  // given the track's configuration record again, which puts the record's parameter sets back under
  // their ids. A flush alone keeps the sets an earlier sample brought of its own, as the key samples
  // of the second half of a file joined of two encodes can. Two things of an earlier call are known
  // to show all the same, each only in a file that is at fault. A parameter set that an earlier
  // sample brought under an id the record does not name stays: a later sample that names that id
  // and does not bring the set is decoded with it, where a reader that has not read the earlier
  // sample refuses the later one; such a sample cannot be decoded alone, whatever the index lists it
  // as. And the decoder's picture memory shows where libavcodec leaves a part of a picture undecoded
  // and does not say so (below).
  //
  // Refused by name: a sample the track does not have (InvalidArgument); one the index does not
  // list as a sync sample; one that gives no picture when it is decoded alone, which is what a
  // picture that is no key picture does, whatever the index lists it as; a picture of another size
  // than the index states, or of a pixel format other than 4:2:0 at eight or ten bits (each
  // FailedPrecondition); a sample of no bytes, one of more than two bytes for each pixel of the
  // size the index states, one the file does not hold, one libavcodec returns an error for, and one
  // whose picture libavcodec gives with error flags set or marked corrupt (each DataLoss).
  //
  // Two bytes a pixel is the reader's own bound on what an index may make it and its decoder hold.
  // It is far above what the archives' key samples have and is no bound of the formats: an encoder
  // asked for next to no loss writes more for noise, and such a sample is refused though it
  // decodes. The decoder is allowed pictures of no more pixels than the index's size has with 64
  // added a side. A stream of larger pictures is refused as a sample that gives no picture alone or
  // as one that does not decode, whichever libavcodec makes of it, and not as a picture of another
  // size.
  //
  // The decoder is told to stop at an error (AV_EF_EXPLODE). That does not stop every picture it
  // paints over: libavcodec's H.264 decoder paints the parts of a frame that no slice decoded, where
  // a slice is missing or changed bytes end one early, from what it has, returns no error and sets
  // the frame's error flags, which Read looks at. What libavcodec neither returns an error for nor
  // marks comes back as a picture: bytes changed in a slice that still read as valid syntax, in
  // H.264 as in HEVC; and in HEVC a slice that is missing, whose part of the picture is then what
  // the decoder's memory held, an earlier call's picture among it.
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
