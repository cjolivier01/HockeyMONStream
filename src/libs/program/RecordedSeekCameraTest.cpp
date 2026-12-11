// Which of a game's recordings a seek's camera comes from, and why the others are passed over.
#include <sqlite3.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/program/RecordedSeekCamera.h"
#include "hstream/src/libs/recording/Database.h"

namespace {
namespace fs = std::filesystem;
// The replay fixture binary, as the test's own arguments name it.
std::string& FixtureTool() {
  static std::string tool;
  return tool;
}
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

// A telemetry database with one run and, where given, its stored configuration.
void Record(
    const fs::path& file,
    const std::string& game_id,
    bool completed,
    const std::string& configuration,
    const std::string& started = "2026-01-01T00:00:00Z") {
  sqlite3* db = nullptr;
  Check(
      sqlite3_open_v2(file.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) == SQLITE_OK,
      "create a recording");
  const auto run = [&](const std::string& sql) {
    char* error = nullptr;
    const bool ok = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error) == SQLITE_OK;
    const std::string said = error ? error : "";
    sqlite3_free(error);
    Check(ok, said + " in " + sql.substr(0, 60));
  };
  run(hm::recording::Schema());
  run("INSERT INTO runs (run_id, game_id, started_utc, producer, source_config, effective_config, completed, outcome)"
      " VALUES ('run-" +
      started + "', '" + game_id + "', '" + started + "', 'test', '', '', " +
      (completed ? "1, 'end-of-stream')" : "0, 'incomplete')"));
  if (!configuration.empty()) {
    sqlite3_stmt* insert = nullptr;
    Check(
        sqlite3_prepare_v2(
            db,
            "INSERT INTO config_events (run_id, event_id, sample_boundary, kind, key, value, artifact_name,"
            " artifact_contents) VALUES (?, 1, 0, 'run-configuration', '', '', '', ?)",
            -1,
            &insert,
            nullptr) == SQLITE_OK,
        "prepare the stored configuration");
    const std::string id = "run-" + started;
    sqlite3_bind_text(insert, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(insert, 2, configuration.c_str(), -1, SQLITE_TRANSIENT);
    Check(sqlite3_step(insert) == SQLITE_DONE, "store the configuration");
    sqlite3_finalize(insert);
  }
  sqlite3_close(db);
}

// A stored configuration that fits the run below, with one part replaced.
std::string Stored(
    const std::string& generation = "output-1",
    const std::string& videos = "{left: [a.mp4], right: [b.mp4]}",
    const std::string& right_start = "16683333",
    const std::string& launch = "{start-time-ns: 60000000000}") {
  return "resolved:\n  rink: {stitched_output_generation: '" + generation + "'}\n  game: {videos: " + videos +
      "}\n  pipeline: {hmstitcher: {left-frame-offset-ns: 0, right-frame-offset-ns: " + right_start +
      "}}\nlaunch: " + launch + "\n";
}
// A recording the telemetry exporter wrote, through the fixture the replay session's own test exposes.
// Returns the file it wrote. Running the real writer is the point: a hand-built database would not hold a
// state the play tracker takes.
fs::path MakeRecording(const fs::path& directory) {
  Check(!FixtureTool().empty(), "this test was given no replay fixture binary");
  const std::string tool = FixtureTool();
  Check(fs::exists(tool), "the replay fixture binary is not where this test was told: " + tool);
  const std::string command = "'" + tool + "' --make-db-fixture '" + directory.string() + "'";
  FILE* reading = popen(command.c_str(), "r");
  Check(reading, "cannot run the replay fixture");
  std::string said;
  for (char buffer[512]; std::fgets(buffer, sizeof(buffer), reading);)
    said += buffer;
  Check(pclose(reading) == 0, "the replay fixture failed: " + command + ": " + said);
  while (!said.empty() && (said.back() == '\n' || said.back() == '\r'))
    said.pop_back();
  // The fixture prints the file it wrote on its last line; anything a library printed before it is
  // not the path.
  const auto last = said.find_last_of('\n');
  if (last != std::string::npos)
    said = said.substr(last + 1);
  Check(!said.empty() && fs::exists(said), "the replay fixture wrote no recording: " + said);
  return said;
}

// Make a written recording this game's: its run takes the game's name, and the stored configuration the
// seed reads is the one given here. The exporter writes no such event of its own.
void Adopt(const fs::path& file, const std::string& game_id, const std::string& configuration) {
  sqlite3* db = nullptr;
  Check(sqlite3_open_v2(file.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK, "open the recording");
  const auto run = [&](const std::string& sql) {
    char* error = nullptr;
    const bool ok = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error) == SQLITE_OK;
    const std::string said = error ? error : "";
    sqlite3_free(error);
    Check(ok, said + " in " + sql.substr(0, 60));
  };
  run("UPDATE runs SET game_id='" + game_id + "'");
  run("DELETE FROM config_events WHERE kind='run-configuration'");
  sqlite3_stmt* insert = nullptr;
  Check(
      sqlite3_prepare_v2(
          db,
          "INSERT INTO config_events (run_id, event_id, sample_boundary, kind, key, value, artifact_name,"
          " artifact_contents) SELECT run_id, (SELECT max(event_id) + 1 FROM config_events), 0,"
          " 'run-configuration', '', '', '', ? FROM runs LIMIT 1",
          -1,
          &insert,
          nullptr) == SQLITE_OK,
      "prepare the adopted configuration");
  sqlite3_bind_text(insert, 1, configuration.c_str(), -1, SQLITE_TRANSIENT);
  Check(sqlite3_step(insert) == SQLITE_DONE, "store the adopted configuration");
  sqlite3_finalize(insert);
  sqlite3_close(db);
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 2, "Expected the replay fixture binary's path");
    FixtureTool() = argv[1];
    const fs::path game = fs::temp_directory_path() / ("recorded-seek-camera-" + std::to_string(getpid()));
    fs::remove_all(game);
    fs::create_directories(game);
    hm::program::SeekingRun run;
    run.game = game;
    run.game_id = "a-game";
    run.output_generation = "output-1";
    run.videos = YAML::Load("{left: [a.mp4], right: [b.mp4]}");
    run.camera_start_ns[0] = 0;
    run.camera_start_ns[1] = 16683333;
    const uint64_t position = 61'000'000'000;
    int applied = 0;
    const auto apply = [&](const std::string& checkpoint) {
      ++applied;
      // The play tracker refuses an empty state, so a seed that reaches it must carry one: this is
      // what makes the accepting case below a test of the replay and not of the search alone.
      Check(!checkpoint.empty(), "the state handed over was empty");
      return true;
    };
    const auto seek = [&](uint64_t at = 61'000'000'000) {
      std::vector<hm::program::PassedRecording> passed;
      const auto found = hm::program::SeedFromRecording(run, at, apply, &passed);
      Check(!found, "a fabricated recording gave a camera: " + (found ? found->database.string() : ""));
      return passed;
    };
    const auto only = [&](const std::string& said) {
      const auto passed = seek();
      Check(
          passed.size() == 1 && passed[0].reason.find(said) != std::string::npos,
          "expected one recording passed over with '" + said +
              "': " + (passed.empty() ? std::string("none") : passed[0].reason));
      fs::remove(passed[0].database);
    };

