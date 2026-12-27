#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include <unistd.h>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "nvbufsurface.h"

namespace {

class TestPlayCropperPriv : public hm::playcropper::PlayCropperPriv {
 public:
  using PlayCropperPriv::PlayCropperPriv;

  void HoldProcessingLock(std::promise<void>& held, std::future<void>& release) {
    absl::WriterMutexLock lock(&mu_process_);
    held.set_value();
    release.wait();
  }

  bool ApplyScoreboardEpoch(const NvDsFrameMeta* frame_meta) {
    return ApplyScoreboardOutputEpoch(frame_meta).ok();
  }
  bool scoreboard_disabled() const {
    return scoreboard_disabled_;
  }
  size_t scoreboard_point_count() const {
    return scoreboard_perspective_polygion_.size();
  }
  cv::Point2f scoreboard_first_point() const {
    return scoreboard_perspective_polygion_.empty() ? cv::Point2f{} : scoreboard_perspective_polygion_.front();
  }
  std::chrono::steady_clock::time_point scoreboard_config_poll_after() const {
    return scoreboard_config_poll_after_;
  }
  void expire_scoreboard_config_poll_interval() {
    scoreboard_config_poll_after_ = std::chrono::steady_clock::time_point{};
  }
  void enable_hidden_reader() {
    auto reader = hm::scoreboard::Observer::Create(
        {hm::scoreboard::DisplayMode::kNone,
         R"({"schema":"hstream-scoreboard-layout-v1","name":"fixture","size":[24,48],
            "fields":{"period":{"number":{"digits":[[0,0,24,48]]}}}})",
         10,
         false});
    scoreboard_observer_ = std::move(reader.value());
    show_scoreboard_ = false;
  }
  void set_config_file(const std::string& config_file) {
    config_file_ = config_file;
  }
  absl::Status EnsureScoreboardConfigured(hm::surface::Surface stitched_surface, const NvDsFrameMeta* frame_meta) {
    return EnsureScoreboardPerspectiveConfigured(stitched_surface, frame_meta);
  }
  // What the cropper does with the board of a stitched frame, for a hidden reader. The frame has no
  // picture. A frame the cropper hands to the reader is refused there, before any GPU work, because the
  // picture is smaller than the corners: that refusal says the frame reached the reader. A frame the
  // cropper keeps from the reader comes back without an error. `said` is what the cropper printed.
  enum class Board { kRead, kPassedOver, kFailed };
  Board TakeBoard(const NvDsFrameMeta* frame_meta, std::string* said) {
    NvBufSurfaceParams empty{};
    empty.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    std::ostringstream printed;
    std::streambuf* const console = std::cout.rdbuf(printed.rdbuf());
    const absl::Status status =
        RenderScoreboard(hm::surface::Surface(&empty), hm::surface::Surface(&empty), frame_meta, nullptr);
    std::cout.rdbuf(console);
    *said = printed.str();
    if (status.ok())
      return Board::kPassedOver;
    return absl::IsInvalidArgument(status) && status.message() == "Reading corners outside scoreboard source"
        ? Board::kRead
        : Board::kFailed;
  }
};

int synchronize_calls = 0;
int synchronize_failures_remaining = 0;
cudaStream_t synchronized_stream = nullptr;

cudaError_t fake_stream_synchronize(cudaStream_t stream) {
  ++synchronize_calls;
  synchronized_stream = stream;
  if (synchronize_failures_remaining > 0) {
    --synchronize_failures_remaining;
    return cudaErrorUnknown;
  }
  return cudaSuccess;
}

