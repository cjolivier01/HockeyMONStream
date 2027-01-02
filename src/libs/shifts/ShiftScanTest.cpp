// The scan on a made-up run: a telemetry database written from the recording library's schema, an archive's
// index made by hand, pictures drawn by formula with a pattern in each tracked box, and a reader of the
// pattern. Picture n is sample n + 1; a box lands on its pattern; the first instant before a camera row is
// skipped without a warning and a later one with one; reads where the run drew are marked; every refusal
// before a picture is read; the grid at 59.94 and at 29.97 frames a second; a stopped scan goes on to the
// evidence an unbroken one writes; and which files a scan of a game reads.
#include "hstream/src/libs/shifts/ShiftScan.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/shifts/ShiftColour.h"
#include "hstream/src/libs/shifts/ShiftNumbersRead.h"
#include "src/libs/shifts/testdata/ShiftScanGame.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

constexpr char kBaseline[] = R"yaml(
shifts:
  scan:
    routes: [program_4k, program]
    minimum_look_interval_ms: 250
    warn_below_looks_per_second: 1.9
    refuse_below_looks_per_second: 0.75
    bands:
      torso: [0.15, 0.85, 0.15, 0.50]
      band: [0.20, 0.80, 0.17, 0.42]
    gate:
      model: gate-v1
      share: 0.5
    batch: 8
    cpu_fraction: 0.5
    maximum_threads: 8
    summary_confidence: 0.65
  play:
    model: play-v1
)yaml";
constexpr char kReaderHash[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr int kWidth = 640, kHeight = 360;

ScanSettings Settings() {
  return *ResolveScanSettings(YAML::Load(kBaseline));
}
PlaySettings Play() {
  return *ResolvePlaySettings(YAML::Load(kBaseline));
}

// Every `step`th picture from 0 up to `pictures`.
std::vector<uint32_t> Every(int step, int pictures) {
  std::vector<uint32_t> sync;
  for (int picture = 0; picture < pictures; picture += step)
    sync.push_back(static_cast<uint32_t>(picture));
  return sync;
}

// The made-up run at 30 frames a second with its archive: two pictures fewer than samples, a key picture
// every fifteenth.
struct Game {
  MadeUpRun run;
  fs::path database;
  ArchiveLooks archive;
  ScanSources sources;
};
Game MakeGame(const fs::path& root, const std::string& name, MadeUpRun run) {
  Game game;
  if (run.launch.empty())
    run.launch = MadeUpLaunch();
  game.run = run;
  game.database = root / (name + "_telemetry-3.db");
  WriteRunDatabase(game.database, run);
  game.archive = MadeUpLooks(MadeUpIndex(run.samples - 2, 30000, 1000, Every(15, run.samples - 2), kWidth, kHeight));
  game.sources.game_id = "game-a";
  game.sources.database = game.database;
  game.sources.archive = root / (name + "-program_4k_output-with-audio-3.mp4");
  game.sources.archive_route = "program_4k";
  game.sources.pairing = "name";
  game.sources.origin.ns = 171000000000;
  game.sources.origin.source = "launch.start-time-ns";
  return game;
}

absl::StatusOr<ScanPlan> Plan(
    const Game& game,
    const ScanSettings& settings = Settings(),
    const std::function<bool()>& cancelled = {}) {
  auto run = RunReader::Open(game.database, "");
  if (!run.ok())
    return run.status();
  return PlanScan(game.sources, **run, game.archive, settings, Play(), kReaderHash, {}, cancelled);
}

void PlanRefused(const Game& game, const std::string& message, const std::string& what) {
  const auto plan = Plan(game);
  Check(
      absl::IsFailedPrecondition(plan.status()) && plan.status().message() == message,
      what + ": " + std::string(plan.status().message()));
}

// A look's box in the picture, by the test's own arithmetic.
PictureBox Mapped(const MadeUpRun& run, int sample, const CanvasBox& box) {
  const CanvasBox view = run.camera(sample);
  return {
      (box.left - view.left) * kWidth / view.width,
      (box.top - view.top) * kHeight / view.height,
      box.width * kWidth / view.width,
      box.height * kHeight / view.height};
}

void Plans(const fs::path& root) {
  MadeUpRun run;
  run.samples_without_camera = {46}; // picture 45, the fourth instant
  const Game game = MakeGame(root, "game-a", run);
  const auto plan = Plan(game);
  Check(plan.ok(), "the made-up run is planned: " + std::string(plan.status().message()));
  if (!plan.ok())
    return;
  const size_t instants = (run.samples - 2 + 14) / 15;
  Check(
      plan->instants.size() == instants && plan->looks.size() == instants * 9,
      "an instant a key picture, nine looks each");
  Check(plan->picture_width == kWidth && plan->picture_height == kHeight, "the picture's size is the archive's");
  bool numbered = true, boxes = true, shares = true;
  for (size_t k = 0; k < plan->instants.size(); ++k) {
    const PlannedInstant& instant = plan->instants[k];
    const int sample = static_cast<int>(k) * 15 + 1;
    // Picture n is sample n + 1.
    numbered = numbered && instant.frame == sample - 1 && instant.sample_id == sample &&
        instant.pts_ns == run.pts_ns(sample) && instant.archive_pts_ns == run.pts_ns(sample) &&
        instant.first_look == k * 9 && instant.looks == 9 && instant.placed == run.has_camera(sample) &&
        instant.has_camera == run.has_camera(sample) && instant.angle_deg == 0;
    for (int place = 0; place < 9; ++place) {
      const PlannedLook& look = plan->looks[k * 9 + static_cast<size_t>(place)];
      const CanvasBox box = place == 8 ? run.marker(sample) : run.skater(place, sample);
      boxes = boxes && look.look.track_id == (place == 8 ? run.marker_id(sample) : run.skater_id(place)) &&
          look.look.box.left == box.left && look.look.box.height == box.height;
      if (!instant.placed) {
        shares = shares && look.source_height == 0 && look.inside_box == 0 && look.in_torso == 0 && look.box.width == 0;
        continue;
      }
      // The Program rectangle: the box moved by the camera's corner and scaled to the picture.
      const PictureBox wanted = Mapped(run, sample, box);
      boxes = boxes && std::fabs(look.box.left - wanted.left) < 1e-9 && std::fabs(look.box.top - wanted.top) < 1e-9 &&
          std::fabs(look.box.width - wanted.width) < 1e-9 && std::fabs(look.box.height - wanted.height) < 1e-9;
      shares = shares && look.source_height == static_cast<float>(look.box.height) &&
          look.inside_box == static_cast<float>(InsideShare(look.box, kWidth, kHeight, kWholeBox)) &&
          look.in_torso == static_cast<float>(InsideShare(look.box, kWidth, kHeight, kTorso));
    }
  }
  Check(numbered, "picture n is sample n + 1, with the sample's time and the picture's");
  Check(boxes, "each look is its sample's box, in the Program rectangle");
  Check(shares, "with its height in the picture and its shares inside, and none of them without a camera");

  // The gate: the share of the looks with the best scores, by the scores the test takes itself.
  std::vector<double> scores;
  for (size_t k = 0; k < plan->instants.size(); ++k) {
    std::vector<GateLook> looks;
    for (size_t i = 0; i < 9; ++i) {
      const PlannedLook& look = plan->looks[k * 9 + i];
      looks.push_back(
          {look.look.box,
           look.look.velocity.x,
           look.look.velocity.y,
           look.look.velocity.speed_heights,
           look.source_height,
           look.look.score,
           look.in_torso});
    }
    std::vector<double> inputs(9 * kGateInputs);
    GateInputs(looks.data(), 9, inputs.data());
    for (size_t i = 0; i < 9; ++i)
      scores.push_back(GateScore(*LoadGateModel("gate-v1"), inputs.data() + i * kGateInputs));
  }
  const double threshold = GateThreshold(scores, 0.5);
  bool gated = plan->gate_threshold == threshold;
  int64_t read = 0;
  for (size_t i = 0; i < plan->looks.size(); ++i) {
    gated = gated && plan->looks[i].read == !(scores[i] < threshold);
    read += plan->looks[i].read;
  }
  Check(gated, "a look is read where its score is the whole run's threshold or above");
  Check(
      plan->looks_read == read && read * 2 >= static_cast<int64_t>(plan->looks.size()) &&
          read < static_cast<int64_t>(plan->looks.size()) * 3 / 4,
      "which is half of the looks, and those of one score with the last: " + std::to_string(read) + " of " +
          std::to_string(plan->looks.size()));

  // The binding, row by row.
  const EvidenceMeta& binding = plan->binding;
  const auto bound = [&](const char* key, const std::string& value) {
    const auto found = binding.find(key);
    Check(
        found != binding.end() && found->second == value,
        std::string("bound to ") + key + " = " + value + ": " +
            (found == binding.end() ? "no such row" : found->second));
  };
  struct stat status {};
  ::stat(game.database.c_str(), &status);
  bound("run.id", run.run_id);
  bound("game.id", "game-a");
  bound("database.name", "game-a_telemetry-3.db");
  bound("database.size", std::to_string(status.st_size));
  bound("run.samples", "1801");
  bound("run.frame_period_ns", "33333333");
  bound("canvas.width", "4000");
  bound("canvas.height", "1200");
  bound("archive.name", "game-a-program_4k_output-with-audio-3.mp4");
  bound("archive.size", "0");
  bound("archive.frames", "1799");
  bound("archive.route", "program_4k");
  bound("archive.width", "640");
  bound("archive.height", "360");
  bound("archive.pairing", "name");
  bound("origin.ns", "171000000000");
  bound("origin.source", "launch.start-time-ns");
  bound("offset.left_ns", "18227309");
  bound("offset.right_ns", "0");
  bound("reader.stock", kReaderHash);
  bound("band.torso", "0.15 0.85 0.15 0.5");
  bound("band.band", "0.2 0.8 0.17 0.42");
  bound("settings.sha256", ScanSettingsHash(Settings(), Play()));
  bound("scanner.version", "scan-1");
  bound("play.model", "play-v1");
  bound("gate.model", "gate-v1");
  bound("gate.share", "0.5");
  const std::string keys =
      "; output=1280x720 show-scoreboard=1 display=real position=upper-left scoreboard-scale=1.0 "
      "scoreboard-projected-width=%10 scoreboard-projected-height=%20 team-name-bytes=24 team-icon=1";
  bound(
      "overlay.brand",
      NumberText((1280 - 350.9 - 1) / 1280) + " " + NumberText((720 - 111.0 - 1) / 720) + " " +
          NumberText((1280 - 31.9 + 1) / 1280) + " 1" + keys);
  bound("overlay.scoreboard", "0 0 " + NumberText((128 + 1.0) / 1280) + " " + NumberText((144 + 1.0) / 720) + keys);
  Check(
      binding.count("colour.columns") == 1 &&
          binding.at("colour.columns").rfind("chest_L_mean chest_L_median ", 0) == 0,
      "the colour's column names");
  Check(binding.size() == 30, "and to nothing else: " + std::to_string(binding.size()) + " rows");

  // What it found: the first instant lies before the first camera row and is no warning; a later one is.
  const auto noted = [&](const char* key, const std::string& value) {
    const auto found = plan->notes.find(key);
    Check(
        found != plan->notes.end() && found->second == value,
        std::string("notes ") + key + " = " + value + ": " +
            (found == plan->notes.end() ? "no such row" : found->second));
  };
  noted("instants.before_camera", "1");
  noted("instants.skipped", "1");
  noted("rotation.largest_deg", "0");
  noted("looks_per_second", "2");
  noted("gate.threshold", NumberText(threshold));
  noted("looks.read", std::to_string(read));
  noted("play.rate_unfitted", "1");
  Check(plan->notes.size() == 7, "and nothing else: " + std::to_string(plan->notes.size()) + " rows");
  Check(
      plan->warnings ==
          std::vector<std::string>(
              {"1 instants after the run's first camera row have no Program camera or no rotation: their tracked boxes "
               "have no place in the picture and are not read",
               "the run's frame rate is not the one the play model was fitted on: its ten-a-second grid falls between "
               "samples, the nearest are taken, and the play is an estimate of unknown quality"}),
      "it warns of the later instant and of the frame rate, and of nothing else: " +
          std::to_string(plan->warnings.size()));
  Check(
      !plan->tracks.empty() && plan->tracks.front().sample_id == 1 && plan->tracks.size() % 9 == 0, "the grid's boxes");
  Check(plan->estimated_bytes > plan->looks.size() * 400, "an estimate of the evidence's size");
  Check(plan->overlays.size() == 2 && plan->bands.size() == 2, "two rectangles and two bands");

  // An archive with a key picture every twentieth: fewer looks than the warning's rate.
  {
    Game slow = game;
    slow.archive = MadeUpLooks(MadeUpIndex(run.samples - 2, 30000, 1000, Every(20, run.samples - 2), kWidth, kHeight));
    const auto slower = Plan(slow);
    Check(slower.ok(), "an archive of 1.5 looks a second is planned");
    bool warned = false;
    for (const std::string& warning : slower.ok() ? slower->warnings : std::vector<std::string>())
      warned = warned ||
          warning ==
              "the archive gives 1.50 looks a second, fewer than 1.90 (shifts.scan.warn_below_looks_per_second): with "
              "half the looks of an archive that has a key picture twice a second, a solver's score was 3 to 4 points "
              "lower";
    Check(warned, "with a warning that says what it costs");
  }

  // ---- Refused before a picture is read.
  {
    MadeUpRun drew = run;
    drew.launch = Replaced(MadeUpLaunch(), "plot-player-tracking: 0", "plot-player-tracking: 1");
    Game drawn = MakeGame(root, "drew", drew);
    PlanRefused(
        drawn,
        "the run drew into its own picture: boxes on the tracked players (plot-player-tracking). Digits drawn there "
        "would "
        "be read as sweater numbers; --allow-drawn-picture scans the run all the same",
        "a launch that drew on its players");
    drawn.sources.allow_drawn_picture = true;
    const auto allowed = Plan(drawn);
    Check(
        allowed.ok() && allowed->notes.count("allowed.drawn_picture") == 1 &&
            allowed->notes.at("allowed.drawn_picture") == "1",
        "is scanned on a person's word, which the evidence records");
    bool warned = false;
    for (const std::string& warning : allowed.ok() ? allowed->warnings : std::vector<std::string>())
      warned = warned ||
          warning ==
              "the run drew into its own picture (boxes on the tracked players (plot-player-tracking)) and is scanned "
              "on "
              "a person's word";
    Check(warned, "with a warning");
    Game undrawn = game;
    undrawn.sources.allow_drawn_picture = true;
    const auto plain = Plan(undrawn);
    Check(
        plain.ok() && plain->notes.count("allowed.drawn_picture") == 0,
        "the word alone, for a run that drew nothing, records nothing");

    // Two things drawn are both named: the players' boxes, and what the play tracker's own show puts into the
    // panorama the Program picture is cut from.
    const std::string stitcher = "    hmstitcher:\n";
    MadeUpRun twice = run;
    twice.launch = Replaced(
        Replaced(MadeUpLaunch(), "plot-player-tracking: 0", "plot-player-tracking: 1"),
        stitcher,
        "    ds-playtracker:\n      show: 1\n      draw: 1\n" + stitcher);
    Game drawn_twice = MakeGame(root, "drew-twice", twice);
    PlanRefused(
        drawn_twice,
        "the run drew into its own picture: boxes on the tracked players (plot-player-tracking); whatever drawing "
        "the frames carried, which the play tracker's own show puts into the panorama (ds-playtracker.show). Digits "
        "drawn there would be read as sweater numbers; --allow-drawn-picture scans the run all the same",
        "a launch that drew two things");
    drawn_twice.sources.allow_drawn_picture = true;
    const auto allowed_twice = Plan(drawn_twice);
    bool warned_twice = false;
    for (const std::string& warning : allowed_twice.ok() ? allowed_twice->warnings : std::vector<std::string>())
      warned_twice = warned_twice ||
          warning ==
              "the run drew into its own picture (boxes on the tracked players (plot-player-tracking); whatever "
              "drawing the frames carried, which the play tracker's own show puts into the panorama "
              "(ds-playtracker.show)) and is scanned on a person's word";
    Check(warned_twice, "and its warning names both");
    // The play tracker's show alone is refused by its name.
    MadeUpRun shown = run;
    shown.launch = Replaced(MadeUpLaunch(), stitcher, "    ds-playtracker:\n      show: 1\n" + stitcher);
    PlanRefused(
        MakeGame(root, "shown", shown),
        "the run drew into its own picture: whatever drawing the frames carried, which the play tracker's own show "
        "puts into the panorama (ds-playtracker.show). Digits drawn there would be read as sweater numbers; "
        "--allow-drawn-picture scans the run all the same",
        "a launch whose play tracker drew into the panorama");
    // The cropper's switch for the play tracker's marks is the switch of the cropper's own window, and the play
    // tracker's draw attaches its drawing to the frames: with neither is anything in the Program picture, and
    // such a run is planned as one that drew nothing.
    MadeUpRun window = run;
    window.launch = Replaced(
        Replaced(MadeUpLaunch(), "plot-play-tracking: 0", "plot-play-tracking: 1"),
        stitcher,
        "    ds-playtracker:\n      show: 0\n      draw: 1\n" + stitcher);
    const auto windowed = Plan(MakeGame(root, "window", window));
    Check(
        windowed.ok() && windowed->notes.count("allowed.drawn_picture") == 0,
        "a launch with the marks in the cropper's own window alone is planned, and nothing is allowed: " +
            std::string(windowed.status().message()));
    for (const std::string& warning : windowed.ok() ? windowed->warnings : std::vector<std::string>())
      Check(warning.find("drew") == std::string::npos, "and no warning says that it drew: " + warning);

    MadeUpRun map = run;
    map.launch = MadeUpLaunch("  output:\n    rink-map:\n      enable: true\n");
    PlanRefused(
        MakeGame(root, "map", map),
        "the run drew into its own picture: a rink map burnt into the picture (output.rink-map.enable). Digits drawn "
        "there "
        "would be read as sweater numbers; --allow-drawn-picture scans the run all the same",
        "a rink map burnt in");
    MadeUpRun uncropped = run;
    uncropped.launch = Replaced(MadeUpLaunch(), "no-crop: 0", "no-crop: 1");
    Game no_crop = MakeGame(root, "no-crop", uncropped);
    no_crop.sources.allow_drawn_picture = true;
    PlanRefused(
        no_crop,
        "the run was launched without the Program crop (no-crop): its Program picture is the whole canvas, turned, and "
        "no picture has been read through that mapping yet",
        "a run without the Program crop, whatever a person allows");
    // A cropper that was handed its private settings as one text: the text stands in place of the private
    // settings made from the section's keys, the crop's and the scoreboard's among them, and a scan does not
    // read it. Such a run is refused with a person's word and without it, although the section's own keys say
    // that it was cropped and drew nothing.
    MadeUpRun one_text = run;
    one_text.launch = Replaced(
        MadeUpLaunch(),
        "      no-crop: 0\n",
        "      no-crop: 0\n      properties:\n        plugin-private-config: show=0;no-crop=1;show-scoreboard=1\n");
    Game as_text = MakeGame(root, "one-text", one_text);
    const std::string unread =
        "the run's cropper was handed its settings as one text (properties.plugin-private-config), which a scan does "
        "not read: nothing says whether the Program picture was cropped, whether the players' boxes were drawn into "
        "it or where its scoreboard stood";
    PlanRefused(as_text, unread, "a cropper whose settings are one text");
    as_text.sources.allow_drawn_picture = true;
    PlanRefused(as_text, unread, "a cropper whose settings are one text, whatever a person allows");

    // A launch as the AMD launcher archives it: the settings as its layers were merged, and the layers. What
    // its cropper was handed that launcher resolved when it started, so the canonical switches say what the
    // run drew and whether it was cropped, and the canonical keys where its scoreboard stood.
    const std::string merged =
        "schema: hstream-run-configuration-v1\n"
        "launch:\n"
        "  start-time-ns: 171000000000\n"
        "input-layers:\n"
        "  defaults:\n"
        "    plot:\n"
        "      plot_individual_player_tracking: false\n"
        "resolved:\n"
        "  plot:\n"
        "    debug_play_tracker: false\n"
        "    plot_individual_player_tracking: false\n"
        "    plot_moving_boxes: false\n"
        "  apply_camera:\n"
        "    crop_output_image: true\n"
        "  rink:\n"
        "    scoreboard:\n"
        "      position: upper-right\n"
        "      projected_height: \"%20\"\n"
        "      projected_width: \"%10\"\n"
        "      scoreboard_scale: 2.0\n"
        "  pipeline:\n"
        "    hmplaycropper:\n"
        "      show-scoreboard: 1\n"
        "    hmstitcher:\n"
        "      left-frame-offset-ns: \"18227309\"\n"
        "      right-frame-offset-ns: \"0\"\n";
    MadeUpRun amd = run;
    amd.launch = merged;
    const auto undrawn_amd = Plan(MakeGame(root, "amd", amd));
    Check(
        undrawn_amd.ok(),
        "an AMD launcher's launch that drew nothing is planned: " + std::string(undrawn_amd.status().message()));
    // The scoreboard of a fifth by two fifths of the picture, at the upper right, and a pixel more on each
    // side; the output's size is the picture's own.
    const std::string board = NumberText((640 - 128 - 1.0) / 640) + " 0 1 " + NumberText((144 + 1.0) / 360) +
        "; output=unstated show-scoreboard=1 display=real position=upper-right scoreboard-scale=2.0 "
        "scoreboard-projected-width=%10 scoreboard-projected-height=%20 team-name-bytes=24 team-icon=1";
    Check(
        undrawn_amd.ok() && undrawn_amd->binding.count("overlay.scoreboard") == 1 &&
            undrawn_amd->binding.at("overlay.scoreboard") == board &&
            undrawn_amd->binding.at("offset.left_ns") == "18227309",
        "with its scoreboard from the canonical keys: " +
            (undrawn_amd.ok() && undrawn_amd->binding.count("overlay.scoreboard")
                 ? undrawn_amd->binding.at("overlay.scoreboard")
                 : ""));
    amd.launch = Replaced(
        merged,
        "debug_play_tracker: false\n    plot_individual_player_tracking: false",
        "debug_play_tracker: false\n    plot_individual_player_tracking: true");
    PlanRefused(
        MakeGame(root, "amd-drew", amd),
        "the run drew into its own picture: boxes on the tracked players (plot.plot_individual_player_tracking). "
        "Digits drawn there would be read as sweater numbers; --allow-drawn-picture scans the run all the same",
        "an AMD launcher's launch that drew by a canonical switch");
    // The switch for the play tracker's marks, and a play tracker's show that the document states: that
    // launcher gives neither element a show, so neither put anything into the picture.
    amd.launch = Replaced(
        Replaced(merged, "plot_moving_boxes: false", "plot_moving_boxes: true"),
        "    hmstitcher:\n",
        "    ds-playtracker:\n      show: 1\n    hmstitcher:\n");
    const auto marked_amd = Plan(MakeGame(root, "amd-marks", amd));
    Check(
        marked_amd.ok() && marked_amd->notes.count("allowed.drawn_picture") == 0,
        "an AMD launcher's launch with the moving boxes switch on is planned as one that drew nothing: " +
            std::string(marked_amd.status().message()));
    amd.launch = Replaced(merged, "crop_output_image: true", "crop_output_image: false");
    Game amd_whole = MakeGame(root, "amd-whole", amd);
    amd_whole.sources.allow_drawn_picture = true;
    PlanRefused(
        amd_whole,
        "the run was launched without the Program crop (apply_camera.crop_output_image): its Program picture is the "
        "whole canvas, turned, and no picture has been read through that mapping yet",
        "an AMD launcher's launch without the Program crop, whatever a person allows");
  }
  {
    // A run in which nobody moves has no play to find.
    MadeUpRun still = run;
    still.nobody_moves = true;
    PlanRefused(
        MakeGame(root, "still", still),
        "the run's play cannot be found: Nobody moves at any sample of this run: play cannot be estimated",
        "a run in which nobody moves");
  }
  {
    // Skaters who also move down the picture and up again, and two cameras without a size: the gate takes a
    // look's speed down the picture as the plan has it, and a camera row without a width or without a height
    // gives its instant no place.
    const Game falling = MakeGame(root, "falling", run);
    {
      sqlite3* db = nullptr;
      sqlite3_open(falling.database.c_str(), &db);
      Sql(db,
          "UPDATE tracks SET top = top + 2 * (sample_id % 45) WHERE tracking_id IN ('11','13','15','17'); "
          "UPDATE cameras SET width=0 WHERE sample_id=61 AND role='program'; "
          "UPDATE cameras SET height=0 WHERE sample_id=76 AND role='program'");
      sqlite3_close(db);
    }
    const auto fell = Plan(falling);
    Check(fell.ok(), "a run whose skaters move down the picture is planned: " + std::string(fell.status().message()));
    if (fell.ok()) {
      std::vector<double> own;
      bool down = false, up = false;
      for (size_t k = 0; k < fell->instants.size(); ++k) {
        std::vector<GateLook> looks;
        for (size_t i = 0; i < 9; ++i) {
          const PlannedLook& look = fell->looks[k * 9 + i];
          down = down || look.look.velocity.y > 1;
          up = up || look.look.velocity.y < -1;
          looks.push_back(
              {look.look.box,
               look.look.velocity.x,
               look.look.velocity.y,
               look.look.velocity.speed_heights,
               look.source_height,
               look.look.score,
               look.in_torso});
        }
        std::vector<double> inputs(9 * kGateInputs);
        GateInputs(looks.data(), 9, inputs.data());
        for (size_t i = 0; i < 9; ++i)
          own.push_back(GateScore(*LoadGateModel("gate-v1"), inputs.data() + i * kGateInputs));
      }
      const double own_threshold = GateThreshold(own, 0.5);
      bool gated = fell->gate_threshold == own_threshold;
      for (size_t i = 0; i < fell->looks.size(); ++i)
        gated = gated && fell->looks[i].read == !(own[i] < own_threshold);
      Check(down && up && gated, "the gate takes each look's speed down the picture, and up it");
      Check(
          fell->instants[4].has_camera && !fell->instants[4].placed && fell->instants[5].has_camera &&
              !fell->instants[5].placed && fell->notes.at("instants.skipped") == "3",
          "a camera without a width, and one without a height, give their instants no place: " +
              fell->notes.at("instants.skipped") + " skipped");
    }
  }
  {
    // A Program picture that is turned: each instant's angle is the edge's rotation scaled by where the camera
    // looks, the boxes are mapped for it, and the plan says how far the picture was turned at most.
    MadeUpRun turned = run;
    turned.edge_left = 2.0;
    turned.edge_right = -1.5;
    const auto turning = Plan(MakeGame(root, "turned", turned));
    Check(turning.ok(), "a run whose Program picture is turned is planned: " + std::string(turning.status().message()));
    if (turning.ok()) {
      double largest = 0;
      bool angles = true, mapped = true;
      for (size_t k = 0; k < turning->instants.size(); ++k) {
        const PlannedInstant& instant = turning->instants[k];
        const int sample = static_cast<int>(k) * 15 + 1;
        if (!turned.has_camera(sample))
          continue;
        const CanvasBox view = turned.camera(sample);
        const double angle = ProgramAngleDeg(view, turned.canvas_width, turned.edge_left, turned.edge_right);
        largest = std::max(largest, std::fabs(angle));
        angles = angles && instant.angle_deg == angle && angle != 0;
        const PictureBox box = MapToPicture(
            turned.skater(2, sample),
            view,
            kWidth,
            kHeight,
            angle,
            turned.canvas_width,
            turned.canvas_height,
            turned.edge_left,
            turned.edge_right);
        const PlannedLook& look = turning->looks[instant.first_look + 2];
        mapped = mapped && look.box.left == box.left && look.box.top == box.top && look.box.width == box.width &&
            look.box.height == box.height;
      }
      Check(angles && largest > 0.5, "each instant has the angle of where its camera looks: " + NumberText(largest));
      Check(mapped, "and its boxes are mapped through that angle");
      Check(
          turning->notes.count("rotation.largest_deg") == 1 &&
              turning->notes.at("rotation.largest_deg") == NumberText(largest),
          "the largest angle is noted");
      char degrees[32];
      std::snprintf(degrees, sizeof degrees, "%.2f", largest);
      bool warned = false;
      for (const std::string& warning : turning->warnings)
        warned = warned ||
            warning ==
                std::string("the Program picture is turned by up to ") + degrees +
                    " degrees at instants of this run: the boxes are mapped for it, and no reader was measured on a "
                    "turned picture";
      Check(warned, "with a warning that no reader was measured on a turned picture");
    }
  }
  {
    // What a launch states of its recordings and of its detector is bound: each chapter's start by the chapter's
    // file name, each camera's first chapter, the detector's label file and its count of classes. A BF16
    // detector is noted and warned of. A chapter whose name is longer than a key may be has no row, and neither
    // has one whose start is longer than a value may be.
    MadeUpRun stated = run;
    const std::string long_name(130, 'x'), long_start(65537, '7');
    stated.launch = MadeUpLaunch(
        "    primary-gie:\n"
        "      config-file: /configs/config_infer_yolov8s_hockey_bf16.yaml\n"
        "  stitching:\n"
        "    input_start_times:\n"
        "      /videos/left/GX010001.MP4: \"00:00:05\"\n"
        "      /videos/right/GX020001.MP4: 3.25\n"
        "      /videos/" +
        long_name +
        ".MP4: \"1\"\n"
        "      /videos/left/GX010003.MP4: \"" +
        long_start +
        "\"\n"
        "  game:\n"
        "    videos:\n"
        "      left: [/videos/left/GX010001.MP4, /videos/left/GX010002.MP4]\n"
        "      right: [/videos/right/GX020001.MP4]\n"
        "referenced-files:\n"
        "  - path: /configs/other.yaml\n"
        "    contents: \"property:\\n  labelfile-path: /models/other.txt\\n  num-detected-classes: 9\\n\"\n"
        "  - path: /configs/config_infer_yolov8s_hockey_bf16.yaml\n"
        "    contents: \"property:\\n  labelfile-path: /models/labels_roles.txt\\n  num-detected-classes: 3\\n\"\n");
    const auto stating = Plan(MakeGame(root, "stated", stated));
    Check(
        stating.ok(),
        "a launch that states its recordings and its detector: " + std::string(stating.status().message()));
    if (stating.ok()) {
      const auto row = [&](const std::string& key) {
        const auto found = stating->binding.find(key);
        return found == stating->binding.end() ? std::string("(no row)") : found->second;
      };
      Check(
          row("source_start.GX010001.MP4") == "00:00:05" && row("source_start.GX020001.MP4") == "3.25",
          "each chapter's start, by its file name: " + row("source_start.GX010001.MP4") + ", " +
              row("source_start.GX020001.MP4"));
      Check(row("source_start." + long_name + ".MP4") == "(no row)", "but not one whose name is too long for a key");
      Check(row("source_start.GX010003.MP4") == "(no row)", "nor one whose start is too long for a value");
      Check(
          row("first_chapter.left") == "GX010001.MP4" && row("first_chapter.right") == "GX020001.MP4",
          "each camera's first chapter");
      Check(
          row("detector.labels") == "labels_roles.txt" && row("detector.classes") == "3",
          "the detector's labels and classes, from the inference file the launch names: " + row("detector.labels") +
              ", " + row("detector.classes"));
      Check(stating->binding.size() == 30 + 6, "six rows more than a launch that states none of it");
      Check(
          stating->notes.count("detector.bf16") == 1 && stating->notes.at("detector.bf16") == "1",
          "a BF16 detector is noted");
      bool warned = false;
      for (const std::string& warning : stating->warnings)
        warned = warned ||
            warning ==
                "the run's detector was a BF16 engine: its boxes lie on a coarse lattice, and in the one such game "
                "that was scanned many bodies were boxed twice at one instant";
      Check(warned, "and warned of");
    }
  }
  {
    MadeUpRun blind = run;
    blind.first_camera_sample = 100000;
    PlanRefused(
        MakeGame(root, "blind", blind),
        "none of the run's 120 instants has a Program camera and a rotation: no tracked box has a place in a Program "
        "picture",
        "a run without a Program camera");
    MadeUpRun unturned = run;
    unturned.rotation_rows = false;
    PlanRefused(
        MakeGame(root, "unturned", unturned),
        "none of the run's 120 instants has a Program camera and a rotation: no tracked box has a place in a Program "
        "picture",
        "a run without rotation rows");
  }
  {
    Game longer = game;
    longer.archive =
        MadeUpLooks(MadeUpIndex(run.samples + 1, 30000, 1000, Every(15, run.samples + 1), kWidth, kHeight));
    PlanRefused(
        longer,
        "the archive has 1802 pictures and the run 1801 samples: an archive of the run lacks at most its last 8 "
        "pictures, "
        "so this is another run's",
        "an archive with more pictures than the run has samples");
    Game shorter = game;
    shorter.archive =
        MadeUpLooks(MadeUpIndex(run.samples - 9, 30000, 1000, Every(15, run.samples - 9), kWidth, kHeight));
    PlanRefused(
        shorter,
        "the archive has 1792 pictures and the run 1801 samples: an archive of the run lacks at most its last 8 "
        "pictures, "
        "so this is another run's",
        "an archive that lacks nine pictures");
    Game eight = game;
    eight.archive = MadeUpLooks(MadeUpIndex(run.samples - 8, 30000, 1000, Every(15, run.samples - 8), kWidth, kHeight));
    Check(Plan(eight).ok(), "one that lacks eight is the run's");
    Game whole = game;
    whole.archive = MadeUpLooks(MadeUpIndex(run.samples, 30000, 1000, Every(15, run.samples), kWidth, kHeight));
    Check(Plan(whole).ok(), "and so is one that lacks none");
    // Another frame rate: 29.97 against the run's 30, a thousandth slower. Picture 45 lies a millisecond and a
    // half after its sample, which is still that sample's picture; picture 60 lies two after.
    Game other = game;
    other.archive = MadeUpLooks(MadeUpIndex(run.samples - 2, 30000, 1001, Every(15, run.samples - 2), kWidth, kHeight));
    PlanRefused(
        other,
        "picture 60 of the archive lies 2002.00 ms after its first and sample 61 of the run 2000.00 ms after the run's "
        "first: the archive is another run's, or of another frame rate",
        "an archive of another frame rate");
  }
  {
    ScanSettings gate = Settings();
    gate.gate_model = "gate-v7";
    const auto no_gate = Plan(game, gate);
    Check(
        absl::IsNotFound(no_gate.status()) &&
            no_gate.status().message() == "This build holds no gate model gate-v7 (it holds gate-v1)",
        "a gate model the build lacks: " + std::string(no_gate.status().message()));
    auto reader = RunReader::Open(game.database, "");
    PlaySettings play;
    play.model = "play-v7";
    const auto no_play = PlanScan(game.sources, **reader, game.archive, Settings(), play, kReaderHash, {}, {});
    Check(
        absl::IsNotFound(no_play.status()) &&
            no_play.status().message() == "This build holds no play model play-v7 (it holds play-v1)",
        "a play model the build lacks: " + std::string(no_play.status().message()));
    MadeUpRun broken = run;
    broken.launch = "a: [1,";
    PlanRefused(
        MakeGame(root, "broken", broken),
        "the run's archived launch configuration cannot be read, so nothing says what the run drew into its picture",
        "a launch that cannot be read");
    const auto stopped = Plan(game, Settings(), [] { return true; });
    Check(absl::IsCancelled(stopped.status()), "a stop during the pass over the telemetry");
    // The pass says how far it is: at its first sample, and once when it is through.
    std::vector<ScanProgress> said;
    auto listened = RunReader::Open(game.database, "");
    Check(listened.ok(), "the run opens");
    const auto told = PlanScan(
        game.sources,
        **listened,
        game.archive,
        Settings(),
        Play(),
        kReaderHash,
        [&](const ScanProgress& now) { said.push_back(now); },
        {});
    Check(told.ok(), "the plan with somebody listening");
    bool named = true, rising = true;
    for (size_t i = 0; i < said.size(); ++i) {
      named = named && said[i].stage == "telemetry" && said[i].total == run.samples;
      rising = rising && (i == 0 || said[i].done > said[i - 1].done);
    }
    Check(
        said.size() >= 2 && named && rising && said.front().done == 1 && said.back().done == run.samples,
        "the pass over the telemetry says how far it is, from the first sample to the last: " +
            std::to_string(said.size()) + " times");
    // A run of 456 samples with nine tracked boxes each: the pass looks up every 4,096 rows, and row 4,096 is
    // of the last sample. That it is through is said once all the same.
    MadeUpRun edge = run;
    edge.samples = 456;
    const Game ending = MakeGame(root, "ending", edge);
    auto ending_run = RunReader::Open(ending.database, "");
    Check(ending_run.ok(), "the shorter run opens");
    int through = 0;
    const auto ended = PlanScan(
        ending.sources,
        **ending_run,
        ending.archive,
        Settings(),
        Play(),
        kReaderHash,
        [&](const ScanProgress& now) { through += now.done == 456 ? 1 : 0; },
        {});
    Check(
        ended.ok() && through == 1,
        "a pass that looks up at its last sample says once that it is through: " + std::to_string(through));
  }
  {
    // A run that archived no launch: every key absent, and a warning that says so.
    MadeUpRun bare = run;
    Game unarchived = MakeGame(root, "bare", bare);
    {
      sqlite3* db = nullptr;
      sqlite3_open(unarchived.database.c_str(), &db);
      Sql(db, "DELETE FROM config_events WHERE kind='run-configuration'");
      sqlite3_close(db);
    }
    const auto plan_bare = Plan(unarchived);
    Check(
        plan_bare.ok() && plan_bare->overlays.size() == 1 && plan_bare->binding.count("offset.left_ns") == 0 &&
            plan_bare->binding.count("offset.right_ns") == 0,
        "a run without a launch has the brand mark alone, and no offsets");
    bool warned = false, said = false;
    for (const std::string& warning : plan_bare.ok() ? plan_bare->warnings : std::vector<std::string>()) {
      warned = warned || warning == "the run archived no launch configuration";
      said = said ||
          warning ==
              "nothing says what the run drew into its picture: the brand mark's place is marked and no other, so "
              "the digits of a scoreboard or of a drawing would be read as sweater numbers";
    }
    Check(warned && said, "and says so twice over: what is missing and what is assumed");
  }
  {
    // A run that archived a document of another kind, here settings written out without the envelope: it is
    // not read, whatever it says, and the scan says so and what it assumes.
    MadeUpRun other = run;
    other.launch =
        "launch:\n"
        "  start-time-ns: 171000000000\n"
        "plot:\n"
        "  plot_individual_player_tracking: true\n"
        "pipeline:\n"
        "  hmplaycropper:\n"
        "    show-scoreboard: 1\n"
        "    no-crop: 1\n"
        "    plot-player-tracking: 1\n";
    const auto plan_other = Plan(MakeGame(root, "other-kind", other));
    Check(
        plan_other.ok() && plan_other->overlays.size() == 1 && plan_other->binding.count("offset.left_ns") == 0 &&
            plan_other->notes.count("allowed.drawn_picture") == 0,
        "a launch of another kind is not read: " + std::string(plan_other.status().message()));
    Check(
        plan_other.ok() && plan_other->binding.count("overlay.brand") == 1 &&
            plan_other->binding.at("overlay.brand").find("; a launch configuration of another kind") !=
                std::string::npos,
        "and the evidence says which it was");
    bool warned = false, said = false;
    for (const std::string& warning : plan_other.ok() ? plan_other->warnings : std::vector<std::string>()) {
      warned = warned ||
          warning ==
              "the run archived a launch configuration of a kind a scan does not read: it is no "
              "hstream-run-configuration-v1 with the launch's settings under `resolved`";
      said = said ||
          warning ==
              "nothing says what the run drew into its picture: the brand mark's place is marked and no other, so "
              "the digits of a scoreboard or of a drawing would be read as sweater numbers";
    }
    Check(warned && said, "with both warnings: what was archived and what is assumed");
  }
}

// The ten-a-second grid by time: every sixth sample at 59.94 frames a second, every third at 29.97.
void Rates(const fs::path& root) {
  for (const int denominator : {60, 30}) {
    MadeUpRun run;
    run.samples = 901;
    run.period_numerator = 1'001'000'000;
    run.period_denominator = denominator;
    run.launch = MadeUpLaunch();
    Game game;
    game.run = run;
    game.database = root / ("rate-" + std::to_string(denominator) + ".db");
    WriteRunDatabase(game.database, run);
    const int step = denominator == 60 ? 30 : 15; // a key picture every half second
    game.archive = MadeUpLooks(MadeUpIndex(
        run.samples - 1, 60000, denominator == 60 ? 1001 : 2002, Every(step, run.samples - 1), kWidth, kHeight));
    game.sources.game_id = "game-a";
    game.sources.database = game.database;
    game.sources.archive = root / "rate.mp4";
    game.sources.archive_route = "program_4k";
    game.sources.pairing = "name";
    const auto plan = Plan(game);
    const std::string rate = denominator == 60 ? "59.94" : "29.97";
    Check(plan.ok(), "a run at " + rate + " frames a second is planned: " + std::string(plan.status().message()));
    if (!plan.ok())
      continue;
    const int every = denominator == 60 ? 6 : 3;
    bool on_grid = !plan->tracks.empty();
    int64_t last = 1 - every;
    for (const EvidenceTrack& track : plan->tracks) {
      on_grid = on_grid && track.sample_id % every == 1 && (track.sample_id == last || track.sample_id == last + every);
      last = track.sample_id;
    }
    Check(
        on_grid && last == 1 + ((run.samples - 1) / every) * every,
        "at " + rate + " the grid is every " + std::to_string(every) + "th sample, from the first to the last");
    // The median of the times between samples, which are whole nanoseconds: two in three are the larger there.
    Check(plan->binding.at("run.frame_period_ns") == (denominator == 60 ? "16683333" : "33366667"), "its frame period");
    if (denominator == 60) {
      Check(plan->notes.count("play.rate_unfitted") == 0, "59.94 is the rate the play model was fitted on");
      for (const std::string& warning : plan->warnings)
        Check(warning.find("frame rate") == std::string::npos, "and is not warned about");
      // A quarter of a second either side is fifteen samples there: the first instant's looks reach to sample 16.
      const LookVelocity wanted =
          VelocityBetween(run.skater(2, 1), run.pts_ns(1), run.skater(2, 16), run.pts_ns(16), run.skater(2, 1));
      Check(
          plan->looks[2].look.velocity.x == wanted.x && plan->looks[2].look.velocity.dt == wanted.dt,
          "a velocity reaches fifteen samples there");
    } else {
      Check(plan->notes.count("play.rate_unfitted") == 1, "29.97 is not, and the evidence says so");
      bool warned = false;
      for (const std::string& warning : plan->warnings)
        warned = warned ||
            warning ==
                "the run's frame rate is not the one the play model was fitted on: its ten-a-second grid falls on "
                "whole "
                "samples, and nobody has scored play found at this rate";
      Check(warned, "with a warning that its grid falls on whole samples");
    }
  }
  {
    // Sixty frames a second and not 59.94: the grid takes a sample every sixth, as at the fitted rate, and
    // lies on none of them.
    MadeUpRun run;
    run.samples = 901;
    run.period_numerator = 1'000'000'000;
    run.period_denominator = 60;
    run.launch = MadeUpLaunch();
    Game game;
    game.run = run;
    game.database = root / "rate-sixty.db";
    WriteRunDatabase(game.database, run);
    game.archive = MadeUpLooks(MadeUpIndex(run.samples - 1, 60000, 1000, Every(30, run.samples - 1), kWidth, kHeight));
    game.sources.game_id = "game-a";
    game.sources.database = game.database;
    game.sources.archive = root / "rate.mp4";
    game.sources.archive_route = "program_4k";
    game.sources.pairing = "name";
    const auto plan = Plan(game);
    Check(plan.ok(), "a run at 60 frames a second is planned: " + std::string(plan.status().message()));
    bool warned = false;
    for (const std::string& warning : plan.ok() ? plan->warnings : std::vector<std::string>())
      warned = warned ||
          warning ==
              "the run's frame rate is not the one the play model was fitted on: its ten-a-second grid falls between "
              "samples, the nearest are taken, and the play is an estimate of unknown quality";
    Check(
        plan.ok() && warned && plan->notes.count("play.rate_unfitted") == 1,
        "its grid falls between samples, which is said and noted");
  }
}

bool SameNumber(double a, double b) {
  return a == b || (std::isnan(a) && std::isnan(b));
}

// Whether two evidence files hold the same, table by table.
std::string Differs(const Evidence& a, const Evidence& b) {
  if (a.meta != b.meta)
    return "the meta rows";
  if (a.instants.size() != b.instants.size() || a.looks.size() != b.looks.size() || a.reads.size() != b.reads.size() ||
      a.tracks10.size() != b.tracks10.size() || a.play.size() != b.play.size() || a.periods.size() != b.periods.size())
    return "the number of rows";
  for (size_t i = 0; i < a.instants.size(); ++i) {
    const EvidenceInstant& x = a.instants[i];
    const EvidenceInstant& y = b.instants[i];
    if (x.k != y.k || x.frame != y.frame || x.sample_id != y.sample_id || x.pts_ns != y.pts_ns ||
        x.archive_pts_ns != y.archive_pts_ns || !SameNumber(x.camera_left, y.camera_left) ||
        !SameNumber(x.camera_top, y.camera_top) || !SameNumber(x.camera_width, y.camera_width) ||
        !SameNumber(x.camera_height, y.camera_height) || x.angle_deg != y.angle_deg || x.looks != y.looks)
      return "instant " + std::to_string(i);
  }
  for (size_t i = 0; i < a.looks.size(); ++i) {
    const EvidenceLook& x = a.looks[i];
    const EvidenceLook& y = b.looks[i];
    bool same = x.k == y.k && x.ordinal == y.ordinal && x.track_id == y.track_id && x.class_id == y.class_id &&
        x.left == y.left && x.top == y.top && x.width == y.width && x.height == y.height && x.score == y.score &&
        x.source_height == y.source_height && x.in_source == y.in_source && x.inside_box == y.inside_box &&
        SameNumber(x.velocity_x, y.velocity_x) && SameNumber(x.velocity_y, y.velocity_y) &&
        x.velocity_dt == y.velocity_dt && SameNumber(x.speed_heights, y.speed_heights);
    for (size_t c = 0; same && c < kEvidenceColourValues; ++c)
      same = SameNumber(x.colour[c], y.colour[c]);
    if (!same)
      return "look " + std::to_string(i);
  }
  for (size_t i = 0; i < a.reads.size(); ++i) {
    const EvidenceRead& x = a.reads[i];
    const EvidenceRead& y = b.reads[i];
    if (x.k != y.k || x.ordinal != y.ordinal || x.reader != y.reader || x.band != y.band || x.inside != y.inside ||
        x.overlay != y.overlay || x.text != y.text || x.confidence != y.confidence || !SameNumber(x.logit1, y.logit1) ||
        !SameNumber(x.logit2, y.logit2))
      return "read " + std::to_string(i);
  }
  for (size_t i = 0; i < a.tracks10.size(); ++i) {
    const EvidenceTrack& x = a.tracks10[i];
    const EvidenceTrack& y = b.tracks10[i];
    if (x.sample_id != y.sample_id || x.ordinal != y.ordinal || x.pts_ns != y.pts_ns || x.track_id != y.track_id ||
        x.class_id != y.class_id || x.left != y.left || x.top != y.top || x.width != y.width || x.height != y.height ||
        x.score != y.score)
      return "track " + std::to_string(i);
  }
  for (size_t i = 0; i < a.play.size(); ++i)
    if (a.play[i].start_ns != b.play[i].start_ns || a.play[i].end_ns != b.play[i].end_ns)
      return "play stretch " + std::to_string(i);
  for (size_t i = 0; i < a.periods.size(); ++i)
    if (a.periods[i].number != b.periods[i].number || a.periods[i].start_ns != b.periods[i].start_ns ||
        a.periods[i].end_ns != b.periods[i].end_ns)
      return "period " + std::to_string(i);
  return "";
}

struct Scanned {
  absl::Status status;
  ScanCounts counts;
};

// Scans into `work` from where it stands, with a source a thread; completes the file where the scan ends well.
Scanned Scan(
    const Game& game,
    const ScanPlan& plan,
    const fs::path& work,
    int decoders,
    NumberReader& reader,
    const std::function<bool()>& cancelled = {},
    const std::function<void(MadeUpPictures&)>& prepare = {},
    const ScanTold& told = {}) {
  Scanned scanned;
  auto writer = EvidenceWriter::Open(work, plan.binding);
  if (!writer.ok()) {
    scanned.status = writer.status();
    return scanned;
  }
  const PictureSourceFactory pictures = [&]() -> absl::StatusOr<std::unique_ptr<PictureSource>> {
    auto source = std::make_unique<MadeUpPictures>(game.run, kWidth, kHeight);
    if (prepare)
      prepare(*source);
    return std::unique_ptr<PictureSource>(std::move(source));
  };
  ScanThreads threads;
  threads.budget = decoders + 1;
  threads.reader = 1;
  threads.decoders = decoders;
  scanned.status = RunScan(plan, threads, reader, pictures, **writer, told, cancelled, &scanned.counts);
  if (scanned.status.ok())
    scanned.status = (*writer)->Complete();
  return scanned;
}

// Whether a box of a sample is painted whole: no box painted after it lies over it.
bool Uncovered(const MadeUpRun& run, int sample, int place) {
  const CanvasBox box = place == 8 ? run.marker(sample) : run.skater(place, sample);
  for (int other = 0; other < 9; ++other) {
    if (other == place)
      continue;
    const CanvasBox over = other == 8 ? run.marker(sample) : run.skater(other, sample);
    if (over.left < box.left + box.width && box.left < over.left + over.width && over.top < box.top + box.height &&
        box.top < over.top + over.height)
      return false;
  }
  return true;
}

void Scans(const fs::path& root) {
  MadeUpRun run;
  run.samples_without_camera = {46};
  // Picture 75 shows a part of the canvas where nobody is, and in picture 90 the last box of its sample lies
  // outside the picture.
  run.samples_with_camera_away = {76};
  run.samples_with_marker_outside = {91};
  // In picture 105 that box hangs in from above: a third of it is in the picture, and neither band.
  run.samples_with_marker_above = {106};
  const Game game = MakeGame(root, "scan", run);
  const auto plan = Plan(game);
  if (!plan.ok()) {
    Check(false, "the made-up run is planned: " + std::string(plan.status().message()));
    return;
  }
  const int64_t total = static_cast<int64_t>(plan->instants.size());

  // ---- An unbroken scan.
  const fs::path whole = root / "whole.work";
  PatternReader reader;
  std::atomic<int64_t> largest_told{0}, tellings{0}, first_told{-1}, through{0};
  const Scanned scanned = Scan(game, *plan, whole, 2, reader, {}, {}, [&](const ScanProgress& progress) {
    Check(progress.stage == "scan" && progress.total == total, "progress names the scan and its instants");
    Check(progress.done >= largest_told, "and does not go back");
    if (first_told < 0)
      first_told = progress.done;
    largest_told = std::max<int64_t>(largest_told, progress.done);
    through += progress.done == total ? 1 : 0;
    ++tellings;
  });
  Check(scanned.status.ok(), "the scan runs: " + std::string(scanned.status.message()));
  Check(scanned.counts.instants == total, "every instant was added");
  Check(
      scanned.counts.pictures == total - 3,
      "a picture is decoded for every instant that has a camera and a look in its picture, and for no other: " +
          std::to_string(scanned.counts.pictures));
  Check(scanned.counts.bands == static_cast<int64_t>(reader.bands) && reader.bands > 0, "the bands went to the reader");
  Check(
      reader.calls < static_cast<size_t>(total) / 4,
      "several instants' bands at a time: " + std::to_string(reader.calls) + " calls");
  Check(
      tellings >= 2 && first_told == 0 && largest_told == total && through == 1,
      "it says how far it is: at once, and once when it is through");
  {
    // A scan that lasts longer than a second says how far it is in between: each picture takes 25 ms here,
    // and picture 30 a quarter of a second, longer than the reader waits for a picture before it looks up.
    PatternReader patient;
    std::atomic<int> between{0};
    const Scanned waited = Scan(
        game,
        *plan,
        root / "slow.work",
        2,
        patient,
        {},
        [](MadeUpPictures& pictures) {
          pictures.read = [](int64_t frame) {
            std::this_thread::sleep_for(std::chrono::milliseconds(frame == 30 ? 250 : 25));
          };
        },
        [&](const ScanProgress& progress) { between += progress.done > 0 && progress.done < total ? 1 : 0; });
    Check(
        waited.status.ok() && between >= 1,
        "a scan of more than a second says how far it is before it is through: " + std::to_string(between));
    Check(
        waited.counts.decode_seconds > 1.0 && waited.counts.read_seconds > 0,
        "and how long its pictures and its bands took: " + std::to_string(waited.counts.decode_seconds) + " s and " +
            std::to_string(waited.counts.read_seconds) + " s");
  }
  const auto evidence = ReadEvidence(whole);
  Check(evidence.ok(), "its evidence is read: " + std::string(evidence.status().message()));
  if (!evidence.ok())
    return;
  Check(
      evidence->instants.size() == static_cast<size_t>(total) && evidence->looks.size() == plan->looks.size(),
      "with every instant and look");
  for (const auto& [key, value] : plan->notes)
    Check(evidence->meta.count(key) == 1 && evidence->meta.at(key) == value, "the note " + key + " is in the file");
  for (const auto& [key, value] : plan->binding)
    Check(
        evidence->meta.count(key) == 1 && evidence->meta.at(key) == value, "the binding's " + key + " is in the file");
  Check(
      evidence->tracks10.size() == plan->tracks.size() && evidence->play.size() == plan->play.size() &&
          evidence->periods.size() == plan->periods.size(),
      "the tracks, the play and the periods");

  // Looks: each is its sample's box, and its colour is the colour its box is painted with.
  bool looks_right = true, colours_right = true, unplaced_right = true;
  size_t coloured = 0;
  for (const EvidenceLook& look : evidence->looks) {
    const int sample = static_cast<int>(look.k) * 15 + 1;
    const int place = static_cast<int>(look.ordinal);
    const uint64_t id = place == 8 ? run.marker_id(sample) : run.skater_id(place);
    const PlannedLook& planned = plan->looks[static_cast<size_t>(look.k) * 9 + static_cast<size_t>(place)];
    looks_right = looks_right && look.track_id == id && look.left == planned.look.box.left &&
        look.score == static_cast<double>(planned.look.score) &&
        look.source_height == static_cast<double>(planned.source_height) &&
        look.inside_box == static_cast<double>(planned.inside_box) && look.in_source == (planned.in_torso >= 0.5F) &&
        SameNumber(look.velocity_x, std::isnan(planned.look.velocity.x) ? kNoEvidenceValue : planned.look.velocity.x) &&
        look.velocity_dt == static_cast<double>(planned.look.velocity.dt);
    if (!run.has_camera(sample)) {
      for (const float value : look.colour)
        unplaced_right = unplaced_right && std::isnan(value);
      unplaced_right = unplaced_right && look.source_height == 0 && !look.in_source;
      continue;
    }
    // A box that lies whole in the picture and under no other: its chest is one colour.
    if (planned.inside_box == 1.0F && Uncovered(run, sample, place)) {
      uint8_t rgb[3];
      BoxColour(id, rgb);
      ++coloured;
      colours_right = colours_right && look.colour[4] == rgb[0] && look.colour[5] == rgb[1] &&
          look.colour[6] == rgb[2] && look.colour[kColourChestInside] == 1.0F;
    }
  }
  // A look without a share in its instant's picture has no colour, whether a picture was decoded or not: the
  // box left of picture 90, and all nine of picture 75.
  size_t placeless = 0;
  bool placeless_right = true;
  for (const EvidenceLook& look : evidence->looks) {
    if (look.inside_box > 0 || !run.has_camera(static_cast<int>(look.k) * 15 + 1))
      continue;
    ++placeless;
    for (const float value : look.colour)
      placeless_right = placeless_right && std::isnan(value);
  }
  Check(
      placeless_right && placeless >= 10,
      "a look outside its picture has no colour, the chest's share inside included: " + std::to_string(placeless));
  Check(looks_right, "each look is its sample's, with what the plan knew of it");
  Check(colours_right && coloured > 300, "a look's colour is its own box's: " + std::to_string(coloured) + " looks");
  Check(unplaced_right, "a look of an instant without a camera has no colour and no place");

  // Reads: a row a band for each look the gate kept and for no other; the pattern read where the band lies on
  // the box; the mark on the skater who stands where the run drew its scoreboard.
  std::vector<int> rows_of(plan->looks.size(), 0);
  bool rows_right = true, read_right = true, marked_right = true;
  size_t numbers = 0, marked = 0, unread = 0;
  for (const EvidenceRead& read : evidence->reads) {
    const size_t look = static_cast<size_t>(read.k) * 9 + static_cast<size_t>(read.ordinal);
    const PlannedLook& planned = plan->looks[look];
    const int sample = static_cast<int>(read.k) * 15 + 1;
    ++rows_of[look];
    const BandFractions band = read.band == "torso" ? Settings().bands[0].fractions : Settings().bands[1].fractions;
    rows_right = rows_right && planned.read && read.reader == "stock" &&
        (read.band == "torso" || read.band == "band") &&
        read.inside == static_cast<double>(static_cast<float>(InsideShare(planned.box, kWidth, kHeight, band)));
    const uint64_t id = read.ordinal == 8 ? run.marker_id(sample) : run.skater_id(static_cast<int>(read.ordinal));
    if (read.inside == 1.0 && Uncovered(run, sample, static_cast<int>(read.ordinal))) {
      // The whole band lies in the picture and no other box over it: the reader reads the box's id.
      ++numbers;
      read_right = read_right && read.text == std::to_string(id) &&
          read.confidence == static_cast<double>(0.5F + static_cast<float>(id % 4) * 0.125F) &&
          read.logit1 == static_cast<double>(id) && read.logit2 == 1.5;
    } else if (read.inside == 0.0) {
      ++unread;
      read_right =
          read_right && read.text.empty() && read.confidence == 0 && std::isnan(read.logit1) && std::isnan(read.logit2);
    }
    // Skater 0 stands at the upper left, where the launch's scoreboard is; nobody else does.
    const bool at_scoreboard = read.ordinal == 0 && !std::isnan(read.logit1);
    marked += read.overlay;
    marked_right = marked_right && read.overlay == at_scoreboard;
  }
  for (size_t look = 0; look < plan->looks.size(); ++look)
    rows_right = rows_right && rows_of[look] == (plan->looks[look].read ? 2 : 0);
  Check(rows_right, "a look the gate keeps has a row a band, and a look it leaves out has none");
  Check(
      read_right && numbers > 500,
      "a band on its box reads the box's pattern, and a band outside the picture nothing: " + std::to_string(numbers) +
          " reads, " + std::to_string(unread) + " without");
  Check(
      marked_right && marked > 50 && static_cast<int64_t>(marked) == scanned.counts.flagged,
      "the skater at the scoreboard's place is marked, and nobody else: " + std::to_string(marked));
  Check(scanned.counts.not_finite == 0, "no answer was no number");

  // ---- Every look read: a band without a pixel in the picture goes to no reader and has its row all the
  // ---- same, without a number. The box that hangs in from above is such a look, with both its bands.
  {
    ScanSettings all = Settings();
    all.gate_share = 1.0;
    const auto every = Plan(game, all);
    Check(
        every.ok() && every->looks_read == static_cast<int64_t>(every->looks.size()), "a share of 1 reads every look");
    if (every.ok()) {
      PatternReader counting;
      const fs::path work = root / "every-look.work";
      const Scanned read_all = Scan(game, *every, work, 2, counting);
      const auto all_read = ReadEvidence(work);
      Check(read_all.status.ok() && all_read.ok(), "the scan of every look: " + std::string(read_all.status.message()));
      if (all_read.ok()) {
        size_t with_pixels = 0, without = 0, hanging = 0;
        bool empty_right = true;
        for (const EvidenceRead& read : all_read->reads) {
          if (read.inside > 0) {
            ++with_pixels;
            continue;
          }
          ++without;
          hanging += read.k == 7 && read.ordinal == 8 ? 1 : 0;
          empty_right = empty_right && read.text.empty() && read.confidence == 0 && std::isnan(read.logit1) &&
              std::isnan(read.logit2) && !read.overlay;
        }
        Check(
            all_read->reads.size() == 2 * every->looks.size() && with_pixels == counting.bands &&
                with_pixels == static_cast<size_t>(read_all.counts.bands),
            "a row a band for every look, and the reader was given the bands with pixels and no other: " +
                std::to_string(with_pixels) + " of " + std::to_string(all_read->reads.size()));
        Check(
            empty_right && hanging == 2 && without > 20,
            "a band above the picture's edge is a row without a number, of a look that is in the picture: " +
                std::to_string(without) + " such rows");
        const EvidenceLook& hung = all_read->looks[7 * 9 + 8];
        Check(
            hung.inside_box > 0.25 && hung.inside_box < 0.35 && !hung.in_source &&
                hung.colour[kColourChestInside] == 0.0F && std::isnan(hung.colour[0]),
            "that look has a third of its box in the picture, and no colour of a chest that is outside it");
      }
    }
  }

  // ---- The same evidence from one decoding thread and from four.
  for (const int decoders : {1, 4}) {
    const fs::path other = root / ("threads-" + std::to_string(decoders) + ".work");
    PatternReader again;
    const Scanned repeated = Scan(game, *plan, other, decoders, again);
    const auto same = ReadEvidence(other);
    Check(
        repeated.status.ok() && same.ok() && Differs(*evidence, *same).empty(),
        std::to_string(decoders) + " decoding threads give the same evidence: " +
            (same.ok() ? Differs(*evidence, *same) : std::string(same.status().message())));
  }

  // ---- Every instant and every look of the evidence is the plan's, value by value, for a run whose Program
  // ---- picture is turned and one of whose boxes is of another class.
  {
    MadeUpRun turned = run;
    turned.edge_left = 2.0;
    turned.edge_right = -1.5;
    const Game turning = MakeGame(root, "scan-turned", turned);
    auto planned = Plan(turning);
    Check(planned.ok(), "the turned run is planned: " + std::string(planned.status().message()));
    if (planned.ok()) {
      planned->looks[4].look.class_id = 2;
      PatternReader any;
      const fs::path work = root / "turned.work";
      const Scanned turned_scan = Scan(turning, *planned, work, 2, any);
      const auto stored = ReadEvidence(work);
      Check(
          turned_scan.status.ok() && stored.ok() && stored->instants.size() == planned->instants.size() &&
              stored->looks.size() == planned->looks.size(),
          "the turned run is scanned: " + std::string(turned_scan.status.message()));
      if (stored.ok() && stored->instants.size() == planned->instants.size() &&
          stored->looks.size() == planned->looks.size()) {
        bool instants_same = true, looks_same = true;
        double largest = 0;
        for (size_t k = 0; k < planned->instants.size(); ++k) {
          const PlannedInstant& from = planned->instants[k];
          const EvidenceInstant& instant = stored->instants[k];
          largest = std::max(largest, std::fabs(instant.angle_deg));
          instants_same = instants_same && instant.k == static_cast<int64_t>(k) && instant.frame == from.frame &&
              instant.sample_id == from.sample_id && instant.pts_ns == from.pts_ns &&
              instant.archive_pts_ns == from.archive_pts_ns && instant.angle_deg == from.angle_deg &&
              instant.looks == static_cast<int64_t>(from.looks) &&
              (from.has_camera ? instant.camera_left == from.camera.left && instant.camera_top == from.camera.top &&
                       instant.camera_width == from.camera.width && instant.camera_height == from.camera.height
                               : std::isnan(instant.camera_left) && std::isnan(instant.camera_top) &&
                       std::isnan(instant.camera_width) && std::isnan(instant.camera_height));
          for (size_t i = 0; i < from.looks; ++i) {
            const PlannedLook& look = planned->looks[from.first_look + i];
            const EvidenceLook& kept = stored->looks[from.first_look + i];
            looks_same = looks_same && kept.k == static_cast<int64_t>(k) && kept.ordinal == static_cast<int64_t>(i) &&
                kept.track_id == look.look.track_id && kept.class_id == look.look.class_id &&
                kept.left == look.look.box.left && kept.top == look.look.box.top && kept.width == look.look.box.width &&
                kept.height == look.look.box.height && kept.score == static_cast<double>(look.look.score) &&
                kept.source_height == static_cast<double>(look.source_height) &&
                kept.in_source == (look.in_torso >= 0.5F) && kept.inside_box == static_cast<double>(look.inside_box) &&
                SameNumber(kept.velocity_x, static_cast<double>(look.look.velocity.x)) &&
                SameNumber(kept.velocity_y, static_cast<double>(look.look.velocity.y)) &&
                kept.velocity_dt == static_cast<double>(look.look.velocity.dt) &&
                SameNumber(kept.speed_heights, static_cast<double>(look.look.velocity.speed_heights));
          }
        }
        Check(instants_same && largest > 0.5, "each instant as the plan has it, its angle among it");
        Check(looks_same && stored->looks[4].class_id == 2, "each look as the plan has it, its class among it");
      }
    }
  }

  // ---- A read is marked where its band meets any of the plan's rectangles, whichever of them stands last.
  {
    ScanPlan swapped = *plan;
    std::swap(swapped.overlays[0], swapped.overlays[1]);
    PatternReader any;
    const Scanned other = Scan(game, swapped, root / "swapped.work", 2, any);
    Check(
        other.status.ok() && other.counts.flagged == scanned.counts.flagged && other.counts.flagged > 50,
        "the same reads are marked with the rectangles in the other order: " + std::to_string(other.counts.flagged));
  }

  // ---- The decoders stay within 24 instants of the reader, however slow it is: while the reader is at its
  // ---- first bands, which are of sixteen instants at most, no picture past instant 39 is asked for.
  {
    struct SlowAtFirst : PatternReader {
      std::function<void()> first;
      absl::StatusOr<std::vector<NumberRead>> Read(
          const std::vector<RgbCrop>& crops,
          const std::function<bool()>& cancelled = {}) override {
        if (calls == 0 && first)
          first();
        return PatternReader::Read(crops, cancelled);
      }
    } slow;
    std::atomic<int64_t> farthest{-1}, farthest_at_first{-1};
    slow.first = [&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      farthest_at_first = farthest.load();
    };
    const Scanned held = Scan(game, *plan, root / "ahead.work", 2, slow, {}, [&](MadeUpPictures& pictures) {
      pictures.read = [&](int64_t frame) {
        int64_t seen = farthest.load();
        while (frame > seen && !farthest.compare_exchange_weak(seen, frame)) {
        }
      };
    });
    Check(
        held.status.ok() && farthest_at_first >= 0 && farthest_at_first <= 15 * 39 && farthest == 15 * (total - 1),
        "while the reader is at its first bands the decoders are at picture " +
            std::to_string(farthest_at_first.load()) + " at most, of " + std::to_string(15 * (total - 1)));
  }

  // ---- A scan that is stopped goes on where its work file ends, to the evidence an unbroken scan writes.
  {
    const fs::path work = root / "stopped.work";
    PatternReader first_reader;
    const Scanned stopped = Scan(game, *plan, work, 2, first_reader, [&] { return first_reader.calls >= 5; });
    Check(
        absl::IsCancelled(stopped.status) && stopped.status.message() == "the scan was stopped",
        "a stop ends the scan: " + std::string(stopped.status.message()));
    Check(
        stopped.counts.instants > 0 && stopped.counts.instants < total,
        "part of the way: " + std::to_string(stopped.counts.instants) + " instants");
    Check(absl::IsFailedPrecondition(ReadEvidence(work).status()), "what it leaves is no evidence yet");
    {
      auto writer = EvidenceWriter::Open(work, plan->binding);
      Check(
          writer.ok() && (*writer)->instants() == stopped.counts.instants && (*writer)->has_tracks() &&
              !(*writer)->complete(),
          "every instant it added is kept, and the tracks");
    }
    PatternReader second_reader;
    const Scanned resumed = Scan(game, *plan, work, 2, second_reader);
    Check(
        resumed.status.ok() && resumed.counts.instants == total - stopped.counts.instants,
        "the next scan adds the rest");
    const auto continued = ReadEvidence(work);
    Check(
        continued.ok() && Differs(*evidence, *continued).empty(),
        "and the evidence is the unbroken scan's: " +
            (continued.ok() ? Differs(*evidence, *continued) : std::string(continued.status().message())));
    // A complete file is left as it is.
    PatternReader idle;
    auto writer = EvidenceWriter::Open(work, plan->binding);
    ScanCounts counts;
    ScanThreads threads{2, 1, 1};
    const absl::Status nothing = RunScan(
        *plan, threads, idle, [] { return absl::UnknownError("no source is asked for"); }, **writer, {}, {}, &counts);
    Check(nothing.ok() && counts.instants == 0 && idle.calls == 0, "a scan of a complete file does nothing");
  }
  // A stop by how often it was asked for, and a stop before the first instant. The reader is not handed the
  // stop: a read that can be stopped half way waits up to ten milliseconds a batch for whoever watches it.
  {
    const fs::path work = root / "stopped-in-read.work";
    PatternReader reading;
    std::atomic<int> asked{0};
    const Scanned stopped = Scan(game, *plan, work, 2, reading, [&] { return ++asked > 40; });
    Check(absl::IsCancelled(stopped.status), "a stop by how often it was asked for ends the scan too");
    Check(reading.calls > 0 && !reading.handed_a_stop, "the reader reads its bands without a stop to ask for");
    PatternReader rest;
    const Scanned resumed = Scan(game, *plan, work, 3, rest);
    const auto continued = ReadEvidence(work);
    Check(
        resumed.status.ok() && continued.ok() && Differs(*evidence, *continued).empty(),
        "and it goes on to the same evidence");
    const fs::path early = root / "stopped-early.work";
    PatternReader none;
    const Scanned at_once = Scan(game, *plan, early, 2, none, [] { return true; });
    Check(
        absl::IsCancelled(at_once.status) && at_once.counts.instants == 0 && none.calls == 0,
        "a stop before the first instant reads nothing");
    auto writer = EvidenceWriter::Open(early, plan->binding);
    Check(
        writer.ok() && (*writer)->instants() == 0 && (*writer)->has_tracks(), "and leaves the tracks in the work file");
  }
  // ---- A picture that cannot be decoded ends the scan by its number; the work before it is kept.
  {
    const fs::path work = root / "failed.work";
    PatternReader failing;
    const Scanned failed =
        Scan(game, *plan, work, 1, failing, {}, [](MadeUpPictures& pictures) { pictures.fail_at = 15 * 60; });
    Check(
        absl::IsDataLoss(failed.status) && failed.status.message() == "picture 900 of the archive: a made-up fault",
        "a picture that fails: " + std::string(failed.status.message()));
    Check(
        failed.counts.instants > 0 && failed.counts.instants <= 60,
        "ends the scan before its instant: " + std::to_string(failed.counts.instants));
    PatternReader rest;
    const Scanned resumed = Scan(game, *plan, work, 2, rest);
    const auto continued = ReadEvidence(work);
    Check(
        resumed.status.ok() && continued.ok() && Differs(*evidence, *continued).empty(),
        "and a later scan goes on from what was kept");
    // A reader that fails ends the scan with its words, and so does one that answers for fewer bands than it
    // was given.
    {
      PatternReader faulty;
      faulty.fail_at_call = 3;
      const Scanned failed_read = Scan(game, *plan, root / "reader-failed.work", 2, faulty);
      Check(
          absl::IsUnavailable(failed_read.status) && failed_read.status.message() == "a made-up fault of the reader" &&
              failed_read.counts.instants > 0 && failed_read.counts.instants < total,
          "a reader that fails at its third call: " + std::string(failed_read.status.message()));
      PatternReader shorter;
      shorter.one_answer_short = true;
      const Scanned short_read = Scan(game, *plan, root / "reader-short.work", 2, shorter);
      Check(
          absl::IsInternal(short_read.status) &&
              short_read.status.message() == "the reader answered for another number of bands than it was given" &&
              short_read.counts.instants == 0,
          "a reader that answers short: " + std::string(short_read.status.message()));
    }
    // Tracks the evidence does not take end the scan before a picture is read.
    {
      ScanPlan odd = *plan;
      odd.tracks[0].left = std::nan("");
      PatternReader unused_reader;
      std::atomic<int> pictures_read{0};
      const Scanned refused = Scan(game, odd, root / "odd-tracks.work", 2, unused_reader, {}, [&](MadeUpPictures& p) {
        p.read = [&](int64_t) { ++pictures_read; };
      });
      Check(
          !refused.status.ok() && refused.counts.instants == 0 && pictures_read == 0 && unused_reader.calls == 0,
          "tracks the evidence refuses: " + std::string(refused.status.message()) + ", " +
              std::to_string(pictures_read.load()) + " pictures read");
    }
    // A work file that somebody reads beside the scan takes no commit: the tracks are not in, and the scan ends
    // with the writer's failure before it asks for a source of pictures.
    {
      const fs::path work = root / "read-beside.work";
      auto writer = EvidenceWriter::Open(work, plan->binding);
      Check(writer.ok(), "the work file opens: " + std::string(writer.status().message()));
      sqlite3* beside = nullptr;
      Check(
          sqlite3_open_v2(work.c_str(), &beside, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK, "and a reader beside it");
      Sql(beside, "BEGIN; SELECT count(*) FROM meta");
      PatternReader unused_reader;
      ScanThreads two{3, 1, 2};
      int asked = 0;
      const absl::Status uncommitted = writer.ok() ? RunScan(
                                                         *plan,
                                                         two,
                                                         unused_reader,
                                                         [&]() -> absl::StatusOr<std::unique_ptr<PictureSource>> {
                                                           ++asked;
                                                           return absl::UnknownError("no source is asked for");
                                                         },
                                                         **writer,
                                                         {},
                                                         {},
                                                         nullptr)
                                                   : writer.status();
      Sql(beside, "COMMIT");
      sqlite3_close(beside);
      Check(
          absl::IsUnavailable(uncommitted) && asked == 0,
          "tracks that cannot be committed end the scan: " + std::string(uncommitted.message()) + ", " +
              std::to_string(asked) + " sources asked for");
    }
    // A stop that is there from the start, for a scan of one instant: nothing is added, although that
    // instant would be the scan's last.
    {
      ScanPlan one = *plan;
      one.looks.resize(one.instants[0].looks);
      one.instants.resize(1);
      PatternReader none;
      const Scanned stopped_at_once = Scan(game, one, root / "one-instant.work", 1, none, [] { return true; });
      Check(
          absl::IsCancelled(stopped_at_once.status) && stopped_at_once.counts.instants == 0,
          "a stop before a scan's only instant: " + std::string(stopped_at_once.status.message()));
    }
    // The last instant is one the evidence does not take: the failure is the scan's answer, though the last
    // instant is where work is committed.
    {
      ScanPlan odd = *plan;
      odd.looks[odd.instants.back().first_look].look.score = std::nanf("");
      PatternReader odd_reader;
      const Scanned refused = Scan(game, odd, root / "odd-last.work", 2, odd_reader);
      Check(
          !refused.status.ok() && refused.status.message().find("score") != std::string::npos &&
              refused.counts.instants < total,
          "a last instant the evidence refuses: " + std::string(refused.status.message()));
    }
    // A source that throws is a failure by name and no end of the process.
    {
      PatternReader thrown_reader;
      const Scanned thrown = Scan(
          game, *plan, root / "thrown.work", 2, thrown_reader, {}, [](MadeUpPictures& p) { p.throw_at = 15 * 30; });
      Check(
          absl::IsInternal(thrown.status) &&
              thrown.status.message() == "instant 30 could not be prepared: a made-up exception",
          "a source that throws: " + std::string(thrown.status.message()));
    }
    // A stop ends the decoding too: the threads that decode ahead finish the picture each is at and no more.
    {
      PatternReader stopped_reader;
      std::atomic<int> pictures_read{0};
      std::atomic<bool> stop{false};
      const Scanned stopped_early = Scan(
          game,
          *plan,
          root / "stopped-decoders.work",
          2,
          stopped_reader,
          [&] { return stop.load(); },
          [&](MadeUpPictures& p) {
            p.read = [&](int64_t frame) {
              ++pictures_read;
              if (frame >= 15 * 20)
                stop = true;
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            };
          });
      Check(
          absl::IsCancelled(stopped_early.status) && pictures_read < 80,
          "a stop at the twentieth picture: " + std::to_string(pictures_read.load()) + " of " + std::to_string(total) +
              " pictures were read");
    }
    // The last picture fails: its instant ends a group of bands, and the failure is the scan's answer all the
    // same, with the instants before it kept.
    {
      PatternReader last_reader;
      const int64_t last_frame = plan->instants.back().frame;
      const Scanned last_failed =
          Scan(game, *plan, root / "last-failed.work", 2, last_reader, {}, [&](MadeUpPictures& p) {
            p.fail_at = last_frame;
          });
      Check(
          absl::IsDataLoss(last_failed.status) &&
              last_failed.status.message() ==
                  "picture " + std::to_string(last_frame) + " of the archive: a made-up fault" &&
              last_failed.counts.instants < total,
          "the last picture fails: " + std::string(last_failed.status.message()));
    }
    // An instant the evidence does not take, a look whose score is no number: the scan ends with the writer's
    // words and adds nothing after it.
    {
      ScanPlan odd = *plan;
      odd.looks[odd.instants[40].first_look].look.score = std::nanf("");
      PatternReader odd_reader;
      const Scanned refused = Scan(game, odd, root / "odd.work", 2, odd_reader);
      Check(
          !refused.status.ok() && refused.status.message().find("score") != std::string::npos &&
              refused.counts.instants <= 40,
          "an instant the evidence refuses ends the scan: " + std::string(refused.status.message()) + " after " +
              std::to_string(refused.counts.instants) + " instants");
    }
    // A work file that holds every instant and was not completed, as a scan leaves it that is killed between
    // its last instant and its end: the next scan needs no picture to end it.
    {
      const fs::path work = root / "unended.work";
      PatternReader whole_reader;
      {
        auto unended = EvidenceWriter::Open(work, plan->binding);
        ScanThreads two{3, 1, 2};
        const absl::Status scan = RunScan(
            *plan,
            two,
            whole_reader,
            [&]() -> absl::StatusOr<std::unique_ptr<PictureSource>> {
              return std::unique_ptr<PictureSource>(new MadeUpPictures(run, kWidth, kHeight));
            },
            **unended,
            {},
            {},
            nullptr);
        Check(scan.ok() && (*unended)->instants() == total && !(*unended)->complete(), "a scan without its end");
      }
      auto again = EvidenceWriter::Open(work, plan->binding);
      ScanCounts counts;
      ScanThreads two{3, 1, 2};
      const absl::Status ended = RunScan(
          *plan,
          two,
          whole_reader,
          [] { return absl::UnknownError("no source is asked for"); },
          **again,
          {},
          {},
          &counts);
      Check(
          ended.ok() && counts.instants == 0 && counts.pictures == 0,
          "a file with every instant is ended without a picture: " + std::string(ended.message()));
    }
    // A source that cannot be made, and a picture of another size.
    PatternReader unused;
    auto writer = EvidenceWriter::Open(root / "no-source.work", plan->binding);
    ScanThreads threads{2, 1, 1};
    const absl::Status no_source = RunScan(
        *plan, threads, unused, [] { return absl::UnimplementedError("no decoder"); }, **writer, {}, {}, nullptr);
    Check(
        absl::IsUnimplemented(no_source) && no_source.message() == "no decoder",
        "a source that cannot be made is the scan's answer");
    MadeUpRun small = run;
    Game other = game;
    auto small_writer = EvidenceWriter::Open(root / "small.work", plan->binding);
    const absl::Status wrong_size = RunScan(
        *plan,
        threads,
        unused,
        [&]() -> absl::StatusOr<std::unique_ptr<PictureSource>> {
          return std::unique_ptr<PictureSource>(new MadeUpPictures(run, 320, 180));
        },
        **small_writer,
        {},
        {},
        nullptr);
    Check(
        absl::IsDataLoss(wrong_size) &&
            wrong_size.message() == "picture 15 of the archive is 320 by 180, not the size its index states",
        "a picture of another size than the index states: " + std::string(wrong_size.message()));
    // Either side alone is another size.
    for (const auto& [width, height] : {std::pair{320, kHeight}, std::pair{kWidth, 180}}) {
      const fs::path one_side = root / ("side-" + std::to_string(width) + "-" + std::to_string(height) + ".work");
      auto side_writer = EvidenceWriter::Open(one_side, plan->binding);
      const absl::Status status = RunScan(
          *plan,
          threads,
          unused,
          [&, width = width, height = height]() -> absl::StatusOr<std::unique_ptr<PictureSource>> {
            return std::unique_ptr<PictureSource>(new MadeUpPictures(run, width, height));
          },
          **side_writer,
          {},
          {},
          nullptr);
      Check(
          absl::IsDataLoss(status) &&
              status.message() ==
                  "picture 15 of the archive is " + std::to_string(width) + " by " + std::to_string(height) +
                      ", not the size its index states",
          "a picture with one side of another size: " + std::string(status.message()));
    }
  }
  // ---- Few looks read: the bands of sixteen instants go to the reader together, however few they are.
  {
    ScanSettings few = Settings();
    few.gate_share = 0.05;
    const auto sparse = Plan(game, few);
    Check(sparse.ok(), "a share of a twentieth is planned");
    if (sparse.ok()) {
      PatternReader counting;
      const Scanned read_few = Scan(game, *sparse, root / "few.work", 2, counting);
      Check(
          read_few.status.ok() && counting.bands < 64 * 4 && counting.calls >= 6,
          "the reader is called for every sixteen instants: " + std::to_string(counting.calls) + " calls for " +
              std::to_string(counting.bands) + " bands of " + std::to_string(total) + " instants");
    }
  }
  // ---- No look read: the reader is asked for nothing, and every look is stored all the same.
  {
    ScanPlan unread = *plan;
    for (PlannedLook& look : unread.looks)
      look.read = false;
    PatternReader idle;
    const fs::path work = root / "unread.work";
    const Scanned nothing_read = Scan(game, unread, work, 2, idle);
    const auto stored = ReadEvidence(work);
    Check(
        nothing_read.status.ok() && idle.calls == 0 && nothing_read.counts.bands == 0 && stored.ok() &&
            stored->reads.empty() && stored->looks.size() == plan->looks.size(),
        "a scan whose gate keeps no look asks the reader for nothing: " + std::to_string(idle.calls) + " calls");
  }
  // ---- A note the work file does not take, one under a name the scan is bound to, ends the scan with the
  // ---- writer's words when the last instant is in.
  {
    ScanPlan odd = *plan;
    odd.notes["run.id"] = "another run";
    PatternReader any;
    const Scanned refused = Scan(game, odd, root / "odd-note.work", 2, any);
    Check(
        absl::IsInvalidArgument(refused.status) && refused.status.message().find("run.id") != std::string::npos &&
            refused.counts.instants == total,
        "a note the work file refuses: " + std::string(refused.status.message()));
  }
  // ---- An answer that is no number is no read, and is counted.
  {
    const fs::path work = root / "not-finite.work";
    PatternReader odd;
    odd.not_finite_every = 5;
    const Scanned scan = Scan(game, *plan, work, 2, odd);
    const auto read = ReadEvidence(work);
    Check(scan.status.ok() && read.ok(), "a reader that answers no number now and then");
    if (read.ok()) {
      size_t no_number = 0;
      for (const EvidenceRead& row : read->reads)
        no_number +=
            row.inside > 0 && std::isnan(row.logit1) && row.text.empty() && row.confidence == 0 && !row.overlay;
      Check(
          scan.counts.not_finite == static_cast<int64_t>(odd.bands / 5) && no_number >= odd.bands / 5,
          "each such answer is a row without a read: " + std::to_string(scan.counts.not_finite));
    }
  }
  // ---- A work file that holds more instants than the scan has is another scan's.
  {
    const fs::path work = root / "other.work";
    PatternReader any;
    const Scanned part = Scan(game, *plan, work, 1, any, [&] { return any.calls >= 12; });
    Check(absl::IsCancelled(part.status) && part.counts.instants > 60, "a scan stopped after more than sixty instants");
    Game half = game;
    half.archive = MadeUpLooks(MadeUpIndex(run.samples - 2, 30000, 1000, Every(30, run.samples - 2), kWidth, kHeight));
    const auto fewer = Plan(half);
    Check(
        fewer.ok() && fewer->instants.size() == 60 && fewer->binding == plan->binding,
        "a plan of sixty instants under the same binding");
    if (fewer.ok()) {
      PatternReader unused;
      const Scanned refused = Scan(half, *fewer, work, 1, unused);
      Check(
          absl::IsFailedPrecondition(refused.status) &&
              refused.status.message() ==
                  "the work file holds " + std::to_string(part.counts.instants) +
                      " instants and the scan has 60: it is another scan's",
          "is refused its work file: " + std::string(refused.status.message()));
    }
  }
}

// How many instants a work file holds for a reader that opens it beside its writer: the ones that are
// committed. -1 where it cannot be asked.
int64_t CommittedInstants(const fs::path& work) {
  sqlite3* db = nullptr;
  int64_t count = -1;
  if (sqlite3_open_v2(work.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
    sqlite3_busy_timeout(db, 10000);
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT count(*) FROM instants", -1, &statement, nullptr) == SQLITE_OK &&
        sqlite3_step(statement) == SQLITE_ROW)
      count = sqlite3_column_int64(statement, 0);
    sqlite3_finalize(statement);
  }
  sqlite3_close(db);
  return count;
}

// Work is committed every 512 instants: a scan that is killed afterwards has lost what came after and no more.
void Commits(const fs::path& root) {
  MadeUpRun run;
  run.samples = 15 * 570 + 2;
  const Game game = MakeGame(root, "long", run);
  const auto plan = Plan(game);
  Check(plan.ok() && plan->instants.size() == 570, "a run of 570 instants is planned");
  if (!plan.ok())
    return;
  const fs::path work = root / "long.work";
  std::atomic<int64_t> seen{-2};
  PatternReader reader;
  // When a decoding thread comes to instant 560 the reader has taken more than 512, the decoders being at
  // most 24 ahead: the first 512 are in the file for anybody who opens it, and nothing after them.
  const Scanned scanned = Scan(game, *plan, work, 2, reader, {}, [&](MadeUpPictures& pictures) {
    pictures.read = [&](int64_t frame) {
      if (frame == 15 * 560)
        seen = CommittedInstants(work);
    };
  });
  Check(scanned.status.ok(), "the long scan runs: " + std::string(scanned.status.message()));
  Check(seen == 512, "512 instants are committed while the scan is at its 560th: " + std::to_string(seen.load()));
}

void Archives(const fs::path& root) {
  using hm::media::test::MakeSyntheticMp4;
  using hm::media::test::SyntheticMp4;
  const auto file = [&](const std::string& name, const SyntheticMp4& shape) {
    const fs::path path = root / name;
    std::ofstream(path, std::ios::binary) << MakeSyntheticMp4(shape);
    return path;
  };
  ScanSettings settings = Settings();
  // 360 pictures at 30 a second, a key picture every tenth: three looks a second.
  SyntheticMp4 shape;
  shape.hevc = true;
  const fs::path plain = file("plain.mp4", shape);
  const auto looks = LookAtArchive(plain, settings);
  Check(looks.ok(), "an archive is looked at: " + std::string(looks.status().message()));
  if (looks.ok()) {
    // A source of pictures for an archive that has gone since its index was read is none, and says why: that
    // the file cannot be opened, or, in a build without a software decoder, that it has none.
    const auto gone = ArchivePictures(root / "gone.mp4", looks->index)();
    Check(
        !gone.ok() && !gone.status().message().empty(),
        "a source for an archive that is not there: " + std::string(gone.status().message()));
    Check(
        looks->frames.size() == 36 && looks->frames[0] == 0 && looks->frames[1] == 10 && looks->frames[35] == 350,
        "every key picture is a look");
    Check(std::fabs(looks->looks_per_second - 3.0) < 1e-9, "three a second");
    Check(looks->index.video.samples() == 360, "with the archive's index");
  }
  // A look interval above the key pictures' distance takes every second one.
  settings.minimum_look_interval_ns = 400'000'000;
  const auto sparse = LookAtArchive(plain, settings);
  Check(
      sparse.ok() && sparse->frames.size() == 18 && sparse->frames[1] == 20 &&
          std::fabs(sparse->looks_per_second - 1.5) < 1e-9,
      "an interval of 400 ms takes every second key picture");
  settings.minimum_look_interval_ns = 333'333'333;
  const auto exact = LookAtArchive(plain, settings);
  Check(exact.ok() && exact->frames.size() == 36, "a key picture exactly the interval after the last is taken");
  // Ten pictures are a third of a second, which is 333,333,333 or 333,333,334 whole nanoseconds.
  settings.minimum_look_interval_ns = 333'333'335;
  const auto above = LookAtArchive(plain, settings);
  Check(above.ok() && above->frames.size() == 18, "and one short of it is not");
  settings = Settings();

  // Below the floor: a key picture every sixtieth, half a look a second.
  shape.sync = {0, 60, 120, 180, 240, 300};
  const fs::path slow = file("slow.mp4", shape);
  const auto refused = LookAtArchive(slow, settings);
  Check(
      absl::IsFailedPrecondition(refused.status()) &&
          refused.status().message() ==
              "slow.mp4 gives 0.50 looks a second, from 6 key pictures: fewer than the 0.75 a scan takes "
              "(shifts.scan.refuse_below_looks_per_second)",
      "an archive below the look rate's floor: " + std::string(refused.status().message()));
  settings.refuse_below_looks_per_second = 0.5;
  Check(LookAtArchive(slow, settings).ok(), "at the floor itself it is taken");
  settings = Settings();
  shape.sync = {0};
  const auto one = LookAtArchive(file("one.mp4", shape), settings);
  Check(
      absl::IsFailedPrecondition(one.status()) &&
          one.status().message().rfind("one.mp4 gives 0.00 looks a second, from 1 key pictures", 0) == 0,
      "an archive with one key picture: " + std::string(one.status().message()));
  // An archive without a key picture has no look.
  SyntheticMp4 keyless;
  keyless.hevc = true;
  keyless.slice = [](uint32_t) { return 1; };
  const auto none = LookAtArchive(file("keyless.mp4", keyless), settings);
  Check(
      absl::IsFailedPrecondition(none.status()) &&
          none.status().message().rfind("keyless.mp4 gives 0.00 looks a second, from 0 key pictures", 0) == 0,
      "an archive without a key picture: " + std::string(none.status().message()));
  // Two key pictures that are shown at one time, as composition offsets can state them, are refused by the
  // index's reader: two looks of an archive that is taken have time between them.
  SyntheticMp4 same;
  same.hevc = true;
  same.sync = {0, 1};
  same.composition_offsets = {512, 0};
  settings.minimum_look_interval_ns = 0;
  const auto together = LookAtArchive(file("together.mp4", same), settings);
  const std::string_view at_one_time = " presents two pictures at one time";
  Check(
      !together.ok() && together.status().message().size() > at_one_time.size() &&
          together.status().message().substr(together.status().message().size() - at_one_time.size()) == at_one_time,
      "an archive whose two key pictures are shown at one time: " + std::string(together.status().message()));
  settings = Settings();
  // A stream that may show its pictures in another order.
  SyntheticMp4 reordering;
  reordering.hevc = true;
  reordering.sequence_sets[0].reorder = {1};
  const auto reordered = LookAtArchive(file("reordering.mp4", reordering), settings);
  Check(
      absl::IsFailedPrecondition(reordered.status()) &&
          reordered.status().message() ==
              "reordering.mp4 may show its pictures in another order than its samples have: picture n is then not "
              "sample n + 1, and a scan does not take it",
      "an archive that may reorder: " + std::string(reordered.status().message()));
  // What the index reader refuses, a scan refuses in its words.
  std::ofstream(root / "text.mp4") << "this is no MP4";
  Check(!LookAtArchive(root / "text.mp4", settings).ok(), "a file that is no MP4 is refused");
  Check(
      absl::IsNotFound(LookAtArchive(root / "absent.mp4", settings).status()), "and one that is not there is missing");

  // The pair by content, on that archive: a run of 360 to 368 samples at 30 a second.
  if (looks.ok()) {
    RunHeader run;
    for (int sample = 0; sample < 362; ++sample)
      run.pts_ns.push_back(static_cast<int64_t>(sample) * 1'000'000'000 / 30 + 777);
    Check(CheckPair(run, *looks).ok(), "a run two samples longer, whose clock begins elsewhere");
    run.pts_ns.resize(359);
    Check(absl::IsFailedPrecondition(CheckPair(run, *looks)), "a run shorter than the archive");
    run.pts_ns.clear();
    for (int sample = 0; sample < 362; ++sample)
      run.pts_ns.push_back(static_cast<int64_t>(sample) * 1'000'000'000 / 30 + (sample >= 200 ? 1'500'001 : 0));
    const absl::Status late = CheckPair(run, *looks);
    Check(
        absl::IsFailedPrecondition(late) && late.message().rfind("picture 200 of the archive lies ", 0) == 0,
        "a sample a millisecond and a half and a nanosecond off its picture: " + std::string(late.message()));
    run.pts_ns.clear();
    for (int sample = 0; sample < 362; ++sample)
      run.pts_ns.push_back(static_cast<int64_t>(sample) * 1'000'000'000 / 30 + (sample >= 200 ? 1'500'000 : 0));
    Check(CheckPair(run, *looks).ok(), "exactly a millisecond and a half is the same picture");
    run.pts_ns.clear();
    for (int sample = 0; sample < 362; ++sample)
      run.pts_ns.push_back(static_cast<int64_t>(sample) * 1'000'000'000 / 30 - (sample >= 200 ? 1'500'001 : 0));
    Check(absl::IsFailedPrecondition(CheckPair(run, *looks)), "and as far before it is refused too");
  }
}

void Numbers() {
  Evidence evidence;
  const auto read =
      [&](int64_t k, int64_t ordinal, const char* band, const char* text, double confidence, bool overlay = false) {
        EvidenceRead row;
        row.k = k;
        row.ordinal = ordinal;
        row.reader = "stock";
        row.band = band;
        row.text = text;
        row.confidence = confidence;
        row.overlay = overlay;
        evidence.reads.push_back(row);
      };
  read(0, 0, "band", "17", 0.9);
  read(0, 0, "torso", "11", 0.7); // the look counts for 17, its surer band
  read(0, 1, "band", "", 0);
  read(0, 1, "torso", "17", 0.65); // at the floor
  read(1, 0, "band", "8", 0.6499); // under it
  read(1, 0, "torso", "", 0);
  read(1, 1, "band", "99", 0.99, true); // where the run drew
  read(1, 1, "torso", "9", 0.8);
  read(2, 0, "band", "9", 0.8);
  read(2, 0, "torso", "9", 0.8);
  read(2, 3, "band", "4", 0.7);
  read(2, 3, "torso", "5", 0.7); // as sure: the first counts
  read(3, 0, "band", "9", 0.95);
  read(4, 0, "band", "21", 0.7);
  read(4, 0, "torso", "22", 0.9); // the surer band is the second
  read(5, 0, "band", "", 0);
  read(5, 0, "torso", "", 0); // a look that was read and showed no number
  const auto listed = [&](double floor) {
    std::string all;
    for (const ReadNumber& number : NumbersRead(evidence, floor))
      all += number.text + ":" + std::to_string(number.looks) + " ";
    return all;
  };
  Check(listed(0.65) == "9:3 17:2 22:1 4:1 ", "the numbers read, most often first: " + listed(0.65));
  // Without a floor every look that showed a number counts, and a look that showed none still does not.
  Check(listed(0) == "9:3 17:2 22:1 4:1 8:1 ", "with a floor of nothing: " + listed(0));
  Check(NumbersRead(Evidence(), 0.65).empty(), "no reads, no numbers");
  Check(NumbersRead(evidence, 0.96).empty(), "a floor above every read");
  // The line a scan ends with: every number where the list takes them all, and else the ones read most.
  const std::string line = NumbersSummary(NumbersRead(evidence, 0.65), 40);
  Check(
      line == "numbers read, with the looks that read each (4 numbers): 9:3 17:2 22:1 4:1",
      "a scan's last line: " + line);
  const std::string one = NumbersSummary({{"17", 2}}, 40);
  Check(one == "numbers read, with the looks that read each (1 number): 17:2", "one number: " + one);
  std::vector<ReadNumber> many;
  for (int i = 0; i < 41; ++i)
    many.push_back({std::to_string(i), 100 - i});
  const std::string most = NumbersSummary(many, 40), all = NumbersSummary(many, 41);
  const std::string head = "numbers read, with the looks that read each (41 numbers, the 40 read most): 0:100 1:99 ";
  Check(
      most.rfind(head, 0) == 0 && most.size() > 6 && most.substr(most.size() - 6) == " 39:61",
      "one number more than the line takes: " + most);
  Check(
      all.rfind("numbers read, with the looks that read each (41 numbers): 0:100 ", 0) == 0 &&
          all.substr(all.size() - 6) == " 40:60",
      "as many as the line takes: " + all);
}

void Games(const fs::path& root) {
  const ScanSettings settings = Settings();
  const fs::path game = root / "game-a";
  fs::create_directories(game);
  MadeUpRun run;
  run.samples = 61;
  run.launch = MadeUpLaunch();
  const auto touch = [&](const std::string& name) { std::ofstream(game / name) << "x"; };
  WriteRunDatabase(game / "game-a_telemetry-3.db", run);
  touch("game-a-program_4k_output-with-audio-3.mp4");
  touch("game-a-tracking_output-with-audio-3.mp4");
  touch("game-a-stitched_output-with-audio-3.mp4");
  touch("game-a-program_mobile_output-with-audio-3.mp4");
  touch("game-a-program_4k_output-with-audio-2.mp4");
  touch("game-a-program_4k_output-with-audio--late-3.mp4");

  GameScanRequest request;
  request.game = game;
  request.game_id = "game-a";
  auto found = FindGameScanSources(request, settings);
  Check(found.ok(), "a game's run is found: " + std::string(found.status().message()));
  if (found.ok()) {
    Check(found->database == game / "game-a_telemetry-3.db", "its one database");
    Check(
        found->archives.size() == 2 && found->archives[0].path == game / "game-a-program_4k_output-with-audio-3.mp4" &&
            found->archives[0].route == "program_4k" && found->archives[0].pairing == "name" &&
            found->archives[1].path == game / "game-a-tracking_output-with-audio-3.mp4" &&
            found->archives[1].route == "program",
        "the archives of its number in the order of the routes: the 4K copy, then the master; no other number, label "
        "or kind");
    Check(found->evidence_name == "shifts-3.evidence", "the evidence is named for the database");
    Check(
        found->origin.ns == 171000000000 && found->origin.source == "launch.start-time-ns",
        "the run's origin from its launch");
  }
  // An archive that is still being published is not the run's yet.
  fs::create_directories(hm::game_storage::StateDirectory(game));
  std::ofstream(hm::game_storage::StateDirectory(game) / "game-a-program_4k_output-with-audio-3.mp4.hstream-pin") << "";
  found = FindGameScanSources(request, settings);
  Check(
      found.ok() && found->archives.size() == 1 && found->archives[0].route == "program",
      "an archive that is still being published is passed over");
  fs::remove(hm::game_storage::StateDirectory(game) / "game-a-program_4k_output-with-audio-3.mp4.hstream-pin");

  // A second database: the run has to be named.
  WriteRunDatabase(game / "game-a_telemetry-2.db", run);
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsFailedPrecondition(found.status()) &&
          found.status().message() ==
              game.string() +
                  " has 2 telemetry databases (runs 2, 3): name the run with --run N, or its files with "
                  "--database and --archive",
      "two databases: " + std::string(found.status().message()));
  request.run = 2;
  found = FindGameScanSources(request, settings);
  Check(
      found.ok() && found->database == game / "game-a_telemetry-2.db" && found->archives.size() == 1 &&
          found->evidence_name == "shifts-2.evidence",
      "the run by its number");
  request.run = 9;
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsNotFound(found.status()) &&
          found.status().message() == game.string() + " has no telemetry database of run 9",
      "a run the game does not have: " + std::string(found.status().message()));
  request.run.reset();

  // A run with a label, and one whose archives are not there.
  WriteRunDatabase(game / "game-a_telemetry--late-4.db", run);
  request.run = 4;
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsNotFound(found.status()) &&
          found.status().message() ==
              game.string() +
                  " holds no archive of run 4 with the label late that a scan reads (program_4k, program): "
                  "--database FILE --archive FILE names a pair that is not named alike",
      "a run without archives: " + std::string(found.status().message()));
  touch("game-a-program_4k_output-with-audio--late-4.mp4");
  found = FindGameScanSources(request, settings);
  Check(
      found.ok() && found->archives.size() == 1 && found->evidence_name == "shifts--late-4.evidence",
      "a run with a label");
  request.run.reset();

  // Files named by a person.
  request.database = "game-a_telemetry-3.db";
  request.archive = "game-a-program_4k_output-with-audio-3.mp4";
  found = FindGameScanSources(request, settings);
  Check(
      found.ok() && found->archives.size() == 1 && found->archives[0].pairing == "name" &&
          found->database == game / "game-a_telemetry-3.db",
      "a pair that is named alike, by file names in the game");
  request.database = game / "game-a_telemetry-3.db";
  request.archive = game / "game-a-program_4k_output-with-audio-2.mp4";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsFailedPrecondition(found.status()) &&
          found.status().message() ==
              "game-a-program_4k_output-with-audio-2.mp4 carries another label or number than game-a_telemetry-3.db, "
              "and "
              "no completed receipt of a managed run names both: nothing shows that it is that run's archive. Another "
              "run "
              "of the same recording has the same length and another camera. --pairing-asserted takes your word for it",
      "an archive of another number without proof: " + std::string(found.status().message()));
  request.pairing_asserted = true;
  found = FindGameScanSources(request, settings);
  Check(
      found.ok() && found->archives[0].pairing == "asserted" && found->evidence_name == "shifts-3.evidence",
      "on a person's word");
  request.pairing_asserted = false;
  // A receipt of a managed run that names both is proof; one that did not complete, or names one, is none.
  const fs::path state = hm::game_storage::StateDirectory(game);
  const auto receipt = [&](const std::string& name, const std::string& text) { std::ofstream(state / name) << text; };
  receipt(
      "hstream-job-a.yaml",
      "state: running\nartifacts:\n  - destination: /elsewhere/game-a_telemetry-3.db\n  - destination: "
      "/elsewhere/game-a-program_4k_output-with-audio-2.mp4\n");
  receipt("hstream-job-b.yaml", "state: complete\nartifacts:\n  - destination: /elsewhere/game-a_telemetry-3.db\n");
  receipt(
      "hstream-job-j.yaml",
      "state: complete\nartifacts:\n  - destination: /elsewhere/game-a-program_4k_output-with-audio-2.mp4\n");
  receipt("hstream-job-c.yaml", "state: complete\nartifacts: [");
  receipt("hstream-job-e.yaml", "- a list\n- and no receipt\n");
  fs::create_directory(state / "hstream-job-h.yaml"); // a receipt's name on what cannot be read as a file
  receipt("hstream-job-f.yaml", "just a line of text\n");
  receipt(
      "hstream-job-g.yaml",
      "state: complete\nartifacts:\n  - /elsewhere/game-a_telemetry-3.db\n  - "
      "/elsewhere/game-a-program_4k_output-with-audio-2.mp4\n");
  receipt(
      "other-job.yaml",
      "state: complete\nartifacts:\n  - destination: /elsewhere/game-a_telemetry-3.db\n  - destination: "
      "/elsewhere/game-a-program_4k_output-with-audio-2.mp4\n");
  receipt(
      "hstream-job-i.yaml.new",
      "state: complete\nartifacts:\n  - destination: /elsewhere/game-a_telemetry-3.db\n  - destination: "
      "/elsewhere/game-a-program_4k_output-with-audio-2.mp4\n");
  Check(
      absl::IsFailedPrecondition(FindGameScanSources(request, settings).status()),
      "a receipt that did not complete, one that names the database alone, one that names the archive alone, one "
      "that cannot be read, a list, a line of text, artifacts that are no maps, a file of another name and a "
      "receipt's name with another ending are no proof");
  receipt(
      "hstream-job-d.yaml",
      "state: complete\nartifacts:\n  - a line that is no artifact\n  - kind: telemetry\n    destination: "
      "/elsewhere/game-a_telemetry-3.db\n  - kind: video\n    destination: "
      "/elsewhere/game-a-program_4k_output-with-audio-2.mp4\n");
  found = FindGameScanSources(request, settings);
  Check(
      found.ok() && found->archives[0].pairing == "receipt",
      "a completed receipt that names both, wherever the game stood then, whatever else stands among its artifacts");
  // The receipt is what pairs them, a person's word beside it or not.
  request.pairing_asserted = true;
  found = FindGameScanSources(request, settings);
  Check(found.ok() && found->archives[0].pairing == "receipt", "a receipt outranks a person's word");
  request.pairing_asserted = false;

  // What a person names and a scan does not take.
  request.archive = game / "game-a-stitched_output-with-audio-3.mp4";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsFailedPrecondition(found.status()) &&
          found.status().message() ==
              "game-a-stitched_output-with-audio-3.mp4 is the run's stitched archive: a scan reads Program pictures, "
              "and "
              "the stitched picture is mapped another way",
      "the stitched archive: " + std::string(found.status().message()));
  touch("holiday.mp4");
  request.archive = game / "holiday.mp4";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsFailedPrecondition(found.status()) &&
          found.status().message() ==
              "holiday.mp4 is not named as an archive of the game game-a: its name does not say which of the run's "
              "pictures it holds",
      "a file that is not named as an archive: " + std::string(found.status().message()));
  request.archive = game / "game-a-program_4k_output-with-audio-3.mp4";
  std::ofstream(state / "game-a-program_4k_output-with-audio-3.mp4.hstream-pin") << "";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsFailedPrecondition(found.status()) &&
          found.status().message() ==
              "game-a-program_4k_output-with-audio-3.mp4 is still being published: scan it when its run has finished",
      "an archive that is still being published: " + std::string(found.status().message()));
  fs::remove(state / "game-a-program_4k_output-with-audio-3.mp4.hstream-pin");
  // The run's master, which is published as its tracking output, and its mobile copy are Program pictures
  // too, whatever the routes are.
  touch("game-a-program_mobile_output-with-audio-3.mp4");
  for (const auto& [kind, name] :
       {std::pair<std::string, std::string>{"program", "game-a-tracking_output-with-audio-3.mp4"},
        std::pair<std::string, std::string>{"program_mobile", "game-a-program_mobile_output-with-audio-3.mp4"}}) {
    request.archive = name;
    found = FindGameScanSources(request, settings);
    Check(
        found.ok() && found->archives.size() == 1 && found->archives[0].route == kind &&
            found->archives[0].path == game / name,
        "a named " + kind + " archive is taken: " + std::string(found.status().message()));
  }
  fs::remove(game / "game-a-program_mobile_output-with-audio-3.mp4");
  request.archive = game / "nothing.mp4";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsNotFound(found.status()) && found.status().message() == (game / "nothing.mp4").string() + " is not there",
      "an archive that is not there: " + std::string(found.status().message()));
  // A directory is no file, whatever its name.
  fs::create_directory(game / "game-a-program_4k_output-with-audio-7.mp4");
  request.archive = game / "game-a-program_4k_output-with-audio-7.mp4";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsNotFound(found.status()) &&
          found.status().message() == (game / "game-a-program_4k_output-with-audio-7.mp4").string() + " is not there",
      "a directory with an archive's name: " + std::string(found.status().message()));
  fs::remove(game / "game-a-program_4k_output-with-audio-7.mp4");
  // A name without a directory is a file of the game; a path with one is taken as it is written.
  request.archive = "elsewhere/game-a-program_4k_output-with-audio-3.mp4";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsNotFound(found.status()) &&
          found.status().message() == "elsewhere/game-a-program_4k_output-with-audio-3.mp4 is not there",
      "a path with a directory is not looked for in the game: " + std::string(found.status().message()));
  request.archive = game / "nothing.mp4";
  request.database = game / "nothing.db";
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsNotFound(found.status()) && found.status().message() == (game / "nothing.db").string() + " is not there",
      "a database that is not there: " + std::string(found.status().message()));
  request.archive.reset();
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsInvalidArgument(found.status()) &&
          found.status().message() == "--database and --archive name a pair: give both or neither",
      "a database without its archive: " + std::string(found.status().message()));
  request.archive = game / "game-a-program_4k_output-with-audio-3.mp4";
  request.database = game / "game-a_telemetry-3.db";
  request.run = 3;
  found = FindGameScanSources(request, settings);
  Check(
      absl::IsInvalidArgument(found.status()) &&
          found.status().message() ==
              "--run names the game's run by its number; --database and --archive name its files",
      "a run's number beside its files: " + std::string(found.status().message()));
  request.run.reset();
  request.database.reset();
  request.archive.reset();

  // A run that records no start: the refusal says what to pass, and a person's word is taken.
  MadeUpRun unstarted = run;
  unstarted.launch = "schema: hstream-run-configuration-v1\nresolved: {}\n";
  const fs::path other = root / "game-b";
  fs::create_directories(other);
  WriteRunDatabase(other / "game-b_telemetry-1.db", [&] {
    MadeUpRun named = unstarted;
    named.game_id = "game-b";
    return named;
  }());
  std::ofstream(other / "game-b-program_4k_output-with-audio-1.mp4") << "x";
  GameScanRequest second;
  second.game = other;
  second.game_id = "game-b";
  found = FindGameScanSources(second, settings);
  Check(
      absl::IsFailedPrecondition(found.status()) &&
          found.status().message().find("is not recorded") != std::string::npos &&
          found.status().message().size() > 60 &&
          found.status().message().substr(found.status().message().size() - 58) ==
              ". --game-start TIME says at which game time the run begins",
      "a run that records no start: " + std::string(found.status().message()));
  // A completed receipt in the game that names the database says when the run began.
  fs::create_directories(hm::game_storage::StateDirectory(other));
  std::ofstream(hm::game_storage::StateDirectory(other) / "hstream-job-s.yaml")
      << "state: complete\nstart_time_ms: 7000\nartifacts:\n  - destination: /elsewhere/game-b_telemetry-1.db\n";
  found = FindGameScanSources(second, settings);
  Check(
      found.ok() && found->origin.ns == 7'000'000'000 && found->origin.source == "receipt",
      "a start a receipt of the game states: " + std::string(found.status().message()));
  fs::remove(hm::game_storage::StateDirectory(other) / "hstream-job-s.yaml");
  second.game_start_ns = 5'000'000'000;
  found = FindGameScanSources(second, settings);
  Check(found.ok() && found->origin.ns == 5'000'000'000 && found->origin.source == "person", "a start a person gives");
  // A start that is no time within a day is refused in the words of whoever reads starts.
  second.game_start_ns = int64_t{25} * 3600 * 1'000'000'000;
  found = FindGameScanSources(second, settings);
  Check(
      absl::IsInvalidArgument(found.status()) &&
          found.status().message() == "the start given for the run is no time within a day of game time",
      "a start past a day: " + std::string(found.status().message()));
  second.game_start_ns = 5'000'000'000;

  // Two databases of one number, one of them with a label: the number is said once.
  {
    const fs::path twins = root / "game-c";
    fs::create_directories(twins);
    MadeUpRun twin = run;
    twin.game_id = "game-c";
    WriteRunDatabase(twins / "game-c_telemetry-3.db", twin);
    WriteRunDatabase(twins / "game-c_telemetry--late-3.db", twin);
    GameScanRequest both;
    both.game = twins;
    both.game_id = "game-c";
    found = FindGameScanSources(both, settings);
    Check(
        absl::IsFailedPrecondition(found.status()) &&
            found.status().message() ==
                twins.string() +
                    " has 2 telemetry databases (runs 3): name the run with --run N, or its files with --database "
                    "and --archive",
        "two databases of one number: " + std::string(found.status().message()));
  }
  // A database a person names that is not named as a run's: nothing names its evidence.
  {
    std::ofstream(game / "notes.db") << "x";
    GameScanRequest odd;
    odd.game = game;
    odd.game_id = "game-a";
    odd.database = game / "notes.db";
    odd.archive = game / "game-a-program_4k_output-with-audio-3.mp4";
    odd.pairing_asserted = true;
    found = FindGameScanSources(odd, settings);
    Check(
        absl::IsFailedPrecondition(found.status()) &&
            found.status().message() ==
                "notes.db is not named as a run's telemetry database, and a run's evidence is named for its database",
        "a database of another name: " + std::string(found.status().message()));
    fs::remove(game / "notes.db");
  }
  // A name without a directory is looked for where the command stands first, and then in the game.
  {
    const fs::path stands = root / "stands";
    fs::create_directories(stands);
    fs::copy_file(game / "game-a_telemetry-3.db", stands / "game-a_telemetry-3.db");
    std::ofstream(stands / "game-a-program_4k_output-with-audio-3.mp4") << "x";
    const fs::path before = fs::current_path();
    fs::current_path(stands);
    GameScanRequest bare;
    bare.game = game;
    bare.game_id = "game-a";
    bare.database = "game-a_telemetry-3.db";
    bare.archive = "game-a-program_4k_output-with-audio-3.mp4";
    found = FindGameScanSources(bare, settings);
    fs::current_path(before);
    Check(
        found.ok() && found->database == fs::path("game-a_telemetry-3.db") && found->archives.size() == 1 &&
            found->archives[0].path == fs::path("game-a-program_4k_output-with-audio-3.mp4"),
        "names that are files where the command stands are those files: " + std::string(found.status().message()));
  }
  // No database, and no game.
  fs::create_directories(root / "empty");
  GameScanRequest none;
  none.game = root / "empty";
  none.game_id = "empty";
  found = FindGameScanSources(none, settings);
  Check(
      absl::IsNotFound(found.status()) &&
          found.status().message() ==
              (root / "empty").string() +
                  " has no telemetry database of a completed run of the game empty (--game-id names "
                  "the game where the directory's name is not its id)",
      "a game without a database: " + std::string(found.status().message()));
  none.game = root / "nowhere";
  found = FindGameScanSources(none, settings);
  Check(
      absl::IsNotFound(found.status()) &&
          found.status().message() == (root / "nowhere").string() + " is not a game directory",
      "a directory that is not there: " + std::string(found.status().message()));
  std::ofstream(root / "a-file") << "x";
  none.game = root / "a-file";
  found = FindGameScanSources(none, settings);
  Check(
      absl::IsNotFound(found.status()) &&
          found.status().message() == (root / "a-file").string() + " is not a game directory",
      "a file is no game: " + std::string(found.status().message()));

  // ---- Publication: a complete work file becomes the game's evidence; one that is not complete does not.
  MadeUpRun whole;
  const Game made = MakeGame(root, "publish", whole);
  const auto plan = Plan(made);
  if (!plan.ok()) {
    Check(false, "the run to publish is planned: " + std::string(plan.status().message()));
    return;
  }
  const fs::path work = root / "publish.work";
  PatternReader reader;
  const Scanned stopped = Scan(made, *plan, work, 2, reader, [&] { return reader.calls >= 3; });
  Check(absl::IsCancelled(stopped.status), "a scan that is stopped");
  Waiting waiting;
  absl::Status published = PublishGameEvidence(game, work, "shifts-3.evidence", std::chrono::milliseconds(50), waiting);
  Check(absl::IsFailedPrecondition(published), "is not published: " + std::string(published.message()));
  Check(!fs::exists(ShiftDirectory(game) / "shifts-3.evidence"), "and nothing of that name stands in the game");
  PatternReader rest;
  Check(Scan(made, *plan, work, 2, rest).status.ok(), "the scan goes on");
  published = PublishGameEvidence(game, work, "shifts-3.evidence", std::chrono::milliseconds(50), waiting);
  Check(published.ok(), "and is published: " + std::string(published.message()));
  const auto evidence = ReadEvidence(ShiftDirectory(game) / "shifts-3.evidence");
  const auto original = ReadEvidence(work);
  Check(
      evidence.ok() && original.ok() && Differs(*evidence, *original).empty(),
      "the game's evidence is the work file's");
  Check(fs::exists(work), "the work file stays for its owner to remove");
  size_t left = 0;
  for (const auto& entry : fs::directory_iterator(ShiftDirectory(game) / "work")) {
    (void)entry;
    ++left;
  }
  Check(left == 0, "nothing is left in the shift directory's work");
  size_t beside = 0;
  for (const auto& entry : fs::directory_iterator(ShiftDirectory(game)))
    beside += entry.path().filename().string().find("evidence") != std::string::npos;
  Check(beside == 1, "and one file of that name stands there, with no journal beside it");
  // Published again, it replaces the file whole.
  Check(
      PublishGameEvidence(game, work, "shifts-3.evidence", std::chrono::milliseconds(50), waiting).ok(),
      "a second publication replaces the first");
  // A shift directory that takes no new directory: the work directory cannot be made, and the system says why.
  if (::geteuid() != 0) {
    fs::remove(ShiftDirectory(game) / "work");
    ::chmod(ShiftDirectory(game).c_str(), 0500);
    published = PublishGameEvidence(game, work, "shifts-3.evidence", std::chrono::milliseconds(50), waiting);
    ::chmod(ShiftDirectory(game).c_str(), 0700);
    Check(
        absl::IsUnknown(published) &&
            published.message() == "cannot make " + (ShiftDirectory(game) / "work").string() + ": Permission denied",
        "a work directory that cannot be made: " + std::string(published.message()));
  } else {
    std::cout << "SKIPPED: the test runs as root, for whom every directory takes a new one: a shift directory "
                 "whose work directory cannot be made was not tried\n";
  }
  // A game whose inventory cannot be refreshed has its evidence all the same, and both are said.
  {
    const fs::path unlisted = root / "unlisted";
    fs::create_directories(hm::game_storage::StateDirectory(unlisted) / ".manifest.lock");
    published = PublishGameEvidence(unlisted, work, "shifts-3.evidence", std::chrono::milliseconds(50), waiting);
    Check(
        absl::IsUnknown(published) &&
            published.message().rfind(
                "shifts-3.evidence is published, but the game's inventory could not be refreshed: ", 0) == 0 &&
            fs::exists(ShiftDirectory(unlisted) / "shifts-3.evidence"),
        "evidence whose game's inventory cannot be refreshed: " + std::string(published.message()));
    // That answer is of evidence that is in the game, as the answer of a directory that could not be synced is;
    // no other is, and it is not told by its words.
    Check(
        GameEvidenceIsPublished(published) && !PublishedUnflushed(published) &&
            !GameEvidenceIsPublished(absl::OkStatus()) &&
            !GameEvidenceIsPublished(absl::UnknownError(std::string(published.message()))),
        "the answer of evidence that is published and not listed is told from every other");
  }
  // A stop before the lock is asked for writes nothing.
  Waiting stopping;
  stopping.cancelled = [] { return true; };
  fs::remove(ShiftDirectory(game) / "shifts-3.evidence");
  published = PublishGameEvidence(game, work, "shifts-3.evidence", std::chrono::milliseconds(50), stopping);
  Check(
      absl::IsCancelled(published) && !fs::exists(ShiftDirectory(game) / "shifts-3.evidence"),
      "a stop before the copy publishes nothing");
}

} // namespace

int main() {
  const char* temporary = std::getenv("TEST_TMPDIR");
  std::string made =
      (fs::path(temporary != nullptr && *temporary != '\0' ? temporary : "/tmp") / "shift-scan-XXXXXX").string();
  if (::mkdtemp(made.data()) == nullptr) {
    std::cerr << "FAIL: no directory for the test's files\n";
    return 1;
  }
  try {
    Plans(made);
    Rates(made);
    Scans(made);
    Commits(made);
    Archives(made);
    Numbers();
    Games(made);
  } catch (const std::exception& failure) {
    ++failures;
    std::cerr << "FAIL: " << failure.what() << '\n';
  }
  std::error_code ignored;
  fs::remove_all(made, ignored);
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_scan_test: every check passed\n";
  return 0;
}
