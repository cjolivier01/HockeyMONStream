#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftLooks.h"

// Which looks of a run are worth a read. Reading a number costs a picture's band through a text recogniser;
// most looks show a body whose number cannot be read: small, sideways, covered, moving fast. The gate scores
// every look from ten numbers that telemetry knows before any picture is decoded, and the scan reads the
// share of the looks with the best scores. The score is a fitted model, one file beside the code
// (models/gate-v1.json), embedded when the library is built. docs/shift-detection.md, "Which looks are read".
namespace hm::shifts {

inline constexpr size_t kGateInputs = 10;
// The ten numbers, in the order GateInputs writes them. A model's `inputs` have to be these.
const std::array<const char*, kGateInputs>& GateInputNames();

struct GateModel {
  std::string id;
  std::array<double, kGateInputs> mean{}, scale{}, coefficient{};
  double intercept = 0;
};

// The ids of the models this build holds, and one of them. NotFound names an id it does not hold.
std::vector<std::string> GateModelIds();
absl::StatusOr<GateModel> LoadGateModel(std::string_view id);
// A model from the text of its file. InvalidArgument says which member is not what it has to be.
absl::StatusOr<GateModel> ParseGateModel(std::string_view json);

// What telemetry knows of one look. The single-precision members are what the evidence keeps of them.
struct GateLook {
  CanvasBox box; // on the canvas
  float velocity_x = 0, velocity_y = 0; // canvas pixels a second; NaN without a velocity
  float speed_heights = 0; // body heights a second; NaN without a velocity
  float source_height = 0; // the box's height in the picture; 0 for a look without a place in it
  float score = 0; // the detector's
  float in_torso = 0; // the share of the torso band inside the picture
};

// The ten numbers of each look of one instant, `count` rows of kGateInputs: the logarithm of the height in
// the picture and its square; the speed in body heights a second, capped at 6, and its square; the feet's
// speed down the picture in body heights a second, between -3 and 3, and its positive part; the centre's
// speed across it, capped at 6; the largest share of the box that another box of the instant covers; the
// detector's score; the torso band's share inside the picture. A look without a velocity has the speeds 0.
void GateInputs(const GateLook* looks, size_t count, double* inputs);

// A look's score: the model's log-odds that a read of it counts.
double GateScore(const GateModel& model, const double* inputs);

// The score below which a look is not read, when `share` of the looks are: numpy's quantile at 1 - share of
// the scores, so that a scan reads the looks a ranking of the whole game by score would. Looks whose score
// is the threshold or above are read. `share` is above 0 and at most 1; no scores give no threshold (NaN).
double GateThreshold(std::vector<double> scores, double share);

} // namespace hm::shifts