bool expect_size(
    hm::playcropper::PlayCropperPriv& cropper,
    size_t input_width,
    size_t input_height,
    guint input_batch_capacity,
    guint input_filled,
    size_t expected_width,
    size_t expected_height) {
  std::vector<NvBufSurfaceParams> surface_params(input_batch_capacity);
  for (NvBufSurfaceParams& params : surface_params) {
    params.width = input_width;
    params.height = input_height;
  }

  NvBufSurface surface{};
  surface.batchSize = input_batch_capacity;
  surface.numFilled = input_filled;
  surface.surfaceList = surface_params.data();

  auto size = cropper.PrepareRuntimeOutputSize(nullptr, &surface);
  if (!size.ok()) {
    std::cerr << "PrepareRuntimeOutputSize failed: " << size.status() << std::endl;
    return false;
  }
  if (size->width != expected_width || size->height != expected_height || size->batch_size != input_batch_capacity) {
    std::cerr << "Unexpected runtime size: " << size->width << "x" << size->height << " batch " << size->batch_size
              << ", expected: " << expected_width << "x" << expected_height << " batch " << input_batch_capacity
              << std::endl;
    return false;
  }
  return true;
}

bool write_game_config(const std::filesystem::path& game_dir, const char* contents) {
  std::filesystem::create_directories(game_dir / "_hockeymon");
  std::ofstream config(game_dir / "_hockeymon/config.yaml", std::ios::binary | std::ios::trunc);
  config << contents;
  config.close();
  return config.good();
}

