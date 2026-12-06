// Which diagnostic drawing a launch asks of the shared cropper and play tracker.
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/program/ProgramDiagnosticDrawing.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
YAML::Node Empty() {
  return YAML::Node(YAML::NodeType::Map);
}
// The three switches as one word: the players' boxes, the play tracker's
// drawing, the cropper's play tracking.
std::string Word(const hm::program::ProgramDiagnosticDrawing& drawing) {
  return std::string(drawing.player_tracking ? "P" : "-") + (drawing.tracker_draw ? "D" : "-") +
      (drawing.play_tracking ? "T" : "-");
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected the baseline and the streaming structural YAML");
    const auto baseline = YAML::LoadFile(argv[1]), structural = YAML::LoadFile(argv[2]);
    const std::string cropper = "pipeline.hmplaycropper.", tracker = "pipeline.ds-playtracker.";
    // The layers in precedence order: the user's, the game's, the launch's options.
    const auto resolve = [&](const std::string& user,
                             const std::string& game,
                             const std::vector<std::string>& options,
                             const YAML::Node& base,
                             const YAML::Node& native) {
      const auto config = hm::config::ResolveProgramConfiguration(
          base, user.empty() ? Empty() : YAML::Load(user), game.empty() ? Empty() : YAML::Load(game), native, options);
      Check(config.ok(), config.status().ToString());
      return hm::program::ResolveProgramDiagnosticDrawing(*config);
    };
    const auto word = [&](const std::string& user, const std::string& game, const std::vector<std::string>& options) {
      const auto drawing = resolve(user, game, options, baseline, structural);
      Check(drawing.ok(), drawing.status().ToString());
      return Word(*drawing);
    };
    const auto refused = [&](const std::string& user, const std::vector<std::string>& options, const char* said) {
      const auto drawing = resolve(user, "", options, baseline, structural);
      Check(
          !drawing.ok() && absl::IsInvalidArgument(drawing.status()) &&
              drawing.status().message().find(said) != std::string::npos,
          std::string("Not refused with '") + said + "': " + (options.empty() ? user : options[0]) + ": " +
              drawing.status().ToString());
    };

    // The shipped configuration draws nothing.
    Check(word("", "", {}) == "---", "The shipped configuration asks for diagnostic drawing");

    // The canonical switches. The players' switch draws the boxes. The moving
    // boxes switch turns on the play tracker's drawing and the cropper's play
    // tracking. The debug switch turns on all three. A switch is a boolean,
    // or 0 or 1.
    Check(word("", "", {"plot.plot_individual_player_tracking=true"}) == "P--", "The players' switch");
    Check(word("", "", {"plot.plot_moving_boxes=true"}) == "-DT", "The moving boxes switch");
    Check(word("", "", {"plot.debug_play_tracker=true"}) == "PDT", "The debug switch");
    Check(word("", "", {"plot.plot_moving_boxes=1"}) == "-DT", "A canonical switch written 1");
    Check(word("", "", {"plot.debug_play_tracker=0,plot.plot_individual_player_tracking=1"}) == "P--", "0 and 1");
    refused("", {"plot.plot_moving_boxes=maybe"}, "plot.plot_moving_boxes must be a boolean");
    refused("plot: {debug_play_tracker: null}", {}, "plot.debug_play_tracker must be a boolean");
    {
      // The baseline holds the canonical switches, so a missing one is a broken configuration.
      auto broken = YAML::Clone(baseline);
      broken["plot"].remove("plot_moving_boxes");
      const auto drawing = resolve("", "", {}, broken, structural);
      Check(
          !drawing.ok() && drawing.status().message().find("missing plot.plot_moving_boxes") != std::string::npos,
          "A configuration without a canonical switch was resolved");
    }

    // The element's own key, in each of its two written forms.
    Check(word("", "", {cropper + "plot-player-tracking=1"}) == "P--", "The cropper's own players key");
    Check(word("", "", {tracker + "draw=true"}) == "-D-", "The play tracker's own key");
    Check(word("", "", {cropper + "plot-play-tracking=1"}) == "--T", "The cropper's own play tracking key");
    refused("", {cropper + "plot-play-tracking=maybe"}, "pipeline.hmplaycropper.plot-play-tracking must be a boolean");

    // The own key wins from the canonical switch's layer or a higher one, and loses from a lower one.
    const std::string canonical_on = "plot: {plot_individual_player_tracking: true}";
    const std::string canonical_off = "plot: {plot_individual_player_tracking: false}";
    const std::string own_on = "pipeline: {hmplaycropper: {plot-player-tracking: 1}}";
    const std::string own_off = "pipeline: {hmplaycropper: {plot-player-tracking: 0}}";
    Check(word(canonical_on, own_off, {}) == "---", "An own key above the canonical switch did not win");
    Check(word(own_off, canonical_on, {}) == "P--", "An own key below the canonical switch won");
    Check(word(own_on, canonical_off, {}) == "---", "An own key below a canonical switch that is off won");
    Check(word(canonical_off, own_on, {}) == "P--", "An own key above a canonical switch that is off did not win");
    Check(
        word("", "", {"plot.plot_individual_player_tracking=true," + cropper + "plot-player-tracking=0"}) == "---",
        "An own key in the canonical switch's layer did not win");
    Check(
        word("", "", {"plot.plot_individual_player_tracking=false," + cropper + "plot-player-tracking=1"}) == "P--",
        "An own key in the layer of a canonical switch that is off did not win");
    // The mapped value has the layer of the highest canonical switch that is
    // on. Here that is the user's debug switch, so the game's own key wins,
    // though the launch turns the other canonical switch off above it.
    Check(
        word(
            "plot: {debug_play_tracker: true}",
            "pipeline: {ds-playtracker: {draw: 0}}",
            {"plot.plot_moving_boxes=false"}) == "P-T",
        "The mapped value did not take the layer of the highest switch that is on");
    // With neither on, it has the layer of the highest one, which the game's own key is below.
    Check(
        word("", "pipeline: {ds-playtracker: {draw: 1}}", {"plot.plot_moving_boxes=false"}) == "---",
        "An own key below both canonical switches, which are off, won");
    {
      // An own key in the structural file wins over the baseline's canonical switches.
      auto native = YAML::Clone(structural);
      native["hmplaycropper"]["plot-player-tracking"] = 1;
      const auto drawing = resolve("", "", {}, baseline, native);
      Check(drawing.ok() && Word(*drawing) == "P--", "A structural own key lost to the baseline");
      // A canonical switch above it wins.
      const auto above = resolve(canonical_off, "", {}, baseline, native);
      Check(above.ok() && Word(*above) == "---", "A structural own key won over the user's canonical switch");
    }

    // A private property is read after the own key, whichever layer wrote it.
    const std::string private_on = "pipeline: {hmplaycropper: {private-properties: {plot-player-tracking: 1}}}";
    const std::string private_off = "pipeline: {hmplaycropper: {private-properties: {plot-player-tracking: 0}}}";
    Check(word(private_on, "", {}) == "P--", "A private property did not turn the boxes on");
    Check(
        word(private_off, "", {"plot.debug_play_tracker=true"}) == "-DT",
        "The user's private property lost to the launch's canonical switch");
    Check(
        word(private_off, "", {cropper + "plot-player-tracking=1"}) == "---",
        "The user's private property lost to the launch's own key");
    Check(
        word(private_on, canonical_off, {cropper + "plot-player-tracking=0"}) == "P--",
        "The user's private property lost to higher layers that turn the boxes off");
    Check(
        word("pipeline: {ds-playtracker: {private-properties: {draw: 1}}}", "", {}) == "-D-",
        "The play tracker's private property");
    // The element takes the name with underscores there too.
    Check(
        word("pipeline: {hmplaycropper: {private-properties: {plot_play_tracking: 1}}}", "", {}) == "--T",
        "A private property spelled with underscores");
    refused(
        "pipeline: {hmplaycropper: {private-properties: {plot_play_tracking: 1, plot-play-tracking: 0}}}",
        {},
        "under two spellings");
    // It is 0 or 1 there. The element reads a number, and would read any other text as 0.
    for (const char* value : {"true", "false", "2", "01", "on", "''", "null", "[1]"})
      refused(
          std::string("pipeline: {hmplaycropper: {private-properties: {plot-player-tracking: ") + value + "}}}",
          {},
          "pipeline.hmplaycropper.private-properties.plot-player-tracking must be 0 or 1");

    // The name is no property of either element.
    for (const auto* option :
         {"pipeline.hmplaycropper.properties.plot-player-tracking=1",
          "pipeline.hmplaycropper.properties.plot-player-tracking=0",
          "pipeline.hmplaycropper.properties.plot_play_tracking=1",
          "pipeline.ds-playtracker.properties.draw=1"})
      refused("", {option}, "is not read there; set pipeline.");
    refused("", {cropper + "properties.plot-player-tracking=1"}, "set pipeline.hmplaycropper.plot-player-tracking");
    refused("", {tracker + "properties.draw=1"}, "set pipeline.ds-playtracker.draw");
    // The own key spelled with underscores is one this reader would not have seen.
    refused("", {cropper + "plot_player_tracking=1"}, "must be spelled with dashes: plot-player-tracking");
    refused("", {cropper + "plot_play_tracking=0"}, "must be spelled with dashes: plot-play-tracking");

    // What a run appends to the two elements' private properties.
    using hm::program::DrawingProperties;
    using hm::program::ProgramDiagnosticDrawing;
    const auto appended = [](bool players, bool draw, bool play) {
      ProgramDiagnosticDrawing drawing;
      drawing.player_tracking = players;
      drawing.tracker_draw = draw;
      drawing.play_tracking = play;
      const auto properties = DrawingProperties(drawing);
      return properties.play_tracker + "|" + properties.cropper;
    };
    Check(appended(false, false, false) == "|", "A run without drawing appends something");
    // The play tracker colours the players for the cropper's boxes.
    Check(appended(true, false, false) == ";color-players=1|;plot-player-tracking=1", appended(true, false, false));
    Check(appended(false, true, false) == ";draw=1|", appended(false, true, false));
    Check(appended(false, false, true) == "|;plot-play-tracking=1", appended(false, false, true));
    Check(
        appended(true, true, true) == ";draw=1;color-players=1|;plot-play-tracking=1;plot-player-tracking=1",
        appended(true, true, true));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
