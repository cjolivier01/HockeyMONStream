// What a launch's scoreboard settings become for the shared play cropper.
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

#include "absl/strings/escaping.h"
#include "absl/strings/str_split.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/program/ScoreboardCropperProperties.h"
#include "hstream/src/libs/program/ScoreboardReadingProperty.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
// The cropper reads its private configuration as `key=value` entries between
// semicolons. Every entry here must be one, and no key may repeat.
std::map<std::string, std::string> Entries(const std::string& text) {
  Check(!text.empty() && text.front() == ';', "The properties do not start an entry: " + text);
  std::map<std::string, std::string> entries;
  for (const auto& entry : absl::StrSplit(text.substr(1), ';')) {
    const std::string item(entry);
    const auto equals = item.find('=');
    Check(equals != std::string::npos && equals > 0 && equals + 1 < item.size(), "Not a key=value entry: " + item);
    Check(
        item.find('=', equals + 1) == std::string::npos, "A value holds the separator the cropper splits at: " + item);
    Check(entries.emplace(item.substr(0, equals), item.substr(equals + 1)).second, "Repeated key in " + text);
  }
  return entries;
}
// The scale as the cropper reads it (playcropper.cpp, `scoreboard-scale`): a
// stream extraction that must consume the whole value.
double CropperScale(const std::string& value) {
  double scale = 0;
  std::istringstream input(value);
  Check(
      bool(input >> scale) && (input >> std::ws).eof() && std::isfinite(scale) && scale > 0,
      "The cropper would refuse the scale " + value);
  return scale;
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected the baseline and the streaming structural YAML");
    const auto baseline = YAML::LoadFile(argv[1]), native = YAML::LoadFile(argv[2]);
    const std::filesystem::path directory = "/games/a game";
    const auto resolve = [&](const YAML::Node& game, const std::vector<std::string>& options = {}) {
      const auto config =
          hm::config::ResolveProgramConfiguration(baseline, YAML::Node(YAML::NodeType::Map), game, native, options);
      Check(config.ok(), config.status().ToString());
      return hm::program::ResolveScoreboardCropperProperties(*config, directory, 3840, 2160);
    };
    const auto saved = YAML::Load(
        "rink: {stitched_output_generation: saved, scoreboard: {perspective_polygon: "
        "[[100, 100], [300.25, 100], [12345.678, 200], [100, 200]]}}");

    // The structural file leaves the scoreboard on. Saved corners go to the
    // cropper with the sizes as configured, and name the output they belong to.
    auto result = resolve(saved);
    Check(result.ok(), result.status().ToString());
    auto entries = Entries(result->text);
    Check(
        !result->camera && !result->unselected && result->saved_generation == "saved" && entries.size() == 8 &&
            entries.at("show-scoreboard") == "1" && entries.at("scoreboard-projected-width") == "%10" &&
            entries.at("scoreboard-projected-height") == "%20" && CropperScale(entries.at("scoreboard-scale")) == 1.0 &&
            entries.at("scoreboard-position") == "upper-left" && entries.at("scoreboard-flip-horizontal") == "0" &&
            entries.at("scoreboard-flip-vertical") == "0",
        "Baseline scoreboard properties changed: " + result->text);
    // Each coordinate reads back as the float that was saved.
    const std::vector<std::string> corners = absl::StrSplit(entries.at("scoreboard-perspective-polygon"), ',');
    const float expected[] = {100, 100, 300.25f, 100, 12345.678f, 200, 100, 200};
    Check(corners.size() == 8, "The polygon is not eight coordinates");
    for (size_t i = 0; i < 8; ++i)
      Check(std::stof(corners[i]) == expected[i], "A polygon coordinate lost precision: " + corners[i]);
    // Nothing reads this board, so the stitcher tones it with the rest of the panorama.
    Check(
        !result->panoramic_readings && result->stitcher.empty(),
        "Saved corners without a reader changed the stitcher's tone: " + result->stitcher);

    result = resolve(
        saved,
        {"rink.scoreboard.position=upper-right,rink.scoreboard.flip_horizontal=true,rink.scoreboard.scoreboard_scale=0.75",
         "rink.scoreboard.projected_width=480"});
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        entries.at("scoreboard-position") == "upper-right" && entries.at("scoreboard-flip-horizontal") == "1" &&
            entries.at("scoreboard-flip-vertical") == "0" && CropperScale(entries.at("scoreboard-scale")) == 0.75 &&
            entries.at("scoreboard-projected-width") == "480",
        "Placement, flip, scale or size options did not reach the cropper: " + result->text);

    // A scale the resolver accepts in a form the cropper's own parse does not
    // take still reaches the cropper as that number.
    for (const auto& [spelling, number] :
         {std::pair<std::string, double>{"0x1.8p-1", 0.75},
          {"7.5e-1", 0.75},
          {"0.1", 0.1},
          {"3", 3.0},
          {"0.12345678901234567", 0.12345678901234567}}) {
      result = resolve(saved, {"rink.scoreboard.scoreboard_scale=" + spelling});
      Check(result.ok(), result.status().ToString());
      Check(
          CropperScale(Entries(result->text).at("scoreboard-scale")) == number,
          "The cropper would not read the scale " + spelling + ": " + result->text);
    }

    // The four zeros switch the scoreboard off and the overlay stays on: the
    // cropper is given them with the placement, so that corners the operator
    // chooses while it runs are drawn. They name no output.
    auto unset = YAML::Clone(saved);
    unset["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[0,0],[0,0],[0,0],[0,0]]");
    result = resolve(unset, {"rink.scoreboard.position=upper-center"});
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        !result->camera && !result->unselected && result->saved_generation.empty() && entries.size() == 8 &&
            entries.at("show-scoreboard") == "1" && entries.at("scoreboard-perspective-polygon") == "0,0,0,0,0,0,0,0" &&
            entries.at("scoreboard-projected-width") == "%10" && entries.at("scoreboard-projected-height") == "%20" &&
            CropperScale(entries.at("scoreboard-scale")) == 1.0 && entries.at("scoreboard-position") == "upper-center",
        "The switched-off scoreboard lost its overlay or its placement: " + result->text);
    // Corners nobody has chosen: the cropper gets the placement and no
    // polygon, and asks for them itself, which the caller is told. Such a
    // game has no output to name, and may not have a stitched-output
    // generation saved at all.
    for (const auto& game :
         {YAML::Node(YAML::NodeType::Map), YAML::Load("rink: {stitched_output_generation: saved}")}) {
      result = resolve(game, {"rink.scoreboard.scoreboard_scale=0.5,rink.scoreboard.flip_vertical=true"});
      Check(result.ok(), "A scoreboard without saved corners was refused: " + result.status().ToString());
      entries = Entries(result->text);
      Check(
          !result->camera && result->unselected && result->saved_generation.empty() && entries.size() == 7 &&
              !entries.count("scoreboard-perspective-polygon") && entries.at("show-scoreboard") == "1" &&
              entries.at("scoreboard-projected-width") == "%10" && entries.at("scoreboard-projected-height") == "%20" &&
              CropperScale(entries.at("scoreboard-scale")) == 0.5 &&
              entries.at("scoreboard-position") == "upper-left" && entries.at("scoreboard-flip-horizontal") == "0" &&
              entries.at("scoreboard-flip-vertical") == "1",
          "The unselected scoreboard's properties are not the overlay and its placement: " + result->text);
    }
    // Only the switch turns the overlay off, and then nothing else is sent.
    for (const auto& game : {saved, unset, YAML::Node(YAML::NodeType::Map)}) {
      result = resolve(game, {"pipeline.hmplaycropper.show-scoreboard=0"});
      Check(
          result.ok() && result->text == ";show-scoreboard=0" && !result->unselected,
          "The switch did not turn the scoreboard off");
    }

    const auto layout = std::filesystem::absolute(
        std::filesystem::path(argv[1]).parent_path() / "scoreboard-layouts/city-national.json");
    std::ifstream file(layout);
    Check(file.good(), "Bundled scoreboard fixture is missing");
    const std::string profile(std::istreambuf_iterator<char>(file), {});
    auto reading = YAML::Clone(saved);
    reading["rink"]["scoreboard"]["readings"]["layout"] = layout.string();
    reading["rink"]["scoreboard"]["display"] = "both";
    reading["rink"]["scoreboard"]["readings"]["per_second"] = 30;
    reading["rink"]["scoreboard"]["teams"]["home"]["name"] = "O'Brien & Sons (U18)-AAA";
    const std::string icon =
        "iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAYAAAD0In-KAAAAEUlEQVR4nGP4z8Dwn-E_QwMAEHkDfiHA_Y0AAAAASUVORK5CYII";
    reading["rink"]["scoreboard"]["teams"]["home"]["icon"] = icon;
    reading["rink"]["scoreboard"]["teams"]["away"]["color"] = "#ac001C";
    result = resolve(
        reading,
        {"pipeline.hmplaycropper.show-scoreboard=0",
         "rink.scoreboard.teams.home.color=#07fFaB,rink.scoreboard.teams.away.name=null"});
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        result->panoramic_readings && result->saved_generation == "saved" && entries.at("show-scoreboard") == "0" &&
            entries.count("scoreboard-perspective-polygon"),
        "A hidden board must retain its reading clock and corners");
    // The reader samples those corners in the panorama, which this runner's stitcher tones. The
    // stitcher is given the same corners, as its one private entry, to leave them ungraded.
    const auto ungraded = Entries(result->stitcher);
    Check(
        ungraded.size() == 1 &&
            ungraded.at("scoreboard-ungraded-polygon") == entries.at("scoreboard-perspective-polygon"),
        "A board read in the panorama must reach the stitcher as the cropper's corners: " + result->stitcher);
    auto missing = YAML::Clone(reading);
    missing["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node();
    missing["rink"]["scoreboard"]["display"] = "generated";
    // A board that is read and has no corners yet: the cropper asks for them at its first picture,
    // with the overlay shown or hidden, and such a launch needs the runner with the selector. The
    // stitcher gets no corners at launch; the run gives it the ones the operator chooses.
    for (const char* visible : {"0", "1"}) {
      const std::vector<std::string> options{std::string("pipeline.hmplaycropper.show-scoreboard=") + visible};
      const auto unchosen = resolve(missing, options);
      Check(unchosen.ok(), "A board read without corners was refused: " + unchosen.status().ToString());
      const auto asked = Entries(unchosen->text);
      Check(
          unchosen->unselected && unchosen->panoramic_readings && unchosen->stitcher.empty() &&
              unchosen->saved_generation.empty() && !asked.count("scoreboard-perspective-polygon") &&
              asked.at("show-scoreboard") == visible && asked.count("scoreboard-readings"),
          "A board read without corners must reach the cropper unselected, with its reader: " + unchosen->text);
      const auto config =
          hm::config::ResolveProgramConfiguration(baseline, YAML::Node(YAML::NodeType::Map), missing, native, options);
      Check(config.ok(), config.status().ToString());
      const auto needs = hm::program::ProgramScoreboardUnselected(*config);
      Check(needs.ok() && *needs, "A board read without corners does not need the selector");
    }
    // The four zeros are no corners: the reader has nothing to read there, and the stitcher nothing to leave.
    auto zeros = YAML::Clone(reading);
    zeros["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[0,0],[0,0],[0,0],[0,0]]");
    const auto switched_off = resolve(zeros);
    Check(
        switched_off.ok() && !switched_off->unselected && switched_off->stitcher.empty(),
        "Switched-off corners were given to the stitcher to leave untoned");
    // The run still reads the panorama once corners are chosen, by the footer or again after a rotation during
    // Play has retired them: it has to know that, to give its stitcher the corners a selection saves.
    Check(
        switched_off->panoramic_readings,
        "A launch that reads the board with its corners switched off does not say that its reader reads the panorama");
    auto payload = hm::program::DecodeReadingProperty(entries.at("scoreboard-readings"));
    Check(
        payload.ok() && payload->display == hm::scoreboard::DisplayMode::kBoth && payload->profile == profile &&
            payload->per_second == 30 && !payload->log_readings && payload->teams &&
            payload->teams->home.name == "O'Brien & Sons (U18)-AAA" && payload->teams->away.name == "null" &&
            payload->teams->home.rgb == 0x07ffab && payload->teams->away.rgb == 0xac001c && payload->teams->home.icon &&
            payload->teams->home.icon->encoded == icon &&
            payload->teams->home.icon->rgba == std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 128} &&
            !payload->teams->away.icon,
        "The cropper must receive the admitted layout, rate, and exact team labels and logos");
    const auto round_trip = hm::program::DecodeReadingProperty(hm::program::EncodeReadingProperty(*payload));
    Check(
        round_trip.ok() && round_trip->teams && round_trip->teams->home.icon &&
            round_trip->teams->home.icon->encoded == icon &&
            round_trip->teams->home.icon->rgba == payload->teams->home.icon->rgba,
        "The native scoreboard property did not preserve the encoded logo through a round trip");
    // A browser seek gives a new cropper the very same launch properties.
    // Recover the active selection, including a fit changed during corner review.
    {
      char temporary[] = "/tmp/scoreboard-rebuild-XXXXXX";
      Check(mkdtemp(temporary) != nullptr, "Could not create a playback directory");
      const auto path = std::filesystem::path(temporary) / "selected-layout.json";
      std::ofstream(path) << R"({"generation":"7","key":"managed:edited","alignment":{},"profile":)" << profile << '}';
      setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", temporary, 1);
      auto active = *payload;
      Check(active.LoadEditorLayout(7).value_or(false), "Could not apply a layout before seek");
      active.alignment = hm::scoreboard::LayoutBox{10, 20, 580, 275};
      Check(active.SaveEditorAlignment().ok(), "Could not keep the reviewed alignment");
      const auto rebuilt = hm::program::DecodeReadingProperty(entries.at("scoreboard-readings"));
      Check(
          rebuilt.ok() && rebuilt->layout_key == "managed:edited" && rebuilt->profile == active.profile &&
              rebuilt->alignment == active.alignment && rebuilt->teams && rebuilt->per_second == payload->per_second,
          "A seek restored the launch layout or lost the reviewed alignment");
      unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
      std::filesystem::remove(path);
      std::filesystem::remove(temporary);
    }
    const auto logging = resolve(reading, {"rink.scoreboard.readings.log=true"});
    Check(logging.ok(), logging.status().ToString());
    const auto logging_payload = hm::program::DecodeReadingProperty(Entries(logging->text).at("scoreboard-readings"));
    Check(logging_payload.ok() && logging_payload->log_readings, "The CLI logging override did not reach the cropper");
    // The baseline keeps a run's readings, and a launch that says otherwise keeps none.
    Check(payload->record_timeline, "The baseline's choice to keep a run's readings did not reach the cropper");
    const auto dropping = resolve(reading, {"rink.scoreboard.readings.record=false"});
    Check(dropping.ok(), dropping.status().ToString());
    const auto dropping_payload = hm::program::DecodeReadingProperty(Entries(dropping->text).at("scoreboard-readings"));
    Check(
        dropping_payload.ok() && !dropping_payload->record_timeline && !dropping_payload->log_readings,
        "A launch that keeps no timeline told the cropper to post its readings");
    auto corrupt = *payload;
    corrupt.teams->away.name = " Bad";
    Check(
        !hm::program::DecodeReadingProperty(hm::program::EncodeReadingProperty(corrupt)).ok(),
        "The cropper accepted an invalid team in its native property");
    corrupt.teams.reset();
    Check(
        !hm::program::DecodeReadingProperty(hm::program::EncodeReadingProperty(corrupt)).ok(),
        "The cropper supplied its own team labels");
    corrupt.display = hm::scoreboard::DisplayMode::kReal;
    Check(
        hm::program::DecodeReadingProperty(hm::program::EncodeReadingProperty(corrupt)).ok(),
        "A read without a graphic needs no team labels");

    // The independent camera replaces the saved corners. Its settings travel as
    // one unpadded base64 value, which the cropper pads and decodes.
    auto camera = YAML::Clone(saved);
    camera["rink"]["scoreboard"]["camera"] = YAML::Load(
        "{enabled: true, files: [board.mp4], source_dimensions: [640, 320], "
        "polygon: [[0, 0], [639, 0], [639, 319], [0, 319]], start_offset: '-00:00:59.0000'}");
    result = resolve(camera);
    Check(result.ok(), result.status().ToString());
    entries = Entries(result->text);
    Check(
        result->camera && !result->unselected && result->saved_generation.empty() &&
            !entries.count("scoreboard-perspective-polygon") && entries.at("show-scoreboard") == "1" &&
            entries.at("scoreboard-projected-width") == "%10",
        "The scoreboard camera's properties changed: " + result->text);
    // A board read from its own camera is not read in the panorama, with a layout or without.
    auto camera_reading = YAML::Clone(camera);
    camera_reading["rink"]["scoreboard"]["readings"]["layout"] = layout.string();
    const auto read_by_camera = resolve(camera_reading);
    Check(read_by_camera.ok(), read_by_camera.status().ToString());
    Check(
        result->stitcher.empty() && read_by_camera->camera && read_by_camera->stitcher.empty(),
        "The scoreboard camera's board changed the stitcher's tone");

    // Playback of the panorama alone has no cropper, and its stitcher tones the panorama too. It
    // gets the entry a Program run gives its stitcher when the corners were saved for the output
    // it stitches, and none for another output, without a reader or for the scoreboard camera.
    const auto playback =
        [&](const YAML::Node& game, const std::string& generation, const std::vector<std::string>& options = {}) {
          const auto config =
              hm::config::ResolveProgramConfiguration(baseline, YAML::Node(YAML::NodeType::Map), game, native, options);
          Check(config.ok(), config.status().ToString());
          return hm::program::StitchedPlaybackUngradedCorners(*config, directory, 3840, 2160, generation);
        };
    const auto program_run = resolve(reading);
    Check(program_run.ok() && !program_run->stitcher.empty(), "The Program run of the reading game has no entry");
    Check(
        playback(reading, "saved") == program_run->stitcher,
        "Stitched playback of the output the corners were saved for must leave them ungraded as Program does: " +
            playback(reading, "saved"));
    Check(
        playback(reading, "another").empty() && playback(reading, "").empty(),
        "Stitched playback left corners ungraded that were saved for another stitched output");
    Check(
        playback(saved, "saved").empty() && playback(camera_reading, "saved").empty() &&
            playback(camera_reading, "").empty(),
        "Stitched playback changed the stitcher's tone for a board that is not read in the panorama");
    // A board nobody has chosen corners for gives it none: nothing is saved to leave. Settings that
    // stop a Program run do not stop this one, and give it no entry either.
    Check(
        resolve(missing).ok() && playback(missing, "saved").empty() && playback(missing, "").empty() &&
            !resolve(reading, {"rink.scoreboard.resize_filter=nearest"}).ok() &&
            playback(reading, "saved", {"rink.scoreboard.resize_filter=nearest"}).empty(),
        "A board without corners, or settings a Program run refuses, must give stitched playback no entry");
    auto encoded = entries.at("scoreboard-camera");
    while (encoded.size() % 4)
      encoded.push_back('=');
    std::string decoded;
    Check(absl::Base64Unescape(encoded, &decoded), "The camera settings are not base64");
    const auto prepared = YAML::Load(decoded);
    Check(
        prepared["game_directory"].as<std::string>() == directory.string() &&
            prepared["resize_filter"].as<std::string>() == "bilinear" && prepared["sharpen_amount"].as<double>() == 0 &&
            prepared["camera"]["enabled"].as<bool>() &&
            prepared["camera"]["files"][0].as<std::string>() == "board.mp4" &&
            prepared["camera"]["source_dimensions"].as<std::vector<int>>() == std::vector<int>{640, 320} &&
            prepared["camera"]["polygon"].as<std::vector<std::vector<int>>>() ==
                std::vector<std::vector<int>>{{0, 0}, {639, 0}, {639, 319}, {0, 319}} &&
            prepared["camera"]["start_offset"].as<std::string>() == "-00:00:59.0000" &&
            prepared["camera"]["queue_frames"].as<int>() ==
                baseline["rink"]["scoreboard"]["camera"]["queue_frames"].as<int>(),
        "The camera settings did not survive encoding: " + decoded);

    // The camera's timeline counts the first frame at or after the requested
    // start, on the game's clock. At 25 frames a second: a start of zero is
    // frame 0, also when a camera's saved start puts the first pair at 30 ms;
    // 20 ms and 40 ms are frame 1; a millisecond later is frame 2.
    using hm::program::ScoreboardCameraTimeline;
    Check(
        ScoreboardCameraTimeline(0, 25, 1) == ";scoreboard-camera-timeline=0,25,1" &&
            ScoreboardCameraTimeline(20'000'000, 25, 1) == ";scoreboard-camera-timeline=1,25,1" &&
            ScoreboardCameraTimeline(40'000'000, 25, 1) == ";scoreboard-camera-timeline=1,25,1" &&
            ScoreboardCameraTimeline(41'000'000, 25, 1) == ";scoreboard-camera-timeline=2,25,1",
        "The scoreboard camera's first frame is not the first at or after the start");
    // One minute into a 59.94 recording is between frames 3596 and 3597, and
    // ten hours in stays exact.
    Check(
        ScoreboardCameraTimeline(60'000'000'000, 60000, 1001) == ";scoreboard-camera-timeline=3597,60000,1001" &&
            ScoreboardCameraTimeline(36'000'000'000'000, 60000, 1001) ==
                ";scoreboard-camera-timeline=2157843,60000,1001",
        "The scoreboard camera's timeline lost precision");
    // The same timeline for the cropper's event at a seek, without the key.
    Check(
        hm::program::ScoreboardCameraTimelineValue(41'000'000, 25, 1) == "2,25,1" &&
            hm::program::ScoreboardCameraTimelineValue(60'000'000'000, 60000, 1001) == "3597,60000,1001",
        "The scoreboard camera's timeline for a seek differs from the one at the start");
    // At a seek the frame is the first pair's and the pairs the seek's pair
    // lies after it: the place that was asked for does not enter it.
    Check(
        hm::program::ScoreboardCameraTimelineValue(60'000'000'000, 60000, 1001, 0) == "3597,60000,1001" &&
            hm::program::ScoreboardCameraTimelineValue(60'000'000'000, 60000, 1001, 2) == "3599,60000,1001",
        "The scoreboard camera's timeline at a seek is not the first pair's frame and the pairs on from it");

    // A zero sharpening spelled as the resolver takes it and the cropper does
    // not reaches the cropper as the number.
    result = resolve(camera, {"rink.scoreboard.sharpen_amount=0x0p0"});
    Check(result.ok(), result.status().ToString());
    encoded = Entries(result->text).at("scoreboard-camera");
    while (encoded.size() % 4)
      encoded.push_back('=');
    Check(absl::Base64Unescape(encoded, &decoded), "The camera settings are not base64");
    Check(
        YAML::Load(decoded)["sharpen_amount"].as<double>() == 0 &&
            YAML::Load(decoded)["resize_filter"].as<std::string>() == "bilinear",
        "The camera's filter settings did not reach the cropper as it reads them: " + decoded);

    // The cropper scales the scoreboard camera's size before it drops the
    // fraction: 0.125% of 2160 is 2.7, and three quarters of that is still two
    // pixels. For saved corners it drops the fraction first, and three quarters
    // of two pixels is too small. The adapter accepts and refuses with it.
    const std::vector<std::string> small = {
        "rink.scoreboard.projected_width=6,rink.scoreboard.projected_height=%0.125,rink.scoreboard.scoreboard_scale=0.75"};
    Check(
        resolve(camera, small).ok(),
        "A camera size the cropper draws was refused: " + resolve(camera, small).status().ToString());
    Check(!resolve(saved, small).ok(), "A saved-corner size the cropper refuses was accepted");

    // What the AMD scoreboard cannot do stays refused before anything starts,
    // whatever the state of the corners: the operator can have them chosen at
    // any time, and they are then drawn with this launch's placement.
    for (const auto& game : {saved, unset, YAML::Node(YAML::NodeType::Map)}) {
      Check(!resolve(game, {"rink.scoreboard.resize_filter=nearest"}).ok(), "An unsupported filter was accepted");
      Check(!resolve(game, {"rink.scoreboard.scoreboard_scale=0"}).ok(), "A scale of zero was accepted");
      Check(
          !resolve(game, {"rink.scoreboard.projected_width=%1000"}).ok(), "A size wider than the output was accepted");
      Check(!resolve(game, {"rink.scoreboard.position=middle"}).ok(), "An unknown placement was accepted");
    }
    // The scoreboard camera's crop is not chosen through the selector: a
    // camera without one is refused as a scoreboard nobody can be asked for.
    auto uncropped = YAML::Clone(camera);
    uncropped["rink"]["scoreboard"]["camera"]["polygon"] = YAML::Node(YAML::NodeType::Null);
    result = resolve(uncropped);
    Check(
        !result.ok() && result.status().message().find("requires a saved polygon") != std::string_view::npos,
        "A scoreboard camera without its crop was accepted, or was taken for corners to ask for: " +
            result.status().ToString());
    // Saved corners still need the output they were chosen on.
    auto unbound = YAML::Clone(saved);
    unbound["rink"].remove("stitched_output_generation");
    Check(!resolve(unbound).ok(), "Saved corners without their stitched output were accepted");
    std::cout << "scoreboard cropper properties: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
