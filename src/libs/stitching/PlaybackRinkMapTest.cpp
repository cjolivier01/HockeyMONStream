#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/TransactionState.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <optional>
#include <random>
#include <string>
#include <thread>

namespace {
namespace rink = hm::stitching;
bool expect(bool value, const char* message) {
  if (!value)
    std::cerr << "FAIL: " << message << '\n';
  return value;
}
// The shared admission of a game, held on an open file description of this test's own until it is let go. A lock
// of the admission belongs to its description, so this one meets the load's request as another process's would,
// and as a look at the game's operation record does that another copy of the library makes in the same process.
class HeldAdmission {
 public:
  explicit HeldAdmission(const std::filesystem::path& game)
      : file_(::open((game / "_hockeymon" / ".game-operation.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600)) {
    if (file_ >= 0 && ::flock(file_, LOCK_SH | LOCK_NB) != 0)
      LetGo();
  }
  ~HeldAdmission() {
    LetGo();
  }
  bool holding() const {
    return file_ >= 0;
  }
  void LetGo() {
    if (file_ >= 0)
      ::close(file_);
    file_ = -1;
  }

 private:
  int file_;
};
// A lock of the game's private state, held shared on an open file description of this test's own until it is let
// go. The load asks for each of its locks exclusively and without waiting, so this refuses it.
class HeldLock {
 public:
  HeldLock(const std::filesystem::path& game, const char* name)
      : file_(::open((game / "_hockeymon" / name).c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600)) {
    if (file_ >= 0 && ::flock(file_, LOCK_SH | LOCK_NB) != 0)
      LetGo();
  }
  ~HeldLock() {
    LetGo();
  }
  bool holding() const {
    return file_ >= 0;
  }
  void LetGo() {
    if (file_ >= 0)
      ::close(file_);
    file_ = -1;
  }

 private:
  int file_;
};

// Made delays, to stand for a slow file server: while `made_delay_ms` is set, each open, openat and flock that the
// thread `delayed` makes lasts that much longer. The calls of every other thread, the holders' among them, are as
// they are.
std::atomic<int> made_delay_ms{0};
std::atomic<long> delayed_calls{0};
std::thread::id delayed;
void made_delay() {
  const int delay = made_delay_ms.load(std::memory_order_relaxed);
  if (delay > 0 && std::this_thread::get_id() == delayed) {
    delayed_calls.fetch_add(1, std::memory_order_relaxed);
    std::this_thread::sleep_for(std::chrono::milliseconds(delay));
  }
}
// What a case does once, when the thread `delayed` next opens a file by this name relative to a directory: a point of
// the load that no refusal marks. The case owns what is run and takes it back before it ends.
const std::function<void()>* at_next_open = nullptr;
const char* at_next_open_name = "";
void opening(const char* path) {
  if (std::this_thread::get_id() != delayed || !at_next_open || !path || std::strcmp(path, at_next_open_name) != 0)
    return;
  const auto* run = at_next_open;
  at_next_open = nullptr;
  (*run)();
}

// A holder of the game's shared admission that comes and goes, as the pipeline's look at the game's operation
// record does: it holds the admission for `held`, lets it go for `open`, and takes it again, waiting for whoever
// has it exclusively meanwhile.
class ComingAndGoing {
 public:
  ComingAndGoing(const std::filesystem::path& game, std::chrono::milliseconds held, std::chrono::milliseconds open)
      : file_(::open((game / "_hockeymon" / ".game-operation.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600)),
        thread_([this, held, open] {
          while (file_ >= 0 && !stop_ && ::flock(file_, LOCK_SH) == 0) {
            ++holds_;
            std::this_thread::sleep_for(held);
            ::flock(file_, LOCK_UN);
            std::this_thread::sleep_for(open);
          }
        }) {}
  ~ComingAndGoing() {
    stop_ = true;
    thread_.join();
    if (file_ >= 0)
      ::close(file_);
  }
  // How many times it has taken the admission: not before the first is it holding.
  int holds() const {
    return holds_;
  }

 private:
  int file_;
  std::atomic<bool> stop_{false};
  std::atomic<int> holds_{0};
  std::thread thread_;
};

// By hand: HM_TEST_RINK_MAP_ASKING_PROBE=ROUND_TRIP_MS[,ASKINGS[,PATIENCE_MS[,CHECK_MS]]]. A playback's check
// against a stand-in for the pipeline's look at the operation record, on a file system made slow. The look is made
// every 0.4 s from start to start, or at once after one that took longer: four round trips, the shared admission
// asked for without waiting and, where it is given, held for the next five, and two more. The check is the real
// one, with CHECK_MS, or else the round trip, added to each of its open, openat and flock calls: those are not all
// of its round trips, and a longer delay at them stands for the rest. Printed for each asking: whether it was
// refused to the end, how long it took and how many of its calls were delayed.
int AskingProbe(const std::string& spec) {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  int trip_ms = 25, askings = 60, patience_ms = 2000, check_ms = 0;
  std::sscanf(spec.c_str(), "%d,%d,%d,%d", &trip_ms, &askings, &patience_ms, &check_ms);
  if (check_ms <= 0)
    check_ms = trip_ms;
  std::string pattern = (fs::temp_directory_path() / "hstream-rink-asking-probe-XXXXXX").string();
  const char* made = ::mkdtemp(pattern.data());
  if (!made)
    return 2;
  const fs::path game = made;
  fs::create_directories(game / "_hockeymon");
  const auto trips = [trip_ms](int count) { std::this_thread::sleep_for(std::chrono::milliseconds(count * trip_ms)); };
  std::atomic<bool> stop{false};
  std::atomic<int> looks{0}, looks_refused{0};
  std::atomic<long> held_us{0}, longest_look_us{0};
  const auto began = Clock::now();
  std::thread looker([&] {
    const int file = ::open((game / "_hockeymon" / ".game-operation.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    while (file >= 0 && !stop) {
      const auto started = Clock::now();
      trips(4);
      if (::flock(file, LOCK_SH | LOCK_NB) == 0) {
        const auto since = Clock::now();
        trips(5);
        ::flock(file, LOCK_UN);
        held_us += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - since).count();
      } else {
        ++looks_refused;
      }
      trips(2);
      ++looks;
      const long took = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started).count();
      longest_look_us = std::max(longest_look_us.load(), took);
      std::this_thread::sleep_until(started + std::chrono::milliseconds(400));
    }
    if (file >= 0)
      ::close(file);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(1200));
  std::mt19937 random(771);
  std::uniform_int_distribution<int> phase(0, 399);
  int refused = 0;
  long fewest = -1, most = 0;
  for (int asking = 0; asking < askings; ++asking) {
    std::this_thread::sleep_for(std::chrono::milliseconds(phase(random)));
    delayed_calls = 0;
    made_delay_ms = check_ms;
    const auto started = Clock::now();
    const auto answer = rink::LoadPlaybackRinkMapWhenFree(game, std::chrono::milliseconds(patience_ms));
    const double took = std::chrono::duration<double>(Clock::now() - started).count();
    made_delay_ms = 0;
    const long calls = delayed_calls;
    const bool busy = absl::IsUnavailable(answer.status());
    refused += busy ? 1 : 0;
    fewest = fewest < 0 ? calls : std::min(fewest, calls);
    most = std::max(most, calls);
    std::cout << "asking " << asking << ": " << (busy ? "REFUSED TO THE END" : "answered") << " after " << took
              << " s, " << calls << " delayed calls: " << answer.status().message() << std::endl;
  }
  stop = true;
  looker.join();
  const double span = std::chrono::duration<double>(Clock::now() - began).count();
  std::cout << "HSTREAM_TEST_ASKING_PROBE round_trip_ms=" << trip_ms << " check_ms=" << check_ms
            << " patience_ms=" << patience_ms << " askings=" << askings << " refused_to_the_end=" << refused
            << " delayed_calls=" << fewest << ".." << most << " looks=" << looks << " looks_refused=" << looks_refused
            << " longest_look_s=" << longest_look_us / 1e6
            << " admission_held_percent=" << 100.0 * (held_us / 1e6) / span << std::endl;
  std::error_code ignored;
  fs::remove_all(game, ignored);
  return 0;
}
constexpr double pi = 3.14159265358979323846;
const cv::Matx33d camera(0, -1, 19, -1, 0, -3, 0, 0, -7);
cv::Point2d normalized(cv::Point2d point) {
  auto ray = camera * cv::Vec3d(point.x, point.y, 1);
  ray /= cv::norm(ray);
  return {
      (1800 - std::atan2(ray[1], ray[0]) * 1800 / pi - 900) / 1800, (900 - std::asin(ray[2]) * 1800 / pi - 300) / 1200};
}
} // namespace

extern "C" int open(const char* path, int flags, ...) {
  mode_t mode = 0;
  if ((flags & O_CREAT) != 0 || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list arguments;
    va_start(arguments, flags);
    mode = va_arg(arguments, mode_t);
    va_end(arguments);
  }
  made_delay();
  return static_cast<int>(::syscall(SYS_openat, AT_FDCWD, path, flags, mode));
}

extern "C" int openat(int directory, const char* path, int flags, ...) {
  mode_t mode = 0;
  if ((flags & O_CREAT) != 0 || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list arguments;
    va_start(arguments, flags);
    mode = va_arg(arguments, mode_t);
    va_end(arguments);
  }
  opening(path);
  made_delay();
  return static_cast<int>(::syscall(SYS_openat, directory, path, flags, mode));
}

extern "C" int flock(int descriptor, int operation) {
  made_delay();
  return static_cast<int>(::syscall(SYS_flock, descriptor, operation));
}

int main(int argc, char** argv) {
  delayed = std::this_thread::get_id();
  if (const char* probe = std::getenv("HM_TEST_RINK_MAP_ASKING_PROBE"))
    return AskingProbe(probe);
  if (argc == 3 && std::string(argv[1]) == "--projection-game") {
    auto lock = rink::try_lock_canvas_constraint_artifacts(argv[2]);
    if (!lock.ok() || !*lock)
      return 1;
    if (!rink::validate_stitch_generation_artifact_bounds_locked(argv[2]).ok())
      return 1;
    auto placement = rink::read_mapping_canvas_placement_locked(argv[2]);
    auto project = rink::read_bounded_regular_file_no_follow(
        std::filesystem::path(argv[2]) / "_hockeymon" / "autooptimiser_out.pto",
        rink::maximum_stitch_artifact_bytes("autooptimiser_out.pto"),
        "projection fixture");
    if (!placement.ok() || !project.ok())
      return 1;
    auto rays = rink::RinkProjectionRays(*project, *placement, 257, 129);
    if (!rays.ok()) {
      std::cerr << rays.status() << '\n';
      return 1;
    }
    std::cout << "Projection ready: origin=" << placement->left << ',' << placement->top
              << " canvas=" << placement->width << 'x' << placement->height << " rays=" << rays->size() << '\n';
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--load-game") {
    auto map = rink::LoadPlaybackRinkMap(argv[2]);
    if (!map.ok()) {
      std::cerr << map.status() << '\n';
      return 1;
    }
    std::cout << "Playback map ready: " << (*map)->rays.size() << " projection rays\n";
    return 0;
  }
  bool ok = true;
  rink::PlaybackRinkMap map;
  map.hugin_generation = "fixture\n";
  map.fit.state = rink::RinkMapState::kReady;
  map.fit.plane_to_ray = camera;
  const auto generation = rink::stitched_output_generation_id(map.hugin_generation, 23.5, 1800, 1200);
  ok &=
      expect(generation.ok() && map.OutputRotation(*generation, 1800, 1200) == 23.5, "Frame rotation is authoritative");
  ok &= expect(!map.OutputRotation(*generation, 900, 600), "Stale output dimensions are rejected");
  auto stale = rink::stitched_output_generation_id("other\n", 0, 1800, 1200);
  ok &= expect(!map.OutputRotation(*stale, 1800, 1200), "Stale calibration is rejected");
  ok &= expect(!map.OutputRotation("malformed", 1800, 1200), "Malformed generation is rejected");
  map.rays.resize(map.columns * map.rows);
  for (size_t y = 0; y < map.rows; ++y)
    for (size_t x = 0; x < map.columns; ++x) {
      const double longitude = (900 + double(x) * 1800 / (map.columns - 1) - 1800) * pi / 1800;
      const double latitude = (900 - 300 - double(y) * 1200 / (map.rows - 1)) * pi / 1800;
      map.rays[y * map.columns + x] = {
          std::cos(latitude) * std::cos(longitude), -std::cos(latitude) * std::sin(longitude), std::sin(latitude)};
    }
  for (auto point : {cv::Point2d(0, 0), cv::Point2d(-25, 0), cv::Point2d(25, 0), cv::Point2d(0, 10)}) {
    const auto p = normalized(point);
    auto located = map.Locate(p.x, p.y, 0, 1800, 1200);
    ok &= expect(located && cv::norm(*located - point) < 0.015, "Cropped projection preserves rink positions");
    for (double degrees : {-25.0, 12.0}) {
      const double angle = degrees * pi / 180, dx = (p.x - 0.5) * 1800, dy = (p.y - 0.5) * 1200;
      const double x = .5 + (std::cos(angle) * dx + std::sin(angle) * dy) / 1800;
      const double y = .5 + (-std::sin(angle) * dx + std::cos(angle) * dy) / 1200;
      auto rotated = map.Locate(x, y, degrees, 900, 600);
      ok &= expect(
          rotated && cv::norm(*rotated - point) < 0.015, "Post-stitch rotation and scaling preserve player locations");
      auto projected = map.Project(point, degrees, 900, 600);
      ok &= expect(
          projected && cv::norm(*projected - cv::Point2d(x, y)) < 0.00002,
          "Inverse rink projection preserves cropped, rotated and resized anchors");
    }
  }
  auto outside = normalized({30, 12});
  ok &= expect(!map.Locate(outside.x, outside.y, 0, 1800, 1200), "Rounded board corners exclude off-ice players");
  ok &= expect(!map.Locate(-.1, .5, 0, 1800, 1200), "Off-image feet are rejected");
  map.fit.state = rink::RinkMapState::kPartial;
  ok &= expect(
      map.ViewingRay(.5, .5, 0, 1800, 1200).has_value(), "Mask analysis can use projection before the rink is fitted");
  ok &= expect(!map.Locate(.5, .5, 0, 1800, 1200), "Partial maps cannot locate players");
  map.fit.state = rink::RinkMapState::kReady;
  if (access("/usr/bin/pano_trafo", X_OK) == 0) {
    const std::string pto = "p f2 w3600 h1800 v360 S900,2700,300,1500 n\"TIFF_m\"\n";
    auto rays = rink::RinkProjectionRays(pto, {900, 300, 1800, 1200}, map.columns, map.rows);
    ok &= expect(rays.ok(), rays.ok() ? "Hugin projection" : rays.status().ToString().c_str());
    if (rays.ok()) {
      double maximum = 0;
      for (size_t i = 0; i < rays->size(); ++i)
        maximum = std::max(maximum, cv::norm(rays->at(i) - map.rays[i]));
      ok &=
          expect(maximum < 1e-6, "Real Hugin projection agrees with independent equirectangular rays and crop offsets");
    }
    // A scaled PTO and TIFF union whose origin is inside the S crop must keep
    // the same angular grid. This covers output caps and cropped camera coverage.
    auto cropped = rink::RinkProjectionRays(
        "p f2 w1800 h900 v360 S0,1350,0,750 n\"TIFF_m\"\n", {450, 150, 900, 600}, map.columns, map.rows);
    ok &= expect(cropped.ok(), "Capped panorama with a TIFF origin inside its crop is supported");
    if (cropped.ok() && rays.ok()) {
      double maximum = 0;
      for (size_t i = 0; i < rays->size(); ++i)
        maximum = std::max(maximum, cv::norm(rays->at(i) - cropped->at(i)));
      ok &= expect(maximum < 1e-6, "Mapping placement and scaled projection preserve world rays");
    }
    ok &= expect(
        !rink::RinkProjectionRays(pto, {900, 300, 1800, 1500}, 3, 3).ok(),
        "PTO crop/provenance disagreement is rejected");
    const std::string quoted = "p f2 w3600 h1800 v360 n\"TIFF_m S1,2,3,4 w1 h2\" S900,2700,300,1500\n";
    ok &= expect(
        rink::RinkProjectionRays(quoted, {900, 300, 1800, 1200}, 3, 3).ok(),
        "Quoted output names must not override panorama fields");
    ok &= expect(
        !rink::RinkProjectionRays("p f2 w3600 h1800 v360 Sbad\n", {0, 0, 3600, 1800}, 3, 3).ok(),
        "Malformed crop must not silently become an uncropped panorama");
  } else {
    std::cout << "SKIP: installed Hugin projection comparison\n";
  }
  {
    // A playback that is about to start asks again while somebody else holds the game's admission. The game
    // here has its private state and no map, so a check that gets past the admission answers that no map is
    // saved: that answer says that the check went on.
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    std::string pattern = (fs::temp_directory_path() / "hstream-rink-admission-XXXXXX").string();
    const char* made = ::mkdtemp(pattern.data());
    ok &= expect(made != nullptr, "A game directory for the admission checks");
    const fs::path game = made ? made : "";
    fs::create_directories(game / "_hockeymon");
    const std::string no_map = "Save a reviewed rink map before using rink-aware framing or the mini-map";
    const std::string busy = "Game admission is busy";
    const auto said = [](const auto& map, const std::string& words) { return map.status().message() == words; };
    const auto unheld = rink::LoadPlaybackRinkMap(game);
    ok &= expect(
        absl::IsFailedPrecondition(unheld.status()) && said(unheld, no_map),
        "With the admission free, the check of a game without a map says that no map is saved");
    // Only a lock that somebody else holds is asked for again. With the admission free this game's answer is
    // that no map is saved, and it is returned at once: the caller is never asked whether it was cancelled,
    // which the load asks after an answer it would ask again for (and while it prepares a map, which this game
    // has not). The callback answers yes, so a load that asked again for this answer still ends at once, and no
    // clock is waited on.
    int asked_again = 0;
    const auto at_once = rink::LoadPlaybackRinkMapWhenFree(game, std::chrono::seconds(60), [&] {
      ++asked_again;
      return true;
    });
    ok &= expect(
        asked_again == 0 && absl::IsFailedPrecondition(at_once.status()) && said(at_once, no_map),
        "An answer that is no held lock must be returned at once and never asked for again");
    {
      // Released within the bound. The admission is let go at the first refusal, which the load reports by
      // asking whether it was cancelled, so the first ask is refused whatever this computer's speed, and a
      // later one is admitted.
      HeldAdmission holder(game);
      ok &= expect(holder.holding(), "The game's shared admission must be held");
      const auto refused = rink::LoadPlaybackRinkMap(game);
      ok &= expect(
          absl::IsUnavailable(refused.status()) && said(refused, busy),
          "Asked once, the check is refused while the admission is held");
      int refusals = 0;
      const auto admitted = rink::LoadPlaybackRinkMapWhenFree(game, std::chrono::seconds(60), [&] {
        ++refusals;
        holder.LetGo();
        return false;
      });
      ok &= expect(
          refusals >= 1 && absl::IsFailedPrecondition(admitted.status()) && said(admitted, no_map),
          "A check that is asked again must get past an admission that is let go within its bound");
    }
    {
      // Held beyond the bound: the last answer is the admission's own, after the bound and not before. A load
      // that never gave up would hang here, so the admission is let go after twenty seconds and the answer is
      // then the wrong one.
      HeldAdmission holder(game);
      ok &= expect(holder.holding(), "The game's shared admission must be held again");
      const auto bound = std::chrono::milliseconds(300);
      const auto started = Clock::now();
      const auto refused = rink::LoadPlaybackRinkMapWhenFree(game, bound, [&] {
        if (Clock::now() - started > std::chrono::seconds(20))
          holder.LetGo();
        return false;
      });
      const auto waited = Clock::now() - started;
      ok &= expect(
          absl::IsUnavailable(refused.status()) && said(refused, busy),
          "A check whose admission stays held must end with the admission's own answer");
      ok &= expect(waited >= bound, "A check must go on asking until its bound has passed");
      // A caller that is cancelled is answered at once.
      int asked = 0;
      const auto cancelled = rink::LoadPlaybackRinkMapWhenFree(game, std::chrono::seconds(60), [&] {
        ++asked;
        return true;
      });
      ok &= expect(
          asked == 1 && absl::IsUnavailable(cancelled.status()) && said(cancelled, busy),
          "A cancelled caller must not go on asking");
    }
    {
      // A holder that comes and goes, on a file system made slow. The check asks for the admission twice, with
      // file calls between, and gives the first back before it asks again. This holder takes the admission again
      // as soon as it is given back and keeps it longer than those file calls take, so a check that began the
      // whole load again at each refusal would never have both: its second request is always refused. Asked again
      // at the lock, each request waits for the holder's next going.
      made_delay_ms = 8;
      {
        ComingAndGoing holder(game, std::chrono::milliseconds(120), std::chrono::milliseconds(40));
        while (holder.holds() == 0)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto answer = rink::LoadPlaybackRinkMapWhenFree(game, std::chrono::seconds(2));
        ok &= expect(
            absl::IsFailedPrecondition(answer.status()) && said(answer, no_map),
            "A check must get past a holder of the admission that comes and goes, by waiting at the lock");
      }
      made_delay_ms = 0;
    }
    {
      // The bound itself, at each of the load's four locks. A holder that never lets go ends the check with that
      // lock's own answer when the refusals have lasted the bound, and not much later. The file system is made
      // slow, so that each refused request takes four times as long as the wait between two: a bound that counted
      // the waits alone would last five times as long. As above, a load that never gave up would hang, so the lock
      // is let go after twenty seconds and the answer is then the wrong one.
      made_delay_ms = 20;
      struct Lock {
        const char* file;
        const char* answer;
        const char* message;
      };
      for (const Lock& lock : {
               Lock{".hstream-stitch.lock", "Calibration is in use", "the calibration's artifact lock"},
               Lock{".game-operation.lock", "Game admission is busy", "the game's admission"},
               Lock{".hstream-config.lock", "Game config is being updated", "the configuration's lock"},
               Lock{".hstream-rink.lock", "Rink transaction is being updated", "the rink transactions' lock"},
           }) {
        HeldLock holder(game, lock.file);
        ok &= expect(holder.holding(), lock.message);
        const auto bound = std::chrono::milliseconds(400);
        const auto started = Clock::now();
        const auto refused = rink::LoadPlaybackRinkMapWhenFree(game, bound, [&] {
          if (Clock::now() - started > std::chrono::seconds(20))
            holder.LetGo();
          return false;
        });
        const auto waited = Clock::now() - started;
        const std::string held =
            std::string("A check must end with the answer of the lock that stays held: ") + lock.message;
        ok &= expect(absl::IsUnavailable(refused.status()) && said(refused, lock.answer), held.c_str());
        const std::string bounded =
            std::string("A check must be refused for its bound and not much longer: ") + lock.message;
        ok &= expect(waited >= bound && waited < bound + std::chrono::seconds(1), bounded.c_str());
      }
      made_delay_ms = 0;
    }
    {
      // The bound is the time spent refused over all the requests of one check, not at each lock. The admission
      // is held for six tenths of the bound and the configuration's lock throughout: the check ends at the
      // configuration's lock when the bound is over, and not a bound after the admission was let go.
      HeldLock config(game, ".hstream-config.lock");
      HeldLock admission(game, ".game-operation.lock");
      ok &= expect(config.holding() && admission.holding(), "The admission and the configuration's lock must be held");
      const auto bound = std::chrono::milliseconds(1000);
      const auto started = Clock::now();
      std::thread release([&admission] {
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        admission.LetGo();
      });
      const auto refused = rink::LoadPlaybackRinkMapWhenFree(game, bound, [&] {
        if (Clock::now() - started > std::chrono::seconds(20))
          config.LetGo();
        return false;
      });
      const auto waited = Clock::now() - started;
      release.join();
      ok &= expect(
          absl::IsUnavailable(refused.status()) && said(refused, "Game config is being updated"),
          "A check that waited at the admission must end at the configuration's lock with that lock's answer");
      ok &= expect(
          waited >= bound && waited < bound + std::chrono::milliseconds(400),
          "The bound must count the time refused at every lock of one check together");
    }
    // Three rules by which the time could be counted otherwise, each with a case that only the rule in force passes.
    // In the last two the holders are moved from the check's own thread, at a refusal or at a file call of the check,
    // so that no other thread's clock decides the answer.
    {
      // The patience is the time spent refused, not the time since the load began. Each open, openat and flock call
      // of the check lasts 30 ms longer here, so the check has spent more than its whole patience on its own calls
      // when it first meets a held lock, the rink transactions', which is let go at that first refusal. The check
      // must go on and answer that no map is saved. A clock that ran from the load's start would end it there with
      // that lock's answer.
      HeldLock holder(game, ".hstream-rink.lock");
      ok &= expect(holder.holding(), "The rink transactions' lock must be held");
      const auto patience = std::chrono::milliseconds(350);
      int refusals = 0;
      Clock::duration own{};
      made_delay_ms = 30;
      const auto started = Clock::now();
      const auto answer = rink::LoadPlaybackRinkMapWhenFree(game, patience, [&] {
        if (refusals++ == 0)
          own = Clock::now() - started;
        holder.LetGo();
        return false;
      });
      made_delay_ms = 0;
      ok &= expect(
          refusals >= 1 && own >= patience,
          "The check's own file calls must have lasted longer than its patience before a lock refused it");
      ok &= expect(
          absl::IsFailedPrecondition(answer.status()) && said(answer, no_map),
          "A check's own file calls must not count against its patience");
    }
    {
      // One patience for both rounds of the load. The check asks for the admission twice. A holder keeps it until the
      // first request has been refused for half the patience, and has it again when the check comes back for it: it
      // takes it when the check next opens the admission's lock file, which is for its second request, and keeps it
      // until that request has been refused for three quarters of the patience. Each wait alone is shorter than the
      // patience and the two together are longer, so the check must end refused at its second request. With a
      // patience of its own for the second round it would be let in.
      HeldLock holder(game, ".game-operation.lock");
      ok &= expect(holder.holding(), "The game's admission must be held for the check's first request");
      std::optional<HeldLock> returned;
      const std::function<void()> come_back = [&] { returned.emplace(game, ".game-operation.lock"); };
      const auto patience = std::chrono::milliseconds(1000);
      Clock::time_point first, second;
      int first_refusals = 0, second_refusals = 0;
      const auto answer = rink::LoadPlaybackRinkMapWhenFree(game, patience, [&] {
        const auto now = Clock::now();
        if (!returned) {
          if (first_refusals++ == 0)
            first = now;
          if (holder.holding() && now - first >= patience / 2) {
            holder.LetGo();
            at_next_open_name = ".game-operation.lock";
            at_next_open = &come_back;
          }
        } else {
          if (second_refusals++ == 0)
            second = now;
          if (now - second >= patience * 3 / 4)
            returned->LetGo();
        }
        return false;
      });
      at_next_open = nullptr;
      ok &= expect(
          returned && second_refusals >= 1,
          "The holder of the admission must have come back for the check's second request");
      ok &= expect(
          absl::IsUnavailable(answer.status()) && said(answer, busy),
          "The time refused at a check's first request for the admission must count against its second");
    }
    {
      // One patience for the calibration's artifact lock and the requests after it. The artifact lock is held until
      // it has refused the check for half the patience, and the configuration's lock, which the check asks for after
      // it, until it has refused the check for three quarters. The check must end at the configuration's lock with
      // that lock's answer. A count that began again once the artifact lock was given would let it in.
      HeldLock artifact(game, ".hstream-stitch.lock");
      HeldLock config(game, ".hstream-config.lock");
      ok &= expect(
          artifact.holding() && config.holding(),
          "The calibration's artifact lock and the configuration's lock must be held");
      const auto patience = std::chrono::milliseconds(1000);
      Clock::time_point first, second;
      int artifact_refusals = 0, config_refusals = 0;
      const auto answer = rink::LoadPlaybackRinkMapWhenFree(game, patience, [&] {
        const auto now = Clock::now();
        if (artifact.holding()) {
          if (artifact_refusals++ == 0)
            first = now;
          if (now - first >= patience / 2)
            artifact.LetGo();
        } else {
          if (config_refusals++ == 0)
            second = now;
          if (now - second >= patience * 3 / 4)
            config.LetGo();
        }
        return false;
      });
      ok &= expect(
          artifact_refusals >= 1 && config_refusals >= 1,
          "The calibration's artifact lock and then the configuration's must have refused the check");
      ok &= expect(
          absl::IsUnavailable(answer.status()) && said(answer, "Game config is being updated"),
          "The time refused at the calibration's artifact lock must count against the requests after it");
    }
    std::error_code ignored;
    fs::remove_all(game, ignored);
  }
  if (ok)
    std::cout << "PlaybackRinkMap tests passed\n";
  return ok ? 0 : 1;
}
