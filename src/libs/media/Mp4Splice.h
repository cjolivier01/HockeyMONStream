#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// Cuts ranges out of one MP4 into a new MP4 without decoding: the samples are copied as they are, an HEVC range that
// does not end with an end-of-sequence unit already gets one behind its last picture, and the index is written anew.
// See docs/shift-videos.md for what a cut file is and what the splice refuses.
namespace hm::media {

// One track's sample table, as the file states it. Times are in ticks of `timescale`.
struct Mp4SampleTable {
  uint32_t timescale = 0;
  std::vector<uint64_t> offset; // where each sample lies in the file
  std::vector<uint32_t> size; // its bytes
  std::vector<uint32_t> duration; // how long it lasts in decode order
  // Presentation time less decode time, a sample. Empty where the track states none.
  std::vector<int32_t> composition_offset;
  // One entry more than there are samples: when each sample is decoded, and when the last one ends.
  std::vector<uint64_t> decode_time;
  // The samples a decoder can start on, ascending. Empty with `every_sample_syncs`, which a track
  // without such a table means.
  std::vector<uint32_t> sync;
  bool every_sample_syncs = false;
  // The media time that lies at zero of the movie's timeline: the edit's media time, less the length of
  // an empty edit before it.
  int64_t timeline_origin = 0;
  // The sample description box (stsd), byte for byte.
  std::string sample_description;
  // The track's other boxes that a cut file keeps: tkhd, mdhd, hdlr, and what its media information
  // box holds beside the sample table.
  std::string track_header, media_header, handler, media_information;

