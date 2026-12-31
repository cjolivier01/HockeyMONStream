// What the AMD start-up reads of a view edit (ViewEditLaunch.h), on plain inputs: the saved request as far
// as it reads, each way it does not; whose request it is, by the line's owner and the saved state's; the
// lines that make another calibration of the game than the request's; what a reframe asks of the launch's
// settings; its tools by the renderer; and a complete calibration as the source of a view its line changes.
// No game, no launch and no device.
// docs/gpu-backend-one-application-plan.md, unit 30g.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "src/apps/hstream-cli/amd_sides/ViewEditLaunch.h"

namespace {
namespace amd = hm::application::amd;
namespace fs = std::filesystem;
using amd::ViewEditLine;
using amd::ViewEditRecord;
using amd::ViewEditSettings;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

const char kHash[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

// A request as the library writes one, under the owner `desired` for a solve of the owner `source`.
YAML::Node Request(const std::string& desired = "view", const std::string& source = "solve") {
  YAML::Node request;
  request["version"] = 1;
  request["source_generation"] = "generation";
  request["source_owner"] = source;
  request["desired_owner"] = desired;
  request["source_diagnostics"] = "";
  request["source_solver"]["matcher"] = "akaze-hamming";
  request["source_view"]["projection"] = "general-panini";
  request["source_backend_generation"]["invalidation_id"] = source;
  request["desired_view"]["projection"] = "general-panini";
  request["source_image_sha256"].push_back(kHash);
  request["source_image_sha256"].push_back(kHash);
  return request;
}

// A game's saved settings: a calibration pending from the stage that frames, under `owner`, with `request`.
YAML::Node Saved(const YAML::Node& request, const std::string& owner = "view", const char* stage = "canvas") {
  YAML::Node saved;
  YAML::Node state = saved["hstream_ui"]["stitching_calibration"];
  state["status"] = "pending";
  state["invalidation_id"] = owner;
  if (stage)
    state["stale_from"] = stage;
  state["artifacts_invalidated"] = true;
  state["rink_mask_status"] = "pending";
  if (request.IsDefined())
    state["reframe"] = request;
  return saved;
}

std::string Said(const std::optional<std::string>& answer) {
  return answer ? *answer : std::string("(nothing)");
}

bool Holds(const std::optional<std::string>& answer, const std::string& words) {
  return answer && answer->find(words) != std::string::npos;
}

void TestTheRecord() {
  // No request: no saved state, a state without the record, a record that is null.
  Expect(!amd::ReadViewEditRecord(YAML::Node(YAML::NodeType::Map)).present, "no saved state: no request");
  Expect(!amd::ReadViewEditRecord(YAML::Node()).present, "no settings: no request");
  Expect(!amd::ReadViewEditRecord(Saved(YAML::Node(YAML::NodeType::Undefined))).present, "a state without the record");
  {
    YAML::Node saved = Saved(YAML::Node(YAML::NodeType::Undefined));
    saved["hstream_ui"]["stitching_calibration"]["reframe"] = YAML::Node(YAML::NodeType::Null);
    Expect(!amd::ReadViewEditRecord(saved).present, "a record that is null is none");
  }
  // A request that reads.
  {
    const ViewEditRecord record = amd::ReadViewEditRecord(Saved(Request("view", "solve")));
    Expect(record.present && record.unread.empty(), "a request that reads: " + record.unread);
    Expect(record.desired_owner == "view" && record.source_owner == "solve", "its two owners");
  }
  // Each way it does not, with the library's words.
  const auto unread = [](const YAML::Node& request) { return amd::ReadViewEditRecord(Saved(request)); };
  {
    const ViewEditRecord record = unread(YAML::Load("text"));
    Expect(
        record.present && record.unread == "Invalid or unsupported stitching reframe intent", "a record that is text");
    Expect(unread(YAML::Load("[1, 2]")).unread == "Invalid or unsupported stitching reframe intent", "a list");
  }
  {
    YAML::Node request = Request();
    request["version"] = 2;
    Expect(unread(request).unread == "Invalid or unsupported stitching reframe intent", "another version");
    request.remove("version");
    Expect(unread(request).unread == "Invalid or unsupported stitching reframe intent", "no version");
    request["version"] = "one";
    Expect(unread(request).unread == "Invalid or unsupported stitching reframe intent", "a version that is no number");
  }
  for (const char* key : {"source_generation", "source_owner", "desired_owner"}) {
    YAML::Node request = Request();
    request[key] = "";
    Expect(unread(request).unread == std::string("Reframe intent has no ") + key, std::string("an empty ") + key);
    request.remove(key);
    Expect(unread(request).unread == std::string("Reframe intent has no ") + key, std::string("no ") + key);
    request[key] = YAML::Load("{a: 1}");
    Expect(unread(request).unread == std::string("Reframe intent has no ") + key, std::string("a map as ") + key);
  }
  {
    YAML::Node request = Request();
    Expect(unread(request).unread.empty(), "the diagnostics may be empty");
    request.remove("source_diagnostics");
    Expect(unread(request).unread == "Reframe intent has no source_diagnostics", "no diagnostics");
  }
  for (const char* key : {"source_solver", "source_view", "source_backend_generation", "desired_view"}) {
    YAML::Node request = Request();
    request[key] = "text";
    Expect(unread(request).unread == std::string("Reframe intent has invalid ") + key, std::string("a text as ") + key);
    request.remove(key);
    Expect(unread(request).unread == std::string("Reframe intent has invalid ") + key, std::string("no ") + key);
  }
  {
    YAML::Node request = Request();
    request["source_image_sha256"] = YAML::Load("[" + std::string(kHash) + "]");
    Expect(unread(request).unread == "Reframe intent must identify both representative PNGs", "one still");
    request.remove("source_image_sha256");
    Expect(unread(request).unread == "Reframe intent must identify both representative PNGs", "no still");
    request["source_image_sha256"] = YAML::Load("[" + std::string(kHash) + ", ABCDEF]");
    Expect(unread(request).unread == "Invalid representative PNG hash in reframe intent", "a hash that is none");
    std::string upper(kHash);
    upper[10] = 'A';
    request["source_image_sha256"] = YAML::Load("[" + std::string(kHash) + ", " + upper + "]");
    Expect(unread(request).unread == "Invalid representative PNG hash in reframe intent", "a hash in capitals");
    // Exactly two stills, each a hash of 64 digits.
    request["source_image_sha256"] =
        YAML::Load("[" + std::string(kHash) + ", " + std::string(kHash) + ", " + std::string(kHash) + "]");
    Expect(unread(request).unread == "Reframe intent must identify both representative PNGs", "three stills");
    request["source_image_sha256"] = YAML::Load("[" + std::string(kHash) + ", " + std::string(kHash).substr(1) + "]");
    Expect(unread(request).unread == "Invalid representative PNG hash in reframe intent", "a hash of 63 digits");
    request["source_image_sha256"] = YAML::Load("[" + std::string(kHash) + ", " + std::string(kHash) + "0]");
    Expect(unread(request).unread == "Invalid representative PNG hash in reframe intent", "a hash of 65 digits");
  }
  // Settings whose saved state is of another kind than a map: no request, and nothing thrown.
  Expect(!amd::ReadViewEditRecord(YAML::Load("{hstream_ui: text}")).present, "hstream_ui is text");
  Expect(
      !amd::ReadViewEditRecord(YAML::Load("{hstream_ui: {stitching_calibration: text}}")).present, "the state is text");
}

void TestTheOwner() {
  struct Row {
    std::optional<std::string> line;
    const char* status;
    const char* saved;
    const char* owner;
    const char* what;
  };
  const Row rows[] = {
      {std::string("line"), "pending", "saved", "line", "the line's owner comes first"},
      {std::string("line"), "complete", "saved", "line", "the line's, whatever the state"},
      {std::string("line"), "", "", "line", "the line's on a game without a state"},
      {std::nullopt, "pending", "saved", "saved", "no owner by the line: the pending state's own"},
      {std::string(), "pending", "saved", "saved", "an empty owner by the line is none"},
      {std::nullopt, "complete", "saved", "", "a complete state's owner is not resumed"},
      {std::nullopt, "pending", "", "", "a pending state without an owner"},
      {std::nullopt, "", "", "", "no state"},
  };
  for (const Row& row : rows) {
    const std::string owner = amd::OwnerAViewEditIsPlayedUnder(row.line, row.status, row.saved);
    Expect(owner == row.owner, std::string(row.what) + ": '" + owner + "'");
  }
}

void TestWhoseItIs() {
  const std::string head =
      "calibrating a game whose view edit is pending: game saves a request to frame its "
      "alignment again (hstream_ui.stitching_calibration.reframe), and ";
  ViewEditLine plain;
  // No request: nothing, whatever the line.
  {
    ViewEditLine forced;
    forced.forced = true;
    forced.another_reference = true;
    forced.width = 1024;
    Expect(
        !amd::SavedViewEditNotPlayed(Saved(YAML::Node(YAML::NodeType::Undefined)), forced, "game"),
        "no request: nothing");
    Expect(!amd::SavedViewEditNotPlayed(YAML::Node(YAML::NodeType::Map), forced, "game"), "no state: nothing");
  }
  // The request's own play: no owner by the line, the state pending under the request's owner.
  Expect(
      !amd::SavedViewEditNotPlayed(Saved(Request()), plain, "game"),
      "the request as it was saved: " + Said(amd::SavedViewEditNotPlayed(Saved(Request()), plain, "game")));
  {
    ViewEditLine named;
    named.owner = "view";
    Expect(!amd::SavedViewEditNotPlayed(Saved(Request()), named, "game"), "the line names the request's owner");
    Expect(!amd::SavedViewEditNotPlayed(Saved(Request(), "view", nullptr), named, "game"), "no stage named");
  }
  // A forced line cancels the request and plays none: nothing is asked of the request, whatever it holds.
  {
    ViewEditLine line;
    line.forced = true;
    Expect(
        !amd::SavedViewEditNotPlayed(Saved(YAML::Load("text")), line, "game"),
        "a forced line of a record that is text");
    Expect(
        !amd::SavedViewEditNotPlayed(Saved(Request("view"), "other"), line, "game"),
        "a forced line under another owner");
    line.another_reference = true;
    line.width = 1024;
    Expect(!amd::SavedViewEditNotPlayed(Saved(Request()), line, "game"), "a forced line, whatever else it names");
  }
  // The lines that ask for another calibration, each before the record is read.
  {
    ViewEditLine line;
    line.another_reference = true;
    const auto answer = amd::SavedViewEditNotPlayed(Saved(Request()), line, "game");
    Expect(
        Said(answer) ==
            head +
                "the line's reference is another time than the game's (--stitch-frame-time), which "
                "asks for another calibration of the game than the request's",
        "another reference: " + Said(answer));
  }
  // A line that names the width. The configurator keeps a request where the launch asks for the view the
  // request asks for: a line that names the request's own width is the request's own line, as after a stop
  // inside a view edit the configurator staged from that line. Another width binds the request again.
  {
    const std::string kept =
        "), for which the configurator would stage the request again: a saved request is played "
        "as it was saved";
    const std::string other = head +
        "the launch's options or overlay name another canvas width than the request's "
        "(stitching.max_output_width";
    ViewEditLine line;
    // The fixture's view names no width: no limit.
    line.width = 0;
    Expect(
        !amd::SavedViewEditNotPlayed(Saved(Request()), line, "game"),
        "no limit by the line, on a request that asks for none");
    line.width = 1536;
    auto answer = amd::SavedViewEditNotPlayed(Saved(Request()), line, "game");
    Expect(
        Said(answer) == other + ": 1536, the request's 0" + kept,
        "a width by the line, none by the request: " + Said(answer));
    YAML::Node narrowed = Request();
    narrowed["desired_view"]["max_output_width"] = 1536;
    Expect(
        !amd::SavedViewEditNotPlayed(Saved(narrowed), line, "game"),
        "the width the request asks for, by the line: the request's own line");
    line.width = 2048;
    answer = amd::SavedViewEditNotPlayed(Saved(narrowed), line, "game");
    Expect(
        Said(answer) == other + ": 2048, the request's 1536" + kept,
        "another width than the request's: " + Said(answer));
    line.width = 0;
    Expect(
        Holds(amd::SavedViewEditNotPlayed(Saved(narrowed), line, "game"), ": 0, the request's 1536"),
        "no limit by the line, on a request that asks for one");
    // A width that does not read, the line's or the request's, is another.
    ViewEditLine unread;
    unread.width_unread = true;
    answer = amd::SavedViewEditNotPlayed(Saved(narrowed), unread, "game");
    Expect(
        Said(answer) == other + ", the request's 1536" + kept,
        "a width by the line that does not read: " + Said(answer));
    line.width = 1536;
    for (const char* width : {"wide", "-1536", "1536.0", "[1536]"}) {
      YAML::Node odd = Request();
      odd["desired_view"]["max_output_width"] = YAML::Load(width);
      answer = amd::SavedViewEditNotPlayed(Saved(odd), line, "game");
      Expect(
          Said(answer) == other + ": 1536" + kept,
          std::string("a request's width that does not read (") + width + "): " + Said(answer));
    }
    // The reference comes first, and a record that does not read before the width.
    line.another_reference = true;
    Expect(
        Holds(amd::SavedViewEditNotPlayed(Saved(Request()), line, "game"), "--stitch-frame-time"),
        "the reference comes first");
    line.another_reference = false;
    Expect(
        Holds(amd::SavedViewEditNotPlayed(Saved(YAML::Load("text")), line, "game"), "the request does not read"),
        "a record that does not read comes before the width");
  }
  // A record that does not read.
  {
    const auto answer = amd::SavedViewEditNotPlayed(Saved(YAML::Load("text")), plain, "game");
    Expect(
        Said(answer) == head + "the request does not read: Invalid or unsupported stitching reframe intent",
        "a record that does not read: " + Said(answer));
  }
  // The state beside it.
  {
    YAML::Node saved = Saved(Request());
    saved["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    const auto answer = amd::SavedViewEditNotPlayed(saved, plain, "game");
    Expect(
        Holds(answer, head + "the saved calibration is not pending under the request's owner: "),
        "a state that is complete: " + Said(answer));
  }
  {
    const auto answer = amd::SavedViewEditNotPlayed(Saved(Request("view"), "other"), plain, "game");
    Expect(
        Holds(answer, head + "the saved calibration is not pending under the request's owner: "),
        "a state pending under another owner: " + Said(answer));
  }
  for (const char* stage : {"input", "features", "rink-mask"}) {
    const auto answer = amd::SavedViewEditNotPlayed(Saved(Request(), "view", stage), plain, "game");
    Expect(
        Said(answer) ==
            head + "the saved calibration is pending from the stage " + stage +
                ": An input/features invalidation cannot reuse a saved alignment",
        std::string("pending from ") + stage + ": " + Said(answer));
  }
  // An owner by the line that is not the request's.
  {
    ViewEditLine named;
    named.owner = "other";
    const auto answer = amd::SavedViewEditNotPlayed(Saved(Request()), named, "game");
    Expect(
        Said(answer) ==
            head +
                "The pending view edit belongs to a different calibration owner (the line names "
                "another: --clean-expected-invalidation-id)",
        "another owner by the line: " + Said(answer));
  }
  // The game's name is the one given.
  Expect(
      Holds(amd::SavedViewEditNotPlayed(Saved(YAML::Load("text")), plain, "other-game"), ": other-game saves"),
      "the game's name");
}

// Resolved settings of a launch, as far as a reframe reads them.
std::string Settings(
    const char* backend,
    const char* optimizer,
    bool auto_canvas,
    bool auto_crop,
    const char* renderer) {
  std::string text = "{stitching: {";
  if (backend)
    text += std::string("mapping_backend: ") + backend + ", ";
  if (optimizer)
    text += std::string("run_autooptimizer: ") + optimizer + ", ";
  if (renderer)
    text += std::string("canvas_renderer: ") + renderer + ", ";
  text += std::string(
              "projection: general-panini, projection_framing: {auto_fov: true, horizontal_fov: 195, "
              "auto_canvas: ") +
      (auto_canvas ? "true" : "false") + ", auto_crop: " + (auto_crop ? "true" : "false") +
      ", rotation_degrees: [0, 0, 0], crop: [0, 1, 0, 1]}}}";
  return text;
}

void TestTheSettings() {
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", true, false, "native")));
    Expect(read.read, "settings that read");
    Expect(
        read.nona && read.autooptimizer && read.auto_canvas && !read.content_crop && read.in_process,
        "each as written");
    Expect(!amd::ViewEditNotFramed(read), "a view the library frames: " + Said(amd::ViewEditNotFramed(read)));
  }
  {
    const ViewEditSettings read = amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", true, true, "hugin")));
    Expect(read.read && read.content_crop && !read.in_process, "a crop by the content, Hugin's renderer");
  }
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("opencv-magsac", "true", true, false, "native")));
    Expect(read.read && !read.nona, "another mapping reads as not Hugin's");
    Expect(
        Said(amd::ViewEditNotFramed(read)) ==
            "Reframing requires an optimized NONA alignment; explicitly recalibrate to change the solver",
        "another mapping is not framed");
  }
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "false", true, false, "native")));
    Expect(read.read && !read.autooptimizer, "the optimizer off");
    Expect(
        Holds(amd::ViewEditNotFramed(read), "Reframing requires an optimized NONA alignment"),
        "no optimizer is not framed");
  }
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", false, false, "native")));
    Expect(read.read && !read.auto_canvas, "a canvas that is not the automatic one");
    Expect(
        Said(amd::ViewEditNotFramed(read)) ==
            "Reframing this saved alignment requires projection_framing.auto_canvas=true",
        "no automatic canvas is not framed");
  }
  // A mapping that is not named is Hugin's, by the library's rule for the name; a renderer that is not named
  // is the baseline's.
  {
    const ViewEditSettings unnamed =
        amd::ReadViewEditSettings(YAML::Load(Settings(nullptr, "true", true, false, "native")));
    Expect(unnamed.read && unnamed.nona, "a mapping that is not named reads as Hugin's");
    Expect(
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", true, false, nullptr))).read,
        "a renderer that is not named is the baseline's");
  }
  // Settings that do not read: nothing is refused of them here.
  for (const std::string& text :
       {Settings("warp", "true", true, false, "native"),
        Settings("nona", nullptr, true, false, "native"),
        Settings("nona", "true", true, false, "fast"),
        std::string("{}")}) {
    const ViewEditSettings read = amd::ReadViewEditSettings(YAML::Load(text));
    Expect(!read.read, "settings that do not read: " + text);
    Expect(!amd::ViewEditNotFramed(read), "nothing is refused of settings that do not read");
  }
}

