// What the AMD start-up reads of a calibration's prompts, before the application claims its game
// (PromptLaunch.h): which prompts the environment asks for, which of them a launch is asked, who owns the
// calibration the launch makes, and the refusal of a prompt on a calibration that has no owner. Nothing here
// writes anything, and nothing here waits: a prompt's wait is the stitching library's, on the stitcher's
// worker.
// docs/gpu-backend-one-application-plan.md, unit 30f.
#include "src/apps/hstream-cli/amd_sides/PromptLaunch.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iterator>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"

namespace hm::application::amd {

bool PromptVariableAsks(const char* value) {
  return value && std::strcmp(value, "1") == 0;
}

PromptsAsked PromptsTheVariablesAskFor(const char* leveling, const char* crop, const char* paint) {
  PromptsAsked asked;
  asked.leveling = PromptVariableAsks(leveling);
  asked.crop = PromptVariableAsks(crop);
  asked.paint = PromptVariableAsks(paint);
  return asked;
}

PromptsAsked PromptsTheEnvironmentAsksFor() {
  return PromptsTheVariablesAskFor(
      std::getenv(kLevelingPromptVariable), std::getenv(kCropPromptVariable), std::getenv(kPaintPromptVariable));
}

LaunchPrompts PromptsOf(const PromptsAsked& asked, const PromptedCalibration& made) {
  LaunchPrompts prompts;
  // A solve asks its leveling and its crop; a reframe asks them under the saved review alone. Both only where
  // the mapping is Hugin's.
  const bool aligned = made.nona && (made.solves || (made.reframes && made.review_pending));
  prompts.leveling = asked.leveling && aligned;
  prompts.crop = asked.crop && aligned;
  // The ice before a crop by the content: every solve and every reframe of such a framing, the review's flag
  // or not.
  prompts.ice_before_crop = asked.paint && made.nona && made.automatic_crop && (made.solves || made.reframes);
  prompts.mask = asked.paint && made.masks;
  return prompts;
}

PromptedCalibration ReadPromptedCalibration(const ProgramLaunch& launch, const SeenCalibration& seen) {
  PromptedCalibration made;
  made.solves = seen.solves;
  made.masks = seen.masks;
  made.reframes = seen.reframes;
  try {
    const YAML::Node& document = launch.Restored().values;
    const auto backend =
        hm::stitching::ParseMappingBackend(hm::get_node_value(document, "stitching.mapping_backend", std::string()));
    made.nona = backend.ok() && *backend == hm::stitching::MappingBackend::kNona;
    const auto framing = hm::stitching::read_stitch_projection_framing(document);
    made.automatic_crop = framing.ok() && framing->auto_crop;
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
  }
  try {
    // As the library reads it where a reframe begins: a boolean, and none where it is no boolean.
    const auto review = get_node(launch.saved, "hstream_ui.stitching_calibration.review_pending");
    made.review_pending = review && review->IsDefined() && review->as<bool>(false);
  } catch (const std::exception&) {
  }
  return made;
}

CalibrationOwner OwnerOf(const CalibrationOwnership& ownership) {
  if (ownership.another_reference)
    return CalibrationOwner::kTheReferenceEdits;
  if (ownership.line_names_an_owner)
    return CalibrationOwner::kTheLines;
  if (ownership.forced && !ownership.saved_owner.empty())
    return CalibrationOwner::kANewOneForAForcedLine;
  if (!ownership.saved_owner.empty()) {
    if (ownership.saved_status == "pending")
      return CalibrationOwner::kThePendingCalibrations;
    if (ownership.saved_status == "complete")
      return CalibrationOwner::kTheCompleteCalibrations;
    // A saved calibration that is neither: the configurator's claim stages no owner for a game that names one.
    return CalibrationOwner::kNone;
  }
  if (ownership.solves && !ownership.saved_reference && ownership.reference_ns && *ownership.reference_ns != 0)
    return CalibrationOwner::kANewOneForItsReference;
  return CalibrationOwner::kNone;
}

const char* Said(CalibrationOwner owner) {
  switch (owner) {
    case CalibrationOwner::kNone:
      return "no owner";
    case CalibrationOwner::kTheReferenceEdits:
      return "the owner a line's other reference is published under";
    case CalibrationOwner::kTheLines:
      return "the owner the line names";
    case CalibrationOwner::kANewOneForAForcedLine:
      return "a new owner for a forced line";
    case CalibrationOwner::kThePendingCalibrations:
      return "the pending calibration's owner";
    case CalibrationOwner::kTheCompleteCalibrations:
      return "the complete calibration's owner";
    case CalibrationOwner::kANewOneForItsReference:
      return "a new owner for a first capture at its reference";
  }
  return "no owner";
}

CalibrationOwnership ReadCalibrationOwnership(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  CalibrationOwnership ownership;
  ownership.line_names_an_owner = line.owner.has_value();
  ownership.forced = line.forced;
  ownership.another_reference = seen.another_reference;
  ownership.solves = seen.solves;
  try {
    ownership.saved_owner =
        hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.invalidation_id", std::string());
    ownership.saved_status = hm::get_node_value(launch.saved, "hstream_ui.stitching_calibration.status", std::string());
  } catch (const std::exception&) {
    // A saved state that does not read gives no owner: the start-up's reading of the calibration refuses it.
    ownership.saved_owner.clear();
    ownership.saved_status.clear();
  }
  try {
    ownership.saved_reference = get_node(launch.saved, "stitching.stitch_frame_time").has_value();
    // The launch's reference: the line's first, as the configurator sets its document to it before it reads
    // anything, and else the one the settings resolve, by the reader its claim reads it with.
    if (line.reference) {
      ownership.reference_ns = hm::stitch_frame_time_to_nanoseconds(*line.reference);
    } else if (const auto resolved = hm::stitching::private_stitch_frame_time(launch.Restored().values);
               resolved.ok()) {
      ownership.reference_ns = *resolved;
    }
  } catch (const std::exception&) {
    // A reference that does not read is none: another question refuses it.
    ownership.reference_ns.reset();
  }
  return ownership;
}

std::optional<std::string> PromptWithoutAnOwner(
    const PromptsAsked& asked,
    const LaunchPrompts& prompts,
    CalibrationOwner owner,
    const std::string& game,
    const std::string& why) {
  if (!asked.Any() || owner != CalibrationOwner::kNone)
    return std::nullopt;
  std::string variables;
  int count = 0;
  for (const auto& [asks, variable] :
       {std::pair{asked.leveling, kLevelingPromptVariable},
        std::pair{asked.crop, kCropPromptVariable},
        std::pair{asked.paint, kPaintPromptVariable}}) {
    if (!asks)
      continue;
    variables += std::string(count ? " and " : "") + variable;
    ++count;
  }
  // What the stitching library says of the first prompt it refuses without an owner, where the launch would
  // be asked one: its leveling's sentence, then its crop's.
  const char* refused = prompts.leveling
      ? "Interactive rink leveling requires a reserved stitching calibration generation"
      : prompts.crop ? "Interactive cropping requires a reserved calibration generation"
                     : nullptr;
  return "calibrating with a prompt and no owner: " + variables + (count > 1 ? " ask" : " asks") + " for it, and " +
      game + " would be calibrated (" + why + ") under no owner: " +
      (refused ? std::string("the solve would end at its prompt with the game written (") + refused + ")"
               : std::string(
                     "a prompt is answered for a calibration that has an owner, and no launch of the one "
                     "application has played one that has none")) +
      "; the AMD launcher reserves an owner for every calibration";
}

std::optional<std::string> ToolNotFound(
    const std::vector<NamedTool>& tools,
    const std::string& refused,
    const std::string& why) {
  try {
    for (const NamedTool& tool : tools) {
      const auto found = hm::stitching::HuginProject::ResolveExecutable(tool.variable, tool.name);
      if (!found.ok())
        return refused + std::string(found.status().message()) + why;
    }
  } catch (const std::filesystem::filesystem_error& error) {
    // The look for a tool can itself fail, at a directory of the PATH that cannot be searched.
    return refused + std::string("a tool cannot be looked for: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> PromptedToolMissing(const LaunchPrompts& prompts) {
  // An operator's answer can give a geometry the two tools render; a framing that crops by the content is
  // rendered by them whatever is answered.
  const bool answers_a_geometry = prompts.leveling || prompts.crop;
  if (!answers_a_geometry && !prompts.ice_before_crop)
    return std::nullopt;
  return ToolNotFound(
      {std::begin(kPromptedTools), std::end(kPromptedTools)},
      "calibrating with a prompt without Hugin's tools: ",
      answers_a_geometry
          ? " (an operator's answer can ask for the crop by the content, or for a geometry the in-process "
            "renderer declines, and nona and enblend render both)"
          : " (the launch's framing crops by the content, which nona and enblend render whatever renderer the "
            "settings name)");
}

std::optional<std::string> PromptedCalibrationNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  if (!seen.Calibrates())
    return std::nullopt;
  const PromptsAsked asked = PromptsTheEnvironmentAsksFor();
  if (!asked.Any())
    return std::nullopt;
  const LaunchPrompts prompts = PromptsOf(asked, ReadPromptedCalibration(launch, seen));
  if (auto refused = PromptWithoutAnOwner(
          asked,
          prompts,
          OwnerOf(ReadCalibrationOwnership(launch, line, seen)),
          launch.game.filename().string(),
          seen.why))
    return refused;
  return PromptedToolMissing(prompts);
}

} // namespace hm::application::amd
