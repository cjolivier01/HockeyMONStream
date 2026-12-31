// What the AMD start-up reads of a launch's rotation of the stitched output (TurnedLaunch.h), on games of
// this test's own, files that hold nothing: the option's value against both option tables; the launch's
// angle against the configurator's own; the turn, row by row, against the configurator's own function on a
// copy of the same game; a rotation left authorized against what the configurator's load makes of the same
// game; an option's text that is no number against the configurator's own reading of that option; a turn
// before a replay; a board whose corners a turn retires; and that the readings make nothing.
// No launch is made and no GPU is asked.
// docs/gpu-backend-one-application-plan.md, unit 30c.
#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/TurnedLaunch.h"
#include "src/apps/hstream-cli/configurator.h"

namespace hm {
// The configurator's own rule, asked as its launch asks it.
struct ConfiguratorTestAccess {
  static absl::Status invalidate_rotation_dependent_cache(Configurator* configurator) {
    return configurator->invalidate_rotation_dependent_cache_if_needed(configurator->resolved_game_dir());
  }
};
} // namespace hm

namespace {
using namespace launch_test;
namespace turned = hm::application::amd::turned;

// The Hugin generation of the test's outputs. It holds a rotation's field itself: a reader that searched
// for the field, where it has to step over the generation by its length, would read 91 degrees.
const std::string kHugin = "fixture-hugin\npost-stitch-rotate-degrees:91\n";

std::string OutputOf(double rotation) {
  const auto name = hm::stitching::stitched_output_generation_id(kHugin, rotation, 12050, 3258);
  return name.ok() ? *name : std::string();
}

// The launcher's reading of a line for one of the test's games, as its parser writes the rotation's option:
// one group of the two settings, each the number with six decimals.
hm::program::AmdPipelineOptions LineOf(const std::string& game, const std::vector<std::string>& options) {
  hm::program::AmdPipelineOptions launch{};
  launch.game = game;
  launch.options = options;
  return launch;
}

std::string OptionGroup(const std::string& setting) {
  return std::string(turned::kRotationOptionSettings[0]) + "=" + setting + "," + turned::kRotationOptionSettings[1] +
      "=" + setting;
}

std::string TextOf(const fs::path& file) {
  std::ifstream input(file, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

// How often `statement` stands in a source's text.
int Stands(const std::string& source, const std::string& statement) {
  int count = 0;
  for (size_t at = source.find(statement); at != std::string::npos; at = source.find(statement, at + 1))
    ++count;
  return count;
}

// ---- The option ----

void TestTheOption(const Tree& tree, const char* application_source) {
  struct Row {
    const char* text;
    // The setting both tables write, or nothing where the text is no plain decimal.
    const char* setting;
    double degrees;
  };
  const Row rows[] = {
      {"4", "4.000000", 4},
      {"-1.5", "-1.500000", -1.5},
      {"0", "0.000000", 0},
      {"-0", "-0.000000", 0},
      {"0.25", "0.250000", 0.25},
      {"12.345678", "12.345678", 12.345678},
      // Six decimals: the launch's angle is the number at six decimals.
      {"2.4999999", "2.500000", 2.5},
      {"0.0000004", "0.000000", 0},
      {"360", "360.000000", 360},
      // What strtod takes and a plain decimal is not.
      {"", nullptr, 0},
      {"+4", nullptr, 0},
      {" 4", nullptr, 0},
      {"4 ", nullptr, 0},
      {".5", nullptr, 0},
      {"5.", nullptr, 0},
      {"1e1", nullptr, 0},
      {"0x10", nullptr, 0},
      {"4,5", nullptr, 0},
      {"--4", nullptr, 0},
      {"4.5.6", nullptr, 0},
      {"inf", nullptr, 0},
      {"nan", nullptr, 0},
      {"-", nullptr, 0},
      {"four", nullptr, 0},
      // 33 characters.
      {"1.0000000000000000000000000000000", nullptr, 0},
  };
  for (const Row& row : rows) {
    const auto read = turned::ReadRotationOption(row.text);
    const std::string what = std::string("the option's value `") + row.text + "`";
    Expect(read.has_value() == (row.setting != nullptr), what + (row.setting ? " is read" : " is no plain decimal"));
    if (!read || !row.setting)
      continue;
    Expect(read->setting == row.setting, what + " is written as " + row.setting + ": " + read->setting);
    // An angle of nought is nought, never the negative one.
    Expect(
        read->degrees == row.degrees && (read->degrees != 0 || !std::signbit(read->degrees)),
        what + " is the angle " + turned::Degrees(row.degrees) + ": " + turned::Degrees(read->degrees));
    // The AMD launcher's own table: its parser writes one group of the two settings, each that text.
    const auto parsed = hm::program::ParseAmdPipelineOptions(
        {"hstream-cli",
         "-g",
         "game",
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         std::string("--stitch-rotate-degrees=") + row.text});
    Expect(
        parsed.ok() && !parsed->options.empty() && parsed->options.back() == OptionGroup(read->setting),
        what + " is the group the launcher's parser writes: " +
            (parsed.ok() ? (parsed->options.empty() ? "no group" : parsed->options.back())
                         : parsed.status().ToString()));
    // And the launch's angle, resolved from that group, is the option's.
    if (parsed.ok()) {
      const auto launch = amd::ResolveProgramLaunch(LineOf("game", parsed->options));
      const auto angle = launch.ok() ? turned::AngleOf(*launch) : launch.status();
      Expect(
          angle.ok() && angle->configured == read->degrees,
          what + " resolves to its angle: " +
              (angle.ok() ? turned::Degrees(angle->configured) : angle.status().ToString()));
    }
  }
  Expect(
      std::size(turned::kRotationOptionSettings) == 2 &&
          std::string(turned::kRotationOptionSettings[0]) == "stitching.post_stitch_rotate_degrees" &&
          std::string(turned::kRotationOptionSettings[1]) == "pipeline.hmstitcher.post-stitch-rotate-degrees",
      "the option writes two settings");
  // The application's own table: the statements it reads the number and writes the two settings with, each
  // standing once in its source.
  const std::string source = TextOf(application_source);
  Expect(!source.empty(), std::string("the application's source is read: ") + application_source);
  for (const char* statement :
       {"parsed = std::strtod(value, &end);",
        "if (value == end || errno == ERANGE || !std::isfinite(parsed)) {",
        "if (!parse_finite_double(value, degrees)) {",
        "const std::string degrees = std::to_string(stitch_rotate_degrees_);",
        "{\"stitching.post_stitch_rotate_degrees\", degrees},",
        "{\"pipeline.hmstitcher.post-stitch-rotate-degrees\", degrees},"})
    Expect(Stands(source, statement) == 1, std::string("the application's statement stands once: ") + statement);
  (void)tree;
}

// ---- The angle ----

void TestTheAngle(const Tree& tree) {
  struct Row {
    const char* name;
    std::vector<std::string> options;
    double configured, given;
  };
  const std::vector<Row> rows = {
      {"no rotation named", {}, 0, 0},
      {"the canonical key", {"stitching.post_stitch_rotate_degrees=3"}, 3, 3},
      {"the option's group", {OptionGroup("4.000000")}, 4, 4},
      {"a negative angle", {OptionGroup("-2.500000")}, -2.5, -2.5},
      {"the stitcher's own key", {"pipeline.hmstitcher.post-stitch-rotate-degrees=1.25"}, 1.25, 1.25},
      {"null by an option", {"stitching.post_stitch_rotate_degrees=null"}, 0, 0},
      // The float at six significant digits.
      {"more than six digits", {"stitching.post_stitch_rotate_degrees=12.345678"}, 12.345678, 12.3457},
      {"a float's own digits", {"stitching.post_stitch_rotate_degrees=2.4999999"}, 2.4999999, 2.5},
      {"the float before the digits", {"stitching.post_stitch_rotate_degrees=2.000005"}, 2.000005, 2.00001},
  };
  for (const Row& row : rows) {
    const auto launch = amd::ResolveProgramLaunch(LineOf("game", row.options));
    const auto angle = launch.ok() ? turned::AngleOf(*launch) : launch.status();
    const std::string what = std::string("the angle of a launch with ") + row.name;
    Expect(angle.ok(), what + " resolves: " + angle.status().ToString());
    if (!angle.ok())
      continue;
    Expect(
        angle->configured == row.configured,
        what + " is " + turned::Degrees(row.configured) + ": " + turned::Degrees(angle->configured));
    Expect(
        angle->given == row.given,
        what + " is given to the stitcher as " + turned::Degrees(row.given) + ": " + turned::Degrees(angle->given));
    Expect(angle->Named() == (row.configured == row.given), what + ": whether six digits hold it");
    const auto refused = turned::AngleNotNamed(*angle);
    Expect(refused.has_value() == (row.configured != row.given), what + " is refused only where they do not");
    if (refused)
      Expect(
          refused->rfind("turning the stitched output by an angle of more than six digits: ", 0) == 0 &&
              refused->find("is " + turned::Degrees(row.configured) + " degrees") != std::string::npos &&
              refused->find("digits, " + turned::Degrees(row.given) + " for this one") != std::string::npos &&
              refused->find("set the rotation to " + turned::Degrees(row.given) + " degrees") != std::string::npos,
          what + " is refused with both angles: " + *refused);
  }
  // What the launcher's resolver refuses is the reading's error, in its words.
  for (const char* option :
       {"stitching.post_stitch_rotate_degrees=much",
        "pipeline.hmstitcher.private-properties.post-stitch-rotate-degrees=4"}) {
    const auto launch = amd::ResolveProgramLaunch(LineOf("game", {option}));
    const auto angle = launch.ok() ? turned::AngleOf(*launch) : launch.status();
    Expect(launch.ok() && !angle.ok(), std::string("the angle of a launch with ") + option + " does not resolve");
    const auto seen = launch.ok() ? turned::SeeTurn(*launch) : launch.status();
    Expect(
        !seen.ok() && (!angle.ok() && seen.status().message() == angle.status().message()),
        std::string("the turn of a launch with ") + option + " is the angle's error");
  }
  Expect(
      turned::Degrees(2.5) == "2.5" && turned::Degrees(-0.25) == "-0.25" && turned::Degrees(12.345678) == "12.345678" &&
          turned::Degrees(0) == "0" && turned::Degrees(1e-7) != turned::Degrees(0),
      "an angle prints as the shortest text that reads back");
  (void)tree;
}

// ---- The turn ----

// One game of the rule's table: what its saved settings hold, and the line.
struct Rule {
  std::string name;
  const char* own; // the game's saved rotation, as YAML
  const char* record; // the configurator's record, as YAML, or none
  std::string output; // the saved mask's output, or none
  const char* option; // the option's value at the launch, or none
  double launch; // the angle the launch resolves
  bool live; // a rotation of the game is authorized and its process runs
  turned::Turn turn;
  // A rotation was authorized by a process that is gone.
  bool abandoned = false;
  // The reading fails: the configurator ends the launch.
  bool fails = false;
  // The settings hold a pending generation with no authorization beside it, as an older writer left one.
  bool generation_alone = false;
};

const char* Name(turned::Turn turn) {
  return turn == turned::Turn::kKeeps        ? "keeps"
      : turn == turned::Turn::kDropsByRecord ? "drops by its record"
                                             : "drops by the output's name";
}

void TestTheRule(const Tree& tree) {
  using turned::Turn;
  const auto owner = hm::stitching::current_live_stitched_output_owner_process();
  Expect(owner.ok(), "the test's process has an identity an authorization can name");
  if (!owner.ok())
    return;
  const std::vector<Rule> rows = {
      // The record and the saved output are both of the launch's rotation.
      {"record-and-output-agree", "3", "3", OutputOf(3), nullptr, 3, false, Turn::kKeeps},
      // An unrotated game, which has no record, launched unrotated.
      {"unrotated-game", "~", nullptr, OutputOf(0), nullptr, 0, false, Turn::kKeeps},
      // A game that names no output yet is left to the record, which agrees.
      {"no-output-named", "3", "3", "", nullptr, 3, false, Turn::kKeeps},
      // So is a name that does not read as one.
      {"output-name-unread", "3", "3", OutputOf(5) + "damaged", nullptr, 3, false, Turn::kKeeps},
      // A rotation during Play left the mask of another output, and the record agrees with the launch.
      {"output-of-live-rotation", "3", "3", OutputOf(5), nullptr, 3, false, Turn::kDropsByName},
      // A rotated output's mask without a record, in a game whose own rotation is none, launched unrotated.
      {"output-without-record", "~", nullptr, OutputOf(3), nullptr, 0, false, Turn::kDropsByName},
      // A launch at the rotation an older record names, beside a mask of another output.
      {"output-beside-older-record", "3", "1.5", OutputOf(3), "1.500000", 1.5, false, Turn::kDropsByName},
      // An output turned by less than the record's tolerance is still another output.
      {"output-within-record-tolerance", "~", "0", OutputOf(5e-7), nullptr, 0, false, Turn::kDropsByName},
      // So is one a single step of a double from the launch's: the name's comparison has no tolerance.
      {"output-one-step-from-launch",
       "3",
       "3",
       OutputOf(std::nextafter(3.0, 4.0)),
       nullptr,
       3,
       false,
       Turn::kDropsByName},
      // The stitcher is given the launch's rotation as a float: at 2.4999999 it makes the output of 2.5.
      {"launch-given-as-float", "2.4999999", "2.4999999", OutputOf(2.5), nullptr, 2.4999999, false, Turn::kKeeps},
      // And at six digits: at 12.345678 it makes the output of 12.3457.
      {"launch-given-at-six-digits",
       "12.345678",
       "12.345678",
       OutputOf(12.3457),
       nullptr,
       12.345678,
       false,
       Turn::kKeeps},
      // At such an angle an output of any other rotation is still stale.
      {"given-as-float-other-output",
       "2.4999999",
       "2.4999999",
       OutputOf(2.4),
       nullptr,
       2.4999999,
       false,
       Turn::kDropsByName},
      // An output named by the configured rotation itself stays.
      {"output-by-configured", "12.345678", "12.345678", OutputOf(12.345678), nullptr, 12.345678, false, Turn::kKeeps},
      // A rotation in progress owns its output: it is not dropped for its rotation.
      {"live-rotation-in-progress", "3", "3", OutputOf(5), nullptr, 3, true, Turn::kKeeps},
      // One whose process is gone owns nothing.
      {"abandoned-rotation", "3", "3", OutputOf(5), nullptr, 3, false, Turn::kDropsByName, true},
      // Nor does a pending generation that names no authorization: the configurator's load settles it as
      // nobody's, and its rule then drops the output by its name.
      {"pending-generation-alone", "3", "3", OutputOf(5), nullptr, 3, false, Turn::kDropsByName, false, false, true},
      // The record's own comparison: a record of another rotation is stale beside an output that agrees.
      {"record-disagrees-output-agrees", "3", "1.5", OutputOf(3), nullptr, 3, false, Turn::kDropsByRecord},
      // And it does not look for a rotation in progress.
      {"record-disagrees-rotation-in-progress", "3", "1.5", OutputOf(5), nullptr, 3, true, Turn::kDropsByRecord},
      // The record is compared with its sign: a launch the other way round is another rotation.
      {"record-of-the-other-sign", "3", "3", OutputOf(3), "-3.000000", -3, false, Turn::kDropsByRecord},
      // Within the record's tolerance the record agrees.
      {"record-within-tolerance", "3", "3.0000005", OutputOf(3), nullptr, 3, false, Turn::kKeeps},
      {"record-beyond-tolerance", "3", "3.000002", OutputOf(3), nullptr, 3, false, Turn::kDropsByRecord},
      // Without a record a rotated launch finds the game stale, whatever its output.
      {"no-record-rotated-launch", "3", nullptr, OutputOf(3), nullptr, 3, false, Turn::kDropsByRecord},
      // A record written null is none.
      {"null-record-rotated-launch", "3", "~", OutputOf(3), nullptr, 3, false, Turn::kDropsByRecord},
      // Without a record an unrotated launch does where the game's own setting is a rotation.
      {"no-record-own-rotation", "3", nullptr, OutputOf(0), "0.000000", 0, false, Turn::kDropsByRecord},
      // And does not where the game's own setting is written and is nought.
      {"no-record-own-rotation-nought", "0", nullptr, OutputOf(0), nullptr, 0, false, Turn::kKeeps},
      // And a new game, which holds nothing, where the launch turns it.
      {"new-game-turned", "~", nullptr, "", "4.000000", 4, false, Turn::kDropsByRecord},
      {"new-game-unrotated", "~", nullptr, "", nullptr, 0, false, Turn::kKeeps},
      // The option's angle against a record that agrees and an output that does.
      {"option-at-the-saved-angle", "~", "4", OutputOf(4), "4.000000", 4, false, Turn::kKeeps},
      // A record that is no number ends the launch.
      {"record-no-number", "3", "much", OutputOf(3), nullptr, 3, false, Turn::kKeeps, false, true},
  };
  for (const Rule& row : rows) {
    const std::string game = "rule-" + row.name;
    const fs::path state = tree.games / game / "_hockeymon";
    fs::create_directories(state);
    YAML::Node saved(YAML::NodeType::Map);
    saved["stitching"]["enabled"] = true;
    saved["stitching"]["post_stitch_rotate_degrees"] = YAML::Load(row.own);
    if (row.record)
      saved["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = YAML::Load(row.record);
    if (!row.output.empty())
      saved["rink"]["stitched_output_generation"] = row.output;
    saved["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[1, 2], [3, 4], [5, 6], [7, 8]]");
    if (row.live || row.abandoned) {
      saved["rink"]["stitched_output_pending_generation"] = OutputOf(row.launch);
      saved["rink"]["stitched_output_pending_authorization_id"] = "rotation-rule";
      // A process of another boot is gone.
      saved["rink"]["stitched_output_pending_owner_process"] = row.live ? *owner : std::string("1:1:another-boot");
    }
    if (row.generation_alone)
      saved["rink"]["stitched_output_pending_generation"] = OutputOf(row.launch);
    Write(state / "config.yaml", saved);
    std::ofstream(state / "rink_mask_0.png") << "saved output mask";
    std::ofstream(state / "s.png") << "saved output still";
    const std::string what = "the rule's row " + row.name;

    // The start-up's reading, of the game as it stands, which makes nothing.
    const std::vector<std::string> options =
        row.option ? std::vector<std::string>{OptionGroup(row.option)} : std::vector<std::string>{};
    const std::string before = Listing(tree.games / game);
    const auto launch = amd::ResolveProgramLaunch(LineOf(game, options));
    Expect(launch.ok(), what + " resolves: " + launch.status().ToString());
    if (!launch.ok())
      continue;
    const auto seen = turned::SeeTurn(*launch);
    Expect(Listing(tree.games / game) == before, what + ": the reading leaves the game as it was");
    Expect(seen.ok() == !row.fails, what + (row.fails ? " does not read" : " reads: " + seen.status().ToString()));
    if (seen.ok()) {
      Expect(
          seen->angle.configured == row.launch,
          what + " is launched at " + turned::Degrees(row.launch) + ": " + turned::Degrees(seen->angle.configured));
      Expect(seen->turn == row.turn, what + " " + Name(row.turn) + ": the reading says it " + Name(seen->turn));
      Expect(seen->Drops() == (row.turn != Turn::kKeeps), what + ": whether it drops");
      Expect(
          seen->kept_for_a_rotation_in_progress == (row.live && row.turn == Turn::kKeeps),
          what + ": whether a rotation in progress keeps the output");
      const auto record = hm::get_node(saved, "stitching.generated_field_mask_post_stitch_rotate_degrees");
      Expect(seen->record.has_value() == (record && !record->IsNull()), what + ": whether it has a record");
    }

    // The configurator's own function on the same game, as a launch reaches it: the layers loaded, the
    // structural file under them, the option's two settings, the mapping.
    hm::Configurator configurator(game, tree.configs.string(), hm::Configurator::kUseConfigFileGpu);
    absl::Status status = configurator.configure();
    if (status.ok() && !configurator.underlay_config("pipeline", (tree.configs / "ds_hockey_app_config.yaml").string()))
      status = absl::InternalError("the structural file did not load");
    if (status.ok() && row.option) {
      for (const char* setting : turned::kRotationOptionSettings)
        if (status.ok())
          status = configurator.apply_config_item(setting, row.option);
    }
    if (status.ok())
      status = configurator.apply_supported_baseline_mappings();
    Expect(status.ok(), what + ": the configurator loads the game: " + status.ToString());
    if (!status.ok())
      continue;
    const auto rotation = hm::configurator_internal::effective_stitch_output_rotation(configurator.config());
    Expect(
        rotation.ok() && *rotation == row.launch,
        what + ": the configurator resolves the same angle: " +
            (rotation.ok() ? turned::Degrees(*rotation) : rotation.status().ToString()));
    // It says why it drops a mask its record did not find stale, on its standard output.
    std::ostringstream said;
    std::streambuf* const console = std::cout.rdbuf(said.rdbuf());
    bool threw = false;
    try {
      status = hm::ConfiguratorTestAccess::invalidate_rotation_dependent_cache(&configurator);
    } catch (const std::exception&) {
      threw = true;
    }
    std::cout.rdbuf(console);
    if (row.fails) {
      Expect(threw || !status.ok(), what + ": the configurator's rule fails where the reading does");
      continue;
    }
    Expect(!threw && status.ok(), what + ": the configurator's rule runs: " + status.ToString());
    const bool says = said.str().find(
                          "Dropping the saved rink mask: it is of another rotation of the stitched output than this "
                          "launch's\n") != std::string::npos;
    const bool dropped = !fs::exists(state / "rink_mask_0.png") && !fs::exists(state / "s.png");
    const bool kept = fs::exists(state / "rink_mask_0.png") && fs::exists(state / "s.png");
    Expect(dropped != kept, what + ": the configurator drops both files or neither");
    const Turn did = !dropped ? Turn::kKeeps : says ? Turn::kDropsByName : Turn::kDropsByRecord;
    Expect(did == row.turn, what + ": the configurator " + Name(did) + " where the row says it " + Name(row.turn));
    Expect(!says || dropped, what + ": the configurator says a drop only where it drops");
    if (seen.ok())
      Expect(
          seen->turn == did, what + ": the reading is the configurator's: " + Name(seen->turn) + " and " + Name(did));
    const YAML::Node after = YAML::LoadFile((state / "config.yaml").string());
    if (dropped) {
      // What a drop leaves: no output named, no corners, and the record of the launch's angle.
      Expect(
          !after["rink"]["stitched_output_generation"] && after["rink"]["scoreboard"]["perspective_polygon"].IsNull() &&
              after["stitching"]["generated_field_mask_post_stitch_rotate_degrees"].as<double>(-1000.0) == row.launch,
          what + ": the drop leaves no output, no corners and the launch's record");
    } else if (!row.output.empty()) {
      Expect(
          after["rink"]["stitched_output_generation"].as<std::string>("") == row.output &&
              after["rink"]["scoreboard"]["perspective_polygon"].IsSequence(),
          what + ": a kept output keeps its name and its corners");
    }
  }
}

// ---- A rotation left authorized ----

void TestTheAuthorization(const Tree& tree) {
  using turned::Authorization;
  const auto owner = hm::stitching::current_live_stitched_output_owner_process();
  if (!owner.ok())
    return;
  struct Row {
    const char* name;
    // The game's `rink`, as YAML.
    std::string rink;
    Authorization state;
    const char* key;
    // Where the reading fails, the words it fails with; the configurator's load fails with them too.
    const char* error;
  };
  const std::string output = "stitched_output_generation: \"" + std::string("an-output") + "\"";
  const std::string live = "stitched_output_pending_owner_process: \"" + *owner + "\"";
  const std::vector<Row> rows = {
      {"none", "{" + output + "}", Authorization::kNone, "", nullptr},
      {"a-null-rink", "~", Authorization::kNone, "", nullptr},
      {"left-by-a-process-of-another-boot",
       "{" + output +
           ", stitched_output_pending_generation: turned, stitched_output_pending_authorization_id: a1, "
           "stitched_output_pending_owner_process: \"1:1:another-boot\"}",
       Authorization::kLeft,
       "rink.stitched_output_pending_generation",
       nullptr},
      {"left-with-no-owner",
       "{" + output + ", stitched_output_pending_generation: turned, stitched_output_pending_authorization_id: a1}",
       Authorization::kLeft,
       "rink.stitched_output_pending_generation",
       nullptr},
      {"a-generation-alone",
       "{" + output + ", stitched_output_pending_generation: turned}",
       Authorization::kLeft,
       "rink.stitched_output_pending_generation",
       nullptr},
      {"left-with-retired-corners",
       "{" + output +
           ", stitched_output_pending_generation: turned, stitched_output_pending_authorization_id: a1, "
           "stitched_output_pending_completed_scoreboard_polygon: [[1, 2], [3, 4], [5, 6], [7, 8]], "
           "scoreboard: {perspective_polygon: ~}}",
       Authorization::kLeft,
       "rink.stitched_output_pending_generation",
       nullptr},
      {"live",
       "{" + output + ", stitched_output_pending_generation: turned, stitched_output_pending_authorization_id: a1, " +
           live + "}",
       Authorization::kLive,
       "rink.stitched_output_pending_generation",
       nullptr},
      {"an-authorization-alone",
       "{" + output + ", stitched_output_pending_authorization_id: a1}",
       Authorization::kNone,
       "",
       "Pending stitched-output generation must be a nonempty scalar"},
      {"a-null-generation",
       "{" + output + ", stitched_output_pending_generation: ~, stitched_output_pending_authorization_id: a1}",
       Authorization::kNone,
       "",
       "Pending stitched-output generation must be a nonempty scalar"},
      {"an-empty-generation",
       "{" + output + ", stitched_output_pending_generation: \"\", stitched_output_pending_authorization_id: a1}",
       Authorization::kNone,
       "",
       "Pending stitched-output generation must be a nonempty scalar"},
      {"an-authorization-that-is-a-map",
       "{" + output + ", stitched_output_pending_generation: turned, stitched_output_pending_authorization_id: {a: 1}}",
       Authorization::kNone,
       "",
       "Pending stitched-output authorization ID must be a nonempty scalar"},
      {"an-owner-that-does-not-read",
       "{" + output +
           ", stitched_output_pending_generation: turned, stitched_output_pending_authorization_id: a1, "
           "stitched_output_pending_owner_process: {a: 1}}",
       Authorization::kNone,
       "",
       "Pending stitched-output owner process must be a nonempty scalar"},
  };
  for (const Row& row : rows) {
    const std::string game = std::string("authorization-") + row.name;
    const fs::path state = tree.games / game / "_hockeymon";
    fs::create_directories(state);
    YAML::Node saved(YAML::NodeType::Map);
    saved["stitching"]["enabled"] = true;
    saved["rink"] = YAML::Load(row.rink);
    Write(state / "config.yaml", saved);
    const std::string what = std::string("the authorization's row ") + row.name;
    const std::string before = Listing(tree.games / game);
    const auto launch = amd::ResolveProgramLaunch(LineOf(game, {}));
    Expect(launch.ok(), what + " resolves: " + launch.status().ToString());
    if (!launch.ok())
      continue;
    const auto seen = turned::SeeAuthorization(*launch);
    Expect(Listing(tree.games / game) == before, what + ": the reading leaves the game as it was");
    if (row.error) {
      Expect(
          !seen.ok() && seen.status().message() == row.error,
          what + " fails with the library's words: " + seen.status().ToString());
    } else {
      Expect(seen.ok(), what + " reads: " + seen.status().ToString());
      if (seen.ok()) {
        Expect(seen->state == row.state && seen->key == row.key, what + ": its state and its key");
        // Refused only for an authorization whose process runs, on a launch that turns or solves.
        const auto turning = turned::RotationInProgress(*launch, *seen, true);
        Expect(
            turning.has_value() == (row.state == Authorization::kLive) &&
                !turned::RotationInProgress(*launch, *seen, false),
            what + ": refused where its process runs and the launch turns or solves");
        if (turning)
          Expect(
              turning->rfind(
                  "a rotation of the stitched output that is in progress: the saved settings of " + game +
                      " hold rink.stitched_output_pending_generation",
                  0) == 0,
              what + ": the refusal's words: " + *turning);
      }
    }
    // The configurator's own load of the same game: it settles an authorization nobody holds, leaves one
    // whose process runs, and fails where the reading does, with the same words.
    hm::Configurator configurator(game, tree.configs.string(), hm::Configurator::kUseConfigFileGpu);
    std::ostringstream said;
    std::streambuf* const console = std::cerr.rdbuf(said.rdbuf());
    const absl::Status status = configurator.configure();
    std::cerr.rdbuf(console);
    if (row.error) {
      Expect(
          !status.ok() && status.message() == row.error,
          what + ": the configurator's load fails with the same words: " + status.ToString());
      continue;
    }
    Expect(status.ok(), what + ": the configurator loads the game: " + status.ToString());
    const YAML::Node after = YAML::LoadFile((state / "config.yaml").string());
    const bool held = after["rink"].IsMap() &&
        (after["rink"]["stitched_output_pending_generation"].IsDefined() ||
         after["rink"]["stitched_output_pending_authorization_id"].IsDefined());
    Expect(
        held == (row.state == Authorization::kLive),
        what + ": the configurator's load leaves the authorization only where its process runs");
  }
  // A `rink` that is neither a map nor null does not read.
  {
    const fs::path state = tree.games / "authorization-a-rink-of-text" / "_hockeymon";
    fs::create_directories(state);
    Write(state / "config.yaml", YAML::Load("{stitching: {enabled: true}, rink: text}"));
    const auto launch = amd::ResolveProgramLaunch(LineOf("authorization-a-rink-of-text", {}));
    const auto seen = launch.ok() ? turned::SeeAuthorization(*launch) : launch.status();
    Expect(
        launch.ok() && !seen.ok() && seen.status().message() == "Rink config must be a map",
        "a `rink` that is text does not read: " + seen.status().ToString());
  }
}

// ---- A replay, and the board's corners ----

// ---- An option's text that is no number ----

// `null` and `~` by an option at either of the rotation's two keys: a rotation that is cleared to the
// launcher's resolver, and a text that is no number to the configurator, which keeps an option's value as
// text. The start-up's reading says what the configurator's own reading of the same option says.
void TestAnOptionThatIsNoNumber(const Tree& tree) {
  const std::string game = "option-no-number";
  const fs::path state = tree.games / game / "_hockeymon";
  fs::create_directories(state);
  YAML::Node saved(YAML::NodeType::Map);
  saved["stitching"]["enabled"] = true;
  saved["stitching"]["post_stitch_rotate_degrees"] = 3;
  saved["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 3;
  saved["rink"]["stitched_output_generation"] = OutputOf(3);
  Write(state / "config.yaml", saved);
  for (const char* key : turned::kRotationOptionSettings) {
    for (const char* text : {"null", "~", "0", "2.5"}) {
      const bool number = std::string(text) == "0" || std::string(text) == "2.5";
      const std::string option = std::string(key) + "=" + text;
      const std::string what = "the option " + option;
      const auto launch = amd::ResolveProgramLaunch(LineOf(game, {option}));
      Expect(launch.ok(), what + " resolves: " + launch.status().ToString());
      if (!launch.ok())
        continue;
      // The launcher's resolver takes the two words for a rotation that is cleared, and reads a number.
      Expect(turned::AngleOf(*launch).ok(), what + ": the launcher's resolver reads the launch's angle");
      const auto unread = turned::RotationOptionIsNoNumber(*launch);
      Expect(unread.has_value() == !number, what + ": whether the application's reader takes the text for a number");
      const std::string invalid = "Invalid " + std::string(key) + ": ";
      if (unread)
        Expect(
            unread->rfind(invalid, 0) == 0 && unread->find("bad conversion") != std::string::npos,
            what + " is refused in the reader's words: " + *unread);
      // The configurator's own reading of the same option, as the application gives it a line's option: its
      // mapping, then the angle it resolves.
      hm::Configurator configurator(game, tree.configs.string(), hm::Configurator::kUseConfigFileGpu);
      absl::Status status = configurator.configure();
      if (status.ok() &&
          !configurator.underlay_config("pipeline", (tree.configs / "ds_hockey_app_config.yaml").string()))
        status = absl::InternalError("the structural file did not load");
      Expect(status.ok(), what + ": the configurator loads the game: " + status.ToString());
      if (!status.ok())
        continue;
      status = configurator.apply_config_item(key, text);
      if (status.ok())
        status = configurator.apply_supported_baseline_mappings();
      std::string says = status.ok() ? std::string() : std::string(status.message());
      if (status.ok()) {
        const auto rotation = hm::configurator_internal::effective_stitch_output_rotation(configurator.config());
        if (!rotation.ok())
          says = std::string(rotation.status().message());
      }
      Expect(says.empty() == number, what + ": the configurator reads a number, or ends the launch: " + says);
      if (!number)
        Expect(
            unread && says == *unread,
            what + ": the configurator ends the launch in the words the start-up refuses it with: " + says +
                " against " + (unread ? *unread : std::string("nothing")));
    }
  }
  // Both keys on one line. The application's mapping leaves the canonical key as it is where an option names
  // the stitcher's own, and its reader converts the stitcher's alone: a number there plays whatever the
  // canonical key's text is, and a text that is no number there ends the launch by the stitcher's key.
  struct Both {
    const char* canonical;
    const char* stitcher;
    // The key the configurator ends the launch for; nothing where it reads a number.
    const char* refused;
  };
  const char* canonical = turned::kRotationOptionSettings[0];
  const char* stitcher = turned::kRotationOptionSettings[1];
  for (const Both& row : {Both{"null", "2.5", nullptr}, Both{"2.5", "null", stitcher}, Both{"~", "null", stitcher}}) {
    const std::string what =
        std::string("the options ") + canonical + "=" + row.canonical + " and " + stitcher + "=" + row.stitcher;
    const auto launch = amd::ResolveProgramLaunch(
        LineOf(game, {std::string(canonical) + "=" + row.canonical, std::string(stitcher) + "=" + row.stitcher}));
    Expect(launch.ok(), what + " resolve: " + launch.status().ToString());
    if (!launch.ok())
      continue;
    Expect(turned::AngleOf(*launch).ok(), what + ": the launcher's resolver reads the launch's angle");
    const auto unread = turned::RotationOptionIsNoNumber(*launch);
    const std::string invalid = row.refused ? "Invalid " + std::string(row.refused) + ": " : std::string();
    Expect(
        unread.has_value() == (row.refused != nullptr) && (!unread || unread->rfind(invalid, 0) == 0),
        what + ": the key the application converts decides: " + (unread ? *unread : std::string("a number")));
    hm::Configurator configurator(game, tree.configs.string(), hm::Configurator::kUseConfigFileGpu);
    absl::Status status = configurator.configure();
    if (status.ok() && !configurator.underlay_config("pipeline", (tree.configs / "ds_hockey_app_config.yaml").string()))
      status = absl::InternalError("the structural file did not load");
    Expect(status.ok(), what + ": the configurator loads the game: " + status.ToString());
    if (!status.ok())
      continue;
    status = configurator.apply_config_options({{canonical, row.canonical}, {stitcher, row.stitcher}});
    if (status.ok())
      status = configurator.apply_supported_baseline_mappings();
    std::string says = status.ok() ? std::string() : std::string(status.message());
    if (status.ok()) {
      const auto rotation = hm::configurator_internal::effective_stitch_output_rotation(configurator.config());
      if (!rotation.ok())
        says = std::string(rotation.status().message());
      else
        Expect(*rotation == 2.5, what + ": the configurator reads the stitcher's own number");
    }
    Expect(
        says.empty() == (row.refused == nullptr) && (says.empty() || (unread && says == *unread)),
        what + ": the configurator reads a number, or ends the launch in the same words: " + says);
  }
  // A launch whose options name neither key has nothing for this reading, whatever the game's settings hold.
  const auto plain = amd::ResolveProgramLaunch(LineOf(game, {}));
  Expect(
      plain.ok() && !turned::RotationOptionIsNoNumber(*plain),
      "a launch whose options name no rotation has no text to refuse");
}

void TestWhatATurnMeets(const Tree& tree) {
  using turned::Turn;
  // A game whose saved output is of 3 degrees, with a record that agrees.
  const std::string game = "meets";
  const fs::path state = tree.games / game / "_hockeymon";
  fs::create_directories(state);
  YAML::Node saved = YAML::Clone(tree.saved);
  saved["stitching"]["post_stitch_rotate_degrees"] = 3;
  saved["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 3;
  saved["rink"]["stitched_output_generation"] = OutputOf(3);
  Write(state / "config.yaml", saved);
  const std::string before = Listing(tree.games / game);
  const std::string turns = OptionGroup("5.000000"), stays = OptionGroup("3.000000");
  const std::string hidden = "pipeline.hmplaycropper.show-scoreboard=0";
  const auto resolved = [&](std::vector<std::string> options) {
    const auto launch = amd::ResolveProgramLaunch(LineOf(game, options));
    if (!launch.ok()) {
      std::cout << "FAILED: the test's game resolves: " << launch.status().ToString() << std::endl;
      std::exit(1);
    }
    return *launch;
  };
  struct Row {
    const char* name;
    std::vector<std::string> options;
    bool drops;
    // What the launch is refused for: a replay's mode, or nothing; and whether its board needs corners.
    const char* replays;
    bool board;
  };
  const std::vector<Row> rows = {
      {"a launch at the saved angle", {stays}, false, nullptr, true},
      {"a turn with the board hidden", {turns, hidden}, true, nullptr, false},
      {"a turn with the board drawn", {turns}, true, nullptr, true},
      {"a turn before a replay of tracks", {turns, hidden, "telemetry.reuse.mode=tracks"}, true, "tracks", false},
      {"a turn before a replay of detections",
       {turns, hidden, "telemetry.reuse.mode=detections"},
       true,
       "detections",
       false},
      {"a replay at the saved angle", {stays, hidden, "telemetry.reuse.mode=tracks"}, false, nullptr, false},
      // The board's own camera brings its picture: no corners of the stitched output are asked for.
      {"a turn with the board's own camera", {turns, "rink.scoreboard.camera.enabled=true"}, true, nullptr, false},
  };
  for (const Row& row : rows) {
    const auto launch = resolved(row.options);
    const std::string what = std::string("of ") + row.name;
    const auto seen = turned::SeeTurn(launch);
    Expect(seen.ok() && seen->Drops() == row.drops, what + ": whether the launch drops the saved output");
    if (!seen.ok())
      continue;
    const auto replay = turned::TurnBeforeAReplay(launch, *seen);
    Expect(
        replay.ok() && replay->has_value() == (row.replays != nullptr),
        what + ": whether a replay refuses it: " + (replay.ok() ? Text(*replay) : replay.status().ToString()));
    if (replay.ok() && *replay && row.replays)
      Expect(
          (*replay)->rfind(
              "turning the stitched output before a recording's replay: the launch's rotation is 5 "
              "degrees, the saved output of meets would be dropped for it, and a recording's " +
                  std::string(row.replays) + " are of the output the recording was made on",
              0) == 0,
          what + ": the refusal's words: " + **replay);
    const auto board = turned::BoardNeedsCorners(launch);
    Expect(
        board.ok() && *board == row.board,
        what + ": whether its board needs corners: " + (board.ok() ? "" : board.status().ToString()));
    const auto corners = turned::TurnRetiresCornersInUse(launch, *seen);
    Expect(
        corners.ok() && corners->has_value() == (row.drops && row.board),
        what + ": whether the corners refuse it: " + (corners.ok() ? Text(*corners) : corners.status().ToString()));
    if (corners.ok() && *corners)
      Expect(
          (*corners)->rfind(
              "selecting the scoreboard's corners behind a turn: the launch's rotation is 5 degrees, "
              "the scoreboard corners of meets would be retired with the saved output",
              0) == 0,
          what + ": the refusal's words: " + **corners);
  }
  Expect(Listing(tree.games / game) == before, "the readings left the game as it was");
  // Corners the game has saved do not answer the question: a turn retires them. Under the canonical key
  // and under the cropper's own, in either spelling and in either of its maps.
  for (const char* corners :
       {"{rink: {scoreboard: {perspective_polygon: [[1, 2], [3, 4], [5, 6], [7, 8]]}}}",
        "{pipeline: {hmplaycropper: {scoreboard-perspective-polygon: \"1,2,3,4,5,6,7,8\"}}}",
        "{pipeline: {hmplaycropper: {scoreboard_perspective_polygon: \"1,2,3,4,5,6,7,8\"}}}",
        "{pipeline: {hmplaycropper: {properties: {scoreboard-perspective-polygon: \"1,2,3,4,5,6,7,8\"}}}}",
        "{pipeline: {hmplaycropper: {private-properties: {scoreboard_perspective_polygon: \"1,2,3,4,5,6,7,8\"}}}}"}) {
    YAML::Node cornered = YAML::Clone(saved);
    const YAML::Node more = YAML::Load(corners);
    if (more["rink"])
      cornered["rink"]["scoreboard"]["perspective_polygon"] = more["rink"]["scoreboard"]["perspective_polygon"];
    else
      cornered["pipeline"] = more["pipeline"];
    Write(state / "config.yaml", cornered);
    const std::string written = Listing(tree.games / game);
    const auto launch = resolved({turns});
    const std::string document = YAML::Dump(launch.configuration.values);
    const auto board = turned::BoardNeedsCorners(launch);
    Expect(Listing(tree.games / game) == written, std::string("the question leaves the game as it was: ") + corners);
    Expect(board.ok() && *board, std::string("a board with saved corners needs them again behind a turn: ") + corners);
    // The launch's own document is as it was, to the byte: the question is asked of a copy of its own.
    Expect(
        YAML::Dump(launch.configuration.values) == document,
        std::string("the launch's own settings are as they were: ") + corners);
    const auto turn = turned::SeeTurn(launch);
    const auto refused = turn.ok() ? turned::TurnRetiresCornersInUse(launch, *turn) : turn.status();
    Expect(
        refused.ok() && *refused && YAML::Dump(launch.configuration.values) == document,
        std::string("and behind the refusal that asks it: ") + corners);
  }
  Write(state / "config.yaml", saved);
  // A replay's selection that does not read is the reading's error, in the reader's words.
  {
    const auto launch = resolved({turns, hidden, "telemetry.reuse.mode=sometimes"});
    const auto seen = turned::SeeTurn(launch);
    const auto replay = seen.ok() ? turned::TurnBeforeAReplay(launch, *seen) : seen.status();
    Expect(
        seen.ok() && !replay.ok() &&
            replay.status().message().find("unknown reuse mode: sometimes") != std::string_view::npos,
        "a replay's selection that does not read: " + replay.status().ToString());
  }
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 7) {
    std::cout << "expected the baseline, the application's file, the camera's, an inference file, and the sources of "
                 "the application and the configurator"
              << std::endl;
    return 2;
  }
  const Tree tree = MakeTree("amd-turned-launch", argv + 1);
  TestTheOption(tree, argv[5]);
  TestTheAngle(tree);
  TestTheRule(tree);
  TestTheAuthorization(tree);
  TestAnOptionThatIsNoNumber(tree);
  TestWhatATurnMeets(tree);
  // The rule the reading is written from stands in the configurator's source, statement for statement.
  const std::string configurator = TextOf(argv[6]);
  Expect(!configurator.empty(), std::string("the configurator's source is read: ") + argv[6]);
  for (const char* statement :
       {"constexpr double kRotationEpsilon = 1e-6;",
        "bool should_invalidate = std::abs(desired_rotation) > kRotationEpsilon;",
        "should_invalidate = std::abs(desired_rotation - generated_rotation) > kRotationEpsilon;",
        "} else if (std::abs(desired_rotation) <= kRotationEpsilon) {",
        "should_invalidate = previous_rotation.has_value() && std::abs(*previous_rotation) > kRotationEpsilon;",
        "if (saved_rotation.has_value() && *saved_rotation != desired_rotation &&",
        "*saved_rotation != hm::gst::HmStitcherRotationGiven(desired_rotation)) {",
        "should_invalidate = !live_rotation;",
        "const auto rotation = stitching::stitched_output_generation_rotation(name, name.substr(start, length));"})
    Expect(Stands(configurator, statement) == 1, std::string("the configurator's statement stands once: ") + statement);
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
