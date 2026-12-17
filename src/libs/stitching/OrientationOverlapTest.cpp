#include "hstream/src/libs/stitching/Orientation.h"

#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <opencv2/core.hpp>
#include <opencv2/core/version.hpp>
#include <opencv2/videoio.hpp>
#include <sys/stat.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

// The session, the frames and the inferences of a start that infers the
// cameras' sides: that the frames of a pair of cameras are read while the
// session is created and those of any other number in turn, whether the
// pair's two reads run at once, which frame a camera start selects, what is
// reported when one of them fails, and what a cancelled start leaves. The
// last case is the start the applications run, which creates the model's
// session itself. The recordings are Motion JPEG files OpenCV writes itself,
// so the test needs no ffmpeg and runs wherever the library builds.

namespace fs = std::filesystem;

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

void touch(const fs::path& path) {
  fs::create_directories(path.parent_path());
  std::ofstream(path).put('\0');
}

// A short recording of 25 frames a second, each frame one grey a step
// brighter than the one before, so that a frame says which one it is.
constexpr double kClipFps = 25.0;
constexpr int kFirstGrey = 40, kGreyStep = 40;

bool write_clip(const fs::path& path) {
  cv::VideoWriter writer(
      path.string(), cv::CAP_OPENCV_MJPEG, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), kClipFps, cv::Size(64, 48));
  if (!writer.isOpened())
    return false;
  for (int frame = 0; frame < 5; ++frame)
    writer.write(cv::Mat(48, 64, CV_8UC3, cv::Scalar::all(kFirstGrey + kGreyStep * frame)));
  writer.release();
  return fs::exists(path) && fs::file_size(path) > 0;
}

// Which of a clip's frames an image is.
int clip_frame(const cv::Mat& image) {
  return static_cast<int>(std::lround((cv::mean(image)[0] - kFirstGrey) / kGreyStep));
}

using hm::stitching::RinkOrientationInference;
using hm::stitching::RinkProfile;

