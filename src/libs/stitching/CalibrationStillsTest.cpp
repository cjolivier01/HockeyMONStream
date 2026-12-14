// How calibration gets its camera stills to the matcher and to Hugin: from
// memory when the producer supplies readers, through the writers and the files
// otherwise, and with every still on disk when a plan or an inspection keeps
// them. Hugin's tools are replaced by scripts that record what each solve
// attempt was given, so no GPU, model or Hugin installation is involved. Where
// perl is installed, some games get source chapters with camera metadata, and
// each still's EXIF is checked at the time Hugin reads it: chapters ExifTool
// has to read, and GoPro chapters, whose frames are read without it.
//
// A solve from memory writes the stills of the pair an attempt is given while
// the attempt runs. Its tools are handed stand-ins, the attempt waits for the
// stills where something opens one, and a second set of scripts carries such a
// solve to publication: what a dialog, nona and publication find is checked
// there, and that a solve whose caller names a renderer renders with that one.
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/FeatureMatcher.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/TestCameraChapter.h"
#include "hstream/src/libs/stitching/TestGoproChapter.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <yaml-cpp/yaml.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <new>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace hm::stitching;

namespace {

void require(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
void check(const absl::Status& status) {
  require(status.ok(), status.ToString());
}
template <class T>
T take(absl::StatusOr<T> value) {
  check(value.status());
  return std::move(*value);
}

std::string read_file(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void write_file(const fs::path& path, const std::string& contents) {
  std::ofstream(path, std::ios::binary) << contents;
}

bool same_pixels(const cv::Mat& a, const cv::Mat& b) {
  return a.type() == b.type() && a.size() == b.size() && cv::norm(a, b, cv::NORM_INF) == 0;
}

// Two cameras on one wide scene: the right half of the left camera's frame is
// the left half of the right camera's. More markers give more control points.
using Pair = std::array<cv::Mat, 2>;
Pair make_pair(unsigned seed, int markers, int type) {
  cv::Mat scene(540, 1440, CV_8UC3, cv::Scalar::all(12));
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int> x(30, scene.cols - 40), y(30, scene.rows - 40), color(40, 255);
  for (int marker = 0; marker < markers; ++marker) {
    const cv::Point center(x(rng), y(rng));
    const cv::Scalar value(color(rng), color(rng), color(rng));
    cv::circle(scene, center, 3 + marker % 7, value, cv::FILLED);
    cv::line(scene, center - cv::Point(8, 0), center + cv::Point(8, 0), cv::Scalar::all(255), 1);
  }
  Pair pair{scene(cv::Rect(0, 0, 960, 540)).clone(), scene(cv::Rect(480, 0, 960, 540)).clone()};
  for (cv::Mat& image : pair) {
    if (type == CV_16UC3 || type == CV_16UC4)
      image.convertTo(image, CV_16U, 257.0);
    if (type == CV_8UC4 || type == CV_16UC4)
      cv::cvtColor(image, image, cv::COLOR_BGR2BGRA);
  }
  return pair;
}

// The pairs differ in richness so that the best one is not the first. Five
// pairs are more than calibration holds in memory at once.
std::vector<Pair> make_pairs(int type, size_t count) {
  const int markers[] = {260, 420, 900, 600, 340};
  std::vector<Pair> pairs;
  for (size_t index = 0; index < count; ++index)
    pairs.push_back(make_pair(11 + index, markers[index], type));
  return pairs;
}
const std::set<size_t> kEveryPair{0, 1, 2, 3, 4};

struct Calls {
  // A reader uses the GPU context of the thread that asked for calibration: it
  // is called there, by the thread that made this, and one call at a time.
  const std::thread::id caller = std::this_thread::get_id();
  std::atomic<int> reads_off_the_calling_thread{0};
  std::atomic<int> reading{0};
  std::atomic<int> reads_at_once{0};
  std::array<std::array<std::atomic<int>, 2>, 5> reads{};
  std::array<std::array<std::atomic<int>, 2>, 5> writes{};
  int total_reads() const {
    int total = 0;
    for (const auto& pair : reads)
      total += pair[0] + pair[1];
    return total;
  }
  int total_writes() const {
    int total = 0;
    for (const auto& pair : writes)
      total += pair[0] + pair[1];
    return total;
  }

  // The frame a reader returns. A header of each stays here, so that a read
  // can count the frames calibration has not let go of: the ones something
  // other than this list still refers to.
  cv::Mat hand_out(const cv::Mat& image) {
    cv::Mat frame = image.clone();
    std::lock_guard<std::mutex> lock(mutex);
    handed_out.erase(
        std::remove_if(
            handed_out.begin(),
            handed_out.end(),
            [](const cv::Mat& held) { return CV_XADD(&held.u->refcount, 0) == 1; }),
        handed_out.end());
    handed_out.push_back(frame);
    most_frames_held = std::max(most_frames_held, handed_out.size());
    return frame;
  }
  std::mutex mutex;
  std::vector<cv::Mat> handed_out;
  size_t most_frames_held = 0;
};

// Where in its chapter each frame was taken. Every still has its own time, so
// its EXIF says which frame it is.
double frame_seconds(size_t index, size_t camera) {
  return 1.0 + index + (camera == 0 ? 0.125 : 0.25);
}

// readers, writers: which pairs get them. Each counts its calls.
std::vector<CalibrationFrameInput> make_inputs(
    const std::vector<Pair>& pairs,
    Calls& calls,
    const std::set<size_t>& readers,
    const std::array<fs::path, 2>& videos = {},
    const std::set<size_t>& writers = kEveryPair) {
  std::vector<CalibrationFrameInput> inputs;
  for (size_t index = 0; index < pairs.size(); ++index) {
    CalibrationFrameInput input;
    for (size_t camera = 0; camera < 2; ++camera) {
      const cv::Mat image = pairs[index][camera];
      if (writers.count(index))
        (camera == 0 ? input.left : input.right) = [&calls, index, camera, image](const fs::path& path) {
          ++calls.writes[index][camera];
          return cv::imwrite(path.string(), image) ? absl::OkStatus() : absl::InternalError("PNG writer failed");
        };
      if (readers.count(index))
        (camera == 0 ? input.left_reader : input.right_reader) = [&calls, index, camera, image] {
          ++calls.reads[index][camera];
          if (std::this_thread::get_id() != calls.caller)
            ++calls.reads_off_the_calling_thread;
          if (++calls.reading > 1)
            ++calls.reads_at_once;
          absl::StatusOr<cv::Mat> frame(calls.hand_out(image));
          --calls.reading;
          return frame;
        };
      (camera == 0 ? input.left_source : input.right_source) =
          CalibrationFrameSource{videos[camera], frame_seconds(index, camera)};
    }
    inputs.push_back(std::move(input));
  }
  return inputs;
}

void require_readers_on_the_calling_thread(const Calls& calls) {
  require(
      calls.reads_off_the_calling_thread == 0 && calls.reads_at_once == 0,
      "Readers must be called on the thread that called configure_stitching, one at a time");
}

// The eXIf chunk of a PNG and the file without it. Both are empty for bytes
// that are not a PNG; the chunk alone is empty for a PNG without one.
struct PngExif {
  std::string exif;
  std::string rest;
};
PngExif split_exif(const std::string& png) {
  PngExif parts;
  size_t offset = 8;
  if (png.size() < offset)
    return parts;
  parts.rest = png.substr(0, offset);
  while (offset + 12 <= png.size()) {
    size_t length = 0;
    for (size_t i = 0; i < 4; ++i)
      length = (length << 8) | static_cast<unsigned char>(png[offset + i]);
    if (length > png.size() - offset - 12)
      return {};
    if (png.compare(offset + 4, 4, "eXIf") == 0)
      parts.exif = png.substr(offset + 8, length);
    else
      parts.rest += png.substr(offset, length + 12);
    offset += length + 12;
  }
  return parts;
}

// The part of a PNG ahead of its image data: the signature, the header and, in
// a tagged still, the eXIf chunk. Empty for bytes that are no PNG with image data.
std::string png_head(const std::string& png) {
  for (size_t offset = 8; offset + 12 <= png.size();) {
    if (png.compare(offset + 4, 4, "IDAT") == 0)
      return png.substr(0, offset);
    size_t length = 0;
    for (size_t i = 0; i < 4; ++i)
      length = (length << 8) | static_cast<unsigned char>(png[offset + i]);
    if (length > png.size() - offset - 12)
      break;
    offset += length + 12;
  }
  return {};
}

// A stand-in: a still's head, an image of no bytes and the end of the file.
bool is_stand_in(const std::string& png) {
  const std::string head = png_head(png);
  static const std::string empty_image("\0\0\0\x08IDAT\x78\x9c\x03\0\0\0\0\x01", 16);
  return !head.empty() && png.size() == head.size() + 20 + 12 && png.compare(head.size(), 16, empty_image) == 0 &&
      png.compare(png.size() - 8, 4, "IEND") == 0;
}

// Whether two files that solve attempts were handed are one still. An attempt
// that begins while its stills are being written is handed their stand-ins,
// and a stand-in is its still when it is the still's head, EXIF included.
bool same_still(const std::string& first, const std::string& second) {
  if (is_stand_in(first) != is_stand_in(second))
    return !png_head(first).empty() && png_head(first) == png_head(second);
  return first == second;
}
// The same apart from their EXIF: the pixels of two stills, the header where one is a stand-in.
bool same_still_apart_from_exif(const std::string& first, const std::string& second) {
  return same_still(split_exif(first).rest, split_exif(second).rest);
}

// Whether a still's EXIF names the camera of its chapter and the capture time
// of the frame taken these seconds into it. The chapter ExifTool reads starts
// at 12:00:00, the GoPro chapter at 03:04:05.
bool tagged_as(const std::string& png, double seconds, bool gopro = false) {
  const std::string exif = split_exif(png).exif;
  const int whole = static_cast<int>(seconds);
  char capture_time[32], fraction[16];
  std::snprintf(
      capture_time,
      sizeof(capture_time),
      gopro ? "2026:01:02 03:04:%02d" : "2026:09:04 12:00:%02d",
      whole + (gopro ? 5 : 0));
  std::snprintf(fraction, sizeof(fraction), "%06d", static_cast<int>((seconds - whole) * 1000000));
  return exif.find(capture_time) != std::string::npos && exif.find(fraction) != std::string::npos &&
      exif.find(gopro ? "GoPro" : "Insta360") != std::string::npos;
}

// Calibration's timing records go to stdout. This takes what one call prints.
class CapturedStdout {
 public:
  explicit CapturedStdout(fs::path file) : file_(std::move(file)) {
    std::cout.flush();
    std::fflush(stdout);
    saved_ = ::dup(STDOUT_FILENO);
    const int capture = ::open(file_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (saved_ < 0 || capture < 0 || ::dup2(capture, STDOUT_FILENO) < 0)
      throw std::runtime_error("Cannot capture stdout");
    ::close(capture);
  }
  ~CapturedStdout() {
    restore();
  }
  std::string take() {
    restore();
    const std::string output = read_file(file_);
    std::cout << output << std::flush;
    return output;
  }

 private:
  void restore() {
    if (saved_ < 0)
      return;
    std::cout.flush();
    std::fflush(stdout);
    ::dup2(saved_, STDOUT_FILENO);
    ::close(saved_);
    saved_ = -1;
  }
  fs::path file_;
  int saved_ = -1;
};

size_t count_records(const std::string& output, const std::string& step) {
  size_t count = 0;
  for (size_t at = output.find(step); at != std::string::npos; at = output.find(step, at + step.size()))
    ++count;
  return count;
}

// Puts a script in perl's place, for as long as this lives, that stands in for
// ExifTool reading a chapter's metadata and never finishes. Each process
// leaves a file once it can be stopped. Told to stop, it waits a moment and
// then leaves another that says whether the scratch directory of the game's
// calibration is still there.
class StalledExifTool {
 public:
  StalledExifTool(const fs::path& directory, const fs::path& game) : log_(directory / "log") {
    fs::create_directories(log_);
    write_file(
        directory / "perl",
        "#!/bin/sh\n"
        "trap '\n"
        "  sleep 0.05\n"
        "  scratch=gone\n"
        "  for directory in \"$HM_TEST_EXIFTOOL_STATE\"/hstream-calibration-input-*; do\n"
        "    [ -d \"$directory\" ] && scratch=present\n"
        "  done\n"
        "  echo $scratch > \"$HM_TEST_EXIFTOOL_LOG/$$.stopped\"\n"
        "  exit 1' TERM\n"
        ": > \"$HM_TEST_EXIFTOOL_LOG/$$.started\"\n"
        "sleep 60 &\n"
        "wait $!\n");
    ::chmod((directory / "perl").c_str(), 0700);
    const char* path = std::getenv("PATH");
    path_ = path ? path : "";
    ::setenv("HM_TEST_EXIFTOOL_LOG", log_.c_str(), 1);
    ::setenv("HM_TEST_EXIFTOOL_STATE", (game / "_hockeymon").c_str(), 1);
    ::setenv("PATH", (directory.string() + ":" + path_).c_str(), 1);
  }
  ~StalledExifTool() {
    ::setenv("PATH", path_.c_str(), 1);
  }

  // Waits until `count` processes can be stopped. False after half a minute.
  bool wait_for(size_t count) const {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (started() < count) {
      if (std::chrono::steady_clock::now() > deadline)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
  }
  size_t started() const {
    return files(".started").size();
  }
  // What each stopped process found: "present" or "gone".
  std::vector<std::string> stopped() const {
    std::vector<std::string> found;
    for (const auto& file : files(".stopped")) {
      std::istringstream text(read_file(file));
      std::string state;
      text >> state;
      found.push_back(state);
    }
    return found;
  }

 private:
  std::vector<fs::path> files(const std::string& extension) const {
    std::vector<fs::path> found;
    for (const auto& entry : fs::directory_iterator(log_))
      if (entry.path().extension() == extension)
        found.push_back(entry.path());
    return found;
  }
  fs::path log_;
  std::string path_;
};

// What one solve attempt was given: its two stills, its project with the
// control points, and the stills present in calibration's scratch directory.
struct Attempt {
  std::string left_bytes;
  std::string right_bytes;
  cv::Mat left;
  cv::Mat right;
  std::string project;
  std::set<std::string> scratch;
};

// The test's pto_gen: a project with the marker that control points are
// inserted after, written where -o says. `before` runs ahead of it, with the
// two images in the working directory, and `after` once "$output" is written.
std::string pto_gen_script(const std::string& before = {}, const std::string& after = {}) {
  return "while [ \"$#\" -gt 0 ]; do case \"$1\" in -o) shift; output=$1 ;; esac; shift; done\n" + before +
      "cat > \"$output\" <<'PTO'\np f19 w960 h540 v180\ni w960 h540 f0 v100 n\"left.png\"\n"
      "i w960 h540 f0 v100 n\"right.png\"\n# control points\nPTO\n" +
      after;
}

// What a test game is given beside the shipped configuration with AKAZE.
struct Game {
  // Source chapters with camera metadata, so that its stills are tagged. Each
  // tagged still costs an ExifTool run, so only some games have them.
  bool camera_metadata = false;
  // A geometric filter on the matches. AKAZE pairs are then matched one at a
  // time on the calling thread, as a model's pairs are.
  bool filter_matches = false;
  // The chapters are a GoPro's: the frames' metadata is read from the chapter
  // itself. The other chapter is one ExifTool has to read.
  bool gopro = false;
};
const Game kTagged{true, false};
const Game kFiltered{false, true};
const Game kGopro{true, false, true};

struct Fixture {
  fs::path root;
  fs::path log;
  // A source chapter with camera metadata, the size of the test's frames.
  // Empty where perl, which runs ExifTool, is missing: every game then gets
  // chapters that are no recordings, the stills stay untagged and no EXIF is
  // checked. The test says so when it ends.
  fs::path camera_chapter;
  // A GoPro's chapter, under the same condition.
  fs::path gopro_chapter;
  explicit Fixture(const fs::path& directory) : root(directory), log(directory / "attempts") {
    fs::create_directories(log);
    if (hm::findExecutable("perl", {"PATH"}) && test::write_camera_chapter(root / "camera-chapter.mp4", 960, 540) &&
        test::gopro::write_chapter(root / "gopro-chapter.mp4")) {
      camera_chapter = root / "camera-chapter.mp4";
      gopro_chapter = root / "gopro-chapter.mp4";
    }
    write_file(root / "pto-gen", "#!/bin/sh\n" + pto_gen_script());
    // autooptimiser: record the attempt, then report an alignment the caller
    // rejects, so that every candidate is tried in turn.
    write_file(
        root / "optimizer",
        "#!/bin/sh\nn=$(ls \"$HM_TEST_STILLS_LOG\" | grep -c 'pto$')\n"
        "cp hm_project.pto \"$HM_TEST_STILLS_LOG/$n.pto\"\ncp left.png \"$HM_TEST_STILLS_LOG/$n-left.png\"\n"
        "cp right.png \"$HM_TEST_STILLS_LOG/$n-right.png\"\n"
        "ls ../hstream-calibration-input-*/ > \"$HM_TEST_STILLS_LOG/$n.scratch\" 2>/dev/null\n"
        "echo 'after 1 iteration(s): 9999.0 units'\n");
    ::chmod((root / "pto-gen").c_str(), 0700);
    ::chmod((root / "optimizer").c_str(), 0700);
    ::setenv("HM_PTO_GEN", (root / "pto-gen").c_str(), 1);
    ::setenv("HM_AUTOOPTIMISER", (root / "optimizer").c_str(), 1);
    ::setenv("HM_TEST_STILLS_LOG", log.c_str(), 1);
  }

  std::vector<Attempt> take_attempts() {
    std::vector<Attempt> attempts;
    for (size_t n = 0; fs::exists(log / (std::to_string(n) + ".pto")); ++n) {
      const std::string name = std::to_string(n);
      Attempt attempt;
      attempt.left_bytes = read_file(log / (name + "-left.png"));
      attempt.right_bytes = read_file(log / (name + "-right.png"));
      // A stand-in holds no picture, and the decoder would say so once for each.
      if (!is_stand_in(attempt.left_bytes))
        attempt.left = cv::imread((log / (name + "-left.png")).string(), cv::IMREAD_UNCHANGED);
      if (!is_stand_in(attempt.right_bytes))
        attempt.right = cv::imread((log / (name + "-right.png")).string(), cv::IMREAD_UNCHANGED);
      attempt.project = read_file(log / (name + ".pto"));
      std::istringstream listing(read_file(log / (name + ".scratch")));
      for (std::string still; listing >> still;)
        attempt.scratch.insert(still);
      attempts.push_back(std::move(attempt));
    }
    fs::remove_all(log);
    fs::create_directories(log);
    return attempts;
  }

  // Whether the stills of such a game are tagged.
  bool tags(const Game& options) const {
    return options.camera_metadata && !camera_chapter.empty();
  }

  // A game with a source chapter for each camera.
  fs::path make_game(const std::string& name, const Game& options = {}, YAML::Node* config_out = nullptr) {
    const fs::path game = root / name;
    fs::create_directories(game / "_hockeymon");
    auto config = YAML::Clone(take(hm::baseline_config::load()).values);
    config["stitching"]["control_point_matcher"] = "akaze-hamming";
    config["stitching"]["mapping_backend"] = "nona";
    config["stitching"]["run_autooptimizer"] = true;
    config["stitching"]["control_point_filtering"]["homography_consistency"] = options.filter_matches;
    for (const char* role : {"left", "right"}) {
      if (tags(options))
        fs::copy_file(options.gopro ? gopro_chapter : camera_chapter, game / (std::string(role) + ".mp4"));
      else
        write_file(game / (std::string(role) + ".mp4"), "source identity fixture");
      config["game"]["videos"][role].push_back(std::string(role) + ".mp4");
      config["game"]["stitching"]["frame_offsets"][role] = 0.0;
    }
    if (config_out)
      *config_out = config;
    else
      write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
    return game;
  }
};

// Environment variables set for as long as this lives.
class ScopedEnvironment {
 public:
  ScopedEnvironment() = default;
  ScopedEnvironment(std::initializer_list<std::pair<std::string, std::string>> values) {
    for (const auto& [variable, value] : values)
      Set(variable, value);
  }
  ScopedEnvironment(const ScopedEnvironment&) = delete;
  ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;
  ~ScopedEnvironment() {
    for (auto entry = previous_.rbegin(); entry != previous_.rend(); ++entry) {
      if (entry->second)
        ::setenv(entry->first.c_str(), entry->second->c_str(), 1);
      else
        ::unsetenv(entry->first.c_str());
    }
  }
  void Set(const std::string& variable, const std::string& value) {
    Keep(variable);
    ::setenv(variable.c_str(), value.c_str(), 1);
  }
  void Unset(const std::string& variable) {
    Keep(variable);
    ::unsetenv(variable.c_str());
  }

 private:
  void Keep(const std::string& variable) {
    const char* previous = std::getenv(variable.c_str());
    previous_.emplace_back(variable, previous ? std::optional<std::string>(previous) : std::nullopt);
  }
  std::vector<std::pair<std::string, std::optional<std::string>>> previous_;
};

// An optimizer that accepts the alignment: the project as it is, on the canvas of the test's scene.
constexpr char kAcceptingOptimizer[] =
    "awk '/^p / { sub(/w[0-9]+/, \"w1440\"); sub(/h[0-9]+/, \"h540\") } { print }' hm_project.pto > "
    "autooptimiser_out.pto\necho 'after 1 iteration(s): 1.0 units'\n";

// Tools that carry a solve to publication, for as long as this lives: an
// optimizer that accepts the alignment, a pano_modify that sets the projection
// it is asked for and leaves the project as it is when asked for anything
// else, and a pano_trafo that is the geometry of the test's two
// cameras on their scene, the right camera 480 columns right of the left one.
// The solve then renders in process and publishes. `scripts` replaces a tool
// or adds one, by the variable that names it; each finds a directory for its
// notes in HM_TEST_TOOLS_LOG.
class PublishingTools {
 public:
  explicit PublishingTools(const fs::path& directory, std::map<std::string, std::string> scripts = {})
      : log(directory / "log") {
    fs::create_directories(log);
    scripts.emplace("HM_AUTOOPTIMISER", kAcceptingOptimizer);
    scripts.emplace(
        "HM_PANO_MODIFY",
        "projection=\nwhile [ \"$#\" -gt 0 ]; do case \"$1\" in\n"
        "  --output=*) output=${1#--output=} ;;\n"
        "  -o) shift; output=$1 ;;\n"
        "  --projection=*) projection=${1#--projection=} ;;\n"
        "  --projection-parameter=*) parameters=${1#--projection-parameter=} ;;\n"
        "  -*) ;;\n"
        "  *) input=$1 ;;\n"
        "esac; shift; done\n"
        "if [ -z \"$projection\" ]; then cp \"$input\" \"$output\"; exit 0; fi\n"
        "awk -v projection=\"$projection\" -v parameters=\"$parameters\" '/^p / { sub(/f[0-9]+/, \"f\" projection); "
        "$0 = $0 \" P\\\"\" parameters \"\\\"\" } { print }' \"$input\" > \"$output\"\n");
    scripts.emplace(
        "HM_PANO_TRAFO",
        "test \"$1\" = -r\nLC_ALL=C awk -v camera=\"$3\" '{ printf \"%.6f %.6f\\n\", $1 - 480 * camera, $2 }'\n");
    environment_.Set("HM_TEST_TOOLS_LOG", log.string());
    for (const auto& [variable, body] : scripts) {
      const fs::path tool = directory / variable;
      write_file(tool, "#!/bin/sh\nset -e\n" + body);
      ::chmod(tool.c_str(), 0700);
      environment_.Set(variable, tool.string());
    }
  }

  // Where the tools leave their notes.
  const fs::path log;

 private:
  ScopedEnvironment environment_;
};

// An optimizer that turns down some of its runs, as the alignment of a pair
// that does not fit, and accepts the others: the runs whose number, from 0,
// passes this shell test, "-lt 2" for the first two.
std::string rejecting_optimizer(const std::string& runs) {
  return "n=$(ls \"$HM_TEST_TOOLS_LOG\" | grep -c 'optimizer-run$' || true)\n: > \"$HM_TEST_TOOLS_LOG/$n.optimizer-run\"\n"
         "if [ \"$n\" " +
      runs + " ]; then echo 'after 1 iteration(s): 9999.0 units'; exit 0; fi\n" + kAcceptingOptimizer;
}

// Puts a script in perl's place, for as long as this lives, that changes how
// ExifTool tags a PNG: a still, a stand-in, or both. An action is "fail", or
// something to wait for first, after leaving a note named for the process in
// `log`: a number of seconds, or "until:" and a file pattern, for up to half a
// minute until a file matches, and a second note if none did. ExifTool's
// other runs, and a kind without an action, go straight to perl. With `look`,
// a file pattern, a still that had an action leaves one more note when it has
// been tagged, which says whether a file matched then: "present" or "gone".
class TaggingExifTool {
 public:
  TaggingExifTool(
      const fs::path& directory,
      const std::string& still,
      const std::string& stand_in,
      const std::string& look = {})
      : log(directory / "log") {
    fs::create_directories(log);
    const auto perl = hm::findExecutable("perl", {"PATH"});
    require(perl.has_value(), "TaggingExifTool needs perl");
    write_file(
        directory / "perl",
        "#!/bin/sh\nfor last; do :; done\nlook=\ncase \"$last\" in\n"
        "  *.stand-in.png) action=$HM_TEST_TAG_STAND_IN ;;\n"
        "  *.png) action=$HM_TEST_TAG_STILL; look=$HM_TEST_TAG_LOOK ;;\n"
        "  *) action= ;;\n"
        "esac\n"
        "case \"$action\" in\n"
        "  '') look= ;;\n"
        "  fail) echo 'Error: the test refuses to tag this file' >&2; exit 1 ;;\n"
        "  until:*) : > \"$HM_TEST_TAG_LOG/$$.waiting\"; tries=0\n"
        "    while [ $tries -lt 600 ] && ! ls ${action#until:} > /dev/null 2>&1; do\n"
        "      sleep 0.05; tries=$((tries + 1))\n"
        "    done\n"
        "    [ $tries -lt 600 ] || : > \"$HM_TEST_TAG_LOG/$$.gave-up\" ;;\n"
        "  *) : > \"$HM_TEST_TAG_LOG/$$.waiting\"; sleep \"$action\" ;;\n"
        "esac\n"
        "[ -n \"$look\" ] || exec '" +
            *perl + "' \"$@\"\n'" + *perl +
            "' \"$@\"\nstatus=$?\n"
            "if ls $look > /dev/null 2>&1; then echo present; else echo gone; fi > \"$HM_TEST_TAG_LOG/$$.tagged\"\n"
            "exit $status\n");
    ::chmod((directory / "perl").c_str(), 0700);
    const char* path = std::getenv("PATH");
    environment_.Set("HM_TEST_TAG_LOG", log.string());
    environment_.Set("HM_TEST_TAG_STILL", still);
    environment_.Set("HM_TEST_TAG_STAND_IN", stand_in);
    environment_.Set("HM_TEST_TAG_LOOK", look);
    environment_.Set("PATH", directory.string() + ":" + (path ? path : ""));
  }

  const fs::path log;

 private:
  ScopedEnvironment environment_;
};

// The generation a solve publishes: the two stills, both projects, the maps, the seam and the panorama.
const char* const kPublished[] = {
    "left.png",
    "right.png",
    "hm_project.pto",
    "autooptimiser_out.pto",
    "mapping_0000.tif",
    "mapping_0000_x.tif",
    "mapping_0000_y.tif",
    "mapping_0001.tif",
    "mapping_0001_x.tif",
    "mapping_0001_y.tif",
    "seam_file.png",
    "panorama.tif",
};

void require_same_generation(const fs::path& first, const fs::path& second, const std::string& what) {
  for (const char* name : kPublished) {
    const std::string bytes = read_file(first / "_hockeymon" / name);
    require(!bytes.empty(), what + ": " + name + " was not published");
    require(bytes == read_file(second / "_hockeymon" / name), what + ": " + name + " differs");
  }
}

size_t pair_of(const cv::Mat& still, const std::vector<Pair>& pairs, size_t camera) {
  for (size_t index = 0; index < pairs.size(); ++index)
    if (same_pixels(still, pairs[index][camera]))
      return index;
  throw std::runtime_error("A solve attempt was given a still that is no captured frame");
}

std::string still_name(const char* role, size_t index) {
  if (index == 0)
    return std::string(role) + ".png";
  return std::string(role) + "_000" + std::to_string(index) + ".png";
}

bool scratch_removed(const fs::path& game) {
  for (const auto& entry : fs::directory_iterator(game / "_hockeymon"))
    if (entry.path().filename().string().rfind("hstream-calibration-input-", 0) == 0)
      return false;
  return true;
}

// No staging directory of a solve attempt is left in the game either.
bool staging_removed(const fs::path& game) {
  for (const auto& entry : fs::directory_iterator(game / "_hockeymon"))
    if (entry.path().filename().string().rfind("hstream-stitch-", 0) == 0)
      return false;
  return true;
}

// What calibration writes to std::clog while this lives: where it says that it changed its way.
// Only the thread that asked for calibration writes there.
class CapturedLog {
 public:
  CapturedLog() : previous_(std::clog.rdbuf(text_.rdbuf())) {}
  ~CapturedLog() {
    restore();
  }
  std::string take() {
    restore();
    std::clog << text_.str();
    return text_.str();
  }

 private:
  void restore() {
    if (previous_)
      std::clog.rdbuf(previous_);
    previous_ = nullptr;
  }
  std::ostringstream text_;
  std::streambuf* previous_;
};

// Where a solve's output first holds a timing record of `step` whose detail
// ends as `ending` does, and std::string::npos when it holds none.
size_t record_at(const std::string& output, const std::string& step, const std::string& ending = {}) {
  for (size_t at = output.find(step); at != std::string::npos; at = output.find(step, at + 1)) {
    const size_t end = output.find('\n', at);
    const std::string line = output.substr(at, end == std::string::npos ? end : end - at);
    if (line.size() >= ending.size() && line.compare(line.size() - ending.size(), ending.size(), ending) == 0)
      return at;
  }
  return std::string::npos;
}
// The first record of a still being tagged. A stand-in is no still.
size_t still_tagged_at(const std::string& output) {
  const std::string step = "step=frame-exif-write";
  for (size_t at = output.find(step); at != std::string::npos; at = output.find(step, at + 1)) {
    const size_t end = output.find('\n', at);
    if (output.substr(at, end - at).find(".stand-in.png") == std::string::npos)
      return at;
  }
  return std::string::npos;
}

bool exhausted_candidates(const absl::Status& status, size_t attempts) {
  return absl::IsFailedPrecondition(status) &&
      status.message().find("usable Hugin solution after " + std::to_string(attempts) + " candidate attempt") !=
      std::string::npos;
}

// The pairs whose stills a solve encoded, in the order it encoded them, from its timing records.
std::vector<size_t> encoded_pairs(const std::string& output) {
  std::vector<size_t> order;
  const std::string record = "step=frame-encode";
  for (size_t at = output.find(record); at != std::string::npos; at = output.find(record, at + 1)) {
    const size_t end = output.find('\n', at);
    const size_t name = output.find("detail=left", at);
    if (name == std::string::npos || name > end)
      continue;
    // left.png is pair 0 and left_0002.png pair 2.
    const size_t index = output[name + 11] == '_' ? std::stoul(output.substr(name + 12, 4)) : 0;
    if (std::find(order.begin(), order.end(), index) == order.end())
      order.push_back(index);
  }
  return order;
}

// A stand-in of this frame's still: the header cv::imwrite gives the still, and no pixels.
bool stand_in_of(const std::string& png, const cv::Mat& frame) {
  const fs::path reference = fs::temp_directory_path() / ("stand-in-reference-" + std::to_string(::getpid()) + ".png");
  const bool written = cv::imwrite(reference.string(), frame);
  const std::string head = png_head(read_file(reference));
  fs::remove(reference);
  return written && is_stand_in(png) && png_head(split_exif(png).rest) == head;
}

// The pooled candidate and the best pair read the same stills, then each other
// pair is tried once. An attempt that was handed stand-ins holds no pixels to
// know its pair by: it is the first attempt of a pair whose stills the solve
// then encoded, and `output`, the solve's timing records, says in which order
// it encoded them.
std::vector<size_t> attempted_pairs(
    const std::vector<Attempt>& attempts,
    const std::vector<Pair>& pairs,
    const std::string& output = {}) {
  const std::vector<size_t> encoded = encoded_pairs(output);
  size_t with_stand_ins = 0;
  std::vector<size_t> order;
  for (const auto& attempt : attempts) {
    if (is_stand_in(attempt.left_bytes) || is_stand_in(attempt.right_bytes)) {
      require(with_stand_ins < encoded.size(), "An attempt was handed stand-ins for stills the solve never encoded");
      const size_t index = encoded[with_stand_ins++];
      require(
          stand_in_of(attempt.left_bytes, pairs[index][0]) && stand_in_of(attempt.right_bytes, pairs[index][1]),
          "An attempt's stand-ins must carry the headers of its pair's stills");
      order.push_back(index);
      continue;
    }
    const size_t index = pair_of(attempt.left, pairs, 0);
    require(pair_of(attempt.right, pairs, 1) == index, "An attempt mixed the stills of two pairs");
    order.push_back(index);
  }
  require(
      order.size() == pairs.size() + 1 && order[0] == order[1],
      "Expected the pooled attempt, then every pair by match count");
  require(
      std::set<size_t>(order.begin(), order.end()).size() == pairs.size(), "Every pair must be tried as a fallback");
  return order;
}

// Every still an attempt copied carries the EXIF of its own frame: the still
// was tagged before Hugin read it.
void require_tagged(const std::vector<Attempt>& attempts, const std::vector<size_t>& order, bool gopro = false) {
  for (size_t n = 0; n < attempts.size(); ++n)
    require(
        tagged_as(attempts[n].left_bytes, frame_seconds(order[n], 0), gopro) &&
            tagged_as(attempts[n].right_bytes, frame_seconds(order[n], 1), gopro),
        "Attempt " + std::to_string(n) + " read a still without the EXIF of its frame");
}

// with_writers: writers beside the readers, which must stay unused, or readers
// alone, as the NVIDIA entry point supplies them.
std::vector<Attempt> test_readers_write_only_the_stills_of_attempted_pairs(
    Fixture& fixture,
    const std::vector<Pair>& pairs,
    const std::string& name,
    const Game& options = {},
    bool with_writers = true) {
  const fs::path game = fixture.make_game(name, options);
  Calls calls;
  CapturedStdout capture(fixture.root / (name + ".stdout"));
  const auto status = configure_stitching(
      game.string(),
      make_inputs(
          pairs,
          calls,
          kEveryPair,
          {game / "left.mp4", game / "right.mp4"},
          with_writers ? kEveryPair : std::set<size_t>{}));
  const std::string output = capture.take();
  require(
      exhausted_candidates(status, pairs.size() + 1),
      "Reader inputs must reach every solve attempt: " + status.ToString());
  auto attempts = fixture.take_attempts();
  const auto order = attempted_pairs(attempts, pairs, output);
  const size_t best = order[0];
  require(best != 0, "The fixture must make a later pair the representative");
  require(calls.total_writes() == 0, "A set with readers must not go through its writers");
  require_readers_on_the_calling_thread(calls);
  for (size_t index = 0; index < pairs.size(); ++index) {
    // Once for the matcher. The representative's frames are kept for its stills; a fallback pair's are read again.
    const int expected = index == best ? 1 : 2;
    require(
        calls.reads[index][0] == expected && calls.reads[index][1] == expected,
        "Pair " + std::to_string(index) + " was read " + std::to_string(calls.reads[index][0].load()) + " times");
  }
  // Four pairs are read ahead of matchers that run beside each other. A
  // matcher on the calling thread has its own pair and the best one so far.
  require(
      calls.most_frames_held >= 2 && calls.most_frames_held <= (options.filter_matches ? 4u : 8u),
      "Calibration held " + std::to_string(calls.most_frames_held) + " frames at once");
  // Only the stills of a pair an attempt was given become files, each once, and
  // they stay for the attempts after it. An attempt's own stills are being
  // written while it runs on their stand-ins, and are complete when the next
  // attempt begins. Whether the attempt comes to open them makes no difference:
  // the optimizer turns every attempt down here, and every pair's stills are
  // written, though only the second attempt, which finds the pooled attempt's
  // pair complete, is handed stills.
  std::set<std::string> written;
  for (size_t n = 0; n < attempts.size(); ++n) {
    for (const std::string& still : written)
      require(attempts[n].scratch.count(still) == 1, "Attempt " + std::to_string(n) + " lost the still " + still);
    written.insert(still_name("left", order[n]));
    written.insert(still_name("right", order[n]));
    for (size_t index = 0; index < pairs.size(); ++index)
      for (const char* role : {"left", "right"})
        require(
            written.count(still_name(role, index)) == 1 || attempts[n].scratch.count(still_name(role, index)) == 0,
            "Attempt " + std::to_string(n) + " found the still of a pair no attempt has been given");
  }
  require(
      count_records(output, "step=frame-encode") == 2 * pairs.size() && encoded_pairs(output).size() == pairs.size(),
      "Each still of a pair an attempt is given must be encoded once");
  if (fixture.tags(options))
    require_tagged(attempts, order, options.gopro);
  // The first attempt begins while its stills are being encoded, and is handed
  // their stand-ins. The second reads the same pair, and finds the stills.
  require(
      is_stand_in(attempts[0].left_bytes) && is_stand_in(attempts[0].right_bytes),
      "The first attempt must not wait for its stills");
  require(
      !is_stand_in(attempts[1].left_bytes) && same_still(attempts[0].left_bytes, attempts[1].left_bytes) &&
          same_still(attempts[0].right_bytes, attempts[1].right_bytes),
      "A stand-in must be the head of its still, EXIF and all");
  // Apart from its EXIF the file is what cv::imwrite makes of the frame, as a writer's is.
  const fs::path reference = fixture.root / "reference.png";
  require(cv::imwrite(reference.string(), pairs[best][0]), "Cannot write the reference still");
  require(
      split_exif(attempts[1].left_bytes).rest == read_file(reference),
      "A still must be the PNG its writer would have made");
  require(scratch_removed(game), "The scratch stills must not outlive calibration");
  return attempts;
}

void test_writers_alone_match_the_readers(
    Fixture& fixture,
    const std::vector<Pair>& pairs,
    const std::vector<Attempt>& from_readers,
    const std::set<size_t>& readers,
    const std::string& name,
    const Game& options = {}) {
  const fs::path game = fixture.make_game(name, options);
  Calls calls;
  const auto status =
      configure_stitching(game.string(), make_inputs(pairs, calls, readers, {game / "left.mp4", game / "right.mp4"}));
  require(
      exhausted_candidates(status, pairs.size() + 1),
      "Writer inputs must reach every solve attempt: " + status.ToString());
  const auto attempts = fixture.take_attempts();
  require(calls.total_reads() == 0, "A set in which a pair lacks readers must use the writers for every pair");
  for (size_t index = 0; index < pairs.size(); ++index)
    require(calls.writes[index][0] == 1 && calls.writes[index][1] == 1, "Each writer must be invoked exactly once");
  require(attempts.size() == from_readers.size(), "Both paths must try the same candidates");
  for (size_t n = 0; n < attempts.size(); ++n) {
    require(attempts[n].scratch.size() == 2 * pairs.size(), "Writers produce every still before matching");
    require(
        attempts[n].project == from_readers[n].project,
        "Matching from memory and from the decoded PNGs must give the same control points");
    require(
        same_still(attempts[n].left_bytes, from_readers[n].left_bytes) &&
            same_still(attempts[n].right_bytes, from_readers[n].right_bytes),
        "Both paths must hand Hugin the same files, EXIF included");
  }
  require(scratch_removed(game), "The scratch stills must not outlive calibration");
}

// Reserves the calibration generation that inspection and plans write under.
void reserve(YAML::Node& config, const std::string& owner, size_t frame_count) {
  auto calibration = config["hstream_ui"]["stitching_calibration"];
  calibration["status"] = "pending";
  calibration["invalidation_id"] = owner;
  calibration["stale_from"] = "features";
  calibration["artifacts_invalidated"] = true;
  calibration["frame_count"] = frame_count;
  calibration["control_points"] = take(read_control_point_limit(config));
  check(reserve_stitching_backend_generation_in_config(config, owner, take(read_stitching_backend_choices(config))));
}

// Three pairs fit in memory and are matched from the frames read for their
// stills. Five do not and are matched from the stills. Either way a frame is
// read once.
void test_inspection_keeps_every_still(
    Fixture& fixture,
    const std::vector<Pair>& pairs,
    const std::vector<Attempt>& from_readers,
    const Game& options = {}) {
  YAML::Node config;
  const std::string owner = "inspect-" + std::to_string(pairs.size());
  const fs::path game = fixture.make_game(owner, options, &config);
  reserve(config, owner, pairs.size());
  write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
  ::setenv("HSTREAM_STITCH_CALIBRATION_INSPECTION", "1", 1);
  Calls calls;
  const auto status = configure_stitching(
      game.string(), make_inputs(pairs, calls, kEveryPair, {game / "left.mp4", game / "right.mp4"}), owner);
  ::unsetenv("HSTREAM_STITCH_CALIBRATION_INSPECTION");
  require(
      exhausted_candidates(status, pairs.size() + 1),
      "Inspection must reach every solve attempt: " + status.ToString());
  const auto attempts = fixture.take_attempts();
  const auto order = attempted_pairs(attempts, pairs);
  if (fixture.tags(options))
    require_tagged(attempts, order);
  require(attempts.size() == from_readers.size(), "Inspection must try the candidates a plain solve tries");
  for (size_t n = 0; n < attempts.size(); ++n) {
    require(attempts[n].scratch.size() == 2 * pairs.size(), "Inspection writes every still before matching");
    require(
        attempts[n].project == from_readers[n].project &&
            same_still_apart_from_exif(attempts[n].left_bytes, from_readers[n].left_bytes) &&
            same_still_apart_from_exif(attempts[n].right_bytes, from_readers[n].right_bytes),
        "Keeping every still must change neither the control points nor the stills a solve reads");
  }
  for (size_t index = 0; index < pairs.size(); ++index) {
    require(calls.writes[index][0] == 0 && calls.writes[index][1] == 0, "Inspection with readers must not use writers");
    require(calls.reads[index][0] == 1 && calls.reads[index][1] == 1, "Inspection must read each frame once");
  }
  require(
      calls.most_frames_held >= 2 && calls.most_frames_held <= 8,
      "Inspection held " + std::to_string(calls.most_frames_held) + " frames at once");
  require_readers_on_the_calling_thread(calls);
  // The published match inputs are every captured still, each with the EXIF of its frame.
  size_t published = 0;
  for (const auto& bundle : fs::directory_iterator(game / "_hockeymon/calibration-matches/inputs")) {
    for (const auto& entry : fs::directory_iterator(bundle.path())) {
      if (entry.path().extension() != ".png")
        continue;
      const cv::Mat image = cv::imread(entry.path().string(), cv::IMREAD_UNCHANGED);
      bool known = false;
      for (size_t index = 0; index < pairs.size() && !known; ++index) {
        for (size_t camera = 0; camera < 2 && !known; ++camera) {
          known = same_pixels(image, pairs[index][camera]);
          require(
              !known || !fixture.tags(options) || tagged_as(read_file(entry.path()), frame_seconds(index, camera)),
              "A published match input lacks the EXIF of its frame");
        }
      }
      require(known, "A published match input is not a captured frame");
      ++published;
    }
  }
  require(published == 2 * pairs.size(), "Match inspection must publish every still");
  const auto frames =
      YAML::LoadFile((game / "_hockeymon/calibration-frame-inspection" / owner / "frames.yaml").string());
  require(frames["pairs"].size() == pairs.size(), "Frame inspection must list every pair");
  require(scratch_removed(game), "The scratch stills must not outlive calibration");
}

// A plan that selects three frames from the chapter of each camera, written
// into the game's configuration with the generation `owner` reserved.
PlayerFrameSelectionPlan select_three_frames(const fs::path& game, YAML::Node& config, const std::string& owner) {
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 3;
  for (const char* role : {"left", "right"})
    plan.sources.push_back(take(BindPlayerFrameSource(game / (std::string(role) + ".mp4"))));
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  const uint64_t anchor = 10 * kPlayerFrameSecond;
  plan.context["decode_anchor_ns"] = std::to_string(anchor);
  config["stitching"]["calibration_frame_count"] = 3;
  config["stitching"]["stitch_frame_time"] = "00:00:10";
  plan.context["source_context"] = take(player_frame_source_context(config, anchor));
  for (uint64_t index = 0; index < 3; ++index) {
    PlayerFrameObservation observation;
    observation.pair.timeline_pts_ns = anchor + index * kPlayerFrameSecond;
    for (size_t camera = 0; camera < 2; ++camera)
      observation.pair.cameras[camera] = {
          plan.sources[camera].path, observation.pair.timeline_pts_ns, static_cast<uint32_t>(camera), index};
    observation.eligible_people = 1;
    observation.size_band_counts = {1, 0, 0};
    observation.coverage = {0};
    observation.quality = 1;
    plan.selected.push_back(observation);
  }
  plan.fingerprint = take(PlayerFrameSelectionFingerprint(plan));
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  reserve(config, owner, 3);
  write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
  return plan;
}

// Where in its chapter the plan's frame was taken. Every still has its own time.
double plan_seconds(size_t index, size_t camera) {
  return 9.0 + frame_seconds(index, camera);
}

// with_writers: writers beside the readers, which must stay unused.
std::vector<CalibrationFrameInput> make_plan_inputs(
    const std::vector<Pair>& pairs,
    Calls& calls,
    const PlayerFrameSelectionPlan& plan,
    bool with_writers) {
  auto inputs = make_inputs(pairs, calls, kEveryPair, {}, with_writers ? kEveryPair : std::set<size_t>{});
  for (size_t index = 0; index < inputs.size(); ++index) {
    inputs[index].left_source = CalibrationFrameSource{plan.sources[0].path, plan_seconds(index, 0)};
    inputs[index].right_source = CalibrationFrameSource{plan.sources[1].path, plan_seconds(index, 1)};
  }
  return inputs;
}

// The plan's retained bundle: every captured frame, each with the EXIF of its frame.
PlayerFrameInputSet require_retained(
    Fixture& fixture,
    const fs::path& game,
    const PlayerFrameSelectionPlan& plan,
    const std::vector<Pair>& pairs) {
  auto retained = take(LoadPlayerFrameInputs(game, plan));
  require(retained && retained->images.size() == pairs.size(), "The retained bundle must hold every pair");
  for (size_t index = 0; index < pairs.size(); ++index) {
    for (size_t camera = 0; camera < 2; ++camera) {
      require(
          same_pixels(cv::imread(retained->images[index][camera].string(), cv::IMREAD_UNCHANGED), pairs[index][camera]),
          "A retained still is not its captured frame");
      require(
          !fixture.tags(kTagged) || tagged_as(read_file(retained->images[index][camera]), plan_seconds(index, camera)),
          "A retained still lacks the EXIF of its frame");
    }
  }
  return std::move(*retained);
}

void test_plan_materializes_every_still(
    Fixture& fixture,
    const std::vector<Pair>& pairs,
    const std::vector<Attempt>& from_readers) {
  YAML::Node config;
  const fs::path game = fixture.make_game("plan", kTagged, &config);
  const auto plan = select_three_frames(game, config, "materialize-stills");
  Calls calls;
  auto inputs = make_plan_inputs(pairs, calls, plan, true);
  check(configure_stitching(game.string(), inputs, "materialize-stills", {}, 0, plan.fingerprint, true));
  for (size_t index = 0; index < pairs.size(); ++index) {
    require(calls.writes[index][0] == 0 && calls.writes[index][1] == 0, "Materialization with readers skips writers");
    require(calls.reads[index][0] == 1 && calls.reads[index][1] == 1, "Materialization reads each frame once");
  }
  require_readers_on_the_calling_thread(calls);
  const auto retained = require_retained(fixture, game, plan, pairs);
  require(fixture.take_attempts().empty(), "Materialization must not run a solve");
  require(scratch_removed(game), "The scratch stills must not outlive calibration");

  // The solve that follows reads the retained PNGs: nothing is captured again,
  // and decoding them ahead of the matcher changes no control point. The
  // retained bundle is immutable: no chapter is read for it and none of its
  // stills is tagged again.
  for (size_t index = 0; index < inputs.size(); ++index) {
    inputs[index].left_image = retained.images[index][0];
    inputs[index].right_image = retained.images[index][1];
  }
  CapturedStdout capture(fixture.root / "plan-retained.stdout");
  const auto status = configure_stitching(game.string(), inputs, "materialize-stills", {}, 0, plan.fingerprint);
  const std::string output = capture.take();
  require(exhausted_candidates(status, 4), "Retained stills must reach every solve attempt: " + status.ToString());
  require(
      count_records(output, "step=frame-exif-read") == 0 && count_records(output, "step=frame-exif-native") == 0 &&
          count_records(output, "step=frame-exif-write") == 0,
      "A solve from retained stills must neither read their chapters nor tag them again");
  const auto attempts = fixture.take_attempts();
  require(attempts.size() == from_readers.size(), "Retained stills must try the same candidates");
  for (size_t n = 0; n < attempts.size(); ++n) {
    require(attempts[n].scratch.empty(), "Retained stills are read in place, not copied to scratch");
    // The retained stills carry the capture times of the plan's frames.
    require(
        attempts[n].project == from_readers[n].project &&
            same_still_apart_from_exif(attempts[n].left_bytes, from_readers[n].left_bytes),
        "Retained stills must give the control points their frames gave");
  }
  for (size_t index = 0; index < pairs.size(); ++index)
    require(
        calls.writes[index][0] == 0 && calls.reads[index][0] == 1 && calls.reads[index][1] == 1,
        "A solve from retained stills must not capture again");
}

// A plan without a retained bundle yet, solved from the captured frames in the
// call that retains them, as the stitcher does: every still is written, tagged
// and retained before matching, and the matcher takes the frames read for them.
void test_plan_solves_from_captured_frames(
    Fixture& fixture,
    const std::vector<Pair>& pairs,
    const std::vector<Attempt>& from_readers) {
  YAML::Node config;
  const fs::path game = fixture.make_game("plan-solve", kTagged, &config);
  const auto plan = select_three_frames(game, config, "plan-solve");
  Calls calls;
  const auto status = configure_stitching(
      game.string(), make_plan_inputs(pairs, calls, plan, false), "plan-solve", {}, 0, plan.fingerprint, false);
  require(
      exhausted_candidates(status, pairs.size() + 1),
      "A plan solved from captured frames must reach every solve attempt: " + status.ToString());
  const auto attempts = fixture.take_attempts();
  const auto order = attempted_pairs(attempts, pairs);
  require(attempts.size() == from_readers.size(), "A plan must try the candidates a plain solve tries");
  for (size_t n = 0; n < attempts.size(); ++n) {
    require(attempts[n].scratch.size() == 2 * pairs.size(), "A plan writes every still before matching");
    require(
        attempts[n].project == from_readers[n].project &&
            same_still_apart_from_exif(attempts[n].left_bytes, from_readers[n].left_bytes) &&
            same_still_apart_from_exif(attempts[n].right_bytes, from_readers[n].right_bytes),
        "A plan must change neither the control points nor the stills a solve reads");
    require(
        !fixture.tags(kTagged) ||
            (tagged_as(attempts[n].left_bytes, plan_seconds(order[n], 0)) &&
             tagged_as(attempts[n].right_bytes, plan_seconds(order[n], 1))),
        "Attempt " + std::to_string(n) + " read a still without the EXIF of its frame");
  }
  for (size_t index = 0; index < pairs.size(); ++index)
    require(calls.reads[index][0] == 1 && calls.reads[index][1] == 1, "A plan must read each frame once");
  require(
      calls.most_frames_held >= 2 && calls.most_frames_held <= 8,
      "A plan held " + std::to_string(calls.most_frames_held) + " frames at once");
  require_readers_on_the_calling_thread(calls);
  require_retained(fixture, game, plan, pairs);
  size_t thumbnails = 0;
  for (const auto& entry : fs::recursive_directory_iterator(game / "_hockeymon/player-frame-inspection"))
    thumbnails += entry.path().extension() == ".jpg";
  size_t published = 0;
  for (const auto& entry : fs::recursive_directory_iterator(game / "_hockeymon/calibration-matches/inputs"))
    published += entry.path().extension() == ".png";
  require(
      thumbnails == 2 * pairs.size() && published == 2 * pairs.size(),
      "A plan's solve must keep a thumbnail and a match input of every still");
  require(scratch_removed(game), "The scratch stills must not outlive calibration");
}

// How many names a file has, and 0 for a path that names none.
size_t link_count(const fs::path& path) {
  struct stat status{};
  return ::stat(path.c_str(), &status) == 0 ? static_cast<size_t>(status.st_nlink) : 0;
}

// A plan's solve carried to publication, twice. From the captured frames, in
// the call that retains them, every still is a file before matching, and the
// solve still hands its renderer the frames of the pair it reads: no still is
// decoded for the render. From the retained bundle the stills are read in
// place and decoded, and the pair is published as copies: a bundle's file must
// not become a second name of a generation's. Both publish the same generation.
void test_a_plan_publishes_from_its_frames_and_from_its_bundle(Fixture& fixture, const std::vector<Pair>& pairs) {
  PublishingTools tools(fixture.root / "plan-published-tools");
  std::array<fs::path, 2> games;
  for (const bool from_bundle : {false, true}) {
    const std::string owner = from_bundle ? "plan-from-bundle" : "plan-from-frames";
    YAML::Node config;
    const fs::path game = games[from_bundle] = fixture.make_game(owner, kTagged, &config);
    const auto plan = select_three_frames(game, config, owner);
    Calls calls;
    auto inputs = make_plan_inputs(pairs, calls, plan, false);
    if (from_bundle) {
      check(configure_stitching(game.string(), inputs, owner, {}, 0, plan.fingerprint, true));
      const auto retained = require_retained(fixture, game, plan, pairs);
      for (size_t index = 0; index < inputs.size(); ++index) {
        inputs[index].left_image = retained.images[index][0];
        inputs[index].right_image = retained.images[index][1];
      }
    }
    CapturedStdout capture(fixture.root / (owner + ".stdout"));
    const auto status = configure_stitching(game.string(), inputs, owner, {}, 0, plan.fingerprint);
    const std::string output = capture.take();
    check(status);
    require(
        count_records(output, "step=render-native") == 1 &&
            count_records(output, "step=render-decode") == (from_bundle ? 2u : 0u),
        owner + ": the renderer must take the frames a solve holds, and decode the stills of a bundle");
    require(
        count_records(output, "step=frame-stage ms=") == 1 &&
            count_records(output, from_bundle ? "detail=copied" : "detail=linked") == 1,
        owner + ": a captured still must be staged as the scratch file itself, and a bundle's as a copy");
    const auto retained = require_retained(fixture, game, plan, pairs);
    for (const auto& pair : retained.images)
      for (const fs::path& still : pair)
        require(link_count(still) == 1, owner + ": a retained still must keep its one name");
    for (const char* still : {"left.png", "right.png"})
      require(
          link_count(game / "_hockeymon" / still) == 1,
          owner + ": a published still must share its file with nothing once the solve has returned");
    require(scratch_removed(game) && staging_removed(game), owner + ": the solve must leave no scratch behind");
  }
  require_same_generation(games[0], games[1], "A plan solved from its frames and from its bundle");
}

// Frames from four chapters that ExifTool has to read, in a plain solve: the
// first two pairs share a chapter of each camera and the third, which the solve
// reads first, has its own. A chapter's metadata is read when one of its stills
// is tagged; reading every chapter ahead would make the first tagged pair wait
// for all of them, two at a time. What ExifTool read is the whole chapter, and
// it serves the chapter's other stills.
void test_chapters_are_read_for_the_stills_that_are_tagged(Fixture& fixture, const std::vector<Pair>& pairs) {
  if (!fixture.tags(kTagged))
    return;
  const fs::path game = fixture.make_game("chapters");
  Calls calls;
  auto inputs = make_inputs(pairs, calls, kEveryPair);
  for (size_t index = 0; index < inputs.size(); ++index) {
    for (size_t camera = 0; camera < 2; ++camera) {
      const fs::path chapter =
          game / (std::string(index < 2 ? "shared" : "own") + (camera == 0 ? "-left.mp4" : "-right.mp4"));
      if (!fs::exists(chapter))
        fs::copy_file(fixture.camera_chapter, chapter);
      (camera == 0 ? inputs[index].left_source : inputs[index].right_source).video = chapter;
    }
  }
  CapturedStdout capture(fixture.root / "chapters.stdout");
  const auto status = configure_stitching(game.string(), inputs);
  const std::string output = capture.take();
  require(
      exhausted_candidates(status, pairs.size() + 1),
      "Frames from several chapters must reach every solve attempt: " + status.ToString());
  const auto attempts = fixture.take_attempts();
  const auto order = attempted_pairs(attempts, pairs, output);
  require(order[0] == 2, "The fixture must make the pair with its own chapters the representative");
  require_tagged(attempts, order);
  size_t reads = 0;
  size_t reads_before_first_tag = 0;
  bool tagged = false;
  std::istringstream records(output);
  for (std::string record; std::getline(records, record);) {
    tagged = tagged || record.find("step=frame-exif-write") != std::string::npos;
    if (record.find("step=frame-exif-read") == std::string::npos)
      continue;
    ++reads;
    reads_before_first_tag += tagged ? 0 : 1;
  }
  require(
      tagged && reads_before_first_tag == 2,
      "The first tagged pair must wait for its own two chapters, not for " + std::to_string(reads_before_first_tag));
  // The two pairs of a shared chapter are tagged in turn; its one read serves both.
  require(reads == 4, "Each chapter is read once, when a still of it is first tagged");
}

// GoPro chapters: each frame's metadata is read from the chapter itself, in
// milliseconds, so the solve starts no ExifTool read and waits for none. The
// stills are the ones ExifTool's read of the chapters gives, byte for byte:
// HSTREAM_FRAME_EXIF_READER=exiftool asks for that read.
void test_gopro_chapters_are_read_without_exiftool(Fixture& fixture, const std::vector<Pair>& pairs) {
  if (!fixture.tags(kGopro))
    return;
  std::vector<Attempt> native;
  for (const bool exiftool_only : {false, true}) {
    const fs::path game = fixture.make_game(exiftool_only ? "gopro-exiftool" : "gopro-native", kGopro);
    Calls calls;
    if (exiftool_only)
      ::setenv("HSTREAM_FRAME_EXIF_READER", "exiftool", 1);
    CapturedStdout capture(fixture.root / (game.filename().string() + ".stdout"));
    const auto status = configure_stitching(
        game.string(), make_inputs(pairs, calls, kEveryPair, {game / "left.mp4", game / "right.mp4"}, {}));
    const std::string output = capture.take();
    ::unsetenv("HSTREAM_FRAME_EXIF_READER");
    require(
        exhausted_candidates(status, pairs.size() + 1),
        "GoPro chapters must reach every solve attempt: " + status.ToString());
    const auto attempts = fixture.take_attempts();
    require_tagged(attempts, attempted_pairs(attempts, pairs, output), true);
    const size_t native_reads = count_records(output, "step=frame-exif-native");
    const size_t exiftool_reads = count_records(output, "step=frame-exif-read");
    if (exiftool_only) {
      require(
          native_reads == 0 && exiftool_reads == 2,
          "HSTREAM_FRAME_EXIF_READER=exiftool must leave both chapters to ExifTool, once each");
      require(attempts.size() == native.size(), "Both readers must try the same candidates");
      for (size_t n = 0; n < attempts.size(); ++n)
        require(
            attempts[n].left_bytes == native[n].left_bytes && attempts[n].right_bytes == native[n].right_bytes &&
                attempts[n].project == native[n].project,
            "Attempt " + std::to_string(n) + " must read the same stills, EXIF included, whichever reader tagged them");
    } else {
      // Every frame is read once, ahead of the stills, and the fallback pairs'
      // stills are tagged from what was read then.
      require(
          native_reads == 2 * pairs.size() && exiftool_reads == 0,
          "A solve from GoPro chapters must read each frame from its chapter and start no ExifTool read: " +
              std::to_string(native_reads) + " native reads, " + std::to_string(exiftool_reads) + " by ExifTool");
      native = attempts;
    }
    require(scratch_removed(game), "The scratch stills must not outlive calibration");
  }
}

// End-relative stills: a writer learns its frame's time when it decodes the
// frame. The frames' metadata is read once the writers are done, each frame
// once and for the time it was decoded at, and each still gets the EXIF of
// that time.
void test_metadata_waits_for_decoded_times(Fixture& fixture, const std::vector<Pair>& pairs) {
  if (!fixture.tags(kGopro))
    return;
  const fs::path game = fixture.make_game("decoded-times", kGopro);
  Calls calls;
  auto inputs = make_inputs(pairs, calls, {});
  for (size_t index = 0; index < inputs.size(); ++index) {
    // Asked for the start of its chapter, each writer reports the time of the frame it took.
    auto decoded = std::make_shared<std::array<CalibrationFrameSource, 2>>();
    (*decoded)[0] = CalibrationFrameSource{game / "left.mp4", 0.0};
    (*decoded)[1] = CalibrationFrameSource{game / "right.mp4", 0.0};
    inputs[index].decoded_sources = decoded;
    for (size_t camera = 0; camera < 2; ++camera) {
      auto& writer = camera == 0 ? inputs[index].left : inputs[index].right;
      writer = [write = writer, decoded, index, camera](const fs::path& path) {
        (*decoded)[camera].seconds = frame_seconds(index, camera);
        return write(path);
      };
    }
  }
  CapturedStdout capture(fixture.root / "decoded-times.stdout");
  const auto status = configure_stitching(game.string(), inputs);
  const std::string output = capture.take();
  require(
      exhausted_candidates(status, pairs.size() + 1),
      "Stills with decoded times must reach every solve attempt: " + status.ToString());
  const auto attempts = fixture.take_attempts();
  require_tagged(attempts, attempted_pairs(attempts, pairs), true);
  require(
      count_records(output, "step=frame-exif-native") == 2 * pairs.size() &&
          count_records(output, "step=frame-exif-read") == 0,
      "Each frame's metadata must be read once, after its writer has reported the frame's time: " +
          std::to_string(count_records(output, "step=frame-exif-native")) + " reads");
}

// A calibration that ends while ExifTool still reads the chapters. A process
// that was started while a still was open holds that still, and a directory on
// NFS cannot be removed around a file that is held: the reads are stopped, and
// their processes gone, before the scratch directory is removed. A chapter
// whose turn comes after the calibration was left gets no process at all.
void test_metadata_read_stops_before_the_scratch_directory_goes(Fixture& fixture, const std::vector<Pair>& pairs) {
  for (const bool every_still : {false, true}) {
    YAML::Node config;
    const std::string name = every_still ? "read-stops-inspection" : "read-stops";
    const fs::path game = fixture.make_game(name, {}, &config);
    if (every_still)
      reserve(config, name, pairs.size());
    write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
    Calls calls;
    auto inputs = make_inputs(pairs, calls, kEveryPair, {game / "left.mp4", game / "right.mp4"});
    if (every_still) {
      // A chapter of its own for every frame. Inspection tags every still, so
      // all six are read ahead, two at a time.
      for (size_t index = 0; index < inputs.size(); ++index) {
        inputs[index].left_source.video = game / ("chapter-" + std::to_string(index) + "-left.mp4");
        inputs[index].right_source.video = game / ("chapter-" + std::to_string(index) + "-right.mp4");
      }
    }
    StalledExifTool exiftool(fixture.root / (name + "-exiftool"), game);
    bool reading = false;
    inputs[1].right_reader = [&exiftool, &reading] {
      reading = exiftool.wait_for(2);
      return absl::StatusOr<cv::Mat>(absl::DataLossError("frame is gone"));
    };
    if (every_still)
      ::setenv("HSTREAM_STITCH_CALIBRATION_INSPECTION", "1", 1);
    CapturedStdout capture(fixture.root / (name + ".stdout"));
    const auto status = configure_stitching(game.string(), inputs, every_still ? name : "");
    const std::string output = capture.take();
    ::unsetenv("HSTREAM_STITCH_CALIBRATION_INSPECTION");
    require(absl::IsDataLoss(status), "The failed frame must end calibration: " + status.ToString());
    require(reading, "ExifTool must be reading two chapters when the frame fails");
    const auto stopped = exiftool.stopped();
    require(
        !stopped.empty() && std::count(stopped.begin(), stopped.end(), "present") == static_cast<long>(stopped.size()),
        "The metadata read must be stopped, and gone, before the scratch directory is removed");
    require(
        exiftool.started() == 2 && count_records(output, "step=frame-exif-read") == 2,
        "No chapter may be read once calibration is over: " +
            std::to_string(count_records(output, "step=frame-exif-read")) + " were");
    require(scratch_removed(game), "A failed calibration must remove its scratch directory");
  }
}

// Cancelled while the solve waits for ExifTool to read the chapters of the
// stills it has just written: calibration hands its cancellation to the
// metadata reader, so the wait ends with the cancellation and not with the
// read, which here never ends. The cancellation comes from a thread of the
// test's own, once the solve's two stills are files: every frame is matched by
// then, and nothing in calibration has to ask for it to happen.
void test_cancellation_stops_the_wait_for_metadata(Fixture& fixture, const std::vector<Pair>& pairs) {
  const fs::path game = fixture.make_game("cancelled-waiting");
  Calls calls;
  const auto inputs = make_inputs(pairs, calls, kEveryPair, {game / "left.mp4", game / "right.mp4"});
  StalledExifTool exiftool(fixture.root / "cancelled-waiting-exiftool", game);
  using Clock = std::chrono::steady_clock;
  std::atomic<bool> cancel{false}, returned{false};
  Clock::time_point cancelled_at{};
  std::thread watcher([&] {
    while (!returned) {
      size_t stills = 0;
      std::error_code ignored;
      for (fs::directory_iterator state(game / "_hockeymon", ignored), end; !ignored && state != end;
           state.increment(ignored)) {
        if (state->path().filename().string().rfind("hstream-calibration-input-", 0) != 0)
          continue;
        for (fs::directory_iterator scratch(state->path(), ignored), last; !ignored && scratch != last;
             scratch.increment(ignored))
          stills += scratch->path().extension() == ".png";
      }
      if (stills >= 2) {
        cancelled_at = Clock::now();
        cancel = true;
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });
  const auto status = configure_stitching(game.string(), inputs, {}, [&cancel] { return cancel.load(); });
  const auto ended = Clock::now();
  returned = true;
  watcher.join();
  require(
      absl::IsCancelled(status), "Cancellation during the wait for metadata must be reported: " + status.ToString());
  require(
      cancel && ended - cancelled_at < std::chrono::seconds(20),
      "Cancellation must end a solve that waits for the metadata read, not the read's own end");
  require(
      calls.total_reads() == static_cast<int>(2 * pairs.size()) && exiftool.started() == 2,
      "The fixture must be cancelled after its downloads, with both chapters being read");
  require(fixture.take_attempts().empty() && scratch_removed(game), "A cancelled calibration must not reach Hugin");
}

void test_failures_and_cancellation(Fixture& fixture, const std::vector<Pair>& pairs) {
  {
    // A set is read or written as a whole. A pair with readers alone beside a
    // pair with writers alone can be neither, and nothing is called.
    const fs::path game = fixture.make_game("readers-or-writers");
    Calls calls;
    const auto status = configure_stitching(game.string(), make_inputs(pairs, calls, {0}, {}, {1, 2}));
    require(
        absl::IsInvalidArgument(status) && calls.total_reads() == 0 && calls.total_writes() == 0,
        "A set that is neither all readers nor all writers must be refused: " + status.ToString());
    require(scratch_removed(game), "A refused set must leave no scratch directory");
  }
  {
    // Chapters whose metadata cannot be read leave the stills untagged and usable.
    const fs::path game = fixture.make_game("metadata-unavailable");
    Calls calls;
    const auto status = configure_stitching(
        game.string(), make_inputs(pairs, calls, kEveryPair, {game / "gone-left.mp4", game / "gone-right.mp4"}));
    require(
        exhausted_candidates(status, pairs.size() + 1),
        "Unreadable camera metadata must not stop calibration: " + status.ToString());
    const auto attempts = fixture.take_attempts();
    require(
        !attempts.empty() && attempts[0].left_bytes.find("eXIf") == std::string::npos,
        "A still without readable metadata must reach Hugin untagged");
  }
  {
    // Cancelled before anything is read.
    const fs::path game = fixture.make_game("cancelled-early");
    Calls calls;
    const auto status =
        configure_stitching(game.string(), make_inputs(pairs, calls, kEveryPair), {}, [] { return true; });
    require(absl::IsCancelled(status) && calls.total_reads() == 0, "Cancellation must stop before the first download");
    require(scratch_removed(game), "A cancelled calibration must remove its scratch directory");
  }
  {
    // Cancelled while frames are being read and matched.
    const fs::path game = fixture.make_game("cancelled-midway");
    Calls calls;
    const auto status = configure_stitching(
        game.string(), make_inputs(pairs, calls, kEveryPair), {}, [&calls] { return calls.total_reads() >= 3; });
    require(absl::IsCancelled(status), "Cancellation during the downloads must be reported: " + status.ToString());
    require(calls.total_reads() < 6, "Cancellation must stop the remaining downloads");
    require(fixture.take_attempts().empty() && scratch_removed(game), "A cancelled calibration must not reach Hugin");
  }
  {
    // A frame that cannot be read ends calibration with the reader's own error.
    const fs::path game = fixture.make_game("reader-fails");
    Calls calls;
    auto inputs = make_inputs(pairs, calls, kEveryPair);
    inputs[1].right_reader = [] { return absl::StatusOr<cv::Mat>(absl::DataLossError("frame is gone")); };
    const auto status = configure_stitching(game.string(), inputs);
    require(absl::IsDataLoss(status) && status.message() == "frame is gone", "A reader's failure must be returned");
    require(calls.reads[2][0] == 0, "No frame is read after one that failed");
    require(fixture.take_attempts().empty() && scratch_removed(game), "A failed download must not reach Hugin");
  }
  for (const bool every_still : {false, true}) {
    // A reader that returns no image is refused before the frame is matched or encoded.
    YAML::Node config;
    const std::string name = every_still ? "reader-gives-nothing-inspection" : "reader-gives-nothing";
    const fs::path game = fixture.make_game(name, {}, &config);
    if (every_still)
      reserve(config, name, pairs.size());
    write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
    Calls calls;
    auto inputs = make_inputs(pairs, calls, kEveryPair);
    inputs[1].left_reader = [] { return absl::StatusOr<cv::Mat>(cv::Mat()); };
    if (every_still)
      ::setenv("HSTREAM_STITCH_CALIBRATION_INSPECTION", "1", 1);
    const auto status = configure_stitching(game.string(), inputs, every_still ? name : "");
    ::unsetenv("HSTREAM_STITCH_CALIBRATION_INSPECTION");
    require(
        absl::IsFailedPrecondition(status) && status.message() == "Calibration image reader returned no image",
        "A reader that returns no image must be refused: " + status.ToString());
    require(calls.reads[1][1] == 0, "No frame is read after one that came back empty");
    require(fixture.take_attempts().empty() && scratch_removed(game), "An empty frame must not reach Hugin");
  }
  {
    // So does a writer's, and the writers after it are not called.
    const fs::path game = fixture.make_game("writer-fails");
    Calls calls;
    auto inputs = make_inputs(pairs, calls, {});
    inputs[1].left = [](const fs::path&) { return absl::InternalError("PNG writer failed"); };
    const auto status = configure_stitching(game.string(), inputs);
    require(absl::IsInternal(status) && status.message() == "PNG writer failed", "A writer's failure must be returned");
    require(
        calls.writes[0][0] == 1 && calls.writes[0][1] == 1 && calls.writes[1][1] == 0 && calls.writes[2][0] == 0,
        "Writers run in turn and stop at the first failure");
  }
  for (const bool every_still : {false, true}) {
    // A still that cannot be encoded fails as the writer did. The last frame
    // read takes away write access to the scratch directory, which root keeps.
    if (::geteuid() == 0)
      break;
    YAML::Node config;
    const fs::path game = fixture.make_game(every_still ? "encode-fails-inspection" : "encode-fails", {}, &config);
    if (every_still)
      reserve(config, "encode-fails", pairs.size());
    write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
    Calls calls;
    auto inputs = make_inputs(pairs, calls, kEveryPair);
    fs::path scratch;
    const auto lock_scratch = [&scratch, &game] {
      for (const auto& entry : fs::directory_iterator(game / "_hockeymon"))
        if (entry.path().filename().string().rfind("hstream-calibration-input-", 0) == 0)
          scratch = entry.path();
      ::chmod(scratch.c_str(), 0500);
    };
    const cv::Mat frame = pairs[every_still ? 0 : 2][every_still ? 0 : 1];
    (every_still ? inputs[0].left_reader : inputs[2].right_reader) = [lock_scratch, frame] {
      lock_scratch();
      return absl::StatusOr<cv::Mat>(frame.clone());
    };
    if (every_still)
      ::setenv("HSTREAM_STITCH_CALIBRATION_INSPECTION", "1", 1);
    const auto status = configure_stitching(game.string(), inputs, every_still ? "encode-fails" : "");
    ::unsetenv("HSTREAM_STITCH_CALIBRATION_INSPECTION");
    if (!scratch.empty() && fs::exists(scratch)) {
      ::chmod(scratch.c_str(), 0700);
      fs::remove_all(scratch);
    }
    require(
        absl::IsFailedPrecondition(status) && status.message() == "Unable to write image to file",
        "A still that cannot be written must fail as the writer did: " + status.ToString());
    require(fixture.take_attempts().empty(), "A failed encode must not reach Hugin");
  }
}

// A solve carried to publication. Matched from memory, it still holds the two
// frames its stills were encoded from, and its renderer takes those: no still
// is decoded for the render. The generation is the one the same frames publish
// through the writers and the files, byte for byte, for 16-bit frames and for
// 8-bit frames with their alpha channel. `handed` is false for frames of a
// kind no reader is to return, 16-bit with alpha: the matcher takes them, the
// solve waits for their stills, and the renderer decodes those as it does for
// the files. nona and enblend, which a renderer that was handed such a frame
// would leave the render to, fail here.
void test_render_takes_the_frames_the_solve_holds(
    Fixture& fixture,
    const std::vector<Pair>& pairs,
    const std::string& depth,
    bool handed = true) {
  PublishingTools tools(
      fixture.root / ("publishing-tools-" + depth), {{"HM_NONA", "exit 7\n"}, {"HM_ENBLEND", "exit 7\n"}});
  const fs::path held = fixture.make_game("render-held-" + depth, kGopro);
  const fs::path decoded = fixture.make_game("render-decoded-" + depth, kGopro);
  for (const fs::path& game : {held, decoded}) {
    Calls calls;
    const bool from_memory = game == held;
    CapturedStdout capture(fixture.root / (game.filename().string() + ".stdout"));
    const auto status = configure_stitching(
        game.string(),
        make_inputs(
            pairs,
            calls,
            from_memory ? kEveryPair : std::set<size_t>{},
            {game / "left.mp4", game / "right.mp4"},
            from_memory ? std::set<size_t>{} : kEveryPair));
    const std::string output = capture.take();
    check(status);
    require(
        count_records(output, "step=render-native") == 1,
        depth + ": the solve must render in process, " + (from_memory ? "from memory" : "from the files"));
    require(
        count_records(output, "step=render-decode") == (from_memory && handed ? 0u : 2u),
        from_memory ? depth + ": a solve must hand its renderer exactly the frames a reader is to return"
                    : depth + ": a solve from files decodes both stills for the render");
    // Such a solve's attempt starts on stand-ins. Any other waits for its stills first.
    require(
        (count_records(output, "step=frame-stage ms=") == (from_memory && handed ? 2u : 1u)) &&
            (count_records(output, "detail=stand-ins") == (from_memory && handed ? 1u : 0u)),
        depth + ": only an attempt on frames a reader is to return starts on stand-ins");
    require(scratch_removed(game), "The scratch stills must not outlive calibration");
  }
  require_same_generation(decoded, held, depth + " frames handed to the renderer");
  if (fixture.tags(kGopro))
    require(
        read_file(held / "_hockeymon/left.png").find("eXIf") != std::string::npos,
        "The published still must carry its EXIF");
}

// One solve of a game, from memory or through the writers and the files.
struct Solved {
  absl::Status status;
  // stdout: the timing and progress records.
  std::string output;
  // std::clog.
  std::string log;
};
// `renderer` is the one the caller names, as the stitcher names the configurator's. Without one
// the solve reads the game's own configuration and then the baseline.
Solved solve(
    Fixture& fixture,
    const fs::path& game,
    const std::vector<Pair>& pairs,
    bool from_memory,
    const std::string& owner = {},
    const std::function<bool()>& cancelled = {},
    const std::optional<CanvasRenderer>& renderer = std::nullopt) {
  Calls calls;
  Solved solved;
  CapturedLog log;
  CapturedStdout capture(fixture.root / (game.filename().string() + ".stdout"));
  solved.status = configure_stitching(
      game.string(),
      make_inputs(
          pairs,
          calls,
          from_memory ? kEveryPair : std::set<size_t>{},
          {game / "left.mp4", game / "right.mp4"},
          from_memory ? std::set<size_t>{} : kEveryPair),
      owner,
      cancelled,
      /*max_output_width=*/0,
      /*captured_frame_selection_fingerprint=*/{},
      /*materialize_selected_frames_only=*/false,
      renderer);
  solved.output = capture.take();
  solved.log = log.take();
  return solved;
}

int64_t modified_ns(const fs::path& path) {
  struct stat status{};
  require(::stat(path.c_str(), &status) == 0, "Cannot inspect " + path.string());
  return static_cast<int64_t>(status.st_mtim.tv_sec) * 1000000000 + status.st_mtim.tv_nsec;
}

// A solve from memory does not wait for its stills. Here ExifTool does not
// tag a still until the attempt's panorama is being written, and the solve
// gets there: the project is made, optimized and rendered before either still
// is tagged, because pto_gen and the optimizer read stand-ins and the renderer
// takes the frames. Publication waits for the stills, and what it publishes is
// the generation the files publish, byte for byte, with the stills no newer
// than the project that was made of them.
void test_attempt_runs_while_its_stills_are_written(Fixture& fixture, const std::vector<Pair>& pairs) {
  if (!fixture.tags(kTagged))
    return;
  // The chapters ExifTool reads are the size of the test's frames, which the check of a
  // published generation against its recording asks for.
  PublishingTools tools(fixture.root / "handoff-tools");
  const fs::path reference = fixture.make_game("handoff-reference", kTagged);
  check(solve(fixture, reference, pairs, false).status);
  require(take(is_stitching_configured(reference.string())), "The reference generation must load");

  const fs::path game = fixture.make_game("handoff", kTagged);
  TaggingExifTool exiftool(
      fixture.root / "handoff-exiftool", "until:" + (game / "_hockeymon/hstream-stitch-*/panorama.tif").string(), "");
  const Solved solved = solve(fixture, game, pairs, true);
  check(solved.status);
  // Both stills waited for the panorama, and it came: neither gave up after its half minute.
  size_t waited = 0, gave_up = 0;
  for (const auto& entry : fs::directory_iterator(exiftool.log)) {
    waited += entry.path().extension() == ".waiting";
    gave_up += entry.path().extension() == ".gave-up";
  }
  require(
      waited == 2 && gave_up == 0 && still_tagged_at(solved.output) != std::string::npos,
      "The project must be made, optimized and rendered while the stills are not yet tagged");
  require(
      record_at(solved.output, "step=frame-exif-write", ".stand-in.png") < record_at(solved.output, "step=tool"),
      "The stand-ins must carry their EXIF before pto_gen reads them");
  require(count_records(solved.output, "step=render-decode") == 0, "The render must take the frames, not the stills");
  // Once for the stand-ins, and once more for the stills when they are complete.
  require(
      count_records(solved.output, "detail=pto-gen") == 2, "pto_gen must be asked again once the stills are complete");
  require(solved.log.find("did not serve") == std::string::npos, "Stand-ins of these stills must serve: " + solved.log);
  require_same_generation(reference, game, "A solve that did not wait for its stills");
  // The dependency check takes a still newer than the project for one that was replaced.
  for (const char* still : {"left.png", "right.png"})
    require(
        modified_ns(game / "_hockeymon" / still) <= modified_ns(game / "_hockeymon/hm_project.pto"),
        std::string(still) + " must not be newer than the project made of it");
  require(take(is_stitching_configured(game.string())), "The published generation must load");
  require(scratch_removed(game) && staging_removed(game), "The solve must leave no scratch behind");
}

// The stitch artifact lock of a game, taken as another process takes it, for as long as this lives.
class StitchLock {
 public:
  explicit StitchLock(const fs::path& game)
      : descriptor_(::open((game / "_hockeymon/.hstream-stitch.lock").c_str(), O_RDWR | O_CLOEXEC)) {
    if (descriptor_ < 0)
      return;
    held_ = ::flock(descriptor_, LOCK_EX | LOCK_NB) == 0;
    waited_ = !held_ && errno == EWOULDBLOCK;
    while (waited_ && !held_) {
      held_ = ::flock(descriptor_, LOCK_EX) == 0;
      if (!held_ && errno != EINTR)
        return;
    }
  }
  StitchLock(const StitchLock&) = delete;
  StitchLock& operator=(const StitchLock&) = delete;
  ~StitchLock() {
    if (descriptor_ >= 0)
      ::close(descriptor_);
  }
  bool held() const {
    return held_;
  }
  // Whether another holder made this wait for it.
  bool waited() const {
    return waited_;
  }

 private:
  int descriptor_;
  bool held_ = false;
  bool waited_ = false;
};

// A published still as stat gives it: how many names it has, which file it is and when it last changed.
struct StillState {
  uint64_t names = 0;
  uint64_t file = 0;
  int64_t changed_ns = 0;
  bool operator==(const StillState& other) const {
    return names == other.names && file == other.file && changed_ns == other.changed_ns;
  }
};
std::array<StillState, 2> published_stills(const fs::path& game) {
  std::array<StillState, 2> stills;
  for (size_t camera = 0; camera < stills.size(); ++camera) {
    struct stat status{};
    if (::stat((game / "_hockeymon" / (camera == 0 ? "left.png" : "right.png")).c_str(), &status) == 0)
      stills[camera] = {
          static_cast<uint64_t>(status.st_nlink),
          static_cast<uint64_t>(status.st_ino),
          static_cast<int64_t>(status.st_ctim.tv_sec) * 1000000000 + status.st_ctim.tv_nsec};
  }
  return stills;
}

// Whether an attempt has its staging directory in the game. Asked from a second thread, so it never throws.
bool attempt_is_staged(const fs::path& game) {
  std::error_code error;
  for (fs::directory_iterator entry(game / "_hockeymon", error), end; !error && entry != end; entry.increment(error))
    if (entry->path().filename().string().rfind("hstream-stitch-", 0) == 0)
      return true;
  return false;
}

// Nothing changes a published file once the transaction that published it has let the stitch
// lock go. A captured still goes into its generation as a second name of the scratch file, so
// the scratch name has to be gone by then: removed afterwards, with the scratch directory, it
// would take a name from a published still, and move its change time, under a reader that holds
// the lock. Here a reader queues on the lock while the attempt has it. From the moment it gets
// the lock each still has one name and keeps its change time, through the rest of the solve and
// after it, and what the generation recorded of its files is what they are.
void test_published_stills_are_final_when_the_lock_is_released(Fixture& fixture, const std::vector<Pair>& pairs) {
  PublishingTools tools(fixture.root / "final-stills-tools");
  const fs::path game = fixture.make_game("final-stills", kGopro);
  std::atomic<bool> returned{false};
  bool queued = false, bound = false;
  std::array<StillState, 2> at_release, while_held;
  std::thread reader([&] {
    // An attempt holds the lock for as long as its staging directory is there.
    while (!returned && !attempt_is_staged(game))
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (returned)
      return;
    const StitchLock lock(game);
    queued = lock.held() && lock.waited();
    at_release = published_stills(game);
    bound = stitch_artifact_snapshot_generation_id_locked(game).ok();
    // A scratch name that went after the lock would go about now.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    while_held = published_stills(game);
  });
  const Solved solved = solve(fixture, game, pairs, true);
  returned = true;
  reader.join();
  check(solved.status);
  require(queued, "The fixture's reader must queue on the stitch lock while the attempt holds it");
  require(
      count_records(solved.output, "detail=linked") == 1,
      "The fixture's stills must go into the generation as second names of the scratch stills");
  const auto after = published_stills(game);
  for (size_t camera = 0; camera < after.size(); ++camera) {
    const std::string still = camera == 0 ? "left.png" : "right.png";
    require(
        at_release[camera].names == 1,
        still + " had " + std::to_string(at_release[camera].names) +
            " names when the transaction that published it let the stitch lock go");
    require(
        while_held[camera] == at_release[camera] && after[camera] == at_release[camera],
        still + " changed after the transaction that published it had let the stitch lock go");
  }
  const StitchLock lock(game);
  require(
      bound && lock.held() && stitch_artifact_snapshot_generation_id_locked(game).ok(),
      "What a generation recorded of its files must be what stat gives, when the lock goes and after the solve");
  require(scratch_removed(game) && staging_removed(game), "The solve must leave no scratch behind");
}

// What a prompt's dialog finds in the staging directory a solve names for it.
struct PromptVisit {
  std::string left;
  std::string right;
  // How many of the two stills there are files of the solve's scratch directory under a second name.
  int linked = 0;
  bool answered = false;
};

// Whether `still` is one of the files in a scratch directory of calibration's beside `staging`.
bool is_a_scratch_still(const fs::path& still, const fs::path& staging) {
  struct stat staged{};
  if (::stat(still.c_str(), &staged) != 0)
    return false;
  for (const auto& directory : fs::directory_iterator(staging.parent_path())) {
    if (directory.path().filename().string().rfind("hstream-calibration-input-", 0) != 0)
      continue;
    for (const auto& entry : fs::directory_iterator(directory.path())) {
      struct stat scratch{};
      if (::stat(entry.path().c_str(), &scratch) == 0 && scratch.st_ino == staged.st_ino &&
          scratch.st_dev == staged.st_dev)
        return true;
    }
  }
  return false;
}

// Answers a solve's prompt as the desktop does: waits for the record that
// announces it in the solve's captured output, reads the two stills in the
// staging directory the record names, and leaves `answer` there.
void answer_prompt(
    const fs::path& output,
    const std::string& record,
    const std::string& response,
    const std::string& answer,
    const std::atomic<bool>& stop,
    PromptVisit* visit) {
  const std::string marker = record + " status=ready directory-hex=";
  while (!stop) {
    const std::string text = read_file(output);
    const size_t at = text.find(marker);
    const size_t end = at == std::string::npos ? at : text.find('\n', at);
    if (end == std::string::npos) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
    const std::string hex = text.substr(at + marker.size(), end - at - marker.size());
    std::string directory;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
      directory.push_back(static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    visit->left = read_file(fs::path(directory) / "left.png");
    visit->right = read_file(fs::path(directory) / "right.png");
    for (const char* still : {"left.png", "right.png"})
      visit->linked += is_a_scratch_still(fs::path(directory) / still, directory);
    write_file(fs::path(directory) / (response + ".writing"), answer);
    fs::rename(fs::path(directory) / (response + ".writing"), fs::path(directory) / response);
    visit->answered = true;
    return;
  }
}

// Whatever opens a still finds it complete, with its EXIF: the solve waits for
// its stills before nona runs, whether nona was asked for, the renderer
// declined or Auto Crop wants its preview, before an OpenCV mapping backend
// decodes them, and before a leveling or a crop prompt is announced. The stills
// are slow to tag here, so a solve that did not wait would hand over the
// stand-ins or an untagged still.
void test_attempt_waits_for_its_stills_before_they_are_read(Fixture& fixture, const std::vector<Pair>& pairs) {
  if (!fixture.tags(kGopro))
    return;
  // What the files publish: the stills every reader below has to find.
  fs::path reference;
  {
    PublishingTools tools(fixture.root / "readers-reference-tools");
    reference = fixture.make_game("readers-reference", kGopro);
    check(solve(fixture, reference, pairs, false).status);
  }
  const std::string left = read_file(reference / "_hockeymon/left.png");
  const std::string right = read_file(reference / "_hockeymon/right.png");
  require(tagged_as(left, frame_seconds(2, 0), true), "The reference still must carry the EXIF of its frame");
  TaggingExifTool exiftool(fixture.root / "readers-exiftool", "1", "");

  // nona keeps what it finds, by what it was asked for, and fails. Asked for the maps, that ends
  // the solve where it is. It then runs as one process a camera, both at once, so each keeps its
  // own copies. Asked for Auto Crop's preview, the solve goes on with the full canvas.
  const std::string nona =
      "case \"$*\" in *crop-preview*) asked=preview ;; *) asked=maps ;; esac\n"
      "cp left.png \"$HM_TEST_TOOLS_LOG/$$.$asked-left\"\n"
      "cp right.png \"$HM_TEST_TOOLS_LOG/$$.$asked-right\"\nexit 7\n";
  struct Nona {
    const char* name;
    bool asked_for;
    bool crop_preview;
  };
  for (const Nona& test :
       {Nona{"nona-asked-for", true, false},
        Nona{"nona-after-decline", false, false},
        Nona{"nona-crop-preview", false, true}}) {
    const std::string name = test.name;
    std::map<std::string, std::string> scripts{{"HM_NONA", nona}};
    if (!test.asked_for && !test.crop_preview)
      scripts["HM_PANO_TRAFO"] = "cat > /dev/null\nexit 4\n";
    PublishingTools tools(fixture.root / (name + "-tools"), scripts);
    YAML::Node config;
    const fs::path game = fixture.make_game(name, kGopro, &config);
    config["stitching"]["projection_framing"]["auto_crop"] = test.crop_preview;
    // Asked for with the setting, in the game's own configuration: this solve's caller names no
    // renderer, so the solve reads it there.
    if (test.asked_for)
      config["stitching"]["canvas_renderer"] = "hugin";
    write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
    const Solved solved = solve(fixture, game, pairs, true);
    require(
        absl::IsInternal(solved.status) && solved.status.message().find("exit code 7") != std::string::npos,
        name + ": the solve must end with nona's failure: " + solved.status.ToString());
    // A content crop is nona's and enblend's, like a render that was asked of them.
    require(
        (count_records(solved.output, "step=render-transform") == 0) == (test.asked_for || test.crop_preview),
        name + ": the renderer must run exactly when the maps are not nona's from the start");
    size_t maps = 0, previews = 0;
    for (const auto& entry : fs::directory_iterator(tools.log)) {
      const std::string kept = entry.path().extension().string();
      const bool is_left = kept == ".maps-left" || kept == ".preview-left";
      if (!is_left && kept != ".maps-right" && kept != ".preview-right")
        continue;
      ++(kept.rfind(".maps", 0) == 0 ? maps : previews);
      require(
          read_file(entry.path()) == (is_left ? left : right),
          name + ": nona must find the complete stills, with their EXIF, for " + kept.substr(1));
    }
    require(maps >= 2, name + ": nona must have run");
    require(
        previews == (test.crop_preview ? 2u : 0u) &&
            (solved.log.find("Panorama crop preview unavailable") != std::string::npos) == test.crop_preview,
        name + ": nona must be asked for a preview exactly when Auto Crop is on");
    require(!fs::exists(game / "_hockeymon/left.png"), name + ": nothing may be published");
    require(scratch_removed(game) && staging_removed(game), name + ": the solve must leave no scratch behind");
  }

  // An OpenCV mapping backend decodes both stills itself. enblend fails here, and the hard seam
  // that is then allowed needs none, so the two solves publish everything but a panorama. What
  // the solve from memory publishes is what the files publish.
  {
    PublishingTools tools(fixture.root / "opencv-backend-tools", {{"HM_ENBLEND", "exit 9\n"}});
    ScopedEnvironment hard_seam{{"HM_ALLOW_HARD_SEAM_FALLBACK", "1"}};
    std::array<fs::path, 2> games;
    for (const bool from_memory : {false, true}) {
      const std::string name = std::string("opencv-backend-") + (from_memory ? "memory" : "files");
      YAML::Node config;
      games[from_memory] = fixture.make_game(name, kGopro, &config);
      config["stitching"]["mapping_backend"] = "opencv-magsac";
      config["stitching"]["projection"] = "rectilinear";
      write_file(games[from_memory] / "_hockeymon/config.yaml", YAML::Dump(config));
      const Solved solved = solve(fixture, games[from_memory], pairs, from_memory);
      check(solved.status);
      require(
          count_records(solved.output, "step=frame-await") == (from_memory ? 1u : 0u) &&
              solved.log.find("did not serve") == std::string::npos,
          name + ": only the solve from memory starts on stand-ins, and they must serve: " + solved.log);
      require(scratch_removed(games[from_memory]) && staging_removed(games[from_memory]), name + ": scratch is left");
    }
    for (const char* file : kPublished) {
      const std::string from_files = read_file(games[0] / "_hockeymon" / file);
      require(
          from_files.empty() == (std::string(file) == "panorama.tif"),
          std::string("opencv-backend: the solve from files must publish all but a panorama: ") + file);
      require(
          from_files == read_file(games[1] / "_hockeymon" / file),
          std::string("opencv-backend: ") + file + " differs between the files and memory");
    }
    require(
        read_file(games[1] / "_hockeymon/left.png") == left && read_file(games[1] / "_hockeymon/right.png") == right,
        "opencv-backend: the stills must be published complete, with their EXIF");
  }

  // The two prompts, each on its own and answered without a change.
  struct Prompt {
    const char* name;
    const char* flow;
    const char* record;
    const char* response;
    const char* answer;
  };
  for (const Prompt& prompt :
       {Prompt{"leveling", "HSTREAM_RINK_LEVELING_FLOW", "HSTREAM_RINK_LEVELING", ".rink-leveling-response", "skip\n"},
        Prompt{
            "crop",
            "HSTREAM_PROJECTION_CROP_FLOW",
            "HSTREAM_PROJECTION_CROP",
            ".projection-crop-response",
            "use 0 0 1 0 1\n"}}) {
    PublishingTools tools(fixture.root / (std::string(prompt.name) + "-prompt-tools"));
    ScopedEnvironment flow{{prompt.flow, "1"}};
    YAML::Node config;
    const std::string owner = std::string(prompt.name) + "-prompt";
    const fs::path game = fixture.make_game(owner, kGopro, &config);
    reserve(config, owner, pairs.size());
    write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
    std::atomic<bool> stop{false};
    PromptVisit visit;
    std::thread dialog([&] {
      answer_prompt(fixture.root / (owner + ".stdout"), prompt.record, prompt.response, prompt.answer, stop, &visit);
    });
    const Solved solved = solve(fixture, game, pairs, true, owner);
    stop = true;
    dialog.join();
    check(solved.status);
    require(visit.answered, std::string(prompt.name) + ": the solve must announce its prompt");
    require(
        visit.left == left && visit.right == right,
        std::string(prompt.name) + ": the dialog must find the complete stills, with their EXIF");
    // Written once: what the dialog reads, and what is published, is the scratch still itself.
    require(
        visit.linked == 2,
        std::string(prompt.name) + ": the stills must be staged as second names of the scratch stills, not as copies");
    require_same_generation(reference, game, std::string("A solve with a ") + prompt.name + " prompt");
    require(scratch_removed(game) && staging_removed(game), "The solve must leave no scratch behind");
  }
}

// A solve renders with the renderer its caller names, whatever the game's own configuration
// says. The stitcher is such a caller: it names what the configurator resolved from every layer,
// and the game's file is only one of those, under the command line. Each game here is solved by
// a caller that names the renderer the game does not: a game without the key, which would get
// the baseline's, and a game that names each of the two. nona leaves a note and fails, so a
// solve that is given to nona ends there, and a solve that renders in process never runs it and
// publishes.
void test_a_solve_renders_with_the_renderer_its_caller_names(Fixture& fixture, const std::vector<Pair>& pairs) {
  struct Case {
    const char* name;
    // stitching.canvas_renderer in the game's configuration, or null for a game without the key.
    const char* named;
    // The renderer of that game's solve when its caller names none.
    CanvasRenderer games;
  };
  for (const Case& test :
       {Case{"none", nullptr, take(read_canvas_renderer(YAML::Node()))},
        Case{"native", "native", CanvasRenderer::kNative},
        Case{"hugin", "hugin", CanvasRenderer::kHugin}}) {
    const std::string name = std::string("caller-over-game-") + test.name;
    const CanvasRenderer callers =
        test.games == CanvasRenderer::kNative ? CanvasRenderer::kHugin : CanvasRenderer::kNative;
    PublishingTools tools(
        fixture.root / (name + "-tools"),
        {{"HM_NONA", ": > \"$HM_TEST_TOOLS_LOG/$$.nona\"\nexit 7\n"}, {"HM_ENBLEND", "exit 7\n"}});
    YAML::Node config;
    const fs::path game = fixture.make_game(name, {}, &config);
    // The fixture's configuration is a copy of the baseline, which names a renderer.
    if (test.named)
      config["stitching"]["canvas_renderer"] = test.named;
    else
      config["stitching"].remove("canvas_renderer");
    write_file(game / "_hockeymon/config.yaml", YAML::Dump(config));
    const Solved solved = solve(fixture, game, pairs, true, {}, {}, callers);
    size_t nona_runs = 0;
    for (const auto& entry : fs::directory_iterator(tools.log))
      nona_runs += entry.path().extension() == ".nona";
    if (callers == CanvasRenderer::kHugin) {
      require(
          absl::IsInternal(solved.status) && solved.status.message().find("exit code 7") != std::string::npos,
          name + ": a caller that names nona and enblend must get them, and the solve end with nona's failure: " +
              solved.status.ToString());
      require(
          nona_runs > 0 && count_records(solved.output, "step=render-transform") == 0,
          name + ": nona must run without the in-process renderer being asked");
      require(!fs::exists(game / "_hockeymon/left.png"), name + ": nothing may be published");
    } else {
      require(
          solved.status.ok(),
          name + ": a caller that names the in-process renderer must get it, and the solve publish: " +
              solved.status.ToString());
      require(
          nona_runs == 0 && count_records(solved.output, "step=render-native") == 1,
          name + ": the solve must render in process, without nona");
      require(fs::exists(game / "_hockeymon/panorama.tif"), name + ": the render must be published");
    }
    require(scratch_removed(game) && staging_removed(game), name + ": the solve must leave no scratch behind");
  }
}

// Stand-ins that do not serve cost the attempt, and nothing else: the solve
// says so and starts again from the stills themselves, as it did before it
// had stand-ins. A pto_gen that fails on a stand-in, one whose project depends
// on more of a still than its stand-in holds, and a still that ExifTool could
// not tag when its stand-in was: each time what is published is what the files
// publish.
void test_stand_ins_that_do_not_serve(Fixture& fixture, const std::vector<Pair>& pairs) {
  if (!fixture.tags(kGopro))
    return;
  struct Case {
    const char* name;
    // pto_gen, and how ExifTool tags a still.
    std::string pto_gen;
    const char* still;
    // Renders: one when pto_gen itself turns the stand-ins down, two when its project differs.
    size_t renders;
  };
  const std::string size_of_left = "echo \"#bytes $(wc -c < left.png)\" >> \"$output\"\n";
  const std::string exif_of_left = "echo \"#exif $(grep -c eXIf left.png || true)\" >> \"$output\"\n";
  for (const Case& test :
       {Case{"pto-gen-fails", pto_gen_script("test \"$(wc -c < left.png)\" -gt 2000 || exit 3\n"), "", 1},
        Case{"project-differs", pto_gen_script({}, size_of_left), "", 2},
        Case{"still-untagged", pto_gen_script({}, exif_of_left), "fail", 2}}) {
    const std::string name = std::string("stand-ins-") + test.name;
    PublishingTools tools(fixture.root / (name + "-tools"), {{"HM_PTO_GEN", test.pto_gen}});
    TaggingExifTool exiftool(fixture.root / (name + "-exiftool"), test.still, "");
    const fs::path reference = fixture.make_game(name + "-reference", kGopro);
    check(solve(fixture, reference, pairs, false).status);
    const fs::path game = fixture.make_game(name, kGopro);
    const Solved solved = solve(fixture, game, pairs, true);
    check(solved.status);
    require(
        solved.log.find("Stand-ins for the camera images did not serve") != std::string::npos &&
            solved.log.find("starting again from the images themselves") != std::string::npos,
        name + ": the solve must say that it starts again: " + solved.log);
    require(
        count_records(solved.output, "step=render-native") == test.renders,
        name + ": expected " + std::to_string(test.renders) + " renders");
    require_same_generation(reference, game, name);
    const std::string still = read_file(game / "_hockeymon/left.png");
    require(
        (still.find("eXIf") == std::string::npos) == (std::string(test.still) == "fail"),
        name + ": the published still must be tagged exactly when ExifTool could tag it");
    require(scratch_removed(game) && staging_removed(game), name + ": the solve must leave no scratch behind");
  }

  // A pass that is given up reports nothing, its alignment included. Here the
  // optimizer accepts the pass on the stand-ins and turns down the pass from
  // the stills that replaces it: the solve goes on to the next candidate, as
  // it does when the first attempt from files is turned down, and publishes
  // what that solve publishes.
  const std::string name = "stand-ins-then-rejected";
  const std::string pto_gen = pto_gen_script({}, size_of_left);
  fs::path reference;
  {
    PublishingTools tools(
        fixture.root / (name + "-reference-tools"),
        {{"HM_PTO_GEN", pto_gen}, {"HM_AUTOOPTIMISER", rejecting_optimizer("-lt 1")}});
    reference = fixture.make_game(name + "-reference", kGopro);
    check(solve(fixture, reference, pairs, false).status);
  }
  PublishingTools tools(
      fixture.root / (name + "-tools"), {{"HM_PTO_GEN", pto_gen}, {"HM_AUTOOPTIMISER", rejecting_optimizer("-eq 1")}});
  const fs::path game = fixture.make_game(name, kGopro);
  const Solved solved = solve(fixture, game, pairs, true);
  require(
      solved.status.ok(),
      name +
          ": a pass that was given up must not stop the solve from trying another pair: " + solved.status.ToString());
  require(
      solved.log.find("Stand-ins for the camera images did not serve") != std::string::npos,
      name + ": the fixture must give up the pass on the stand-ins: " + solved.log);
  require_same_generation(reference, game, name);
}

// The installed Hugin tools, where there are any: the four a solve runs while
// its two images are stand-ins. Of an image, pto_gen and autooptimiser read
// what its stand-in holds. A solve from memory with the real pto_gen makes its
// project from the stand-ins, asks pto_gen again once the stills are complete,
// and would say so and start again if the two projects differed in a byte. It
// must not, for either kind of frame, and its project must be the one the
// files give. That project depends on the stills' EXIF, which is what a
// stand-in has to carry: a game without camera metadata gets another. The real
// autooptimiser then gives one answer for the project whether the stand-ins or
// the stills lie beside it, in both modes a solve runs it in. So must
// pano_modify, asked for the game's projection and framing with the arguments
// a solve gives it, and pano_trafo, asked about the project that makes as the
// renderer asks it: nothing compares those two at run time. Returns the tools
// that were not asked, having said so: none where all four are installed.
std::string test_installed_hugin_tools_take_stand_ins(Fixture& fixture) {
  ScopedEnvironment installed;
  installed.Unset("HM_PTO_GEN");
  const auto pto_gen = hm::findExecutable("pto_gen", {"PATH"});
  const auto autooptimiser = hm::findExecutable("autooptimiser", {"PATH"});
  const auto pano_modify = hm::findExecutable("pano_modify", {"PATH"});
  const auto pano_trafo = hm::findExecutable("pano_trafo", {"PATH"});
  if (!pto_gen || !autooptimiser || !fixture.tags(kGopro)) {
    const std::string tools = "pto_gen, autooptimiser, pano_modify and pano_trafo";
    std::cout << "SKIP: the installed " << tools << " were NOT asked about stand-ins ("
              << (fixture.tags(kGopro) ? "hugin-tools is not installed" : "perl is not on PATH") << ")\n";
    return tools;
  }
  if (!pano_modify || !pano_trafo)
    std::cout << "SKIP: the installed pano_modify and pano_trafo were NOT asked about stand-ins (they are not both "
                 "installed)\n";
  for (const int type : {CV_16UC3, CV_8UC4}) {
    const std::string kind = type == CV_16UC3 ? "16-bit" : "8-bit";
    const auto pairs = make_pairs(type, 3);
    // The optimizer keeps the project it is given and the two images beside it, then accepts.
    const std::string keeping_optimizer =
        "if [ ! -e \"$HM_TEST_TOOLS_LOG/hm_project.pto\" ]; then\n"
        "  cp hm_project.pto left.png right.png \"$HM_TEST_TOOLS_LOG/\"\nfi\n" +
        std::string(kAcceptingOptimizer);
    std::array<fs::path, 3> games;
    std::array<fs::path, 3> logs;
    const char* const names[] = {"files", "memory", "untagged"};
    for (size_t flow = 0; flow < games.size(); ++flow) {
      const std::string name = "installed-" + kind + "-" + names[flow];
      PublishingTools tools(fixture.root / (name + "-tools"), {{"HM_AUTOOPTIMISER", keeping_optimizer}});
      logs[flow] = tools.log;
      games[flow] = fixture.make_game(name, flow == 2 ? Game{} : kGopro);
      const Solved solved = solve(fixture, games[flow], pairs, flow != 0);
      check(solved.status);
      if (flow == 0)
        continue;
      require(
          solved.log.find("did not serve") == std::string::npos,
          kind + ": the installed pto_gen made another project from the stills than from their stand-ins");
      require(
          count_records(solved.output, "detail=pto_gen") == 2,
          kind + ": pto_gen must be asked for the stand-ins and again for the stills");
    }
    require_same_generation(games[0], games[1], kind + " frames with the installed pto_gen");
    require(
        read_file(games[1] / "_hockeymon/hm_project.pto") != read_file(games[2] / "_hockeymon/hm_project.pto"),
        kind + ": the fixture's EXIF must matter to pto_gen, or a stand-in without it would pass too");
    require(
        is_stand_in(read_file(logs[1] / "left.png")) && !is_stand_in(read_file(logs[0] / "left.png")),
        kind + ": the optimizer must have been handed stand-ins from memory and stills from the files");

    // autooptimiser, beside the stand-ins and beside the stills, in each mode a solve asks it in:
    // -a for a game without per-camera optics whose lens fit is automatic, -p for any other.
    for (const std::string mode : {"-a", "-p"}) {
      std::array<std::string, 2> optimized;
      std::array<std::string, 2> said;
      for (size_t with_stills = 0; with_stills < 2; ++with_stills) {
        const fs::path directory =
            fixture.root / ("installed-" + kind + mode + (with_stills ? "-stills" : "-stand-ins"));
        fs::create_directories(directory);
        fs::copy_file(logs[1] / "hm_project.pto", directory / "hm_project.pto");
        for (const char* still : {"left.png", "right.png"})
          fs::copy_file(with_stills ? games[1] / "_hockeymon" / still : logs[1] / still, directory / still);
        const int exit_code = hm::run_command(
            {*autooptimiser, mode, "-l", "-s", "-q", "-o", "optimized.pto", "hm_project.pto"},
            directory.string(),
            {{"LC_ALL", "C"}, {"PATH", std::getenv("PATH")}},
            [&](const std::string& error, const std::string& output) { said[with_stills] += error + "\n" + output; });
        require(exit_code == 0, kind + ": the installed autooptimiser " + mode + " failed: " + said[with_stills]);
        optimized[with_stills] = read_file(directory / "optimized.pto");
      }
      require(
          !optimized[0].empty() && optimized[0] == optimized[1] && said[0] == said[1],
          kind + ": the installed autooptimiser " + mode +
              " must give one answer beside the stand-ins and beside the stills");
    }

    // pano_modify, with the arguments a solve gives it for this game's projection and framing, on
    // the project the solve kept; then pano_trafo, as the renderer asks it, about both cameras of
    // the project pano_modify wrote: a few points across its canvas.
    if (!pano_modify || !pano_trafo)
      continue;
    const auto choices =
        take(read_stitching_backend_choices(YAML::LoadFile((games[1] / "_hockeymon/config.yaml").string())));
    const auto projection = take(
        HuginProject::ProjectionPanoModifyArguments(
            take(ParseStitchProjection(choices.projection)),
            choices.projection_parameters,
            choices.projection_framing,
            "projected.pto",
            "hm_project.pto"));
    std::array<std::string, 2> projected;
    std::array<std::string, 2> said;
    std::array<std::string, 2> transformed;
    for (size_t with_stills = 0; with_stills < 2; ++with_stills) {
      const fs::path directory =
          fixture.root / ("installed-" + kind + "-projection" + (with_stills ? "-stills" : "-stand-ins"));
      fs::create_directories(directory);
      fs::copy_file(logs[1] / "hm_project.pto", directory / "hm_project.pto");
      for (const char* still : {"left.png", "right.png"})
        fs::copy_file(with_stills ? games[1] / "_hockeymon" / still : logs[1] / still, directory / still);
      std::vector<std::string> command{*pano_modify};
      command.insert(command.end(), projection.begin(), projection.end());
      const int exit_code = hm::run_command(
          command,
          directory.string(),
          {{"LC_ALL", "C"}, {"PATH", std::getenv("PATH")}},
          [&](const std::string& error, const std::string& output) { said[with_stills] += error + "\n" + output; });
      require(exit_code == 0, kind + ": the installed pano_modify failed: " + said[with_stills]);
      projected[with_stills] = read_file(directory / "projected.pto");
      const auto canvas = take(HuginProject::ParseCanvasSize(projected[with_stills]));
      std::vector<cv::Point> panorama;
      for (int row = 0; row < 5; ++row)
        for (int column = 0; column < 5; ++column)
          panorama.emplace_back(
              static_cast<int>(column * (canvas.first - 1) / 4), static_cast<int>(row * (canvas.second - 1) / 4));
      const auto transform = PanoTrafoTransform(*pano_trafo, directory / "projected.pto");
      std::ostringstream coordinates;
      coordinates.precision(17);
      bool reached = false;
      for (int camera = 0; camera < 2; ++camera) {
        std::vector<cv::Point2d> source;
        check(transform(camera, panorama, &source));
        require(source.size() == panorama.size(), kind + ": the installed pano_trafo must answer for every point");
        for (const cv::Point2d& point : source) {
          reached = reached || (std::isfinite(point.x) && std::isfinite(point.y));
          coordinates << point.x << ' ' << point.y << '\n';
        }
      }
      require(reached, kind + ": the installed pano_trafo must reach a camera from the fixture's canvas");
      transformed[with_stills] = coordinates.str();
    }
    require(
        !projected[0].empty() && projected[0] != read_file(logs[1] / "hm_project.pto") &&
            projected[0] == projected[1] && said[0] == said[1],
        kind + ": the installed pano_modify must give one answer beside the stand-ins and beside the stills");
    require(
        transformed[0] == transformed[1],
        kind + ": the installed pano_trafo must give one answer beside the stand-ins and beside the stills");
  }
  return pano_modify && pano_trafo ? "" : "pano_modify and pano_trafo";
}

// A still that cannot be encoded ends the solve with the encoder's failure,
// whatever its attempt made of the stand-ins meanwhile: a project that was
// optimized and rendered, or an alignment that the optimizer turned down, which
// for a solve of one pair is the last thing it tries. Nothing is published.
// The last frame read puts a directory where the left still of the pair the
// solve reads belongs.
void test_a_still_that_cannot_be_encoded_ends_the_solve(Fixture& fixture, const std::vector<Pair>& three) {
  for (const bool accepted : {true, false}) {
    const std::string name = accepted ? "encode-fails-rendered" : "encode-fails-rejected";
    // Of three pairs the solve reads pair 2, which has the most matches. Alone it is pair 0.
    const std::vector<Pair> pairs = accepted ? three : std::vector<Pair>{three[2]};
    const size_t read = pairs.size() - 1;
    std::optional<PublishingTools> tools;
    if (accepted)
      tools.emplace(fixture.root / (name + "-tools"));
    const fs::path game = fixture.make_game(name);
    Calls calls;
    auto inputs = make_inputs(pairs, calls, kEveryPair, {game / "left.mp4", game / "right.mp4"}, {});
    const cv::Mat frame = pairs[read][1];
    inputs[read].right_reader = [&game, frame, read] {
      for (const auto& entry : fs::directory_iterator(game / "_hockeymon"))
        if (entry.path().filename().string().rfind("hstream-calibration-input-", 0) == 0)
          fs::create_directory(entry.path() / still_name("left", read));
      return absl::StatusOr<cv::Mat>(frame.clone());
    };
    CapturedStdout capture(fixture.root / (name + ".stdout"));
    const auto status = configure_stitching(game.string(), inputs);
    const std::string output = capture.take();
    require(
        absl::IsFailedPrecondition(status) && status.message() == "Unable to write image to file",
        name + ": a still that cannot be encoded must fail the solve as it did: " + status.ToString());
    // The attempt ran on the stand-ins.
    require(
        count_records(output, "step=render-native") == (accepted ? 1u : 0u) &&
            fixture.take_attempts().size() == (accepted ? 0u : 1u),
        name + ": the fixture must fail a still whose attempt has run");
    require(!fs::exists(game / "_hockeymon/left.png"), name + ": a solve without its stills must publish nothing");
    require(scratch_removed(game) && staging_removed(game), name + ": the failed solve must leave no scratch behind");
  }
}

// What this binary's cv::imwrite, at the end of this file, does to the scratch stills of one game
// while g_encoder_fault points here. The left still's encoder throws, as it would without memory.
// The right still's holds its write until the attempt that runs meanwhile has been to its
// optimizer, which turns it down, and then watches for two seconds whether that attempt's staging
// directory goes while the still is not written yet.
struct EncoderFault {
  // The game's state directory, and where the fixture's optimizer leaves its notes.
  const fs::path state;
  const fs::path attempts;
  std::atomic<int> thrown{0};
  std::atomic<int> held{0};
  std::atomic<bool> attempt_ran{false};
  std::atomic<bool> attempt_ended_first{false};
};
std::atomic<EncoderFault*> g_encoder_fault{nullptr};

// An encoder that throws is the stills' failure, like one that returns it, and the solve does
// not hear of it before the other encoder is over: an attempt that has waited for its stills
// removes its staging directory and returns, and nothing may be writing a still by then. Here
// the left encoder throws at once and the right still is written late. The attempt, which began
// on the stand-ins and was turned down, has to be there still when the right still is written.
void test_an_encoder_that_throws_ends_the_solve_once_both_are_over(Fixture& fixture, const std::vector<Pair>& three) {
  const fs::path game = fixture.make_game("encoder-throws");
  require(fixture.take_attempts().empty(), "No earlier test may leave an attempt's notes behind");
  EncoderFault fault{game / "_hockeymon", fixture.log};
  g_encoder_fault = &fault;
  const Solved solved = solve(fixture, game, std::vector<Pair>{three[2]}, true);
  g_encoder_fault = nullptr;
  const auto attempts = fixture.take_attempts();
  require(
      fault.thrown == 1 && fault.held == 1,
      "Calibration's encoders must write through this binary's cv::imwrite, once for each still: " +
          std::to_string(fault.thrown.load()) + " and " + std::to_string(fault.held.load()));
  require(
      absl::IsInternal(solved.status) && solved.status.message().rfind("Unable to write the camera stills: ", 0) == 0,
      "An encoder that throws must end the solve with the stills' failure: " + solved.status.ToString());
  require(
      fault.attempt_ran && attempts.size() == 1 && is_stand_in(attempts[0].left_bytes) &&
          is_stand_in(attempts[0].right_bytes),
      "The fixture's attempt must run on the stand-ins while the right still is not written yet");
  require(
      !fault.attempt_ended_first,
      "An attempt must not remove its staging directory while a still of its own is being encoded");
  require(count_records(solved.output, "step=frame-encode") == 2, "Both encoders must have run: " + solved.output);
  require(!fs::exists(game / "_hockeymon/left.png"), "A solve without its stills must publish nothing");
  require(scratch_removed(game) && staging_removed(game), "The failed solve must leave no scratch behind");
}

// An attempt that ends while its stills are being tagged waits for them before
// it removes its staging directory. ExifTool starts with every file this
// process has open at that moment, a project being written into the staging
// directory among them, and keeps it until it exits, and NFS cannot remove a
// directory around a file that a process holds. Here the optimizer turns the
// alignment down at once and each still takes a second to tag: the attempt's
// staging directory has to be there still when the still has been tagged.
void test_staging_directory_outlives_the_still_taggers(Fixture& fixture, const std::vector<Pair>& three) {
  if (!fixture.tags(kGopro))
    return;
  const fs::path game = fixture.make_game("staging-outlives-taggers", kGopro);
  TaggingExifTool exiftool(fixture.root / "staging-exiftool", "1", "", (game / "_hockeymon/hstream-stitch-*").string());
  const Solved solved = solve(fixture, game, std::vector<Pair>{three[2]}, true);
  require(
      exhausted_candidates(solved.status, 1) && fixture.take_attempts().size() == 1,
      "The fixture's optimizer must turn the one attempt down: " + solved.status.ToString());
  size_t tagged = 0;
  for (const auto& entry : fs::directory_iterator(exiftool.log)) {
    if (entry.path().extension() != ".tagged")
      continue;
    ++tagged;
    require(
        read_file(entry.path()) == "present\n",
        "An attempt must not remove its staging directory while a still of its own is being tagged");
  }
  require(tagged == 2, "Both stills must have been tagged while the attempt ended");
  require(scratch_removed(game) && staging_removed(game), "The solve must leave no scratch behind");
}

// A solve whose first attempts are turned down goes on to another pair, whose
// frames it reads again and whose stills it writes while that attempt runs.
// One rejection leaves the pair of the pooled attempt, with its stills
// complete by then; two reach a pair that is downloaded again. Either way the
// generation is the one the files publish.
void test_later_attempts_publish_what_the_files_publish(Fixture& fixture, const std::vector<Pair>& pairs) {
  for (const int rejections : {1, 2}) {
    const std::string name = "rejected-" + std::to_string(rejections);
    std::array<fs::path, 2> games;
    for (const bool from_memory : {false, true}) {
      PublishingTools tools(
          fixture.root / (name + (from_memory ? "-memory-tools" : "-files-tools")),
          {{"HM_AUTOOPTIMISER", rejecting_optimizer("-lt " + std::to_string(rejections))}});
      games[from_memory] = fixture.make_game(name + (from_memory ? "-memory" : "-files"), kGopro);
      const Solved solved = solve(fixture, games[from_memory], pairs, from_memory);
      check(solved.status);
      if (from_memory)
        require(
            count_records(solved.output, "step=render-decode") == 0 &&
                encoded_pairs(solved.output).size() == static_cast<size_t>(rejections),
            name + ": the solve must have written the stills of " + std::to_string(rejections) +
                " pairs and rendered from the frames of the last");
    }
    require_same_generation(games[0], games[1], name);
  }
}

// Cancelled wherever the stills are on their way, a solve ends with the
// cancellation, soon, and leaves nothing: no scratch or staging directory, and
// no process of a tool. Each case stalls one step for half a minute and
// cancels once the step has begun: ExifTool on a stand-in, the optimizer and
// the renderer's transform while the stills are encoded and tagged, ExifTool
// on a still, which the solve is waiting for by the time its render is done,
// and pto_gen when it is asked again, about the stills.
void test_cancellation_while_stills_are_on_their_way(Fixture& fixture, const std::vector<Pair>& pairs) {
  if (!fixture.tags(kGopro))
    return;
  const std::string stall = ": > \"$HM_TEST_TOOLS_LOG/$$.waiting\"\nsleep 30\n";
  const std::string asked_about_the_stills =
      pto_gen_script("case \"$output\" in .hm_project.images.pto) " + stall + ";; esac\n");
  struct Case {
    const char* name;
    std::map<std::string, std::string> scripts;
    const char* still;
    const char* stand_in;
    // The solve's output has to hold this before the cancellation, where set.
    const char* reached;
  };
  for (const Case& test :
       {Case{"stand-in", {}, "", "30", nullptr},
        Case{"optimizer", {{"HM_AUTOOPTIMISER", stall}}, "", "", nullptr},
        Case{"transform", {{"HM_PANO_TRAFO", stall}}, "", "", nullptr},
        Case{"still", {}, "30", "", "step=render-native"},
        Case{"question", {{"HM_PTO_GEN", asked_about_the_stills}}, "", "", "step=render-native"}}) {
    const std::string name = std::string("cancelled-at-") + test.name;
    PublishingTools tools(fixture.root / (name + "-tools"), test.scripts);
    TaggingExifTool exiftool(fixture.root / (name + "-exiftool"), test.still, test.stand_in);
    const fs::path game = fixture.make_game(name, kGopro);
    const fs::path output = fixture.root / (name + ".stdout");
    using Clock = std::chrono::steady_clock;
    std::atomic<bool> cancel{false}, returned{false};
    Clock::time_point cancelled_at{};
    // The processes that announced themselves as stalled.
    const auto stalled = [&] {
      std::vector<pid_t> pids;
      for (const fs::path& log : {tools.log, exiftool.log})
        for (const auto& entry : fs::directory_iterator(log))
          if (entry.path().extension() == ".waiting")
            pids.push_back(static_cast<pid_t>(std::stol(entry.path().stem().string())));
      return pids;
    };
    std::thread watcher([&] {
      while (!returned) {
        if (!stalled().empty() && (!test.reached || read_file(output).find(test.reached) != std::string::npos)) {
          cancelled_at = Clock::now();
          cancel = true;
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    });
    const Solved solved = solve(fixture, game, pairs, true, {}, [&cancel] { return cancel.load(); });
    const auto ended = Clock::now();
    returned = true;
    watcher.join();
    require(
        absl::IsCancelled(solved.status), name + ": the cancellation must be reported: " + solved.status.ToString());
    require(
        cancel && ended - cancelled_at < std::chrono::seconds(15),
        name + ": the solve must end with the cancellation, not with the step it stalled in");
    for (const pid_t pid : stalled())
      require(::kill(pid, 0) != 0, name + ": a stalled tool outlived the solve");
    require(!fs::exists(game / "_hockeymon/left.png"), name + ": a cancelled solve must publish nothing");
    require(scratch_removed(game) && staging_removed(game), name + ": a cancelled solve must leave no scratch behind");
  }
}

// What create_control_points relies on when it matches AKAZE pairs on their own threads.
void test_akaze_matches_the_same_on_any_thread(const std::vector<Pair>& pairs) {
  const auto matcher = take(
      FeatureMatcher::Create(
          "",
          ControlPointMatcher::kAkazeHamming,
          {},
          DefaultControlPointResolution(),
          hm::onnx::ExecutionProvider::kCpu,
          "",
          {},
          {false, false},
          ControlPointSelection::kQualityCoverage));
  const auto signature = [](const FeatureMatchResult& result) {
    std::ostringstream text;
    text.precision(9);
    for (const auto* matches : {&result.accepted, &result.selected}) {
      text << matches->size() << ';';
      for (const auto& match : *matches)
        text << match.left.x << ',' << match.left.y << ',' << match.right.x << ',' << match.right.y << ','
             << match.score << ',' << match.left_index << ',' << match.right_index << ';';
    }
    return text.str();
  };
  std::vector<std::string> in_turn;
  for (const auto& pair : pairs)
    in_turn.push_back(signature(take(matcher->Infer(pair[0], pair[1], 500))));
  for (int round = 0; round < 3; ++round) {
    std::vector<std::future<absl::StatusOr<FeatureMatchResult>>> together;
    for (const auto& pair : pairs)
      together.push_back(
          std::async(std::launch::async, [&matcher, &pair] { return matcher->Infer(pair[0], pair[1], 500); }));
    for (size_t index = 0; index < pairs.size(); ++index)
      require(
          signature(take(together[index].get())) == in_turn[index],
          "AKAZE must give the same matches when pairs run at the same time");
  }
}

// Only AKAZE without a geometric filter is matched on several threads at once.
// A model's session serves one pair at a time, and a filter's diagnostics
// would arrive in another order.
void test_only_unfiltered_akaze_matches_pairs_at_once() {
  for (const auto matcher :
       {ControlPointMatcher::kSuperPointLightGlue,
        ControlPointMatcher::kDeDoDeLightGlue,
        ControlPointMatcher::kLoFTR,
        ControlPointMatcher::kAkazeHamming}) {
    for (const bool epipolar : {false, true}) {
      for (const bool homography : {false, true})
        require(
            FeatureMatcher::InfersConcurrently(matcher, {epipolar, homography}) ==
                (matcher == ControlPointMatcher::kAkazeHamming && !epipolar && !homography),
            std::string(ControlPointMatcherName(matcher)) +
                " must match one pair at a time unless it is unfiltered AKAZE");
    }
  }
}

} // namespace

// This binary's cv::imwrite. The dynamic linker gives the executable's definition to every caller
// in the process ahead of OpenCV's, so calibration's encoders, in the libraries this test links,
// write their stills through it. That is how a test gets an encoder to throw: OpenCV's function
// throws for no frame that the matcher takes. For every image but the two stills g_encoder_fault
// names it is OpenCV's own, which it finds as the next definition of its own symbol.
namespace cv {
bool imwrite(const String& filename, InputArray image, const std::vector<int>& parameters) {
  using Imwrite = bool (*)(const String&, InputArray, const std::vector<int>&);
  static const Imwrite installed = [] {
    Dl_info self{};
    const bool named =
        ::dladdr(reinterpret_cast<void*>(static_cast<Imwrite>(&cv::imwrite)), &self) != 0 && self.dli_sname != nullptr;
    return named ? reinterpret_cast<Imwrite>(::dlsym(RTLD_NEXT, self.dli_sname)) : nullptr;
  }();
  if (!installed)
    throw std::logic_error("This test's cv::imwrite cannot find OpenCV's");
  EncoderFault* const fault = g_encoder_fault;
  const fs::path file(filename);
  std::error_code error;
  if (fault && file.parent_path().filename().string().rfind("hstream-calibration-input-", 0) == 0 &&
      fs::equivalent(file.parent_path().parent_path(), fault->state, error)) {
    if (file.filename().string().rfind("left", 0) == 0) {
      ++fault->thrown;
      throw std::bad_alloc();
    }
    ++fault->held;
    using Clock = std::chrono::steady_clock;
    const fs::path game = fault->state.parent_path();
    const auto turned_down = Clock::now() + std::chrono::seconds(30);
    while (!fs::exists(fault->attempts / "0.scratch", error) && Clock::now() < turned_down)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    fault->attempt_ran = fs::exists(fault->attempts / "0.scratch", error);
    for (const auto until = Clock::now() + std::chrono::seconds(2); Clock::now() < until;) {
      if (!attempt_is_staged(game)) {
        fault->attempt_ended_first = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  return installed(filename, image, parameters);
}
} // namespace cv

int main() {
  char pattern[] = "/tmp/hstream-calibration-stills-test-XXXXXX";
  const char* created = ::mkdtemp(pattern);
  if (!created)
    return 1;
  const fs::path root(created);
  int result = 0;
  try {
    Fixture fixture(root);
    const auto pairs = make_pairs(CV_16UC3, 5);
    const std::vector<Pair> three(pairs.begin(), pairs.begin() + 3);
    test_akaze_matches_the_same_on_any_thread(pairs);
    test_only_unfiltered_akaze_matches_pairs_at_once();
    const auto from_readers =
        test_readers_write_only_the_stills_of_attempted_pairs(fixture, pairs, "readers", {}, false);
    test_writers_alone_match_the_readers(fixture, pairs, from_readers, {}, "writers");
    test_writers_alone_match_the_readers(fixture, pairs, from_readers, {0, 2, 3, 4}, "one-pair-without-readers");
    // 8-bit surfaces arrive with an alpha channel that the still keeps and the
    // matcher drops. These two games have camera metadata: the stills that
    // either path hands Hugin carry the same EXIF.
    const auto pairs_8 = make_pairs(CV_8UC4, 3);
    const auto from_readers_8 =
        test_readers_write_only_the_stills_of_attempted_pairs(fixture, pairs_8, "readers-8-bit", kTagged);
    test_writers_alone_match_the_readers(fixture, pairs_8, from_readers_8, {}, "writers-8-bit", kTagged);
    const auto from_three = test_readers_write_only_the_stills_of_attempted_pairs(fixture, three, "readers-three");
    // A matcher that runs on the calling thread takes one pair at a time.
    const auto from_filtered =
        test_readers_write_only_the_stills_of_attempted_pairs(fixture, three, "readers-filtered", kFiltered);
    test_writers_alone_match_the_readers(fixture, three, from_filtered, {}, "writers-filtered", kFiltered);
    test_inspection_keeps_every_still(fixture, three, from_three, kTagged);
    test_inspection_keeps_every_still(fixture, pairs, from_readers);
    test_plan_materializes_every_still(fixture, three, from_three);
    test_plan_solves_from_captured_frames(fixture, three, from_three);
    test_a_plan_publishes_from_its_frames_and_from_its_bundle(fixture, three);
    test_chapters_are_read_for_the_stills_that_are_tagged(fixture, three);
    test_gopro_chapters_are_read_without_exiftool(fixture, three);
    test_metadata_waits_for_decoded_times(fixture, three);
    test_metadata_read_stops_before_the_scratch_directory_goes(fixture, three);
    test_cancellation_stops_the_wait_for_metadata(fixture, three);
    test_failures_and_cancellation(fixture, three);
    test_render_takes_the_frames_the_solve_holds(fixture, three, "16-bit");
    test_render_takes_the_frames_the_solve_holds(fixture, make_pairs(CV_8UC4, 3), "8-bit");
    test_render_takes_the_frames_the_solve_holds(fixture, make_pairs(CV_16UC4, 3), "16-bit-with-alpha", false);
    test_attempt_runs_while_its_stills_are_written(fixture, three);
    test_published_stills_are_final_when_the_lock_is_released(fixture, three);
    test_attempt_waits_for_its_stills_before_they_are_read(fixture, three);
    test_a_solve_renders_with_the_renderer_its_caller_names(fixture, three);
    test_stand_ins_that_do_not_serve(fixture, three);
    test_a_still_that_cannot_be_encoded_ends_the_solve(fixture, three);
    test_an_encoder_that_throws_ends_the_solve_once_both_are_over(fixture, three);
    test_staging_directory_outlives_the_still_taggers(fixture, three);
    test_later_attempts_publish_what_the_files_publish(fixture, three);
    test_cancellation_while_stills_are_on_their_way(fixture, three);
    const std::string tools_not_asked = test_installed_hugin_tools_take_stand_ins(fixture);
    std::cout << "Calibration stills are read, matched, written and kept as each flow needs"
              << (fixture.camera_chapter.empty() ? "; their EXIF was NOT checked: perl is not on PATH" : "")
              << (::geteuid() == 0 ? "; a still that cannot be encoded was NOT checked: root writes anywhere" : "")
              << (tools_not_asked.empty() ? ""
                                          : "; the installed " + tools_not_asked + " were NOT asked about stand-ins")
              << "\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
