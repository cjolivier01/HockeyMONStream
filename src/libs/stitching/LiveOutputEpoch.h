#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "absl/status/statusor.h"

namespace hm::stitching {

struct LiveOutputEpoch {
  double post_stitch_rotate_degrees{0.0};
  std::string authorization_id;
  std::string scoreboard_property_value;
};

// Length-prefixes epoch strings so they remain unambiguous when transported
// through the runtime property command protocol. Values without scoreboard
// geometry retain the legacy authorization+rotation representation.
std::string serialize_live_output_epoch(const LiveOutputEpoch& epoch);

absl::StatusOr<LiveOutputEpoch> parse_live_output_epoch(std::string_view value);

// The epoch a running stitcher is given in place of `epoch` once the scoreboard's corners have been chosen on its
// output: `epoch` carrying `corners`. The stitcher leaves the corners its epoch carries untoned before the ones it
// is given, so corners chosen under an epoch that carries its own, as a live rotation's does, have to become that
// epoch's. Nothing for an epoch that carries none, under which the stitcher uses the corners it is given, and for
// one that carries `corners` already.
std::optional<LiveOutputEpoch> live_output_epoch_with_chosen_scoreboard(
    const LiveOutputEpoch& epoch,
    std::string_view corners);

} // namespace hm::stitching
