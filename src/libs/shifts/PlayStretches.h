#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// Play stretches (puck drop to whistle) and periods of a run, from its tracked boxes alone: how fast the
// tracked people move, how many stand still, how many there are. docs/shift-detection.md says what the
// estimate rests on, how good it was measured to be and what it gets wrong.
//
// The library is pure: plain arrays in, plain arrays out, no file, no database, no thread. It is a port of a
// detector that was written and measured in Python with numpy, and it keeps that program's arithmetic step
// for step (the order of every sum of the signals and the inputs, the rounding of the per-sample signals to
// single precision, the interpolation of quantiles and of gaps), so that the two can be compared stretch
// for stretch. The target is compiled with -ffp-contract=off for that: a product fused into the sum after
// it keeps digits the Python rounds away.
namespace hm::shifts {

// ---- The model: one JSON file under src/libs/shifts/models/, embedded when the library is built.

struct PlayModel {
  std::string id;
  // The grid the model was fitted on: one sample every `period_ns`. A sample that lies within
  // `exact_within_ns` of its place is on the grid.
  int64_t period_ns = 0, exact_within_ns = 0;
  // How many samples of a run lie between two of the grid in the runs the fit was made on: 6, which is
  // 59.94 frames a second.
  int64_t fitted_step = 0;
  // The fit. For each input its name, the mean and scale that standardise it, and its coefficient.
  std::vector<std::string> inputs;
  std::vector<double> mean, scale, coefficient;
  double intercept = 0;
  struct Decode {
    double switch_penalty = 0; // what a change between play and stoppage costs, in log-odds
    double minimum_stoppage_seconds = 0; // a shorter stoppage between two stretches of play is play
    double minimum_play_seconds = 0; // a shorter stretch of play is none
    double count_guard_ratio = 0; // a stretch needs this share of the usual number of tracked boxes
  } decode;
  // The still set-up before a puck drop: at least `seconds` in which the median speed, averaged over a
  // second, stays below `speed_below` body heights a second and the share of people standing still above
  // `still_share_above`.
  struct Setup {
    double speed_below = 0, still_share_above = 0, seconds = 0;
  } setup;
  // The period picker. A gap of the play of `minimum_gap_seconds` or more may be a break between two
  // periods. For each window, a range of the share of the run's play that lies before a gap, the longest
  // gap in it is taken; one that ends with a faceoff at centre ice (the tracked people's mean x in the last
  // `centre_seconds` within `centre_limit` canvas widths of its median in play) goes before one that does
  // not.
  struct Periods {
    double minimum_gap_seconds = 0, blip_seconds = 0, count_guard_ratio = 0;
    std::vector<std::array<double, 2>> windows;
    double centre_limit = 0, centre_seconds = 0;
  } periods;
};

// The number of inputs a fit has, and their names in the fit's order: what this library computes.
inline constexpr size_t kPlayInputs = 48;
const std::array<const char*, kPlayInputs>& PlayInputNames();

// The ids of the models this build holds.
std::vector<std::string> PlayModelIds();
// The model of that id. NotFound names an id this build does not hold.
absl::StatusOr<PlayModel> LoadPlayModel(std::string_view id);
// Reads a model's text, which is what LoadPlayModel does with the embedded file. InvalidArgument names the
// member that is missing or is not what it has to be, and a model whose inputs are not this library's.
absl::StatusOr<PlayModel> ParsePlayModel(std::string_view json);

// ---- The grid: which samples of a run the detector looks at.

struct PlayGrid {
  // Indices into the run's samples, ascending. The first sample is the first of them.
  std::vector<size_t> samples;
  // Whether every sample taken lies on the model's grid. It does in a run of 59.94 frames a second (every
  // sixth sample), of 29.97 (every third) and of any other rate of which a whole number of frames is one
  // period of the grid to within the model's `exact_within_ns`: 119.88 (every twelfth) is one. At a rate
  // whose frames do not fall on the grid the samples are the nearest ones and this is false. An exact grid
  // does not say that the detector was measured at the run's rate: `step` below does, and whoever scans a
  // run of another rate says so.
  bool exact = true;
  // How far the worst sample lies from its place.
  int64_t largest_offset_ns = 0;
  // How many of the run's samples lie from one grid sample to the next, where that is one number for the
  // whole run; 0 where it varies or the grid has one sample. A run whose grid is exact with the model's
  // `fitted_step` is of the frame rate the model was fitted on; any other run is one it was not measured
  // on, an exact grid of another step too.
  int64_t step = 0;
  // The run's own period: the median time between two of its samples, the lower one of the two middle
  // times where their number is even. 0 for a run of one sample.
  int64_t frame_period_ns = 0;
};
// One sample every `model.period_ns`, by time: after each sample taken, the sample nearest to one period
// later, the earlier one of two that are equally near. The last period of a run is taken only where a
// sample lies within half a frame of its place. `pts_ns` is the time of every sample of the run in order;
// InvalidArgument names the first one that does not lie after the one before it, and a model whose period
// is less than a millisecond.
absl::StatusOr<PlayGrid> SelectPlayGrid(const PlayModel& model, const std::vector<int64_t>& pts_ns);

// ---- The detector.

// A tracked box of one grid sample, in the pixels of the stitched canvas.
struct PlayBox {
  size_t sample = 0; // which grid sample: an index into PlayTracks::pts_ns
  uint64_t track_id = 0; // the tracker's id; compared for equality and nothing else
  double left = 0, top = 0, width = 0, height = 0;
};
struct PlayTracks {
  // The time of each grid sample on the run's clock, ascending. A sample without a box has its entry too.
  std::vector<int64_t> pts_ns;
  // The tracked boxes of those samples, ordered by sample and within a sample as telemetry orders them.
  std::vector<PlayBox> boxes;
  // The canvas's width in the boxes' pixels.
  double canvas_width = 0;
};

// [start, end) on the run's clock. Both are whole hundredths of a second, which is how the detector that
// was measured states them.
struct PlayStretch {
  int64_t start_ns = 0, end_ns = 0;
};
struct PlayPeriod {
  int number = 0; // from 1
  int64_t start_ns = 0, end_ns = 0;
};
struct PlayDetection {
  std::vector<PlayStretch> play; // ascending, apart from each other
  // From the first puck drop to the last whistle, cut at the breaks the picker found: three periods where
  // it found two breaks, two where it found one, one where it found none, and none without play. The
  // picker is written for a game of three periods: it never finds more, and in a game of another shape
  // the numbers are not the game's.
  std::vector<PlayPeriod> periods;
};

// InvalidArgument names what is wrong with the input: times that do not ascend, a box of a sample that is
// not there, boxes out of order, a number that is not finite, a canvas without width. FailedPrecondition
// says that the run cannot be estimated: no tracked box keeps its id for half a second, or nobody moves.
// A run without a sample has no play and no period.
absl::StatusOr<PlayDetection> DetectPlay(const PlayModel& model, const PlayTracks& tracks);

// ---- The detector's steps, in the order DetectPlay takes them. They are public for the tests that hold
// each of the model's numbers, and so that a step can be compared with the program this was ported from.

// What the detector knows of each grid sample. Speeds are in body heights a second: how far the bottom
// centre of a box moved in five grid samples under one id, over the mean of the two heights and the time.
// NaN where a sample has no value: no speed without a box that was there five samples earlier.
struct PlaySignals {
  std::vector<double> time_s; // the sample's time in seconds
  std::vector<double> count; // tracked boxes
  std::vector<double> speed25, speed50, speed90; // quartile, median and ninth decile of the speeds
  std::vector<double> still, fast; // the share of speeds below 0.35 and above 1.0
  std::vector<double> polarization; // the length of the mean velocity over the mean speed
  std::vector<double> x_mean; // the mean x of the boxes' bottom centres, in canvas widths

