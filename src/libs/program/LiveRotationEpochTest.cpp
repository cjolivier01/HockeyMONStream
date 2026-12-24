#include "hstream/src/libs/program/LiveRotationEpoch.h"

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <tiffio.h>
#include <yaml-cpp/yaml.h>

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

namespace {
namespace fs = std::filesystem;
using hm::program::AdmitLiveRotation;
using hm::program::LiveRotationRun;
using hm::program::OutputEpoch;

bool failed = false;
void Check(bool ok, const std::string& message) {
  if (!ok) {
    std::cerr << "FAIL: " << message << '\n';
    failed = true;
  }
}

bool WriteMapping(const fs::path& path, uint32_t width, uint32_t height, float x_position) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  if (!tiff)
    return false;
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, height);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, x_position);
  TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
  std::vector<uint8_t> row(width, 0);
  bool ok = true;
  for (uint32_t y = 0; y < height; ++y)
    ok = ok && TIFFWriteScanline(tiff, row.data(), y, 0) >= 0;
  TIFFClose(tiff);
  return ok;
}

// A calibration the stitching library can name: two cameras' maps and a seam.
std::string Calibrate(const fs::path& game) {
  const fs::path state = game / "_hockeymon";
  fs::create_directories(state);
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    std::ofstream(state / name) << name << '\n';
  if (!WriteMapping(state / "mapping_0000.tif", 64, 32, 0.0f) ||
      !WriteMapping(state / "mapping_0001.tif", 64, 32, 32.0f))
    return {};
  const cv::Mat remap(32, 64, CV_16U, cv::Scalar(0));
  for (const char* name : {"mapping_0000_x.tif", "mapping_0000_y.tif", "mapping_0001_x.tif", "mapping_0001_y.tif"})
    if (!cv::imwrite((state / name).string(), remap))
      return {};
  cv::Mat seam(32, 96, CV_8U, cv::Scalar(0));
  seam.colRange(48, seam.cols).setTo(255);
  if (!cv::imwrite((state / "seam_file.png").string(), seam))
    return {};
  const auto lock = hm::stitching::lock_canvas_constraint_artifacts(game);
  if (!lock.ok())
    return {};
  return hm::stitching::stitch_artifact_generation_id_locked(game).value_or(std::string());
}

constexpr uint32_t kWidth = 96, kHeight = 32;
constexpr char kCorners[] = "1,2,3,4,5,6,7,8";
constexpr char kNoCorners[] = "0,0,0,0,0,0,0,0";

std::string Epoch(double degrees, const std::string& authorization, const std::string& scoreboard) {
  return hm::stitching::serialize_live_output_epoch({degrees, authorization, scoreboard});
}
} // namespace

