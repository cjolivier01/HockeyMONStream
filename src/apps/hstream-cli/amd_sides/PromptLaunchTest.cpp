// What the AMD start-up reads of a calibration's prompts (PromptLaunch.h), on plain inputs: which values of
// a variable ask, which prompts a launch is asked row by row, who owns the calibration a launch makes in each
// of the configurator's ways, what is read of a resolved launch, the words of the refusal, and the two tools
// an answer can call for. No game, no launch and no device.
// docs/gpu-backend-one-application-plan.md, unit 30f.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/PromptLaunch.h"

namespace {
namespace amd = hm::application::amd;
using amd::CalibrationOwner;
using amd::CalibrationOwnership;
using amd::LaunchPrompts;
using amd::PromptedCalibration;
using amd::PromptsAsked;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

std::string Shown(const LaunchPrompts& prompts) {
  return std::string(prompts.leveling ? "leveling " : "") + (prompts.crop ? "crop " : "") +
      (prompts.ice_before_crop ? "ice-before-crop " : "") + (prompts.mask ? "mask " : "") +
      (prompts.Any() ? "" : "none");
}

bool Same(const LaunchPrompts& one, const LaunchPrompts& other) {
  return one.leveling == other.leveling && one.crop == other.crop && one.ice_before_crop == other.ice_before_crop &&
      one.mask == other.mask;
}

// The two tools' variables, each a path or nothing.
void SetTools(const char* nona, const char* enblend) {
  const std::pair<const char*, const char*> variables[] = {{"HM_NONA", nona}, {"HM_ENBLEND", enblend}};
  for (const auto& [name, value] : variables) {
    if (value)
      setenv(name, value, 1);
    else
      unsetenv(name);
  }
}

void SetVariables(const char* leveling, const char* crop, const char* paint) {
  const std::pair<const char*, const char*> variables[] = {
      {amd::kLevelingPromptVariable, leveling}, {amd::kCropPromptVariable, crop}, {amd::kPaintPromptVariable, paint}};
  for (const auto& [name, value] : variables) {
    if (value)
      setenv(name, value, 1);
    else
      unsetenv(name);
  }
}

// The value that asks, and those that do not: the library compares each variable with `1`.
void TestWhatAsks() {
  Expect(amd::PromptVariableAsks("1"), "the value 1 asks");
  for (const char* value : {"", "0", "2", "10", "01", "1 ", " 1", "1\n", "true", "TRUE", "yes", "on", "-1", "1.0"})
    Expect(!amd::PromptVariableAsks(value), std::string("the value `") + value + "` asks for nothing");
  Expect(!amd::PromptVariableAsks(nullptr), "a variable that is not set asks for nothing");

  Expect(std::string(amd::kLevelingPromptVariable) == "HSTREAM_RINK_LEVELING_FLOW", "the leveling's variable");
  Expect(std::string(amd::kCropPromptVariable) == "HSTREAM_PROJECTION_CROP_FLOW", "the crop's variable");
  Expect(std::string(amd::kPaintPromptVariable) == "HSTREAM_RINK_MASK_PAINT_FLOW", "the paint's variable");

  // Each of the three by itself, in its own place.
  PromptsAsked asked = amd::PromptsTheVariablesAskFor("1", nullptr, nullptr);
  Expect(asked.leveling && !asked.crop && !asked.paint && asked.Any(), "the leveling's variable alone");
  asked = amd::PromptsTheVariablesAskFor(nullptr, "1", nullptr);
  Expect(!asked.leveling && asked.crop && !asked.paint && asked.Any(), "the crop's variable alone");
  asked = amd::PromptsTheVariablesAskFor(nullptr, nullptr, "1");
  Expect(!asked.leveling && !asked.crop && asked.paint && asked.Any(), "the paint's variable alone");
  asked = amd::PromptsTheVariablesAskFor("1", "1", "1");
  Expect(asked.leveling && asked.crop && asked.paint, "the three together");
  asked = amd::PromptsTheVariablesAskFor("0", "", "2");
  Expect(!asked.Any(), "three values that ask for nothing");
  asked = amd::PromptsTheVariablesAskFor(nullptr, nullptr, nullptr);
  Expect(!asked.Any(), "no variable set");

  // The process's environment, each variable by its name.
  SetVariables(nullptr, nullptr, nullptr);
  Expect(!amd::PromptsTheEnvironmentAsksFor().Any(), "an environment that names none");
  SetVariables("1", nullptr, nullptr);
  asked = amd::PromptsTheEnvironmentAsksFor();
  Expect(asked.leveling && !asked.crop && !asked.paint, "the environment's leveling");
  SetVariables(nullptr, "1", nullptr);
  asked = amd::PromptsTheEnvironmentAsksFor();
  Expect(!asked.leveling && asked.crop && !asked.paint, "the environment's crop");
  SetVariables(nullptr, nullptr, "1");
  asked = amd::PromptsTheEnvironmentAsksFor();
  Expect(!asked.leveling && !asked.crop && asked.paint, "the environment's paint");
  SetVariables("true", "2", "0");
  Expect(!amd::PromptsTheEnvironmentAsksFor().Any(), "an environment whose three values ask for nothing");
  SetVariables(nullptr, nullptr, nullptr);
}

// Which prompts a launch is asked, row by row.
void TestThePromptsOfALaunch() {
  struct Row {
    PromptsAsked asked;
    PromptedCalibration made;
    LaunchPrompts prompts;
    const char* what;
  };
  const PromptsAsked none{}, leveling{true, false, false}, crop{false, true, false}, paint{false, false, true},
      all{true, true, true};
  // solves, masks, reframes, nona, automatic crop, review pending
  const PromptedCalibration solve{true, false, false, true, false, false};
  const PromptedCalibration solve_and_mask{true, true, false, true, false, false};
  const PromptedCalibration solve_automatic{true, true, false, true, true, false};
  const PromptedCalibration solve_opencv{true, true, false, false, false, false};
  const PromptedCalibration solve_opencv_automatic{true, true, false, false, true, false};
  const PromptedCalibration mask_alone{false, true, false, true, false, false};
  const PromptedCalibration mask_alone_opencv{false, true, false, false, false, false};
  const PromptedCalibration mask_alone_automatic{false, true, false, true, true, false};
  const PromptedCalibration nothing{false, false, false, true, false, false};
  const PromptedCalibration reframe{false, false, true, true, false, false};
  const PromptedCalibration reframe_reviewed{false, true, true, true, false, true};
  const PromptedCalibration reframe_automatic{false, false, true, true, true, false};
  const PromptedCalibration reframe_opencv_reviewed{false, false, true, false, true, true};
  const PromptedCalibration review_without_reframe{false, false, false, true, false, true};
  const std::vector<Row> rows = {
      {none, solve_and_mask, {}, "no variable asks: a solve with its mask is asked nothing"},
      {none, solve_automatic, {}, "no variable asks: a crop by the content is asked nothing"},
      {none, reframe_reviewed, {}, "no variable asks: a reviewed reframe is asked nothing"},
      {leveling, solve, {true, false, false, false}, "the leveling of a solve"},
      {leveling, solve_and_mask, {true, false, false, false}, "the leveling of a solve that makes its mask too"},
      {leveling, solve_opencv, {}, "no leveling of a solve whose mapping is not Hugin's"},
      {leveling, mask_alone, {}, "no leveling of a mask alone"},
      {leveling, nothing, {}, "no leveling where nothing is made"},
      {leveling, reframe, {}, "no leveling of a reframe without the saved review"},
      {leveling, reframe_reviewed, {true, false, false, false}, "the leveling of a reframe under the saved review"},
      {leveling, reframe_opencv_reviewed, {}, "no leveling of a reframe whose mapping is not Hugin's"},
      {leveling, review_without_reframe, {}, "the saved review by itself asks no leveling"},
      {crop, solve, {false, true, false, false}, "the crop of a solve"},
      {crop, solve_opencv, {}, "no crop of a solve whose mapping is not Hugin's"},
      {crop, mask_alone, {}, "no crop of a mask alone"},
      {crop, nothing, {}, "no crop where nothing is made"},
      {crop, reframe, {}, "no crop of a reframe without the saved review"},
      {crop, reframe_reviewed, {false, true, false, false}, "the crop of a reframe under the saved review"},
      {crop, review_without_reframe, {}, "the saved review by itself asks no crop"},
      {paint, solve, {}, "the paint's variable on a solve that makes no mask and crops by no content"},
      {paint, solve_and_mask, {false, false, false, true}, "the review of the mask a solve makes"},
      {paint,
       solve_automatic,
       {false, false, true, true},
       "the ice before a crop by the content, and the mask's review"},
      {paint, solve_opencv, {false, false, false, true}, "the mask's review under a mapping that is not Hugin's"},
      {paint,
       solve_opencv_automatic,
       {false, false, false, true},
       "no ice before a crop under a mapping that is not Hugin's"},
      {paint, mask_alone, {false, false, false, true}, "the review of a mask alone"},
      {paint, mask_alone_opencv, {false, false, false, true}, "the review of a mask alone, whatever the mapping"},
      {paint, mask_alone_automatic, {false, false, false, true}, "a mask alone analyzes no crop"},
      {paint, nothing, {}, "no review where nothing is made"},
      {paint, reframe, {}, "a reframe that crops by no content and makes no mask is asked no review"},
      {paint,
       reframe_automatic,
       {false, false, true, false},
       "the ice before a reframe's crop by the content, the review's flag or not"},
      {paint, reframe_reviewed, {false, false, false, true}, "the review of the mask a reframe makes"},
      {all, solve, {true, true, false, false}, "the three variables on a solve alone"},
      {all, solve_and_mask, {true, true, false, true}, "the three variables on a solve with its mask"},
      {all, solve_automatic, {true, true, true, true}, "the three variables on a solve that crops by the content"},
      {all, solve_opencv, {false, false, false, true}, "the three variables under a mapping that is not Hugin's"},
      {all, mask_alone, {false, false, false, true}, "the three variables on a mask alone"},
      {all, nothing, {}, "the three variables where nothing is made"},
      {all, reframe, {}, "the three variables on a reframe without the saved review"},
      {all, reframe_reviewed, {true, true, false, true}, "the three variables on a reviewed reframe with its mask"},
  };
  for (const Row& row : rows) {
    const LaunchPrompts prompts = amd::PromptsOf(row.asked, row.made);
    Expect(
        Same(prompts, row.prompts), std::string(row.what) + ": " + Shown(prompts) + ", expected " + Shown(row.prompts));
  }
  LaunchPrompts each;
  Expect(!each.Any(), "no prompt is none");
  for (bool LaunchPrompts::* member :
       {&LaunchPrompts::leveling, &LaunchPrompts::crop, &LaunchPrompts::ice_before_crop, &LaunchPrompts::mask}) {
    LaunchPrompts one;
    one.*member = true;
    Expect(one.Any(), "each prompt by itself is one: " + Shown(one));
  }
}

// Who owns the calibration, in each of the configurator's ways.
void TestTheOwner() {
  const int64_t second = 1000000000;
  struct Row {
    CalibrationOwnership ownership;
    CalibrationOwner owner;
    const char* what;
  };
  // saved owner, saved status, the line names an owner, forced, another reference, solves, saved reference,
  // the reference
  const std::vector<Row> rows = {
      {{"", "", false, false, false, true, false, 0},
       CalibrationOwner::kNone,
       "a new game solved from the recording's beginning: none"},
      {{"", "", false, false, false, true, false, std::nullopt},
       CalibrationOwner::kNone,
       "a solve whose reference does not read: none"},
      {{"", "", false, false, false, true, false, 5 * second},
       CalibrationOwner::kANewOneForItsReference,
       "a new game solved at a reference that is not the beginning: the claim stages one"},
      {{"", "", false, false, false, true, false, -second},
       CalibrationOwner::kANewOneForItsReference,
       "a reference counted from the end is not the beginning either"},
      {{"", "", false, false, false, true, true, 5 * second},
       CalibrationOwner::kNone,
       "the game's own settings hold the reference: the claim stages none"},
      {{"", "", false, false, false, false, false, 5 * second},
       CalibrationOwner::kNone,
       "a mask alone captures nothing: none, whatever the reference"},
      {{"", "", false, true, false, true, false, 0},
       CalibrationOwner::kNone,
       "a forced line of a game that had no owner: none"},
      {{"", "", false, true, false, true, false, 5 * second},
       CalibrationOwner::kANewOneForItsReference,
       "a forced line of such a game at another reference than the beginning: the claim's"},
      {{"", "pending", false, false, false, true, false, 0},
       CalibrationOwner::kNone,
       "a state that says pending and names no owner: none"},
      {{"", "complete", false, false, false, false, false, 0},
       CalibrationOwner::kNone,
       "a state that says complete and names no owner: none"},
      {{"saved", "pending", false, false, false, true, false, 0},
       CalibrationOwner::kThePendingCalibrations,
       "a pending calibration under its owner: resumed"},
      {{"saved", "pending", false, false, false, false, false, 0},
       CalibrationOwner::kThePendingCalibrations,
       "a calibration pending from its mask, under its owner"},
      {{"saved", "complete", false, false, false, false, false, 0},
       CalibrationOwner::kTheCompleteCalibrations,
       "a complete calibration whose mask is made again: its own"},
      {{"saved", "complete", false, false, false, true, false, 0},
       CalibrationOwner::kTheCompleteCalibrations,
       "a complete calibration that captures again: its own"},
      {{"saved", "other", false, false, false, true, false, 5 * second},
       CalibrationOwner::kNone,
       "a saved calibration that is neither pending nor complete: none, and the claim stages none for a game "
       "that names an owner"},
      {{"saved", "", false, false, false, true, false, 0}, CalibrationOwner::kNone, "an owner without a status: none"},
      {{"saved", "complete", false, true, false, true, false, 0},
       CalibrationOwner::kANewOneForAForcedLine,
       "a forced line of a game that had an owner: a new one"},
      {{"saved", "other", false, true, false, true, false, 0},
       CalibrationOwner::kANewOneForAForcedLine,
       "a forced line stages it whatever the saved status"},
      {{"saved", "pending", true, false, false, true, false, 0},
       CalibrationOwner::kTheLines,
       "the line names the pending calibration's owner"},
      {{"saved", "complete", true, false, false, false, false, 0},
       CalibrationOwner::kTheLines,
       "the line names the complete calibration's owner"},
      {{"saved", "complete", true, true, false, true, false, 0},
       CalibrationOwner::kTheLines,
       "a forced line that names the owner: the line's, not a new one"},
      {{"saved", "other", true, false, false, true, false, 0},
       CalibrationOwner::kTheLines,
       "the line's owner, whatever the saved status"},
      {{"", "", false, false, true, true, false, 5 * second},
       CalibrationOwner::kTheReferenceEdits,
       "a line's reference that is another time, on a game without an owner"},
      {{"saved", "complete", false, false, true, true, false, 5 * second},
       CalibrationOwner::kTheReferenceEdits,
       "a line's reference that is another time, on a complete calibration"},
      {{"saved", "complete", true, false, true, true, false, 5 * second},
       CalibrationOwner::kTheReferenceEdits,
       "a line's other reference with the owner on the line"},
      {{"saved", "other", false, true, true, true, true, 0},
       CalibrationOwner::kTheReferenceEdits,
       "a line's other reference before everything else"},
  };
  for (const Row& row : rows) {
    const CalibrationOwner owner = amd::OwnerOf(row.ownership);
    Expect(owner == row.owner, std::string(row.what) + ": " + amd::Said(owner) + ", expected " + amd::Said(row.owner));
  }
  // Each owner has words of its own.
  const CalibrationOwner owners[] = {
      CalibrationOwner::kNone,
      CalibrationOwner::kTheReferenceEdits,
      CalibrationOwner::kTheLines,
      CalibrationOwner::kANewOneForAForcedLine,
      CalibrationOwner::kThePendingCalibrations,
      CalibrationOwner::kTheCompleteCalibrations,
      CalibrationOwner::kANewOneForItsReference};
  for (const CalibrationOwner one : owners)
    for (const CalibrationOwner other : owners)
      Expect((one == other) == (std::string(amd::Said(one)) == amd::Said(other)), "an owner's words are its own");
  Expect(std::string(amd::Said(CalibrationOwner::kNone)) == "no owner", "the words for no owner");
}

amd::ProgramLaunch Launch(const std::string& settings, const std::string& saved) {
  amd::ProgramLaunch launch;
  launch.game = "/games/prompted";
  launch.configuration.values = YAML::Load(settings);
  launch.saved = YAML::Load(saved);
  return launch;
}

amd::SeenCalibration Seen(bool solves, bool masks, bool another_reference = false, const char* why = "seen") {
  amd::SeenCalibration seen;
  seen.solves = solves;
  seen.masks = masks;
  seen.another_reference = another_reference;
  seen.why = why;
  return seen;
}

// What is read of a resolved launch.
void TestWhatIsRead() {
  // The mapping and the framing, from the launch as the configurator resolves it.
  auto made = amd::ReadPromptedCalibration(Launch("{stitching: {mapping_backend: nona}}", "{}"), Seen(true, true));
  Expect(
      made.solves && made.masks && !made.reframes && made.nona && !made.automatic_crop && !made.review_pending,
      "a solve with its mask under Hugin's mapping");
  made = amd::ReadPromptedCalibration(Launch("{stitching: {mapping_backend: nona}}", "{}"), Seen(false, true));
  Expect(!made.solves && made.masks, "what the start-up sees made is what is read: a mask alone");
  made = amd::ReadPromptedCalibration(Launch("{stitching: {mapping_backend: nona}}", "{}"), Seen(true, false));
  Expect(made.solves && !made.masks, "what the start-up sees made is what is read: a solve alone");
  {
    // A view framed again is read as one: the review of a view asks its two prompts by it.
    amd::SeenCalibration framed = Seen(false, true);
    framed.reframes = true;
    made = amd::ReadPromptedCalibration(Launch("{stitching: {mapping_backend: nona}}", "{}"), framed);
    Expect(
        !made.solves && made.masks && made.reframes,
        "what the start-up sees made is what is read: a view framed again");
  }
  made = amd::ReadPromptedCalibration(Launch("{}", "{}"), Seen(true, false));
  Expect(made.nona, "a document that names no mapping: Hugin's, as the library reads none");
  for (const char* mapping : {"opencv-magsac", "opencv-affine-ransac", "MAGSAC++", "ransac"}) {
    made = amd::ReadPromptedCalibration(
        Launch(std::string("{stitching: {mapping_backend: \"") + mapping + "\"}}", "{}"), Seen(true, true));
    Expect(!made.nona, std::string("the mapping ") + mapping + " is not Hugin's");
  }
  made =
      amd::ReadPromptedCalibration(Launch("{stitching: {mapping_backend: no-such-mapping}}", "{}"), Seen(true, true));
  Expect(!made.nona, "a mapping that does not read asks for nothing here");
  made = amd::ReadPromptedCalibration(Launch("{stitching: {mapping_backend: [nona]}}", "{}"), Seen(true, true));
  Expect(!made.nona, "a mapping that is a list asks for nothing here");
  made = amd::ReadPromptedCalibration(
      Launch("{stitching: {mapping_backend: nona, projection_framing: {auto_crop: true}}}", "{}"), Seen(true, true));
  Expect(made.nona && made.automatic_crop, "a framing that crops by the content");
  made = amd::ReadPromptedCalibration(
      Launch("{stitching: {mapping_backend: nona, projection_framing: {auto_crop: false}}}", "{}"), Seen(true, true));
  Expect(made.nona && !made.automatic_crop, "a framing that does not");
  made = amd::ReadPromptedCalibration(
      Launch("{stitching: {mapping_backend: nona, projection_framing: {auto_crop: maybe}}}", "{}"), Seen(true, true));
  Expect(made.nona && !made.automatic_crop, "a framing that does not read asks for nothing here");
  made = amd::ReadPromptedCalibration(
      Launch("{stitching: {mapping_backend: nona, projection_framing: 7}}", "{}"), Seen(true, true));
  Expect(made.nona && !made.automatic_crop, "a framing that is no map asks for nothing here");

  // The launch as the configurator resolves it: the restored document where the launch has one.
  amd::ProgramLaunch restored = Launch("{stitching: {mapping_backend: opencv-magsac}}", "{}");
  restored.restored = restored.configuration;
  restored.restored->values.reset(
      YAML::Load("{stitching: {mapping_backend: nona, projection_framing: {auto_crop: true}}}"));
  made = amd::ReadPromptedCalibration(restored, Seen(true, true));
  Expect(made.nona && made.automatic_crop, "the mapping and the framing are the restored launch's");

  // The saved review's flag, as the library reads it: a boolean, none where it is none.
  for (const auto& [saved, pending] : std::vector<std::pair<const char*, bool>>{
           {"{hstream_ui: {stitching_calibration: {review_pending: true}}}", true},
           {"{hstream_ui: {stitching_calibration: {review_pending: false}}}", false},
           {"{hstream_ui: {stitching_calibration: {review_pending: 1}}}", false},
           {"{hstream_ui: {stitching_calibration: {review_pending: [true]}}}", false},
           {"{hstream_ui: {stitching_calibration: {status: pending}}}", false},
           {"{hstream_ui: {stitching_calibration: 3}}", false},
           {"{}", false}}) {
    made = amd::ReadPromptedCalibration(Launch("{}", saved), Seen(false, false));
    Expect(made.review_pending == pending, std::string("the saved review of ") + saved);
  }

  // Who owns the calibration: each input from its own place.
  amd::CalibratingLine line;
  auto ownership = amd::ReadCalibrationOwnership(Launch("{}", "{}"), line, Seen(true, true));
  Expect(
      ownership.saved_owner.empty() && ownership.saved_status.empty() && !ownership.line_names_an_owner &&
          !ownership.forced && !ownership.another_reference && ownership.solves && !ownership.saved_reference,
      "a new game by a plain line");
  const char* owned = "{hstream_ui: {stitching_calibration: {invalidation_id: an-owner, status: pending}}}";
  ownership = amd::ReadCalibrationOwnership(Launch("{}", owned), line, Seen(false, true));
  Expect(
      ownership.saved_owner == "an-owner" && ownership.saved_status == "pending" && !ownership.solves,
      "the saved calibration's owner and status");
  ownership = amd::ReadCalibrationOwnership(
      Launch("{}", "{hstream_ui: {stitching_calibration: {invalidation_id: [a, b], status: pending}}}"),
      line,
      Seen(true, true));
  Expect(ownership.saved_owner.empty() && ownership.saved_status.empty(), "a saved owner that is no text gives none");
  ownership = amd::ReadCalibrationOwnership(Launch("{}", "{hstream_ui: 5}"), line, Seen(true, true));
  Expect(ownership.saved_owner.empty() && ownership.saved_status.empty(), "a saved state that is no map gives none");
  line.owner = "an-owner";
  ownership = amd::ReadCalibrationOwnership(Launch("{}", owned), line, Seen(true, true));
  Expect(ownership.line_names_an_owner, "the line's owner");
  line.owner.reset();
  line.forced = true;
  ownership = amd::ReadCalibrationOwnership(Launch("{}", owned), line, Seen(true, true));
  Expect(ownership.forced && !ownership.line_names_an_owner, "a forced line");
  line.forced = false;
  ownership = amd::ReadCalibrationOwnership(Launch("{}", owned), line, Seen(true, true, true));
  Expect(ownership.another_reference, "another reference, as the start-up sees it");
  ownership = amd::ReadCalibrationOwnership(
      Launch("{}", "{stitching: {stitch_frame_time: \"00:00:05\"}}"), line, Seen(true, true));
  Expect(ownership.saved_reference, "a reference of the game's own");
  ownership = amd::ReadCalibrationOwnership(
      Launch("{stitching: {stitch_frame_time: \"00:00:05\"}}", "{}"), line, Seen(true, true));
  Expect(
      !ownership.saved_reference && ownership.reference_ns && *ownership.reference_ns == 5000000000,
      "the reference the settings resolve");
  ownership = amd::ReadCalibrationOwnership(
      Launch("{stitching: {stitch_frame_time: \"00:00:00\"}}", "{}"), line, Seen(true, true));
  Expect(ownership.reference_ns && *ownership.reference_ns == 0, "the recording's beginning");
  ownership =
      amd::ReadCalibrationOwnership(Launch("{stitching: {stitch_frame_time: no-time}}", "{}"), line, Seen(true, true));
  Expect(!ownership.reference_ns, "a settings' reference that is no time is none");
  line.reference = "00:00:07";
  ownership = amd::ReadCalibrationOwnership(
      Launch("{stitching: {stitch_frame_time: \"00:00:05\"}}", "{}"), line, Seen(true, true));
  Expect(ownership.reference_ns && *ownership.reference_ns == 7000000000, "the line's reference before the settings'");
  line.reference = "no-time";
  ownership = amd::ReadCalibrationOwnership(
      Launch("{stitching: {stitch_frame_time: \"00:00:05\"}}", "{}"), line, Seen(true, true));
  Expect(!ownership.reference_ns, "a line's reference that is no time is none, whatever the settings hold");
  // The restored launch's reference where the launch has one.
  line.reference.reset();
  amd::ProgramLaunch referenced = Launch("{stitching: {stitch_frame_time: \"00:00:05\"}}", "{}");
  referenced.restored = referenced.configuration;
  referenced.restored->values.reset(YAML::Load("{stitching: {stitch_frame_time: \"00:00:09\"}}"));
  ownership = amd::ReadCalibrationOwnership(referenced, line, Seen(true, true));
  Expect(ownership.reference_ns && *ownership.reference_ns == 9000000000, "the reference is the restored launch's");
}

// The words of the refusal, and where there is none.
void TestTheRefusal() {
  const PromptsAsked leveling{true, false, false}, crop{false, true, false}, paint{false, false, true},
      all{true, true, true}, none{};
  const LaunchPrompts of_a_solve{true, true, false, true}, crop_alone{false, true, false, false},
      mask_alone{false, false, false, true}, nothing{};
  const std::string tail = "; the AMD launcher reserves an owner for every calibration";
  auto refused = amd::PromptWithoutAnOwner(all, of_a_solve, CalibrationOwner::kNone, "a-game", "no saved cameras");
  Expect(
      refused &&
          *refused ==
              "calibrating with a prompt and no owner: HSTREAM_RINK_LEVELING_FLOW and HSTREAM_PROJECTION_CROP_FLOW "
              "and HSTREAM_RINK_MASK_PAINT_FLOW ask for it, and a-game would be calibrated (no saved cameras) "
              "under no owner: the solve would end at its prompt with the game written (Interactive rink "
              "leveling requires a reserved stitching calibration generation)" +
                  tail,
      "the three variables on a solve: " + refused.value_or("it is opened"));
  refused = amd::PromptWithoutAnOwner(leveling, of_a_solve, CalibrationOwner::kNone, "a-game", "why");
  Expect(
      refused &&
          *refused ==
              "calibrating with a prompt and no owner: HSTREAM_RINK_LEVELING_FLOW asks for it, and a-game would "
              "be calibrated (why) under no owner: the solve would end at its prompt with the game written "
              "(Interactive rink leveling requires a reserved stitching calibration generation)" +
                  tail,
      "the leveling's variable alone: " + refused.value_or("it is opened"));
  refused = amd::PromptWithoutAnOwner(crop, crop_alone, CalibrationOwner::kNone, "a-game", "why");
  Expect(
      refused &&
          *refused ==
              "calibrating with a prompt and no owner: HSTREAM_PROJECTION_CROP_FLOW asks for it, and a-game "
              "would be calibrated (why) under no owner: the solve would end at its prompt with the game written "
              "(Interactive cropping requires a reserved calibration generation)" +
                  tail,
      "the crop's variable alone: " + refused.value_or("it is opened"));
  refused = amd::PromptWithoutAnOwner(paint, mask_alone, CalibrationOwner::kNone, "a-game", "why");
  Expect(
      refused &&
          *refused ==
              "calibrating with a prompt and no owner: HSTREAM_RINK_MASK_PAINT_FLOW asks for it, and a-game "
              "would be calibrated (why) under no owner: a prompt is answered for a calibration that has an "
              "owner, and no launch of the one application has played one that has none" +
                  tail,
      "the paint's variable alone: " + refused.value_or("it is opened"));
  // A variable whose prompt the launch would not be asked is refused all the same, in the second sentence.
  refused = amd::PromptWithoutAnOwner(leveling, nothing, CalibrationOwner::kNone, "a-game", "why");
  Expect(
      refused && refused->find("HSTREAM_RINK_LEVELING_FLOW asks for it") != std::string::npos &&
          refused->find("no launch of the one application has played one that has none") != std::string::npos &&
          refused->find("Interactive") == std::string::npos,
      "a variable whose prompt would not be asked: " + refused.value_or("it is opened"));
  refused = amd::PromptWithoutAnOwner({true, false, true}, mask_alone, CalibrationOwner::kNone, "a-game", "why");
  Expect(
      refused &&
          refused->find("HSTREAM_RINK_LEVELING_FLOW and HSTREAM_RINK_MASK_PAINT_FLOW ask for it") != std::string::npos,
      "two variables: " + refused.value_or("it is opened"));
  // Every owner but none opens it; and nothing asked is nothing refused.
  for (const CalibrationOwner owner :
       {CalibrationOwner::kTheReferenceEdits,
        CalibrationOwner::kTheLines,
        CalibrationOwner::kANewOneForAForcedLine,
        CalibrationOwner::kThePendingCalibrations,
        CalibrationOwner::kTheCompleteCalibrations,
        CalibrationOwner::kANewOneForItsReference})
    Expect(
        !amd::PromptWithoutAnOwner(all, of_a_solve, owner, "a-game", "why"),
        std::string("a calibration under ") + amd::Said(owner) + " is opened");
  Expect(
      !amd::PromptWithoutAnOwner(none, nothing, CalibrationOwner::kNone, "a-game", "why"),
      "no variable asks: nothing is refused");
  Expect(
      !amd::PromptWithoutAnOwner(none, of_a_solve, CalibrationOwner::kNone, "a-game", "why"),
      "no variable asks, whatever the launch would be asked");

  // Of a resolved launch: the environment, what the start-up sees, the owner. The two tools an answer can
  // call for are there: a program that is one.
  SetTools("/bin/sh", "/bin/sh");
  const amd::ProgramLaunch fresh = Launch("{stitching: {mapping_backend: nona}}", "{}");
  amd::CalibratingLine line;
  SetVariables(nullptr, nullptr, nullptr);
  Expect(!amd::PromptedCalibrationNotOpened(fresh, line, Seen(true, true)), "no variable: a new game is opened");
  SetVariables("1", "1", "1");
  refused = amd::PromptedCalibrationNotOpened(fresh, line, Seen(true, true, false, "no saved cameras"));
  Expect(
      refused && refused->find("calibrating with a prompt and no owner: ") == 0 &&
          refused->find("prompted would be calibrated (no saved cameras) under no owner") != std::string::npos &&
          refused->find("Interactive rink leveling requires") != std::string::npos,
      "the three variables on a new game: " + refused.value_or("it is opened"));
  Expect(
      !amd::PromptedCalibrationNotOpened(fresh, line, Seen(false, false)),
      "a launch the start-up sees play is not asked, whatever the environment");
  amd::SeenCalibration completion = Seen(false, false, false, "a completion");
  completion.in_its_own_graph = true;
  refused = amd::PromptedCalibrationNotOpened(fresh, line, completion);
  Expect(
      refused && refused->find("no launch of the one application has played one that has none") != std::string::npos,
      "a completion of a game without an owner, under the variables: " + refused.value_or("it is opened"));
  SetVariables("0", "2", "true");
  Expect(!amd::PromptedCalibrationNotOpened(fresh, line, Seen(true, true)), "values that ask for nothing: opened");
  SetVariables(nullptr, "1", nullptr);
  refused = amd::PromptedCalibrationNotOpened(fresh, line, Seen(true, true));
  Expect(
      refused && refused->find("HSTREAM_PROJECTION_CROP_FLOW asks for it") != std::string::npos &&
          refused->find("Interactive cropping requires") != std::string::npos,
      "the crop's variable on a new game: " + refused.value_or("it is opened"));
  // The mapping decides the sentence, not the refusal.
  refused = amd::PromptedCalibrationNotOpened(
      Launch("{stitching: {mapping_backend: opencv-magsac}}", "{}"), line, Seen(true, true));
  Expect(
      refused && refused->find("Interactive") == std::string::npos,
      "under a mapping that asks no crop the variable is refused by the rule: " + refused.value_or("it is opened"));
  SetVariables(nullptr, nullptr, "1");
  refused =
      amd::PromptedCalibrationNotOpened(fresh, line, Seen(false, true, false, "the saved rink mask is not marked"));
  Expect(
      refused && refused->find("HSTREAM_RINK_MASK_PAINT_FLOW asks for it") != std::string::npos &&
          refused->find("(the saved rink mask is not marked)") != std::string::npos,
      "the review of a mask alone on a game without an owner: " + refused.value_or("it is opened"));
  // An owner opens it: each way the reading can give one.
  SetVariables("1", "1", "1");
  const char* pending = "{hstream_ui: {stitching_calibration: {invalidation_id: an-owner, status: pending}}}";
  const char* complete = "{hstream_ui: {stitching_calibration: {invalidation_id: an-owner, status: complete}}}";
  Expect(
      !amd::PromptedCalibrationNotOpened(Launch("{}", pending), line, Seen(true, true)),
      "a pending calibration under its owner is opened");
  Expect(
      !amd::PromptedCalibrationNotOpened(Launch("{}", complete), line, Seen(false, true)),
      "a complete calibration under its owner is opened");
  Expect(
      amd::PromptedCalibrationNotOpened(
          Launch("{}", "{hstream_ui: {stitching_calibration: {invalidation_id: an-owner, status: other}}}"),
          line,
          Seen(true, true))
          .has_value(),
      "a saved calibration that is neither pending nor complete has no owner");
  Expect(
      !amd::PromptedCalibrationNotOpened(
          Launch("{stitching: {stitch_frame_time: \"00:00:05\"}}", "{}"), line, Seen(true, true)),
      "a new game solved at a reference that is not the beginning is opened");
  Expect(
      amd::PromptedCalibrationNotOpened(
          Launch("{stitching: {stitch_frame_time: \"00:00:05\"}}", "{}"), line, Seen(false, true))
          .has_value(),
      "a mask alone of a game without an owner is not, whatever the reference");
  Expect(
      !amd::PromptedCalibrationNotOpened(fresh, line, Seen(true, true, true)),
      "a line's reference that is another time is opened");
  line.forced = true;
  Expect(
      !amd::PromptedCalibrationNotOpened(Launch("{}", complete), line, Seen(true, true)),
      "a forced line of a game that had an owner is opened");
  Expect(
      amd::PromptedCalibrationNotOpened(fresh, line, Seen(true, true)).has_value(),
      "a forced line of a game that had none is not");
  line.forced = false;
  line.owner = "an-owner";
  Expect(
      !amd::PromptedCalibrationNotOpened(Launch("{}", complete), line, Seen(false, true)),
      "the owner the line names opens it");
  // The line itself reaches the owner's question. A saved calibration under an owner whose status is neither
  // pending nor complete has no owner by itself (above), so its launch is opened by its line alone: a forced
  // line, for which the configurator stages a new owner, and a line that names the owner.
  const char* neither = "{hstream_ui: {stitching_calibration: {invalidation_id: an-owner, status: other}}}";
  line = amd::CalibratingLine();
  auto unowned = amd::PromptedCalibrationNotOpened(Launch("{}", neither), line, Seen(true, true));
  Expect(
      unowned && unowned->find("calibrating with a prompt and no owner: ") == 0,
      "neither pending nor complete, a plain line: " + unowned.value_or("it is opened"));
  line.forced = true;
  unowned = amd::PromptedCalibrationNotOpened(Launch("{}", neither), line, Seen(true, true));
  Expect(!unowned, "neither pending nor complete, a forced line: its new owner opens it: " + unowned.value_or(""));
  line.forced = false;
  line.owner = "an-owner";
  unowned = amd::PromptedCalibrationNotOpened(Launch("{}", neither), line, Seen(true, true));
  Expect(!unowned, "neither pending nor complete, a line that names the owner: " + unowned.value_or(""));
  SetVariables(nullptr, nullptr, nullptr);
  SetTools(nullptr, nullptr);
}

// The two tools an operator's answer can call for, asked of a launch that is asked its leveling or its crop,
// and of one that is asked the ice before a crop by the content, whose solve the two render.
void TestTheTools() {
  namespace fs = std::filesystem;
  const fs::path none = fs::temp_directory_path() / "prompt-launch-test-no-tool";
  std::ofstream(none) << "#!/bin/sh\nexit 0\n";
  chmod(none.c_str(), 0644);
  const std::string no_tool = none.string();
  const LaunchPrompts leveling{true, false, false, false}, crop{false, true, false, false},
      of_a_solve{true, true, false, true}, ice{false, false, true, false}, mask{false, false, false, true}, nothing{};
  const std::string tail =
      " (an operator's answer can ask for the crop by the content, or for a geometry the in-process renderer "
      "declines, and nona and enblend render both)";
  SetTools("/bin/sh", "/bin/sh");
  for (const LaunchPrompts& prompts : {leveling, crop, of_a_solve, ice, mask, nothing})
    Expect(!amd::PromptedToolMissing(prompts), "both tools are found: " + Shown(prompts));
  const struct {
    const char* variable;
    const char* nona;
    const char* enblend;
  } missing[] = {{"HM_NONA", no_tool.c_str(), "/bin/sh"}, {"HM_ENBLEND", "/bin/sh", no_tool.c_str()}};
  for (const auto& tool : missing) {
    SetTools(tool.nona, tool.enblend);
    const std::string words = std::string("calibrating with a prompt without Hugin's tools: ") + tool.variable +
        " is not executable: " + no_tool + tail;
    for (const LaunchPrompts& prompts : {leveling, crop, of_a_solve}) {
      const auto refused = amd::PromptedToolMissing(prompts);
      Expect(
          refused && *refused == words,
          std::string(tool.variable) + " that is no program, a launch asked " + Shown(prompts) + ": " +
              refused.value_or("it is opened"));
    }
    // A launch that is asked the ice before a crop by the content is given no geometry by its operator, and
    // its own framing is rendered by the two tools: asked, with its own reason.
    const auto of_the_content = amd::PromptedToolMissing(ice);
    Expect(
        of_the_content &&
            *of_the_content ==
                std::string("calibrating with a prompt without Hugin's tools: ") + tool.variable +
                    " is not executable: " + no_tool +
                    " (the launch's framing crops by the content, which nona and enblend render whatever renderer the "
                    "settings name)",
        std::string(tool.variable) + " that is no program, a launch asked " + Shown(ice) + ": " +
            of_the_content.value_or("it is opened"));
    // A launch that is asked the mask's review alone, or nothing, is asked for no tool.
    for (const LaunchPrompts& prompts : {mask, nothing})
      Expect(
          !amd::PromptedToolMissing(prompts),
          std::string(tool.variable) + " that is no program, a launch asked " + Shown(prompts));
  }
  // Both missing: the first one is said.
  SetTools(no_tool.c_str(), no_tool.c_str());
  auto refused = amd::PromptedToolMissing(of_a_solve);
  Expect(
      refused && refused->find("HM_NONA is not executable") != std::string::npos &&
          refused->find("HM_ENBLEND") == std::string::npos,
      "both missing: " + refused.value_or("it is opened"));

  // Of a resolved launch: asked behind the owner's refusal, and only of a launch that is asked a geometry.
  const char* complete = "{hstream_ui: {stitching_calibration: {invalidation_id: an-owner, status: complete}}}";
  const char* pending = "{hstream_ui: {stitching_calibration: {invalidation_id: an-owner, status: pending}}}";
  amd::CalibratingLine line;
  SetTools("/bin/sh", no_tool.c_str());
  SetVariables("1", "1", "1");
  refused = amd::PromptedCalibrationNotOpened(
      Launch("{stitching: {mapping_backend: nona}}", pending), line, Seen(true, true));
  Expect(
      refused && refused->find("calibrating with a prompt without Hugin's tools: HM_ENBLEND is not executable") == 0,
      "a solve under its owner, asked its leveling and its crop, with a tool missing: " +
          refused.value_or("it is opened"));
  refused =
      amd::PromptedCalibrationNotOpened(Launch("{stitching: {mapping_backend: nona}}", "{}"), line, Seen(true, true));
  Expect(
      refused && refused->find("calibrating with a prompt and no owner: ") == 0,
      "the owner is asked before the tools: " + refused.value_or("it is opened"));
  Expect(
      !amd::PromptedCalibrationNotOpened(
          Launch("{stitching: {mapping_backend: nona}}", complete), line, Seen(false, true)),
      "a mask alone under its owner is asked no geometry, and no tool");
  Expect(
      !amd::PromptedCalibrationNotOpened(
          Launch("{stitching: {mapping_backend: opencv-magsac}}", pending), line, Seen(true, true)),
      "a solve whose mapping is not Hugin's is asked neither its leveling nor its crop, and no tool");
  SetVariables(nullptr, nullptr, "1");
  Expect(
      !amd::PromptedCalibrationNotOpened(
          Launch("{stitching: {mapping_backend: nona}}", pending), line, Seen(true, true)),
      "the paint's variable alone on a solve asks for no tool");
  // The same where the launch's framing crops by the content: the ice is reviewed before that crop, and the
  // two tools render it.
  const char* by_the_content = "{stitching: {mapping_backend: nona, projection_framing: {auto_crop: true}}}";
  refused = amd::PromptedCalibrationNotOpened(Launch(by_the_content, pending), line, Seen(true, true));
  Expect(
      refused && refused->find("calibrating with a prompt without Hugin's tools: HM_ENBLEND is not executable") == 0 &&
          refused->find("the launch's framing crops by the content") != std::string::npos,
      "the paint's variable alone on a solve whose framing crops by the content asks for both: " +
          refused.value_or("it is opened"));
  Expect(
      !amd::PromptedCalibrationNotOpened(Launch(by_the_content, complete), line, Seen(false, true)),
      "a mask alone of such a game is asked for no tool");
  SetVariables(nullptr, "1", nullptr);
  refused = amd::PromptedCalibrationNotOpened(
      Launch("{stitching: {mapping_backend: nona}}", pending), line, Seen(true, true));
  Expect(
      refused && refused->find("HM_ENBLEND is not executable") != std::string::npos,
      "the crop's variable alone on a solve asks for both: " + refused.value_or("it is opened"));
  Expect(
      !amd::PromptedCalibrationNotOpened(
          Launch("{stitching: {mapping_backend: nona}}", pending), line, Seen(false, false)),
      "a line that plays is asked for no tool");
  SetVariables(nullptr, nullptr, nullptr);
  Expect(
      !amd::PromptedCalibrationNotOpened(
          Launch("{stitching: {mapping_backend: nona}}", pending), line, Seen(true, true)),
      "no variable: no tool is asked for");
  SetTools(nullptr, nullptr);
  std::error_code ignored;
  fs::remove(none, ignored);
}

// The names the two tools are looked for by where no variable names them, and the look itself: by a PATH of
// the test's own, with tools of the test's own names, which no host holds in /usr/bin.
void TestTheLook() {
  namespace fs = std::filesystem;
  const size_t count = sizeof(amd::kPromptedTools) / sizeof(amd::kPromptedTools[0]);
  Expect(count == 2, "two tools are asked of a prompted launch");
  Expect(
      count == 2 && std::string(amd::kPromptedTools[0].variable) == "HM_NONA" &&
          std::string(amd::kPromptedTools[0].name) == "nona",
      "nona, by HM_NONA or by its name");
  Expect(
      count == 2 && std::string(amd::kPromptedTools[1].variable) == "HM_ENBLEND" &&
          std::string(amd::kPromptedTools[1].name) == "enblend",
      "enblend, by HM_ENBLEND or by its name");

  const fs::path root = fs::temp_directory_path() / ("prompt-launch-test-look-" + std::to_string(getpid()));
  std::error_code ignored;
  fs::remove_all(root, ignored);
  const fs::path both = root / "both", first = root / "first", locked = root / "locked";
  for (const fs::path& directory : {both, first, locked})
    fs::create_directories(directory);
  const char* const one = "prompt-launch-test-tool-one";
  const char* const two = "prompt-launch-test-tool-two";
  for (const fs::path& program : {both / one, both / two, first / one, locked / one, locked / two}) {
    std::ofstream(program) << "#!/bin/sh\nexit 0\n";
    chmod(program.c_str(), 0755);
  }
  const std::vector<amd::NamedTool> tools{{"PROMPT_LAUNCH_TEST_ONE", one}, {"PROMPT_LAUNCH_TEST_TWO", two}};
  unsetenv("PROMPT_LAUNCH_TEST_ONE");
  unsetenv("PROMPT_LAUNCH_TEST_TWO");
  const char* searched = std::getenv("PATH");
  const std::string before = searched ? searched : "";
  const auto look = [&](const fs::path& directory) {
    setenv("PATH", directory.c_str(), 1);
    const auto said = amd::ToolNotFound(tools, "refused: ", " (why)");
    setenv("PATH", before.c_str(), 1);
    return said;
  };
  auto said = look(both);
  Expect(!said, "no variable: both tools are found by their names on the PATH: " + said.value_or(""));
  said = look(first);
  Expect(
      said && *said == std::string("refused: Required Hugin executable not found: ") + two + " (why)",
      "no variable: the tool the PATH does not hold is named, by its name: " + said.value_or("it is found"));
  said = look(root / "nothing-here");
  Expect(
      said && *said == std::string("refused: Required Hugin executable not found: ") + one + " (why)",
      "no variable: the first tool that is not found is said: " + said.value_or("it is found"));
  // A variable names its tool before the PATH is searched.
  setenv("PROMPT_LAUNCH_TEST_TWO", (both / two).c_str(), 1);
  said = look(first);
  Expect(!said, "a variable names the tool the PATH does not hold: " + said.value_or(""));
  unsetenv("PROMPT_LAUNCH_TEST_TWO");
  // The look's own failure: a directory of the PATH that cannot be searched. An administrator searches
  // every directory, so the row is played by an ordinary account alone.
  if (geteuid() != 0) {
    chmod(locked.c_str(), 0);
    said = look(locked);
    chmod(locked.c_str(), 0755);
    Expect(
        said && said->find("refused: a tool cannot be looked for: ") == 0,
        "a directory of the PATH that cannot be searched: " + said.value_or("nothing is said"));
  } else {
    std::cout << "(an administrator's account: the row of a directory that cannot be searched is not played)"
              << std::endl;
  }
  fs::remove_all(root, ignored);
}
} // namespace

int main() {
  TestWhatAsks();
  TestThePromptsOfALaunch();
  TestTheOwner();
  TestWhatIsRead();
  TestTheRefusal();
  TestTheTools();
  TestTheLook();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
