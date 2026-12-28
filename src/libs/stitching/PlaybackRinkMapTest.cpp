#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/TransactionState.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>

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
constexpr double pi = 3.14159265358979323846;
const cv::Matx33d camera(0, -1, 19, -1, 0, -3, 0, 0, -7);
cv::Point2d normalized(cv::Point2d point) {
  auto ray = camera * cv::Vec3d(point.x, point.y, 1);
  ray /= cv::norm(ray);
  return {
      (1800 - std::atan2(ray[1], ray[0]) * 1800 / pi - 900) / 1800, (900 - std::asin(ray[2]) * 1800 / pi - 300) / 1200};
}
} // namespace

int main(int argc, char** argv) {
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
    std::error_code ignored;
    fs::remove_all(game, ignored);
  }
  if (ok)
    std::cout << "PlaybackRinkMap tests passed\n";
  return ok ? 0 : 1;
}