  size_t samples() const {
    return time_s.size();
  }
};
absl::StatusOr<PlaySignals> ComputePlaySignals(const PlayTracks& tracks);

// The fit's inputs, one row a sample, kPlayInputs numbers a row. The signals' gaps are filled along time
// first. InvalidArgument: signals of different lengths, and a model whose period is less than a millisecond.
absl::StatusOr<std::vector<double>> ComputePlayInputs(const PlayModel& model, const PlaySignals& signals);
// The log-odds of play, a sample: the standardised inputs times the coefficients plus the intercept, held
// to what a probability between 0.0001 and 0.9999 gives. Nothing for a model without a whole fit.
std::vector<double> PlayLogOdds(const PlayModel& model, const std::vector<double>& inputs);
// The best path through play and stoppage, then stoppages too short bridged, then play too short dropped.
std::vector<bool> DecodePlay(const PlayModel& model, const std::vector<double>& log_odds);
// Takes out each stretch whose median number of tracked boxes is below `ratio` times the median over all
// of `play`. `count` holds a number for each entry of `play`; with any other length `play` comes back as
// it is.
std::vector<bool> GuardPlay(const std::vector<double>& count, const std::vector<bool>& play, double ratio);
// The stretches of a play mask, and the periods the picker makes of them. `play` holds an entry a sample
// of `signals`; with any other length there is no play and no period.
PlayDetection PlayStretchesAndPeriods(
    const PlayModel& model,
    const PlaySignals& signals,
    const std::vector<bool>& play);
// Everything after ComputePlaySignals. FailedPrecondition as DetectPlay.
absl::StatusOr<PlayDetection> DetectPlayFromSignals(const PlayModel& model, const PlaySignals& signals);

} // namespace hm::shifts