    // A game without recordings, and files that are not recordings by their names.
    Check(seek().empty(), "an empty game passed over a recording");
    std::ofstream(game / "notes.db") << "not a recording";
    std::ofstream(game / "a-game-program_8k_output-with-audio-3.mp4") << "an archive";
    fs::create_directories(game / "a-game_telemetry-9.db");
    Check(seek().empty(), "a file that is no recording by its name, or a directory, was opened");

    // What a recording must have to fit, one part at a time.
    Record(game / "a-game_telemetry-1.db", "another-game", true, Stored());
    only("no completed run of this game");
    Record(game / "a-game_telemetry-1.db", "a-game", false, Stored());
    only("no completed run of this game");
    Record(game / "a-game_telemetry-1.db", "a-game", true, "");
    only("no stored configuration");
    Record(game / "a-game_telemetry-1.db", "a-game", true, Stored("output-2"));
    only("another stitched output");
    Record(game / "a-game_telemetry-1.db", "a-game", true, Stored(""));
    only("another stitched output");
    Record(game / "a-game_telemetry-1.db", "a-game", true, Stored("output-1", "{left: [a.mp4], right: [c.mp4]}"));
    only("other camera files");
    Record(game / "a-game_telemetry-1.db", "a-game", true, Stored("output-1", "{left: [a.mp4], right: [b.mp4]}", "0"));
    only("start at other times");
    Record(
        game / "a-game_telemetry-1.db",
        "a-game",
        true,
        Stored("output-1", "{left: [a.mp4], right: [b.mp4]}", "16683333", "{stage-index: 0}"));
    only("does not say where");
    Record(game / "a-game_telemetry-1.db", "a-game", true, Stored());
    {
      // A position before the recording's beginning.
      const auto passed = seek(59'999'999'999);
      Check(passed.size() == 1 && passed[0].reason.find("began after the position") != std::string::npos, "before");
    }
    // The same recording fits by its configuration and has no sample to replay from.
    {
      const auto passed = seek();
      Check(
          passed.size() == 1 && passed[0].reason.find("began after") == std::string::npos && !passed[0].reason.empty(),
          "a recording without samples was not passed over at the replay");
      fs::remove(passed[0].database);
    }
    // A file with a recording's name that is no database is passed over, and the others are still tried:
    // newest version first, whatever order the directory lists them in.
    std::ofstream(game / "a-game_telemetry-12.db") << "not a database";
    Record(game / "a-game_telemetry-3.db", "a-game", true, Stored("output-2"));
    Record(game / "a-game_telemetry-5.db", "another-game", true, Stored());
    Record(game / "hm_telemetry.db", "a-game", true, Stored("output-3"));
    {
      const auto passed = seek();
      Check(passed.size() == 4, "not every recording was tried: " + std::to_string(passed.size()));
      Check(
          passed[0].database.filename() == "a-game_telemetry-12.db" &&
              passed[1].database.filename() == "a-game_telemetry-5.db" &&
              passed[2].database.filename() == "a-game_telemetry-3.db" &&
              passed[3].database.filename() == "hm_telemetry.db",
          "the recordings were not tried newest version first");
      Check(
          passed[1].reason.find("no completed run") != std::string::npos &&
              passed[2].reason.find("another stitched output") != std::string::npos,
          "a recording was passed over for another reason than its own");
    }
    // No fabricated recording held a state to hand over.
    Check(applied == 0, "a state was handed over from a fabricated recording");

    // A real recording, written by the telemetry exporter through the replay test's own fixture, so that
    // the state handed over is one a play tracker could take. Its run is renamed to this game and given a
    // stored configuration that fits: everything else about it is what the exporter writes.
    for (const auto& entry : fs::directory_iterator(game))
      fs::remove_all(entry.path());
    const fs::path made = game / "made";
    fs::create_directories(made);
    const fs::path written = MakeRecording(made);
    const fs::path real = game / "a-game_telemetry-7.db";
    fs::copy_file(written, real);
    fs::remove_all(made);
    // `launch.start-time-ns` is the start the run asked for. The recording's first frame lies up to
    // one frame after it, which is what `launch.first-sample-time-ns` records and what the seed's
    // replay offsets from; the fixture's two are the same, so a seek one second past the start
    // selects a sample a second into the recording.
    Adopt(
        real,
        "a-game",
        Stored(
            "output-1",
            "{left: [a.mp4], right: [b.mp4]}",
            "16683333",
            "{start-time-ns: " + std::to_string(position - 1'000'000'000) + "}"));
    {
      applied = 0;
      std::vector<hm::program::PassedRecording> passed;
      const auto found = hm::program::SeedFromRecording(run, position, apply, &passed);
      Check(
          found && found->database == real && applied == 1 && passed.empty(),
          "a recording that fits did not give its camera: applied " + std::to_string(applied) + ", passed " +
              std::to_string(passed.size()));
    }
    {
      // The play tracker refusing the state passes the recording over, with its own reason, and the
      // search goes on to the older ones. An older recording of another stitched output is next.
      Record(game / "a-game_telemetry-2.db", "a-game", true, Stored("output-2"));
      int refusals = 0;
      const auto refuse = [&](const std::string&) {
        ++refusals;
        return false;
      };
      std::vector<hm::program::PassedRecording> passed;
      const auto found = hm::program::SeedFromRecording(run, position, refuse, &passed);
      Check(!found && refusals == 1, "a refused state still gave a camera");
      Check(
          passed.size() == 2 && passed[0].database == real &&
              passed[0].reason.find("did not take its state") != std::string::npos &&
              passed[1].reason.find("another stitched output") != std::string::npos,
          "a refused recording was not passed over, or the search stopped at it");
    }
    fs::remove_all(game);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
