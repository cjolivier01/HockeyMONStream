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
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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
    forced.names_the_width = true;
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
  // The lines that make another calibration, each before the record is read.
  {
    ViewEditLine line;
    line.forced = true;
    const auto answer = amd::SavedViewEditNotPlayed(Saved(YAML::Load("text")), line, "game");
    Expect(
        Said(answer) ==
            head +
                "a forced line cancels the request first and makes the alignment again "
                "(--force-reconfigure); no launch of the one application has made a calibration of "
                "such a game",
        "a forced line: " + Said(answer));
  }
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
    line.forced = true;
    Expect(
        Holds(amd::SavedViewEditNotPlayed(Saved(Request()), line, "game"), "--force-reconfigure"),
        "forced comes first");
  }
  {
    ViewEditLine line;
    line.names_the_width = true;
    const auto answer = amd::SavedViewEditNotPlayed(Saved(Request()), line, "game");
    Expect(
        Said(answer) ==
            head +
                "the launch's options or overlay name the canvas width (stitching.max_output_width), "
                "for which the configurator would stage the request again: a saved request is played "
                "as it was saved",
        "the width by the line: " + Said(answer));
    line.another_reference = true;
    Expect(
        Holds(amd::SavedViewEditNotPlayed(Saved(Request()), line, "game"), "--stitch-frame-time"),
        "the reference comes first");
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
  const YAML::Node none(YAML::NodeType::Map);
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", true, false, "native")), none);
    Expect(read.read, "settings that read");
    Expect(
        read.nona && read.autooptimizer && read.auto_canvas && !read.content_crop && read.in_process,
        "each as written");
    Expect(!read.review_pending, "no review asked");
    Expect(!amd::ViewEditNotFramed(read), "a view the library frames: " + Said(amd::ViewEditNotFramed(read)));
  }
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", true, true, "hugin")), none);
    Expect(read.read && read.content_crop && !read.in_process, "a crop by the content, Hugin's renderer");
  }
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("opencv-magsac", "true", true, false, "native")), none);
    Expect(read.read && !read.nona, "another mapping reads as not Hugin's");
    Expect(
        Said(amd::ViewEditNotFramed(read)) ==
            "Reframing requires an optimized NONA alignment; explicitly recalibrate to change the solver",
        "another mapping is not framed");
  }
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "false", true, false, "native")), none);
    Expect(read.read && !read.autooptimizer, "the optimizer off");
    Expect(
        Holds(amd::ViewEditNotFramed(read), "Reframing requires an optimized NONA alignment"),
        "no optimizer is not framed");
  }
  {
    const ViewEditSettings read =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", false, false, "native")), none);
    Expect(read.read && !read.auto_canvas, "a canvas that is not the automatic one");
    Expect(
        Said(amd::ViewEditNotFramed(read)) ==
            "Reframing this saved alignment requires projection_framing.auto_canvas=true",
        "no automatic canvas is not framed");
    // Under the saved review the library frames a view that did not change, whatever its canvas.
    YAML::Node saved = Saved(Request());
    saved["hstream_ui"]["stitching_calibration"]["review_pending"] = true;
    const ViewEditSettings reviewed =
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", false, false, "native")), saved);
    Expect(reviewed.review_pending, "the review's flag is read");
    Expect(!amd::ViewEditNotFramed(reviewed), "under the review the canvas is not asked");
    saved["hstream_ui"]["stitching_calibration"]["review_pending"] = "maybe";
    Expect(
        !amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", false, false, "native")), saved).review_pending,
        "a flag that is no boolean is none");
    saved["hstream_ui"]["stitching_calibration"]["review_pending"] = false;
    Expect(
        !amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", false, false, "native")), saved).review_pending,
        "a flag that says no");
  }
  // A mapping that is not named is Hugin's, by the library's rule for the name; a renderer that is not named
  // is the baseline's.
  {
    const ViewEditSettings unnamed =
        amd::ReadViewEditSettings(YAML::Load(Settings(nullptr, "true", true, false, "native")), none);
    Expect(unnamed.read && unnamed.nona, "a mapping that is not named reads as Hugin's");
    Expect(
        amd::ReadViewEditSettings(YAML::Load(Settings("nona", "true", true, false, nullptr)), none).read,
        "a renderer that is not named is the baseline's");
  }
  // Settings that do not read: nothing is refused of them here.
  for (const std::string& text :
       {Settings("warp", "true", true, false, "native"),
        Settings("nona", nullptr, true, false, "native"),
        Settings("nona", "true", true, false, "fast"),
        std::string("{}")}) {
    const ViewEditSettings read = amd::ReadViewEditSettings(YAML::Load(text), none);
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
          "{hstream_ui: {stitching_calibration: {status: complete, invalidation_id: play, backend_generation: "
          "{invalidation_id: solve}}}}"),
      "a complete calibration with its claim");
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
    amd::CalibratingLine forced = line;
    forced.forced = true;
    Expect(
        Holds(
            amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), forced, false, false), "--force-reconfigure"),
        "a forced line is refused");
  }
  Expect(
      Holds(amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), line, true, false), "--stitch-frame-time"),
      "another reference is refused");
  Expect(
      Holds(
          amd::SavedViewEditNotOpened(Launch(framed, Saved(Request())), line, false, true),
          "stitching.max_output_width"),
      "the width by the line is refused");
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
  TestTheQuestion();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