int main() {
  const fs::path game = fs::temp_directory_path() / ("live-rotation-epoch-test-" + std::to_string(::getpid()));
  fs::remove_all(game);
  const std::string hugin = Calibrate(game);
  if (hugin.empty()) {
    std::cerr << "Cannot make the calibration fixture\n";
    return 2;
  }
  const fs::path settings = game / "_hockeymon" / "config.yaml";
  const auto output = [&](double degrees) {
    return hm::stitching::stitched_output_generation_id(hugin, degrees, kWidth, kHeight).value();
  };
  const auto edit = [&](const std::function<void(YAML::Node&)>& change) {
    YAML::Node saved = fs::exists(settings) ? YAML::LoadFile(settings.string()) : YAML::Node(YAML::NodeType::Map);
    change(saved);
    std::ofstream(settings) << saved << '\n';
  };
  const auto authorize = [&](double degrees, const char* id) {
    const auto authorization = hm::stitching::authorize_live_stitched_output_rotation(game.string(), degrees, id);
    if (!authorization.ok() || !*authorization) {
      std::cerr << "Cannot authorize " << degrees << ": " << authorization.status() << '\n';
      std::exit(2);
    }
    return *authorization;
  };
  const auto withdraw = [&] {
    edit([](YAML::Node& saved) {
      for (const char* key :
           {"stitched_output_pending_generation",
            "stitched_output_pending_authorization_id",
            "stitched_output_pending_owner_process",
            "stitched_output_pending_previous_generation",
            "stitched_output_pending_previous_authorization_id",
            "stitched_output_pending_previous_owner_process",
            "stitched_output_pending_completed_scoreboard_polygon"})
        saved["rink"].remove(key);
    });
  };
  edit([&](YAML::Node& saved) {
    saved["rink"]["stitched_output_generation"] = output(0);
    saved["rink"]["scoreboard"]["perspective_polygon"] = std::vector<std::vector<int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}};
  });

  // The stitcher's worker holds the artifacts' lock for as long as a mask
  // takes, and a command has to be answered sooner than that. Every epoch here
  // is checked while this test holds that lock: a check that waited for it
  // would not come back.
  const auto admit = [&](const LiveRotationRun& run, const std::string& value) {
    const auto artifacts = hm::stitching::lock_canvas_constraint_artifacts(game);
    if (!artifacts.ok()) {
      std::cerr << "Cannot take the artifacts' lock: " << artifacts.status() << '\n';
      std::exit(2);
    }
    auto answer = std::make_shared<std::promise<absl::StatusOr<hm::program::LiveRotation>>>();
    auto answered = answer->get_future();
    std::thread([run, value, answer] { answer->set_value(AdmitLiveRotation(run, value)); }).detach();
    if (answered.wait_for(std::chrono::seconds(20)) != std::future_status::ready) {
      std::cerr << "FAIL: an epoch's check waited for the artifacts' lock\n";
      std::_Exit(1);
    }
    return answered.get();
  };

  LiveRotationRun program;
  program.game = game;
  program.hugin_generation = hugin;
  program.width = kWidth;
  program.height = kHeight;
  program.makes_mask = true;
  LiveRotationRun stitched = program;
  stitched.makes_mask = false;

  // The desktop's epoch for a changed output: the authorization it wrote, and
  // the corners retired.
  const auto turn = authorize(4, "turn");
  Check(turn.scoreboard_property_value == kNoCorners, "A changed output's authorization retires the corners");
  for (const auto& run : {program, stitched}) {
    const auto admitted = admit(run, Epoch(4, "turn", kNoCorners));
    Check(
        admitted.ok() && admitted->degrees == 4 && admitted->epoch == OutputEpoch{output(4), "turn"} &&
            admitted->epoch.generation == turn.pending_generation && admitted->completed == output(0),
        "The authorized epoch was not admitted as the output it names: " + admitted.status().ToString());
  }
  // What the game does not back.
  Check(absl::IsAborted(admit(program, Epoch(5, "turn", kNoCorners)).status()), "Another rotation");
  Check(absl::IsAborted(admit(program, Epoch(4, "other", kNoCorners)).status()), "Another authorization");
  Check(absl::IsAborted(admit(program, Epoch(4, "turn", kCorners)).status()), "Corners it retired");
  Check(absl::IsAborted(admit(program, Epoch(4, "turn", "")).status()), "No word on the corners");
  Check(absl::IsAborted(admit(program, Epoch(0, "", "")).status()), "The old output while one is pending");
  Check(absl::IsAborted(admit(program, Epoch(4, "", "")).status()), "The pending output unnamed");
  {
    LiveRotationRun other = program;
    other.hugin_generation = hugin + "another";
    Check(
        absl::IsAborted(admit(other, Epoch(4, "turn", kNoCorners)).status()),
        "A run on another calibration than the game's");
    LiveRotationRun narrow = program;
    narrow.width = 64;
    Check(
        absl::IsAborted(admit(narrow, Epoch(4, "turn", kNoCorners)).status()),
        "A run on another canvas than the game's output");
    // A run that replays a recording produces the recording's output alone.
    LiveRotationRun replay = program;
    replay.fixed_output = output(0);
    const auto refused = admit(replay, Epoch(4, "turn", kNoCorners));
    Check(
        absl::IsFailedPrecondition(refused.status()) &&
            refused.status().message().find("replayed") != std::string::npos,
        "A rotation while a recording is replayed: " + refused.status().ToString());
    replay.fixed_output = output(4);
    Check(admit(replay, Epoch(4, "turn", kNoCorners)).ok(), "The replayed recording's own output");
    LiveRotationRun nameless = program;
    nameless.hugin_generation.clear();
    Check(absl::IsInvalidArgument(admit(nameless, Epoch(4, "turn", kNoCorners)).status()), "No calibration");
    // A run without a canvas: the library would name its output as a game of older software names one.
    LiveRotationRun sizeless = program;
    sizeless.width = sizeless.height = 0;
    Check(absl::IsInvalidArgument(admit(sizeless, Epoch(4, "turn", kNoCorners)).status()), "No canvas");
    Check(absl::IsInvalidArgument(admit(program, "turn").status()), "A value that is no epoch");
    // A rotation NVIDIA's stitcher is not given unchanged: Program's stitcher would make its mask, and none
    // is made for such an angle. Stitched playback, which makes none, is held to the game as before.
    const auto unnamed = admit(program, Epoch(12.345678, "turn", kNoCorners));
    Check(
        absl::IsFailedPrecondition(unnamed.status()) &&
            unnamed.status().message().find("12.3457") != std::string::npos,
        "A mask for an angle NVIDIA cannot name: " + unnamed.status().ToString());
    Check(
        absl::IsAborted(admit(stitched, Epoch(12.345678, "turn", kNoCorners)).status()),
        "Stitched playback at such an angle was not held to the game's authorization");
    Check(absl::IsInvalidArgument(admit(program, "0:nan").status()), "A rotation that is no number");
  }

  // A newer authorization supersedes it, and the superseded epoch is refused.
  authorize(6, "further");
  Check(absl::IsAborted(admit(program, Epoch(4, "turn", kNoCorners)).status()), "A superseded epoch");
  Check(admit(program, Epoch(6, "further", kNoCorners)).ok(), "The superseding epoch");

  // Turned back to the completed output while a change is pending: an
  // authorization again, of the same generation, and the corners held.
  const auto back = authorize(0, "back");
  Check(back.pending_generation == output(0) && back.scoreboard_property_value == kCorners, "Turned back");
  {
    const auto admitted = admit(program, Epoch(0, "back", kCorners));
    Check(admitted.ok() && admitted->epoch == OutputEpoch{output(0), "back"}, "The epoch that turns back");
    // The corners an epoch brings for the completed output are taken as the
    // authorization fixed them: the library's rule for those is its own.
    Check(admit(program, Epoch(0, "back", kNoCorners)).ok(), "Turned back, the corners as given");
  }

  // The desktop that wrote the authorization no longer runs.
  edit([](YAML::Node& saved) { saved["rink"]["stitched_output_pending_owner_process"] = "999999999:1"; });
  Check(absl::IsAborted(admit(program, Epoch(0, "back", kCorners)).status()), "An abandoned authorization");
  // What it left does not stand in the way of the output the game completed.
  {
    const auto admitted = admit(program, Epoch(0, "", ""));
    Check(
        admitted.ok() && admitted->epoch == OutputEpoch{output(0), ""},
        "The completed output, beside an abandoned one");
  }

  // Nothing pending. The desktop's authorization comes back empty for the
  // rotation the completed output has, and it sends neither an authorization
  // nor a scoreboard value.
  withdraw();
  {
    const auto same = hm::stitching::authorize_live_stitched_output_rotation(game.string(), 0, "same");
    Check(same.ok() && !*same, "An authorization for the completed rotation with nothing pending");
    const auto admitted = admit(program, Epoch(0, "", ""));
    Check(
        admitted.ok() && admitted->degrees == 0 && admitted->epoch == OutputEpoch{output(0), ""},
        "The completed output without an authorization: " + admitted.status().ToString());
    Check(admitted->completed == output(0), "An epoch without an authorization did not say the completed output");
    Check(absl::IsAborted(admit(program, Epoch(2, "", "")).status()), "A changed output unauthorized");
    Check(absl::IsAborted(admit(stitched, Epoch(2, "", "")).status()), "The same on Stitched playback");
    // Corners come with an authorization only.
    Check(absl::IsAborted(admit(program, Epoch(0, "", kCorners)).status()), "Corners without an authorization");
    Check(absl::IsAborted(admit(program, Epoch(0, "", kNoCorners)).status()), "No corners without one either");
  }

  // A mask of a selected time is made again from the frame the game kept.
  {
    const fs::path cameras = game / "cameras";
    fs::create_directories(cameras);
    std::ofstream(cameras / "left.mp4") << "left camera";
    std::ofstream(cameras / "right.mp4") << "right camera";
    const hm::stitching::RinkMaskInputLimits limits{1 << 20, 1 << 20};
    const auto keep = [&](uint32_t width,
                          const char* format,
                          uint32_t height = kHeight,
                          const std::string& calibration = {}) {
      hm::stitching::RinkMaskInputDescription frame;
      frame.width = width;
      frame.height = height;
      frame.format = format;
      frame.hugin_generation = calibration.empty() ? hugin : calibration;
      frame.hugin_fingerprint = std::string(64, 'a');
      frame.frame.selection = "-00:00:01";
      frame.frame.recording_time_ns = 5000000000ULL + width;
      frame.frame.sources = {{{cameras / "left.mp4", 12.5}, {cameras / "right.mp4", 13.5}}};
      const size_t pixel = std::strcmp(format, "rgba8") == 0 ? 4 : 8;
      const std::vector<unsigned char> pixels(size_t(width) * height * pixel, 7);
      const auto kept = hm::stitching::PublishRinkMaskInput(
          game, frame, limits, [&](uint32_t first, uint32_t rows, void* out, size_t row_bytes) {
            std::memcpy(out, pixels.data() + size_t(first) * row_bytes, size_t(rows) * row_bytes);
            return absl::OkStatus();
          });
      if (!kept.ok()) {
        std::cerr << "Cannot keep a mask frame: " << kept.status() << '\n';
        std::exit(2);
      }
      return kept->id;
    };
    const auto refer = [&](const std::string& id) {
      edit([&](YAML::Node& saved) {
        if (id.empty())
          saved["rink"]["mask_frame"].remove("input_id");
        else
          saved["rink"]["mask_frame"]["input_id"] = id;
      });
    };
    LiveRotationRun timed = program;
    timed.kept_frame_format = "half4-bits";
    const std::string usable = keep(kWidth, "half4-bits"), narrow = keep(64, "half4-bits"),
                      eight_bit = keep(kWidth, "rgba8"), low = keep(kWidth, "half4-bits", 16),
                      foreign = keep(kWidth, "half4-bits", kHeight, hugin + "another");
    // A directory in the store that no frame's name could be: the usable frame under 64 other characters.
    const fs::path store = game / "_hockeymon" / "rink-mask-input";
    const std::string misnamed(64, 'g');
    fs::copy(store / usable, store / misnamed, fs::copy_options::recursive);
    authorize(4, "timed");
    const std::string epoch = Epoch(4, "timed", kNoCorners);
    const auto refused = [&](const LiveRotationRun& run, const char* word) {
      const auto status = admit(run, epoch).status();
      return absl::IsFailedPrecondition(status) && status.message().find(word) != std::string::npos &&
          status.message().find("set the rotation and play") != std::string::npos;
    };
    Check(refused(timed, "kept no recording frame"), "A timed mask without a kept frame");
    // A mask of the frame being stitched, and a run that makes no mask, need none.
    Check(admit(program, epoch).ok(), "An automatic mask asked for a kept frame");
    LiveRotationRun timed_stitched = timed;
    timed_stitched.makes_mask = false;
    Check(admit(timed_stitched, epoch).ok(), "Stitched playback asked for a kept frame");
    refer(usable);
    Check(admit(timed, epoch).ok(), "A timed mask with its kept frame");
    refer(narrow);
    Check(refused(timed, "another calibration, canvas or precision"), "A kept frame of another canvas");
    refer(eight_bit);
    Check(refused(timed, "another calibration, canvas or precision"), "A kept frame of another precision");
    refer(low);
    Check(refused(timed, "another calibration, canvas or precision"), "A kept frame of another canvas height");
    refer(foreign);
    Check(refused(timed, "another calibration, canvas or precision"), "A kept frame of another calibration");
    refer(misnamed);
    Check(refused(timed, "kept no recording frame"), "A name of 64 characters that are no frame's");
    // A description this cannot read is the stitcher's to judge.
    refer(usable);
    std::ofstream(game / "_hockeymon" / "rink-mask-input" / usable / "manifest.yaml") << "version: [";
    Check(admit(timed, epoch).ok(), "An unreadable description was judged here");
    refer("../" + usable);
    Check(refused(timed, "kept no recording frame"), "A name that is no frame's");
    refer(std::string(64, 'b'));
    Check(refused(timed, "kept no recording frame"), "A kept frame that is not there");
    // Turned back to the output whose mask is the saved one: nothing is made, so no frame is asked for.
    authorize(0, "timed-back");
    Check(admit(timed, Epoch(0, "timed-back", kCorners)).ok(), "The saved mask's own output");
    withdraw();
  }

  // A game that names no output: Stitched playback before a mask exists. The
  // desktop's authorization is empty there, and nothing is bound to the output.
  edit([](YAML::Node& saved) { saved["rink"].remove("stitched_output_generation"); });
  {
    const auto unnamed = hm::stitching::authorize_live_stitched_output_rotation(game.string(), 3, "unnamed");
    Check(unnamed.ok() && !*unnamed, "An authorization in a game that names no output");
    const auto admitted = admit(stitched, Epoch(3, "", ""));
    Check(admitted.ok() && admitted->epoch == OutputEpoch{output(3), ""}, "Stitched playback of a game without a mask");
    Check(absl::IsAborted(admit(program, Epoch(3, "", "")).status()), "Program without a saved output");
  }

  // Corners chosen on a turned output are given to the stitcher as its epoch's own. The epoch is the one the
  // stitcher has, as its property gives it: the same rotation and authorization, with the chosen corners.
  {
    using hm::program::EpochWithChosenCorners;
    const char* const chosen = "140.000000,120.000000,340.000000,120.000000,340.000000,200.000000,140.000000,200.5";
    const auto again =
        hm::stitching::parse_live_output_epoch(EpochWithChosenCorners(Epoch(4, "turn", kNoCorners), chosen));
    Check(
        again.ok() && again->post_stitch_rotate_degrees == 4 && again->authorization_id == "turn" &&
            again->scoreboard_property_value == chosen,
        "Corners chosen on a turned output did not become its epoch's");
    // The launch's output and one the desktop sent again without an authorization carry no corners: the
    // stitcher uses the corners it is given for their rotation, and keeps its epoch.
    Check(EpochWithChosenCorners(Epoch(4, "", ""), chosen).empty(), "An epoch without corners was given some");
    Check(EpochWithChosenCorners("0:4", chosen).empty(), "The launch's epoch was given corners");
    // An epoch that has them is not given again, and a value that does not read gives nothing.
    Check(EpochWithChosenCorners(Epoch(4, "turn", chosen), chosen).empty(), "An epoch was given the corners it has");
    // A second selection on the turned output replaces the corners the first one gave its epoch.
    const auto moved =
        hm::stitching::parse_live_output_epoch(EpochWithChosenCorners(Epoch(4, "turn", chosen), kCorners));
    Check(
        moved.ok() && moved->authorization_id == "turn" && moved->scoreboard_property_value == kCorners,
        "Corners chosen again on a turned output did not replace the ones its epoch carried");
    Check(EpochWithChosenCorners("", chosen).empty() && EpochWithChosenCorners("turn", chosen).empty(), "No epoch");
  }

  fs::remove_all(game);
  return failed ? 1 : 0;
}
