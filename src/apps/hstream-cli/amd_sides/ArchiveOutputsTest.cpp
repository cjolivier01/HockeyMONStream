// The outputs of an AMD launch's archives (ArchiveOutputs.h), as far as no device is asked: the file an
// archive is written into, in place, and what an opener turns down before it reaches an encoder. The
// outputs themselves are run on a device by the sinks' hardware test.
// docs/gpu-backend-one-application-plan.md, unit 26.
#include <fcntl.h>
#include <gst/gst.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/ArchiveOutputs.h"

// What the test's own fsync has seen: each descriptor that was flushed, and whether it was open then; and
// one descriptor whose next flush fails.
std::mutex flushes_mutex;
std::vector<std::pair<int, bool>> flushes;
int flush_that_fails = -1;

// The C library's fsync is the program's own here, for every caller of the process, the sides' library
// among them: it notes the call, fails where the test asked it to, as a file server does that could not
// take what was written, and otherwise does what the library's does.
extern "C" int fsync(int descriptor) {
  bool fails = false;
  {
    std::lock_guard<std::mutex> lock(flushes_mutex);
    flushes.emplace_back(descriptor, ::fcntl(descriptor, F_GETFD) != -1);
    fails = descriptor == flush_that_fails;
    if (fails)
      flush_that_fails = -1;
  }
  if (fails) {
    errno = EIO;
    return -1;
  }
  return static_cast<int>(::syscall(SYS_fsync, descriptor));
}

namespace {
namespace fs = std::filesystem;
using hm::application::amd::ArchiveClock;
using hm::application::amd::ArchiveContents;
using hm::application::amd::ArchiveDevice;
using hm::application::amd::ArchiveFile;
using hm::application::amd::ArchiveRoute;
using hm::application::amd::ArchiveSettings;
using hm::application::amd::ArchiveSound;
using hm::application::amd::HoldsWhatWasTaken;
using hm::application::amd::OpenProgramArchive;
using hm::application::amd::PauseAnswer;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// A directory of the test's own, removed with it.
struct Scratch {
  fs::path path;
  Scratch() {
    const char* root = std::getenv("TEST_TMPDIR");
    std::string name = ((root ? fs::path(root) : fs::temp_directory_path()) / "archive-outputs-XXXXXX").string();
    path = mkdtemp(name.data()) ? name : std::string();
  }
  ~Scratch() {
    std::error_code error;
    if (!path.empty())
      fs::remove_all(path, error);
  }
};

struct stat Stat(const fs::path& path) {
  struct stat status{};
  if (::lstat(path.c_str(), &status) != 0)
    status.st_ino = 0;
  return status;
}

// How many descriptors the process has open.
int Descriptors() {
  int open = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    (void)entry;
    ++open;
  }
  return open;
}