// A program of the given name that exists and can be run, in `directory`.
std::string Tool(const fs::path& directory, const char* name) {
  const fs::path path = directory / name;
  std::ofstream(path) << "#!/bin/sh\nexit 0\n";
  ::chmod(path.c_str(), 0755);
  return path.string();
}

void SetTools(const char* modify, const char* trafo, const char* nona, const char* enblend) {
  const std::pair<const char*, const char*> variables[] = {
      {"HM_PANO_MODIFY", modify}, {"HM_PANO_TRAFO", trafo}, {"HM_NONA", nona}, {"HM_ENBLEND", enblend}};
  for (const auto& [name, value] : variables) {
    if (value)
      setenv(name, value, 1);
    else
      unsetenv(name);
  }
}

void TestTheTools() {
  const fs::path directory = fs::temp_directory_path() / ("view-edit-tools-" + std::to_string(::getpid()));
  fs::create_directories(directory);
  const std::string there = Tool(directory, "tool");
  const std::string gone = (directory / "missing").string();
  ViewEditSettings in_process;
  in_process.read = in_process.nona = in_process.autooptimizer = in_process.auto_canvas = in_process.in_process = true;
  ViewEditSettings hugin = in_process;
  hugin.in_process = false;
  ViewEditSettings content = in_process;
  content.content_crop = true;
  const char kHead[] = "framing a saved alignment again without Hugin's tools: ";
  // Each renderer with every tool it runs.
  SetTools(there.c_str(), there.c_str(), gone.c_str(), gone.c_str());
  Expect(
      !amd::ViewEditToolMissing(in_process),
      "in process: pano_modify and pano_trafo: " + Said(amd::ViewEditToolMissing(in_process)));
  SetTools(there.c_str(), gone.c_str(), there.c_str(), there.c_str());
  Expect(
      !amd::ViewEditToolMissing(hugin),
      "Hugin's renderer: pano_modify, nona and enblend: " + Said(amd::ViewEditToolMissing(hugin)));
  Expect(!amd::ViewEditToolMissing(content), "a crop by the content: pano_modify, nona and enblend");
  // pano_modify is asked of every reframe.
  SetTools(gone.c_str(), there.c_str(), there.c_str(), there.c_str());
  for (const ViewEditSettings& settings : {in_process, hugin, content, ViewEditSettings()}) {
    const auto answer = amd::ViewEditToolMissing(settings);
    Expect(Holds(answer, kHead) && Holds(answer, "HM_PANO_MODIFY"), "pano_modify missing: " + Said(answer));
  }
  // The renderer's own.
  SetTools(there.c_str(), gone.c_str(), there.c_str(), there.c_str());
  Expect(
      Holds(amd::ViewEditToolMissing(in_process), "HM_PANO_TRAFO"),
      "in process without pano_trafo: " + Said(amd::ViewEditToolMissing(in_process)));
  SetTools(there.c_str(), there.c_str(), gone.c_str(), there.c_str());
  Expect(
      Holds(amd::ViewEditToolMissing(hugin), "HM_NONA"),
      "Hugin's renderer without nona: " + Said(amd::ViewEditToolMissing(hugin)));
  Expect(Holds(amd::ViewEditToolMissing(content), "HM_NONA"), "a crop by the content without nona");
  Expect(!amd::ViewEditToolMissing(in_process), "in process asks for no nona");
  SetTools(there.c_str(), there.c_str(), there.c_str(), gone.c_str());
  Expect(
      Holds(amd::ViewEditToolMissing(hugin), "HM_ENBLEND"),
      "Hugin's renderer without enblend: " + Said(amd::ViewEditToolMissing(hugin)));
  Expect(Holds(amd::ViewEditToolMissing(content), "HM_ENBLEND"), "a crop by the content without enblend");
  // Settings that did not read name no renderer: pano_modify alone.
  SetTools(there.c_str(), gone.c_str(), gone.c_str(), gone.c_str());
  Expect(!amd::ViewEditToolMissing(ViewEditSettings()), "settings that did not read: pano_modify alone");
  SetTools(nullptr, nullptr, nullptr, nullptr);
  std::error_code ignored;
  fs::remove_all(directory, ignored);
}

