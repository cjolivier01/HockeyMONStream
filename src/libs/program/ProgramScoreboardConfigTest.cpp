#include "hstream/src/libs/program/ProgramScoreboardConfig.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/common/ConfigPath.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace
int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected baseline and application YAML");
    const auto baseline = YAML::LoadFile(argv[1]), native = YAML::LoadFile(argv[2]);
    const auto game = YAML::Load(
        "rink: {stitched_output_generation: saved, scoreboard: {perspective_polygon: [[100, 100], [300, 100], [300, 200], [100, 200]]}}");
    const auto resolve = [&](const std::vector<std::string>& options,
                             const YAML::Node& selected = YAML::Node(YAML::NodeType::Map)) {
      const auto config =
          hm::config::ResolveProgramConfiguration(baseline, YAML::Node(YAML::NodeType::Map), selected, native, options);
      Check(config.ok(), config.status().ToString());
      return hm::program::ResolveProgramScoreboardConfig(*config, 3840, 2160);
    };
    auto result = resolve({}, game);
    Check(result.ok() && result->has_value(), result.status().ToString());
    Check(
        (*result)->requested_width == 384 && (*result)->requested_height == 432 &&
            (*result)->position == hm::scoreboard::Position::kUpperLeft,
        "Baseline dimensions/placement changed");
    // The texts the sizes came from, for a consumer that resolves them itself,
    // and the scale as the number it parsed to.
    Check(
        (*result)->projected_width == "%10" && (*result)->projected_height == "%20" && (*result)->scale == 1.0,
        "Configured scoreboard size texts or scale changed");
    auto plan = hm::program::PrepareProgramScoreboard(**result, "saved", 1000, 1000, 3840, 2160);
    Check(
        plan.ok() && plan->width == 384 && plan->height == 192 && plan->left == 0, "Native aspect adjustment changed");
    // A real board spanning every output pixel must still leave room in
    // Both mode. Its fitted homography must sample the same four source points.
    auto full = **result;
    full.polygon = {{{0, 0}, {639, 0}, {639, 319}, {0, 319}}};
    full.requested_width = 640;
    full.requested_height = 320;
    full.graphic_teams = hm::scoreboard::Teams{{"International Ice Hockey", 0x110033}, {"Jets", 0x99ff88}};
    auto combined = hm::program::PrepareProgramScoreboard(full, "saved", 640, 320, 640, 320);
    Check(combined.ok() && combined->width < 640 && combined->height < 320, "Both must shrink a full-frame real board");
    const auto& h = combined->inverse;
    const float x = combined->width - 1, y = combined->height - 1;
    const float d = h[6] * x + h[7] * y + h[8];
    Check(
        std::abs((h[0] * x + h[1] * y + h[2]) / d - 639) < 0.01 &&
            std::abs((h[3] * x + h[4] * y + h[5]) / d - 319) < 0.01,
        "Fitting Both cropped the original instead of scaling it");
    for (const bool horizontal : {false, true}) {
      for (const bool vertical : {false, true}) {
        const auto selected = resolve(
            {std::string("rink.scoreboard.flip_horizontal=") + (horizontal ? "true" : "false"),
             std::string("rink.scoreboard.flip_vertical=") + (vertical ? "true" : "false")},
            game);
        Check(selected.ok() && selected->has_value(), "Flip options rejected");
        const auto oriented = hm::program::PrepareProgramScoreboard(**selected, "saved", 1000, 1000, 3840, 2160);
        Check(
            oriented.ok() && oriented->width == plan->width && oriented->height == plan->height &&
                oriented->left == plan->left && oriented->top == plan->top,
            "Flip moved scoreboard");
        for (size_t i = 0; i < 4; ++i) {
          const double x = ((i == 1 || i == 2) != horizontal) ? oriented->width - 1 : 0;
          const double y = ((i >= 2) != vertical) ? oriented->height - 1 : 0;
          const auto* h = oriented->inverse;
          const double denominator = h[6] * x + h[7] * y + h[8];
          Check(
              std::abs((h[0] * x + h[1] * y + h[2]) / denominator - (*result)->polygon[i][0]) < .001 &&
                  std::abs((h[3] * x + h[4] * y + h[5]) / denominator - (*result)->polygon[i][1]) < .001,
              "Projected rectangle corner changed");
        }
      }
    }
    for (const double scale : {0.5, 1.0, 2.0}) {
      const auto scaled = resolve({"rink.scoreboard.scoreboard_scale=" + std::to_string(scale)}, game);
      Check(scaled.ok() && scaled->has_value(), "Scale rejected");
      const auto mapped = hm::program::PrepareProgramScoreboard(**scaled, "saved", 1000, 1000, 3840, 2160);
      Check(
          mapped.ok() && mapped->width == 384 * scale && mapped->height == 192 * scale,
          "Scale did not change the final mapping rectangle");
      const auto* h = mapped->inverse;
      const double x = mapped->width - 1, y = mapped->height - 1;
      const double d = h[6] * x + h[7] * y + h[8];
      Check(
          std::abs((h[0] * x + h[1] * y + h[2]) / d - 300) < .001 &&
              std::abs((h[3] * x + h[4] * y + h[5]) / d - 200) < .001,
          "Scale changed original source coordinates");
    }
    for (const char* alias : hm::scoreboard::kScalePaths) {
      auto selected = YAML::Clone(game);
      hm::set_node_value(selected, alias, "1.7");
      for (const bool draft : {false, true}) {
        const auto scaled = resolve(
            draft ? std::vector<std::string>{"rink.scoreboard.scoreboard_scale=0.75"} : std::vector<std::string>{},
            selected);
        Check(
            scaled.ok() && scaled->has_value() && (*scaled)->requested_width == (draft ? 288 : 652),
            "Scale alias or draft override precedence differs between backends");
      }
      YAML::Node reset_baseline(YAML::NodeType::Map);
      // A later layer's explicit null resets a saved native alias to baseline.
      reset_baseline["rink"]["scoreboard"]["scoreboard_scale"] = YAML::Node(YAML::NodeType::Null);
      const auto reset_config = hm::config::ResolveProgramConfiguration(baseline, selected, reset_baseline, native, {});
      Check(reset_config.ok(), "Scale reset configuration rejected");
      const auto reset = hm::program::ResolveProgramScoreboardConfig(*reset_config, 3840, 2160);
      Check(
          reset.ok() && reset->has_value() && (*reset)->requested_width == 384,
          "Scale null reset differs between backends");
    }
    Check(
        !hm::program::PrepareProgramScoreboard(**result, "other", 1000, 1000, 3840, 2160).ok(),
        "Stale output generation accepted");
    Check(
        !hm::program::PrepareProgramScoreboard(**result, "saved", 200, 200, 3840, 2160).ok(),
        "Polygon outside panorama accepted");
    result = resolve({"pipeline.hmplaycropper.properties.scoreboard-position=upper-right"}, game);
    Check(result.ok() && result->has_value(), "Native placement rejected");
    plan = hm::program::PrepareProgramScoreboard(**result, "saved", 1000, 1000, 3840, 2160);
    Check(plan.ok() && plan->left == 3840 - plan->width, "Right placement changed");
    result = resolve(
        {"rink.scoreboard.position=upper-left,pipeline.hmplaycropper.private-properties.scoreboard-position=upper-center"},
        game);
    Check(
        result.ok() && result->has_value() && (*result)->position == hm::scoreboard::Position::kUpperCenter,
        "Native placement lost same-layer precedence");
    for (const auto* selection :
         {"pipeline.hmplaycropper.show-scoreboard=0", "pipeline.hmplaycropper.private-properties.show-scoreboard=0"}) {
      result = resolve({selection});
      Check(result.ok() && !result->has_value(), "Disabled scoreboard required polygon/resources");
    }
    auto disabled = YAML::Clone(game);
    disabled["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[0,0],[0,0],[0,0],[0,0]]");
    result = resolve({}, disabled);
    Check(result.ok() && !result->has_value(), "Disabled sentinel ignored");
    Check(!resolve({}).ok(), "Missing polygon accepted");
    // The shared cropper has the selector, so a launch for it resolves with
    // the placement whatever the state of the corners, and says which it is.
    {
      using hm::program::ScoreboardCorners;
      const auto cropper = [&](const YAML::Node& selected, const std::vector<std::string>& options = {}) {
        const auto config = hm::config::ResolveProgramConfiguration(
            baseline, YAML::Node(YAML::NodeType::Map), selected, native, options);
        Check(config.ok(), config.status().ToString());
        return hm::program::ResolveProgramScoreboardConfig(
            *config, 3840, 2160, hm::program::ScoreboardSizes::kSharedCropper);
      };
      const auto unselected = [&](const YAML::Node& selected, const std::vector<std::string>& options = {}) {
        const auto config = hm::config::ResolveProgramConfiguration(
            baseline, YAML::Node(YAML::NodeType::Map), selected, native, options);
        Check(config.ok(), config.status().ToString());
        const auto answer = hm::program::ProgramScoreboardUnselected(*config);
        Check(answer.ok(), answer.status().ToString());
        return *answer;
      };
      const YAML::Node fresh(YAML::NodeType::Map);
      auto chosen = cropper(game);
      Check(
          chosen.ok() && chosen->has_value() && (*chosen)->corners == ScoreboardCorners::kSaved &&
              (*chosen)->generation == "saved" && (*chosen)->polygon[1][0] == 300,
          "Saved corners changed for the shared cropper");
      chosen = cropper(fresh, {"rink.scoreboard.position=upper-right"});
      Check(
          chosen.ok() && chosen->has_value() && (*chosen)->corners == ScoreboardCorners::kUnselected &&
              (*chosen)->generation.empty() && (*chosen)->requested_width == 384 &&
              (*chosen)->requested_height == 432 && (*chosen)->projected_width == "%10" &&
              (*chosen)->position == hm::scoreboard::Position::kUpperRight,
          "A scoreboard without saved corners did not resolve for the shared cropper with its placement");
      for (const auto& row : (*chosen)->polygon)
        Check(row[0] == 0 && row[1] == 0, "Unselected corners are not zeros");
      Check(
          !hm::program::PrepareProgramScoreboard(**chosen, "saved", 1000, 1000, 3840, 2160).ok() &&
              !hm::program::PrepareProgramScoreboard(**chosen, "", 1000, 1000, 3840, 2160).ok(),
          "Corners nobody chose were given to the default renderer");
      chosen = cropper(disabled);
      Check(
          chosen.ok() && chosen->has_value() && (*chosen)->corners == ScoreboardCorners::kSwitchedOff &&
              (*chosen)->generation.empty() && (*chosen)->requested_width == 384,
          "The disabled sentinel lost its placement for the shared cropper");
      Check(
          !hm::program::PrepareProgramScoreboard(**chosen, "saved", 1000, 1000, 3840, 2160).ok(),
          "Switched-off corners were given to the default renderer");
      chosen = cropper(fresh, {"pipeline.hmplaycropper.show-scoreboard=0"});
      Check(chosen.ok() && !chosen->has_value(), "The switch did not turn the shared cropper's overlay off");
      Check(!cropper(fresh, {"rink.scoreboard.scoreboard_scale=0"}).ok(), "An unselected overlay took a bad scale");
      // Which launch needs the selector: the overlay on, no scoreboard camera,
      // and a polygon in no layer, canonical or native.
      Check(unselected(fresh), "A launch without corners does not need the selector");
      Check(
          !unselected(game) && !unselected(disabled), "A launch with saved or switched-off corners needs the selector");
      Check(
          !unselected(fresh, {"pipeline.hmplaycropper.show-scoreboard=0"}) &&
              !unselected(fresh, {"pipeline.hmplaycropper.private-properties.show-scoreboard=0"}),
          "A launch whose overlay is off needs the selector");
      // The launch has to draw the board itself or read it with a layout. A
      // game without corners is tried with every display, with a layout and
      // without, the overlay's switch on and off. Hide scoreboard without a
      // layout does neither and needs no selector: the default renderer plays
      // it without a scoreboard. The answer is yes exactly where the shared
      // cropper is left to ask for the corners.
      const auto layout = std::filesystem::absolute(
          std::filesystem::path(argv[1]).parent_path() / "scoreboard-layouts/city-national.json");
      Check(std::filesystem::is_regular_file(layout), "The bundled scoreboard layout is missing");
      for (const std::string display : {"real", "generated", "both", "none"})
        for (const bool read : {false, true})
          for (const bool visible : {false, true}) {
            YAML::Node selected(YAML::NodeType::Map);
            selected["rink"]["scoreboard"]["display"] = display;
            selected["rink"]["scoreboard"]["readings"]["layout"] =
                read ? YAML::Node(layout.string()) : YAML::Node(YAML::NodeType::Null);
            const auto config = hm::config::ResolveProgramConfiguration(
                baseline,
                YAML::Node(YAML::NodeType::Map),
                selected,
                native,
                {std::string("pipeline.hmplaycropper.show-scoreboard=") + (visible ? "1" : "0")});
            Check(config.ok(), config.status().ToString());
            const auto what =
                display + (read ? " with" : " without") + " a layout, the overlay " + (visible ? "on" : "off");
            const auto answer = hm::program::ProgramScoreboardUnselected(*config);
            Check(answer.ok(), answer.status().ToString());
            // The generated graphic has nothing to show without a layout. Such
            // settings do not resolve, no runner plays them and none is chosen
            // for them.
            const auto readings = hm::scoreboard::ResolveReadingSettings(config->values);
            Check(
                readings.ok() == (read || display == "real" || display == "none"),
                "The reading settings resolved otherwise than they should: " + what);
            if (!readings.ok()) {
              Check(!*answer, "Reading settings that do not resolve need the selector: " + what);
              continue;
            }
            const bool drawn = visible && (display == "real" || display == "both");
            Check(*answer == (drawn || read), "Wrong answer about the selector: " + what);
            const auto asked = hm::program::ResolveProgramScoreboardConfig(
                *config, 3840, 2160, hm::program::ScoreboardSizes::kSharedCropper, &*readings);
            Check(asked.ok(), asked.status().ToString());
            Check(
                *answer == (asked->has_value() && (*asked)->corners == ScoreboardCorners::kUnselected),
                "The selector's runner and the cropper that asks disagree: " + what);
            Check(
                !asked->has_value() || (*asked)->show_real == drawn,
                "The board itself is drawn otherwise than the display and the switch say: " + what);
            // The default renderer has nobody to ask: it refuses those
            // launches for their corners, and plays the others without a
            // scoreboard.
            const auto renderer = hm::program::ResolveProgramScoreboardConfig(
                *config, 3840, 2160, hm::program::ScoreboardSizes::kAmdRenderer, &*readings);
            Check(
                *answer ? absl::IsFailedPrecondition(renderer.status()) : renderer.ok() && !renderer->has_value(),
                "The default renderer does not play exactly the launches that need no selector: " + what);
          }
      auto native_polygon = YAML::Clone(fresh);
      native_polygon["pipeline"]["hmplaycropper"]["private-properties"]["scoreboard_perspective_polygon"] =
          "100,100,300,100,300,200,100,200";
      Check(!unselected(native_polygon), "Corners saved under a native name were not seen");
      // A later layer's null takes saved corners away again.
      {
        YAML::Node cleared_corners(YAML::NodeType::Map);
        cleared_corners["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
        const auto config = hm::config::ResolveProgramConfiguration(baseline, game, cleared_corners, native, {});
        Check(config.ok(), config.status().ToString());
        const auto answer = hm::program::ProgramScoreboardUnselected(*config);
        Check(answer.ok() && *answer, "Corners a later layer cleared still count as saved");
      }
      auto with_camera = YAML::Clone(fresh);
      with_camera["rink"]["scoreboard"]["camera"]["enabled"] = true;
      Check(!unselected(with_camera), "A scoreboard camera needs the selector");
      Check(!cropper(with_camera).ok(), "A scoreboard camera without its crop resolved");
    }
    for (const auto* setting :
         {"rink.scoreboard.scoreboard_scale=0",
          "rink.scoreboard.projected_width=%1000",
          "rink.scoreboard.projected_height=1e300",
          "rink.scoreboard.position=middle",
          "rink.scoreboard.resize_filter=nearest",
          "rink.scoreboard.sharpen_amount=1"})
      Check(!resolve({setting}, game).ok(), std::string("Unsupported scoreboard setting accepted: ") + setting);
    auto legacy = YAML::Clone(game);
    legacy["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"] = "100,100,300,100,300,200,100,200";
    result = resolve({}, legacy);
    Check(result.ok() && result->has_value(), "Native polygon rejected");
    legacy["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"] = "100,100,300,100,300,200,100,200,";
    Check(!resolve({}, legacy).ok(), "Trailing native polygon separator accepted");
    auto cleared = YAML::Clone(game);
    cleared["rink"]["scoreboard"]["position"] = YAML::Node(YAML::NodeType::Null);
    cleared["rink"]["scoreboard"]["projected_width"] = YAML::Node(YAML::NodeType::Null);
    result = resolve({}, cleared);
    Check(
        result.ok() && result->has_value() && (*result)->requested_width == 384 &&
            (*result)->position == hm::scoreboard::Position::kUpperLeft,
        "Null scalar settings did not restore baseline values");
    result = resolve({"pipeline.hmplaycropper.private-properties.scoreboard_projected_width=300"}, game);
    Check(result.ok() && result->has_value() && (*result)->requested_width == 300, "Native underscore alias ignored");
    auto bad = YAML::Clone(game);
    bad["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[100,100],[300,200],[300,100],[100,200]]");
    result = resolve({}, bad);
    Check(
        result.ok() && result->has_value() &&
            !hm::program::PrepareProgramScoreboard(**result, "saved", 1000, 1000, 3840, 2160).ok(),
        "Self-intersecting polygon accepted");
    auto independent = YAML::Clone(game);
    independent["rink"].remove("stitched_output_generation");
    independent["rink"]["scoreboard"]["camera"]["enabled"] = true;
    independent["rink"]["scoreboard"]["camera"]["source_dimensions"] = YAML::Load("[384,192]");
    independent["rink"]["scoreboard"]["camera"]["polygon"] = YAML::Load("[[96,40],[223,40],[223,103],[96,103]]");
    result = resolve({}, independent);
    Check(
        result.ok() && result->has_value() && (*result)->camera_region.has_value(),
        "Independent scoreboard incorrectly requires panorama generation/polygon");
    plan = hm::program::PrepareProgramScoreboard(**result, "unrelated-panorama", 1000, 1000, 3840, 2160);
    Check(
        plan.ok() && plan->source_width == 128 && plan->source_height == 64,
        "Independent scoreboard plan sampled panorama coordinates");
    // The default AMD renderer drops a size's fraction before it scales it, for
    // the scoreboard camera as for saved corners: 0.125% of 2160 is 2.7, two
    // pixels, and three quarters of two is too small. Only a caller that asks
    // for the shared cropper's arithmetic gets the other order.
    Check(
        !resolve(
             {"rink.scoreboard.projected_width=6,rink.scoreboard.projected_height=%0.125,"
              "rink.scoreboard.scoreboard_scale=0.75"},
             independent)
             .ok(),
        "The default AMD renderer's camera size arithmetic changed");
    independent["rink"]["scoreboard"]["camera"]["polygon"] = YAML::Load("[[0,0],[0,0],[0,0],[0,0]]");
    Check(!resolve({}, independent).ok(), "Degenerate camera crop silently disabled required overlay");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