void TestTheFile(const fs::path& scratch) {
  // A file is made new whatever the last error of the thread was: it is opened once, and one descriptor
  // more is open for it.
  {
    const fs::path fresh = scratch / "program_mobile_output.mkv";
    const int before = Descriptors();
    errno = EEXIST;
    auto file = ArchiveFile::Open(fresh);
    Expect(file.ok() && file->created(), "a file is made new while the last error says that one exists");
    Expect(
        Descriptors() == before + 1,
        "and is opened once: " + std::to_string(Descriptors() - before) + " descriptors more");
  }
  // A path that names nothing: the file is made, for its owner alone.
  const fs::path made = scratch / "program_8k_output-with-audio.mkv";
  {
    auto file = ArchiveFile::Open(made);
    Expect(file.ok(), "a file that is not there is made: " + file.status().ToString());
    if (!file.ok())
      return;
    const auto status = Stat(made);
    Expect(
        S_ISREG(status.st_mode) && status.st_size == 0 && (status.st_mode & 0777) == 0600,
        "empty, and its owner's alone to read and write");
    Expect(file->descriptor() >= 0 && file->path() == made && file->created(), "with its descriptor and its path");
    Expect((::fcntl(file->descriptor(), F_GETFD) & FD_CLOEXEC) != 0, "a descriptor no program started later inherits");
    Expect((::fcntl(file->descriptor(), F_GETFL) & O_ACCMODE) == O_RDWR, "open for reading and writing");
    // What is written through the descriptor is the file's, and stays after the close.
    Expect(::write(file->descriptor(), "archive", 7) == 7, "bytes are written through it");
    const int descriptor = file->descriptor();
    {
      std::lock_guard<std::mutex> lock(flushes_mutex);
      flushes.clear();
    }
    Expect(file->Close().ok(), "the file is flushed and closed");
    Expect(file->descriptor() == -1 && ::fcntl(descriptor, F_GETFD) == -1, "its descriptor is closed");
    {
      std::lock_guard<std::mutex> lock(flushes_mutex);
      Expect(
          flushes == (std::vector<std::pair<int, bool>>{{descriptor, true}}),
          "what was written is flushed once, through the descriptor while it is open, before the close: " +
              std::to_string(flushes.size()) + " flushes");
    }
    const absl::Status again = file->Close();
    Expect(
        absl::IsFailedPrecondition(again) &&
            again.message() == "The archive's file " + made.string() + " is closed already",
        "a second close is refused: " + again.ToString());
    Expect(fs::file_size(made) == 7 && Stat(made).st_ino == status.st_ino, "the bytes are in the very file");
  }
  // A flush that fails is data loss, said with the system's reason, and the file is closed all the same: on
  // a file server the flush is where a write's error is said.
  {
    const fs::path lost = scratch / "flush-fails.mkv";
    auto file = ArchiveFile::Open(lost);
    Expect(file.ok(), "a file for the flush that fails: " + file.status().ToString());
    if (!file.ok())
      return;
    const int descriptor = file->descriptor();
    {
      std::lock_guard<std::mutex> lock(flushes_mutex);
      flush_that_fails = descriptor;
    }
    const absl::Status closed = file->Close();
    Expect(
        absl::IsDataLoss(closed) &&
            closed.message() == "The archive's file " + lost.string() + " cannot be flushed: " + std::strerror(EIO),
        "a flush that fails is data loss, with the system's reason: " + closed.ToString());
    Expect(file->descriptor() == -1 && ::fcntl(descriptor, F_GETFD) == -1, "and the file is closed all the same");
  }
  // A file that holds something is not written over, and nothing of it changes.
  {
    const auto before = Stat(made);
    const auto file = ArchiveFile::Open(made);
    Expect(
        absl::IsFailedPrecondition(file.status()) &&
            file.status().message() ==
                "The archive's file " + made.string() +
                    " is not an empty file: an archive is written into the file as it is named, and over nothing",
        "a file that holds something is refused: " + file.status().ToString());
    const auto after = Stat(made);
    Expect(
        after.st_ino == before.st_ino && after.st_size == 7 && after.st_mtim.tv_sec == before.st_mtim.tv_sec &&
            after.st_mtim.tv_nsec == before.st_mtim.tv_nsec,
        "and is as it was");
  }
  // A file that was reserved: the archive goes into that very file, with its mode as it was.
  {
    const fs::path reserved = scratch / "program_4k_output.hstream-managed-1.mkv";
    const int reservation = ::open(reserved.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0640);
    Expect(reservation >= 0, "the test reserves a file");
    ::close(reservation);
    const auto before = Stat(reserved);
    auto file = ArchiveFile::Open(reserved);
    Expect(file.ok(), "a reserved file is opened: " + file.status().ToString());
    if (file.ok()) {
      struct stat opened{};
      Expect(
          ::fstat(file->descriptor(), &opened) == 0 && opened.st_ino == before.st_ino && opened.st_dev == before.st_dev,
          "it is the very file that was reserved");
      Expect(!file->created(), "which this opening did not make");
      Expect((Stat(reserved).st_mode & 0777) == (before.st_mode & 0777), "with its mode as it was");
      // Left open: the file goes with the object.
      const int descriptor = file->descriptor();
      {
        ArchiveFile moved = std::move(*file);
        Expect(moved.descriptor() == descriptor && file->descriptor() == -1, "a file moves with its descriptor");
        ArchiveFile other = std::move(moved);
        moved = std::move(other);
        Expect(moved.descriptor() == descriptor && other.descriptor() == -1, "and moves back");
      }
      Expect(::fcntl(descriptor, F_GETFD) == -1, "a file that goes unclosed closes its descriptor");
      Expect(Stat(reserved).st_ino == before.st_ino, "and leaves the file where it was");
    }
  }
  // A file assigned over another: the file it held is closed, and it is the other one, with its path and
  // with whether its opening made it. Assigned to itself, it is as it was.
  {
    const fs::path found = scratch / "assigned-found.mkv";
    std::ofstream(found).close();
    auto over = ArchiveFile::Open(scratch / "assigned-over.mkv");
    auto other = ArchiveFile::Open(found);
    Expect(over.ok() && other.ok() && over->created() && !other->created(), "two files for an assignment");
    if (over.ok() && other.ok()) {
      const int held = over->descriptor();
      const int taken = other->descriptor();
      const int before = Descriptors();
      *over = std::move(*other);
      Expect(
          ::fcntl(held, F_GETFD) == -1 && Descriptors() == before - 1, "a file assigned over closes the file it held");
      Expect(
          over->descriptor() == taken && over->path() == found && !over->created() && other->descriptor() == -1,
          "and is the other file, with its path and with what made it");
      ArchiveFile& same = *over;
      *over = std::move(same);
      Expect(
          over->descriptor() == taken && ::fcntl(taken, F_GETFD) != -1 && over->path() == found,
          "a file assigned to itself is as it was");
    }
  }
  // What is no file to write an archive into.
  const fs::path directory = scratch / "a-directory.mkv";
  fs::create_directory(directory);
  const auto at_directory = ArchiveFile::Open(directory);
  Expect(
      absl::IsUnavailable(at_directory.status()) &&
          at_directory.status().message().find("The archive's file " + directory.string() + " cannot be opened: ") == 0,
      "a directory is refused: " + at_directory.status().ToString());
  // A link is not followed, to a file that holds nothing and to nothing alike: neither is touched or made.
  const fs::path target = scratch / "target.mkv";
  std::ofstream(target).close();
  const fs::path link = scratch / "a-link.mkv";
  fs::create_symlink(target, link);
  const auto at_link = ArchiveFile::Open(link);
  Expect(
      absl::IsUnavailable(at_link.status()) &&
          at_link.status().message().find("The archive's file " + link.string() + " cannot be opened: ") == 0,
      "a link is refused: " + at_link.status().ToString());
  const fs::path dangling = scratch / "a-dangling-link.mkv";
  const fs::path nowhere = scratch / "not-there.mkv";
  fs::create_symlink(nowhere, dangling);
  Expect(absl::IsUnavailable(ArchiveFile::Open(dangling).status()), "a link to nothing is refused");
  Expect(!fs::exists(nowhere), "and what it names is not made");
  // What stands at the path and is no file: a pipe holds nothing, and is no file to write an archive into.
  const fs::path pipe = scratch / "a-pipe.mkv";
  Expect(::mkfifo(pipe.c_str(), 0600) == 0, "the test makes a pipe");
  const auto at_pipe = ArchiveFile::Open(pipe);
  Expect(
      absl::IsFailedPrecondition(at_pipe.status()) &&
          at_pipe.status().message() ==
              "The archive's file " + pipe.string() +
                  " is not an empty file: an archive is written into the file as it is named, and over nothing",
      "a pipe is refused: " + at_pipe.status().ToString());
  // A directory that is not there is not made either.
  const fs::path orphan = scratch / "no-directory" / "program.mkv";
  Expect(absl::IsUnavailable(ArchiveFile::Open(orphan).status()), "a file in a directory that is not there is refused");
  Expect(!fs::exists(orphan.parent_path()), "and the directory is not made");
}

