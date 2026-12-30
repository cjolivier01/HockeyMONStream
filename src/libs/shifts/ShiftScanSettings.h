#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/NumberReader.h"
#include "yaml-cpp/yaml.h"

// What a scan takes from the configuration: `shifts.scan` and `shifts.play` of the bundled baseline. Nothing
// here has a value of its own: a key that is missing or that is not what it has to be is refused by its
// name, and the scan does not run. docs/shift-detection.md says what each key does and why it has the
// value the baseline gives it.
namespace hm::shifts {

// A part of a tracked box that is read, under its name.
struct ScanBand {
  std::string name;
  BandFractions fractions;
};

// `shifts.scan`.
struct ScanSettings {
  // The kinds of archive a scan reads, the first that the run published and that is not refused: `routes`,
  // each of `program_4k`, `program` and `program_mobile` at most once.
  std::vector<std::string> routes;
  // A key picture is looked at where it lies this long after the last one that was:
  // `minimum_look_interval_ms`.
  int64_t minimum_look_interval_ns = 0;
  // An archive that gives fewer looks a second is scanned with a warning, or not at all:
  // `warn_below_looks_per_second`, `refuse_below_looks_per_second`.
  double warn_below_looks_per_second = 0, refuse_below_looks_per_second = 0;
  // The bands, in the baseline's order: `bands`, each a name and four fractions of the box, from x0 to x1 of
  // its width and from y0 to y1 of its height.
  std::vector<ScanBand> bands;
  // The gate's model and the share of the looks that is read: `gate.model`, `gate.share`.
  std::string gate_model;
  double gate_share = 0;
  // The bands of one run of the recogniser: `batch`.
  int batch = 0;
  // The share of the CPUs the process may use that a scan computes on, and the most threads it does so
  // with: `cpu_fraction`, `maximum_threads`.
  double cpu_fraction = 0;
  int maximum_threads = 0;
  // A read counts in the summary a scan prints where its confidence is at least this: `summary_confidence`.
  double summary_confidence = 0;
};
absl::StatusOr<ScanSettings> ResolveScanSettings(const YAML::Node& baseline);

// `shifts.play`.
struct PlaySettings {
  std::string model; // `model`: the play model's id
};
absl::StatusOr<PlaySettings> ResolvePlaySettings(const YAML::Node& baseline);

// The hash of what decides what an evidence file holds: the look interval, the bands, the gate and the play
// model. A work file is continued only under the same one. The routes, the two look rates, the batch, the
// threads and the summary's confidence are not in it: none of them changes a stored value beyond a
// confidence's last bits.
std::string ScanSettingsHash(const ScanSettings& scan, const PlaySettings& play);

// A number as an evidence file states it: the shortest text that reads back to it. And a band's four
// fractions: `x0 x1 y0 y1`.
std::string NumberText(double value);
std::string BandText(const BandFractions& fractions);

// How a scan's threads are split. The recogniser computes with `reader`; `decoders` threads decode key
// pictures and cut what is read from them.
struct ScanThreads {
  int budget = 0, reader = 0, decoders = 0;
};
// `cpus` is how many CPUs the process may run on. The budget is that many times `cpu_fraction`, rounded
// down, at least one and at most `maximum_threads`; under a managed runtime the fraction is not applied: the
// supervisor's allocation is the budget, up to the maximum. Decoding is a twelfth of a scan's work and waits
// on the file, so the decoders take one thread of the budget between them: two decoder threads from a
// budget of three on, one below; the recogniser computes with the rest, at least one.
ScanThreads SplitScanThreads(const ScanSettings& settings, int cpus, bool managed_runtime);

} // namespace hm::shifts
