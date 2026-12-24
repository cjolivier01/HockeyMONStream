#include "hstream/src/libs/stitching/LiveOutputEpoch.h"

#include <iostream>
#include <string>

int main() {
  const hm::stitching::LiveOutputEpoch original{
      .post_stitch_rotate_degrees = 21.125,
      .authorization_id = "authorization:with-delimiters",
      .scoreboard_property_value = "1,2,3,4,5,6,7,8",
  };
  const std::string serialized = hm::stitching::serialize_live_output_epoch(original);
  const auto parsed = hm::stitching::parse_live_output_epoch(serialized);
  const auto empty_authorization = hm::stitching::parse_live_output_epoch("0:-4.5");
  if (!parsed.ok() || parsed->post_stitch_rotate_degrees != original.post_stitch_rotate_degrees ||
      parsed->authorization_id != original.authorization_id || !empty_authorization.ok() ||
      parsed->scoreboard_property_value != original.scoreboard_property_value ||
      empty_authorization->post_stitch_rotate_degrees != -4.5 || !empty_authorization->authorization_id.empty() ||
      !empty_authorization->scoreboard_property_value.empty() ||
      hm::stitching::parse_live_output_epoch("missing-prefix").ok() ||
      hm::stitching::parse_live_output_epoch("20:short1").ok() ||
      hm::stitching::parse_live_output_epoch("0:20:short1").ok() ||
      hm::stitching::parse_live_output_epoch("0:nan").ok() ||
      hm::stitching::parse_live_output_epoch("0:1 trailing").ok()) {
    std::cerr << "FAIL: stitched-output epoch serialization did not round-trip safely\n";
    return 1;
  }
  // Corners chosen on the output of an epoch that carries its own become that epoch's: the rotation and the
  // authorization stay. An epoch that carries none, and one that carries these already, are left as they are.
  const char* const chosen = "9.000000,8.000000,7.000000,6.000000,5.000000,4.000000,3.000000,2.000000";
  const auto turned = hm::stitching::live_output_epoch_with_chosen_scoreboard(
      {.post_stitch_rotate_degrees = 21.125, .authorization_id = "a1", .scoreboard_property_value = "0,0,0,0,0,0,0,0"},
      chosen);
  if (!turned || turned->post_stitch_rotate_degrees != 21.125 || turned->authorization_id != "a1" ||
      turned->scoreboard_property_value != chosen) {
    std::cerr << "FAIL: corners chosen under an epoch that carries its own did not become that epoch's\n";
    return 1;
  }
  if (hm::stitching::live_output_epoch_with_chosen_scoreboard({.post_stitch_rotate_degrees = 21.125}, chosen) ||
      hm::stitching::live_output_epoch_with_chosen_scoreboard(
          {.post_stitch_rotate_degrees = 21.125, .authorization_id = "a1"}, chosen)) {
    std::cerr << "FAIL: an epoch that carries no corners of its own was given the chosen ones\n";
    return 1;
  }
  if (hm::stitching::live_output_epoch_with_chosen_scoreboard(*turned, chosen) ||
      hm::stitching::live_output_epoch_with_chosen_scoreboard(*turned, "")) {
    std::cerr << "FAIL: an epoch was replaced by one that carries the same corners, or none\n";
    return 1;
  }
  // A second selection on the same output replaces the corners the first one gave the epoch.
  const char* const moved = "9.000000,8.000000,7.000000,6.000000,5.000000,4.000000,3.000000,1.000000";
  const auto second = hm::stitching::live_output_epoch_with_chosen_scoreboard(*turned, moved);
  if (!second || second->post_stitch_rotate_degrees != 21.125 || second->authorization_id != "a1" ||
      second->scoreboard_property_value != moved) {
    std::cerr << "FAIL: corners chosen again under an epoch did not replace the ones it carried\n";
    return 1;
  }
  return 0;
}