ArchiveSettings Settings(ArchiveRoute route, const fs::path& path) {
  ArchiveSettings settings;
  settings.route = route;
  settings.sink_id = 6;
  settings.hevc = true;
  settings.width = 384;
  settings.height = 192;
  settings.bitrate_kbps = 1000;
  settings.keyframe_interval = 25;
  settings.path = path;
  return settings;
}

ArchiveClock Clock() {
  ArchiveClock clock;
  clock.rate_n = 25;
  clock.rate_d = 1;
  gst_video_colorimetry_from_string(&clock.colorimetry, "bt709");
  return clock;
}

// What an opener turns down before it reaches an encoder or the device.
void TestTurnedDown(const fs::path& scratch) {
  const ArchiveDevice device{0, 8, 5 * GST_SECOND, GST_MSECOND, 4 * 1024 * 1024};
  int number = 0;
  const auto file = [&] {
    auto opened = ArchiveFile::Open(scratch / ("turned-down-" + std::to_string(++number) + ".mkv"));
    Expect(opened.ok(), "a file for an opener: " + opened.status().ToString());
    return std::move(*opened);
  };
  const auto name = [&](const char* route) {
    return std::string("The ") + route + " archive of sink 6 (" +
        (scratch / ("turned-down-" + std::to_string(number) + ".mkv")).string() + ")";
  };
  GstElement* handoff = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make("fakesink", nullptr)));

  // The stitched archive's settings at the Program archives' opener, and no element to read.
  auto opened =
      OpenProgramArchive(Settings(ArchiveRoute::kStitched, "x"), file(), device, Clock(), std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() ==
              name("stitched") + ": a Program archive's output reads the element of its branch",
      "the stitched archive is not a Program archive's output: " + opened.status().ToString());
  opened =
      OpenProgramArchive(Settings(ArchiveRoute::kProgram4K, "x"), file(), device, Clock(), std::nullopt, nullptr, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() ==
              name("program-4k") + ": a Program archive's output reads the element of its branch",
      "a Program archive's output needs its branch's element: " + opened.status().ToString());
  // A clock that is none.
  auto still = Clock();
  still.rate_n = 0;
  opened =
      OpenProgramArchive(Settings(ArchiveRoute::kProgram4K, "x"), file(), device, still, std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() == name("program-4k") + ": no encoder surface is 384x192 at 0/1",
      "a pair clock that does not run: " + opened.status().ToString());
  still = Clock();
  still.rate_d = 0;
  opened =
      OpenProgramArchive(Settings(ArchiveRoute::kProgram4K, "x"), file(), device, still, std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() == name("program-4k") + ": no encoder surface is 384x192 at 25/0",
      "a pair clock over nothing: " + opened.status().ToString());
  // A picture that is none.
  auto flat = Settings(ArchiveRoute::kProgramMobile, "x");
  flat.hevc = false;
  flat.height = 0;
  opened = OpenProgramArchive(flat, file(), device, Clock(), std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() == name("program-mobile") + ": no encoder surface is 384x0 at 25/1",
      "a picture without a height: " + opened.status().ToString());
  auto thin = Settings(ArchiveRoute::kProgramMobile, "x");
  thin.width = 0;
  opened = OpenProgramArchive(thin, file(), device, Clock(), std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() == name("program-mobile") + ": no encoder surface is 0x192 at 25/1",
      "a picture without a width: " + opened.status().ToString());
  // A picture no surface holds: its sides are numbers, and GStreamer makes no picture of them.
  auto vast = Settings(ArchiveRoute::kProgram, "x");
  vast.width = 1 << 30;
  vast.height = 1 << 30;
  opened = OpenProgramArchive(vast, file(), device, Clock(), std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() == name("program") + ": no encoder surface is 1073741824x1073741824 at 25/1",
      "a picture no surface holds: " + opened.status().ToString());
  // Sound without a chapter, with bounds that are none, and from a chapter that is not there: each in the
  // reader's words with the archive's name.
  ArchiveSound sound;
  sound.bounds = {5000000000, 1048576, 4096, 8192, 192000};
  opened = OpenProgramArchive(Settings(ArchiveRoute::kProgram, "x"), file(), device, Clock(), sound, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() == name("program") + ": the recorded track has no chapter",
      "sound without a chapter: " + opened.status().ToString());
  sound.chapters = {scratch / "no-such-chapter.mp4"};
  opened = OpenProgramArchive(Settings(ArchiveRoute::kProgram, "x"), file(), device, Clock(), sound, handoff, {});
  Expect(
      absl::IsNotFound(opened.status()) &&
          opened.status().message() ==
              name("program") + ": MP4 audio requires a local regular file: " + sound.chapters.front().string(),
      "sound from a chapter that is not there: " + opened.status().ToString());
  ArchiveSound unbounded = sound;
  unbounded.bounds.maximum_packet_bytes = 0;
  opened = OpenProgramArchive(Settings(ArchiveRoute::kProgram, "x"), file(), device, Clock(), unbounded, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() ==
              name("program") + ": MP4 audio requires positive finite packet, frame and time bounds",
      "sound read within bounds that are none: " + opened.status().ToString());
  // A filter that is none of the schema's.
  auto filtered = Settings(ArchiveRoute::kProgram4K, "x");
  filtered.interpolation = static_cast<hm::program::ArchiveInterpolation>(42);
  opened = OpenProgramArchive(filtered, file(), device, Clock(), std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) && opened.status().message().find(name("program-4k") + ": ") == 0,
      "a filter that is none: " + opened.status().ToString());
  // An element that is not the one a branch ends in: the launcher's output refuses it, before any device.
  opened =
      OpenProgramArchive(Settings(ArchiveRoute::kProgram, "x"), file(), device, Clock(), std::nullopt, handoff, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) && opened.status().message().find(name("program") + ": ") == 0,
      "an element no output reads: " + opened.status().ToString());
  // The stitched archive's opener: a Program archive's settings, a stitched archive that is not HEVC, and
  // a panorama that is no picture, which the launcher's fit refuses before it asks a device.
  opened = OpenStitchedArchive(
      Settings(ArchiveRoute::kProgram, "x"), file(), device, Clock(), std::nullopt, {384, 192}, 10, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() ==
              name("program") + ": the stitched archive's output writes the stitched archive, as HEVC",
      "a Program archive is not the stitched archive's output: " + opened.status().ToString());
  auto eight = Settings(ArchiveRoute::kStitched, "x");
  eight.hevc = false;
  opened = OpenStitchedArchive(eight, file(), device, Clock(), std::nullopt, {384, 192}, 10, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() ==
              name("stitched") + ": the stitched archive's output writes the stitched archive, as HEVC",
      "a stitched archive that is not HEVC: " + opened.status().ToString());
  opened = OpenStitchedArchive(
      Settings(ArchiveRoute::kStitched, "x"), file(), device, Clock(), std::nullopt, {384, 1}, 10, {});
  Expect(
      absl::IsInvalidArgument(opened.status()) &&
          opened.status().message() == name("stitched") + ": Stitched HEVC requires a positive canvas and NV12 or P010",
      "a panorama that is no picture, in the launcher's words with the archive's name: " + opened.status().ToString());
  // Each refusal let its file go: closed, and left where it stood, empty.
  bool left = true;
  for (int at = 1; at <= number; ++at) {
    const fs::path path = scratch / ("turned-down-" + std::to_string(at) + ".mkv");
    left = left && fs::exists(path) && fs::file_size(path) == 0;
  }
  Expect(left, "an archive that is not opened leaves its file empty where it stood");

  gst_object_unref(handoff);
}
} // namespace