// An unconfigured scoreboard re-reads the game config so that a polygon
// published while the pipeline is running is picked up without a restart. That
// re-read takes the game config and rink transaction locks and parses YAML, so
// it must be rate limited rather than run once per frame -- and rate limiting
// must not cost the late pickup.
bool scoreboard_config_polling_is_rate_limited() {
  namespace fs = std::filesystem;
  const char* bazel_test_tmpdir = std::getenv("TEST_TMPDIR");
  const fs::path temporary_root = bazel_test_tmpdir ? fs::path(bazel_test_tmpdir) : fs::temp_directory_path();
  const fs::path game_dir = temporary_root / ("hstream-playcropper-scoreboard-" + std::to_string(::getpid()));
  std::error_code error;
  fs::remove_all(game_dir, error);
  if (!fs::create_directories(game_dir, error) || error) {
    std::cerr << "Could not create the scoreboard polling fixture directory\n";
    return false;
  }
  struct DirectoryCleanup {
    fs::path path;
    ~DirectoryCleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{game_dir};

  // No s.png and no stitched-output frame metadata, so the one-shot
  // configuration attempt stops before it would launch the interactive
  // selector. Only the config re-read above it is under test here.
  if (!write_game_config(game_dir, "rink:\n  scoreboard: {}\n")) {
    std::cerr << "Could not write the unconfigured scoreboard fixture config\n";
    return false;
  }

  TestPlayCropperPriv cropper(/*gpu_id=*/0, /*batch_size=*/1);
  cropper.set_config_file(game_dir.string());
  NvBufSurfaceParams stitched_params{};
  const hm::surface::Surface stitched_surface(&stitched_params);
  {
    TestPlayCropperPriv reader(0, 1);
    reader.set_config_file(game_dir.string());
    reader.enable_hidden_reader();
    const char* original = g_getenv("HSTREAM_PROGRAM_BATCH");
    const std::optional<std::string> saved = original ? std::optional<std::string>(original) : std::nullopt;
    g_setenv("HSTREAM_PROGRAM_BATCH", "1", TRUE);
    const auto missing = reader.EnsureScoreboardConfigured(stitched_surface, nullptr);
    if (saved)
      g_setenv("HSTREAM_PROGRAM_BATCH", saved->c_str(), TRUE);
    else
      g_unsetenv("HSTREAM_PROGRAM_BATCH");
    if (!absl::IsFailedPrecondition(missing) || missing.message().find("corners") == std::string::npos) {
      std::cerr << "Detached recognition must report missing scoreboard corners before producing output\n";
      return false;
    }
  }
  // A reader with the real inset hidden still opens the initial selector.
  // The fixture has no stitched image, so it stops at the metadata check.
  cropper.enable_hidden_reader();
  const auto before_first_frame = std::chrono::steady_clock::now();

  const auto interactive = cropper.EnsureScoreboardConfigured(stitched_surface, nullptr);
  if (!absl::IsFailedPrecondition(interactive) || interactive.message().find("generation") == std::string::npos ||
      cropper.scoreboard_point_count() != 0) {
    std::cerr << "An unconfigured scoreboard must read the game config on its first frame\n";
    return false;
  }
  // A non-trivial interval, not merely a non-zero one: the skip below is
  // guarded on this deadline, so a degenerate interval would silently turn it
  // into a no-op rather than a failure.
  const auto armed = cropper.scoreboard_config_poll_after();
  if (armed - before_first_frame < std::chrono::milliseconds(100)) {
    std::cerr << "A game-config re-read must arm the next poll before returning\n";
    return false;
  }

  if (!write_game_config(
          game_dir, "rink:\n  scoreboard:\n    perspective_polygon: [[1, 2], [3, 4], [5, 6], [7, 8]]\n")) {
    std::cerr << "Could not publish the scoreboard fixture polygon\n";
    return false;
  }

  // The armed interval has not elapsed, so the frames right behind the first
  // one must skip the locks and the YAML parse entirely. Guarded on the armed
  // deadline so a host that stalled past it skips the check instead of failing.
  if (std::chrono::steady_clock::now() < armed &&
      (!cropper.EnsureScoreboardConfigured(stitched_surface, nullptr).ok() || cropper.scoreboard_point_count() != 0)) {
    std::cerr << "Frames inside the poll interval must not re-read the game config\n";
    return false;
  }

  cropper.expire_scoreboard_config_poll_interval();
  if (!cropper.EnsureScoreboardConfigured(stitched_surface, nullptr).ok() || cropper.scoreboard_point_count() != 4 ||
      cropper.scoreboard_first_point() != cv::Point2f(1.0f, 2.0f) || cropper.scoreboard_disabled()) {
    std::cerr << "A scoreboard polygon published mid-run must still be picked up without a restart\n";
    return false;
  }

  // Publishing a different polygon with the interval already elapsed must not
  // change anything: a configured scoreboard stops re-reading altogether, so
  // neither the re-read nor its log line can repeat per frame.
  if (!write_game_config(
          game_dir, "rink:\n  scoreboard:\n    perspective_polygon: [[9, 10], [11, 12], [13, 14], [15, 16]]\n")) {
    std::cerr << "Could not publish the replacement scoreboard fixture polygon\n";
    return false;
  }
  cropper.expire_scoreboard_config_poll_interval();
  if (!cropper.EnsureScoreboardConfigured(stitched_surface, nullptr).ok() || cropper.scoreboard_point_count() != 4 ||
      cropper.scoreboard_first_point() != cv::Point2f(1.0f, 2.0f)) {
    std::cerr << "A configured scoreboard must stop re-reading the game config\n";
    return false;
  }
  return true;
}

// The reader samples the board inside the cropper's corners, in the stitched frame. A stitcher that
// tones the panorama says on each frame inside which corners it left the pixels as the cameras gave
// them. The cropper hands the reader a frame that says nothing, one that was not toned, and one that
// was left untoned at the corners in force here: the cropper's own, a command's, or an output
// epoch's. Any other frame is toned where the reader would sample it and is kept from the reader.
// The cropper says when the reader starts to wait, and for how many frames it waited when it reads
// again.
bool scoreboard_is_read_where_the_stitcher_left_it() {
  using Tone = hm::stitching::StitchedScoreboardTone;
  using Board = TestPlayCropperPriv::Board;
  const Tone::Corners corners{{{40.0f, 6.0f}, {90.0f, 6.0f}, {90.0f, 22.0f}, {40.0f, 22.0f}}};
  const Tone::Corners moved{{{42.0f, 6.0f}, {92.0f, 6.0f}, {92.0f, 22.0f}, {42.0f, 22.0f}}};
  const Tone::Corners epochs{{{1.0f, 2.0f}, {3.0f, 4.0f}, {5.0f, 6.0f}, {7.0f, 8.0f}}};
  const std::string waits = "Scoreboard readings wait for a frame the stitcher left untoned at their corners\n";
  const auto resumes = [](const char* frames) {
    return std::string("Scoreboard readings resume after ") + frames + " the stitcher toned at their corners\n";
  };
  NvDsBatchMeta* batch = nvds_create_batch_meta(32);
  if (!batch)
    return false;
  bool ok = true;
  const auto expect = [&ok](bool condition, const std::string& what) {
    if (!condition) {
      std::cerr << "Scoreboard tone at the cropper: " << what << '\n';
      ok = false;
    }
  };
  uint64_t frames = 0;
  // The next stitched frame: one that says this of its scoreboard, or nothing where no stitcher
  // stamped it, with an output epoch's corners where given.
  const auto stitched = [&](const std::optional<Tone>& tone, const char* epoch_corners = "") {
    NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
    if (frame) {
      frame->base_meta.batch_meta = batch;
      frame->buf_pts = ++frames * 16'683'333;
      if (tone &&
          !hm::stitching::add_stitched_output_generation_meta(
              frame, "generation-a", *epoch_corners ? "authorization-a" : "", epoch_corners, "maps", *tone))
        frame = nullptr;
    }
    expect(frame != nullptr, "could not make a stitched frame");
    return frame;
  };
  TestPlayCropperPriv cropper(/*gpu_id=*/0, /*batch_size=*/1);
  cropper.enable_hidden_reader();
  // The cropper took this frame's board as `board`, and printed `said`.
  const auto took = [&](const NvDsFrameMeta* frame, Board board, const std::string& said, const char* what) {
    std::string printed;
    const Board taken = frame ? cropper.TakeBoard(frame, &printed) : Board::kFailed;
    expect(taken != Board::kFailed, std::string("the cropper failed on a frame: ") + what);
    expect(
        taken == board,
        std::string(what) + (board == Board::kRead ? ": the frame was kept from the reader" : ": the frame was read"));
    expect(printed == said, std::string(what) + ": the cropper said \"" + printed + "\"");
  };
  expect(
      cropper.SetProperty({"scoreboard-perspective-polygon", "40,6,90,6,90,22,40,22"}),
      "the cropper refused its corners");
  took(stitched(std::nullopt), Board::kRead, "", "a frame that says nothing of its tones");
  took(stitched(Tone{}), Board::kRead, "", "a frame that was not toned");
  took(stitched(Tone{true, corners}), Board::kRead, "", "a frame left untoned at the cropper's corners");
  // A wait begins at the first frame toned at the corners, is said once, and ends at the first frame
  // that was left untoned there, with the number of frames passed over.
  took(stitched(Tone{true, std::nullopt}), Board::kPassedOver, waits, "a frame toned whole");
  took(stitched(Tone{true, moved}), Board::kPassedOver, "", "a frame left untoned at other corners");
  took(stitched(Tone{true, corners}), Board::kRead, resumes("2 frames"), "the first frame left untoned again");
  took(stitched(Tone{true, corners}), Board::kRead, "", "the frame after the wait");
  // A command moves the cropper's corners. The frames stitched before the stitcher followed name
  // the old ones.
  expect(
      cropper.SetProperty({"scoreboard-perspective-polygon", "42,6,92,6,92,22,42,22"}),
      "the cropper refused a command's corners");
  took(
      stitched(Tone{true, corners}),
      Board::kPassedOver,
      waits,
      "a frame left untoned at the corners a command replaced");
  took(stitched(Tone{true, moved}), Board::kRead, resumes("1 frame"), "a frame left untoned at a command's corners");
  // An output epoch's corners are the cropper's from the frame that carries them. A frame of that
  // epoch that was stitched without them is not read.
  const NvDsFrameMeta* const epoch_left = stitched(Tone{true, epochs}, "1,2,3,4,5,6,7,8");
  expect(epoch_left && cropper.ApplyScoreboardEpoch(epoch_left), "the cropper refused an epoch's corners");
  took(epoch_left, Board::kRead, "", "a frame left untoned at its epoch's corners");
  took(
      stitched(Tone{true, std::nullopt}, "1,2,3,4,5,6,7,8"),
      Board::kPassedOver,
      waits,
      "a frame toned whole under an epoch with corners");
  took(stitched(Tone{true, moved}), Board::kPassedOver, "", "a frame left untoned at corners an epoch replaced");
  // An epoch that switches the scoreboard off leaves the reader no corners: no frame is read, and
  // none is waited for.
  const NvDsFrameMeta* const epoch_off = stitched(Tone{true, std::nullopt}, "0,0,0,0,0,0,0,0");
  expect(epoch_off && cropper.ApplyScoreboardEpoch(epoch_off), "the cropper refused an epoch without a scoreboard");
  took(epoch_off, Board::kPassedOver, "", "a frame of an epoch without a scoreboard");
  took(stitched(Tone{}), Board::kPassedOver, "", "an untoned frame while the scoreboard is off");
  // Corners once more: the wait the epoch ended is not resumed, and a new one is said.
  expect(
      cropper.SetProperty({"scoreboard-perspective-polygon", "40,6,90,6,90,22,40,22"}),
      "the cropper refused corners after an epoch without a scoreboard");
  took(stitched(Tone{true, corners}), Board::kRead, "", "a frame left untoned at corners given after the epoch");
  took(stitched(Tone{true, std::nullopt}), Board::kPassedOver, waits, "a frame toned whole after the epoch");
  nvds_destroy_batch_meta(batch);
  return ok;
}

} // namespace

