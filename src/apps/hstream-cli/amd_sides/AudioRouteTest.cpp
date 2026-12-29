// The sound of an AMD launch's archives (AudioRoute.h): the route a block asks for and what it refuses,
// what an instance is told block by block, where the track stands at the pair clock's zero, and the bounds
// the document gives its reading. Nothing is played or read: no device and no file but the baseline.
// docs/gpu-backend-one-application-plan.md, unit 26.
#include <climits>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/AudioRoute.h"

namespace {
using hm::application::amd::AddAudioRoute;
using hm::application::amd::AudioBounds;
using hm::application::amd::AudioRoute;
using hm::application::amd::AudioRouteOf;
using hm::application::amd::AudioRouteOfBlocks;
using hm::application::amd::AudioSourceOffset;
using hm::application::amd::ReadAudioBounds;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// The structural file's block as the application parses it: the cameras' own track, to the instance's
// sinks, none of them by its number.
NvDsHmAudioConfig Block(guint camera = 0) {
  NvDsHmAudioConfig block{};
  block.enable = TRUE;
  block.src = SRC_SOURCE_BIN;
  block.source_id = camera;
  block.dest = DEST_SINK;
  block.sink_id = -1;
  for (gint& sink : block.multi_sink_ids)
    sink = -1;
  std::strcpy(block.alsa_src_device, "hw:0,0");
  return block;
}

std::string NotYet(const std::string& what) {
  return "The AMD application does not yet support " + what + " (create_hmaudio_bin)";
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

void ExpectStatus(
    const absl::Status& status,
    absl::StatusCode code,
    const std::string& message,
    const std::string& what) {
  Expect(status.code() == code && status.message() == message, what + ": " + status.ToString());
}

void TestTheRoute() {
  const auto left = AudioRouteOf(Block(0));
  Expect(left.ok() && left->camera == 0, "the left camera's track: " + left.status().ToString());
  const auto right = AudioRouteOf(Block(1));
  Expect(right.ok() && right->camera == 1, "the right camera's track: " + right.status().ToString());

  // A source that is not a camera's own track.
  for (const guint src : {static_cast<guint>(SRC_DEFAULT), static_cast<guint>(SRC_FILE), 3u}) {
    auto block = Block();
    block.src = src;
    ExpectStatus(
        AudioRouteOf(block),
        absl::StatusCode::kUnimplemented,
        NotYet("sound from anything but a camera's own recorded track (src " + std::to_string(src) + ", not 2)"),
        "src " + std::to_string(src));
  }
  // A destination that is not the instance's sinks.
  for (const guint dest : {static_cast<guint>(DEST_INDEPENDENT), static_cast<guint>(DEST_MULTI_SINK), 3u}) {
    auto block = Block();
    block.dest = dest;
    ExpectStatus(
        AudioRouteOf(block),
        absl::StatusCode::kUnimplemented,
        NotYet("sound for anything but the instance's sinks (dest " + std::to_string(dest) + ", not 1)"),
        "dest " + std::to_string(dest));
  }
  // One sink by its number.
  for (const gint sink : {0, 2, 6, -2}) {
    auto block = Block();
    block.sink_id = sink;
    ExpectStatus(
        AudioRouteOf(block),
        absl::StatusCode::kUnimplemented,
        NotYet("sound for one sink alone (sink-id " + std::to_string(sink) + ", not -1)"),
        "sink-id " + std::to_string(sink));
  }
  // A camera that is neither of the two.
  for (const guint camera : {2u, 7u}) {
    ExpectStatus(
        AudioRouteOf(Block(camera)),
        absl::StatusCode::kInvalidArgument,
        "The audio's source-id names camera " + std::to_string(camera) + ": the cameras are 0 and 1",
        "camera " + std::to_string(camera));
  }
  // The first thing a block asks for that is not done is the one named: the source, then the destination,
  // then the sink, then the camera.
  auto block = Block(5);
  block.src = SRC_FILE;
  block.dest = DEST_MULTI_SINK;
  block.sink_id = 3;
  ExpectStatus(
      AudioRouteOf(block),
      absl::StatusCode::kUnimplemented,
      NotYet("sound from anything but a camera's own recorded track (src 1, not 2)"),
      "the source first");
  block.src = SRC_SOURCE_BIN;
  ExpectStatus(
      AudioRouteOf(block),
      absl::StatusCode::kUnimplemented,
      NotYet("sound for anything but the instance's sinks (dest 2, not 1)"),
      "then the destination");
  block.dest = DEST_SINK;
  ExpectStatus(
      AudioRouteOf(block),
      absl::StatusCode::kUnimplemented,
      NotYet("sound for one sink alone (sink-id 3, not -1)"),
      "then the sink");
  // Its devices, its file and its list of sinks are not read: nothing here plays or records.
  block = Block(1);
  std::strcpy(block.alsa_src_device, "hw:9,9");
  std::strcpy(block.alsa_dest_device, "plughw:3");
  std::strcpy(block.audio_location, "file:///nowhere/sound.mp4");
  block.multi_sink_ids[0] = 2;
  block.multi_sink_ids[1] = 6;
  const auto same = AudioRouteOf(block);
  Expect(same.ok() && same->camera == 1, "the devices, the file and the list of sinks are not read");
  // Nor is `enable`: the application builds only an enabled block, and asks for that one.
  block.enable = FALSE;
  Expect(AudioRouteOf(block).ok(), "whether the block is enabled is its builder's to read");
}

void TestBlockByBlock() {
  std::optional<AudioRoute> instance;
  Expect(
      AddAudioRoute(Block(1), &instance).ok() && instance && instance->camera == 1, "the first block gives the route");
  ExpectStatus(
      AddAudioRoute(Block(0), &instance),
      absl::StatusCode::kUnimplemented,
      NotYet("more than one enabled audio block"),
      "a second block");
  Expect(instance && instance->camera == 1, "a second block leaves the route as it was");
  // The second is refused as a second whatever it asks for.
  auto file = Block();
  file.src = SRC_FILE;
  ExpectStatus(
      AddAudioRoute(file, &instance),
      absl::StatusCode::kUnimplemented,
      NotYet("more than one enabled audio block"),
      "a second block that would be refused by itself");
  // A block that is refused gives no route.
  std::optional<AudioRoute> none;
  ExpectStatus(
      AddAudioRoute(file, &none),
      absl::StatusCode::kUnimplemented,
      NotYet("sound from anything but a camera's own recorded track (src 1, not 2)"),
      "a first block that is refused");
  Expect(!none, "a refused block leaves an instance without a route");
  Expect(AddAudioRoute(Block(0), &none).ok() && none && none->camera == 0, "the next block is then the first");
  ExpectStatus(
      AddAudioRoute(Block(), nullptr),
      absl::StatusCode::kInvalidArgument,
      "The audio's route was asked for without a place to keep it",
      "no place");
}

void TestTheBlocks() {
  // The application's blocks: MAX_SOURCE_BINS of them, one enabled by the structural file.
  std::vector<NvDsHmAudioConfig> blocks(8);
  auto route = AudioRouteOfBlocks(blocks.data(), blocks.size());
  Expect(route.ok() && !*route, "no enabled block: no sound");
  blocks[0] = Block(1);
  route = AudioRouteOfBlocks(blocks.data(), blocks.size());
  Expect(route.ok() && *route && (*route)->camera == 1, "one enabled block: its route");
  // A block that is not enabled is not looked at, whatever it asks for.
  blocks[3] = Block();
  blocks[3].enable = FALSE;
  blocks[3].src = SRC_FILE;
  route = AudioRouteOfBlocks(blocks.data(), blocks.size());
  Expect(route.ok() && *route && (*route)->camera == 1, "a block that is not enabled is passed over");
  blocks[5] = Block(0);
  ExpectStatus(
      AudioRouteOfBlocks(blocks.data(), blocks.size()),
      absl::StatusCode::kUnimplemented,
      NotYet("more than one enabled audio block"),
      "two enabled blocks");
  // Only the blocks counted are read.
  route = AudioRouteOfBlocks(blocks.data(), 5);
  Expect(route.ok() && *route && (*route)->camera == 1, "the count bounds the blocks");
  blocks[0].dest = DEST_INDEPENDENT;
  ExpectStatus(
      AudioRouteOfBlocks(blocks.data(), 5),
      absl::StatusCode::kUnimplemented,
      NotYet("sound for anything but the instance's sinks (dest 0, not 1)"),
      "an enabled block that is refused");
  route = AudioRouteOfBlocks(nullptr, 8);
  Expect(route.ok() && !*route, "no blocks: no sound");
  route = AudioRouteOfBlocks(blocks.data(), 0);
  Expect(route.ok() && !*route, "none counted: no sound");
}

void ExpectOffset(double frames, int rate_n, int rate_d, GstClockTime expected) {
  const auto offset = AudioSourceOffset(frames, rate_n, rate_d);
  Expect(
      offset.ok() && *offset == expected,
      std::to_string(frames) + " frames at " + std::to_string(rate_n) + "/" + std::to_string(rate_d) + ": " +
          (offset.ok() ? std::to_string(*offset) : offset.status().ToString()) + ", expected " +
          std::to_string(expected));
}

void TestTheOffset() {
  ExpectOffset(0, 60000, 1001, 0);
  // One frame at 59.94 is 16,683,333.3 ns; at 29.97 twice that, 33,366,666.7 ns, which rounds up.
  ExpectOffset(1, 60000, 1001, 16683333);
  ExpectOffset(1, 30000, 1001, 33366667);
  ExpectOffset(2, 60000, 1001, 33366667);
  ExpectOffset(3.25, 30000, 1001, 108441667);
  ExpectOffset(0.5, 60, 1, 8333333);
  ExpectOffset(7.5, 50, 1, 150000000);
  ExpectOffset(120.75, 25, 1, 4830000000);
  // Half a nanosecond is a nanosecond; less is none.
  ExpectOffset(0.5, 1000000000, 1, 1);
  ExpectOffset(0.25, 1000000000, 1, 0);
  ExpectOffset(1.5, 1000000000, 1, 2);
  // The AMD launcher's own expression, for offsets a game can save: six decimals of a frame.
  for (const auto& [rate_n, rate_d] : std::initializer_list<std::pair<int, int>>{
           {60000, 1001}, {30000, 1001}, {60, 1}, {30, 1}, {50, 1}, {25, 1}, {120000, 1001}}) {
    bool same = true;
    for (int millionths = 0; millionths <= 4000000 && same; millionths += 1237) {
      const double frames = millionths / 1e6;
      const long double offset = frames * static_cast<long double>(rate_d) * GST_SECOND / rate_n;
      const auto answered = AudioSourceOffset(frames, rate_n, rate_d);
      same = answered.ok() && *answered == static_cast<GstClockTime>(std::llround(offset));
    }
    Expect(same, "the launcher's expression at " + std::to_string(rate_n) + "/" + std::to_string(rate_d));
  }
  const std::string beyond = "Audio camera start exceeds the supported clock";
  for (const double frames :
       {-0.000001,
        -1.0,
        std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
        1e30})
    ExpectStatus(
        AudioSourceOffset(frames, 60000, 1001),
        absl::StatusCode::kInvalidArgument,
        beyond,
        std::to_string(frames) + " frames");
  // Half the clock is the bound, not within it: 2^62 nanoseconds are that many frames at a frame a nanosecond.
  ExpectStatus(
      AudioSourceOffset(4611686018427387904.0, 1000000000, 1),
      absl::StatusCode::kInvalidArgument,
      beyond,
      "half the clock");
  Expect(AudioSourceOffset(4611686018427386880.0, 1000000000, 1).ok(), "just under half the clock");
  for (const auto& [rate_n, rate_d] :
       std::initializer_list<std::pair<int, int>>{{0, 1001}, {60000, 0}, {-30, 1}, {30, -1}})
    ExpectStatus(
        AudioSourceOffset(1, rate_n, rate_d),
        absl::StatusCode::kInvalidArgument,
        "The audio camera's rate is none: " + std::to_string(rate_n) + "/" + std::to_string(rate_d),
        "a rate of " + std::to_string(rate_n) + "/" + std::to_string(rate_d));
}

const char kDocument[] =
    "runtime:\n"
    "  amd:\n"
    "    operation_timeout_ms: 30000\n"
    "    audio:\n"
    "      maximum_packet_bytes: 1048576\n"
    "      maximum_frame_samples: 4096\n"
    "      queue_samples: 8192\n"
    "      bitrate: 192000\n";

// The document above with one key of `runtime.amd` set to `value`, or taken out where `value` is null.
YAML::Node With(const std::string& key, const char* value) {
  YAML::Node document = YAML::Load(kDocument);
  YAML::Node map = document["runtime"]["amd"];
  std::string leaf = key;
  if (const auto dot = key.find('.'); dot != std::string::npos) {
    map.reset(map[key.substr(0, dot)]);
    leaf = key.substr(dot + 1);
  }
  if (value)
    map[leaf] = YAML::Load(value);
  else
    map.remove(leaf);
  return document;
}

void TestTheBounds(const char* baseline) {
  const auto bounds = ReadAudioBounds(YAML::Load(kDocument));
  Expect(
      bounds.ok() && bounds->operation_timeout_ns == 30000000000 && bounds->maximum_packet_bytes == 1048576 &&
          bounds->maximum_frame_samples == 4096 && bounds->queue_samples == 8192 && bounds->bitrate == 192000,
      "the document's bounds: " + bounds.status().ToString());
  // The shipped baseline resolves, to those numbers.
  const auto shipped = ReadAudioBounds(YAML::LoadFile(baseline));
  Expect(
      shipped.ok() && shipped->operation_timeout_ns == 30000000000 && shipped->maximum_packet_bytes == 1048576 &&
          shipped->maximum_frame_samples == 4096 && shipped->queue_samples == 8192 && shipped->bitrate == 192000,
      "the baseline's bounds: " + shipped.status().ToString());
  const std::string invalid = "Invalid Program audio configuration: ";
  const int64_t samples = INT_MAX / (2 * sizeof(float));
  const struct {
    const char* key;
    int64_t maximum;
  } keys[] = {
      {"operation_timeout_ms", INT64_MAX / 1000000},
      {"audio.maximum_packet_bytes", INT_MAX},
      {"audio.maximum_frame_samples", samples},
      {"audio.queue_samples", samples},
      {"audio.bitrate", INT_MAX},
  };
  for (const auto& entry : keys) {
    const std::string path = std::string("runtime.amd.") + entry.key;
    for (const char* absent : {static_cast<const char*>(nullptr), "~", "[1]", "{a: 1}"})
      ExpectStatus(
          ReadAudioBounds(With(entry.key, absent)),
          absl::StatusCode::kInvalidArgument,
          invalid + "Missing audio bound: " + path,
          path + (absent ? std::string(" as ") + absent : std::string(" taken out")));
    const std::string over = std::to_string(entry.maximum + 1);
    for (const char* outside : {"0", "-1", "many", "1.5", over.c_str()})
      ExpectStatus(
          ReadAudioBounds(With(entry.key, outside)),
          absl::StatusCode::kInvalidArgument,
          invalid + "Audio bound is outside its supported range: " + path,
          path + " as " + outside);
  }
  // The highest each takes is taken; a queue then has to hold the largest frame.
  Expect(
      ReadAudioBounds(With("operation_timeout_ms", "9223372036854")).value_or(AudioBounds{}).operation_timeout_ns ==
          9223372036854000000,
      "the longest deadline");
  Expect(
      ReadAudioBounds(With("audio.maximum_packet_bytes", "2147483647")).value_or(AudioBounds{}).maximum_packet_bytes ==
          2147483647u,
      "the largest packet");
  Expect(
      ReadAudioBounds(With("audio.bitrate", "2147483647")).value_or(AudioBounds{}).bitrate == 2147483647,
      "the highest bitrate");
  Expect(
      ReadAudioBounds(With("audio.queue_samples", "268435455")).value_or(AudioBounds{}).queue_samples == 268435455u,
      "the longest queue");
  // A queue shorter than one frame cannot hold what the reader hands it.
  ExpectStatus(
      ReadAudioBounds(With("audio.queue_samples", "4095")),
      absl::StatusCode::kInvalidArgument,
      "Program audio queue must hold a complete bounded PCM frame",
      "a queue shorter than a frame");
  Expect(ReadAudioBounds(With("audio.queue_samples", "4096")).ok(), "a queue of exactly one frame");
  // A document without the block, and one that is no map.
  for (const char* document : {"{}", "runtime: 5", "runtime: {amd: 5}", "5", "[1, 2]"})
    ExpectStatus(
        ReadAudioBounds(YAML::Load(document)),
        absl::StatusCode::kInvalidArgument,
        invalid + "Missing audio bound: runtime.amd.operation_timeout_ms",
        std::string("the document ") + document);
  // The document is read, not written: what is not there is not made.
  const YAML::Node bare = YAML::Load("runtime: {amd: {operation_timeout_ms: 30000}}");
  (void)ReadAudioBounds(bare);
  Expect(!bare["runtime"]["amd"]["audio"].IsDefined(), "reading the bounds adds nothing to the document");
  const YAML::Node empty = YAML::Load("{}");
  (void)ReadAudioBounds(empty);
  Expect(empty.size() == 0, "reading the bounds of an empty document leaves it empty");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: " << argv[0] << " BASELINE.yaml" << std::endl;
    return 2;
  }
  TestTheRoute();
  TestBlockByBlock();
  TestTheBlocks();
  TestTheOffset();
  TestTheBounds(argv[1]);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