// What an output asks of its file at the end: the pictures it took, in its codec, at its size.
void TestWhatTheFileHolds() {
  const std::string name = "The program-4k archive of sink 6 (/games/a/program_4k.mkv)";
  const ArchiveContents taken{240, true, 3840, 2160};
  Expect(HoldsWhatWasTaken(name, taken, taken).ok(), "a file that holds what its output took is whole");
  const ArchiveContents eight_bit{16, false, 1280, 720};
  Expect(HoldsWhatWasTaken(name, eight_bit, eight_bit).ok(), "and so is one of H.264");
  const auto lost = [&](const ArchiveContents& file, const ArchiveContents& was_taken, const std::string& words) {
    const absl::Status held = HoldsWhatWasTaken(name, file, was_taken);
    Expect(
        absl::IsDataLoss(held) && held.message() == name + " does not hold what its output took: " + words,
        words + ": " + held.ToString());
  };
  lost({239, true, 3840, 2160}, taken, "239 of 240 pictures, HEVC 3840x2160 where HEVC 3840x2160 was to be written");
  lost({241, true, 3840, 2160}, taken, "241 of 240 pictures, HEVC 3840x2160 where HEVC 3840x2160 was to be written");
  lost({240, false, 3840, 2160}, taken, "240 of 240 pictures, H.264 3840x2160 where HEVC 3840x2160 was to be written");
  lost({16, true, 1280, 720}, eight_bit, "16 of 16 pictures, HEVC 1280x720 where H.264 1280x720 was to be written");
  lost({240, true, 3838, 2160}, taken, "240 of 240 pictures, HEVC 3838x2160 where HEVC 3840x2160 was to be written");
  lost({240, true, 3840, 2162}, taken, "240 of 240 pictures, HEVC 3840x2162 where HEVC 3840x2160 was to be written");
  lost({0, false, 0, 0}, taken, "0 of 240 pictures, H.264 0x0 where HEVC 3840x2160 was to be written");
}

