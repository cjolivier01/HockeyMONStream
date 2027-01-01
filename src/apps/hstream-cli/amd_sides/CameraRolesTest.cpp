// Whether the application keeps the camera roles a game saves (CameraRoles.h), on games of the test's own:
// a game whose cameras stand in directories of their own, with a record that describes it, and with each
// thing the record holds changed in turn (the synchronization method by the account's settings and by the
// line, a camera's start, a chapter, the offsets, the record itself, the rink model's name); roles the
// desktop chose; a forced line; a game without saved roles; games whose recordings stand in the root, with
// a calibration that is complete and one that is stale from its input; a rink model that is named by hand
// and one that is not on the host; that every answer is the stitching library's own for the same launch;
// what a Stitching Experiments candidate is to the question, made by the experiments' own backend; the words
// for the three lines that read saved cameras; and that the question makes nothing.
//
// The games are this test's own, of files that hold a word: no media is read and no GPU is asked.
//
//   CameraRolesTest BASELINE APPLICATION CAMERA INFERENCE
// docs/gpu-backend-one-application-plan.md, unit 31h.
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/CalibrationPlaylists.h"
#include "hstream/src/libs/stitching/CameraSourceStart.h"
#include "hstream/src/libs/stitching/SourceIdentity.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"
#include "src/apps/hstream-cli/amd_sides/CameraRoles.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-ui/StitchingExperimentBackend.h"

