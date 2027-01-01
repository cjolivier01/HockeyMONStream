// The Rink layer's masks by the stitched output a run is on (PreviewRinkMasks.h): the mask is read once for
// each output, by the launch's own reader, while that output plays; nothing is read while a turn is
// pending; the answer names the output it was read for; and a mask that cannot be read is said once for
// each output and each channel. No device, and no file but the masks the test writes.
// docs/gpu-backend-one-application-plan.md, unit 30c.
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "src/apps/hstream-cli/amd_sides/PreviewRinkMasks.h"

namespace {
using hm::application::amd::PlayedOutput;
using hm::application::amd::PreviewRinkMask;
using hm::application::amd::PreviewRinkMasksSource;
using hm::application::amd::ReadsPreviewRinkMasks;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// A mask of the test's own: a picture of one level, of this size, as a PNG.
std::filesystem::path Mask(const std::filesystem::path& directory, const std::string& name, int width, int height) {
  const std::filesystem::path path = directory / name;
  const cv::Mat picture(height, width, CV_8UC1, cv::Scalar(255));
  Expect(cv::imwrite(path.string(), picture), "the test's mask " + name);
  return path;
}

// What a test's run says and is asked.
struct Run {
  std::filesystem::path directory;
  // The output the run is on, as the watch would say it.
  PlayedOutput played;
  // Each output's mask, by its generation: a file's name in the directory, or one that is not there.
  std::vector<std::pair<std::string, std::string>> masks;
  // The generations the calibration's reader was asked for, in their order, and what was said.
  std::vector<std::string> visited, said;
  int asked = 0;

