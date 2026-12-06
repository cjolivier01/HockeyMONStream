// Whether a launch frames by the reviewed rink map, and with which adjustments.
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/program/ProgramRinkFraming.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected the baseline and the streaming structural YAML");
    const auto baseline = YAML::LoadFile(argv[1]), native = YAML::LoadFile(argv[2]);
    const std::string settings = "pipeline.ds-playtracker.private-properties.";
    const auto resolve = [&](const std::vector<std::string>& options, const YAML::Node& base) {
      const auto config = hm::config::ResolveProgramConfiguration(
          base, YAML::Node(YAML::NodeType::Map), YAML::Node(YAML::NodeType::Map), native, options);
      Check(config.ok(), config.status().ToString());
      return hm::program::ResolveProgramRinkFraming(*config);
    };
    const auto take = [&](const std::vector<std::string>& options) {
      const auto result = resolve(options, baseline);
      Check(result.ok(), result.status().ToString());
      return *result;
    };

    // The baseline ships framing off, with anticipation selected for when it is turned on.
    Check(!take({}).has_value(), "The shipped configuration frames by the rink map");
    auto framing = take({settings + "rink-camera-enable=1"});
    Check(
        framing && framing->anticipate && !framing->frame_goals && !framing->adaptive_zoom,
        "Turning framing on did not give the baseline's anticipation alone");
    // Each adjustment by itself, under either spelling of a switch.
    framing = take(
        {settings + "rink-camera-enable=true," + settings + "rink-camera-anticipate=false," + settings +
         "rink-camera-frame-goals=true"});
    Check(
        framing && !framing->anticipate && framing->frame_goals && !framing->adaptive_zoom,
        "The goal-framing adjustment was not selected by itself");
    framing = take(
        {settings + "rink-camera-enable=1," + settings + "rink-camera-anticipate=0," + settings +
         "rink-camera-adaptive-zoom=1"});
    Check(
        framing && !framing->anticipate && !framing->frame_goals && framing->adaptive_zoom,
        "The adaptive-zoom adjustment was not selected by itself");
    // The adjustments mean nothing while framing is off.
    Check(
        !take({settings + "rink-camera-frame-goals=1," + settings + "rink-camera-adaptive-zoom=1"}).has_value(),
        "An adjustment turned framing on");
    // On with no adjustment is refused, in the NVIDIA configurator's words.
    auto refused = resolve({settings + "rink-camera-enable=1," + settings + "rink-camera-anticipate=0"}, baseline);
    Check(
        !refused.ok() && absl::IsFailedPrecondition(refused.status()) &&
            refused.status().message() == "Select a rink-framing adjustment or turn off rink-aware framing",
        "Framing without an adjustment was not refused as the NVIDIA application refuses it");
    // A switch is 0, 1, false or true: what the play tracker itself takes.
    for (const char* spelled : {"yes", "on", "2", "TRUE", ""}) {
      refused = resolve({settings + "rink-camera-enable=" + spelled}, baseline);
      Check(
          !refused.ok() && absl::IsInvalidArgument(refused.status()),
          std::string("A switch spelled '") + spelled + "' was accepted");
    }
    refused = resolve({settings + "rink-camera-enable=1," + settings + "rink-camera-anticipate=maybe"}, baseline);
    Check(!refused.ok() && absl::IsInvalidArgument(refused.status()), "An adjustment that is no switch was accepted");
    // The play tracker would take the names with underscores, which this reader does not see.
    refused = resolve({settings + "rink_camera_enable=1"}, baseline);
    Check(
        !refused.ok() && refused.status().message().find("rink-camera-enable") != std::string::npos,
        "A setting spelled with underscores was not refused by its name");
    // A name the play tracker does not know is refused, as the play tracker refuses it: a misspelled
    // adjustment could otherwise leave framing on without it.
    for (const char* unknown : {"rink-camera-frame-goal", "rink-camera-", "rink_camera_zoom"}) {
      for (const char* enabled : {"0", "1"}) {
        refused = resolve({settings + "rink-camera-enable=" + enabled + "," + settings + unknown + "=1"}, baseline);
        Check(
            !refused.ok() && absl::IsInvalidArgument(refused.status()) &&
                refused.status().message().find(unknown) != std::string::npos,
            std::string("The unknown setting ") + unknown + " was accepted with framing at " + enabled);
      }
    }
    // The settings are private ones. Under the element's typed properties, or beside them, nothing would read
    // one: the NVIDIA application hands the typed ones to the element, which has no such property. The
    // refusal names what was written and where to write it.
    for (const char* place : {"pipeline.ds-playtracker.properties.", "pipeline.ds-playtracker."}) {
      for (const auto& [name, dashed] :
           {std::pair<const char*, const char*>{"rink-camera-frame-goals", "rink-camera-frame-goals"},
            {"rink_camera_enable", "rink-camera-enable"},
            {"rink-camera-game-directory", "rink-camera-game-directory"}}) {
        refused = resolve({settings + "rink-camera-enable=1," + place + name + "=1"}, baseline);
        Check(
            !refused.ok() && absl::IsInvalidArgument(refused.status()) &&
                refused.status().message() ==
                    std::string(place) + name + " is not read there; set " + settings + dashed,
            std::string("The misplaced setting ") + place + name + ": " + refused.status().ToString());
      }
      // A name the play tracker does not know is said to be unknown, not sent on to the private settings.
      refused = resolve({settings + "rink-camera-enable=1," + place + "rink-camera-frame-goal=1"}, baseline);
      Check(
          !refused.ok() &&
              refused.status().message() == std::string(place) + "rink-camera-frame-goal is not a rink-framing setting",
          std::string("The misplaced unknown setting under ") + place + ": " + refused.status().ToString());
    }
    // Each of the three maps is a map where it is there. A `properties` written without the space after a
    // colon is one text, and would hide the adjustment written in it.
    for (const char* shaped :
         {"properties: 'rink-camera-frame-goals:1'",
          "properties: [rink-camera-frame-goals]",
          "properties: ~",
          "private-properties: 'rink-camera-enable:1'",
          "private-properties: ~"}) {
      const auto config = hm::config::ResolveProgramConfiguration(
          baseline,
          YAML::Node(YAML::NodeType::Map),
          YAML::Load(std::string("pipeline: {ds-playtracker: {") + shaped + "}}"),
          native,
          {});
      Check(config.ok(), config.status().ToString());
      refused = hm::program::ResolveProgramRinkFraming(*config);
      const std::string group =
          std::string("pipeline.ds-playtracker.") + std::string(shaped).substr(0, std::string(shaped).find(':'));
      Check(
          !refused.ok() && absl::IsInvalidArgument(refused.status()) &&
              refused.status().message() == group + " must be a map",
          std::string("A group that is not a map was accepted: ") + shaped + ": " + refused.status().ToString());
    }
    // The game's directory is the play tracker's own name. A configuration may hold one; the run gives its own.
    framing = take({settings + "rink-camera-enable=1," + settings + "rink-camera-game-directory=/another/game"});
    Check(
        framing && framing->anticipate && !framing->frame_goals && !framing->adaptive_zoom,
        "A configured game directory changed the framing");
    Check(
        !take({settings + "rink-camera-game-directory=/another/game"}).has_value(),
        "A configured game directory turned framing on");
    // The baseline holds all four: one missing is a broken configuration.
    auto incomplete = YAML::Clone(baseline);
    incomplete["pipeline"]["ds-playtracker"]["private-properties"].remove("rink-camera-anticipate");
    refused = resolve({settings + "rink-camera-enable=1"}, incomplete);
    Check(
        !refused.ok() && refused.status().message().find("rink-camera-anticipate") != std::string::npos,
        "A baseline without an adjustment's switch was accepted");

    // The play tracker's settings for a run that frames, and the directory they cannot carry.
    const auto text = hm::program::RinkFramingProperties({true, false, true}, "/games/a game");
    Check(
        text.ok() &&
            *text ==
                ";rink-camera-enable=1;rink-camera-anticipate=1;rink-camera-frame-goals=0"
                ";rink-camera-adaptive-zoom=1;rink-camera-game-directory=/games/a game",
        "The play tracker's framing settings are not as it reads them");
    for (const std::string directory :
         {std::string(), std::string("/games/a;b"), std::string("/games/a=b"), std::string("/games/a\0b", 10)})
      Check(
          !hm::program::RinkFramingProperties({true, false, false}, directory).ok(),
          "A game directory the settings cannot carry was accepted");
    std::cout << "rink framing configuration: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