void TestTheSource() {
  const auto source = [](const char* text) { return amd::CompleteCalibrationIsNoSource(YAML::Load(text)); };
  Expect(
      !source(
          "{hstream_ui: {stitching_calibration: {status: complete, invalidation_id: play, control_points: 1500, "
          "frame_count: 1, backend_generation: {invalidation_id: solve}}}}"),
      "a complete calibration with its claim and its two numbers");
  // The solve's two numbers, each positive: the library's snapshot of a completed source asks for both.
  for (const char* numbers :
       {"",
        "control_points: 1500, ",
        "frame_count: 1, ",
        "control_points: 0, frame_count: 1, ",
        "control_points: 1500, frame_count: 0, ",
        "control_points: many, frame_count: 1, ",
        "control_points: 1500, frame_count: -1, "}) {
    const std::string text = std::string(
                                 "{hstream_ui: {stitching_calibration: {status: complete, invalidation_id: "
                                 "play, ") +
        numbers + "backend_generation: {invalidation_id: solve}}}}";
    Expect(
        Said(source(text.c_str())) == "Reframe requires the saved positive control-point budget and frame count",
        std::string("the solve's two numbers: ") + (*numbers ? numbers : "neither") + ": " +
            Said(source(text.c_str())));
  }
  Expect(
      Said(source("{}")) == "the saved calibration is not complete (status none)", "no state: " + Said(source("{}")));
  Expect(
      Said(source("{hstream_ui: {stitching_calibration: {status: pending, invalidation_id: play}}}")) ==
          "the saved calibration is not complete (status pending)",
      "a pending one");
  Expect(
      Said(source(
          "{hstream_ui: {stitching_calibration: {status: complete, backend_generation: {invalidation_id: "
          "solve}}}}")) == "The completed calibration has no current generation owner",
      "no owner");
  Expect(
      Said(source("{hstream_ui: {stitching_calibration: {status: complete, invalidation_id: play}}}")) ==
          "The completed calibration has no original backend generation owner",
      "no claim");
  Expect(
      Said(source(
          "{hstream_ui: {stitching_calibration: {status: complete, invalidation_id: play, "
          "backend_generation: text}}}")) == "The completed calibration has no original backend generation owner",
      "a claim that is text");
  Expect(
      Said(source(
          "{hstream_ui: {stitching_calibration: {status: complete, invalidation_id: play, "
          "backend_generation: {invalidation_id: ''}}}}")) ==
          "The completed calibration has no original backend generation owner",
      "a claim without its owner");
}

