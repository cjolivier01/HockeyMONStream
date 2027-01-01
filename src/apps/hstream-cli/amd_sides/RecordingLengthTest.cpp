// A saved recording's length, read as far as a question needs it (RecordingLength.h), over a reader that
// counts: which chapters a need is answered from, and in which order; what the cameras' offsets take; where
// the bound decides and where it does not (within a second of the need, a camera with no chapter left, a
// chapter that does not read, a need or a sum that does not fit, a recording with no camera); the whole
// length as the application's own sum gives it, with the reads it takes and where it ends; that no chapter
// is asked twice; a thousand recordings made from a fixed seed, each held to the application's sum; and the
// application's own reading of a chapter that is no video. It needs no recording and no device, and it keeps
// the application's reader to its first backend, so that it starts no plugin scanner and looks for no camera.
// docs/gpu-backend-one-application-plan.md, unit 30j.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/RecordingLength.h"

namespace {
using hm::application::amd::RecordedCamera;
using hm::application::amd::RecordingLength;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

constexpr uint64_t kSecond = 1'000'000'000;
constexpr uint64_t kNone = std::numeric_limits<uint64_t>::max();

// A recording by its chapters' lengths, with a reader that says each and keeps what it was asked, in order.
// A length of kNone is a chapter that does not read.
struct Recording {
  std::map<std::string, uint64_t> lengths;
  std::vector<std::string> asked;

  hm::application::amd::ChapterNanoseconds Reader() {
    return [this](const std::string& file) -> std::optional<uint64_t> {
      asked.push_back(file);
      const auto found = lengths.find(file);
      if (found == lengths.end() || found->second == kNone)
        return std::nullopt;
      return found->second;
    };
  }

