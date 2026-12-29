#pragma once

#include <gst/gst.h>

#include <cstddef>
#include <cstdint>
#include <optional>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "yaml-cpp/yaml.h"

// The sound of an AMD launch's archives. On NVIDIA the audio builder puts branches into the graph, from the
// source's audio pads to each sink's muxer. On AMD nothing goes into the graph: each output reads the
// recorded track of one camera itself, beside its pictures, and the builder only says which camera's. That
// is the route. The configurator has chosen the camera by then (the one with the smaller cut offset, the
// left on a tie) and written it into the block as `source-id`.
//
// What an AMD output can carry is one track, the recorded one of one of the two cameras, to every sink of
// the instance. A block that asks for anything else is refused by name: these are the AMD launcher's two
// refusals of a launch's audio.
// docs/gpu-backend-one-application-plan.md, unit 26.
namespace hm::application::amd {

// Which camera's recorded track an instance's outputs read: 0 is the left, 1 the right.
struct AudioRoute {
  unsigned camera = 0;
};

// The route one enabled block of the configuration asks for. Refused in the name of create_hmaudio_bin: a
// source that is not a camera's own track (`src` other than 2: the default device or a file), a
// destination that is not the instance's sinks (`dest` other than 1: sound alone, or a list of sinks), and
// one sink by its number (`sink-id` other than -1). A camera that is neither of the two is an invalid
// argument. The block's devices and its file are not read: nothing here plays or records.
absl::StatusOr<AudioRoute> AudioRouteOf(const NvDsHmAudioConfig& block);

// What an instance is told as the application builds each of its enabled blocks, in turn: the first block
// gives the instance its route, and a second is refused in the name of create_hmaudio_bin, with the
// instance's route as it was. A block that is refused leaves it as it was too.
absl::Status AddAudioRoute(const NvDsHmAudioConfig& block, std::optional<AudioRoute>* instance);

// The route of a configuration's `count` blocks, as the application would build them: nothing where none
// is enabled.
absl::StatusOr<std::optional<AudioRoute>> AudioRouteOfBlocks(const NvDsHmAudioConfig* blocks, size_t count);

// Where the selected camera's recorded track stands at the pair clock's zero, less the first pair's time:
// the camera's saved offset, `frames` of its own, at its own rate, to the nearest nanosecond. The AMD
// launcher's arithmetic. An offset that is negative, no number, or past the clock is an invalid argument,
// and so is a rate that is none.
absl::StatusOr<GstClockTime> AudioSourceOffset(double frames, int rate_n, int rate_d);

// How the track is read and encoded: the document's runtime.amd.audio, and the launch's operation deadline
// (runtime.amd.operation_timeout_ms) for the reader's.
struct AudioBounds {
  int64_t operation_timeout_ns = 0;
  size_t maximum_packet_bytes = 0, maximum_frame_samples = 0;
  // The PCM an output holds ahead of its encoder; at least one whole frame.
  size_t queue_samples = 0;
  // The encoded track's bits a second.
  int bitrate = 0;
};

// The bounds of the launch's resolved document. Each is a positive whole number inside what its reader
// takes; a missing or other one is an invalid argument that names its key, in the AMD launcher's words.
absl::StatusOr<AudioBounds> ReadAudioBounds(const YAML::Node& document);

} // namespace hm::application::amd
