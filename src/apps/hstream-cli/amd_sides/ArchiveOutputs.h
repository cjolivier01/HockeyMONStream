#pragma once

#include <gst/gst.h>
#include <gst/video/video.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/CompressedQueues.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSinks.h"
#include "src/apps/hstream-cli/amd_sides/AudioRoute.h"

// The outputs of an AMD launch's archives: the AMD launcher's own (program/VaProgramBridge.h,
// VaStitchedArchiveBranch.h, VaProgramSink.h), behind the sinks' bin (ArchiveSinks.h). Each converts the
// pictures of its branch to its encoder's surface on a thread of its own, encodes them on the device, reads
// the recorded track of one camera beside them, and writes MP4.
//
// What is the application's here and not the launcher's is where the bytes go. The application names each
// archive's file before any graph is made, and where a run's supervisor publishes the archives, the
// configurator has reserved that file and the application has registered it by its inode: the run is
// complete only if that very file holds the archive. So an output writes into the file as it is named, in
// place. It is not a temporary that is linked into place when it is whole, which is how the launcher's own
// files come to be: a run that is stopped leaves what it had written under the file's name.
//
// An output is whole when its encoder has drained, the container's trailer and the sound's edit are
// written, the file reads back with the pictures the output took in its codec and size, and the file is
// flushed and closed without an error. The sinks' bin lets the stream's end out only then.
// docs/gpu-backend-one-application-plan.md, unit 26.
namespace hm::application::amd {

// The file an archive is written into.
class ArchiveFile {
 public:
  // Opens the file at `path` for an archive's bytes: the empty file that stands there, or a new one,
  // which its owner alone may read and write. Anything else at the path is refused: a file that holds
  // something, a directory, a link. Nothing is truncated.
  static absl::StatusOr<ArchiveFile> Open(const std::filesystem::path& path);
  ArchiveFile(ArchiveFile&& other) noexcept;
  ArchiveFile& operator=(ArchiveFile&& other) noexcept;
  ArchiveFile(const ArchiveFile&) = delete;
  ArchiveFile& operator=(const ArchiveFile&) = delete;
  ~ArchiveFile();

  // The descriptor, for reading and writing; -1 once the file is closed.
  int descriptor() const {
    return descriptor_;
  }
  const std::filesystem::path& path() const {
    return path_;
  }
  // Whether Open made the file: a launch that is turned down after it removes the file it made, and leaves
  // one it found.
  bool created() const {
    return created_;
  }
  // Flushes what was written and closes the file. An error of either is data loss: where the file is on
  // a server, these calls are the write.
  absl::Status Close();

 private:
  ArchiveFile(int descriptor, std::filesystem::path path, bool created)
      : descriptor_(descriptor), path_(std::move(path)), created_(created) {}
  int descriptor_ = -1;
  std::filesystem::path path_;
  bool created_ = false;
};

// The game's rink map as the launch's archives draw it (ArchiveRinkMap.h, unit 31b).
struct ArchiveRinkMap;

// What an output takes of the launch's device and of runtime.amd.
struct ArchiveDevice {
  // The HIP device, which is the encoders' too.
  int device = 0;
  // The surfaces an output's encoder may hold.
  unsigned pool_frames = 0;
  GstClockTime operation_timeout = 0, cancellation_poll = 0;
  size_t maximum_encoded_packet_bytes = 0;
  gst::ArchiveQueue archive_queue{};
  // The rink map every output of the launch draws on its picture, where the launch has one (unit 31b).
  std::shared_ptr<const ArchiveRinkMap> rink_map;
};

// What the run's first pair tells every output.
struct ArchiveClock {
  // The pair clock's rate.
  int rate_n = 0, rate_d = 0;
  // The cameras' colorimetry as they are decoded: an archive is encoded in it.
  GstVideoColorimetry colorimetry{};
  // The first pair's time in the synchronized recording.
  GstClockTime first_pair = 0;
};

// The recorded track an output carries.
struct ArchiveSound {
  AudioBounds bounds;
  // The selected camera's chapters, in their order.
  std::vector<std::filesystem::path> chapters;
  // Where the track stands at the pair clock's zero, less the first pair's time (AudioSourceOffset).
  GstClockTime source_offset = 0;
};

// What an archive's file holds, or what its output took: so many pictures, in a codec, at a size.
struct ArchiveContents {
  uint64_t pictures = 0;
  bool hevc = false;
  int width = 0, height = 0;
};

// What an output asks of its file when its encoder has drained: that the file of the archive `name` holds
// what the output took. Data loss, in the archive's name, where it holds anything else.
absl::Status HoldsWhatWasTaken(const std::string& name, const ArchiveContents& file, const ArchiveContents& taken);

// What an output answers a pause of the process, or its resume, from what the launcher's output said of
// it (`VaProgramBridge::SetPaused`): true where it is paused or takes pictures again; false where there
// was nothing to pause, which is an output whose stream has ended in order or ended while it was asked,
// in the launcher's words for those; and its status, in the archive's name, for anything else.
absl::StatusOr<bool> PauseAnswer(const std::string& name, const absl::Status& said);

// Opens the output of a Program archive: the Program archive, the 4K copy or the mobile copy, by its
// settings. `handoff` is the element its branch ends in. The output takes the file: it closes it when it
// is whole, and whatever else becomes of it.
absl::StatusOr<std::unique_ptr<ArchiveOutput>> OpenProgramArchive(
    const ArchiveSettings& settings,
    ArchiveFile file,
    const ArchiveDevice& device,
    const ArchiveClock& clock,
    const std::optional<ArchiveSound>& sound,
    GstElement* handoff,
    ArchivePictureTaken taken);

// Opens the output of the stitched archive, for a panorama of `panorama`'s width and height. It brings the
// element that takes the panorama (ArchiveOutput::Element), which keeps `pending_events` serialized events
// for its output. The launcher's branch fits the panorama to its encoder itself: settings whose size is
// not that fit were made for another panorama, and are refused.
absl::StatusOr<std::unique_ptr<ArchiveOutput>> OpenStitchedArchive(
    const ArchiveSettings& settings,
    ArchiveFile file,
    const ArchiveDevice& device,
    const ArchiveClock& clock,
    const std::optional<ArchiveSound>& sound,
    std::pair<int, int> panorama,
    guint pending_events,
    ArchivePictureTaken taken);

} // namespace hm::application::amd
