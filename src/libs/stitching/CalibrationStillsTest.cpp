// How calibration gets its camera stills to the matcher and to Hugin: from
// memory when the producer supplies readers, through the writers and the files
// otherwise, and with every still on disk when a plan or an inspection keeps
// them. Hugin's tools are replaced by scripts that record what each solve
// attempt was given, so no GPU, model or Hugin installation is involved. Where
// perl is installed, some games get source chapters with camera metadata, and
// each still's EXIF is checked at the time Hugin reads it: chapters ExifTool
// has to read, and GoPro chapters, whose frames are read without it.
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/FeatureMatcher.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/TestCameraChapter.h"
#include "hstream/src/libs/stitching/TestGoproChapter.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <yaml-cpp/yaml.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <mutex>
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
    if (type == CV_16UC3)
      image.convertTo(image, CV_16U, 257.0);
    else if (type == CV_8UC4)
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
    // pto_gen: a project with the marker control points are inserted after.
    write_file(
        root / "pto-gen",
        "#!/bin/sh\ncat > hm_project.pto <<'PTO'\np f19 w960 h540 v180\ni w960 h540 f0 v100 n\"left.png\"\n"
        "i w960 h540 f0 v100 n\"right.png\"\n# control points\nPTO\n");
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
      attempt.left = cv::imread((log / (name + "-left.png")).string(), cv::IMREAD_UNCHANGED);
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

// Tools that carry a solve to publication, for as long as this lives: an
// optimizer that accepts the alignment, a pano_modify that sets the projection
// it is asked for, and a pano_trafo that is the geometry of the test's two
// cameras on their scene, the right camera 480 columns right of the left one.
// The solve then renders in process and publishes.
class PublishingTools {
 public:
  explicit PublishingTools(const fs::path& directory) {
    fs::create_directories(directory);
    write_tool(
        directory / "optimizer",
        "awk '/^p / { sub(/w[0-9]+/, \"w1440\") } { print }' hm_project.pto > autooptimiser_out.pto\n"
        "echo 'after 1 iteration(s): 1.0 units'\n");
    write_tool(
        directory / "pano-modify",
        "for argument in \"$@\"; do case \"$argument\" in\n"
        "  --output=*) output=${argument#--output=} ;;\n"
        "  --projection=*) projection=${argument#--projection=} ;;\n"
        "  --projection-parameter=*) parameters=${argument#--projection-parameter=} ;;\n"
        "  -*) ;;\n"
        "  *) input=$argument ;;\n"
        "esac; done\n"
        "awk -v projection=\"$projection\" -v parameters=\"$parameters\" '/^p / { sub(/f[0-9]+/, \"f\" projection); "
        "$0 = $0 \" P\\\"\" parameters \"\\\"\" } { print }' \"$input\" > \"$output\"\n");
    write_tool(
        directory / "pano-trafo",
        "test \"$1\" = -r\nLC_ALL=C awk -v camera=\"$3\" '{ printf \"%.6f %.6f\\n\", $1 - 480 * camera, $2 }'\n");
    for (const auto& [variable, tool] :
         {std::pair<const char*, const char*>{"HM_AUTOOPTIMISER", "optimizer"},
          {"HM_PANO_MODIFY", "pano-modify"},
          {"HM_PANO_TRAFO", "pano-trafo"}}) {
      const char* previous = std::getenv(variable);
      previous_.emplace_back(variable, previous ? std::optional<std::string>(previous) : std::nullopt);
      ::setenv(variable, (directory / tool).c_str(), 1);
    }
  }
  ~PublishingTools() {
    for (const auto& [variable, value] : previous_) {
      if (value)
        ::setenv(variable.c_str(), value->c_str(), 1);
      else
        ::unsetenv(variable.c_str());
    }
  }

