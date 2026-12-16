// Whether a launch records telemetry, into which directory and under which name.
#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/program/ProgramTelemetryConfig.h"

namespace {
namespace fs = std::filesystem;
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected the baseline and the streaming structural YAML");
    const auto baseline = YAML::LoadFile(argv[1]), native = YAML::LoadFile(argv[2]);
    char pattern[] = "/tmp/program-telemetry-XXXXXX";
    Check(::mkdtemp(pattern), "Cannot create a scratch directory");
    const fs::path scratch = fs::canonical(pattern);
    const fs::path game = scratch / "games" / "a game", output = scratch / "output", work = scratch / "run";
    fs::create_directories(game);
    fs::create_directories(work);
    ::setenv("HM_OUTPUT_WORK_DIR", output.c_str(), 1);
    const std::string property = "pipeline.ds-playtracker.private-properties.";
    const auto elsewhere = scratch / "elsewhere";
    const auto named = property + "telemetry-db-dir=" + elsewhere.string();
    using hm::program::TelemetryLaunch;
    struct Launch {
      std::vector<std::string> options;
      TelemetryLaunch mode = TelemetryLaunch::Standalone;
      fs::path managed_work;
      YAML::Node saved = YAML::Node(YAML::NodeType::Map);
    };
    const auto resolve = [&](const Launch& launch) {
      const auto config = hm::config::ResolveProgramConfiguration(
          baseline, YAML::Node(YAML::NodeType::Map), launch.saved, native, launch.options);
      Check(config.ok(), config.status().ToString());
      return hm::program::ResolveProgramTelemetryConfig(*config, game, "a game", launch.mode, launch.managed_work);
    };
    const auto take = [&](const Launch& launch) {
      const auto result = resolve(launch);
      Check(result.ok(), result.status().ToString());
      return *result;
    };

    // A direct run records only into a directory it is given. The shipped
    // switch is on, and neither it nor the job's choice is read.
    Check(take({}).directory.empty(), "A direct run recorded without a directory");
    Check(
        take({{"telemetry.enabled=true,hstream_ui.job.capture_telemetry=true"}}).directory.empty(),
        "A switch made a direct run record");
    for (const char* name : {"telemetry-db-dir", "telemetry-csv-dir", "telemetry_db_dir"}) {
      const auto direct = take({{property + name + "=" + elsewhere.string()}});
      Check(direct.directory == elsewhere, std::string("A named directory was not used: ") + name);
      // The play tracker names the database after the directory.
      Check(direct.game_id.empty(), "A direct run was given a game name it did not configure");
    }
    Check(
        take({{named + ",telemetry.enabled=false,hstream_ui.job.capture_telemetry=false"}}).directory == elsewhere,
        "A switch stopped a direct run that named its directory");
    Check(
        take({{named + "," + property + "telemetry-game-id=another name"}}).game_id == "another name",
        "A direct run's configured game name was not used");
    // A direct run's directory is used where it is, inside the game too.
    Check(
        take({{property + "telemetry-db-dir=" + (game / "work").string()}}).directory == game / "work",
        "A direct run's directory was moved");

    Launch desktop{{}, TelemetryLaunch::Desktop};
    desktop.saved["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"] = elsewhere.string();
    desktop.saved["hstream_ui"]["job"]["capture_telemetry"] = true;
    desktop.options = {"hstream_ui.job.capture_telemetry=false"};
    Check(take(desktop).directory.empty(), "An unchecked desktop launch recorded into a saved directory");
    desktop.options = {"hstream_ui.job.capture_telemetry=invalid"};
    Check(absl::IsInvalidArgument(resolve(desktop).status()), "An invalid live checkbox was accepted");
    desktop.saved["hstream_ui"]["job"]["capture_telemetry"] = false;
    desktop.options = {"hstream_ui.job.capture_telemetry=true"};
    Check(take(desktop).directory == elsewhere, "A saved checkbox disabled the live selection");
    desktop.options.clear();
    Check(take(desktop).directory == elsewhere, "A saved checkbox was mistaken for a live setting");

