// The sound an AMD launch's Program preview plays (MonitorSound.h): the device a block names, the mute at
// the start, the paced bounds of the document with the shipped baseline's, what the document's reader
// refuses, and which instance's sinks an audio record's address means. Nothing is played: no device.
// docs/gpu-backend-one-application-plan.md, unit 28.
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "hstream/src/libs/common/PacedPlaybackConfig.h"
#include "src/apps/hstream-cli/amd_sides/MonitorSound.h"

namespace {
using hm::application::amd::InstanceOfAudioRecord;
using hm::application::amd::MonitorSound;
using hm::application::amd::PreviewEnvironment;
using hm::application::amd::ReadMonitorSound;
using hm::application::amd::SinksOfAudioRecord;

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

// The structural file's block as the application parses it, with this device.
NvDsHmAudioConfig Block(const char* device = "") {
  NvDsHmAudioConfig block{};
  block.enable = TRUE;
  block.src = 2;
  block.dest = 1;
  block.sink_id = -1;
  std::strncpy(block.alsa_dest_device, device, sizeof(block.alsa_dest_device) - 1);
  std::strcpy(block.alsa_src_device, "hw:0,0");
  return block;
}

YAML::Node baseline;
YAML::Node With(const char* bound, const char* value) {
  YAML::Node document = YAML::Clone(baseline);
  if (value)
    document["runtime"]["local_playback"][bound] = YAML::Load(value);
  else
    document["runtime"]["local_playback"].remove(bound);
  return document;
}

void TestTheSound() {
  PreviewEnvironment heard, muted;
  muted.muted = true;
  // The shipped baseline's bounds, the block's device, and the environment's word for the mute.
  const auto shipped = ReadMonitorSound(Block("hstream_null"), baseline, heard);
  Expect(shipped.ok(), "the baseline's sound: " + shipped.status().ToString());
  if (shipped.ok()) {
    Expect(shipped->device == "hstream_null", "the device the block names");
    Expect(!shipped->muted, "heard at the start");
    const auto& paced = shipped->paced;
    Expect(
        paced.device_buffer_us == 16683 && paced.device_period_us == 4170 && paced.processing_deadline_ns == 0 &&
            paced.history_frames == 256 && paced.mapping_timeout_ns == 30 * GST_SECOND &&
            paced.audio_queue_buffers == 1 && paced.audio_queue_bytes == 16384 && paced.preview_frames == 2 &&
            paced.pause_timeout_ns == 3 * GST_SECOND,
        "the baseline's bounds of paced playback");
  }
  const auto silent = ReadMonitorSound(Block("hw:1,0"), baseline, muted);
  Expect(silent.ok() && silent->muted && silent->device == "hw:1,0", "muted at the start, on another device");
  const auto unnamed = ReadMonitorSound(Block(), baseline, heard);
  Expect(unnamed.ok() && unnamed->device.empty(), "a block that names no device: the default one");
  // The other device of the block is not the monitor's.
  NvDsHmAudioConfig recording = Block();
  std::strcpy(recording.alsa_src_device, "hw:9,9");
  const auto played = ReadMonitorSound(recording, baseline, heard);
  Expect(played.ok() && played->device.empty(), "the block's recording device is not the one that plays");
  // A name that fills its array to the last byte is read to that byte and no further.
  auto full = std::make_unique<NvDsHmAudioConfig>(Block());
  std::memset(full->alsa_dest_device, 'd', sizeof(full->alsa_dest_device));
  const auto whole = ReadMonitorSound(*full, baseline, heard);
  Expect(
      whole.ok() && whole->device.size() == sizeof(full->alsa_dest_device) &&
          whole->device == std::string(sizeof(full->alsa_dest_device), 'd'),
      "a name without its end is read within its array");
  // Nothing else of the environment changes the sound.
  PreviewEnvironment other = heard;
  other.offscreen = true;
  other.rink_map = true;
  const auto same = ReadMonitorSound(Block("hstream_null"), baseline, other);
  Expect(same.ok() && !same->muted && same->device == "hstream_null", "the mute is the environment's one word here");

  // Another document's bounds.
  const auto longer = ReadMonitorSound(Block(), With("mapping_timeout_ms", "1500"), heard);
  Expect(longer.ok() && longer->paced.mapping_timeout_ns == 1500 * GST_MSECOND, "another mapping timeout");
  const auto frames = ReadMonitorSound(Block(), With("preview_frames", "5"), heard);
  Expect(frames.ok() && frames->paced.preview_frames == 5, "another count of preview frames");

  // What the document's reader refuses, in its words.
  ExpectStatus(
      ReadMonitorSound(Block(), With("audio_period_us", "[4170]"), heard),
      absl::StatusCode::kInvalidArgument,
      "Missing local playback bound: audio_period_us",
      "a period that is no number");
  const YAML::Node periodless = With("audio_period_us", nullptr);
  const auto without_period = ReadMonitorSound(Block(), periodless, heard);
  Expect(
      !without_period.ok() && without_period.status() == hm::gst::ReadPacedPlaybackSettings(periodless).status(),
      "a document without the device's period: " + without_period.status().ToString());
  ExpectStatus(
      ReadMonitorSound(Block(), With("preview_frames", "1"), heard),
      absl::StatusCode::kInvalidArgument,
      "Invalid local playback bound: preview_frames",
      "one preview frame");
  ExpectStatus(
      ReadMonitorSound(Block(), With("audio_period_us", "20000"), heard),
      absl::StatusCode::kInvalidArgument,
      "Local audio period exceeds its device buffer",
      "a period longer than its buffer");
  ExpectStatus(
      ReadMonitorSound(Block(), YAML::Load("runtime: {local_playback: 5}"), heard),
      absl::StatusCode::kInvalidArgument,
      "runtime.local_playback must declare paced presentation bounds",
      "bounds that are no map");
  YAML::Node no_bounds = YAML::Clone(baseline);
  no_bounds["runtime"].remove("local_playback");
  const auto unbounded = ReadMonitorSound(Block(), no_bounds, heard);
  Expect(
      !unbounded.ok() && unbounded.status() == hm::gst::ReadPacedPlaybackSettings(no_bounds).status(),
      "a document without the bounds: " + unbounded.status().ToString());
  for (const char* document : {"{}", "5", "runtime: 5", "runtime: {local_playback: [1]}"}) {
    const YAML::Node other_document = YAML::Load(document);
    const auto refused = ReadMonitorSound(Block(), other_document, heard);
    const auto reader = hm::gst::ReadPacedPlaybackSettings(other_document);
    Expect(
        !refused.ok() && !reader.ok() && refused.status() == reader.status(),
        std::string("the reader's own refusal of the document ") + document + ": " + refused.status().ToString());
  }
}

void TestTheInstance() {
  // A pipeline's record is large: it holds an instance for every source there could be.
  auto pipeline = std::make_unique<NvDsPipeline>();
  auto other = std::make_unique<NvDsPipeline>();
  for (const guint instance : std::vector<guint>{0, 1, 2, 7, MAX_SOURCE_BINS - 1}) {
    const NvDsHmAudioBin* audio = &pipeline->instance_bins[instance].hmaudio_bin;
    const auto found = InstanceOfAudioRecord(*pipeline, audio);
    Expect(found && *found == instance, "the audio record of instance " + std::to_string(instance));
    Expect(
        SinksOfAudioRecord(*pipeline, audio) == &pipeline->instance_bins[instance].sink_bin, "and its sinks' record");
    // The same record is no instance's of another pipeline.
    Expect(!InstanceOfAudioRecord(*other, audio), "an audio record of another pipeline");
    Expect(SinksOfAudioRecord(*other, audio) == nullptr, "has no sinks there");
  }
  // Records that are no instance's audio record.
  Expect(!InstanceOfAudioRecord(*pipeline, nullptr), "no record");
  Expect(SinksOfAudioRecord(*pipeline, nullptr) == nullptr, "no record has no sinks");
  Expect(!InstanceOfAudioRecord(*pipeline, &pipeline->common_elements.hmaudio_bin), "the common elements' record");
  Expect(
      !InstanceOfAudioRecord(*pipeline, &pipeline->demux_instance_bins[0].hmaudio_bin),
      "an instance's record behind the demux");
  NvDsHmAudioBin loose{};
  Expect(!InstanceOfAudioRecord(*pipeline, &loose), "a record of nobody's");
  // An address inside an instance that is not its audio record.
  Expect(
      !InstanceOfAudioRecord(*pipeline, reinterpret_cast<const NvDsHmAudioBin*>(&pipeline->instance_bins[0].sink_bin)),
      "an instance's other record");
  Expect(
      SinksOfAudioRecord(*pipeline, &pipeline->common_elements.hmaudio_bin) == nullptr,
      "the common elements' record has no sinks");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: " << argv[0] << " BASELINE.yaml" << std::endl;
    return 2;
  }
  baseline = YAML::LoadFile(argv[1]);
  TestTheSound();
  TestTheInstance();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
