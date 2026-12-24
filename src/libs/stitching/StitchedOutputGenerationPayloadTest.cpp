#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>

#include "nvdsmeta.h"

namespace {
using Tone = hm::stitching::StitchedScoreboardTone;

// What a frame says of its scoreboard's tones, and which corners a reader may sample in it.
bool scoreboard_tone_says_what_was_left() {
  const Tone::Corners corners{{{40.0f, 6.0f}, {90.0f, 6.0f}, {90.0f, 22.0f}, {40.0f, 22.0f}}};
  const Tone::Corners others{{{8.0f, 10.0f}, {30.0f, 10.0f}, {30.0f, 26.0f}, {8.0f, 26.0f}}};
  // The same corners after their trip to the stitcher as text with six decimals, and one that is not.
  Tone::Corners rounded = corners, moved = corners;
  rounded[2][1] += 0.0000005f;
  rounded[0][0] -= 0.009f;
  moved[3][0] += 0.02f;
  Tone::Corners unread = corners;
  unread[1][1] = std::nanf("");
  const Tone plain{}, whole{true, std::nullopt}, left{true, corners};
  struct Row {
    const char* what;
    bool leaves, expected;
  };
  const Row rows[] = {
      {"a frame that is not toned was taken for toned at some corners",
       plain.Leaves(corners) && plain.Leaves(others),
       true},
      {"a frame toned whole was said to leave corners", whole.Leaves(corners) || whole.Leaves(others), false},
      {"a toned frame was not said to leave the corners it names", left.Leaves(corners), true},
      {"a toned frame was not said to leave its corners after their trip as text", left.Leaves(rounded), true},
      {"a toned frame was said to leave corners a fiftieth of a pixel from its own", left.Leaves(moved), false},
      {"a toned frame was said to leave other corners than its own", left.Leaves(others), false},
      {"a toned frame was said to leave corners that are no numbers", left.Leaves(unread), false},
      {"corners named by a frame that is not toned were taken for a tone", (Tone{false, others}).Leaves(corners), true},
  };
  bool ok = true;
  for (const Row& row : rows) {
    if (row.leaves != row.expected) {
      std::cerr << "FAIL: " << row.what << '\n';
      ok = false;
    }
  }
  if (!(plain == Tone{}) || plain == whole || whole == left || !(left == Tone{true, corners}) ||
      left == Tone{true, others} || !(left != whole)) {
    std::cerr << "FAIL: two scoreboard tones compare wrongly\n";
    ok = false;
  }
  return ok;
}
} // namespace

int main() {
  if (!scoreboard_tone_says_what_was_left())
    return 1;
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  if (!batch) {
    std::cerr << "FAIL: unable to allocate batch metadata\n";
    return 1;
  }
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  if (!frame) {
    std::cerr << "FAIL: unable to allocate frame metadata\n";
    nvds_destroy_batch_meta(batch);
    return 1;
  }
  frame->base_meta.batch_meta = batch;
  const std::string generation = "hugin\npost-stitch-rotate-degrees:12.5\n";
  const std::string authorization_id = "authorization-b2";
  const std::string scoreboard_property_value = "1,2,3,4,5,6,7,8";
  const std::string hugin_generation = "hugin-generation-b";
  const Tone tone{true, Tone::Corners{{{1.0f, 2.0f}, {3.0f, 4.0f}, {5.0f, 6.0f}, {7.0f, 8.0f}}}};
  const bool added = hm::stitching::add_stitched_output_generation_meta(
      frame, generation, authorization_id, scoreboard_property_value, hugin_generation, tone);
  const bool duplicate_added = hm::stitching::add_stitched_output_generation_meta(
      frame, generation, authorization_id, scoreboard_property_value, hugin_generation, tone);
  // The same frame said to be toned another way is another frame: whole, and not at all.
  const bool mismatched_duplicate_rejected =
      !hm::stitching::add_stitched_output_generation_meta(frame, generation, "authorization-b1") &&
      !hm::stitching::add_stitched_output_generation_meta(
          frame, generation, authorization_id, scoreboard_property_value, hugin_generation, Tone{true, std::nullopt}) &&
      !hm::stitching::add_stitched_output_generation_meta(
          frame, generation, authorization_id, scoreboard_property_value, hugin_generation);
  const auto* attached = hm::stitching::find_stitched_output_generation_meta(frame);
  if (!added || !duplicate_added || !mismatched_duplicate_rejected || !attached ||
      attached->generation() != generation || attached->authorization_id() != authorization_id ||
      attached->scoreboard_property_value() != scoreboard_property_value ||
      attached->hugin_generation() != hugin_generation || attached->scoreboard_tone() != tone ||
      !frame->frame_user_meta_list || frame->frame_user_meta_list->next) {
    std::cerr << "FAIL: stitched-output generation metadata did not round-trip\n";
    nvds_destroy_batch_meta(batch);
    return 1;
  }

  auto* user_meta = static_cast<NvDsUserMeta*>(frame->frame_user_meta_list->data);
  gpointer copied_data = user_meta->base_meta.copy_func(user_meta, nullptr);
  const auto* copied_generation = static_cast<const hm::stitching::StitchedOutputGenerationPayload*>(copied_data);
  const bool copy_ok = copied_generation && copied_generation->generation() == generation &&
      copied_generation->authorization_id() == authorization_id &&
      copied_generation->scoreboard_property_value() == scoreboard_property_value &&
      copied_generation->hugin_generation() == hugin_generation && copied_generation->scoreboard_tone() == tone;
  NvDsUserMeta copied_user_meta{};
  copied_user_meta.user_meta_data = copied_data;
  user_meta->base_meta.release_func(&copied_user_meta, nullptr);
  nvds_destroy_batch_meta(batch);
  if (!copy_ok) {
    std::cerr << "FAIL: copied stitched-output generation metadata was corrupted\n";
    return 1;
  }
  return 0;
}
