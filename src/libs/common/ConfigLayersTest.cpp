#include "hstream/src/libs/common/ConfigLayers.h"

#include <unistd.h>

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace
int main() {
  try {
    const auto baseline = YAML::Load("rink: {camera: {width: 1, height: 2}}\npipeline: {pose: {rate: 10}}\nkeep: true");
    const auto user = YAML::Load("rink: {camera: {width: 3}}\npipeline: {detector: {config-file: user.yaml}}");
    const auto game = YAML::Load("rink: {camera: {height: 4}}\npipeline: {pose: {rate: 20}}\nempty: {}\nlist: [1, 2]");
    const auto app =
        YAML::Load("detector: {config-file: shipped.yaml}\npose: {rate: 5, enabled: true}\nsource: {enable: 1}");
    const auto b = YAML::Dump(baseline), u = YAML::Dump(user), g = YAML::Dump(game), a = YAML::Dump(app);
    auto resolved = hm::config::ResolveProgramConfiguration(
        baseline,
        user,
        game,
        app,
        {"rink.camera.width=7,rink.camera.width=8,pipeline.detector.config-file=first.yaml",
         "pipeline.detector.config-file=final.yaml"});
    Check(resolved.ok(), "Cannot resolve valid layers");
    Check(
        YAML::Dump(baseline) == b && YAML::Dump(user) == u && YAML::Dump(game) == g && YAML::Dump(app) == a,
        "Configuration inputs were mutated");
    const auto& v = resolved->values;
    Check(
        v["rink"]["camera"]["width"].as<int>() == 7 && v["rink"]["camera"]["height"].as<int>() == 4,
        "Canonical overlays or first-wins option groups changed");
    Check(
        v["pipeline"]["detector"]["config-file"].as<std::string>() == "final.yaml" &&
            v["pipeline"]["pose"]["rate"].as<int>() == 20 && v["pipeline"]["pose"]["enabled"].as<bool>() &&
            v["pipeline"]["source"]["enable"].as<int>() == 1 && v["keep"].as<bool>(),
        "Native underlay or later option groups changed");
    Check(
        resolved->ranks.at("rink.camera.width") == 3 && resolved->ranks.at("rink.camera.height") == 2 &&
            resolved->ranks.at("pipeline.detector.config-file") == 3 && resolved->ranks.at("empty") == 2 &&
            resolved->ranks.at("list") == 2 && !resolved->ranks.count("keep") &&
            !resolved->ranks.count("pipeline.source.enable"),
        "Explicit layer provenance changed");
    // Result ownership must not leak aliases back into caller snapshots.
    resolved->values["list"][0] = 99;
    resolved->values["pipeline"]["source"]["enable"] = 0;
    Check(YAML::Dump(game) == g && YAML::Dump(app) == a, "Resolved child nodes alias input documents");
    for (const auto* invalid : {"broken", "key=value=more", "=value", "key=value,"})
      Check(
          !hm::config::ResolveProgramConfiguration(baseline, user, game, app, {invalid}).ok(),
          "Malformed option group accepted");
    Check(
        !hm::config::ResolveProgramConfiguration(YAML::Node(), user, game, app, {}).ok(), "Missing baseline accepted");
    const auto replacement = YAML::Load("rink: [1, 2]");
    auto sequence = hm::config::ResolveProgramConfiguration(baseline, user, replacement, app, {});
    Check(
        sequence.ok() && sequence->values["rink"].IsSequence() && sequence->values["rink"].size() == 2,
        "Sequence overlay merged as a map");
    const auto old_optics = YAML::Load("stitching: {input_cameras: {old_left: {}, old_right: {}}}");
    const auto shared_optics =
        hm::config::MergeNodes(YAML::Clone(old_optics), YAML::Load("stitching: {input_cameras: {}}"), false);
    Check(shared_optics["stitching"]["input_cameras"].size() == 0, "Shared optics must clear an inherited source pair");
    const auto new_optics = hm::config::MergeNodes(
        YAML::Clone(old_optics), YAML::Load("stitching: {input_cameras: {left: {}, right: {}}}"), false);
    Check(
        new_optics["stitching"]["input_cameras"].size() == 2 && !new_optics["stitching"]["input_cameras"]["old_left"],
        "A new source pair must replace the inherited pair atomically");
    const auto null_pipeline = YAML::Load("pipeline: null");
    auto native = hm::config::ResolveProgramConfiguration(baseline, user, null_pipeline, app, {});
    Check(
        native.ok() && native->values["pipeline"]["pose"]["rate"].as<int>() == 5,
        "Structural underlay no longer supplies a replaced pipeline map");
    // A play-tracker file a save generated, which cannot be read, goes back to its recorded base.
    const std::string generated = "_hockeymon/hstream-ui/play_tracker_config_0a1b.yaml";
    const std::string intro =
        "Play-tracker file " + generated + " cannot be read. A save generated it from this game's settings";
    const auto saved_game = [&](const std::string& base, const std::string& record) {
      auto document = YAML::Load(
          "pipeline: {ds-playtracker: {config-file: " + generated +
          ", private-properties: {rink-camera-enable: 0}}}\n"
          "hstream_ui: {generated_runtime_keys: [rink.tracking.cam_ignore_largest, "
          "pipeline.ds-playtracker.config-file]}\nrink: {tracking: {cam_ignore_largest: true}}");
      if (!base.empty())
        document["hstream_ui"]["playtracker_config_base"] = YAML::Load(base);
      if (!record.empty())
        document["hstream_ui"]["generated_runtime_values"]["pipeline.ds-playtracker.config-file"] = record;
      return document;
    };
    std::vector<std::string> asked;
    const auto unreadable = [&](const std::string& reference) {
      asked.push_back(reference);
      return false;
    };
    const auto names = [](const YAML::Node& document) {
      const YAML::Node& tracker = document["pipeline"]["ds-playtracker"];
      const YAML::Node file = tracker["config-file"];
      return file.IsDefined() ? file.as<std::string>() : std::string("(none)");
    };
    for (const auto* base : {"", "~", "''"})
      for (const auto& record : {std::string(), generated}) {
        auto inherited = saved_game(base, record);
        asked.clear();
        const auto fallback = hm::config::RestoreUnreadableGeneratedPlaytracker(inherited, unreadable);
        Check(
            fallback && fallback->generated == generated && fallback->base.empty() &&
                fallback->unavailable_base.empty() && names(inherited) == "(none)" &&
                inherited["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-enable"].as<int>() == 0 &&
                asked == std::vector<std::string>{generated},
            "An unreadable generated play-tracker file with no base did not go back to the inherited one");
        Check(
            hm::config::GeneratedPlaytrackerNotice(*fallback) ==
                intro + ", so the inherited play-tracker configuration is used instead.",
            "The sentence for the inherited play-tracker configuration changed");
      }
    {
      // The file's own section may hold nothing else: the layers below then supply all of it.
      auto alone = YAML::Load(
          "pipeline: {ds-playtracker: {config-file: gone.yaml}}\n"
          "hstream_ui: {generated_runtime_keys: [pipeline.ds-playtracker.config-file]}");
      Check(
          hm::config::RestoreUnreadableGeneratedPlaytracker(alone, unreadable) && !alone["pipeline"].IsDefined(),
          "A section that held the generated name alone was left behind");
    }
    {
      auto relative = saved_game("custom/tracker.yaml", generated);
      asked.clear();
      const auto fallback = hm::config::RestoreUnreadableGeneratedPlaytracker(relative, unreadable);
      Check(
          fallback && fallback->base == "custom/tracker.yaml" && fallback->unavailable_base.empty() &&
              names(relative) == "custom/tracker.yaml" && asked == std::vector<std::string>{generated} &&
              relative["hstream_ui"]["playtracker_config_base"].as<std::string>() == "custom/tracker.yaml",
          "A relative base was not named again as it was recorded");
      Check(
          hm::config::GeneratedPlaytrackerNotice(*fallback) ==
              intro + ", so its recorded base custom/tracker.yaml is used instead.",
          "The sentence for a recorded base changed");
    }
    {
      auto present = saved_game("/checkout/configs/play_tracker_config.yaml", generated);
      const auto only_base = [&](const std::string& reference) { return reference != generated; };
      const auto fallback = hm::config::RestoreUnreadableGeneratedPlaytracker(present, only_base);
      Check(
          fallback && fallback->base == "/checkout/configs/play_tracker_config.yaml" &&
              names(present) == "/checkout/configs/play_tracker_config.yaml",
          "A full-path base that can be read was not named again");
      auto absent = saved_game("/checkout/configs/play_tracker_config.yaml", generated);
      asked.clear();
      const auto gone = hm::config::RestoreUnreadableGeneratedPlaytracker(absent, unreadable);
      Check(
          gone && gone->base.empty() && gone->unavailable_base == "/checkout/configs/play_tracker_config.yaml" &&
              names(absent) == "(none)" && absent["hstream_ui"]["playtracker_config_base"].IsNull() &&
              asked == std::vector<std::string>{generated, "/checkout/configs/play_tracker_config.yaml"},
          "A full-path base that cannot be read either did not give way to the inherited configuration");
      Check(
          hm::config::GeneratedPlaytrackerNotice(*gone) ==
              intro +
                  ", and its recorded base /checkout/configs/play_tracker_config.yaml is not available "
                  "either, so the inherited play-tracker configuration is used instead.",
          "The sentence for a base that is not available changed");
    }
    {
      // What is not generated stays as written, and nothing is inserted into the settings while asking.
      auto replaced = saved_game("~", "_hockeymon/hstream-ui/play_tracker_config_other.yaml");
      auto unlisted = saved_game("~", generated);
      unlisted["hstream_ui"]["generated_runtime_keys"] = YAML::Load("[rink.tracking.cam_ignore_largest]");
      auto mapped = saved_game("{file: custom.yaml}", generated);
      auto sequence_record = saved_game("~", generated);
      sequence_record["hstream_ui"]["generated_runtime_values"]["pipeline.ds-playtracker.config-file"] =
          YAML::Load("[a]");
      auto bare = YAML::Load("pipeline: {ds-playtracker: {config-file: gone.yaml}}");
      auto no_file = YAML::Load("hstream_ui: {generated_runtime_keys: [pipeline.ds-playtracker.config-file]}");
      auto scalar = YAML::Load("text");
      // An empty name is no name: listed and recorded as it is, it is still left as written.
      auto empty_name = YAML::Load(
          "pipeline: {ds-playtracker: {config-file: ''}}\n"
          "hstream_ui: {generated_runtime_keys: [pipeline.ds-playtracker.config-file], "
          "generated_runtime_values: {pipeline.ds-playtracker.config-file: ''}}");
      for (auto* document : {&replaced, &unlisted, &mapped, &sequence_record, &bare, &no_file, &scalar, &empty_name}) {
        const auto before = YAML::Dump(*document);
        Check(
            !hm::config::RestoreUnreadableGeneratedPlaytracker(*document, unreadable) &&
                YAML::Dump(*document) == before,
            "Settings whose play-tracker name no save generated were rewritten");
      }
      auto readable = saved_game("~", generated);
      const auto before = YAML::Dump(readable);
      Check(
          !hm::config::RestoreUnreadableGeneratedPlaytracker(readable, [](const std::string&) { return true; }) &&
              YAML::Dump(readable) == before,
          "A generated play-tracker file that can be read was replaced");
    }
    {
      // A name YAML::Dump quotes is recorded quoted.
      auto quoted = YAML::Load(
          "pipeline: {ds-playtracker: {config-file: 'hstream-ui/play tracker: 1.yaml'}}\n"
          "hstream_ui: {generated_runtime_keys: [pipeline.ds-playtracker.config-file]}");
      const YAML::Node& tracker = quoted["pipeline"]["ds-playtracker"];
      const auto dumped = YAML::Dump(tracker["config-file"]);
      Check(dumped != "hstream-ui/play tracker: 1.yaml", "This name was expected to need quotes");
      quoted["hstream_ui"]["generated_runtime_values"]["pipeline.ds-playtracker.config-file"] = dumped;
      const auto fallback = hm::config::RestoreUnreadableGeneratedPlaytracker(quoted, unreadable);
      Check(
          fallback && fallback->generated == "hstream-ui/play tracker: 1.yaml",
          "A record in YAML::Dump's quoting was not taken for the name it records");
    }
    std::string temporary = (std::filesystem::temp_directory_path() / "hstream-config-roots-XXXXXX").string();
    Check(mkdtemp(temporary.data()), "Cannot create configuration fixture");
    const std::filesystem::path root(temporary);
    hm::config::ReferenceRoots roots{root / "app", root / "baseline", root / "game", root / "user", root / "cwd"};
    for (const auto& dir : {roots.application, roots.baseline, roots.game, roots.user, roots.working}) {
      std::filesystem::create_directories(dir);
      std::ofstream(dir / "camera.yaml") << "{}\n";
    }
    for (int rank = 0; rank <= 3; ++rank) {
      const auto found = hm::config::ResolveReference("camera.yaml", rank, roots, "camera");
      const auto expected = rank == 3 ? roots.working
          : rank == 2                 ? roots.game
          : rank == 1                 ? roots.user
                                      : roots.application;
      Check(found.ok() && *found == expected / "camera.yaml", "Reference ignored its declaring layer");
    }
    const auto absolute = hm::config::ResolveReference(roots.baseline / "camera.yaml", 3, roots, "camera");
    Check(absolute.ok() && *absolute == roots.baseline / "camera.yaml", "Absolute reference searched other layers");
    Check(
        !hm::config::ResolveReference(root / "missing" / "camera.yaml", 3, roots, "camera").ok(),
        "Missing absolute reference fell back to another file");
    std::filesystem::remove_all(root);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
