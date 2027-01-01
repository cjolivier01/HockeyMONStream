#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// A saved recording's length, read as far as a question needs it, for AMD.
//
// The start-up asks one thing of a recording before a game is claimed: whether a place lies inside it, the
// calibration's reference frame or the frame of a rink mask of a selected time
// (CalibrationLaunch.h, CalibrationFrameOutsideRecording). What decides is the cameras' common length behind
// their offsets, `min over the cameras of (the sum of its chapters' lengths less its offset)`, and to know
// that number every chapter of both cameras is opened: a chapter is a file of gigabytes whose header a reader
// opens the container for, and a game has a dozen.
//
// No question needs the number. Each needs to know that the length is MORE than a need: a place counted
// from the beginning is inside once the length passes it, and a time counted from the end once the length
// reaches its size. The chapters read so far give a bound from below: a camera's chapters read so far, less
// its offset, are no more than all of its chapters less its offset, and the least of the cameras' bounds is
// no more than the common length. So a need is answered from the first chapters on, one chapter at a
// time, and the rest are left to whoever needs them next: the application's own ask of every chapter's
// length, which finds what was read here remembered where it names the chapter by the path it was asked by
// here (ChapterLengths.h remembers a length under that path and the file's identity; ChapterLengthsAhead.h
// has the application's spelling). Under another spelling the application reads the chapter again, and no
// answer changes.
//
// The bound decides only where it passes the need by a second (kDecidesBy), and only "inside". Where it does
// not, every chapter is read and the question is answered from the whole length as it was before, with the
// same reader in the same order of the same sum: a refusal names the length, so it is said of the whole one;
// and a chapter that does not read anywhere in the recording makes the whole length nothing, so a question
// that comes to it refuses nothing, as before. What the bound does not see is a chapter behind the ones it
// read that does not read: where the first chapters decide, the question answers "inside" of a recording
// whose later chapter is broken, where it answered nothing before, and both are "not refused".
//
// One object is one recording for one launch's questions: a chapter is asked of the reader once, whichever
// question comes to it and whatever the reader said.
// docs/gpu-backend-one-application-plan.md, unit 30j.
namespace hm::application::amd {

// One camera of a saved recording: its chapters in the order they play, and what its offset cuts from its
// beginning. (Two other types have this name in namespaces of their own: hm::sources::RecordedCamera of the
// sources' seam, apps-common/ApplicationSources.h, and hm::program::RecordedCamera,
// program/RecordedSeekCamera.h. A source that takes two of them names each by its namespace.)
struct RecordedCamera {
  std::vector<std::string> files;
  uint64_t offset_ns = 0;
};

// A chapter's length in nanoseconds, or nothing where the chapter does not read.
using ChapterNanoseconds = std::function<std::optional<uint64_t>(const std::string& file)>;

// The application's own reading of a chapter's length, from what the application remembers of the chapter
// (hm::application::RecordedChapterLength): its frames over its rate as a whole number of nanoseconds, and
// nothing where the header gives no frames or no rate, or a length that is not above nought. The statements
// are PipelineApp.cpp's, which CalibrationLaunch.h lists (kCalibrationFrameStatements).
std::optional<uint64_t> RecordedChapterNanoseconds(const std::string& file);

class RecordingLength {
 public:
  // How far the bound has to pass a need before it decides.
  static constexpr uint64_t kDecidesBy = 1'000'000'000;

  explicit RecordingLength(std::vector<RecordedCamera> cameras, ChapterNanoseconds reader = RecordedChapterNanoseconds);

  // Whether the common length is certain to pass `need_ns` by `margin_ns` or more, from the chapters read so
  // far and as few more as that takes: the camera whose bound is the least is read on, one chapter at a
  // time, lowest camera first where two are level. True as soon as every camera's bound has reached
  // `need_ns + margin_ns` (so with no margin the length reaches the need and may not pass it). False where
  // the bound cannot say so: the camera that holds it back has no chapter left, a chapter that had to be
  // read does not read, the sum does not fit, or the recording has no camera. False decides nothing: the
  // caller then asks Whole() and answers as before.
  bool CertainlyPasses(uint64_t need_ns, uint64_t margin_ns = kDecidesBy);

  // The common length: every chapter not read yet is read, each camera's in order, the cameras in order, up
  // to the first that does not read. Nothing where a chapter does not read. A recording with no camera has
  // the length the application's own sum begins at, the greatest number, as before.
  std::optional<uint64_t> Whole();

  // How many chapters the reader was asked for so far: at most once each.
  size_t Asked() const {
    return asked_;
  }

 private:
  struct Camera {
    RecordedCamera recorded;
    // The lengths of the chapters read so far, in order; nothing for one that did not read.
    std::vector<std::optional<uint64_t>> lengths;
    // Their sum, and whether one of them did not read.
    uint64_t total_ns = 0;
    bool unread = false;
  };

  // Reads the camera's next chapter. False where it has none left.
  bool ReadNext(Camera& camera);
  // What the camera's chapters read so far come to behind its offset.
  static uint64_t BehindItsOffset(const Camera& camera);

  std::vector<Camera> cameras_;
  ChapterNanoseconds reader_;
  size_t asked_ = 0;
};

} // namespace hm::application::amd
