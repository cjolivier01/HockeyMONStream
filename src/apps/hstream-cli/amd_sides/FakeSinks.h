#pragma once

#include "absl/status/status.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"

// The sinks of one instance of the one application on AMD, as far as AMD's side makes them: one sink
// that discards (`FAKE`).
// docs/gpu-backend-one-application-plan.md, unit 24.
namespace hm::application::amd {

// Fills `bin` for the sink the configuration enables for source `index`, as create_sink_bin is asked to.
// The bin is laid out and named as NVIDIA's is for such a sink: `sink_bin` with its queue `sink_bin_queue`
// behind the pad `sink` and its tee `sink_bin_tee`, and one branch, `sink_sub_bin<N>` of a queue
// `render_queue<N>` and a `fakesink` `sink_sub_bin_sink<N>`, kept in `bin->sub_bins[N]`; N is the sink's
// place in the configuration. The sink has NVIDIA's settings for a sink that discards: no last sample,
// the configuration's `sync` and `qos`, no lateness bound, and a state change that does not wait for a
// picture. As NVIDIA's builder does, it writes the sink's type and `sync` into its render settings.
//
// At the sink's pad every picture is said and counted in the run's record, and the stream's end is noted
// there (RunRecord.h).
//
// Refused by name, with nothing made and `bin` as it was: a source with no enabled sink, with more than
// one, and with a sink of another type. A sink behind the demux (`link-to-demux`) is not this bin's.
absl::Status MakeFakeSinks(guint count, NvDsSinkSubBinConfig* configs, NvDsSinkBin* bin, guint index);

} // namespace hm::application::amd