 private:
  static void write_tool(const fs::path& path, const std::string& body) {
    write_file(path, "#!/bin/sh\nset -e\n" + body);
    ::chmod(path.c_str(), 0700);
  }
  std::vector<std::pair<std::string, std::optional<std::string>>> previous_;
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

bool exhausted_candidates(const absl::Status& status, size_t attempts) {
  return absl::IsFailedPrecondition(status) &&
      status.message().find("usable Hugin solution after " + std::to_string(attempts) + " candidate attempt") !=
      std::string::npos;
}

// The pooled candidate and the best pair read the same stills, then each other
// pair is tried once.
std::vector<size_t> attempted_pairs(const std::vector<Attempt>& attempts, const std::vector<Pair>& pairs) {
  std::vector<size_t> order;
  for (const auto& attempt : attempts) {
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
std::vector<Attempt> test_readers_write_only_the_stills_hugin_reads(
    Fixture& fixture,
    const std::vector<Pair>& pairs,
    const std::string& name,
    const Game& options = {},
    bool with_writers = true) {
  const fs::path game = fixture.make_game(name, options);
  Calls calls;
  const auto status = configure_stitching(
      game.string(),
      make_inputs(
          pairs,
          calls,
          kEveryPair,
          {game / "left.mp4", game / "right.mp4"},
          with_writers ? kEveryPair : std::set<size_t>{}));
  require(
      exhausted_candidates(status, pairs.size() + 1),
      "Reader inputs must reach every solve attempt: " + status.ToString());
  auto attempts = fixture.take_attempts();
  const auto order = attempted_pairs(attempts, pairs);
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
  // Only what an attempt reads is a file, and each stays for the attempts after it.
  std::set<std::string> written;
  for (size_t n = 0; n < attempts.size(); ++n) {
    written.insert(still_name("left", order[n]));
    written.insert(still_name("right", order[n]));
    require(attempts[n].scratch == written, "Attempt " + std::to_string(n) + " found other stills than it reads");
  }
  if (fixture.tags(options))
    require_tagged(attempts, order, options.gopro);
  // Apart from its EXIF the file is what cv::imwrite makes of the frame, as a writer's is.
  const fs::path reference = fixture.root / "reference.png";
  require(cv::imwrite(reference.string(), pairs[best][0]), "Cannot write the reference still");
  require(
      split_exif(attempts[0].left_bytes).rest == read_file(reference),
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
        attempts[n].left_bytes == from_readers[n].left_bytes && attempts[n].right_bytes == from_readers[n].right_bytes,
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
            split_exif(attempts[n].left_bytes).rest == split_exif(from_readers[n].left_bytes).rest &&
            split_exif(attempts[n].right_bytes).rest == split_exif(from_readers[n].right_bytes).rest,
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
            split_exif(attempts[n].left_bytes).rest == split_exif(from_readers[n].left_bytes).rest,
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
            split_exif(attempts[n].left_bytes).rest == split_exif(from_readers[n].left_bytes).rest &&
            split_exif(attempts[n].right_bytes).rest == split_exif(from_readers[n].right_bytes).rest,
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
  const auto order = attempted_pairs(attempts, pairs);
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
    require_tagged(attempts, attempted_pairs(attempts, pairs), true);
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
// 8-bit frames with their alpha channel.
void test_render_takes_the_frames_the_solve_holds(Fixture& fixture, const std::vector<Pair>& pairs, int bits) {
  PublishingTools tools(fixture.root / ("publishing-tools-" + std::to_string(bits)));
  const std::string depth = std::to_string(bits) + "-bit";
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
        count_records(output, "step=render-decode") == (from_memory ? 0u : 2u),
        from_memory ? depth + ": a solve that holds its frames must not decode their stills for the render"
                    : depth + ": a solve from files decodes both stills for the render");
    require(scratch_removed(game), "The scratch stills must not outlive calibration");
  }
  require_same_generation(decoded, held, depth + " frames handed to the renderer");
  if (fixture.tags(kGopro))
    require(
        read_file(held / "_hockeymon/left.png").find("eXIf") != std::string::npos,
        "The published still must carry its EXIF");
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
    const auto from_readers = test_readers_write_only_the_stills_hugin_reads(fixture, pairs, "readers", {}, false);
    test_writers_alone_match_the_readers(fixture, pairs, from_readers, {}, "writers");
    test_writers_alone_match_the_readers(fixture, pairs, from_readers, {0, 2, 3, 4}, "one-pair-without-readers");
    // 8-bit surfaces arrive with an alpha channel that the still keeps and the
    // matcher drops. These two games have camera metadata: the stills that
    // either path hands Hugin carry the same EXIF.
    const auto pairs_8 = make_pairs(CV_8UC4, 3);
    const auto from_readers_8 =
        test_readers_write_only_the_stills_hugin_reads(fixture, pairs_8, "readers-8-bit", kTagged);
    test_writers_alone_match_the_readers(fixture, pairs_8, from_readers_8, {}, "writers-8-bit", kTagged);
    const auto from_three = test_readers_write_only_the_stills_hugin_reads(fixture, three, "readers-three");
    // A matcher that runs on the calling thread takes one pair at a time.
    const auto from_filtered =
        test_readers_write_only_the_stills_hugin_reads(fixture, three, "readers-filtered", kFiltered);
    test_writers_alone_match_the_readers(fixture, three, from_filtered, {}, "writers-filtered", kFiltered);
    test_inspection_keeps_every_still(fixture, three, from_three, kTagged);
    test_inspection_keeps_every_still(fixture, pairs, from_readers);
    test_plan_materializes_every_still(fixture, three, from_three);
    test_plan_solves_from_captured_frames(fixture, three, from_three);
    test_chapters_are_read_for_the_stills_that_are_tagged(fixture, three);
    test_gopro_chapters_are_read_without_exiftool(fixture, three);
    test_metadata_waits_for_decoded_times(fixture, three);
    test_metadata_read_stops_before_the_scratch_directory_goes(fixture, three);
    test_cancellation_stops_the_wait_for_metadata(fixture, three);
    test_failures_and_cancellation(fixture, three);
    test_render_takes_the_frames_the_solve_holds(fixture, three, 16);
    test_render_takes_the_frames_the_solve_holds(fixture, make_pairs(CV_8UC4, 3), 8);
    std::cout << "Calibration stills are read, matched, written and kept as each flow needs"
              << (fixture.camera_chapter.empty() ? "; their EXIF was NOT checked: perl is not on PATH" : "")
              << (::geteuid() == 0 ? "; a still that cannot be encoded was NOT checked: root writes anywhere" : "")
              << "\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