int main() {
  gst_init(nullptr, nullptr);
  if (!scoreboard_is_read_where_the_stitcher_left_it())
    return 1;
  {
    TestPlayCropperPriv waiting_cropper(0, 1);
    std::promise<void> held, release;
    auto released = release.get_future();
    std::thread worker([&] { waiting_cropper.HoldProcessingLock(held, released); });
    held.get_future().wait();
    auto readback = std::async(std::launch::async, [&] { return waiting_cropper.FixedEdgeRotationAngles(); });
    const bool readback_prompt = readback.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    auto cancel = std::async(std::launch::async, [&] {
      return waiting_cropper.SetProperty({"scoreboard-position", "upper-center"}) &&
          waiting_cropper.SetProperty({"scoreboard-reselect", "1"}) &&
          waiting_cropper.SetProperty({"cancel-pending-work", "1"});
    });
    const bool prompt = cancel.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    release.set_value();
    worker.join();
    NvBufSurfaceParams params{};
    if (!readback_prompt || !readback.get().has_value() || !prompt || !cancel.get() ||
        !waiting_cropper.EnsureScoreboardConfigured(hm::surface::Surface(&params), nullptr).ok()) {
      std::cerr << "Cancelling selection must bypass the video worker lock and prevent a new selector\n";
      return 1;
    }
  }

  {
    TestPlayCropperPriv cropper(0, 1);
    if (!cropper.SetProperty({"fixed-edge-rotation-angle", "12.75"}) ||
        !cropper.SetProperty({"fixed-edge-rotation-angle-right", "-1.5"}) ||
        cropper.FixedEdgeRotationAngles() != std::make_optional(std::make_pair(12.75F, -1.5F)) ||
        cropper.SetProperty({"fixed-edge-rotation-angle-left", "nan"}) ||
        cropper.FixedEdgeRotationAngles() != std::make_optional(std::make_pair(12.75F, -1.5F))) {
      std::cerr << "Fixed-edge readback must retain exact active generic/side settings after rejection\n";
      return 1;
    }
  }
  const hm::BBox left_tracking_box(100, 50, 300, 250);
  const hm::playcropper::FrameTransformGeometry no_crop_transform = hm::playcropper::CalculateFrameTransformGeometry(
      /*input_width=*/1000,
      /*input_height=*/500,
      left_tracking_box,
      /*no_crop=*/true,
      /*fixed_edge_rotation_angle_left=*/10.0f,
      /*fixed_edge_rotation_angle_right=*/10.0f);
  if (no_crop_transform.source_rect.left != 0 || no_crop_transform.source_rect.top != 0 ||
      no_crop_transform.source_rect.right != 1000 || no_crop_transform.source_rect.bottom != 500 ||
      no_crop_transform.crop_box.left != 0 || no_crop_transform.crop_box.top != 0 ||
      no_crop_transform.crop_box.right != 1000 || no_crop_transform.crop_box.bottom != 500 ||
      no_crop_transform.anchor_point.x != left_tracking_box.center().x ||
      no_crop_transform.anchor_point.y != left_tracking_box.center().y ||
      std::abs(no_crop_transform.angle - 6.0f) > 1e-6f) {
    std::cerr << "No-crop must preserve full-frame output while rotating around the tracked camera box\n";
    return 1;
  }
  const hm::playcropper::FrameTransformGeometry cropped_transform = hm::playcropper::CalculateFrameTransformGeometry(
      /*input_width=*/1000,
      /*input_height=*/500,
      left_tracking_box,
      /*no_crop=*/false,
      /*fixed_edge_rotation_angle_left=*/10.0f,
      /*fixed_edge_rotation_angle_right=*/10.0f);
  if (cropped_transform.source_rect.left != 100 || cropped_transform.source_rect.right != 300 ||
      cropped_transform.crop_box.left != 0 || cropped_transform.crop_box.right != 200 ||
      cropped_transform.anchor_point.x != 100 || cropped_transform.anchor_point.y != 150 ||
      std::abs(cropped_transform.angle - 6.0f) > 1e-6f) {
    std::cerr << "Cropped transform geometry changed while adding no-crop rotation support\n";
    return 1;
  }

  TestPlayCropperPriv cropper(/*gpu_id=*/0, /*batch_size=*/1);
  if (!expect_size(
          cropper,
          /*input_width=*/12102,
          /*input_height=*/5153,
          /*input_batch_capacity=*/2,
          /*input_filled=*/1,
          9158,
          5152)) {
    return 1;
  }

  if (!cropper.SetProperty({"runtime-output-max-width", "3840"})) {
    return 1;
  }
  if (!cropper.SetProperty({"runtime-output-max-height", "2160"})) {
    return 1;
  }
  if (!cropper.SetProperty({"scoreboard-perspective-polygon", "1,2,3,4,5,6,7,8"}) ||
      cropper.SetProperty({"scoreboard-perspective-polygon", "1,2,3"}) ||
      cropper.SetProperty({"scoreboard-perspective-polygon", "1,2,3,4,5,6,7,nan"}) ||
      !cropper.SetProperty({"scoreboard-perspective-polygon", "0,0,0,0,0,0,0,0"})) {
    std::cerr << "Scoreboard runtime geometry must require four finite points and accept the disabled sentinel"
              << std::endl;
    return 1;
  }
  using Position = hm::scoreboard::Position;
  if (!cropper.SetProperty({"scoreboard-position", "upper-left"}) ||
      !cropper.SetProperty({"scoreboard-position", "upper-center"}) ||
      !cropper.SetProperty({"scoreboard-position", "upper-right"}) ||
      cropper.SetProperty({"scoreboard-position", "lower-left"}) || cropper.SetProperty({"scoreboard-reselect", "0"}) ||
      hm::scoreboard::HorizontalOffset(Position::kUpperLeft, 1920, 320) != 0 ||
      hm::scoreboard::HorizontalOffset(Position::kUpperCenter, 1920, 320) != 800 ||
      hm::scoreboard::HorizontalOffset(Position::kUpperRight, 1920, 320) != 1600 ||
      hm::scoreboard::HorizontalOffset(Position::kUpperRight, 1920, 2400) != 0) {
    std::cerr << "Scoreboard placement accepts only the three upper positions and stays inside the output\n";
    return 1;
  }
  if (!cropper.SetProperty({"shadow-lift", "75"}) || cropper.SetProperty({"shadow-lift", "-1"}) ||
      cropper.SetProperty({"shadow-lift", "101"}) || cropper.SetProperty({"shadow-lift", "nan"})) {
    std::cerr << "Shadow lift should accept finite percentages from 0 through 100 only" << std::endl;
    return 1;
  }
  if (!cropper.SetProperty({"shadow-lift-black-point", "true"}) ||
      !cropper.SetProperty({"shadow-lift-black-point", "FALSE"}) ||
      !cropper.SetProperty({"shadow-lift-black-point", " 1 "}) ||
      !cropper.SetProperty({"shadow-lift-black-point", "0"}) ||
      cropper.SetProperty({"shadow-lift-black-point", "yes"}) ||
      cropper.SetProperty({"shadow-lift-black-point", "2"}) || cropper.SetProperty({"shadow-lift-black-point", ""})) {
    std::cerr << "Shadow black-point lift should accept only true, false, 1, or 0" << std::endl;
    return 1;
  }
  if (!cropper.SetProperty({"exposure", "0"}) || !cropper.SetProperty({"exposure", "0.3"}) ||
      !cropper.SetProperty({"exposure", "1.3"}) || cropper.SetProperty({"exposure", "-0.01"}) ||
      cropper.SetProperty({"exposure", "1.31"}) || cropper.SetProperty({"exposure", "nan"})) {
    std::cerr << "Exposure should accept finite settings from 0.0 through 1.3 only" << std::endl;
    return 1;
  }
  if (!expect_size(
          cropper,
          /*input_width=*/12102,
          /*input_height=*/5153,
          /*input_batch_capacity=*/2,
          /*input_filled=*/1,
          3838,
          2160)) {
    return 1;
  }

  if (!expect_size(
          cropper,
          /*input_width=*/12102,
          /*input_height=*/5153,
          /*input_batch_capacity=*/2,
          /*input_filled=*/2,
          3838,
          2160)) {
    return 1;
  }

  if (!cropper.SetProperty({"no-crop", "1"})) {
    return 1;
  }
  if (!expect_size(
          cropper,
          /*input_width=*/12102,
          /*input_height=*/5153,
          /*input_batch_capacity=*/2,
          /*input_filled=*/1,
          3840,
          1634)) {
    std::cerr << "No-crop output must preserve the full input aspect ratio\n";
    return 1;
  }
  if (!expect_size(
          cropper,
          /*input_width=*/12102,
          /*input_height=*/5153,
          /*input_batch_capacity=*/2,
          /*input_filled=*/2,
          3840,
          1634)) {
    return 1;
  }

  NvBufSurface empty_surface{};
  auto empty_result = cropper.PrepareRuntimeOutputSize(nullptr, &empty_surface);
  if (empty_result.ok()) {
    std::cerr << "Expected empty input surface to fail" << std::endl;
    return 1;
  }

  NvBufSurfaceParams invalid_params{};
  NvBufSurface invalid_surface{};
  invalid_surface.batchSize = 1;
  invalid_surface.numFilled = 2;
  invalid_surface.surfaceList = &invalid_params;
  auto invalid_result = cropper.PrepareRuntimeOutputSize(nullptr, &invalid_surface);
  if (invalid_result.ok()) {
    std::cerr << "Expected an input fill count larger than capacity to fail" << std::endl;
    return 1;
  }

  NvDsBatchMeta* batch_meta = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame_meta = batch_meta ? nvds_acquire_frame_meta_from_pool(batch_meta) : nullptr;
  if (!batch_meta || !frame_meta) {
    std::cerr << "Could not construct preview metadata safety fixture\n";
    if (batch_meta)
      nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  frame_meta->base_meta.batch_meta = batch_meta;
  if (!hm::stitching::add_stitched_output_generation_meta(
          frame_meta, "generation-b", "authorization-b", "0,0,0,0,0,0,0,0") ||
      !cropper.ApplyScoreboardEpoch(frame_meta) || !cropper.scoreboard_disabled() ||
      cropper.scoreboard_point_count() != 0) {
    std::cerr << "A disabled scoreboard epoch must apply only with its stitched frame metadata\n";
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  NvDsFrameMeta* restored_frame_meta = nvds_acquire_frame_meta_from_pool(batch_meta);
  if (!restored_frame_meta) {
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  restored_frame_meta->base_meta.batch_meta = batch_meta;
  if (!hm::stitching::add_stitched_output_generation_meta(
          restored_frame_meta, "generation-a", "authorization-a", "1,2,3,4,5,6,7,8") ||
      !cropper.ApplyScoreboardEpoch(restored_frame_meta) || cropper.scoreboard_disabled() ||
      cropper.scoreboard_point_count() != 4 || cropper.scoreboard_first_point() != cv::Point2f(1.0f, 2.0f)) {
    std::cerr << "A restored scoreboard epoch must apply only with its stitched frame metadata\n";
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  if (!cropper.SetProperty({"scoreboard-perspective-polygon", "9,10,11,12,13,14,15,16"}) ||
      cropper.scoreboard_first_point() != cv::Point2f(9.0f, 10.0f) ||
      !cropper.ApplyScoreboardEpoch(restored_frame_meta) ||
      cropper.scoreboard_first_point() != cv::Point2f(1.0f, 2.0f)) {
    std::cerr << "A direct scoreboard update must not suppress the authoritative frame epoch\n";
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  const hm::preview_overlay::PlayCropperTransform preview_transform{};
  const cudaStream_t fake_stream = reinterpret_cast<cudaStream_t>(0x1234);
  synchronize_calls = 0;
  synchronized_stream = nullptr;
  {
    hm::playcropper::CudaStreamCompletionFence fence(fake_stream, fake_stream_synchronize);
    fence.MarkSubmitted();
    if (hm::preview_overlay::add_playcropper_transform_meta(
            frame_meta,
            preview_transform,
            hm::preview_overlay::PlayCropperTransformAttachmentInjection::kPoolExhausted)) {
      std::cerr << "Injected user-meta pool exhaustion unexpectedly attached a transform\n";
      nvds_destroy_batch_meta(batch_meta);
      return 1;
    }
    // Models any diagnostic failure after output work has already been queued:
    // scope exit must fence the borrowed output before pool reuse.
  }
  if (synchronize_calls != 1 || synchronized_stream != fake_stream) {
    std::cerr << "Post-submit diagnostic failure did not synchronize before output recycle\n";
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  synchronize_calls = 0;
  {
    hm::playcropper::CudaStreamCompletionFence fence(fake_stream, fake_stream_synchronize);
    fence.MarkSubmitted();
    if (!hm::preview_overlay::add_playcropper_transform_meta(frame_meta, preview_transform) ||
        fence.Synchronize() != cudaSuccess) {
      std::cerr << "Normal preview metadata flow or explicit stream synchronization failed\n";
      nvds_destroy_batch_meta(batch_meta);
      return 1;
    }
  }
  if (synchronize_calls != 1) {
    std::cerr << "Normal stream completion was skipped or synchronized twice\n";
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  synchronize_calls = 0;
  synchronize_failures_remaining = 1;
  {
    hm::playcropper::CudaStreamCompletionFence fence(fake_stream, fake_stream_synchronize);
    fence.MarkSubmitted();
    if (fence.Synchronize() != cudaErrorUnknown) {
      std::cerr << "Injected stream synchronization failure was not reported\n";
      nvds_destroy_batch_meta(batch_meta);
      return 1;
    }
    // The failed explicit synchronization keeps the fence armed; destruction
    // must retry instead of allowing an uncertain output surface to recycle.
  }
  if (synchronize_calls != 2) {
    std::cerr << "Failed stream synchronization did not retain the recycle fence\n";
    nvds_destroy_batch_meta(batch_meta);
    return 1;
  }
  nvds_destroy_batch_meta(batch_meta);

  if (!scoreboard_config_polling_is_rate_limited()) {
    return 1;
  }

  return 0;
}
