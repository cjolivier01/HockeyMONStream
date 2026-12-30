#pragma once

#include <optional>
#include <set>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// The AMD launcher's own key for an archive's bitrate, `runtime.amd.output.bitrate_kbps`, in the one
// application.
//
// The launcher writes its Program archive and its 4K copy at that number where a layer above the baseline
// names the key and no bitrate of the archive's own outranks it; the rule is the launcher's resolver's
// (program/ProgramArchiveConfig.h, ResolveProgramArchives), by the rank of each key, and is written nowhere
// else: the start-up asks that resolver. It asks only where a layer names the key, for each of the two
// archives the line has, twice: with the key as the launch names it and with another number under the key.
// Where the resolver's bitrate follows the number, the key decides the archive's bitrate, and the first
// answer is the bitrate the launcher writes it at. The resolver makes nothing and takes no lock: it reads the
// configuration it is handed. It is asked without the cameras' bits a pixel, which the launcher hands it
// (AmdPipelineApp.cpp): where a layer names the key the resolver takes the archive's own bitrate or the
// key's and does not come to the cameras', whose branch stands behind the key's
// (program/ProgramArchiveConfig.cpp), so the answer is the launcher's. A row holds the two answers to each
// other.
//
// The ranks are the launch's as the AMD launcher resolves it, which only the start-up's reading has
// (ProgramLaunch.h). So the number is kept there for the launch, as the start-up keeps what a launch records
// (RecordingLaunch.h), and the sinks' side takes it when it makes the launch's archives: it writes the number
// into the sink as the application parsed it, in the place of the cameras' bits a pixel, before the archive's
// settings are made of the sink (ArchiveSettings.h).
//
// Those settings hold a bitrate at the encoder's highest, as NVIDIA's sink holds one. The launcher holds
// nothing: its output hands the number to its encoder and ends the launch where the encoder does not take it
// (program/VaProgramSink.cpp). A number the key decides is the launcher's, so above the encoder's highest
// it is refused here in the launcher's sentence, when the sinks are made, and no archive is written at
// another rate than the key names.
//
// What the resolver refuses of such a line is refused in its words, also where the one application could
// have written the archive without the key: an H.264 Program archive, for one, which the launcher writes for
// no launch. The mobile copy and the stitched archive are never asked about: the launcher reads the key for
// neither.
// docs/gpu-backend-one-application-plan.md, unit 31b.
namespace hm::application::amd {

inline constexpr char kLaunchersBitrateKey[] = "runtime.amd.output.bitrate_kbps";

// The bitrate, in kilobits a second, that the launcher's key decides for the Program archive and for the 4K
// copy: nothing for an archive whose bitrate the key does not decide.
struct LaunchersBitrates {
  std::optional<unsigned> program, copy;
};

// What the launcher's key decides for the archives of a resolved Program launch whose line has `sinks`, by
// the names its option takes. Nothing is asked, and nothing decided, where no layer above the baseline names
// the key; nothing is decided for an archive the line has not. An error where the launcher's resolver refuses
// the line, in its words, and where Program's output does not resolve. It throws what a setting throws that
// does not convert, as the readings around it do: the start-up's reading of a line catches that
// (ProgramArchivesNotWritten).
absl::StatusOr<LaunchersBitrates> AskLaunchersBitrates(const ProgramLaunch& launch, const std::set<std::string>& sinks);

// Why a resolved Program launch into archives is not opened for the launcher's key; nothing where it is.
// "a Program launch the AMD launcher refuses: ..." with the resolver's words. Where the launch is opened,
// what the key decides is kept for the sinks' side (LaunchersBitratesKept); a launch that is refused, and
// one for which nothing is decided, keeps nothing.
std::optional<std::string> LaunchersBitrateNotWritten(const ProgramLaunch& launch, const std::set<std::string>& sinks);

// What the start-up kept for the launch it opened: nothing until it has opened a Program launch into
// archives whose bitrate the key decides.
const LaunchersBitrates& LaunchersBitratesKept();
// For a test: the answer the start-up would keep.
void KeepLaunchersBitrates(const LaunchersBitrates& decided);

// The launcher's sentence for a bitrate that its output's encoder does not take (program/VaProgramSink.cpp,
// where an encoded output gives its encoder the bitrate).
inline constexpr char kBitrateTheEncoderRefuses[] =
    "Archive bitrate or key interval exceeds the selected encoder's limits";

// The sinks' side of it, asked when the archives of source `index` are made, before their settings are: each
// enabled sink of the source that is the Program archive or the 4K copy and whose bitrate the key decides is
// given that bitrate, in bits a second, held at what the sink's number holds, and loses the cameras' bits a
// pixel, which would stand before it. Returns how many sinks were written; nothing is written where nothing
// was kept. `encoders` are the launch's device's: where the encoder of such a sink's codec states a highest
// bitrate and the key's number is above it, no sink is written and the answer is the launcher's sentence
// (kBitrateTheEncoderRefuses), an invalid argument.
absl::StatusOr<unsigned> WriteLaunchersBitrates(
    guint count,
    NvDsSinkSubBinConfig* configs,
    guint index,
    const ArchiveEncoders& encoders);

} // namespace hm::application::amd