amd::ProgramLaunch Launch(const std::string& settings, const YAML::Node& saved) {
  amd::ProgramLaunch launch;
  launch.game = "/games/framed";
  launch.configuration.values = YAML::Load(settings);
  launch.saved = saved;
  return launch;
}

// The settings a calibration's choices are read from, as the baseline gives them (no width limit among
// them: the key is there and null), with `more` over them.
YAML::Node Choices(const std::string& more = "{}") {
  YAML::Node document = YAML::Load(
      "stitching: {control_point_matcher: akaze-hamming, mapping_backend: nona, projection: general-panini,"
      " run_autooptimizer: true, control_point_selection: quality-coverage, control_point_resolution: 2k,"
      " control_point_filtering: {epipolar_ransac: false, homography_consistency: false},"
      " control_point_execution_provider: cuda, max_output_width: null,"
      " projection_framing: {auto_fov: true, horizontal_fov: 195, auto_canvas: true, auto_crop: false}}");
  const YAML::Node over = YAML::Load(more);
  for (const auto& entry : over)
    document["stitching"][entry.first.as<std::string>()] = entry.second;
  return document;
}

// A launch whose settings are `asked` over layers below its line that give `own`; the game's file names its
// control points' selection, as a calibration a desktop saved does.
amd::ProgramLaunch Against(const std::string& asked, const std::string& own) {
  amd::ProgramLaunch launch;
  launch.game = "/games/framed";
  launch.configuration.values = Choices(asked);
  launch.below.emplace();
  launch.below->values = Choices(own);
  launch.saved = YAML::Load("{stitching: {control_point_selection: quality-coverage}}");
  return launch;
}