namespace {
using namespace launch_test;
namespace cameras = hm::application::amd::cameras;
namespace st = hm::stitching;
using Words = std::vector<std::string>;

// The launch of a game of the tree's, by its name, as the start-up resolves it.
amd::ProgramLaunch Of(const std::string& game, const Words& options = {}) {
  hm::program::AmdPipelineOptions line{};
  line.game = game;
  line.options = options;
  const auto launch = amd::ResolveProgramLaunch(line);
  if (!launch.ok()) {
    std::cout << "FAILED: the launch of " << game << " resolves: " << launch.status().ToString() << std::endl;
    std::exit(1);
  }
  return *launch;
}

// The name the gathering gives the rink model for a record (CalibrationPlaylists.cpp, recorded_rink_model,
// which the library keeps to itself), said here with the library's own reader of the model's path and not
// with the function under test: none for a model that is named by hand, the name of the store's file
// otherwise, and none where that file is not there.
std::string TheGatheringsName() {
  const char* by_hand = std::getenv("HM_RINK_ONNX_MODEL");
  if (by_hand && *by_hand)
    return {};
  const auto file = st::rink_model_path();
  return file.ok() ? file->filename().string() : std::string();
}

// The stitching library's own answer for the same launch, asked with nothing left out: the roles its
// settings select, every recording the game's directory holds, and the name the gathering gives the model.
// Nothing of it comes from the functions under test.
bool TheLibrarys(const amd::ProgramLaunch& launch, bool forced) {
  const YAML::Node& effective = launch.Restored().values;
  const auto selection = st::select_explicit_stitching_videos(effective, forced);
  const auto recordings = st::get_available_videos(launch.game.string(), false, &effective);
  if (!recordings.ok()) {
    Expect(false, "the game's recordings are listed: " + recordings.status().ToString());
    return false;
  }
  return st::generated_camera_roles_expired(effective, selection, *recordings, launch.game, TheGatheringsName());
}

// What the question answers for a launch, held to the library's answer.
cameras::SavedRoles See(const std::string& game, const Words& options = {}, bool forced = false) {
  const auto launch = Of(game, options);
  const auto seen = cameras::SeeSavedRoles(launch, forced);
  Expect(seen.ok(), "the roles of " + game + " are seen: " + seen.status().ToString());
  if (!seen.ok())
    return {};
  Expect(
      seen->found_again == TheLibrarys(launch, forced), "the answer for " + game + " is the stitching library's own");
  Expect(
      cameras::RecordedRinkModel() == TheGatheringsName(),
      "the model's name for " + game + " is the one the gathering gives it: " + cameras::RecordedRinkModel());
  Expect(seen->found_again == !seen->why.empty(), "roles that are found again have a reason, and kept ones none");
  return *seen;
}

void Kept(const cameras::SavedRoles& seen, const std::string& why) {
  Expect(!seen.found_again, why + ": the roles are kept: " + seen.why);
}

void FoundAgain(const cameras::SavedRoles& seen, const std::string& words, const std::string& why) {
  Expect(seen.found_again && seen.why == words, why + ": the roles are found again: " + seen.why);
}

constexpr char kNoLonger[] =
    "the game's record of its cameras (game.stitching.source_identity) no longer describes its recordings, their "
    "starts and flips, or the offsets the game saves";
constexpr char kNoRecord[] =
    "the game holds no record of what its cameras' roles were inferred from (game.stitching.source_identity)";

// A game of two cameras: its recordings, a word each, and its settings, which are the fixture game's with
// these roles; its alignment's files are the fixture's, copied.
struct Game {
  fs::path directory, settings;
  std::vector<std::string> left, right;
  YAML::Node saved;
};
Game MakeGame(const Tree& tree, const std::string& name, const std::string& left, const std::string& right) {
  Game game;
  game.directory = tree.games / name;
  game.settings = game.directory / "_hockeymon" / "config.yaml";
  game.left = {left};
  game.right = {right};
  fs::remove_all(game.directory);
  fs::create_directories(game.directory);
  fs::copy(tree.state, game.directory / "_hockeymon", fs::copy_options::recursive);
  for (const std::string& chapter : {left, right}) {
    fs::create_directories((game.directory / chapter).parent_path());
    std::ofstream(game.directory / chapter) << "recording " << chapter;
  }
  game.saved = YAML::Clone(tree.saved);
  game.saved["game"]["videos"]["left"] = game.left;
  game.saved["game"]["videos"]["right"] = game.right;
  Write(game.settings, game.saved);
  return game;
}

// The record of what the game's roles were inferred and synchronized from, as the gathering writes one:
// with the method the launch's settings resolve, the model's name and the offsets the game saves.
YAML::Node Record(const Game& game, const std::string& method, const std::string& model) {
  const auto identity =
      st::CurrentSourceIdentity(game.directory, game.left, game.right, {}, {}, method, model, {1.25, 0});
  if (!identity.ok()) {
    std::cout << "FAILED: the game's source identity reads: " << identity.status().ToString() << std::endl;
    std::exit(1);
  }
  return st::WriteSourceIdentity(*identity);
}

// The game's settings with a change, while `ask` runs; the saved ones afterwards.
void With(const Game& game, const std::function<void(YAML::Node)>& change, const std::function<void()>& ask) {
  YAML::Node changed = YAML::Clone(game.saved);
  change(changed);
  Write(game.settings, changed);
  ask();
  Write(game.settings, game.saved);
}

// The account's settings with these, while `ask` runs.
void WithTheAccount(const Tree& tree, const char* settings, const std::function<void()>& ask) {
  const fs::path account = tree.home / ".hstream" / "hstream.yaml";
  const YAML::Node kept = YAML::LoadFile(account.string());
  Write(account, YAML::Load(settings));
  ask();
  Write(account, kept);
}

void TestCameraDirectories(const Tree& tree, const std::string& model) {
  Game game = MakeGame(tree, "cams", "cam2/GX010002.MP4", "cam1/GX010001.MP4");
  game.saved["game"]["stitching"]["source_identity"] = Record(game, "audio", model);
  Write(game.settings, game.saved);
  const std::string listing = Listing(tree.root);

  Kept(See("cams"), "a game of camera directories whose record describes it");
  Expect(Listing(tree.root) == listing, "the question made nothing");

  // THE SYNCHRONIZATION METHOD, by the account's settings and by the line: the record names another.
  WithTheAccount(tree, "stitching: {sync_method: imu}", [&] {
    FoundAgain(
        See("cams"),
        "the game's record of its cameras names the synchronization method audio, and the launch's settings resolve "
        "imu (stitching.sync_method)",
        "another synchronization method by the account's settings");
  });
  FoundAgain(
      See("cams", {"stitching.sync_method=auto"}),
      "the game's record of its cameras names the synchronization method audio, and the launch's settings resolve "
      "auto (stitching.sync_method)",
      "another synchronization method by the line");
  Kept(See("cams", {"stitching.sync_method=audio"}), "the record's own method, named by the line");
  // The game's own settings name another method than its record.
  With(
      game,
      [](YAML::Node saved) { saved["stitching"]["sync_method"] = "imu"; },
      [&] { Expect(See("cams").found_again, "another method by the game's own settings"); });

  // A CAMERA'S START, by a layer.
  WithTheAccount(tree, "stitching: {input_start_times: {cam1/GX010001.MP4: 2.5}}", [&] {
    FoundAgain(See("cams"), kNoLonger, "a camera's start that the record does not hold");
  });
  // THE OFFSETS another writer saved.
  With(
      game,
      [](YAML::Node saved) { saved["game"]["stitching"]["frame_offsets"]["left"] = 2.5; },
      [&] { FoundAgain(See("cams"), kNoLonger, "offsets that are not the recorded synchronization's"); });
  // A CHAPTER that is another file than the one the roles were inferred from.
  {
    const fs::path chapter = game.directory / "cam1/GX010001.MP4";
    std::ofstream(chapter) << "another recording, of another length";
    FoundAgain(See("cams"), kNoLonger, "a chapter that changed");
    std::ofstream(chapter) << "recording cam1/GX010001.MP4";
    // The same bytes at another time are another file to the record, which goes by size and time.
    const auto again = See("cams");
    Expect(again.found_again, "the chapter written again, at another time");
    game.saved["game"]["stitching"]["source_identity"] = Record(game, "audio", model);
    Write(game.settings, game.saved);
    Kept(See("cams"), "and recorded again");
  }
  // THE RECORD itself: none, and one of another model's name.
  With(
      game,
      [](YAML::Node saved) { saved["game"]["stitching"].remove("source_identity"); },
      [&] { FoundAgain(See("cams"), kNoRecord, "a game that holds no record"); });
  With(
      game,
      [](YAML::Node saved) { saved["game"]["stitching"]["source_identity"]["version"] = 0; },
      [&] { FoundAgain(See("cams"), kNoRecord, "a record of a version this build does not read"); });
  With(
      game,
      [&](YAML::Node saved) {
        saved["game"]["stitching"]["source_identity"] = Record(game, "audio", "another-model.onnx");
      },
      [&] {
        FoundAgain(
            See("cams"),
            "the game's record of its cameras names the rink model another-model.onnx, and this host's is " + model,
            "a record of another rink model");
      });

  // ROLES THE DESKTOP CHOSE are never inferred, whatever the record.
  With(
      game,
      [](YAML::Node saved) {
        saved["hstream_ui"]["video_roles"] = YAML::Clone(saved["game"]["videos"]);
        saved["game"]["stitching"].remove("source_identity");
      },
      [&] {
        Kept(See("cams"), "roles the desktop chose, with no record");
        Kept(See("cams", {"stitching.sync_method=imu"}), "and with another method");
      });
  // A FORCED LINE selects no saved role that was inferred: nothing that was kept is found again.
  Kept(See("cams", {}, true), "a forced line");
  With(
      game,
      [](YAML::Node saved) { saved["game"]["stitching"].remove("source_identity"); },
      [&] { Kept(See("cams", {}, true), "a forced line of a game without a record"); });
  // A GAME WITHOUT SAVED ROLES has none to keep.
  With(
      game,
      [](YAML::Node saved) {
        saved["game"].remove("videos");
        saved["game"]["stitching"].remove("source_identity");
      },
      [&] { Kept(See("cams"), "a game that saves no roles"); });

  // THE RINK MODEL. Named by hand, it has no name a record can hold; not on the host, it has none either.
  setenv("HM_RINK_ONNX_MODEL", "/a/model/by/hand.onnx", 1);
  {
    const auto seen = See("cams");
    FoundAgain(
        seen,
        "the rink model is named by hand (HM_RINK_ONNX_MODEL), and a record of the cameras holds the name the models' "
        "store gives it",
        "a rink model that is named by hand");
    Expect(seen.model_named_by_hand, "and the answer says so");
    const auto refused = cameras::ReadsCamerasFoundAgain(seen, "cams", cameras::Reader::kPlayerScan);
    Expect(
        refused &&
            refused->write == "unset HM_RINK_ONNX_MODEL: a model that is named by hand has no name a record can hold",
        "what to do instead is to take the variable out");
  }
  // The same with the file there, under the very name the game's record holds: the variable names the
  // store's own file. The library's reader finds that file and would give its name, which is the record's;
  // the gathering gives a model that is named by hand no name, so the roles are found again all the same.
  {
    const fs::path stores = fs::path(std::getenv("HM_NATIVE_MODEL_DIR")) / model;
    setenv("HM_RINK_ONNX_MODEL", stores.c_str(), 1);
    const auto found = st::rink_model_path();
    Expect(
        found.ok() && found->filename().string() == model,
        "the library finds the model the variable names, under the record's name");
    Expect(
        cameras::RecordedRinkModel().empty(), "a model that is named by hand is given no name, its file there or not");
    const auto seen = See("cams");
    FoundAgain(
        seen,
        "the rink model is named by hand (HM_RINK_ONNX_MODEL), and a record of the cameras holds the name the models' "
        "store gives it",
        "a rink model named by hand whose file is the store's own, under the record's name");
    Expect(seen.model_named_by_hand, "and the answer says that it is named by hand");
    const auto refused = cameras::ReadsCamerasFoundAgain(seen, "cams", cameras::Reader::kDetectionBenchmark);
    Expect(
        refused &&
            refused->what ==
                "a detection benchmark of a game whose cameras the application would find again first (cams: the rink "
                "model is named by hand (HM_RINK_ONNX_MODEL), and a record of the cameras holds the name the models' "
                "store gives it)" &&
            refused->write == "unset HM_RINK_ONNX_MODEL: a model that is named by hand has no name a record can hold",
        "the reason and the advice of a model that is named by hand");
  }
  unsetenv("HM_RINK_ONNX_MODEL");
  const std::string models = std::getenv("HM_NATIVE_MODEL_DIR");
  setenv("HM_NATIVE_MODEL_DIR", (tree.root / "no-models").c_str(), 1);
  {
    const auto seen = See("cams");
    const std::string begins =
        "the rink model the record of the cameras names is not on this host (Missing native "
        "calibration model ";
    Expect(
        seen.found_again && !seen.model_named_by_hand && seen.why.compare(0, begins.size(), begins) == 0,
        "a rink model that is not on the host: " + seen.why);
  }
  setenv("HM_NATIVE_MODEL_DIR", models.c_str(), 1);
  Kept(See("cams"), "the model on the host again");

  // THE THREE LINES that read saved cameras, by the game's name, with what to do instead; and nothing for
  // roles that are kept.
  With(
      game,
      [](YAML::Node saved) { saved["game"]["stitching"].remove("source_identity"); },
      [&] {
        const auto seen = See("cams");
        const std::string of =
            std::string(" of a game whose cameras the application would find again first (cams: ") + kNoRecord + ")";
        const std::string play =
            "play cams once on the panorama's line or into the sink that discards: the application then infers the "
            "roles, synchronizes the cameras and records what it found";
        for (const auto& [reader, line] :
             {std::pair{cameras::Reader::kDetectionBenchmark, "a detection benchmark"},
              std::pair{cameras::Reader::kPlayerScan, "a player scan"},
              std::pair{cameras::Reader::kMaterialization, "a materialization"}}) {
          const auto refused = cameras::ReadsCamerasFoundAgain(seen, "cams", reader);
          Expect(
              refused && refused->what == line + of && refused->write == play,
              std::string(line) +
                  " of such a game: " + (refused ? refused->what + ": " + refused->write : "(nothing)"));
        }
      });
  Expect(
      !cameras::ReadsCamerasFoundAgain(See("cams"), "cams", cameras::Reader::kPlayerScan),
      "a line that reads saved cameras is taken where they are kept");
}

void TestRecordingsInTheRoot(const Tree& tree, const std::string& model) {
  // Recordings that name their side are never inferred: the fixture's own game.
  Kept(See("game"), "a game whose recordings name their side");
  // Two cameras in the root, by their vendor's names: the roles expire only while the calibration is
  // stale from its input.
  Game game = MakeGame(tree, "root", "GX010002.MP4", "GX010001.MP4");
  Kept(See("root"), "a game of two cameras in its root, with no record");
  const auto stale = [](YAML::Node saved) {
    saved["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    saved["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
  };
  With(game, stale, [&] { FoundAgain(See("root"), kNoRecord, "the same game, stale from its input"); });
  With(
      game,
      [&](YAML::Node saved) {
        stale(saved);
        saved["game"]["stitching"]["source_identity"] = Record(game, "audio", model);
      },
      [&] { Kept(See("root"), "stale from its input, with a record that describes it"); });
  With(
      game,
      [](YAML::Node saved) {
        saved["hstream_ui"]["stitching_calibration"]["status"] = "pending";
        saved["hstream_ui"]["stitching_calibration"]["stale_from"] = "features";
      },
      [&] { Kept(See("root"), "the same game, stale from its features"); });
}

// What a Stitching Experiments candidate is to the question: a game the experiments' own backend makes
// of the selected game, with the recordings linked under their own names and the settings copied.
void TestACandidate(const Tree& tree, const std::string& model) {
  Game game = MakeGame(tree, "selected", "cam2/GX010002.MP4", "cam1/GX010001.MP4");
  game.saved["game"]["stitching"]["source_identity"] = Record(game, "audio", model);
  Write(game.settings, game.saved);
  Kept(See("selected"), "the selected game's roles are kept");
  const fs::path experiments = tree.root / "experiments";
  const auto under_the_experiments = [&](const std::function<void()>& ask) {
    setenv("HM_GAME_DIR", experiments.c_str(), 1);
    ask();
    setenv("HM_GAME_DIR", tree.games.c_str(), 1);
  };
  const auto made = [&](int sequence) {
    const auto workspace =
        CreateStitchingExperimentWorkspace(game.directory, experiments, {100, 2, "00:00:00"}, sequence);
    if (!workspace.ok()) {
      std::cout << "FAILED: a candidate is made: " << workspace.status().ToString() << std::endl;
      std::exit(1);
    }
    return *workspace;
  };
  // A candidate of a game whose roles were inferred: the backend makes them the desktop's own, so they
  // do not expire in the candidate, whatever its record then answers.
  const auto candidate = made(1);
  {
    const YAML::Node settings = YAML::LoadFile((candidate.game_directory / "_hockeymon" / "config.yaml").string());
    const auto roles = hm::get_node(settings, "hstream_ui.video_roles.left");
    Expect(
        roles && roles->IsSequence() && roles->size() == 1 && (*roles)[0].as<std::string>() == "cam2/GX010002.MP4",
        "a candidate's inferred roles are made the desktop's own");
    Expect(
        fs::is_symlink(candidate.game_directory / "cam1" / "GX010001.MP4") &&
            !fs::is_symlink(candidate.game_directory / "cam1"),
        "a candidate's recordings are links under their own names, in a camera's directory of its own");
  }
  under_the_experiments([&] {
    Kept(See(candidate.game_id), "a candidate of a game whose record describes it");
    Kept(See(candidate.game_id, {"stitching.sync_method=imu"}), "the candidate under another method");
  });
  // The selected game's roles expire, by a layer; the candidate's do not.
  WithTheAccount(tree, "stitching: {sync_method: imu}", [&] {
    Expect(See("selected").found_again, "the selected game's roles expire under another method");
    under_the_experiments([&] { Kept(See(candidate.game_id), "and its candidate's do not"); });
  });
  setenv("HM_RINK_ONNX_MODEL", "/a/model/by/hand.onnx", 1);
  under_the_experiments([&] { Kept(See(candidate.game_id), "nor under a rink model that is named by hand"); });
  unsetenv("HM_RINK_ONNX_MODEL");
  // A candidate of a game without a record keeps its roles too: they are the desktop's own in it.
  With(
      game,
      [](YAML::Node saved) { saved["game"]["stitching"].remove("source_identity"); },
      [&] {
        Expect(See("selected").found_again, "the selected game without a record");
        const auto unrecorded = made(2);
        under_the_experiments([&] { Kept(See(unrecorded.game_id), "a candidate of a game without a record"); });
      });
  // A candidate of a game whose input stage is stale is not given the roles as the desktop's own: its solve
  // infers them, and until then the record answers as it does for the game.
  With(
      game,
      [](YAML::Node saved) {
        saved["hstream_ui"]["stitching_calibration"]["status"] = "pending";
        saved["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
      },
      [&] {
        const auto stale = made(3);
        const YAML::Node settings = YAML::LoadFile((stale.game_directory / "_hockeymon" / "config.yaml").string());
        Expect(
            !hm::get_node(settings, "hstream_ui.video_roles.left"),
            "a candidate of a game that is stale from its input keeps the roles as inferred ones");
        under_the_experiments([&] {
          Kept(See(stale.game_id), "such a candidate, whose record describes it");
          Expect(
              See(stale.game_id, {"stitching.sync_method=imu"}).found_again,
              "such a candidate under another method: its roles expire, as the game's do");
        });
      });
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "expected the baseline, the application's file, the camera's and an inference file" << std::endl;
    return 2;
  }
  const Tree tree = MakeTree("amd-camera-roles", argv + 1);
  // The models' store of the test: the rink model under the name the store gives it, which the library
  // says where the model is not there.
  unsetenv("HM_RINK_ONNX_MODEL");
  const fs::path models = tree.root / "models";
  fs::create_directories(models);
  setenv("HM_NATIVE_MODEL_DIR", models.c_str(), 1);
  const auto missing = st::rink_model_path();
  const std::string words(missing.status().message());
  const std::string before = "Missing native calibration model " + models.string() + "/";
  const size_t ends = words.find(';');
  if (missing.ok() || words.compare(0, before.size(), before) != 0 || ends == std::string::npos) {
    std::cout << "FAILED: the library names the rink model it misses: " << words << std::endl;
    return 1;
  }
  const std::string model = words.substr(before.size(), ends - before.size());
  std::ofstream(models / model) << "a model";
  Expect(
      cameras::RecordedRinkModel() == model && !model.empty(), "the model's name is its file's in the store: " + model);

  TestCameraDirectories(tree, model);
  TestRecordingsInTheRoot(tree, model);
  TestACandidate(tree, model);
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