    // A managed run records by the switch, into its working directory, under the game's name.
    const auto managed = take({{}, TelemetryLaunch::Managed, work});
    Check(managed.directory == work && managed.game_id == "a game", "A managed run did not use its working directory");
    Check(
        take({{}, TelemetryLaunch::Managed, {}}).directory == output / "a game",
        "A managed run without a working directory did not use the output root");
    for (const char* off : {"false", "0", "no", "off"})
      Check(
          take({{std::string("telemetry.enabled=") + off}, TelemetryLaunch::Managed, work}).directory.empty(),
          std::string("Still recording after ") + off);
    for (const char* on : {"true", "1"})
      Check(
          take({{std::string("telemetry.enabled=") + on}, TelemetryLaunch::Managed, work}).directory == work,
          std::string("Not recording after ") + on);
    Check(
        !resolve({{"telemetry.enabled=2"}, TelemetryLaunch::Managed, work}).ok(),
        "A switch that is not a boolean was accepted");
    // The job's choice decides, whatever the switch says, and a launch's replaces a saved one.
    Check(
        take({{"telemetry.enabled=true,hstream_ui.job.capture_telemetry=false"}, TelemetryLaunch::Managed, work})
            .directory.empty(),
        "The job's choice did not turn recording off");
    Check(
        take({{"telemetry.enabled=false,hstream_ui.job.capture_telemetry=true"}, TelemetryLaunch::Managed, work})
                .directory == work,
        "The job's choice did not turn recording on");
    const auto saved = YAML::Load("{hstream_ui: {job: {capture_telemetry: false}}}");
    Check(take({{}, TelemetryLaunch::Managed, work, saved}).directory.empty(), "A saved job choice was not read");
    Check(
        take({{"hstream_ui.job.capture_telemetry=true"}, TelemetryLaunch::Managed, work, saved}).directory == work,
        "A launch did not override the saved job choice");
    // A named directory replaces the working one, the game's name stays, and
    // with recording off the directory names nothing.
    const auto chosen =
        take({{named + "," + property + "telemetry-game-id=another name"}, TelemetryLaunch::Managed, work});
    Check(
        chosen.directory == elsewhere && chosen.game_id == "a game",
        "A managed run's named directory or game name changed");
    Check(
        take({{named + ",telemetry.enabled=false"}, TelemetryLaunch::Managed, work}).directory.empty(),
        "A directory turned a managed run's recording on");
    // One inside the game is kept out of the recordings, in the game's private state.
    const auto inside =
        take({{property + "telemetry-db-dir=" + (game / "work").string()}, TelemetryLaunch::Managed, work}).directory;
    Check(
        inside.string().rfind((game / "_hockeymon").string(), 0) == 0,
        "A managed directory inside the game was not confined: " + inside.string());

    // The play tracker reads its settings from one C string of `key=value`
    // entries between semicolons. A directory or a game name that holds a
    // semicolon, an equals sign or a NUL cannot be told to it.
    const auto privately = [&](const std::string& key, const std::string& value) {
      Launch launch;
      launch.saved["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"] = elsewhere.string();
      launch.saved["pipeline"]["ds-playtracker"]["private-properties"][key] = value;
      return launch;
    };
    Check(take(privately("telemetry-game-id", "a name")).game_id == "a name", "A plain game name was refused");
    for (const char character : {';', '=', '\0'}) {
      const std::string separator(1, character);
      Check(
          !resolve(privately("telemetry-db-dir", (scratch / ("a" + separator + "b")).string())).ok(),
          "A directory with a separator was accepted: " + std::to_string(int(separator[0])));
      Check(
          !resolve(privately("telemetry-game-id", "a" + separator + "b")).ok(),
          "A game name with a separator was accepted: " + std::to_string(int(separator[0])));
    }

    // A managed run moves a directory inside the game, through the filesystem,
    // which reads a path only up to a NUL: the directory is refused before that.
    Launch hidden{{}, TelemetryLaunch::Managed, work};
    hidden.saved["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"] =
        game.string() + std::string(1, '\0') + "tail";
    Check(absl::IsInvalidArgument(resolve(hidden).status()), "A managed directory with a NUL was accepted");

    // Only the directory and the game name are read. Another private setting
    // keeps whatever shape it has, recording or not.
    Launch shaped;
    shaped.saved = YAML::Load("{pipeline: {ds-playtracker: {private-properties: {a-list: [1, 2], a-map: {a: b}}}}}");
    Check(take(shaped).directory.empty(), "A private setting that is not a scalar changed a direct run");
    shaped.saved["pipeline"]["ds-playtracker"]["private-properties"]["telemetry-db-dir"] = elsewhere.string();
    Check(take(shaped).directory == elsewhere, "A private setting that is not a scalar stopped a recording");

    // A job choice that is there and empty is not a choice to record.
    Launch empty{{}, TelemetryLaunch::Managed, work, YAML::Load("{hstream_ui: {job: {capture_telemetry: ~}}}")};
    Check(absl::IsInvalidArgument(resolve(empty).status()), "An empty job choice was accepted");

    // Nothing ships a compiled-in default for the switch.
    auto incomplete = YAML::Clone(baseline);
    incomplete.remove("telemetry");
    const auto config = hm::config::ResolveProgramConfiguration(
        incomplete, YAML::Node(YAML::NodeType::Map), YAML::Node(YAML::NodeType::Map), native, {});
    Check(config.ok(), config.status().ToString());
    Check(
        !hm::program::ResolveProgramTelemetryConfig(*config, game, "a game", TelemetryLaunch::Managed, work).ok(),
        "A managed run accepted a baseline without the switch");
    fs::remove_all(scratch);
    std::cout << "program telemetry config: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
