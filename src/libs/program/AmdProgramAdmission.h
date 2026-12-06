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
absl::Status ValidateAmdProgramAdmission(
    const config::ProgramConfiguration& config,
    bool records_telemetry = false,
    bool frames_by_rink_map = false);
} // namespace hm::program
