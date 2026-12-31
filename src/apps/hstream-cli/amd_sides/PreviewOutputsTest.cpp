// The outputs of an AMD launch's preview (PreviewOutputs.h), as far as no device is asked: what the opener
// turns down before it makes anything, and the Rink layer's mask: read once, where it is first asked for,
// against the panorama's size, and what is said of a mask that cannot be read. No device, and no file but
// the masks the test writes.
// docs/gpu-backend-one-application-plan.md, units 28 and 29b.
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "src/apps/hstream-cli/amd_sides/PreviewOutputs.h"

namespace {
using hm::application::amd::OpenPreviewOutput;
using hm::application::amd::PreviewChannelName;
using hm::application::amd::PreviewClock;
using hm::application::amd::PreviewLaunch;
using hm::application::amd::PreviewOutputSettings;
using hm::application::amd::PreviewPicture;
using hm::application::amd::PreviewRinkMap;
using hm::application::amd::PreviewRinkMask;
using hm::application::amd::PreviewRinkMaskSource;
using hm::application::amd::PreviewSound;
using hm::application::amd::ReadsPreviewRinkMask;
using hm::application::amd::ResolvePreviewOutput;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

template <class T>
void ExpectStatus(
    const absl::StatusOr<T>& result,
    absl::StatusCode code,
    const std::string& message,
    const std::string& what) {
  Expect(
      !result.ok() && result.status().code() == code && result.status().message() == message,
      what + ": " + (result.ok() ? std::string("answered") : result.status().ToString()));
}

const PreviewChannelName kProgram{PreviewPicture::kProgram, 0};
const PreviewChannelName kStitched{PreviewPicture::kStitched, 0};
const PreviewChannelName kCamera{PreviewPicture::kCamera, 1};
const PreviewChannelName kMonitor{PreviewPicture::kMonitor, 0};

PreviewOutputSettings Settings(const PreviewChannelName& channel, int width = 768, int height = 384) {
  PreviewLaunch launch;
  launch.pool_frames = 2;
  launch.operation_timeout = 5 * GST_SECOND;
  launch.cancellation_poll = GST_MSECOND;
  launch.maximum_encoded_packet_bytes = 4 * 1024 * 1024;
  launch.pending_events = 16;
  launch.resolution = {16384, 16384, 32 * 1024 * 1024, 3};
  launch.overlay_reference = {1600, 900};
  const auto settings = ResolvePreviewOutput(launch, channel, width, height, 25, 1, 0, nullptr);
  Expect(settings.ok(), "the test's settings: " + settings.status().ToString());
  return settings.ok() ? *settings : PreviewOutputSettings{};
}

PreviewClock Clock() {
  PreviewClock clock;
  gst_video_colorimetry_from_string(&clock.colorimetry, "bt709");
  clock.first_pair = 60 * GST_SECOND;
  return clock;
}

// What the opener turns down before it reaches a device.
void TestWhatIsNotOpened() {
  GstElement* handoff = GST_ELEMENT(gst_object_ref_sink(hm::program::NewProgramHandoffSink(16)));
  const PreviewClock clock = Clock();
  // Settings that were never resolved have no size.
  for (const PreviewChannelName& channel : {kProgram, kStitched, kCamera}) {
    PreviewOutputSettings bare;
    bare.channel = channel;
    ExpectStatus(
        OpenPreviewOutput(bare, clock, std::nullopt, std::nullopt, handoff, {}),
        absl::StatusCode::kInvalidArgument,
        "The preview of " + hm::application::amd::PreviewChannelText(channel) + " was given no size",
        "settings without a size");
    // Each of the four by itself: the window's width and height, and the picture's. One pixel is a size:
    // such settings are turned down for what else they lack, here the first pair's colorimetry or a
    // panorama smaller than its preview.
    const std::string no_size =
        "The preview of " + hm::application::amd::PreviewChannelText(channel) + " was given no size";
    PreviewClock plain;
    plain.first_pair = clock.first_pair;
    for (const int size : {0, 1}) {
      for (int which = 0; which < 4; ++which) {
        PreviewOutputSettings sized = Settings(channel);
        switch (which) {
          case 0:
            GST_VIDEO_INFO_WIDTH(&sized.sink.video) = size;
            break;
          case 1:
            GST_VIDEO_INFO_HEIGHT(&sized.sink.video) = size;
            break;
          case 2:
            sized.picture_width = size;
            break;
          default:
            sized.picture_height = size ? size : -1;
            break;
        }
        const auto opened = OpenPreviewOutput(sized, plain, std::nullopt, std::nullopt, handoff, {});
        const std::string said = opened.ok() ? std::string("answered") : opened.status().ToString();
        if (size == 0)
          ExpectStatus(
              opened,
              absl::StatusCode::kInvalidArgument,
              no_size,
              "a size without one of its four (" + std::to_string(which) + ")");
        else
          Expect(
              absl::IsInvalidArgument(opened.status()) && opened.status().message() != no_size,
              "one pixel is a size (" + std::to_string(which) + "): " + said);
      }
    }
  }
  // Sound is Program's alone.
  PreviewSound sound;
  ExpectStatus(
      OpenPreviewOutput(Settings(kStitched), clock, sound, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of stitched plays no sound",
      "sound for Stitched");
  ExpectStatus(
      OpenPreviewOutput(Settings(kCamera), clock, sound, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of source1 plays no sound",
      "sound for a camera");
  // A rink map is Program's and Stitched's, and is prepared.
  PreviewRinkMap unprepared;
  ExpectStatus(
      OpenPreviewOutput(Settings(kCamera), clock, std::nullopt, unprepared, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of source1 draws no rink map",
      "a rink map for a camera");
  ExpectStatus(
      OpenPreviewOutput(Settings(kProgram), clock, std::nullopt, unprepared, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of program was given a rink map that is not prepared",
      "Program's rink map without its map");
  ExpectStatus(
      OpenPreviewOutput(Settings(kStitched), clock, std::nullopt, unprepared, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of stitched was given a rink map that is not prepared",
      "Stitched's rink map without its map");
  {
    // A prepared map is a camera's no more than one that is not; Program and Stitched take it, and are
    // turned down for what else they lack, here the first pair's colorimetry.
    PreviewRinkMap prepared;
    prepared.map = std::make_shared<const hm::stitching::PlaybackRinkMap>();
    PreviewClock plain;
    plain.first_pair = clock.first_pair;
    ExpectStatus(
        OpenPreviewOutput(Settings(kCamera), plain, std::nullopt, prepared, handoff, {}),
        absl::StatusCode::kInvalidArgument,
        "The preview of source1 draws no rink map",
        "a prepared rink map for a camera");
    for (const PreviewChannelName& channel : {kProgram, kStitched})
      ExpectStatus(
          OpenPreviewOutput(Settings(channel), plain, std::nullopt, prepared, handoff, {}),
          absl::StatusCode::kInvalidArgument,
          "Program bridge needs known output colorimetry",
          "a prepared rink map is taken");
  }
  // The size is asked first, then the sound, then the map.
  PreviewOutputSettings bare;
  bare.channel = kCamera;
  ExpectStatus(
      OpenPreviewOutput(bare, clock, sound, unprepared, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of source1 was given no size",
      "nothing right");
  ExpectStatus(
      OpenPreviewOutput(Settings(kCamera), clock, sound, unprepared, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of source1 plays no sound",
      "sound and a map for a camera");
  // Program's sound is a track with a chapter that reads.
  ExpectStatus(
      OpenPreviewOutput(Settings(kProgram), clock, sound, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "the recorded track has no chapter",
      "a track without a chapter");
  // The track's bounds are its reader's to refuse, and a chapter that is not there is said in its words.
  sound.track.chapters = {"/nonexistent/camera.mp4"};
  ExpectStatus(
      OpenPreviewOutput(Settings(kProgram), clock, sound, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "MP4 audio requires positive finite packet, frame and time bounds",
      "a track without bounds");
  sound.track.bounds = {5 * GST_SECOND, 1024 * 1024, 4096, 8192, 192000};
  ExpectStatus(
      OpenPreviewOutput(Settings(kProgram), clock, sound, std::nullopt, handoff, {}),
      absl::StatusCode::kNotFound,
      "MP4 audio requires a local regular file: /nonexistent/camera.mp4",
      "a chapter that cannot be read");
  // What the launcher's output refuses before it makes anything, in its words.
  ExpectStatus(
      OpenPreviewOutput(Settings(kProgram), clock, std::nullopt, std::nullopt, nullptr, {}),
      absl::StatusCode::kInvalidArgument,
      "Program bridge needs its handoff sink and matching audio configuration",
      "no element to read");
  PreviewClock colourless;
  colourless.first_pair = clock.first_pair;
  for (const PreviewChannelName& channel : {kProgram, kStitched, kCamera})
    ExpectStatus(
        OpenPreviewOutput(Settings(channel), colourless, std::nullopt, std::nullopt, handoff, {}),
        absl::StatusCode::kInvalidArgument,
        "Program bridge needs known output colorimetry",
        "a first pair without its colorimetry");
  // Stitched's picture is the panorama: one smaller than its preview was made for another panorama.
  PreviewOutputSettings smaller = Settings(kStitched);
  smaller.picture_width = GST_VIDEO_INFO_WIDTH(&smaller.sink.video) - 2;
  ExpectStatus(
      OpenPreviewOutput(smaller, clock, std::nullopt, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The Stitched preview cannot enlarge the panorama",
      "a panorama smaller than its preview");
  gst_object_unref(handoff);
}

// The stitched monitor (unit 29b): what its opener turns down before it reaches a device. It takes the
// sound, as Program's does, and no rink map.
void TestWhatTheMonitorIsNotOpenedWith() {
  GstElement* handoff = GST_ELEMENT(gst_object_ref_sink(hm::program::NewProgramHandoffSink(16)));
  const PreviewClock clock = Clock();
  PreviewOutputSettings bare;
  bare.channel = kMonitor;
  ExpectStatus(
      OpenPreviewOutput(bare, clock, std::nullopt, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of stitched was given no size",
      "the monitor's settings without a size");
  // The sound is taken: what is refused of it is the track's, as for Program's.
  PreviewSound sound;
  ExpectStatus(
      OpenPreviewOutput(Settings(kMonitor), clock, sound, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "the recorded track has no chapter",
      "the monitor's sound without a chapter");
  sound.track.chapters = {"/nonexistent/camera.mp4"};
  sound.track.bounds = {5 * GST_SECOND, 1024 * 1024, 4096, 8192, 192000};
  ExpectStatus(
      OpenPreviewOutput(Settings(kMonitor), clock, sound, std::nullopt, handoff, {}),
      absl::StatusCode::kNotFound,
      "MP4 audio requires a local regular file: /nonexistent/camera.mp4",
      "the monitor's sound from a chapter that cannot be read");
  // A rink map: one that is not prepared in the words every output has for it, a prepared one in the
  // monitor's own, whatever else the opening lacks.
  PreviewRinkMap unprepared;
  ExpectStatus(
      OpenPreviewOutput(Settings(kMonitor), clock, std::nullopt, unprepared, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "The preview of stitched was given a rink map that is not prepared",
      "the monitor's rink map without its map");
  PreviewRinkMap prepared;
  prepared.map = std::make_shared<const hm::stitching::PlaybackRinkMap>();
  PreviewClock colourless;
  colourless.first_pair = clock.first_pair;
  for (const PreviewClock& first : {clock, colourless})
    ExpectStatus(
        OpenPreviewOutput(Settings(kMonitor), first, std::nullopt, prepared, handoff, {}),
        absl::StatusCode::kInvalidArgument,
        "The stitched monitor draws no rink map",
        "a prepared rink map for the monitor");
  // What the launcher's monitor refuses before it makes anything, in its words.
  ExpectStatus(
      OpenPreviewOutput(Settings(kMonitor), clock, std::nullopt, std::nullopt, nullptr, {}),
      absl::StatusCode::kInvalidArgument,
      "Program bridge needs its handoff sink and matching audio configuration",
      "the monitor with no element to read");
  ExpectStatus(
      OpenPreviewOutput(Settings(kMonitor), colourless, std::nullopt, std::nullopt, handoff, {}),
      absl::StatusCode::kInvalidArgument,
      "Program bridge needs known output colorimetry",
      "the monitor at a first pair without its colorimetry");
  gst_object_unref(handoff);
}

// A mask of the test's own: a picture of one level, of this size, as a PNG.
std::filesystem::path Mask(const std::filesystem::path& directory, const char* name, int width, int height) {
  const std::filesystem::path path = directory / name;
  const cv::Mat picture(height, width, CV_8UC1, cv::Scalar(255));
  Expect(cv::imwrite(path.string(), picture), std::string("the test's mask ") + name);
  return path;
}

struct Said {
  std::vector<std::string> lines;
  std::function<void(const std::string&)> Say() {
    return [this](const std::string& record) { lines.push_back(record); };
  }
};

void TestTheRinkMask(const std::filesystem::path& directory) {
  const std::filesystem::path mask = Mask(directory, "rink_mask_0.png", 128, 64);
  const std::filesystem::path other = Mask(directory, "other.png", 64, 64);
  const std::filesystem::path game = directory / "game";
  int visits = 0;
  Said said;
  const auto source = [&](const std::filesystem::path& file) {
    PreviewRinkMaskSource made;
    made.game = game;
    made.generation = "generation-7";
    made.authorization = "authorization-3";
    made.canvas_width = 128;
    made.canvas_height = 64;
    made.channels = {"program", "stitched"};
    made.say = said.Say();
    made.visit = [&visits, file](const std::function<absl::Status(const std::string&)>& reader) {
      ++visits;
      return reader(file.string());
    };
    return made;
  };

  // The mask of the panorama's size: read once, at the first call, and the same from then on.
  auto reads = ReadsPreviewRinkMask(source(mask));
  Expect(visits == 0, "nothing is read before the layer is asked for");
  const PreviewRinkMask first = reads();
  Expect(visits == 1, "the first call reads the mask");
  Expect(first.image != nullptr, "a mask of the panorama's size is taken");
  if (first.image)
    Expect(
        first.image->canvas_width == 128 && first.image->canvas_height == 64 && !first.image->alpha.empty(),
        "with its picture and the canvas it is of");
  Expect(first.file == mask.string(), "the file it was read from: " + first.file);
  Expect(first.generation == "generation-7" && first.authorization == "authorization-3", "the output it is of");
  const PreviewRinkMask second = reads();
  Expect(visits == 1 && second.image == first.image && second.file == first.file, "a second call reads nothing");
  auto copy = reads;
  Expect(copy().image == first.image && visits == 1, "a copy of the reader is the same reader");
  Expect(said.lines.empty(), "a mask that is read says nothing here: its output says that it has it");

  // A mask of another size is not that output's: said once for each channel, and the layer has no mask.
  visits = 0;
  auto mismatched = ReadsPreviewRinkMask(source(other));
  const PreviewRinkMask none = mismatched();
  Expect(none.image == nullptr && visits == 1, "a mask of another size is not taken");
  Expect(none.file == other.string() && none.generation == "generation-7", "the file and the output are named");
  const std::string why =
      " status=validation-failed message=FAILED_PRECONDITION: field mask dimensions do not exactly match the live "
      "stitched canvas\n";
  Expect(
      said.lines ==
          (std::vector<std::string>{
              "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=" + other.string() + why,
              "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=" + other.string() + why}),
      "each channel says the mask that cannot be used: " + (said.lines.empty() ? std::string() : said.lines.front()));
  said.lines.clear();
  Expect(mismatched().image == nullptr && visits == 1 && said.lines.empty(), "and it is read and said once");

  // A source that names its output as the game saves it (unit 30b): the graph was built before its
  // calibration, or with the settings the launch resolved before it. Nothing is asked while it is made.
  // Each call asks for the name: none is no mask and no word, the first name reads the mask at that name's
  // size, the same name reads nothing again, and another name reads again.
  {
    const auto named =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", 0, 128, 64);
    const auto renamed =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=5a\n", 0, 128, 64);
    Expect(named.ok() && renamed.ok(), "a stitched output of the mask's size has a name: " + named.status().ToString());
    int asked = 0;
    std::string saved;
    visits = 0;
    PreviewRinkMaskSource late = source(mask);
    late.generation = "the output the graph replaces";
    late.canvas_width = 64;
    late.canvas_height = 64;
    late.generation_as_saved = [&asked, &saved] {
      ++asked;
      return saved;
    };
    auto later = ReadsPreviewRinkMask(late);
    Expect(asked == 0 && visits == 0, "a source that names its output as saved is asked nothing while it is made");
    // The game names no output yet: its calibration is still to come.
    const PreviewRinkMask before = later();
    Expect(
        asked == 1 && visits == 0 && before.image == nullptr && before.generation.empty(),
        "while the game names no output there is no mask, and the build's own name and size do not stand in");
    Expect(said.lines.empty(), "and nothing is said: no mask was refused");
    Expect(later().image == nullptr && asked == 2 && visits == 0, "the next call asks again");
    // The calibration is made: the game names its output.
    saved = named.ok() ? *named : std::string();
    const PreviewRinkMask taken = later();
    Expect(asked == 3 && visits == 1, "once the game names an output the mask is read, once");
    Expect(
        taken.image != nullptr && taken.generation == saved,
        "the mask is taken for the output named then, at that name's size, and not for the build's: " +
            taken.generation);
    Expect(later().image == taken.image && asked == 4 && visits == 1, "the same name asks and reads no mask again");
    // Another output: the mask of that one is read.
    saved = renamed.ok() ? *renamed : std::string();
    const PreviewRinkMask again = later();
    Expect(
        asked == 5 && visits == 2 && again.image != nullptr && again.generation == saved,
        "a name that is another output's reads the mask again, for that output: " + again.generation);
    Expect(said.lines.empty(), "and nothing is said of a mask that is read");
    // A third output, whose mask does not validate: the name holds another size than the mask's file is of.
    // The reader that holds the mask of the output before answers no image under the new name, so that no
    // frame of that output is tinted with the mask of another, and each channel says once why.
    {
      const auto unlike =
          hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=6b\n", 0, 64, 64);
      Expect(unlike.ok(), "a stitched output of another size has a name: " + unlike.status().ToString());
      saved = unlike.ok() ? *unlike : std::string();
      const PreviewRinkMask refused = later();
      Expect(asked == 6 && visits == 3, "a name that is a third output's reads the mask again");
      Expect(
          refused.image == nullptr && refused.generation == saved,
          "a mask that does not validate for the output named now leaves no image: the one read for the output "
          "before does not stand in under the new name: " +
              refused.generation);
      Expect(
          said.lines.size() == 2 &&
              said.lines.front().find("field mask dimensions do not exactly match the live stitched canvas") !=
                  std::string::npos,
          "and each channel says why: " + (said.lines.empty() ? std::string() : said.lines.front()));
      said.lines.clear();
      Expect(
          later().image == nullptr && asked == 7 && visits == 3 && said.lines.empty(),
          "read and said once: the same name is not read again");
      // The output before, named again: its mask is read again and taken.
      saved = renamed.ok() ? *renamed : std::string();
      const PreviewRinkMask back = later();
      Expect(
          asked == 8 && visits == 4 && back.image != nullptr && back.generation == saved && said.lines.empty(),
          "and the output read before, named again, has its mask again: " + back.generation);
    }
    // A name that holds no size: the canvas has no size, and each channel says so once.
    visits = 0;
    PreviewRinkMaskSource sizeless = source(mask);
    sizeless.generation_as_saved = [] { return std::string("an output's name that holds no size"); };
    auto never = ReadsPreviewRinkMask(sizeless);
    const PreviewRinkMask nothing = never();
    Expect(
        nothing.image == nullptr && visits == 0,
        "a name that holds no size has no mask, and the build's own size does not stand in");
    Expect(
        said.lines.size() == 2 && said.lines.front().find("the stitched canvas has no size") != std::string::npos,
        "each channel says the canvas has no size: " + (said.lines.empty() ? std::string() : said.lines.front()));
    said.lines.clear();
    Expect(never().image == nullptr && said.lines.empty(), "said once: the same name is not read again");
    // No name at all, ever: nothing is read and nothing said.
    PreviewRinkMaskSource unnamed = source(mask);
    unnamed.generation_as_saved = [] { return std::string(); };
    auto silent = ReadsPreviewRinkMask(unnamed);
    Expect(
        silent().image == nullptr && silent().image == nullptr && visits == 0 && said.lines.empty(),
        "an output that is never named has no mask and no word");
  }

  // A file that is not there: the loader's own word.
  visits = 0;
  auto missing = ReadsPreviewRinkMask(source(directory / "absent.png"));
  Expect(missing().image == nullptr, "a mask that is not there");
  Expect(
      said.lines.size() == 2 &&
          said.lines.front() ==
              "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=" + (directory / "absent.png").string() +
                  " status=validation-failed message=FAILED_PRECONDITION: file could not be opened\n",
      "the loader's word for it: " + (said.lines.empty() ? std::string() : said.lines.front()));
  said.lines.clear();

  // The calibration's own refusal, before any file is read: the file named is the game's.
  PreviewRinkMaskSource refused = source(mask);
  refused.channels = {"stitched"};
  refused.visit = [](const std::function<absl::Status(const std::string&)>&) {
    return absl::AbortedError("the saved mask is of\r\nanother output");
  };
  auto unvisited = ReadsPreviewRinkMask(refused);
  Expect(unvisited().image == nullptr, "a mask the calibration refuses");
  Expect(
      said.lines ==
          std::vector<std::string>{
              "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=" +
              (game / "_hockeymon" / "rink_mask_0.png").string() +
              " status=validation-failed message=ABORTED: the saved mask is of  another output\n"},
      "the refusal in one line, for the one channel, with the game's own mask named: " +
          (said.lines.empty() ? std::string() : said.lines.front()));
  said.lines.clear();

  // A panorama without a size has no mask, and nothing is read for it.
  for (const auto& size : std::vector<std::pair<int, int>>{{0, 64}, {128, 0}, {-1, 64}}) {
    visits = 0;
    PreviewRinkMaskSource sizeless = source(mask);
    sizeless.canvas_width = size.first;
    sizeless.canvas_height = size.second;
    auto unread = ReadsPreviewRinkMask(sizeless);
    Expect(unread().image == nullptr && visits == 0, "a panorama without a size reads no mask");
    Expect(
        said.lines.size() == 2 &&
            said.lines.front().find(
                "status=validation-failed message=FAILED_PRECONDITION: the stitched canvas has no "
                "size") != std::string::npos,
        "and says so");
    said.lines.clear();
  }

  // A panorama of one pixel has a size, and its mask is taken.
  {
    PreviewRinkMaskSource smallest = source(Mask(directory, "dot.png", 1, 1));
    smallest.canvas_width = smallest.canvas_height = 1;
    Expect(
        ReadsPreviewRinkMask(smallest)().image != nullptr && said.lines.empty(),
        "a panorama of one pixel has a mask: " + (said.lines.empty() ? std::string() : said.lines.front()));
    said.lines.clear();
  }
  // The launcher's bounds: a mask wider than a texture is taken and brought down to one, and so is a mask of
  // more pixels than a texture holds.
  {
    PreviewRinkMaskSource panorama = source(Mask(directory, "wide.png", 12290, 8));
    panorama.canvas_width = 12290;
    panorama.canvas_height = 8;
    const PreviewRinkMask taken = ReadsPreviewRinkMask(panorama)();
    Expect(
        taken.image != nullptr,
        "a mask wider than a texture is taken: " + (said.lines.empty() ? std::string() : said.lines.front()));
    if (taken.image)
      Expect(
          taken.image->canvas_width == 12290 && taken.image->canvas_height == 8 && taken.image->width > 0 &&
              taken.image->width <= 12288,
          "at a texture's width, for the panorama it is of: " + std::to_string(taken.image->width));
    said.lines.clear();
    PreviewRinkMaskSource whole = source(Mask(directory, "large.png", 8192, 4400));
    whole.canvas_width = 8192;
    whole.canvas_height = 4400;
    const PreviewRinkMask reduced = ReadsPreviewRinkMask(whole)();
    Expect(
        reduced.image != nullptr,
        "a mask of more pixels than a texture holds is taken: " +
            (said.lines.empty() ? std::string() : said.lines.front()));
    if (reduced.image)
      Expect(
          reduced.image->canvas_width == 8192 && reduced.image->canvas_height == 4400 && reduced.image->width < 8192 &&
              std::uint64_t{reduced.image->width} * reduced.image->height <= 32u * 1024u * 1024u,
          "brought down to what one holds: " + std::to_string(reduced.image->width) + "x" +
              std::to_string(reduced.image->height));
    said.lines.clear();
  }

  // No channel: nothing is said, and the mask is none.
  PreviewRinkMaskSource silent = source(other);
  silent.channels.clear();
  Expect(ReadsPreviewRinkMask(silent)().image == nullptr && said.lines.empty(), "a mask nobody draws says nothing");

  // Without a visitor of its own the stitching library's is asked, which finds no calibration in a
  // directory that is no game's: the layer has no mask, and each channel says so.
  PreviewRinkMaskSource library = source(mask);
  library.visit = nullptr;
  library.game = directory / "no-game";
  std::filesystem::create_directories(library.game);
  auto of_the_library = ReadsPreviewRinkMask(library);
  const PreviewRinkMask unowned = of_the_library();
  Expect(unowned.image == nullptr, "a directory that is no game's has no mask");
  Expect(
      said.lines.size() == 2 &&
          said.lines.front().find(
              "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=" +
              (library.game / "_hockeymon" / "rink_mask_0.png").string() + " status=validation-failed message=") == 0,
      "said in the record's form: " + (said.lines.empty() ? std::string() : said.lines.front()));
  for (const std::string& line : said.lines)
    Expect(!line.empty() && line.back() == '\n' && line.find('\n') == line.size() - 1, "a record is one line: " + line);
}

// A source that names nowhere to say its records prints them itself, each once; one that names somewhere
// prints nothing beside.
std::string printed;
void TestARecordWithoutSay() {
  const GPrintFunc before = g_set_print_handler(+[](const gchar* text) { printed += text ? text : ""; });
  PreviewRinkMaskSource source;
  source.game = "/games/none";
  source.generation = "generation-7";
  source.canvas_width = 0;
  source.canvas_height = 64;
  source.channels = {"program"};
  const std::string record =
      "HSTREAM_PREVIEW_OVERLAY channel=program rink-mask=/games/none/_hockeymon/rink_mask_0.png "
      "status=validation-failed message=FAILED_PRECONDITION: the stitched canvas has no size\n";
  printed.clear();
  Expect(
      ReadsPreviewRinkMask(source)().image == nullptr && printed == record,
      "a source without `say` prints its record itself: [" + printed + "]");
  printed.clear();
  Said said;
  source.say = said.Say();
  Expect(
      ReadsPreviewRinkMask(source)().image == nullptr && said.lines == std::vector<std::string>{record},
      "one with `say` says it there: " + (said.lines.empty() ? std::string() : said.lines.front()));
  Expect(printed.empty(), "and prints nothing beside: [" + printed + "]");
  g_set_print_handler(before);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  const char* root = std::getenv("TEST_TMPDIR");
  std::string scratch =
      ((root ? std::filesystem::path(root) : std::filesystem::temp_directory_path()) / "preview-outputs-XXXXXX")
          .string();
  if (!mkdtemp(scratch.data())) {
    std::cerr << "cannot make the test's directory" << std::endl;
    return 2;
  }
  TestWhatIsNotOpened();
  TestWhatTheMonitorIsNotOpenedWith();
  TestTheRinkMask(scratch);
  TestARecordWithoutSay();
  std::error_code ignored;
  std::filesystem::remove_all(scratch, ignored);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
