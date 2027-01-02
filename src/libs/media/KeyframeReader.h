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

// Decodes the video track of one MP4 in software, a sample at a time. There is no demuxer: Read
// takes the sample's bytes at the place the index names and hands that one sample to a libavcodec
// decoder it opens for it, with the track's configuration record (avcC or hvcC). So the bytes that
// are decoded are those of the sample asked for, and which samples are key pictures is the index's
// answer.
//
// A reader is for one thread at a time, and decodes on that thread. Readers side by side, each on
// its own thread, share nothing.
class KeyframeReader {
 public:
  // Opens the source, and tries the track's configuration record on a decoder for its codec, which
  // it closes again. What it needs of the index it keeps: the index may go. An index with no sample,
  // with offsets and sizes of different counts, with a sync sample past its last sample, without a
  // configuration record, or without a width or a height is InvalidArgument. A build whose
  // libavcodec has no software decoder for the codec is Unimplemented, with the decoders it does
  // have by name: the Jetson's has hardware decoders alone, and the reader takes none of those. A
  // configuration record the decoder refuses, and pictures larger than the largest that a level of
  // either codec states (35,651,584 pixels), are FailedPrecondition. A source that is not there is
  // NotFound, and one whose size is not the size its index recorded is Aborted; nothing else of a
  // change to the source is looked for here.
  static absl::StatusOr<std::unique_ptr<KeyframeReader>> Open(
      const std::filesystem::path& source,
      const Mp4Index& index);
  ~KeyframeReader();
  KeyframeReader(const KeyframeReader&) = delete;
  KeyframeReader& operator=(const KeyframeReader&) = delete;

  // Whether this build's libavcodec has a decoder for the codec that decodes on the CPU, which is the one
  // Open takes: what Open answers Unimplemented without, asked before anything is opened. `others`, where it
  // is given, gets the names of the decoders libavcodec has for the codec that do not, as Open says them.
  static bool DecodesInSoftware(Mp4Index::Codec codec, std::string* others = nullptr);