// What an output answers a pause of the process with, from what the launcher's output said of it. The two
// things that are nothing to pause are the launcher's words for a stream that has ended: `launcher` is the
// source that says them, read as text.
void TestWhatAPauseIsAnswered(const char* launcher) {
  const std::string name = "The program archive of sink 2 (/games/a/program.mp4)";
  std::string source;
  if (launcher) {
    std::ifstream file(launcher);
    source.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  }
  Expect(!source.empty(), "the test is given the source of the launcher's output");
  absl::StatusOr<bool> answer = PauseAnswer(name, absl::OkStatus());
  Expect(answer.ok() && *answer, "an output that was paused, or takes pictures again");
  for (const std::string ended : {"Program branch has ended", "Program branch ended before control"}) {
    answer = PauseAnswer(name, absl::FailedPreconditionError(ended));
    Expect(answer.ok() && !*answer, "nothing to pause: " + ended);
    answer = PauseAnswer(name, absl::InternalError(ended));
    Expect(
        absl::IsInternal(answer.status()) && answer.status().message() == name + ": " + ended,
        "the same words under another code are a failure: " + answer.status().ToString());
    Expect(
        source.find("absl::FailedPreconditionError(\"" + ended + "\")") != std::string::npos,
        "the launcher's output says a failed precondition in these words: " + ended);
  }
  answer = PauseAnswer(name, absl::FailedPreconditionError("Resume Program output before EOS"));
  Expect(
      absl::IsFailedPrecondition(answer.status()) &&
          answer.status().message() == name + ": Resume Program output before EOS",
      "another failed precondition is a failure, in the archive's name: " + answer.status().ToString());
  answer = PauseAnswer(name, absl::CancelledError("Program branch cancelled"));
  Expect(
      absl::IsCancelled(answer.status()) && answer.status().message() == name + ": Program branch cancelled",
      "an output that was given up says so, in the archive's name: " + answer.status().ToString());
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A GLib critical is a fault of what is tested, said here or by GStreamer on its behalf: it ends the
  // test at once, with its words.
  g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  Scratch scratch;
  if (scratch.path.empty()) {
    std::cerr << "no directory for the test" << std::endl;
    return 2;
  }
  TestTheFile(scratch.path);
  TestTurnedDown(scratch.path);
  TestWhatTheFileHolds();
  TestWhatAPauseIsAnswered(argc > 1 ? argv[1] : nullptr);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