  PreviewRinkMasksSource Source(bool follows = true) {
    PreviewRinkMasksSource source;
    source.launch.game = directory / "game";
    source.launch.generation = "launch";
    source.launch.authorization = "";
    source.launch.canvas_width = 128;
    source.launch.canvas_height = 64;
    source.launch.channels = {"program", "stitched"};
    source.launch.say = [this](const std::string& record) { said.push_back(record); };
    // The launch's own visit is not the one that is asked.
    source.launch.visit = [this](const std::function<absl::Status(const std::string&)>&) {
      visited.push_back("the launch's own visit");
      return absl::InternalError("the launch's own visit was asked");
    };
    if (follows)
      source.played = [this] {
        ++asked;
        return played;
      };
    source.visit = [this](
                       const std::string& generation, const std::function<absl::Status(const std::string&)>& reader) {
      visited.push_back(generation);
      for (const auto& [name, file] : masks)
        if (name == generation)
          return reader((directory / file).string());
      return absl::NotFoundError("no mask of " + generation);
    };
    return source;
  }
};

void TestTheOutputs(const std::filesystem::path& directory) {
  Mask(directory, "launch.png", 128, 64);
  Mask(directory, "turned.png", 128, 64);
  Mask(directory, "small.png", 64, 64);
  Run run;
  run.directory = directory;
  run.masks = {{"launch", "launch.png"}, {"turned", "turned.png"}, {"small", "small.png"}, {"gone", "absent.png"}};
  const auto of = [](const PreviewRinkMask& mask, const std::string& generation, const std::string& authorization) {
    return mask.image != nullptr && mask.generation == generation && mask.authorization == authorization;
  };

  // A run that says nothing of its output is on the launch's: read once, at the first call.
  {
    auto reads = ReadsPreviewRinkMasks(run.Source(false));
    Expect(run.visited.empty(), "nothing is read before the layer is asked for");
    const PreviewRinkMask first = reads();
    Expect(
        of(first, "launch", "") && run.visited == std::vector<std::string>{"launch"},
        "the launch's output is read at the first call, by the reader of this file");
    Expect(first.file == (directory / "launch.png").string(), "the mask names its file: " + first.file);
    const PreviewRinkMask again = reads();
    Expect(again.image == first.image && run.visited.size() == 1, "and is the same from then on");
    Expect(run.said.empty(), "a mask that is read says nothing here");
  }

  // A run on the launch's output before any frame, then on the outputs its frames name.
  run.visited.clear();
  auto reads = ReadsPreviewRinkMasks(run.Source());
  Expect(run.asked == 0, "the run's output is not asked before the layer is");
  PreviewRinkMask mask = reads();
  Expect(run.asked == 1 && of(mask, "launch", ""), "before a frame has left, the run is on the launch's output");
  run.played = {"launch", "", false};
  const auto launch_image = mask.image;
  mask = reads();
  Expect(
      mask.image == launch_image && run.visited == std::vector<std::string>{"launch"},
      "a frame that names the launch's output reads nothing again");
  Expect(run.asked == 2, "the run's output is asked at each call");

  // A turn is pending: nothing is read, and the layer keeps the mask of the output the run is leaving.
  run.played = {"launch", "", true};
  mask = reads();
  Expect(mask.image == launch_image && run.visited.size() == 1, "a pending turn reads nothing");
  // The turned output plays: its mask is read, once, and names the output with its authorization.
  run.played = {"turned", "a1", false};
  mask = reads();
  Expect(
      of(mask, "turned", "a1") && mask.image != launch_image &&
          run.visited == std::vector<std::string>{"launch", "turned"},
      "the turned output's mask is read when that output plays");
  Expect(mask.file == (directory / "turned.png").string(), "from the turned output's file: " + mask.file);
  const auto turned_image = mask.image;
  mask = reads();
  Expect(mask.image == turned_image && run.visited.size() == 2, "and is the same from then on");

  // The same output under another authorization is another output to the layer: its frames name it so.
  run.played = {"turned", "", false};
  mask = reads();
  Expect(
      of(mask, "turned", "") && run.visited.size() == 3 && run.visited.back() == "turned",
      "the same generation under another authorization is read for that authorization");

  // A second turn while the layer holds the first one's mask: the mask stays through the pending turn.
  const auto unnamed_image = mask.image;
  run.played = {"turned", "", true};
  mask = reads();
  Expect(
      mask.image == unnamed_image && of(mask, "turned", "") && run.visited.size() == 3,
      "a pending turn keeps the mask of the output the run is leaving");

  // An output whose mask cannot be read: said once for each channel, with the file, and nothing is drawn.
  run.played = {"gone", "a2", false};
  mask = reads();
  Expect(
      mask.image == nullptr && mask.generation == "gone" && mask.authorization == "a2",
      "a mask that cannot be read is none, of that output");
  const std::string absent = (directory / "absent.png").string();
  Expect(
      run.said.size() == 2 &&
          run.said[0].rfind(
              "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=" + absent + " status=validation-failed message=",
              0) == 0 &&
          run.said[1].rfind(
              "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=" + absent + " status=validation-failed message=",
              0) == 0,
      "and is said once for each channel");
  mask = reads();
  Expect(mask.image == nullptr && run.said.size() == 2 && run.visited.size() == 4, "and not again for that output");
  // A mask of another size than the panorama's is none either, in the launch's reader's words.
  run.played = {"small", "a3", false};
  mask = reads();
  Expect(
      mask.image == nullptr && run.said.size() == 4 &&
          run.said[2].find("field mask dimensions do not exactly match the live stitched canvas") != std::string::npos,
      "a mask of another size than the panorama's is not taken");
  // An output with no mask at all: the reader's own refusal is said.
  run.played = {"unknown", "", false};
  mask = reads();
  Expect(
      mask.image == nullptr && run.said.size() == 6 && run.said[4].find("no mask of unknown") != std::string::npos,
      "what the calibration's reader refuses is said");
  // And the run goes back to an output whose mask reads.
  run.played = {"launch", "", false};
  mask = reads();
  Expect(of(mask, "launch", "") && run.said.size() == 6, "a later output's mask is read again");
  Expect(
      std::find(run.visited.begin(), run.visited.end(), "the launch's own visit") == run.visited.end(),
      "the launch's own visit is never asked");
}

void TestTheTurnedOutputsSize(const std::filesystem::path& directory) {
  // An output that is not the launch's is checked against the panorama's size its own name holds, where the
  // name reads: a turned output of another size has a mask of that size.
  const auto named = hm::stitching::stitched_output_generation_id("the test's alignment\n", 5., 64, 64);
  Expect(named.ok(), "an output's name: " + named.status().ToString());
  if (!named.ok())
    return;
  Run run;
  run.directory = directory;
  run.masks = {{"launch", "launch.png"}, {*named, "small.png"}, {"small", "small.png"}};
  auto reads = ReadsPreviewRinkMasks(run.Source());
  run.played = {*named, "a1", false};
  PreviewRinkMask mask = reads();
  Expect(
      mask.image != nullptr && mask.generation == *named && run.said.empty(),
      "a turned output's mask is checked against the size the output's own name holds");
  // The name's width and its height are each taken in its place: an output that is wider than it is high,
  // whose mask is of that width and that height.
  const auto wide = hm::stitching::stitched_output_generation_id("the test's alignment\n", 7., 64, 32);
  Expect(wide.ok(), "a wide output's name: " + wide.status().ToString());
  if (wide.ok()) {
    Mask(directory, "wide.png", 64, 32);
    run.masks.push_back({*wide, "wide.png"});
    run.played = {*wide, "a3", false};
    mask = reads();
    Expect(
        mask.image != nullptr && mask.generation == *wide && run.said.empty(),
        "a turned output that is wider than high is checked against its own width and height, each in its place");
  }
  // A name that does not read keeps the launch's size, against which the same mask is of another size.
  run.played = {"small", "a2", false};
  mask = reads();
  Expect(
      mask.image == nullptr && run.said.size() == 2 &&
          run.said[0].find("field mask dimensions do not exactly match the live stitched canvas") != std::string::npos,
      "an output whose name does not read is checked against the launch's size");
}

void TestAnOutputTheBuildCouldNotKnow(const std::filesystem::path& directory) {
  // A launch whose build could not know its stitched output names it by the game's saved settings where the
  // layer is asked (unit 30b). That stands until a frame names the output the run is on; from then on the
  // frame's name stands, and the saved settings are not asked.
  const auto saved = hm::stitching::stitched_output_generation_id("the test's alignment\n", 0., 128, 64);
  const auto turned = hm::stitching::stitched_output_generation_id("the test's alignment\n", 9., 64, 64);
  Expect(saved.ok() && turned.ok(), "two outputs' names");
  if (!saved.ok() || !turned.ok())
    return;
  Run run;
  run.directory = directory;
  // The test's visit is told the output this file's reader was made for: none, while the launch's own
  // source names its output by the game's settings.
  run.masks = {{"", "launch.png"}, {*turned, "small.png"}};
  PreviewRinkMasksSource source = run.Source();
  source.launch.generation.clear();
  source.launch.canvas_width = source.launch.canvas_height = 0;
  int asked = 0;
  std::string names;
  source.launch.generation_as_saved = [&] {
    ++asked;
    return names;
  };
  auto reads = ReadsPreviewRinkMasks(std::move(source));
  // No frame yet, and the game names no output: no mask, nothing said.
  PreviewRinkMask mask = reads();
  Expect(mask.image == nullptr && asked == 1 && run.said.empty(), "no output is named yet: no mask and no word");
  // The game names one: its mask, by that name's size.
  names = *saved;
  mask = reads();
  Expect(
      mask.image != nullptr && mask.generation == *saved && asked == 2,
      "before a frame names an output the game's saved name stands");
  // A frame names another output: the frame's name stands, and the game's settings are not asked again.
  run.played = {*turned, "a1", false};
  mask = reads();
  Expect(
      mask.image != nullptr && mask.generation == *turned && mask.authorization == "a1" && asked == 2 &&
          run.visited.back() == *turned,
      "an output a frame names is read by that name, and the saved settings are not asked");
  mask = reads();
  Expect(mask.generation == *turned && asked == 2, "nor at a later call");
}

void TestAPendingStart(const std::filesystem::path& directory) {
  Run run;
  run.directory = directory;
  run.masks = {{"launch", "launch.png"}, {"turned", "turned.png"}};
  // The layer is first asked for while a turn is pending: nothing is read, nothing is said, nothing drawn.
  run.played = {"", "", true};
  auto reads = ReadsPreviewRinkMasks(run.Source());
  PreviewRinkMask mask = reads();
  Expect(
      mask.image == nullptr && mask.generation.empty() && run.visited.empty() && run.said.empty(),
      "a layer first asked for during a turn has no mask yet");
  run.played = {"turned", "a1", false};
  mask = reads();
  Expect(
      mask.image != nullptr && mask.generation == "turned" && mask.authorization == "a1" &&
          run.visited == std::vector<std::string>{"turned"},
      "and takes the turned output's once that output plays");
}

void TestTheLocks(const std::filesystem::path& directory) {
  Run run;
  run.directory = directory;
  run.masks = {{"launch", "launch.png"}};
  // The run's output is asked with no lock of the reader's held: an answer that asks the reader itself
  // comes back.
  std::function<PreviewRinkMask()> reads;
  bool inside = false;
  int inner = 0;
  PreviewRinkMasksSource source = run.Source();
  source.played = [&] {
    if (!inside) {
      inside = true;
      inner += reads().image != nullptr;
      inside = false;
    }
    return PlayedOutput{"launch", "", false};
  };
  reads = ReadsPreviewRinkMasks(std::move(source));
  const PreviewRinkMask mask = reads();
  Expect(
      mask.image != nullptr && inner == 1 && run.visited.size() == 1,
      "the run's output is asked outside the reader's lock");
}

void TestTheLibrarysVisit(const std::filesystem::path& directory) {
  // With no visit of the test's the stitching library's is asked, for the output the run is on: a game
  // that is not there has no mask, and the record says so with the place the mask would be.
  Run run;
  run.directory = directory;
  PreviewRinkMasksSource source = run.Source();
  source.visit = nullptr;
  run.played = {"turned", "a1", false};
  auto reads = ReadsPreviewRinkMasks(std::move(source));
  const PreviewRinkMask mask = reads();
  const std::string place = (directory / "game" / "_hockeymon" / "rink_mask_0.png").string();
  Expect(
      mask.image == nullptr && mask.generation == "turned" && run.said.size() == 2 &&
          run.said[0].rfind(
              "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=" + place + " status=validation-failed message=", 0) ==
              0,
      "the stitching library's own reader is asked where the test hands none");
  Expect(run.visited.empty(), "and neither of the test's visits");
}
} // namespace

int main() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string scratch =
      ((root ? std::filesystem::path(root) : std::filesystem::temp_directory_path()) / "preview-rink-masks-XXXXXX")
          .string();
  if (!mkdtemp(scratch.data())) {
    std::cerr << "cannot make the test's directory" << std::endl;
    return 2;
  }
  TestTheOutputs(scratch);
  TestTheTurnedOutputsSize(scratch);
  TestAnOutputTheBuildCouldNotKnow(scratch);
  TestAPendingStart(scratch);
  TestTheLocks(scratch);
  TestTheLibrarysVisit(scratch);
  std::error_code ignored;
  std::filesystem::remove_all(scratch, ignored);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