  // Decodes video sample `sample` (from 0) alone and returns its picture, of the size the index
  // states, rows packed (a stride of three times the width).
  //
  // The sample gets a decoder of its own, opened with the track's configuration record and closed
  // before the call returns, and the decoder's picture gets a converter of its own. So no decoder
  // and no converter carries what it took from an earlier sample to this one, and between two calls
  // a reader holds neither. A decoder kept from one sample to the next carries over what libavcodec
  // keeps across a flush, and that is libavcodec's to decide, by codec and by version: the
  // parameter sets an earlier sample brought of its own, as the key samples of the second half of a
  // file joined of two encodes can; in its H.264 decoder the colours an earlier sequence parameter
  // set named, for a later set that names none; in FFmpeg 6.1's HEVC decoder the film grain an
  // earlier sample's message described. A converter kept from one picture to the next carries over
  // the range the last picture named, for a picture that names none.
  //
  // What a reader does keep from one call to the next puts nothing of an earlier call into a
  // picture: what Open took of the index and of the source; the memory the decoders' pictures lie
  // in, which is cleared before every use; the picture the converters write, of which a call
  // returns no byte that its own converter did not write; and a mark of a picture that found no
  // memory, which every call that decodes takes back first.
  //
  // So a sample whose picture libavcodec decodes whole comes back as the same picture whatever the
  // reader read before, where there is memory for it. Not every sample at fault does: where
  // libavcodec leaves a part of a picture undecoded and reports nothing, it can read memory of its
  // own that nothing has written (below, where a slice is missing above one that is there).
  //
  // A sample decoded alone gives the picture a decode of the whole file shows at the sample wherever
  // nothing of the file before the sample bears on it. Where something does, the two differ, and
  // Read gives the sample's own:
  //  - A sample that needs a parameter set which neither the record nor the sample brings, because
  //    an earlier sample brought it, cannot be decoded alone, whatever the index lists it as. Read
  //    refuses it where the record has no set under that id, and decodes it with the record's set
  //    where it has one, which is not the set the whole decode has there.
  //  - libavcodec's H.264 decoder goes on with the colours a sequence parameter set named when a
  //    later set names none: a whole decode of an encode that names its colours followed by one that
  //    names none converts the second with the first's matrix and range. Read converts a sample by
  //    what the sets it is decoded with name, a sample of the second as one that names no colours.
  //  - libavcodec's HEVC decoder goes on adding the film grain that a message described with its
  //    persistence flag set to pictures after that message's (FFmpeg 8.0: to each of them; 6.1: to
  //    each with one decoder thread, to every n-th with n). Read adds the film grain the sample's
  //    own messages describe.
  //
  // What a reader keeps of its decoders is the memory their pictures lay in, which the next decoder
  // takes again, cleared: as many pictures' memory as one sample made its decoder ask for. That is
  // one picture's for an IDR picture, and for an HEVC key picture whose headers name earlier
  // pictures one more for each of those: libavcodec makes each up as a picture of its own when the
  // key picture is decoded alone.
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
  // Read does not look into a sample's bytes for damage. Of the decode it refuses what libavcodec
  // reports, which is an error that a call returns, no picture, or a picture given with error
  // flags set or marked corrupt, and a picture of another size or pixel format (above). Any other
  // picture is converted and returned like the picture of a sample without a fault, whatever the
  // damage made of it. The decoder is told to stop at an error (AV_EF_EXPLODE); which faults it
  // then returns, which it marks in the frame and which it does neither for is libavcodec's, by
  // codec and by version. What was seen of that follows, with FFmpeg 6.1 where no version is
  // named. It is what was tried, and not all there is:
  //  - Bytes changed in a slice can still read as valid syntax. Where libavcodec then marks
  //    nothing, the picture they make comes back, in H.264 as in HEVC.
  //  - H.264, a picture coded as a frame, of which a slice decoded and a part is left that none
  //    did, where libavcodec returns no error: a slice is missing, or changed bytes end one early
  //    and read as valid syntax until there. libavcodec paints that part from what it has and sets
  //    the frame's error flags, and Read refuses the frame.
  //  - H.264, a picture coded as a frame, of which libavcodec refuses every slice with what it
  //    calls a slice header's error: the decoder prints the errors and returns none. A sample in
  //    one slice that it refuses before it has begun the picture gives no picture. It has begun
  //    the picture when it finds that a slice's first macroblock is at or past the picture's end:
  //    where every slice states such a one, in a sample of one slice and in one of four, the
  //    picture comes out as the decoder was given its memory, cleared, one colour, with no error
  //    and no flag, and Read returns it with status OK. FFmpeg 8.0's decoder returns a slice
  //    header's error.
  //  - H.264, a picture coded as two fields, both in the sample, with a slice missing: the picture
  //    gets neither the paint nor a flag and comes back. Not so without the first slice of the
  //    second field: the sample gives no picture, and FFmpeg 8.0's decoder returns an error.
  //  - HEVC, a picture with a slice missing: libavcodec sets no flag, and the picture comes back.
  //    Not so without the picture's first slice: the sample does not decode.
  //
  // Where a picture comes back with a part that no slice decoded, that part lies in the cleared
  // memory the decoder was given for the picture, so no pixel of an earlier read's picture is in
  // it. Where the slices that are missing are the picture's last, the picture is the same whatever
  // the reader read before. Where a slice is missing above one that is there, in an HEVC stream
  // that filters across the edges of its slices, it is not, with FFmpeg 6.1: its HEVC decoder
  // filters such an edge by the quantisers of both sides, reads those of the undecoded side from a
  // table of its own that it never cleared, and gets the table from the allocator with whatever
  // the process freed before. The rows at the edge then differ from read to read, and between two
  // readers that read nothing before by what else their processes did. FFmpeg 8.0's decoder
  // allocates that table cleared.
  //
  // Where the sample's own picture is the whole decode's (above), it is the one `ffmpeg -pix_fmt
  // rgb24` gives of that frame (FFmpeg 6.1; on x86-64 byte for byte). That is libswscale with its
  // default flags (bicubic, without accurate rounding and without full chroma interpolation), the
  // stream's own matrix (BT.709 in the archives; BT.601 where a stream names none, or names RGB's)
  // and range (limited where it names none), onto full-range RGB. An eight-bit picture goes through
  // libswscale's converter without a scaler: each chroma sample colours its block of two by two
  // pixels, and the stream's chroma siting plays no part. That converter is assembly on x86-64 and
  // C elsewhere, and the two differ by up to three in a channel. A ten-bit picture goes through the
  // scaler: chroma is repeated across two pixels and interpolated down the picture by the bicubic
  // filter, taken to lie midway between two rows of luma.
  absl::StatusOr<RgbPicture> Read(int64_t sample);

 private:
  struct State;
  explicit KeyframeReader(std::unique_ptr<State> state);
  std::unique_ptr<State> state_;
};

} // namespace hm::media
