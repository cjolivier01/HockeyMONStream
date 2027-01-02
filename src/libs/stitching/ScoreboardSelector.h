#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/InputLens.h"

#include <yaml-cpp/yaml.h>

namespace hm::stitching {

struct ScoreboardLayoutSource;

struct ScoreboardPoint {
  int x{0};
  int y{0};
};

class ScoreboardSelector {
 public:
  using Polygon = std::array<ScoreboardPoint, 4>;

  struct CanvasGeneration {
    std::string hugin_generation;
    std::string stitched_output_generation;
    std::string snapshot_identity;
  };

  struct CanvasSnapshot {
    int width{0};
    int height{0};
    std::string png_bytes;
    CanvasGeneration generation;
    std::optional<Polygon> configured_selection;
    YAML::Node scoreboard;
    std::string selection_state;
  };

  struct CanvasInspection {
    YAML::Node config;
    CanvasGeneration generation;
    std::optional<Polygon> configured_selection;
    int width{0}, height{0};
    double rotation{0};
    float origin_x{0}, origin_y{0};
    std::optional<StitchSourceSizes> source_sizes;
    bool display_oriented{false};
    std::optional<int64_t> mask_time_ns;
    std::string retained_input, hugin_fingerprint;
    std::string single_source; // First recording or live URI in the only populated game playlist.
    // Bound to the inspected generation. Available for a calibrated pair
    // whose scoreboard PNG is missing and whose panorama TIFF is retained.
    std::shared_ptr<FILE> panorama_tiff;
  };

  // Reads only the PNG header. A missing PNG leaves snapshot_identity empty.
  // Width and height come from the current output generation for a pair, or
  // are zero for a single source without a snapshot.
  static absl::StatusOr<CanvasInspection> InspectCanvas(
      const std::filesystem::path& game_dir,
      const std::function<bool()>& is_cancelled = {},
      bool rink_mask_or_game_start = false);

  // The immutable bytes and identity are captured together under native locks.
  static absl::StatusOr<CanvasSnapshot> OpenCanvas(
      const std::filesystem::path& game_dir,
      bool allow_single_source = false,
      const std::function<bool()>& is_cancelled = {});

  // Captures the same generation, selection and PNG bytes as OpenCanvas. The
  // dimensions come from IHDR. Callers must decode and validate the pixels.
  static absl::StatusOr<CanvasSnapshot> CaptureEncodedCanvas(
      const std::filesystem::path& game_dir,
      bool allow_single_source,
      const std::function<bool()>& is_cancelled);

  // Compare source ownership independently from stitched artifacts.
  static absl::StatusOr<bool> SameSingleSource(
      const std::filesystem::path& game_dir,
      const std::filesystem::path& reference_dir);

  static std::optional<Polygon> ReadConfiguredSelection(const YAML::Node& config);

  static bool IsDisabled(const Polygon& polygon);
  static absl::StatusOr<Polygon> ValidateAndOrder(Polygon polygon, int image_width, int image_height);
  // ABORTED: the game is no more what `expected_generation` and `expected_selection_state` were taken from
  // (another alignment, stitched output, snapshot, scoreboard or source), or a file of the game was replaced
  // while the save read it: the selection is to be made again on the game as it is. Any other error is a
  // save that could not be carried out. Every check stands ahead of the one write of the settings, their
  // publication: a save that fails ahead of it, ABORTED or not, left the settings as they were. (The checks
  // can write other things: a lock's take finishes or undoes another writer's interrupted transaction, and
  // the alignment's identity is published again where its fingerprint changed.)
  static absl::Status Save(
      const std::filesystem::path& game_dir,
      const Polygon& polygon,
      const std::optional<CanvasGeneration>& expected_generation = std::nullopt,
      const std::filesystem::path& single_source_reference = {},
      const std::function<bool()>& is_cancelled = {},
      const std::optional<YAML::Node>& alignment = {},
      const std::optional<std::string>& expected_selection_state = {});
  // Wait for the operator, but release the video worker promptly on pipeline stop.
  // OK: a selection was saved. CANCELLED: none was made, and the caller goes on without one: the operator
  // cancelled, the pipeline stopped, or a Save at the page failed ahead of its one write, whatever its status
  // (above), which the page is told in the failure's sentence and standard error in one line, "Scoreboard
  // selection not saved: ...". Any other error is the selector's own failure: a page that could not be opened,
  // a page nobody answered in its thirty minutes, a Save whose write failed, and a Save refused at a lock's
  // take because the game is no longer this process's (another owner's, or its authorization revoked).
  static absl::Status Run(
      const std::filesystem::path& game_dir,
      const std::function<bool()>& is_cancelled = {},
      bool explicit_request = false,
      const ScoreboardLayoutSource* layout = nullptr);
};

} // namespace hm::stitching
