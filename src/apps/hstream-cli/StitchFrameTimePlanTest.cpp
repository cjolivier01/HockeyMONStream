#include "src/apps/hstream-cli/StitchFrameTimePlan.h"

#include "hstream/src/libs/common/utils.h"

#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "src/libs/common/testdata/Yaml11FrameTimes.h"

namespace {

bool expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
  }
  return condition;
}

} // namespace

int main() {
  bool ok = true;
  constexpr uint64_t kStartTimeNs = 2;
  constexpr uint64_t kStitchFrameTimeNs = 7;
  ok &= expect(
      hm::pipeline_internal::stitch_frame_initial_position(
          kStartTimeNs, kStitchFrameTimeNs, /*calibration_required=*/true, /*rewind_complete=*/false) ==
              kStitchFrameTimeNs &&
          hm::pipeline_internal::stitch_frame_initial_position(
              kStartTimeNs, kStitchFrameTimeNs, /*calibration_required=*/false, /*rewind_complete=*/false) ==
              kStartTimeNs &&
          hm::pipeline_internal::stitch_frame_initial_position(
              kStartTimeNs, kStitchFrameTimeNs, /*calibration_required=*/true, /*rewind_complete=*/true) ==
              kStartTimeNs,
      "Only an unfinished one-pass calibration should start at stitch-frame time");

  constexpr uint64_t kLaterPlaybackNs = 750'000'000'000ULL;
  ok &= expect(
      hm::pipeline_internal::stitch_frame_initial_position(kLaterPlaybackNs, 0, true, false) == kLaterPlaybackNs &&
          hm::pipeline_internal::stitch_frame_initial_position(kLaterPlaybackNs, 0, true, true) == kLaterPlaybackNs &&
          hm::pipeline_internal::stitch_frame_initial_position(kLaterPlaybackNs, 0, false, false) == kLaterPlaybackNs,
      "Playback start must anchor calibration when no later stitch-frame override is set");
  ok &= expect(
      hm::pipeline_internal::stitch_frame_rewind_candidates(kLaterPlaybackNs, 0, {{true, false, false}}) ==
              std::vector<size_t>({0}) &&
          hm::pipeline_internal::stitch_frame_rewind_candidates(kLaterPlaybackNs, 0, {{true, true, false}}).empty() &&
          hm::pipeline_internal::stitch_frame_rewind_candidates(kLaterPlaybackNs, 0, {{true, false, true}}).empty(),
      "Calibration at zero must restart once at the nonzero playback start");

  const std::vector<hm::pipeline_internal::StitchFrameRewindState> states = {
      {true, false, false},
      {true, false, false},
      {false, false, false},
      {true, true, false},
      {true, false, true},
  };
  const std::vector<size_t> candidates =
      hm::pipeline_internal::stitch_frame_rewind_candidates(kStartTimeNs, kStitchFrameTimeNs, states);
  ok &= expect(
      candidates == std::vector<size_t>({0, 1}),
      "One completion message must rewind every active context that started at stitch-frame time");
  ok &= expect(
      hm::pipeline_internal::stitch_frame_rewind_candidates(/*start_time_ns=*/0, /*stitch_frame_time_ns=*/0, states) ==
          std::vector<size_t>({0, 1}),
      "Same-stage calibration peers must be recreated after shared completion even at the default time");
  ok &= expect(
      hm::pipeline_internal::stitch_frame_rewind_candidates(
          /*start_time_ns=*/0, /*stitch_frame_time_ns=*/0, {{true, false, false}})
          .empty(),
      "A single default-time calibration context does not need a playback restart");
  ok &= expect(
      hm::pipeline_internal::stitch_frame_rewind_candidates(0, 0, {{true, false, false}}, true) ==
              std::vector<size_t>({0}) &&
          hm::pipeline_internal::stitch_frame_rewind_candidates(0, 0, {{true, true, false}}, true).empty() &&
          hm::pipeline_internal::stitch_frame_rewind_candidates(0, 0, {{false, false, false}}, true).empty(),
      "Normal-speed playback must restart after calibration at zero, exactly once");
  ok &= expect(
      hm::pipeline_internal::stitch_frame_rewind_request_is_current(
          /*request_stage=*/2,
          /*request_generation=*/4,
          /*current_stage=*/2,
          /*current_generation=*/4,
          /*main_loop_active=*/true) &&
          !hm::pipeline_internal::stitch_frame_rewind_request_is_current(2, 4, 3, 4, true) &&
          !hm::pipeline_internal::stitch_frame_rewind_request_is_current(2, 4, 2, 5, true) &&
          !hm::pipeline_internal::stitch_frame_rewind_request_is_current(2, 4, 2, 4, false),
      "Deferred rewinds must belong to the active stage and main-loop generation");
  ok &= expect(
      !hm::pipeline_internal::stitch_frame_should_account_playback(/*calibration_blocks_playback=*/true) &&
          hm::pipeline_internal::stitch_frame_should_account_playback(/*calibration_blocks_playback=*/false),
      "Calibration work must not consume time-limit or progress accounting");
  ok &= expect(
      hm::pipeline_internal::stitch_output_rotations_are_consistent({}) &&
          hm::pipeline_internal::stitch_output_rotations_are_consistent({0.0, -0.0}) &&
          hm::pipeline_internal::stitch_output_rotations_are_consistent({10.0, 10.0}) &&
          !hm::pipeline_internal::stitch_output_rotations_are_consistent({0.0, 10.0}) &&
          !hm::pipeline_internal::stitch_output_rotations_are_consistent(
              {10.0, std::numeric_limits<double>::quiet_NaN()}),
      "Every active stitcher in a stage must use the same finite output rotation generation input");
  ok &= expect(
      hm::hhmmss_to_nanoseconds("00:60:00") == 3'600'000'000'000ULL,
      "The existing start-time parser must retain rollover compatibility");
  ok &= expect(
      hm::stitch_frame_time_to_nanoseconds("00:00:07") == 7'000'000'000ULL &&
          hm::stitch_frame_time_to_nanoseconds("00:10:07.500") == 607'500'000'000ULL,
      "Stitch-frame parsing must retain valid whole-second and fractional timestamps");
  ok &= expect(
      hm::stitch_frame_time_to_nanoseconds("-00:00:01.125") == -1'125'000'000LL &&
          hm::pipeline_internal::stitch_frame_initial_position(7'000'000'000ULL, -1'000'000'000LL, true, false) == 0,
      "End-relative reference must preserve its sign and use lazy seeked calibration inputs");
  ok &= expect(
      hm::pipeline_internal::stitch_frame_initial_position(1'000'000'000ULL, -4'000'000'000LL, true, false, 0) == 0 &&
          hm::pipeline_internal::stitch_frame_initial_position(1'000'000'000ULL, -4'000'000'000LL, true, true, 0) ==
              1'000'000'000ULL,
      "A resolved zero reference must remain separate from the ordinary playback start until rewind");
  for (const char* invalid : {
           "",
           "bogus",
           "00:00:07junk",
           "-1",
           "-00:00:00",
           "--00:00:01",
           "00:60:00",
           "00:00:60",
           "24:00:00",
           "nan",
           "inf",
           // Numbers that no YAML 1.1 writer leaves of a valid time.
           "5",
           "35999",
           "86400",
           "86400.0",
           "86399.9995",
           "05.5",
           "5.",
           ".5",
           "5.5555",
           "61.0285",
           "61.02900000000006",
           "-0.0",
           "-0.00000000000000001",
           "+5.5",
           "5e0",
           "5.5 ",
           "1:01.5",
           "00:01:01.028999999999996",
       }) {
    bool rejected = false;
    try {
      (void)hm::stitch_frame_time_to_nanoseconds(invalid);
    } catch (const std::exception&) {
      rejected = true;
    }
    ok &= expect(rejected, "Malformed stitch-frame timestamps must be rejected without partial parsing");
  }
  // The web service's YAML writer leaves a number in the place of a plain HH:MM:SS.mmm, and of a plain
  // HH:MM:SS from ten hours: each row is the library's own result, and each is still the time that was
  // written. A launch reads its own setting and a claim's reference through this parser.
  size_t rewritten = 0, misread = 0;
  for (const auto& row : hm::testdata::kYaml11FrameTimes) {
    try {
      rewritten += std::string(row.left) != row.written;
      if (hm::stitch_frame_time_to_nanoseconds(row.left) == hm::stitch_frame_time_to_nanoseconds(row.written))
        continue;
    } catch (const std::exception&) {
    }
    if (!misread++)
      std::cerr << "FAIL: what the writer left of " << row.written << ", " << row.left << " (" << row.kind
                << "), is not read as that time\n";
  }
  ok &= expect(
      misread == 0 && rewritten >= 1000,
      "Every stitch-frame time the web service's writer rewrote must read as the time that was written");
  ok &= expect(
      hm::stitch_frame_time_to_nanoseconds("61.028999999999996") == 61'029'000'000LL &&
          hm::stitch_frame_time_to_nanoseconds("-2.5") == -2'500'000'000LL &&
          hm::stitch_frame_time_to_nanoseconds("5.5") == 5'500'000'000LL &&
          hm::stitch_frame_time_to_nanoseconds("36000") == 36'000'000'000'000LL &&
          hm::stitch_frame_time_to_nanoseconds("86399") == 86'399'000'000'000LL,
      "The two numbers a writer leaves must read as seconds: with a decimal point, and whole from ten hours");
  return ok ? 0 : 1;
}
