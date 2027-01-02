#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

// What the shift commands take from the configuration: the `shifts` section of the bundled baseline, one
// resolver a block. Nothing here has a value of its own: a key that is missing or that is not what it has
// to be is refused by its name, and the command that asked does not run. docs/shift-videos.md says what
// each key does and why it has the value the baseline gives it.
namespace hm::shifts {

// `shifts.video`: what a player's video shows of a shift, which shifts it holds and which archive it is cut
// from.
struct VideoSettings {
  // Whether an edge of a stay that lies in a stoppage moves to the play: `trim_to_play`.
  bool trim_to_play = false;
  // How long before a clip's start and after its end the video runs: `lead_in_seconds`, `tail_seconds`.
  int64_t lead_in_ms = 0, tail_ms = 0;
  // A stoppage inside a clip that is longer than this is cut down to the tail after its whistle and the
  // lead-in before the next puck drop: `maximum_stoppage_seconds`.
  int64_t maximum_stoppage_ms = 0;
  // Two stays of one player that lie closer than this are cut as one range: `merge_gap_seconds`.
  int64_t merge_gap_ms = 0;
  // Whether a shift no read of the number supports is in a video: `include_inferred`.
  bool include_inferred = false;
  // The least confidence of a shift a video takes without a person's word: `minimum_confidence`.
  double minimum_confidence = 0;
  // The kinds of archive a video is cut from, the first that the list's run published: `routes`, each of
  // `program_4k`, `program`, `program_mobile` and `stitched` at most once.
  std::vector<std::string> routes;
};
absl::StatusOr<VideoSettings> ResolveVideoSettings(const YAML::Node& baseline);

// `shifts.correct`: how a person's statements are applied to a list.
struct CorrectionSettings {
  // The share of a shift a statement said of one shift has to cover to speak of that shift: `drop_share`.
  double drop_share = 0;
  // A piece a cut leaves that is shorter than this goes with what was cut: `minimum_piece_seconds`.
  int64_t minimum_piece_ms = 0;
};
absl::StatusOr<CorrectionSettings> ResolveCorrectionSettings(const YAML::Node& baseline);

// `shifts.review`: which shifts a person is shown to look at, and what a list is checked for.
struct ReviewSettings {
  // A shift that is less sure than this is shown for review: `below`.
  double below = 0;
  // A stay this long or longer is listed as a check: `long_shift_seconds`.
  int64_t long_shift_ms = 0;
};
absl::StatusOr<ReviewSettings> ResolveReviewSettings(const YAML::Node& baseline);

// `shifts.stills`: the shape of a sheet of stills, one picture a player with a cell for each of his shifts,
// and how far around a shift its key pictures are offered.
struct StillSettings {
  // The cells a row holds at most: `columns`.
  int columns = 0;
  // A cell's picture, in pixels: `cell_width`, `cell_height`.
  int cell_width = 0, cell_height = 0;
  // The strip under a cell's picture that says which shift it is and what the picture shows, and the strip
  // at the sheet's top that says whose it is: `caption_height`, in pixels.
  int caption_height = 0;
  // The space between two cells and around the sheet, in pixels: `gap`.
  int gap = 0;
  // How much more than a look's box a crop shows on each side, as a share of the box's larger side: `margin`.
  double margin = 0;
  // A shift's key pictures are offered from this long before it to this long after it: `around_seconds`.
  int64_t around_ms = 0;
};
absl::StatusOr<StillSettings> ResolveStillSettings(const YAML::Node& baseline);

// Whether a word is one of the four kinds of archive `shifts.video.routes` and `video --route` name.
bool IsVideoRoute(const std::string& kind);

} // namespace hm::shifts