const char* Made(amd::ViewOfALaunch view) {
  switch (view) {
    case amd::ViewOfALaunch::kPlayed:
      return "played";
    case amd::ViewOfALaunch::kFramedAgain:
      return "framed again";
    case amd::ViewOfALaunch::kSolvedAgain:
      return "solved again";
    case amd::ViewOfALaunch::kOtherSolveSameMaps:
      return "another solve, the same maps";
  }
  return "?";
}

void TestTheLayers() {
  const auto view = [](const amd::ProgramLaunch& launch, bool other_canvas) {
    return std::string(Made(amd::ViewTheConfiguratorMakes(amd::CompareLaunchWithItsLayers(launch), other_canvas)));
  };
  // The launch is its layers: played. Whether the maps fit the launch's limits has no say in a view edit.
  {
    const amd::ProgramLaunch launch = Against("{max_output_width: 2048}", "{max_output_width: 2048}");
    const auto compared = amd::CompareLaunchWithItsLayers(launch);
    Expect(compared.read && !compared.other_solve && !compared.other_view, "a launch that is its layers reads so");
    Expect(compared.width == 2048 && compared.own_width == 2048, "its two widths");
    Expect(!compared.other_limits, "a game with no record of its maps has no other limits");
    Expect(view(launch, false) == "played", "the layers' own view, no record: " + view(launch, false));
    Expect(view(launch, true) == "played", "the maps' fit has no say in a view edit: " + view(launch, true));
  }
  // The maps' record: its two limits against the launch's, number by number, as the library compares them
  // where the view is the layers' own. Maps made under a limit that did not narrow them are of that limit.
  {
    const fs::path game = fs::temp_directory_path() / ("view-edit-record-" + std::to_string(::getpid()));
    const fs::path record = hm::game_storage::StateDirectory(game) / hm::stitching::kStitchCanvasProvenanceArtifact;
    fs::create_directories(record.parent_path());
    const auto recorded = [&](int width, int dimension) {
      std::ofstream(record) << "version=2\nmax-output-width=" << width << "\nmax-canvas-dimension=" << dimension
                            << "\nsource-canvas-width=2048\nsource-canvas-height=1024\ncanvas-width=2048\n"
                               "canvas-height=1024\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n";
    };
    const auto of = [&](const std::string& width) {
      amd::ProgramLaunch launch = Against(width, width);
      launch.game = game;
      return launch;
    };
    const auto limits = [&](const std::string& width) {
      return amd::CompareLaunchWithItsLayers(of(width)).other_limits;
    };
    const char* host = std::getenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
    const std::optional<std::string> kept = host ? std::optional<std::string>(host) : std::nullopt;
    unsetenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
    recorded(2048, 0);
    Expect(!limits("{max_output_width: 2048}"), "maps of the launch's width limit");
    Expect(view(of("{max_output_width: 2048}"), true) == "played", "which a launch that is its layers plays");
    Expect(limits("{}"), "maps made under a limit the launch does not name, which did not narrow them");
    Expect(view(of("{}"), false) == "framed again", "framed again: " + view(of("{}"), false));
    Expect(limits("{max_output_width: 1536}"), "maps of another width limit than the launch's");
    recorded(0, 0);
    Expect(!limits("{}"), "maps of no limit under a launch of none");
    Expect(view(of("{}"), false) == "played", "played: " + view(of("{}"), false));
    Expect(limits("{max_output_width: 2048}"), "the layers' own width over maps of none");
    Expect(
        view(of("{max_output_width: 2048}"), false) == "framed again",
        "framed again: " + view(of("{max_output_width: 2048}"), false));
    // The canvas limit is this host's.
    setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", "4096", 1);
    Expect(limits("{}"), "maps of no canvas limit on a host that has one");
    recorded(0, 4096);
    Expect(!limits("{}"), "maps of the host's canvas limit");
    unsetenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
    Expect(limits("{}"), "maps of a canvas limit on a host that has none");
    // A record that does not read says nothing, and neither does a game without one.
    std::ofstream(record) << "no record\n";
    Expect(!limits("{max_output_width: 2048}"), "a record that does not read names no limits");
    fs::remove(record);
    Expect(!limits("{max_output_width: 2048}"), "no record names no limits");
    if (kept)
      setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", kept->c_str(), 1);
    fs::remove_all(game);
  }
  // The width a line names where the layers give none: framed again, at the maps' own width too.
  {
    const amd::ProgramLaunch launch = Against("{max_output_width: 2048}", "{}");
    const auto compared = amd::CompareLaunchWithItsLayers(launch);
    Expect(compared.read && compared.width == 2048 && compared.own_width == 0, "a width the layers do not name");
    Expect(view(launch, false) == "framed again", "a width by the line, the maps' own: " + view(launch, false));
    Expect(view(launch, true) == "framed again", "a width by the line, other maps: " + view(launch, true));
  }
  // No width by the line where the layers name one is another view as well.
  Expect(view(Against("{}", "{max_output_width: 1536}"), false) == "framed again", "a width the launch drops");
  Expect(view(Against("{}", "{}"), false) == "played", "no width anywhere, over maps of none");
  // The solve first: each choice that is not the layers' own, by its name, in the snapshot's order; then
  // the maps decide between a solve and a reuse, and the view is not asked.
  struct Row {
    const char* asked;
    const char* own;
    const char* names;
  };
  for (const Row& row : {
           Row{"{control_point_matcher: superpoint-lightglue}", "{}", "the matcher: the launch's superpoint-lightglue"},
           Row{"{mapping_backend: opencv-magsac, run_autooptimizer: false}",
               "{}",
               "the mapping: the launch's opencv-magsac"},
           Row{"{run_autooptimizer: false}", "{}", "the optimizer's switch: the launch's off, the layers' on"},
           Row{"{control_point_selection: legacy}", "{}", "the control points' selection: the launch's legacy"},
           Row{"{control_point_resolution: 1k}",
               "{}",
               "the control points' resolution: the launch's 1k, the layers' 2k"},
           Row{"{control_point_filtering: {epipolar_ransac: true, homography_consistency: true}}",
               "{}",
               "the control points' filtering: the launch's {epipolar-ransac=true, homography-consistency=true}, the "
               "layers' {epipolar-ransac=false, homography-consistency=false}"},
           Row{"{control_point_execution_provider: cpu}", "{}", "the control points' provider: the launch's cpu"},
           // The first that differs is said: the matcher before the filtering.
           Row{"{control_point_matcher: superpoint-lightglue, control_point_resolution: 1k}", "{}", "the matcher: "},
           // A choice the layers hold and the launch does not, a generated one taken back for the launch.
           Row{"{}",
               "{control_point_filtering: {epipolar_ransac: true, homography_consistency: false}}",
               "the control points' filtering: the launch's {epipolar-ransac=false, homography-consistency=false}, the "
               "layers' {epipolar-ransac=true, homography-consistency=false}"},
       }) {
    amd::ProgramLaunch launch = Against(std::string(row.asked), std::string(row.own));
    // A width by the line beside it changes nothing: the solve is asked first.
    launch.configuration.values["stitching"]["max_output_width"] = 1536;
    const auto compared = amd::CompareLaunchWithItsLayers(launch);
    Expect(
        compared.read && compared.other_solve && compared.other_solve->find(row.names) != std::string::npos,
        std::string("another choice of the solve is named: ") + row.names + ": " + Said(compared.other_solve));
    Expect(view(launch, true) == "solved again", std::string(row.names) + " over other maps: " + view(launch, true));
    Expect(
        view(launch, false) == "another solve, the same maps",
        std::string(row.names) + " over the launch's maps: " + view(launch, false));
  }
  // The control points' selection of the layers is the saved calibration's: its claim's where the game's
  // file names none, and the old one where neither does.
  {
    amd::ProgramLaunch launch = Against("{}", "{}");
    launch.saved = YAML::Load(
        "{hstream_ui: {stitching_calibration: {invalidation_id: solve, backend_generation: {invalidation_id: solve, "
        "control_point_selection: quality-coverage}}}}");
    Expect(!amd::CompareLaunchWithItsLayers(launch).other_solve, "the selection of the saved calibration's claim");
    launch.saved = YAML::Load("{hstream_ui: {stitching_calibration: {invalidation_id: solve}}}");
    const auto compared = amd::CompareLaunchWithItsLayers(launch);
    Expect(
        compared.other_solve &&
            *compared.other_solve == "the control points' selection: the launch's quality-coverage, the layers' legacy",
        "a calibration that names no selection was made with the old one: " + Said(compared.other_solve));
  }
  // The view beside the width: the projection, its parameters, its framing.
  for (const Row& row : {
           Row{"{projection: cylindrical}",
               "{}",
               "the projection: the launch's cylindrical, the layers' general-panini"},
           Row{"{projection_parameters: {general-panini: [80, 0, 0]}}", "{}", "the projection's parameters: "},
           Row{"{projection_framing: {auto_fov: true, horizontal_fov: 195, auto_canvas: true, auto_crop: true}}",
               "{}",
               "the projection's framing: "},
       }) {
    const amd::ProgramLaunch launch = Against(std::string(row.asked), std::string(row.own));
    const auto compared = amd::CompareLaunchWithItsLayers(launch);
    Expect(
        compared.read && !compared.other_solve && compared.other_view &&
            compared.other_view->find(row.names) != std::string::npos,
        std::string("another view is named: ") + row.names + ": " + Said(compared.other_view));
    Expect(view(launch, false) == "framed again", std::string(row.names) + ": " + view(launch, false));
  }
  // A line with neither options nor an overlay is its own layers; a choice an earlier calibration generated
  // into the game's settings is then the layers' and not the launch's.
  {
    amd::ProgramLaunch launch = Against("{}", "{}");
    launch.below.reset();
    Expect(view(launch, false) == "played", "a line that is its own layers");
    launch.configuration.values =
        Choices("{control_point_filtering: {epipolar_ransac: true, homography_consistency: true}}");
    launch.restored.emplace();
    launch.restored->values = Choices();
    const auto compared = amd::CompareLaunchWithItsLayers(launch);
    Expect(
        compared.other_solve && compared.other_solve->find("the control points' filtering") != std::string::npos,
        "a generated choice is the layers' and not the launch's: " + Said(compared.other_solve));
  }
  // Settings that do not read say nothing, and nothing is made of them.
  {
    amd::ProgramLaunch launch = Against("{control_point_matcher: none-such}", "{}");
    const auto compared = amd::CompareLaunchWithItsLayers(launch);
    Expect(!compared.read && !compared.other_solve && !compared.other_view, "a matcher that does not read");
    launch = Against("{max_output_width: wide}", "{}");
    Expect(!amd::CompareLaunchWithItsLayers(launch).read, "a width that does not read");
    launch = Against("{}", "{}");
    launch.below->values = YAML::Load("{}");
    Expect(!amd::CompareLaunchWithItsLayers(launch).read, "layers that give no choice");
  }
}

