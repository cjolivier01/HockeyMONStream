#pragma once

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
// The initial CLI owns the saved-calibration video Program graph. Reject known
// requests for unconnected stages rather than returning a misleading successful
// render/export. Remove each restriction when that feature acquires an owner.
// A runner that records telemetry takes its directory from the play tracker's
// private properties, where the NVIDIA application reads it, and refuses the
// typed `plugin-private-config` that application lets replace them. A runner
// whose play tracker can frame by the reviewed rink map admits
// `rink-camera-enable`; `ResolveProgramRinkFraming` then resolves it.
// The three diagnostic drawing switches are resolved by
// `ResolveProgramDiagnosticDrawing` for every runner, and a setting that
// resolver refuses is refused here. A runner whose cropper and play tracker
// are the shared elements admits a switch that is on. It builds the cropper's
// private settings itself, so it refuses the typed `plugin-private-config`
// the NVIDIA application lets replace them. A runner without those elements
// refuses a switch that is on. A runner whose detector can pass frames by
// admits `pipeline.primary-gie.interval`, the number of frames it passes by
// after each one it reads. A runner whose detector reads every frame refuses
// an interval other than zero.
// A runner whose stitcher is the shared element admits a stitched output
// rotated after stitching: that element turns the panorama and names the
// rotation in each frame's output generation, which the saved rink mask and
// scoreboard corners are checked against. `ResolveCalibrationRotation` reads
// the angle it is given, and refuses one named under the stitcher's own
// `properties` or `private-properties` map where it is another angle: the AMD
// runners read other settings from those maps and not the rotation, so it
// would be dropped. Under `private-properties` the element takes four
// spellings as the rotation. Under `properties` it has one typed property,
// and the two `stitch-rotate-degrees` spellings there fail an NVIDIA launch.
// All eight are refused. That refusal is the resolver's, so it reaches every
// launch that resolves a rotation, calibration-only ones included. A runner
// with its own stitch stage refuses any rotation.
absl::Status ValidateAmdProgramAdmission(
    const config::ProgramConfiguration& config,
    bool shared_play_tracker = false,
    bool frames_by_rink_map = false,
    bool draws_diagnostics = false,
    bool detects_at_intervals = false,
    bool rotates_output = false);
} // namespace hm::program