  size_t samples() const {
    return size.size();
  }
  // When a sample is presented, in ticks of the media.
  int64_t presentation(size_t sample) const {
    return static_cast<int64_t>(decode_time[sample]) + (composition_offset.empty() ? 0 : composition_offset[sample]);
  }
  // The same as a position on the movie's timeline, in nanoseconds, rounded down.
  int64_t presentation_ns(size_t sample) const;
  // Whether a decoder can start on the sample, by the track's table.
  bool syncs(size_t sample) const;
};

struct Mp4Index {
  enum class Codec { kH264, kHevc };
  uint64_t file_size = 0;
  uint32_t movie_timescale = 0;
  Codec codec = Codec::kH264;
  int width = 0, height = 0;
  // The payload of the description's avcC or hvcC box: what a decoder takes as its extradata.
  std::string codec_configuration;
  // The bytes of the length that stands before each NAL unit of a video sample.
  int nal_length_size = 4;
  // How many pictures an HEVC stream may hold back and show after pictures it decodes later: the most
  // its sequence parameter sets state (sps_max_num_reorder_pics). Where it is not 0 a decoder may show
  // the pictures in another order than the samples have, whatever the track's times say, and a cut is
  // made of whole groups of pictures. 0 for H.264, whose parameter sets are not read: there the
  // track's times are all the splice has.
  uint32_t reorder_depth = 0;
  Mp4SampleTable video;
  std::optional<Mp4SampleTable> audio;
  // Tracks that are neither the video nor the sound. A cut file does not hold them.
  int other_tracks = 0;
  // The file's ftyp and mvhd boxes.
  std::string file_type, movie_header;
};

// Reads the index of an MP4: its movie box and nothing of its media. Refuses by name, with
// FailedPrecondition, a file that is whole and that the splice does not take: a fragmented file, a
// file with no video track or with two, video that is neither HEVC nor H.264, a second sound track,
// sound in another sample entry than mp4a, pictures presented in another order than they are decoded,
// a track with more than one sample description or with an edit after the one that plays its media,
// and a video description without its parameter sets. A file that is not there is NotFound; one that
// is not what its boxes say is DataLoss, and so is one that is no MP4 at all, which is said without
// repeating bytes of it as a box's name.
//
// mp4a is the entry AAC has, and the published archives' sound is AAC. What else such an entry can
// hold, MP3 for one, is not told from it: the entry's object type is not read, and such sound is cut
// as AAC is, frame by frame. Empty edits before the one that plays a track's media are taken: they
// say that the track begins late.
//
// The order of the pictures is taken from two places. The track's times: a file whose times present
// its pictures in another order than its samples is refused. And, for HEVC, the stream: an index can
// keep its times in the samples' order while the stream reorders (masters of an older pipeline do,
// with composition offsets that hide it or with none at all), so the sequence parameter set is read
// for `reorder_depth`. For H.264 no parameter set is read, and such a file would go unnoticed.
absl::StatusOr<Mp4Index> ReadMp4Index(const std::filesystem::path& source);

// A position as the splice's refusals print it, cut off after its milliseconds: HH:MM:SS.mmm, with as
// many digits for the hours as they need.
std::string SpliceClock(int64_t ns);

// Positions on the source's timeline, in nanoseconds. The end is not part of the range.
struct SpliceRange {
  int64_t start_ns = 0, end_ns = 0;
};
// A chapter of the cut file. It is placed where the picture at `source_ns` lands. The chapters are
// written as a Nero chapter list, which counts them, and the bytes of each title, in one byte.
inline constexpr size_t kMaximumSpliceChapters = 255, kMaximumSpliceChapterTitleBytes = 255;
struct SpliceChapter {
  int64_t source_ns = 0;
  std::string title;
  // The range the chapter stands in, counted from 0 in the order the ranges are asked for. A time of
  // the source can land in a cut more than once: ranges may overlap or repeat, and a range's lead-in
  // reaches back over what stands before its wanted start. Without a range the chapter stands in the
  // first range that holds its time.
  std::optional<size_t> range;
};
struct SpliceOptions {
  // Start HEVC ranges on IDR pictures alone: an IDR picture is the one start every decoder tried
  // took after a join. False starts them on any sync sample, which lies nearer the wanted start
  // where IDR pictures are far apart, and which FFmpeg 8 does not decode at every join: its decoder
  // drops a first picture whose picture order count is that of a picture it still holds from the
  // range before, end of sequence or not, and the pictures up to the next sync sample come out wrong.
  // H.264 ranges start on an IDR picture whatever this says, and so do the ranges of a stream that
  // may reorder its pictures.
  bool idr_only = true;
  std::vector<SpliceChapter> chapters;
};
// What a splice will write. It exists before a byte is written.
struct SplicePlan {
  // What is copied of the source for each wanted range, in the order asked: from the picture a decoder
  // can start on, at or before the wanted start, to the end of the last picture that begins before
  // the wanted end, and with `whole_groups` on to the end of that picture's group.
  std::vector<SpliceRange> ranges;
  // Where each range begins in the cut file.
  std::vector<int64_t> range_at_ns;
  // The cut file's size.
  uint64_t bytes = 0;
  // Its length: the sum of its pictures' durations. And its sound's, 0 without sound.
  int64_t duration_ns = 0, audio_duration_ns = 0;
  // The source may reorder its pictures (`Mp4Index::reorder_depth`), so a range is not cut after any
  // picture: one shown before it and decoded after it would be left out. Each range ends with the
  // picture before a sync sample, or with the source's last, and begins on an IDR picture: whole
  // groups of pictures, which a decoder shows in the order the source shows them.
  bool whole_groups = false;
  // The samples of each range. The sound's are whole frames chosen so that the sound's running length
  // stays within half a frame of the video's after every range, where the source has sound for it: a
  // cut's sound has no gap, so sound the source lacks under a range is made up from what follows.
  struct Piece {
    int64_t video_first = 0, video_count = 0;
    int64_t audio_first = 0, audio_count = 0;
    // An end-of-sequence NAL unit follows the range's last picture: every HEVC range gets one, but a
    // range that ends with one already. FFmpeg 6.1 needs it before a range that begins on a sync
    // sample that is no IDR picture, and no decoder tried is troubled by it. H.264 ranges take none.
    bool end_of_sequence = false;
  };
  std::vector<Piece> pieces;
  // The chapters where they land, in the cut file's time, ascending.
  struct Chapter {
    int64_t at_ns = 0;
    std::string title;
  };
  std::vector<Chapter> chapters;
};

// Plans a splice. It reads the first bytes of the samples a range could start on, where a range has
// to start on an IDR picture (H.264, HEVC with `idr_only`, a stream that may reorder its pictures),
// and the last bytes of each HEVC range, so it takes the source beside its index. InvalidArgument
// names a range that holds no picture, is empty or reversed or begins before zero, a chapter that
// lies in no range or outside the range it names, a cut of more samples than a file may hold, and an
// HEVC range whose last sample, with the unit that closes the range, would be larger than the 32 bits
// a sample's size is stated in; FailedPrecondition a range with no picture to start on, a cut that
// would begin on a picture with a negative composition offset, and a join that would present a
// picture before the one before it. A source whose size is no longer the one its index was read at is
// Aborted. Nothing else of a change is looked for: of a source changed in place, the bytes that lie
// there then are copied by the index that was read before.
absl::StatusOr<SplicePlan> PlanMp4Splice(
    const std::filesystem::path& source,
    const Mp4Index& index,
    const std::vector<SpliceRange>& wanted,
    const SpliceOptions& options);

// Writes the planned file to `output_fd` in one pass: the file type box, the new movie box, then the
// media. The descriptor is written from its start and is neither synchronized nor closed. `cancelled`
// is asked before every read of the source; once it answers true the call returns Cancelled and what
// was written is the caller's to discard. `written`, where given, is told the bytes written so far
// after every write. A plan that is not one of this index is refused before a byte is written, with
// InvalidArgument and what is wrong with it.
absl::Status SpliceMp4(
    const std::filesystem::path& source,
    const Mp4Index& index,
    const SplicePlan& plan,
    int output_fd,
    const std::function<bool()>& cancelled,
    const std::function<void(uint64_t)>& written = {});

} // namespace hm::media