void TestTheQuestion() {
  const fs::path directory = fs::temp_directory_path() / ("view-edit-question-" + std::to_string(::getpid()));
  fs::create_directories(directory);
  const std::string there = Tool(directory, "tool");
  const std::string gone = (directory / "missing").string();
  SetTools(there.c_str(), there.c_str(), there.c_str(), there.c_str());
  const std::string framed = Settings("nona", "true", true, false, "native");
  amd::CalibratingLine line;
  // No request: nothing is asked, whatever the line and the settings.
  Expect(
      !amd::SavedViewEditNotOpened(Launch("{}", YAML::Node(YAML::NodeType::Map)), line, true, true),
      "no request: nothing is asked");
  // The request as it was saved, under settings a reframe takes, with its tools.
  {
    const auto answer = amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), line, false, false);
    Expect(!answer, "a saved request is opened: " + Said(answer));
  }
  {
    amd::CalibratingLine named = line;
    named.owner = "view";
    Expect(
        !amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), named, false, false),
        "with its owner by the line");
    named.owner = "other";
    Expect(
        Holds(
            amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), named, false, false),
            "The pending view edit belongs to a different calibration owner"),
        "another owner by the line is refused");
  }
  {
    // A forced line plays no request: nothing is asked, of the record, of the settings or of a reframe's
    // tools.
    amd::CalibratingLine forced = line;
    forced.forced = true;
    Expect(
        !amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), forced, false, false),
        "a forced line is asked nothing");
    Expect(
        !amd::SavedViewEditNotOpened(
            Launch(Settings("opencv-magsac", "true", true, false, "native"), Saved(YAML::Load("text"))),
            forced,
            true,
            true),
        "whatever the request and the settings are");
  }
  Expect(
      Holds(amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), line, true, false), "--stitch-frame-time"),
      "another reference is refused");
  {
    // The width by the line is read from the launch's settings: the request's own is the request's line,
    // another is refused, and so is one the settings do not hold as a whole number.
    YAML::Node narrowed = Request();
    narrowed["desired_view"]["max_output_width"] = 1536;
    const auto at = [&](const char* width) {
      YAML::Node document = YAML::Load(framed);
      if (width)
        document["stitching"]["max_output_width"] = YAML::Load(width);
      return YAML::Dump(document);
    };
    Expect(
        !amd::SavedViewEditNotOpened(Launch(at("1536"), Saved(narrowed)), line, false, true),
        "the width the request asks for, by the line, is opened");
    Expect(
        !amd::SavedViewEditNotOpened(Launch(at("2048"), Saved(narrowed)), line, false, false),
        "a width the line does not name is not asked");
    Expect(
        Holds(
            amd::SavedViewEditNotOpened(Launch(at("2048"), Saved(narrowed)), line, false, true),
            "(stitching.max_output_width: 2048, the request's 1536)"),
        "another width by the line is refused");
    Expect(
        Holds(
            amd::SavedViewEditNotOpened(Launch(at("0"), Saved(narrowed)), line, false, true),
            "(stitching.max_output_width: 0, the request's 1536)"),
        "no limit by the line is another width than the request's");
    Expect(
        !amd::SavedViewEditNotOpened(Launch(at("0"), Saved(Request())), line, false, true),
        "no limit by the line on a request that asks for none is opened");
    for (const char* width : std::initializer_list<const char*>{"wide", "-1", nullptr})
      Expect(
          Holds(
              amd::SavedViewEditNotOpened(Launch(at(width), Saved(narrowed)), line, false, true),
              "(stitching.max_output_width, the request's 1536)"),
          std::string("a width by the line that does not read is refused: ") + (width ? width : "none"));
  }
  // The settings.
  {
    const auto answer = amd::SavedViewEditNotOpened(
        Launch(Settings("opencv-magsac", "true", true, false, "native"), Saved(Request())), line, false, false);
    Expect(
        Said(answer) ==
            "calibrating a game whose view edit is pending: framed saves a request the stitching library "
            "would not carry out under the launch's settings: Reframing requires an optimized NONA "
            "alignment; explicitly recalibrate to change the solver",
        "another mapping: " + Said(answer));
  }
  Expect(
      Holds(
          amd::SavedViewEditNotOpened(
              Launch(Settings("nona", "true", false, false, "native"), Saved(Request())), line, false, false),
          "projection_framing.auto_canvas=true"),
      "no automatic canvas is refused");
  {
    // Under the saved review too: the library's reframe frames an unchanged view of a fixed canvas for a
    // review, but the call the configurator makes at launch passes no review of an unchanged view, and ends
    // such a launch once it has the game. A review of an automatic canvas is opened.
    YAML::Node reviewed = Saved(Request());
    reviewed["hstream_ui"]["stitching_calibration"]["review_pending"] = true;
    const auto answer = amd::SavedViewEditNotOpened(
        Launch(Settings("nona", "true", false, false, "native"), reviewed), line, false, false);
    Expect(
        Said(answer) ==
            "calibrating a game whose view edit is pending: framed saves a request the stitching library "
            "would not carry out under the launch's settings: Reframing this saved alignment requires "
            "projection_framing.auto_canvas=true",
        "no automatic canvas is refused under the saved review too: " + Said(answer));
    Expect(
        !amd::SavedViewEditNotOpened(Launch(framed, reviewed), line, false, false),
        "the review of an automatic canvas is opened");
  }
  // The settings are read as the configurator resolves them: where the game holds a generated choice, the
  // restored document decides.
  {
    amd::ProgramLaunch launch = Launch(Settings("opencv-magsac", "true", true, false, "native"), Saved(Request()));
    launch.restored = hm::config::ProgramConfiguration();
    launch.restored->values = YAML::Load(framed);
    Expect(!amd::SavedViewEditNotOpened(launch, line, false, false), "the restored settings decide");
  }
  // The tools.
  SetTools(gone.c_str(), there.c_str(), there.c_str(), there.c_str());
  Expect(
      Holds(amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), line, false, false), "HM_PANO_MODIFY"),
      "pano_modify missing is refused");
  SetTools(there.c_str(), gone.c_str(), there.c_str(), there.c_str());
  Expect(
      Holds(amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), line, false, false), "HM_PANO_TRAFO"),
      "pano_trafo missing is refused for the in-process renderer");
  Expect(
      !amd::SavedViewEditNotOpened(
          Launch(Settings("nona", "true", true, false, "hugin"), Saved(Request())), line, false, false),
      "and not asked of Hugin's renderer");
  // The owner's refusal comes before the tools'.
  SetTools(gone.c_str(), gone.c_str(), gone.c_str(), gone.c_str());
  {
    amd::CalibratingLine named = line;
    named.owner = "other";
    Expect(
        Holds(
            amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), named, false, false),
            "different calibration owner"),
        "the owner is asked before the tools");
  }
  SetTools(nullptr, nullptr, nullptr, nullptr);
  std::error_code ignored;
  fs::remove_all(directory, ignored);
}
} // namespace

int main() {
  TestTheRecord();
  TestTheOwner();
  TestWhoseItIs();
  TestTheSettings();
  TestTheTools();
  TestTheSource();
  TestTheLayers();
  TestTheQuestion();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