// Runs `call` with stdout going to `capture`, which `call` may read while it
// runs: a timing record is in the file as soon as its step has ended.
template <class Call>
absl::Status with_stdout_in(const fs::path& capture, Call&& call) {
  std::cout.flush();
  std::fflush(stdout);
  const int original = ::dup(STDOUT_FILENO);
  const int file = ::open(capture.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
  if (original < 0 || file < 0 || ::dup2(file, STDOUT_FILENO) < 0)
    return absl::InternalError("Cannot capture stdout");
  ::close(file);
  const absl::Status status = call();
  std::cout.flush();
  std::fflush(stdout);
  ::dup2(original, STDOUT_FILENO);
  ::close(original);
  std::ifstream text(capture, std::ios::binary);
  std::cout << text.rdbuf() << std::flush;
  return status;
}

// How many of a start's timing records for `step` the capture holds.
int startup_records(const fs::path& capture, const std::string& step) {
  std::ifstream text(capture, std::ios::binary);
  std::string line;
  int count = 0;
  while (std::getline(text, line))
    count += line.rfind("HSTREAM_TIMING scope=startup step=" + step + " ms=", 0) == 0;
  return count;
}

// Cameras in camN directories, one for each entry. One that is not readable holds no video.
fs::path camera_game(const fs::path& root, const std::string& name, const fs::path& clip, std::vector<bool> readable) {
  const auto game = root / name;
  for (size_t camera = 1; camera <= readable.size(); ++camera) {
    const auto file = game / ("cam" + std::to_string(camera)) / "clip.avi";
    fs::create_directories(file.parent_path());
    if (readable[camera - 1])
      fs::copy_file(clip, file);
    else
      touch(file);
  }
  return game;
}

fs::path two_camera_game(const fs::path& root, const std::string& name, const fs::path& clip, bool first, bool second) {
  return camera_game(root, name, clip, {first, second});
}

bool roles_saved(const fs::path& game) {
  const auto config = game / "_hockeymon/config.yaml";
  if (!fs::exists(config))
    return false;
  const auto saved = YAML::LoadFile(config.string());
  return saved["game"] && saved["game"]["videos"];
}

// A camera whose recording is a named pipe. A read cannot open the pipe
// before somebody opens it for writing and cannot end while that end stays
// open, so whoever holds the writing end knows the read is under way.
struct PipeCamera {
  fs::path pipe;
  std::atomic<bool> stop{false};
  std::thread hanging_up;

  explicit PipeCamera(fs::path file) : pipe(std::move(file)) {
    fs::create_directories(pipe.parent_path());
    if (::mkfifo(pipe.c_str(), 0600) != 0)
      pipe.clear();
  }
  // The writing end once a read has the pipe open, or -1 if none came in time.
  int read_under_way(std::chrono::milliseconds wait) const {
    const auto deadline = std::chrono::steady_clock::now() + wait;
    for (;;) {
      const int end = ::open(pipe.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
      if (end >= 0 || std::chrono::steady_clock::now() > deadline)
        return end;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  // From here on every read of the pipe ends: its writing end is opened for
  // whoever comes and closed without a byte, which is no recording.
  void hang_up() {
    hanging_up = std::thread([this] {
      while (!stop) {
        const int end = ::open(pipe.c_str(), O_WRONLY | O_CLOEXEC);
        if (end >= 0)
          ::close(end);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    });
  }
  ~PipeCamera() {
    if (!hanging_up.joinable())
      return;
    stop = true;
    // A reading end lets the thread out of an open nobody else answers.
    const int reader = ::open(pipe.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    hanging_up.join();
    if (reader >= 0)
      ::close(reader);
  }
};

// What a session's inference finds: the rink at the right edge of the first
// frame it is shown and at the left edge of every later one, which makes the
// first camera Left and the second Right, and leaves no side for a third.
struct Session {
  // Dies with the inference: whoever still holds the session holds this.
  std::shared_ptr<int> alive = std::make_shared<int>(0);
  std::vector<std::thread::id> inferred_on;
  // Which of its clip's frames each inference was shown.
  std::vector<int> frames_shown;
  // Where set: how many frames the start had read when each inference began.
  std::function<int()> frames_read;
  std::vector<int> frames_read_before;
  absl::Status inference_fails;

  RinkOrientationInference inference() {
    return [this, held = alive](const cv::Mat& image) -> absl::StatusOr<RinkProfile> {
      inferred_on.push_back(std::this_thread::get_id());
      if (frames_read)
        frames_read_before.push_back(frames_read());
      if (image.empty())
        return absl::InternalError("Missing game-camera frame");
      frames_shown.push_back(clip_frame(image));
      if (!inference_fails.ok())
        return inference_fails;
      RinkProfile profile;
      profile.combined_mask = cv::Mat::zeros(40, 80, CV_8U);
      profile.combined_mask(cv::Rect(inferred_on.size() == 1 ? 70 : 0, 0, 10, 40)).setTo(255);
      return profile;
    };
  }
  bool released() const {
    return alive.use_count() == 1;
  }
};

// The session, the two frames and the inferences as one start runs them, and
// what it reports and saves when one of them fails or the start is cancelled.
bool test_session_and_frames_overlap(const fs::path& root) {
  using hm::stitching::configure_game_orientation;
  bool ok = true;
  const auto clip = root / "clip.avi";
  if (!expect(write_clip(clip), "OpenCV must write the Motion JPEG fixture"))
    return false;
  const auto capture = root / "stdout.txt";
  const auto caller = std::this_thread::get_id();

  {
    // The session is created while both frames are read on threads of their
    // own: its creation here ends only once it has seen both read.
    const auto game = two_camera_game(root, "overlap", clip, true, true);
    Session session;
    std::thread::id created_on;
    int created = 0;
    const auto status = with_stdout_in(capture, [&] {
      return configure_game_orientation(game.string(), [&]() -> absl::StatusOr<RinkOrientationInference> {
        ++created;
        created_on = std::this_thread::get_id();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (startup_records(capture, "roles-decode") < 2) {
          if (std::chrono::steady_clock::now() > deadline)
            return absl::DeadlineExceededError("The frames were not read while the session was being created");
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return session.inference();
      });
    });
    ok &= expect(status.ok(), "a session created while the frames are read must infer both roles");
    if (!status.ok())
      std::cerr << status << '\n';
    ok &= expect(created == 1 && created_on == caller, "the session is created once, on the calling thread");
    ok &= expect(
        session.inferred_on == std::vector<std::thread::id>{caller, caller},
        "the frames are inferred one after the other on the calling thread");
    ok &= expect(session.released(), "the session is released when the roles are saved");
    ok &= expect(startup_records(capture, "roles-infer") == 2, "each inference is timed once");
    ok &= expect(
        session.frames_shown == std::vector<int>{0, 0}, "a camera without a start is inferred from its first frame");
    if (roles_saved(game)) {
      const auto saved = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
      ok &= expect(
          saved["game"]["videos"]["left"][0].as<std::string>() == "cam1/clip.avi" &&
              saved["game"]["videos"]["right"][0].as<std::string>() == "cam2/clip.avi",
          "the roles inferred in camera order are the ones saved");
    } else {
      ok &= expect(false, "the inferred roles must be saved");
    }
  }

  {
    // Calibration owns publication of orientation and offsets together. Once
    // both roles are known, cancellation must still leave the game untouched.
    const auto game = two_camera_game(root, "staged", clip, true, true);
    for (const bool cancel_after_inference : {false, true}) {
      Session session;
      YAML::Node staged;
      const auto status = configure_game_orientation(
          game.string(),
          [&]() -> absl::StatusOr<RinkOrientationInference> { return session.inference(); },
          "pending",
          [&] { return cancel_after_inference && session.inferred_on.size() == 2; },
          {},
          {},
          nullptr,
          true,
          &staged);
      ok &= expect(!roles_saved(game), "staged camera orientation wrote a partial game config");
      if (cancel_after_inference)
        ok &= expect(absl::IsCancelled(status) && !staged["game"], "cancelled orientation staged a camera pair");
      else
        ok &= expect(
            status.ok() && staged["game"]["videos"]["left"][0].as<std::string>() == "cam1/clip.avi" &&
                staged["game"]["videos"]["right"][0].as<std::string>() == "cam2/clip.avi",
            "staged camera orientation did not return the ordered pair");
    }
  }

  {
    // The pair's two reads run at once where OpenCV can be told the decoder's
    // thread count, which is from 4.7 (cv::CAP_PROP_N_THREADS). With an older
    // one the second camera's read does not begin while the first's is under
    // way. The cameras here are named pipes, and the session's creation holds
    // the first one's read open while it looks for the second's.
    const auto game = root / "pipes";
    PipeCamera first(game / "cam1/GX010001.MP4"), second(game / "cam2/GX010001.MP4");
    ok &= expect(!first.pipe.empty() && !second.pipe.empty(), "the named pipes must be created");
    const bool in_turn = CV_VERSION_MAJOR < 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR < 7);
    int first_under_way = -1, second_beside_it = -1;
    Session session;
    const auto status = configure_game_orientation(game.string(), [&]() -> absl::StatusOr<RinkOrientationInference> {
      first_under_way = first.read_under_way(std::chrono::seconds(30));
      second_beside_it = second.read_under_way(in_turn ? std::chrono::milliseconds(200) : std::chrono::seconds(30));
      first.hang_up();
      second.hang_up();
      for (const int end : {first_under_way, second_beside_it})
        if (end >= 0)
          ::close(end);
      return session.inference();
    });
    ok &= expect(first_under_way >= 0, "the first camera's read is under way while the session is created");
    if (in_turn)
      ok &= expect(
          second_beside_it < 0, "where the pair is read in turn the second read does not begin beside the first");
    else
      ok &= expect(second_beside_it >= 0, "the pair's two reads are under way at once");
    const bool no_recording = absl::IsNotFound(status) &&
        std::string(status.message()).find("cam1/GX010001.MP4") != std::string::npos && session.inferred_on.empty() &&
        !roles_saved(game) && session.released();
    ok &= expect(no_recording, "a pipe that yields no recording is reported for the first camera");
    if (!no_recording)
      std::cerr << status << '\n';
  }

  // What is reported is what creating the session and then reading and
  // inferring one camera after the other meets first, whichever thread failed
  // first, and a start that fails saves nothing.
  struct Failure {
    const char* name;
    bool first_readable, second_readable;
    absl::Status session_fails, inference_fails;
    absl::StatusCode code;
    const char* message;
    size_t inferences;
  };
  const Failure failures[] = {
      {"no-session-no-frame",
       false,
       false,
       absl::UnavailableError("no rink model"),
       absl::OkStatus(),
       absl::StatusCode::kUnavailable,
       "no rink model",
       0},
      {"first-frame", false, true, absl::OkStatus(), absl::OkStatus(), absl::StatusCode::kNotFound, "cam1/clip.avi", 0},
      {"second-frame",
       true,
       false,
       absl::OkStatus(),
       absl::OkStatus(),
       absl::StatusCode::kNotFound,
       "cam2/clip.avi",
       1},
      {"first-inference-second-frame",
       true,
       false,
       absl::OkStatus(),
       absl::DataLossError("no rink in the frame"),
       absl::StatusCode::kDataLoss,
       "Rink inference failed for camera cam1: no rink in the frame",
       1},
  };
  for (const auto& failure : failures) {
    const auto game = two_camera_game(root, failure.name, clip, failure.first_readable, failure.second_readable);
    Session session;
    session.inference_fails = failure.inference_fails;
    const auto status = configure_game_orientation(game.string(), [&]() -> absl::StatusOr<RinkOrientationInference> {
      if (!failure.session_fails.ok())
        return failure.session_fails;
      return session.inference();
    });
    const bool as_in_turn = status.code() == failure.code &&
        std::string(status.message()).find(failure.message) != std::string::npos &&
        session.inferred_on.size() == failure.inferences && !roles_saved(game) && session.released();
    ok &= expect(as_in_turn, failure.name);
    if (!as_in_turn)
      std::cerr << status << " after " << session.inferred_on.size() << " inferences\n";
  }
  {
    // Each camera's frame is the one at its source start: the fourth frame
    // of the first camera here and the second of the other.
    const auto game = two_camera_game(root, "source-starts", clip, true, true);
    Session session;
    const auto status = configure_game_orientation(
        game.string(),
        [&]() -> absl::StatusOr<RinkOrientationInference> { return session.inference(); },
        {},
        {},
        {{"cam1/clip.avi", 3 / kClipFps}, {"cam2/clip.avi", 1 / kClipFps}});
    ok &= expect(status.ok() && roles_saved(game), "cameras with source starts are given their sides");
    if (!status.ok())
      std::cerr << status << '\n';
    const bool at_the_starts = session.frames_shown == std::vector<int>{3, 1};
    ok &= expect(at_the_starts, "a camera is inferred from the frame at its source start");
    if (!at_the_starts)
      for (const int frame : session.frames_shown)
        std::cerr << "inferred from frame " << frame << '\n';
  }
  {
    // A start that names no camera's first chapter ends the function before
    // any frame is read, and after a session that failed, as it did when the
    // session was created before the starts were looked at.
    const auto game = two_camera_game(root, "stray-start", clip, true, true);
    const hm::stitching::CameraSourceStarts stray{{"cam1/other.avi", 3 / kClipFps}};
    Session session;
    const auto status = with_stdout_in(capture, [&] {
      return configure_game_orientation(
          game.string(),
          [&]() -> absl::StatusOr<RinkOrientationInference> { return session.inference(); },
          {},
          {},
          stray);
    });
    ok &= expect(
        absl::IsInvalidArgument(status) && std::string(status.message()).find("cam1/other.avi") != std::string::npos,
        "a start that names no camera's first chapter is refused");
    ok &= expect(
        session.inferred_on.empty() && startup_records(capture, "roles-decode") == 0 && !roles_saved(game) &&
            session.released(),
        "a refused start map reads no frame, infers nothing and saves nothing");
    const auto without_session = configure_game_orientation(
        game.string(),
        []() -> absl::StatusOr<RinkOrientationInference> { return absl::UnavailableError("no rink model"); },
        {},
        {},
        stray);
    ok &= expect(absl::IsUnavailable(without_session), "a session that failed is reported before a refused start map");
  }
  {
    // One camera has no other to be Left or Right of. Its frame is read at
    // its turn, after the session: only a pair is read ahead.
    const auto game = root / "one-camera";
    fs::create_directories(game / "cam1");
    fs::copy_file(clip, game / "cam1/clip.avi");
    Session session;
    int read_ahead = -1;
    const auto status = with_stdout_in(capture, [&] {
      return configure_game_orientation(game.string(), [&]() -> absl::StatusOr<RinkOrientationInference> {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        read_ahead = startup_records(capture, "roles-decode");
        return session.inference();
      });
    });
    ok &= expect(
        absl::IsFailedPrecondition(status) && session.inferred_on.size() == 1 && !roles_saved(game) &&
            session.released(),
        "one camera alone is inferred and cannot be given a side");
    ok &= expect(
        read_ahead == 0 && startup_records(capture, "roles-decode") == 1,
        "one camera's frame is read once, after the session");
  }
  {
    // More cameras than two cannot be given sides: the third inference ends
    // the function. Each frame is read at its camera's turn, one at a time,
    // and the fourth camera's is never read.
    const auto game = camera_game(root, "four-cameras", clip, {true, true, true, true});
    Session session;
    session.frames_read = [&] { return startup_records(capture, "roles-decode"); };
    int read_ahead = -1;
    const auto status = with_stdout_in(capture, [&] {
      return configure_game_orientation(game.string(), [&]() -> absl::StatusOr<RinkOrientationInference> {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        read_ahead = startup_records(capture, "roles-decode");
        return session.inference();
      });
    });
    ok &= expect(
        absl::IsFailedPrecondition(status) && status.message() == "Multiple cameras classified as right" &&
            !roles_saved(game) && session.released(),
        "a third camera is refused when its side is taken");
    if (!absl::IsFailedPrecondition(status))
      std::cerr << status << '\n';
    ok &= expect(read_ahead == 0, "no frame of more than two cameras is read ahead of the session");
    ok &= expect(
        session.frames_read_before == std::vector<int>{1, 2, 3},
        "each of more than two cameras is read at its turn, just before it is inferred");
    ok &= expect(
        startup_records(capture, "roles-decode") == 3, "no frame is read after the inference that ends the function");
  }
  {
    // A game that cannot be searched yields to a session that failed, as it
    // did when the session was created first.
    const auto missing = (root / "no-such-game").string();
    Session session;
    const auto without_session = configure_game_orientation(
        missing, []() -> absl::StatusOr<RinkOrientationInference> { return absl::UnavailableError("no rink model"); });
    const auto with_session = configure_game_orientation(
        missing, [&]() -> absl::StatusOr<RinkOrientationInference> { return session.inference(); });
    ok &= expect(
        absl::IsUnavailable(without_session) && absl::IsInvalidArgument(with_session) && session.released(),
        "a session that failed is reported before a game that cannot be searched");
  }
  {
    // Recordings that name their side need no inference, and are still not
    // saved by a start whose session failed.
    const auto game = root / "named";
    touch(game / "left-1.mp4");
    touch(game / "right-1.mp4");
    Session session;
    const auto failed = configure_game_orientation(game.string(), []() -> absl::StatusOr<RinkOrientationInference> {
      return absl::UnavailableError("no rink model");
    });
    ok &= expect(absl::IsUnavailable(failed) && !roles_saved(game), "named sides are not saved without the session");
    const auto named = configure_game_orientation(
        game.string(), [&]() -> absl::StatusOr<RinkOrientationInference> { return session.inference(); });
    ok &= expect(
        named.ok() && roles_saved(game) && session.inferred_on.empty() && session.released(),
        "named sides are saved without an inference");
  }

  {
    // Cancelled before the first camera's turn. The session being created
    // and the frames being read are waited for, and nothing is saved.
    const auto game = two_camera_game(root, "cancelled", clip, true, true);
    Session session;
    bool session_created = false;
    const auto status = with_stdout_in(capture, [&] {
      return configure_game_orientation(
          game.string(),
          [&]() -> absl::StatusOr<RinkOrientationInference> {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            session_created = true;
            return session.inference();
          },
          {},
          [] { return true; });
    });
    ok &= expect(
        absl::IsCancelled(status) && status.message() == "Camera orientation cancelled", "a cancelled start says so");
    ok &= expect(
        session_created && startup_records(capture, "roles-decode") == 2,
        "a cancelled start returns once the session is created and both frames are read");
    ok &= expect(
        session.inferred_on.empty() && !roles_saved(game) && session.released(),
        "a cancelled start infers nothing, saves nothing and keeps no session");
  }
  {
    // Cancelled between the cameras: the second is not inferred.
    const auto game = two_camera_game(root, "cancelled-between", clip, true, true);
    Session session;
    int asked = 0;
    const auto status = configure_game_orientation(
        game.string(),
        [&]() -> absl::StatusOr<RinkOrientationInference> { return session.inference(); },
        {},
        [&] { return ++asked > 1; });
    ok &= expect(
        absl::IsCancelled(status) && session.inferred_on.size() == 1 && !roles_saved(game) && session.released(),
        "a start cancelled after the first camera stops before the second");
  }
  {
    // A session that failed is reported to a start that was also cancelled.
    const auto game = two_camera_game(root, "cancelled-no-session", clip, true, true);
    const auto status = configure_game_orientation(
        game.string(),
        []() -> absl::StatusOr<RinkOrientationInference> { return absl::UnavailableError("no rink model"); },
        {},
        [] { return true; });
    ok &= expect(absl::IsUnavailable(status), "a session that failed is reported before the cancellation");
  }
  {
    // The start the applications run creates the rink model's session
    // itself, inside the call that reads the frames. Here the model is a file
    // that is none, so the session fails without a GPU or the model. Both
    // frames were begun before it was tried and are read when the start
    // returns; a start that created its session first and returned at its
    // failure, as it did before the frames were read beside it, reads none.
    // Nothing is saved.
    const auto game = two_camera_game(root, "no-model", clip, true, true);
    const auto no_model = root / "no-model.onnx";
    std::ofstream(no_model) << "not a model";
    ::setenv("HM_RINK_ONNX_MODEL", no_model.c_str(), 1);
    const auto status =
        with_stdout_in(capture, [&] { return hm::stitching::configure_orientation(game.string(), {}, {}, {}, {}); });
    ::unsetenv("HM_RINK_ONNX_MODEL");
    const bool session_failed = absl::IsInternal(status) &&
        std::string(status.message()).find("Failed to load ONNX model") != std::string::npos;
    ok &= expect(session_failed, "a file that is no model fails the session of the applications' start");
    if (!session_failed)
      std::cerr << status << '\n';
    ok &= expect(
        startup_records(capture, "roles-decode") == 2,
        "the applications' start begins both frames before it creates its session");
    ok &= expect(!roles_saved(game), "a start whose session cannot be created saves no roles");
  }
  return ok;
}

} // namespace

int main() {
  const char* scratch = std::getenv("TEST_TMPDIR");
  std::string pattern = (fs::path(scratch ? scratch : "/tmp") / "hstream-orientation-overlap-XXXXXX").string();
  if (!expect(::mkdtemp(pattern.data()) != nullptr, "temporary directory must be created"))
    return 1;
  const fs::path root(pattern);
  const bool ok = test_session_and_frames_overlap(root);
  std::error_code error;
  fs::remove_all(root, error);
  return ok ? 0 : 1;
}