  // A camera of chapters named `name`0, `name`1, ... with these lengths.
  RecordedCamera Camera(const std::string& name, const std::vector<uint64_t>& chapters, uint64_t offset_ns) {
    RecordedCamera camera;
    camera.offset_ns = offset_ns;
    for (size_t index = 0; index < chapters.size(); ++index) {
      const std::string file = name + std::to_string(index);
      lengths[file] = chapters[index];
      camera.files.push_back(file);
    }
    return camera;
  }
};

std::string Listed(const std::vector<std::string>& files) {
  std::string listed;
  for (const std::string& file : files)
    listed += (listed.empty() ? "" : " ") + file;
  return listed.empty() ? "(none)" : listed;
}

// The application's own sum, as the start-up's question had it before this reader: every chapter in order,
// nothing at the first that does not read.
std::optional<uint64_t> AsBefore(
    const std::vector<RecordedCamera>& cameras,
    const std::map<std::string, uint64_t>& lengths) {
  uint64_t duration = kNone;
  for (const RecordedCamera& camera : cameras) {
    uint64_t total_ns = 0;
    for (const std::string& file : camera.files) {
      const uint64_t length = lengths.at(file);
      if (length == kNone)
        return std::nullopt;
      total_ns += length;
    }
    duration = std::min(duration, total_ns > camera.offset_ns ? total_ns - camera.offset_ns : 0);
  }
  return duration;
}

void TheFirstChaptersDecide() {
  // Two cameras of four chapters of ten minutes each; the second begins 0.5 s into its first chapter.
  Recording recording;
  const uint64_t ten = 600 * kSecond;
  std::vector<RecordedCamera> cameras{
      recording.Camera("left", {ten, ten, ten, ten}, 0), recording.Camera("right", {ten, ten, ten, ten}, kSecond / 2)};
  RecordingLength length(cameras, recording.Reader());
  Expect(length.Asked() == 0, "nothing is read before a question");
  // A place a minute in: the first chapter of each camera, the lower camera first.
  Expect(length.CertainlyPasses(60 * kSecond), "a place a minute in is inside");
  Expect(Listed(recording.asked) == "left0 right0", "from the first chapter of each: " + Listed(recording.asked));
  // A second question that the same chapters answer reads nothing more.
  Expect(length.CertainlyPasses(599 * kSecond - kSecond / 2), "a place the first chapters pass by a second");
  Expect(length.Asked() == 2, "and nothing more is read for it");
  // Within a second of what the first chapters come to: the camera that holds the bound back is read on,
  // and that is the one with the offset.
  Expect(length.CertainlyPasses(599 * kSecond), "a place within a second of the first chapters' end");
  Expect(
      Listed(recording.asked) == "left0 right0 right1",
      "reads the chapter behind them of the camera that holds the bound back: " + Listed(recording.asked));
  // Fifteen minutes in: the other camera's second chapter, and no third.
  Expect(length.CertainlyPasses(900 * kSecond), "a place fifteen minutes in");
  Expect(
      Listed(recording.asked) == "left0 right0 right1 left1",
      "reads the other camera's second chapter and no third: " + Listed(recording.asked));
  // The whole length reads the rest, each camera's in order, and is the sum less the offset.
  const auto whole = length.Whole();
  Expect(whole && *whole == 4 * ten - kSecond / 2, "the whole length is the shorter camera's behind its offset");
  Expect(
      Listed(recording.asked) == "left0 right0 right1 left1 left2 left3 right2 right3",
      "every chapter once, the rest in the cameras' order: " + Listed(recording.asked));
  Expect(length.Asked() == 8 && recording.asked.size() == 8, "eight chapters, eight asks");
  // And every question after it is answered from what was read.
  Expect(length.CertainlyPasses(2000 * kSecond) && !length.CertainlyPasses(4 * ten), "inside and past the end");
  const auto again = length.Whole();
  Expect(again && *again == *whole && length.Asked() == 8, "nothing is asked twice");
}

void WhereTheBoundDoesNotDecide() {
  const uint64_t ten = 600 * kSecond;
  {
    // The shorter camera has no chapter left: the bound says nothing, whatever the longer one still holds,
    // and the longer one's later chapters are not read for the question.
    Recording recording;
    std::vector<RecordedCamera> cameras{
        recording.Camera("left", {ten}, 0), recording.Camera("right", {ten, ten, ten}, 0)};
    RecordingLength length(cameras, recording.Reader());
    Expect(!length.CertainlyPasses(601 * kSecond), "a place past the shorter camera's end is not certain");
    Expect(
        Listed(recording.asked) == "left0 right0",
        "and the longer camera's later chapters are not read for it: " + Listed(recording.asked));
    // At the end, and within a second before it: not certain either. A second before it and more: certain.
    Expect(!length.CertainlyPasses(ten), "the end itself");
    Expect(!length.CertainlyPasses(ten - kSecond + 1), "less than a second before the end");
    Expect(length.CertainlyPasses(ten - kSecond), "a second before the end");
    Expect(length.CertainlyPasses(ten - 1, 0), "with no margin, anything before the end");
    Expect(length.CertainlyPasses(ten, 0), "and the end itself, which the length reaches and does not pass");
    Expect(!length.CertainlyPasses(ten + 1, 0), "and nothing past it");
    const auto whole = length.Whole();
    Expect(whole && *whole == ten, "the whole length is the shorter camera's");
    Expect(length.Asked() == 4, "which reads the longer camera's chapters too, as the application's sum does");
  }
  {
    // An offset that takes a camera's whole first chapter: that camera is read on, the other is not.
    Recording recording;
    std::vector<RecordedCamera> cameras{
        recording.Camera("left", {ten, ten}, 0), recording.Camera("right", {ten, ten}, ten + kSecond)};
    RecordingLength length(cameras, recording.Reader());
    Expect(length.CertainlyPasses(30 * kSecond), "a place behind an offset longer than a chapter");
    Expect(Listed(recording.asked) == "left0 right0 right1", "reads that camera's next: " + Listed(recording.asked));
    const auto whole = length.Whole();
    Expect(whole && *whole == ten - kSecond, "the whole length behind that offset");
  }
  {
    // An offset longer than a camera's chapters: nought, and nothing is certain.
    Recording recording;
    std::vector<RecordedCamera> cameras{
        recording.Camera("left", {ten}, 0), recording.Camera("right", {ten}, ten + kSecond)};
    RecordingLength length(cameras, recording.Reader());
    Expect(!length.CertainlyPasses(0), "nothing is certain of a camera whose offset is past its end");
    Expect(length.CertainlyPasses(0, 0), "but nought with no margin, which any length reaches");
    Expect(!length.CertainlyPasses(1, 0), "and no more than nought");
    const auto whole = length.Whole();
    Expect(whole && *whole == 0, "the whole length is nought");
  }
  {
    // A need or a margin that does not fit, and a recording with no camera.
    Recording recording;
    std::vector<RecordedCamera> cameras{recording.Camera("left", {ten}, 0), recording.Camera("right", {ten}, 0)};
    RecordingLength length(cameras, recording.Reader());
    Expect(!length.CertainlyPasses(kNone), "the greatest need is not certain");
    Expect(!length.CertainlyPasses(kNone - kSecond + 1), "nor one that the margin carries past it");
    Expect(length.Asked() == 0, "and neither reads a chapter");
    RecordingLength none({}, recording.Reader());
    Expect(!none.CertainlyPasses(0), "a recording with no camera is certain of nothing");
    const auto whole = none.Whole();
    Expect(whole && *whole == kNone, "and its whole length is where the application's sum begins");
  }
  {
    // A camera with no chapter: nought.
    Recording recording;
    std::vector<RecordedCamera> cameras{recording.Camera("left", {}, 0), recording.Camera("right", {ten}, 0)};
    RecordingLength length(cameras, recording.Reader());
    Expect(!length.CertainlyPasses(0), "a camera with no chapter is certain of nothing");
    const auto whole = length.Whole();
    Expect(whole && *whole == 0, "and the whole length is nought");
  }
}

void AChapterThatDoesNotRead() {
  const uint64_t ten = 600 * kSecond;
  {
    // A later chapter that does not read is not met where the first chapters decide.
    Recording recording;
    std::vector<RecordedCamera> cameras{
        recording.Camera("left", {ten, kNone, ten}, 0), recording.Camera("right", {ten, ten, ten}, 0)};
    RecordingLength length(cameras, recording.Reader());
    Expect(length.CertainlyPasses(60 * kSecond), "the first chapters decide before a chapter that does not read");
    Expect(Listed(recording.asked) == "left0 right0", "which is not asked: " + Listed(recording.asked));
    // Where it has to be read, nothing is certain, and the whole length is nothing, as the application's sum.
    Expect(!length.CertainlyPasses(700 * kSecond), "a place behind it is not certain");
    Expect(Listed(recording.asked) == "left0 right0 left1", "it was asked once: " + Listed(recording.asked));
    Expect(!length.CertainlyPasses(60 * kSecond), "and nothing is certain of the recording from then on");
    Expect(!length.Whole(), "the whole length is nothing");
    Expect(
        Listed(recording.asked) == "left0 right0 left1",
        "and the sum ends at that chapter, which is not asked again: " + Listed(recording.asked));
    Expect(!length.Whole() && length.Asked() == 3, "however often it is asked");
  }
  {
    // In the second camera: the whole length reads the first camera whole, then ends at it.
    Recording recording;
    std::vector<RecordedCamera> cameras{
        recording.Camera("left", {ten, ten}, 0), recording.Camera("right", {kNone, ten}, 0)};
    RecordingLength length(cameras, recording.Reader());
    Expect(!length.Whole(), "a first chapter that does not read");
    Expect(Listed(recording.asked) == "left0 left1 right0", "ends the sum where it stands: " + Listed(recording.asked));
  }
  {
    // A chapter the reader has no length for at all, and a sum that does not fit.
    Recording recording;
    std::vector<RecordedCamera> cameras{recording.Camera("left", {ten}, 0)};
    cameras[0].files.push_back("missing");
    RecordingLength length(cameras, recording.Reader());
    Expect(!length.Whole(), "a file the reader gives nothing for");
    Recording wide;
    std::vector<RecordedCamera> wide_cameras{wide.Camera("left", {kNone - 5, 10}, 0)};
    RecordingLength too_long(wide_cameras, wide.Reader());
    Expect(
        too_long.CertainlyPasses(kSecond, 0) && too_long.Asked() == 1, "a first chapter of almost the greatest length");
    Expect(!too_long.Whole(), "a sum that does not fit is no length");
  }
}

void AThousandRecordings() {
  // Recordings made from a fixed seed: one to three cameras of nought to six chapters, lengths of up to
  // twenty minutes, one chapter in forty that does not read, offsets of up to a chapter and a half. Each is
  // asked a few needs and then its whole length, and held to the application's sum: a need the bound
  // passes is passed by the sum, by the margin; the whole length is the sum; and no chapter is asked twice.
  std::mt19937_64 random(30);
  int certain = 0, undecided = 0, unread = 0, saved = 0;
  for (int round = 0; round < 1000; ++round) {
    Recording recording;
    std::vector<RecordedCamera> cameras;
    const int count = 1 + static_cast<int>(random() % 3);
    for (int camera = 0; camera < count; ++camera) {
      std::vector<uint64_t> chapters;
      const int files = static_cast<int>(random() % 7);
      for (int file = 0; file < files; ++file)
        chapters.push_back(random() % 40 == 0 ? kNone : random() % (1200 * kSecond));
      cameras.push_back(recording.Camera(
          "c" + std::to_string(camera) + "-", chapters, random() % 3 == 0 ? random() % (1800 * kSecond) : 0));
    }
    const std::optional<uint64_t> before = AsBefore(cameras, recording.lengths);
    RecordingLength length(cameras, recording.Reader());
    size_t chapters = 0;
    for (const RecordedCamera& camera : cameras)
      chapters += camera.files.size();
    for (int question = 0; question < 4; ++question) {
      const uint64_t need = random() % (3600 * kSecond);
      const uint64_t margin = question % 2 ? 0 : RecordingLength::kDecidesBy;
      const size_t asked = length.Asked();
      if (length.CertainlyPasses(need, margin)) {
        ++certain;
        // Certain of a recording whose sum is nothing is the one answer that was nothing before: a chapter
        // behind the ones read does not read.
        if (!before)
          ++unread;
        else
          Expect(
              *before >= need + margin,
              "round " + std::to_string(round) + ": a need the bound passes is passed by the sum");
        if (length.Asked() < chapters)
          ++saved;
      } else {
        ++undecided;
      }
      Expect(
          length.Asked() >= asked && length.Asked() <= chapters,
          "round " + std::to_string(round) + ": no chapter twice");
    }
    const std::optional<uint64_t> whole = length.Whole();
    Expect(
        whole.has_value() == before.has_value() && (!whole || *whole == *before),
        "round " + std::to_string(round) + ": the whole length is the application's sum");
    Expect(length.Asked() <= chapters, "round " + std::to_string(round) + ": at most every chapter once");
    std::map<std::string, int> times;
    for (const std::string& file : recording.asked)
      ++times[file];
    bool once = true;
    for (const auto& [file, asked] : times)
      once = once && asked == 1;
    Expect(once, "round " + std::to_string(round) + ": each chapter was asked once at most");
  }
  Expect(
      certain > 500 && undecided > 500,
      "both answers are met: " + std::to_string(certain) + " certain, " + std::to_string(undecided) + " not");
  Expect(saved > 200, "and a need is often answered before the last chapter: " + std::to_string(saved));
  Expect(
      unread > 0,
      "a recording with a chapter that does not read behind the ones read is met: " + std::to_string(unread));
}

void TheApplicationsReading() {
  // The reader is kept to its first backend, as unit 24b's test keeps it. Behind FFmpeg, which turns a path
  // that is not there away, OpenCV would go on to its others: GStreamer, with the caller's registry and its
  // plugin scanner, and the camera backends, which look at the USB bus. The switches are OpenCV's own, read
  // at a process's first open, and this is this process's first.
  for (const char* backend : {"GSTREAMER", "GPHOTO2", "FIREWIRE", "V4L2", "CV_IMAGES", "CV_MJPEG"})
    setenv((std::string("OPENCV_VIDEOIO_PRIORITY_") + backend).c_str(), "0", 1);
  // A path that is no video has no length by the application's own reader, and a recording of it has none.
  Expect(
      !hm::application::amd::RecordedChapterNanoseconds("/nonexistent/recording-length-test/chapter.mp4"),
      "a chapter that is not there has no length");
  RecordedCamera camera;
  camera.files = {"/nonexistent/recording-length-test/chapter.mp4"};
  RecordingLength length({camera});
  Expect(!length.CertainlyPasses(0) && !length.Whole() && length.Asked() == 1, "and neither has its recording");
}

} // namespace

int main() {
  TheFirstChaptersDecide();
  WhereTheBoundDoesNotDecide();
  AChapterThatDoesNotRead();
  AThousandRecordings();
  TheApplicationsReading();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
