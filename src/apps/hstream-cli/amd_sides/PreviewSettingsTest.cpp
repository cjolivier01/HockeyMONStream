// What the preview of an AMD launch is made with (PreviewSettings.h): the channels' names, what the
// environment asks, the rink map's choice, the document's part of a launch, each channel's output settings
// with their sizes and waits, the window a channel is given, and each refusal's words. Nothing is made or
// drawn: no device, no display and no file but the baseline.
// docs/gpu-backend-one-application-plan.md, units 28, 29b and 31h.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"

namespace {
using hm::application::amd::PreviewChannelName;
using hm::application::amd::PreviewChannelOf;
using hm::application::amd::PreviewChannelText;
using hm::application::amd::PreviewEnvironment;
using hm::application::amd::PreviewLaunch;
using hm::application::amd::PreviewOutputSettings;
using hm::application::amd::PreviewPicture;
using hm::application::amd::PreviewRinkMapChoice;
using hm::application::amd::PreviewWindowOf;
using hm::application::amd::ReadPreviewEnvironment;
using hm::application::amd::ReadPreviewLaunch;
using hm::application::amd::ResolvePreviewOutput;
using hm::application::amd::ResolvePreviewRinkMap;
using Filter = hm::gpu::RgbResizeFilter;
using MapSize = hm::draw_display::RinkMiniMapOptions::Size;
using MapPosition = hm::draw_display::RinkMiniMapOptions::Position;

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
const PreviewChannelName kMonitor{PreviewPicture::kMonitor, 0};
PreviewChannelName Camera(unsigned camera) {
  return {PreviewPicture::kCamera, camera};
}

// An environment of the test's own.
std::function<const char*(const char*)> Variables(const std::map<std::string, std::string>& set) {
  return [set](const char* name) -> const char* {
    const auto found = set.find(name);
    return found == set.end() ? nullptr : found->second.c_str();
  };
}

// The baseline with one value put at a path of keys; `absent` takes the key away instead.
const char* const absent = nullptr;
YAML::Node baseline;
YAML::Node With(const std::vector<std::string>& path, const char* value) {
  YAML::Node document = YAML::Clone(baseline);
  std::vector<YAML::Node> nodes{document};
  for (size_t at = 0; at + 1 < path.size(); ++at)
    nodes.push_back(nodes.back()[path[at]]);
  if (value)
    nodes.back()[path.back()] = YAML::Load(value);
  else
    nodes.back().remove(path.back());
  return document;
}

void TestTheNames() {
  Expect(PreviewChannelText(kProgram) == "program", "Program's name");
  Expect(PreviewChannelText(kStitched) == "stitched", "Stitched's name");
  Expect(PreviewChannelText(Camera(0)) == "source0", "the left camera's name");
  Expect(PreviewChannelText(Camera(1)) == "source1", "the right camera's name");
  Expect(PreviewChannelText(Camera(12)) == "source12", "a twelfth camera's name");
  // A camera's number does not change the names of the two that have none.
  Expect(PreviewChannelText({PreviewPicture::kProgram, 3}) == "program", "Program has no number");
  Expect(PreviewChannelText({PreviewPicture::kStitched, 3}) == "stitched", "Stitched has no number");

  const auto is = [](const std::string& name, PreviewPicture picture, unsigned camera) {
    const auto channel = PreviewChannelOf(name);
    Expect(
        channel && channel->picture == picture && channel->camera == camera && PreviewChannelText(*channel) == name,
        "the channel named " + name);
  };
  is("program", PreviewPicture::kProgram, 0);
  is("stitched", PreviewPicture::kStitched, 0);
  is("source0", PreviewPicture::kCamera, 0);
  is("source1", PreviewPicture::kCamera, 1);
  is("source9", PreviewPicture::kCamera, 9);
  is("source10", PreviewPicture::kCamera, 10);
  is("source4294967295", PreviewPicture::kCamera, 4294967295u);
  for (const char* name :
       {"",
        "none",
        "main",
        "Program",
        "PROGRAM",
        "program ",
        " program",
        "program0",
        "stitched0",
        "stitch",
        "source",
        "sources",
        "source-1",
        "source+1",
        "source 1",
        "source1 ",
        "source01",
        "source00",
        "source1x",
        "sourcex",
        "source4294967296",
        "source99999999999999999999",
        "Source0",
        "camera0",
        "source0,source1"})
    Expect(!PreviewChannelOf(name), std::string("no channel is named '") + name + "'");
}

void TestTheEnvironment() {
  const auto none = ReadPreviewEnvironment(Variables({}));
  Expect(
      none.ok() && !none->offscreen && !none->muted && !none->rink_map && none->rink_map_run == "0" &&
          !none->rink_map_size && !none->rink_map_position,
      "an environment that sets nothing asks nothing: " + none.status().ToString());

  // The switch that draws into no window: 0 or 1, in the AMD launcher's words for anything else.
  const auto off = ReadPreviewEnvironment(Variables({{"HSTREAM_AMD_PREVIEW_OFFSCREEN", "0"}}));
  Expect(off.ok() && !off->offscreen, "HSTREAM_AMD_PREVIEW_OFFSCREEN=0 draws into a window");
  const auto on = ReadPreviewEnvironment(Variables({{"HSTREAM_AMD_PREVIEW_OFFSCREEN", "1"}}));
  Expect(on.ok() && on->offscreen && !on->muted && !on->rink_map, "HSTREAM_AMD_PREVIEW_OFFSCREEN=1 draws into none");
  for (const char* value : {"", "2", "-1", "true", "yes", "01", "10", " 1", "1 ", "00", "0 "})
    ExpectStatus(
        ReadPreviewEnvironment(Variables({{"HSTREAM_AMD_PREVIEW_OFFSCREEN", value}})),
        absl::StatusCode::kInvalidArgument,
        "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
        std::string("HSTREAM_AMD_PREVIEW_OFFSCREEN='") + value + "'");

  // The sound starts muted for 1 and for nothing else.
  const auto muted = ReadPreviewEnvironment(Variables({{"HSTREAM_RENDER_AUDIO_MUTED", "1"}}));
  Expect(muted.ok() && muted->muted && !muted->offscreen && !muted->rink_map, "HSTREAM_RENDER_AUDIO_MUTED=1");
  for (const char* value : {"", "0", "2", "true", "11", " 1"}) {
    const auto heard = ReadPreviewEnvironment(Variables({{"HSTREAM_RENDER_AUDIO_MUTED", value}}));
    Expect(heard.ok() && !heard->muted, std::string("HSTREAM_RENDER_AUDIO_MUTED='") + value + "' is heard");
  }

  // The desktop's Rink checkbox, with what it says of the map.
  const auto map = ReadPreviewEnvironment(Variables(
      {{"HSTREAM_UI_PREVIEW_RINK_MAP", "1"},
       {"HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "7"},
       {"HSTREAM_UI_PREVIEW_RINK_MAP_SIZE", "compact"},
       {"HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", "upper-left"}}));
  Expect(
      map.ok() && map->rink_map && map->rink_map_run == "7" && map->rink_map_size && *map->rink_map_size == "compact" &&
          map->rink_map_position && *map->rink_map_position == "upper-left" && !map->offscreen && !map->muted,
      "the checkbox with its run, size and place");
  const auto bare = ReadPreviewEnvironment(Variables({{"HSTREAM_UI_PREVIEW_RINK_MAP", "1"}}));
  Expect(
      bare.ok() && bare->rink_map && bare->rink_map_run == "0" && !bare->rink_map_size && !bare->rink_map_position,
      "the checkbox alone: run 0, no size and no place named");
  // What is set is kept as it is written, an empty text too: the choice below decides what it is worth.
  const auto empty = ReadPreviewEnvironment(Variables(
      {{"HSTREAM_UI_PREVIEW_RINK_MAP", "1"},
       {"HSTREAM_UI_PREVIEW_RINK_MAP_RUN", ""},
       {"HSTREAM_UI_PREVIEW_RINK_MAP_SIZE", ""},
       {"HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", ""}}));
  Expect(
      empty.ok() && empty->rink_map_run.empty() && empty->rink_map_size && empty->rink_map_size->empty() &&
          empty->rink_map_position && empty->rink_map_position->empty(),
      "empty texts are kept as they are");
  // With the checkbox off its other variables are not read.
  for (const char* value : {"0", "", "2", "true", " 1"}) {
    const auto unchecked = ReadPreviewEnvironment(Variables(
        {{"HSTREAM_UI_PREVIEW_RINK_MAP", value},
         {"HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "seven"},
         {"HSTREAM_UI_PREVIEW_RINK_MAP_SIZE", "huge"},
         {"HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", "middle"}}));
    Expect(
        unchecked.ok() && !unchecked->rink_map && unchecked->rink_map_run == "0" && !unchecked->rink_map_size &&
            !unchecked->rink_map_position,
        std::string("HSTREAM_UI_PREVIEW_RINK_MAP='") + value + "' is off and reads nothing more");
  }
  // All of it together.
  const auto all = ReadPreviewEnvironment(Variables(
      {{"HSTREAM_AMD_PREVIEW_OFFSCREEN", "1"},
       {"HSTREAM_RENDER_AUDIO_MUTED", "1"},
       {"HSTREAM_UI_PREVIEW_RINK_MAP", "1"}}));
  Expect(all.ok() && all->offscreen && all->muted && all->rink_map, "the three switches together");
  // The process's own environment is read the same way.
  for (const char* name :
       {"HSTREAM_AMD_PREVIEW_OFFSCREEN",
        "HSTREAM_RENDER_AUDIO_MUTED",
        "HSTREAM_UI_PREVIEW_RINK_MAP",
        "HSTREAM_UI_PREVIEW_RINK_MAP_RUN",
        "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE",
        "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION"})
    g_unsetenv(name);
  const auto own = ReadPreviewEnvironment();
  Expect(own.ok() && !own->offscreen && !own->muted && !own->rink_map, "a process that sets nothing asks nothing");
  g_setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "1", TRUE);
  g_setenv("HSTREAM_RENDER_AUDIO_MUTED", "1", TRUE);
  g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP", "1", TRUE);
  g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "12", TRUE);
  g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE", "large", TRUE);
  g_setenv("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION", "lower-left", TRUE);
  const auto set = ReadPreviewEnvironment();
  Expect(
      set.ok() && set->offscreen && set->muted && set->rink_map && set->rink_map_run == "12" && set->rink_map_size &&
          *set->rink_map_size == "large" && set->rink_map_position && *set->rink_map_position == "lower-left",
      "the process's own six variables: " + set.status().ToString());
  g_setenv("HSTREAM_AMD_PREVIEW_OFFSCREEN", "yes", TRUE);
  ExpectStatus(
      ReadPreviewEnvironment(),
      absl::StatusCode::kInvalidArgument,
      "HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1",
      "the process's own switch set to a word");
  for (const char* name :
       {"HSTREAM_AMD_PREVIEW_OFFSCREEN",
        "HSTREAM_RENDER_AUDIO_MUTED",
        "HSTREAM_UI_PREVIEW_RINK_MAP",
        "HSTREAM_UI_PREVIEW_RINK_MAP_RUN",
        "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE",
        "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION"})
    g_unsetenv(name);
}

PreviewEnvironment Checked(
    const std::string& run = "7",
    std::optional<std::string> size = std::nullopt,
    std::optional<std::string> position = std::nullopt) {
  PreviewEnvironment environment;
  environment.rink_map = true;
  environment.rink_map_run = run;
  environment.rink_map_size = std::move(size);
  environment.rink_map_position = std::move(position);
  return environment;
}

void TestTheRinkMap() {
  // With the checkbox off there is no choice, whatever else is said, and nothing of the document is asked.
  PreviewEnvironment unchecked = Checked("seven", std::string("huge"), std::string("middle"));
  unchecked.rink_map = false;
  for (const YAML::Node& document : {baseline, YAML::Load("{}"), YAML::Load("5")}) {
    const auto none = ResolvePreviewRinkMap(document, unchecked, std::nullopt);
    Expect(none.ok() && !*none, "no map without the checkbox: " + none.status().ToString());
  }

  // The shipped baseline's size and place, where the environment names neither.
  const auto shipped = ResolvePreviewRinkMap(baseline, Checked(), std::nullopt);
  Expect(
      shipped.ok() && *shipped && (*shipped)->run == 7 && (*shipped)->run_text == "7" &&
          (*shipped)->options.size == MapSize::kStandard && (*shipped)->options.position == MapPosition::kUpperRight &&
          !(*shipped)->options.home_is_dark,
      "the baseline's map: " + shipped.status().ToString());

  // The run is a number, as the desktop writes one.
  const struct {
    const char* text;
    uint64_t run;
  } runs[] = {
      {"0", 0},
      {"1", 1},
      {"7", 7},
      {"007", 7},
      {"4294967296", 4294967296u},
      {"18446744073709551615", 18446744073709551615u}};
  for (const auto& entry : runs) {
    const auto choice = ResolvePreviewRinkMap(baseline, Checked(entry.text), std::nullopt);
    Expect(
        choice.ok() && *choice && (*choice)->run == entry.run && (*choice)->run_text == entry.text,
        std::string("the run ") + entry.text);
  }
  for (const char* text : {"", "seven", "-1", "+1", "1.5", "7 ", " 7", "7x", "0x7", "18446744073709551616"})
    ExpectStatus(
        ResolvePreviewRinkMap(baseline, Checked(text), std::nullopt),
        absl::StatusCode::kInvalidArgument,
        "HSTREAM_UI_PREVIEW_RINK_MAP_RUN is a run number",
        std::string("the run '") + text + "'");

  // Every size and every place the map has, named by the environment.
  const struct {
    const char* text;
    MapSize size;
  } sizes[] = {
      {"icon", MapSize::kIcon},
      {"compact", MapSize::kCompact},
      {"standard", MapSize::kStandard},
      {"large", MapSize::kLarge}};
  const struct {
    const char* text;
    MapPosition position;
  } positions[] = {
      {"upper-right", MapPosition::kUpperRight},
      {"upper-left", MapPosition::kUpperLeft},
      {"lower-left", MapPosition::kLowerLeft}};
  for (const auto& size : sizes)
    for (const auto& position : positions) {
      const auto choice =
          ResolvePreviewRinkMap(baseline, Checked("3", std::string(size.text), std::string(position.text)), true);
      Expect(
          choice.ok() && *choice && (*choice)->options.size == size.size &&
              (*choice)->options.position == position.position && (*choice)->options.home_is_dark &&
              *(*choice)->options.home_is_dark,
          std::string("the map ") + size.text + " at " + position.text);
      // The same two named by the document alone.
      YAML::Node saved = YAML::Clone(baseline);
      saved["hstream_ui"]["preview_rink_map"]["size"] = size.text;
      saved["hstream_ui"]["preview_rink_map"]["position"] = position.text;
      const auto from_document = ResolvePreviewRinkMap(saved, Checked("3"), false);
      Expect(
          from_document.ok() && *from_document && (*from_document)->options.size == size.size &&
              (*from_document)->options.position == position.position && (*from_document)->options.home_is_dark &&
              !*(*from_document)->options.home_is_dark,
          std::string("the document's map ") + size.text + " at " + position.text);
    }

  // The environment's word goes before the document's, each of the two by itself.
  YAML::Node saved = YAML::Clone(baseline);
  saved["hstream_ui"]["preview_rink_map"]["size"] = "large";
  saved["hstream_ui"]["preview_rink_map"]["position"] = "lower-left";
  const auto sized = ResolvePreviewRinkMap(saved, Checked("1", std::string("icon")), std::nullopt);
  Expect(
      sized.ok() && *sized && (*sized)->options.size == MapSize::kIcon &&
          (*sized)->options.position == MapPosition::kLowerLeft,
      "the environment's size with the document's place");
  const auto placed = ResolvePreviewRinkMap(saved, Checked("1", std::nullopt, std::string("upper-left")), std::nullopt);
  Expect(
      placed.ok() && *placed && (*placed)->options.size == MapSize::kLarge &&
          (*placed)->options.position == MapPosition::kUpperLeft,
      "the document's size with the environment's place");

  // A size or a place the map has not, in the AMD launcher's words, wherever it was named.
  ExpectStatus(
      ResolvePreviewRinkMap(baseline, Checked("1", std::string("huge")), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "The preview rink mini-map has no size huge or no position upper-right",
      "a size the environment names and the map has not");
  ExpectStatus(
      ResolvePreviewRinkMap(baseline, Checked("1", std::nullopt, std::string("middle")), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "The preview rink mini-map has no size standard or no position middle",
      "a place the environment names and the map has not");
  ExpectStatus(
      ResolvePreviewRinkMap(baseline, Checked("1", std::string(""), std::string("")), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "The preview rink mini-map has no size  or no position ",
      "an empty size and an empty place");
  for (const char* size : {"Icon", "icon ", "small", "standard,large", "upper-right"})
    Expect(
        !ResolvePreviewRinkMap(baseline, Checked("1", std::string(size)), std::nullopt).ok(),
        std::string("no size '") + size + "'");
  for (const char* position : {"Upper-Right", "upper_right", "lower-right", "center", "large"})
    Expect(
        !ResolvePreviewRinkMap(baseline, Checked("1", std::nullopt, std::string(position)), std::nullopt).ok(),
        std::string("no position '") + position + "'");
  ExpectStatus(
      ResolvePreviewRinkMap(With({"hstream_ui", "preview_rink_map", "size"}, "enormous"), Checked("1"), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "The preview rink mini-map has no size enormous or no position upper-right",
      "a size the document names and the map has not");
  ExpectStatus(
      ResolvePreviewRinkMap(
          With({"hstream_ui", "preview_rink_map", "position"}, "lower-right"), Checked("1"), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "The preview rink mini-map has no size standard or no position lower-right",
      "a place the document names and the map has not");

  // A document that names none, where the environment does not either: the key is named.
  ExpectStatus(
      ResolvePreviewRinkMap(With({"hstream_ui", "preview_rink_map", "size"}, absent), Checked("1"), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "Missing hstream_ui.preview_rink_map.size",
      "a document without the size");
  ExpectStatus(
      ResolvePreviewRinkMap(With({"hstream_ui", "preview_rink_map", "position"}, absent), Checked("1"), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "Missing hstream_ui.preview_rink_map.position",
      "a document without the place");
  ExpectStatus(
      ResolvePreviewRinkMap(With({"hstream_ui", "preview_rink_map", "size"}, "[1, 2]"), Checked("1"), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "Missing hstream_ui.preview_rink_map.size",
      "a size that is a list");
  for (const char* document : {"{}", "5", "[1, 2]", "hstream_ui: 5", "hstream_ui: {preview_rink_map: 5}"}) {
    ExpectStatus(
        ResolvePreviewRinkMap(YAML::Load(document), Checked("1"), std::nullopt),
        absl::StatusCode::kInvalidArgument,
        "Missing hstream_ui.preview_rink_map.size",
        std::string("the document ") + document);
    // Such a document serves a launch whose environment names both.
    const auto named = ResolvePreviewRinkMap(
        YAML::Load(document), Checked("1", std::string("large"), std::string("lower-left")), std::nullopt);
    Expect(
        named.ok() && *named && (*named)->options.size == MapSize::kLarge &&
            (*named)->options.position == MapPosition::kLowerLeft,
        std::string("both named over the document ") + document);
  }
  // The run is looked at before the size and the place.
  ExpectStatus(
      ResolvePreviewRinkMap(baseline, Checked("x", std::string("huge")), std::nullopt),
      absl::StatusCode::kInvalidArgument,
      "HSTREAM_UI_PREVIEW_RINK_MAP_RUN is a run number",
      "a wrong run with a wrong size");
  // The document is read, not written.
  const YAML::Node bare = YAML::Load("{}");
  (void)ResolvePreviewRinkMap(bare, Checked("1"), std::nullopt);
  Expect(bare.size() == 0, "reading the map's choice leaves an empty document empty");
}

void TestTheLaunch() {
  // The shipped baseline.
  const auto shipped = ReadPreviewLaunch(baseline, false, false);
  Expect(shipped.ok(), "the baseline's launch: " + shipped.status().ToString());
  if (shipped.ok()) {
    Expect(shipped->device == 0, "the baseline's device");
    Expect(shipped->pool_frames == 8, "the baseline's pool");
    Expect(shipped->operation_timeout == 30 * GST_SECOND, "the baseline's operation timeout");
    Expect(shipped->cancellation_poll == 10 * GST_MSECOND, "the baseline's poll");
    Expect(shipped->maximum_encoded_packet_bytes == 67108864u, "the baseline's largest packet");
    Expect(shipped->pending_events == 10, "eight events and the reader's two pairs");
    Expect(
        shipped->resolution.max_width == 16384 && shipped->resolution.max_height == 16384 &&
            shipped->resolution.max_gpu_bytes == 536870912u && shipped->resolution.interpolation == 3,
        "the baseline's desktop bounds");
    Expect(shipped->overlay_reference == std::make_pair(1600u, 900u), "the baseline's reference for the layers");
    Expect(shipped->filter == Filter::kArea, "the baseline's filter averages");
    Expect(!shipped->realtime, "a launch that is not paced");
  }
  // The low memory profile takes the smaller budget and nothing else.
  const auto low = ReadPreviewLaunch(baseline, true, false);
  Expect(
      low.ok() && low->resolution.max_gpu_bytes == 33554432u && low->resolution.max_width == 16384 &&
          low->pool_frames == 8 && !low->realtime,
      "the low memory profile's budget: " + low.status().ToString());
  // The budget under the profile is the smaller of the two, whichever key holds it.
  const auto larger =
      ReadPreviewLaunch(With({"desktop_preview", "low_memory_max_gpu_bytes"}, "1073741824"), true, false);
  Expect(larger.ok() && larger->resolution.max_gpu_bytes == 536870912u, "a low memory budget above the ordinary one");
  // Normal speed is the launch's word, handed on.
  const auto paced = ReadPreviewLaunch(baseline, false, true);
  Expect(paced.ok() && paced->realtime && paced->resolution.max_gpu_bytes == 536870912u, "a paced launch");
  const auto both = ReadPreviewLaunch(baseline, true, true);
  Expect(both.ok() && both->realtime && both->resolution.max_gpu_bytes == 33554432u, "a paced launch in low memory");

  // Each of `runtime.amd`'s values a preview takes.
  const auto device = ReadPreviewLaunch(With({"runtime", "amd", "gpu_id"}, "1"), false, false);
  Expect(device.ok() && device->device == 1, "another device: " + device.status().ToString());
  const auto pool = ReadPreviewLaunch(With({"runtime", "amd", "output_pool_frames"}, "3"), false, false);
  Expect(pool.ok() && pool->pool_frames == 3, "another pool");
  const auto timeout = ReadPreviewLaunch(With({"runtime", "amd", "operation_timeout_ms"}, "1234"), false, false);
  Expect(timeout.ok() && timeout->operation_timeout == 1234 * GST_MSECOND, "another operation timeout");
  const auto poll = ReadPreviewLaunch(With({"runtime", "amd", "cancellation_poll_ms"}, "7"), false, false);
  Expect(poll.ok() && poll->cancellation_poll == 7 * GST_MSECOND, "another poll");
  const auto packet = ReadPreviewLaunch(With({"runtime", "amd", "maximum_encoded_packet_bytes"}, "4096"), false, false);
  Expect(packet.ok() && packet->maximum_encoded_packet_bytes == 4096u, "another largest packet");
  const auto reader = ReadPreviewLaunch(With({"runtime", "amd", "reader_queue_frames"}, "5"), false, false);
  Expect(reader.ok() && reader->pending_events == 13, "eight events and the reader's five pairs");

  // The desktop's bounds and the layers' reference.
  const auto bounds = ReadPreviewLaunch(
      With({"desktop_preview"}, "{max_width: 1920, max_height: 1080, max_gpu_bytes: 4194304, interpolation: 1}"),
      false,
      false);
  Expect(
      bounds.ok() && bounds->resolution.max_width == 1920 && bounds->resolution.max_height == 1080 &&
          bounds->resolution.max_gpu_bytes == 4194304u && bounds->resolution.interpolation == 1 &&
          bounds->filter == Filter::kBilinear,
      "other desktop bounds: " + bounds.status().ToString());
  const auto reference = ReadPreviewLaunch(
      With({"preview_reference"}, "{program_width: 1280, program_height: 720, source_width: 640, source_height: 360}"),
      false,
      false);
  Expect(
      reference.ok() && reference->overlay_reference == std::make_pair(1280u, 720u),
      "the layers' reference is Program's, for every channel: " + reference.status().ToString());

  // The filter, by the numbers an archive's filter is named with.
  const struct {
    const char* number;
    Filter filter;
  } filters[] = {
      {"0", Filter::kNearest},
      {"1", Filter::kBilinear},
      {"2", Filter::kCubic},
      {"3", Filter::kArea},
      {"4", Filter::kLanczos}};
  for (const auto& entry : filters) {
    const auto launch = ReadPreviewLaunch(With({"desktop_preview", "interpolation"}, entry.number), false, false);
    Expect(launch.ok() && launch->filter == entry.filter, std::string("the filter of interpolation ") + entry.number);
  }

  // What each reader refuses is refused in its own words.
  ExpectStatus(
      ReadPreviewLaunch(With({"desktop_preview"}, absent), false, false),
      absl::StatusCode::kInvalidArgument,
      "Missing desktop_preview configuration",
      "a document without the desktop's bounds");
  ExpectStatus(
      ReadPreviewLaunch(With({"desktop_preview", "max_width"}, absent), false, false),
      absl::StatusCode::kInvalidArgument,
      "Missing desktop_preview.max_width",
      "bounds without a width");
  ExpectStatus(
      ReadPreviewLaunch(With({"desktop_preview", "interpolation"}, "5"), false, false),
      absl::StatusCode::kInvalidArgument,
      "Out-of-range desktop_preview.interpolation",
      "a filter no archive names");
  ExpectStatus(
      ReadPreviewLaunch(With({"desktop_preview", "max_height"}, "1081"), false, false),
      absl::StatusCode::kInvalidArgument,
      "Desktop preview limits must have even dimensions",
      "an odd bound");
  // The low memory budget is asked for only under that profile.
  Expect(
      ReadPreviewLaunch(With({"desktop_preview", "low_memory_max_gpu_bytes"}, absent), false, false).ok(),
      "the ordinary profile does not read the low memory budget");
  ExpectStatus(
      ReadPreviewLaunch(With({"desktop_preview", "low_memory_max_gpu_bytes"}, absent), true, false),
      absl::StatusCode::kInvalidArgument,
      "Missing desktop_preview.low_memory_max_gpu_bytes",
      "the low memory profile without its budget");
  ExpectStatus(
      ReadPreviewLaunch(With({"preview_reference"}, absent), false, false),
      absl::StatusCode::kInvalidArgument,
      "Missing resolved preview_reference configuration",
      "a document without the layers' reference");
  ExpectStatus(
      ReadPreviewLaunch(With({"preview_reference", "program_height"}, "901"), false, false),
      absl::StatusCode::kInvalidArgument,
      "Invalid preview reference geometry: Out-of-range preview_reference.program_height",
      "an odd reference");
  // `runtime.amd`: its resolver's own status, whatever it says.
  for (const auto& document :
       {With({"runtime", "amd"}, absent),
        With({"runtime", "amd", "output_pool_frames"}, absent),
        With({"runtime", "amd", "operation_timeout_ms"}, "0"),
        YAML::Load("{}")}) {
    const auto resolved = hm::program::ResolveAmdProgramSettings(document);
    const auto launch = ReadPreviewLaunch(document, false, false);
    Expect(
        !resolved.ok() && !launch.ok() && launch.status() == resolved.status(),
        "runtime.amd's refusal is its resolver's: " + launch.status().ToString());
  }
  // `runtime.amd` is asked first, then the bounds, then the reference.
  YAML::Node nothing = YAML::Clone(baseline);
  nothing.remove("desktop_preview");
  nothing.remove("preview_reference");
  ExpectStatus(
      ReadPreviewLaunch(nothing, false, false),
      absl::StatusCode::kInvalidArgument,
      "Missing desktop_preview configuration",
      "the bounds are asked before the reference");
  nothing["runtime"].remove("amd");
  Expect(
      ReadPreviewLaunch(nothing, false, false).status() == hm::program::ResolveAmdProgramSettings(nothing).status(),
      "runtime.amd is asked before the bounds");
}

// A picture as a preview shows it, as the lifecycle harness works it out for its cases
// (AmdProgramLifecycleTest.py, native_preview_size): in its own shape, as large as the budget of one
// preview allows, counting the pool's surfaces and two more of four bytes a pixel in rows of a multiple of
// 256 bytes; never enlarged; both sides even.
std::pair<int, int> CaseSize(int width, int height, uint64_t budget, unsigned pool, int side) {
  const auto stored = [&](int w, int h) {
    return static_cast<uint64_t>((w * 4 + 255) & ~255) * static_cast<uint64_t>(h) * (pool + 2);
  };
  double scale = std::min({1.0, static_cast<double>(side) / width, static_cast<double>(side) / height});
  const auto fitted = [&] {
    return std::make_pair(
        std::max(2, static_cast<int>(width * scale) & ~1), std::max(2, static_cast<int>(height * scale) & ~1));
  };
  auto size = fitted();
  while (stored(size.first, size.second) > budget) {
    scale *= std::min(0.999, std::sqrt(static_cast<double>(budget) / stored(size.first, size.second)));
    size = fitted();
  }
  return size;
}

// The launch of the harness's preview cases: 32 MiB a preview, eight surfaces, sides of at most 16384. Its
// device and its filter are not what an output's settings hold before they are resolved.
PreviewLaunch CaseLaunch() {
  PreviewLaunch launch;
  launch.device = 1;
  launch.pool_frames = 8;
  launch.operation_timeout = 30 * GST_SECOND;
  launch.cancellation_poll = 10 * GST_MSECOND;
  launch.maximum_encoded_packet_bytes = 67108864;
  launch.pending_events = 10;
  launch.resolution = {16384, 16384, 32 * 1024 * 1024, 3};
  launch.overlay_reference = {1600, 900};
  launch.filter = Filter::kCubic;
  launch.realtime = false;
  return launch;
}

void TestAnOutput() {
  const PreviewLaunch launch = CaseLaunch();
  int context = 0;
  auto* const display = reinterpret_cast<GstContext*>(&context);

  // Program's preview of the cases' Program picture.
  const auto program = ResolvePreviewOutput(launch, kProgram, 3840, 2160, 60000, 1001, 1001, display);
  Expect(program.ok(), "Program's output: " + program.status().ToString());
  if (program.ok()) {
    const auto& sink = program->sink;
    Expect(
        program->channel.picture == PreviewPicture::kProgram && program->picture_width == 3840 &&
            program->picture_height == 2160,
        "Program's picture is kept");
    Expect(sink.kind == hm::program::VaProgramSinkKind::kPreview, "a preview's sink is a preview");
    Expect(sink.device == 1 && sink.pool_frames == 8, "the launch's device and pool");
    Expect(
        GST_VIDEO_INFO_FORMAT(&sink.video) == GST_VIDEO_FORMAT_P010_10LE && GST_VIDEO_INFO_WIDTH(&sink.video) == 1192 &&
            GST_VIDEO_INFO_HEIGHT(&sink.video) == 670,
        "Program's preview is ten bits at 1192 by 670");
    Expect(sink.video.fps_n == 60000 && sink.video.fps_d == 1001, "the pair clock's rate");
    Expect(sink.video.chroma_site == GST_VIDEO_CHROMA_SITE_JPEG, "centred chroma");
    Expect(
        sink.operation_timeout == 30 * GST_SECOND && sink.cancellation_poll == 10 * GST_MSECOND,
        "Program's preview has the launch's waits whole");
    Expect(!sink.realtime, "an unpaced launch's Program preview is not paced");
    Expect(sink.output_fd == -1 && sink.bitrate_kbps == 0 && sink.keyframe_interval == 0, "a preview writes no file");
    Expect(sink.maximum_encoded_packet_bytes == 67108864u, "the launch's largest packet");
    Expect(sink.window == 1001 && sink.gl_context == display, "the window and the display it is given");
    Expect(!sink.audio, "the sound is the first pair's to give");
    Expect(sink.overlay_reference && *sink.overlay_reference == std::make_pair(1600u, 900u), "the layers' reference");
    Expect(program->filter == Filter::kCubic, "the launch's filter");
  }

  // Stitched's and a camera's: the same but for their waits, and never paced.
  PreviewLaunch paced = launch;
  paced.realtime = true;
  const auto kept = ResolvePreviewOutput(paced, kProgram, 3840, 2160, 60000, 1001, 0, nullptr);
  Expect(kept.ok() && kept->sink.realtime, "a paced launch's Program preview keeps the pace");
  Expect(kept.ok() && kept->sink.window == 0 && kept->sink.gl_context == nullptr, "no window and no display given");
  for (const auto& channel : {kStitched, Camera(0), Camera(1)}) {
    const std::string name = PreviewChannelText(channel);
    const auto beside = ResolvePreviewOutput(paced, channel, 12348, 3258, 30, 1, 1002, display);
    Expect(beside.ok(), name + "'s output: " + beside.status().ToString());
    if (!beside.ok())
      continue;
    const auto& sink = beside->sink;
    Expect(beside->channel.picture == channel.picture && beside->channel.camera == channel.camera, name + " is named");
    Expect(!sink.realtime, name + " is never paced");
    Expect(
        sink.operation_timeout == 7500 * GST_MSECOND && sink.cancellation_poll == 10 * GST_MSECOND,
        name + " has a quarter of the launch's wait, and its poll where that is shorter");
    Expect(
        GST_VIDEO_INFO_WIDTH(&sink.video) == 1778 && GST_VIDEO_INFO_HEIGHT(&sink.video) == 468 &&
            GST_VIDEO_INFO_FORMAT(&sink.video) == GST_VIDEO_FORMAT_P010_10LE,
        name + " shows the panorama at 1778 by 468");
    Expect(sink.video.fps_n == 30 && sink.video.fps_d == 1, name + " has the pair clock's rate");
    Expect(
        sink.kind == hm::program::VaProgramSinkKind::kPreview && sink.pool_frames == 8 && sink.output_fd == -1 &&
            sink.window == 1002 && sink.gl_context == display && !sink.audio && sink.overlay_reference &&
            *sink.overlay_reference == std::make_pair(1600u, 900u) && beside->filter == Filter::kCubic,
        name + " is otherwise as Program's");
  }
  // A poll longer than the quarter comes down to it; one that is shorter stays.
  PreviewLaunch quick = launch;
  quick.operation_timeout = 20 * GST_MSECOND;
  quick.cancellation_poll = 10 * GST_MSECOND;
  const auto quartered = ResolvePreviewOutput(quick, kStitched, 640, 360, 30, 1, 0, nullptr);
  Expect(
      quartered.ok() && quartered->sink.operation_timeout == 5 * GST_MSECOND &&
          quartered->sink.cancellation_poll == 5 * GST_MSECOND,
      "a poll of twice the quartered wait comes down to it");
  const auto whole = ResolvePreviewOutput(quick, kProgram, 640, 360, 30, 1, 0, nullptr);
  Expect(
      whole.ok() && whole->sink.operation_timeout == 20 * GST_MSECOND &&
          whole->sink.cancellation_poll == 10 * GST_MSECOND,
      "Program's waits stay whole");
  quick.operation_timeout = 40 * GST_MSECOND;
  const auto equal = ResolvePreviewOutput(quick, Camera(0), 640, 360, 30, 1, 0, nullptr);
  Expect(
      equal.ok() && equal->sink.operation_timeout == 10 * GST_MSECOND &&
          equal->sink.cancellation_poll == 10 * GST_MSECOND,
      "a poll as long as the quartered wait stays");
  quick.operation_timeout = 3;
  const auto none = ResolvePreviewOutput(quick, Camera(0), 640, 360, 30, 1, 0, nullptr);
  Expect(
      none.ok() && none->sink.operation_timeout == 0 && none->sink.cancellation_poll == 0,
      "a wait shorter than four nanoseconds quarters to none");

  // The sizes, against the harness's own arithmetic and against what it gives for the cases' pictures.
  const struct {
    int width, height, shown_width, shown_height;
  } pictures[] = {
      {3840, 2160, 1192, 670}, // the cases' Program
      {12348, 3258, 1778, 468}, // the reference game's panorama
      {5312, 2988, 1192, 670}, // a camera
      {5792, 3258, 1216, 684}, // Program at the canvas' height
      {7680, 4320, 1192, 670},
      {8192, 2160, 1780, 468},
      {640, 360, 640, 360}, // a picture that fits is shown as it is
      {641, 361, 640, 360}, // even sides
      {2, 2, 2, 2},
      {3, 3, 2, 2},
      {16384, 16384, 894, 894},
      {20000, 1000, 4074, 202}, // past a side's bound
      {1000, 20000, 182, 3648},
      {65535, 65535, 894, 894},
  };
  for (const auto& picture : pictures) {
    const std::string name = std::to_string(picture.width) + " by " + std::to_string(picture.height);
    const auto output = ResolvePreviewOutput(launch, kStitched, picture.width, picture.height, 30, 1, 0, nullptr);
    const auto expected = CaseSize(picture.width, picture.height, 32 * 1024 * 1024, 8, 16384);
    Expect(
        expected == std::make_pair(picture.shown_width, picture.shown_height),
        "the harness's arithmetic for " + name + ": " + std::to_string(expected.first) + " by " +
            std::to_string(expected.second));
    Expect(
        output.ok() && GST_VIDEO_INFO_WIDTH(&output->sink.video) == picture.shown_width &&
            GST_VIDEO_INFO_HEIGHT(&output->sink.video) == picture.shown_height &&
            output->picture_width == picture.width && output->picture_height == picture.height,
        "a picture of " + name + " is shown at " + std::to_string(picture.shown_width) + " by " +
            std::to_string(picture.shown_height) + ": " +
            (output.ok() ? std::to_string(GST_VIDEO_INFO_WIDTH(&output->sink.video)) + " by " +
                     std::to_string(GST_VIDEO_INFO_HEIGHT(&output->sink.video))
                         : output.status().ToString()));
  }
  // Other budgets, pools and bounds, against the same arithmetic.
  const struct {
    uint64_t budget;
    unsigned pool;
    int side;
  } limits[] = {
      {536870912, 8, 16384}, {536870912, 2, 16384}, {4096 * 1024, 8, 1920}, {33554432, 1, 4096}, {1048576, 64, 16384}};
  for (const auto& limit : limits) {
    PreviewLaunch other = launch;
    other.resolution = {static_cast<unsigned>(limit.side), static_cast<unsigned>(limit.side), limit.budget, 3};
    other.pool_frames = limit.pool;
    for (const auto& picture : pictures) {
      const auto output = ResolvePreviewOutput(other, Camera(1), picture.width, picture.height, 30, 1, 0, nullptr);
      const auto expected = CaseSize(picture.width, picture.height, limit.budget, limit.pool, limit.side);
      Expect(
          output.ok() && GST_VIDEO_INFO_WIDTH(&output->sink.video) == expected.first &&
              GST_VIDEO_INFO_HEIGHT(&output->sink.video) == expected.second && output->sink.pool_frames == limit.pool,
          "a picture of " + std::to_string(picture.width) + " by " + std::to_string(picture.height) + " under " +
              std::to_string(limit.budget) + " bytes, " + std::to_string(limit.pool) + " surfaces and sides of " +
              std::to_string(limit.side) + ": " + output.status().ToString());
    }
  }

  // What is refused.
  for (const auto& size : std::vector<std::pair<int, int>>{{0, 360}, {640, 0}, {0, 0}, {-640, 360}, {640, -360}})
    ExpectStatus(
        ResolvePreviewOutput(launch, kStitched, size.first, size.second, 30, 1, 0, nullptr),
        absl::StatusCode::kInvalidArgument,
        "The preview of stitched has no picture",
        "a picture of " + std::to_string(size.first) + " by " + std::to_string(size.second));
  ExpectStatus(
      ResolvePreviewOutput(launch, kProgram, 0, 0, 30, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      "The preview of program has no picture",
      "Program without a picture");
  for (const auto& rate : std::vector<std::pair<int, int>>{{0, 1}, {30, 0}, {0, 0}, {-30, 1}, {30, -1}})
    ExpectStatus(
        ResolvePreviewOutput(launch, Camera(1), 640, 360, rate.first, rate.second, 0, nullptr),
        absl::StatusCode::kInvalidArgument,
        "The preview of source1 has no frame rate",
        "a rate of " + std::to_string(rate.first) + " to " + std::to_string(rate.second));
  // The picture is asked before the rate.
  ExpectStatus(
      ResolvePreviewOutput(launch, Camera(0), 0, 0, 0, 0, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      "The preview of source0 has no picture",
      "neither a picture nor a rate");
  const std::string bounds = "Invalid desktop preview geometry or GPU memory budget";
  ExpectStatus(
      ResolvePreviewOutput(launch, kStitched, 65536, 360, 30, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      bounds,
      "a picture wider than the desktop's reader takes");
  ExpectStatus(
      ResolvePreviewOutput(launch, kStitched, 1, 360, 30, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      bounds,
      "a picture one pixel wide");
  ExpectStatus(
      ResolvePreviewOutput(launch, kStitched, 640, 1, 30, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      bounds,
      "a picture one pixel high");
  // A rate of one picture a second is a rate.
  const auto slow = ResolvePreviewOutput(launch, Camera(0), 640, 360, 1, 1, 0, nullptr);
  Expect(
      slow.ok() && slow->sink.video.fps_n == 1 && slow->sink.video.fps_d == 1,
      "one picture a second: " + slow.status().ToString());
  PreviewLaunch broken = launch;
  broken.pool_frames = 0;
  ExpectStatus(
      ResolvePreviewOutput(broken, kStitched, 640, 360, 30, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      bounds,
      "a pool of no surface");
  broken = launch;
  broken.resolution.max_gpu_bytes = 1024;
  ExpectStatus(
      ResolvePreviewOutput(broken, kStitched, 640, 360, 30, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      bounds,
      "a budget that holds no picture");

  // A window the launch sized (unit 31h: the panorama's own window, scaled): the preview is of that size,
  // whatever the desktop's bounds give the picture, larger than they give it or larger than the picture; the
  // picture and everything else of the output are as without a size.
  {
    const auto plain = ResolvePreviewOutput(launch, kMonitor, 12348, 3258, 30, 1, 0, nullptr);
    Expect(
        plain.ok() && GST_VIDEO_INFO_WIDTH(&plain->sink.video) == 1778 &&
            GST_VIDEO_INFO_HEIGHT(&plain->sink.video) == 468,
        "the stitched monitor without a size is as large as the desktop's bounds allow: " + plain.status().ToString());
    for (const auto& size : std::vector<std::pair<int, int>>{{2656, 700}, {1328, 350}, {5312, 1402}, {20000, 5276}}) {
      const std::string name = std::to_string(size.first) + " by " + std::to_string(size.second);
      const auto sized = ResolvePreviewOutput(launch, kMonitor, 12348, 3258, 30, 1, 0, nullptr, size);
      Expect(
          sized.ok() && GST_VIDEO_INFO_WIDTH(&sized->sink.video) == size.first &&
              GST_VIDEO_INFO_HEIGHT(&sized->sink.video) == size.second && sized->picture_width == 12348 &&
              sized->picture_height == 3258,
          "a window of " + name + " is a preview of that size: " + sized.status().ToString());
      Expect(
          sized.ok() && plain.ok() && sized->sink.realtime == plain->sink.realtime &&
              sized->sink.pool_frames == plain->sink.pool_frames &&
              sized->sink.operation_timeout == plain->sink.operation_timeout && sized->filter == plain->filter &&
              GST_VIDEO_INFO_FORMAT(&sized->sink.video) == GST_VIDEO_INFO_FORMAT(&plain->sink.video) &&
              sized->sink.video.fps_n == plain->sink.video.fps_n && sized->sink.video.fps_d == plain->sink.video.fps_d,
          "a window of " + name + " changes nothing else of the output");
    }
    // A size the picture's own bounds would refuse is taken as the launch asked for it: the bounds are the
    // desktop's, for a preview it sizes.
    PreviewLaunch narrow = launch;
    narrow.resolution.max_gpu_bytes = 1024;
    const auto unbounded =
        ResolvePreviewOutput(narrow, kMonitor, 12348, 3258, 30, 1, 0, nullptr, std::pair<int, int>(2656, 700));
    Expect(
        unbounded.ok() && GST_VIDEO_INFO_WIDTH(&unbounded->sink.video) == 2656,
        "a sized window under a budget that holds no picture: " + unbounded.status().ToString());
    for (const auto& size : std::vector<std::pair<int, int>>{{0, 700}, {2656, 0}, {0, 0}, {-2, 700}, {2656, -2}})
      ExpectStatus(
          ResolvePreviewOutput(launch, kMonitor, 12348, 3258, 30, 1, 0, nullptr, size),
          absl::StatusCode::kInvalidArgument,
          "The preview of stitched was asked for a window of no size",
          "a window of " + std::to_string(size.first) + " by " + std::to_string(size.second));
    // The picture and the rate are asked before the size.
    ExpectStatus(
        ResolvePreviewOutput(launch, kMonitor, 0, 0, 30, 1, 0, nullptr, std::pair<int, int>(0, 0)),
        absl::StatusCode::kInvalidArgument,
        "The preview of stitched has no picture",
        "neither a picture nor a size");
    ExpectStatus(
        ResolvePreviewOutput(launch, kMonitor, 12348, 3258, 0, 1, 0, nullptr, std::pair<int, int>(0, 0)),
        absl::StatusCode::kInvalidArgument,
        "The preview of stitched has no frame rate",
        "neither a rate nor a size");
  }

  // The baseline's own launch gives the cases' Program picture whole.
  const auto shipped = ReadPreviewLaunch(baseline, false, false);
  const auto wide = shipped.ok() ? ResolvePreviewOutput(*shipped, kProgram, 3840, 2160, 60000, 1001, 0, nullptr)
                                 : absl::StatusOr<PreviewOutputSettings>(shipped.status());
  Expect(
      wide.ok() && GST_VIDEO_INFO_WIDTH(&wide->sink.video) == 3840 && GST_VIDEO_INFO_HEIGHT(&wide->sink.video) == 2160,
      "the baseline's budget shows 3840 by 2160 whole: " + wide.status().ToString());
  const auto low = ReadPreviewLaunch(baseline, true, false);
  const auto narrow = low.ok() ? ResolvePreviewOutput(*low, kProgram, 3840, 2160, 60000, 1001, 0, nullptr)
                               : absl::StatusOr<PreviewOutputSettings>(low.status());
  Expect(
      narrow.ok() && GST_VIDEO_INFO_WIDTH(&narrow->sink.video) == 1192 &&
          GST_VIDEO_INFO_HEIGHT(&narrow->sink.video) == 670,
      "the baseline's low memory budget is the cases': " + narrow.status().ToString());
}

void TestTheWindows() {
  const std::map<std::string, guint64> desktop{{"program", 1001}, {"stitched", 1002}, {"source0", 1003}};
  const auto window = [](const std::optional<uintptr_t>& given) {
    return given ? std::to_string(*given) : std::string("none");
  };
  // The desktop's window for each channel it named, and none for one it did not.
  Expect(
      PreviewWindowOf(desktop, 0, false, kProgram) == std::optional<uintptr_t>(1001), "the desktop's Program window");
  Expect(
      PreviewWindowOf(desktop, 0, false, kStitched) == std::optional<uintptr_t>(1002), "the desktop's Stitched window");
  Expect(PreviewWindowOf(desktop, 0, false, Camera(0)) == std::optional<uintptr_t>(1003), "the left camera's window");
  Expect(!PreviewWindowOf(desktop, 0, false, Camera(1)), "the right camera was named none");
  Expect(!PreviewWindowOf(desktop, 0, false, Camera(2)), "a third camera was named none");
  // With the desktop's channels the launch's own window is not Program's.
  Expect(
      PreviewWindowOf(desktop, 77, false, kProgram) == std::optional<uintptr_t>(1001),
      "the desktop's window goes before the launch's own: " + window(PreviewWindowOf(desktop, 77, false, kProgram)));
  Expect(!PreviewWindowOf(desktop, 77, false, Camera(1)), "the launch's own window is no camera's");
  // A launch that draws into no window: the numbers only say which channels there are.
  Expect(PreviewWindowOf(desktop, 0, true, kProgram) == std::optional<uintptr_t>(0), "Program draws into no window");
  Expect(PreviewWindowOf(desktop, 0, true, kStitched) == std::optional<uintptr_t>(0), "Stitched draws into no window");
  Expect(PreviewWindowOf(desktop, 0, true, Camera(0)) == std::optional<uintptr_t>(0), "a camera draws into no window");
  Expect(!PreviewWindowOf(desktop, 0, true, Camera(1)), "a channel that is not there is not there offscreen either");
  // Channels without Program's: Program has no window among them.
  const std::map<std::string, guint64> beside{{"stitched", 1002}};
  Expect(!PreviewWindowOf(beside, 5, false, kProgram), "the desktop named no window for Program");
  Expect(PreviewWindowOf(beside, 5, false, kStitched) == std::optional<uintptr_t>(1002), "and one for Stitched");

  // Without the desktop's channels: the launch's own window for Program, or one of the preview's own.
  const std::map<std::string, guint64> plain;
  Expect(PreviewWindowOf(plain, 77, false, kProgram) == std::optional<uintptr_t>(77), "the launch's own window");
  Expect(
      PreviewWindowOf(plain, 1, false, kProgram) == std::optional<uintptr_t>(1), "the launch's own window, the first");
  Expect(PreviewWindowOf(plain, 0, false, kProgram) == std::optional<uintptr_t>(0), "a window of the preview's own");
  Expect(PreviewWindowOf(plain, -1, false, kProgram) == std::optional<uintptr_t>(0), "a window below zero is none");
  Expect(PreviewWindowOf(plain, 77, true, kProgram) == std::optional<uintptr_t>(0), "no window offscreen");
  Expect(!PreviewWindowOf(plain, 77, false, kStitched), "Stitched has no window without the desktop's channels");
  Expect(!PreviewWindowOf(plain, 77, false, Camera(0)), "a camera has none either");
  Expect(!PreviewWindowOf(plain, 77, true, kStitched), "nor offscreen");
  // A window's number is handed on whole.
  const std::map<std::string, guint64> large{{"program", 0x1234567890abcdefULL}};
  Expect(
      PreviewWindowOf(large, 0, false, kProgram) == std::optional<uintptr_t>(0x1234567890abcdefULL),
      "a window of 64 bits");
  Expect(
      PreviewWindowOf(plain, 0x7fffffffffffffffLL, false, kProgram) == std::optional<uintptr_t>(0x7fffffffffffffffULL),
      "the launch's own window of 63 bits");
  // A name that is no channel's names no window: `none` among the desktop's is nothing.
  const std::map<std::string, guint64> odd{{"none", 9}, {"source01", 10}, {"source1", 11}};
  Expect(!PreviewWindowOf(odd, 0, false, kProgram) && !PreviewWindowOf(odd, 0, false, kStitched), "no channel of ours");
  Expect(PreviewWindowOf(odd, 0, false, Camera(1)) == std::optional<uintptr_t>(11), "the right camera by its name");
  Expect(!PreviewWindowOf(odd, 0, false, Camera(0)), "the left camera was not named");
}

// The stitched monitor (unit 29b): the render sink's picture of a launch that only stitches. It has
// Stitched's name, and the pace, the waits and the launch's own window as Program's preview has them.
void TestTheStitchedMonitor() {
  // Its name is Stitched's, with or without a number; the name alone is Stitched's own channel.
  Expect(PreviewChannelText(kMonitor) == "stitched", "the stitched monitor is named stitched");
  Expect(PreviewChannelText({PreviewPicture::kMonitor, 3}) == "stitched", "the stitched monitor has no number");
  const auto named = PreviewChannelOf("stitched");
  Expect(named && named->picture == PreviewPicture::kStitched, "the name stitched is Stitched's own channel");

  // Its output: the panorama at the size the desktop's bounds allow, as Stitched's, and paced and with the
  // launch's waits whole, as Program's.
  const PreviewLaunch launch = CaseLaunch();
  PreviewLaunch paced = launch;
  paced.realtime = true;
  int context = 0;
  auto* const display = reinterpret_cast<GstContext*>(&context);
  const auto monitor = ResolvePreviewOutput(paced, kMonitor, 12348, 3258, 30000, 1001, 1002, display);
  Expect(monitor.ok(), "the monitor's output: " + monitor.status().ToString());
  if (monitor.ok()) {
    const auto& sink = monitor->sink;
    Expect(
        monitor->channel.picture == PreviewPicture::kMonitor && monitor->picture_width == 12348 &&
            monitor->picture_height == 3258,
        "the monitor's picture is the panorama, kept");
    Expect(
        GST_VIDEO_INFO_WIDTH(&sink.video) == 1778 && GST_VIDEO_INFO_HEIGHT(&sink.video) == 468 &&
            GST_VIDEO_INFO_FORMAT(&sink.video) == GST_VIDEO_FORMAT_P010_10LE,
        "the monitor shows the panorama at 1778 by 468, ten bits");
    Expect(sink.realtime, "a paced launch's monitor keeps the pace");
    Expect(
        sink.operation_timeout == 30 * GST_SECOND && sink.cancellation_poll == 10 * GST_MSECOND,
        "the monitor has the launch's waits whole");
    Expect(sink.video.fps_n == 30000 && sink.video.fps_d == 1001, "the pair clock's rate");
    Expect(
        sink.kind == hm::program::VaProgramSinkKind::kPreview && sink.device == 1 && sink.pool_frames == 8 &&
            sink.output_fd == -1 && sink.window == 1002 && sink.gl_context == display && !sink.audio &&
            sink.overlay_reference && *sink.overlay_reference == std::make_pair(1600u, 900u) &&
            monitor->filter == Filter::kCubic,
        "the monitor is otherwise as Program's");
  }
  const auto unpaced = ResolvePreviewOutput(launch, kMonitor, 12348, 3258, 30000, 1001, 0, nullptr);
  Expect(unpaced.ok() && !unpaced->sink.realtime, "an unpaced launch's monitor is not paced");
  // Stitched's own preview of the same panorama is never paced and has a quarter of the wait.
  const auto beside = ResolvePreviewOutput(paced, kStitched, 12348, 3258, 30000, 1001, 0, nullptr);
  Expect(
      beside.ok() && !beside->sink.realtime && beside->sink.operation_timeout == 7500 * GST_MSECOND && monitor.ok() &&
          GST_VIDEO_INFO_WIDTH(&beside->sink.video) == GST_VIDEO_INFO_WIDTH(&monitor->sink.video) &&
          GST_VIDEO_INFO_HEIGHT(&beside->sink.video) == GST_VIDEO_INFO_HEIGHT(&monitor->sink.video),
      "Stitched's own preview is the same size, unpaced, with a quarter of the wait");
  ExpectStatus(
      ResolvePreviewOutput(launch, kMonitor, 0, 0, 30, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      "The preview of stitched has no picture",
      "the monitor without a picture");
  ExpectStatus(
      ResolvePreviewOutput(launch, kMonitor, 640, 360, 0, 1, 0, nullptr),
      absl::StatusCode::kInvalidArgument,
      "The preview of stitched has no frame rate",
      "the monitor without a rate");

  // Its window: the desktop's Stitched window under the desktop's channels, and the launch's own without
  // them, as Program's preview has the launch's own.
  const std::map<std::string, guint64> desktop{{"stitched", 1002}, {"source0", 1003}};
  Expect(
      PreviewWindowOf(desktop, 0, false, kMonitor) == std::optional<uintptr_t>(1002), "the desktop's Stitched window");
  Expect(
      PreviewWindowOf(desktop, 77, false, kMonitor) == std::optional<uintptr_t>(1002),
      "the desktop's window goes before the launch's own");
  Expect(PreviewWindowOf(desktop, 0, true, kMonitor) == std::optional<uintptr_t>(0), "no window offscreen");
  const std::map<std::string, guint64> programs{{"program", 1001}};
  Expect(!PreviewWindowOf(programs, 77, false, kMonitor), "Program's window is not the monitor's");
  const std::map<std::string, guint64> plain;
  Expect(PreviewWindowOf(plain, 77, false, kMonitor) == std::optional<uintptr_t>(77), "the launch's own window");
  Expect(PreviewWindowOf(plain, 0, false, kMonitor) == std::optional<uintptr_t>(0), "a window of the monitor's own");
  Expect(PreviewWindowOf(plain, 77, true, kMonitor) == std::optional<uintptr_t>(0), "no window offscreen without them");
  // Stitched's own channel still has no window without the desktop's channels.
  Expect(!PreviewWindowOf(plain, 77, false, kStitched), "Stitched's own channel has none without the desktop's");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: " << argv[0] << " BASELINE.yaml" << std::endl;
    return 2;
  }
  baseline = YAML::LoadFile(argv[1]);
  TestTheNames();
  TestTheEnvironment();
  TestTheRinkMap();
  TestTheLaunch();
  TestAnOutput();
  TestTheWindows();
  TestTheStitchedMonitor();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
