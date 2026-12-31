#pragma once

#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "src/apps/hstream-cli/amd_sides/WindowLine.h"

// The precision a launch stitches at, and what the AMD start-up does with it before the game is claimed.
//
// The application's configurator decides the precision of a launch's stitch
// (Configurator::configure_source_bit_depth): the mode from the stitcher's key and the controls' key by
// rank, and for `auto` the cameras' own depth, ten bits where every chapter's header says ten or more. A
// game of eight-bit cameras under the baseline's `auto`, a game saved with the ten-bit box off and a line
// that names the key itself are stitched at eight bits. The AMD launcher stitches at ten bits whatever
// the cameras and reads neither key.
//
// An eight-bit stitch plays by the one application: the panorama's line, Program's, the pass that makes a
// rink mask and a calibration from the alignment were each played on a device (the plan's unit 30k). Two
// things of it the start-up has to see before the game is claimed, on every line and not only where the
// line names the key:
//
//   The stitched archive. The archive is ten-bit HEVC of the stitcher's ten-bit panorama, and the sinks'
//   side refuses any other panorama when the first one arrives (ArchiveLaunch.h), which is behind the
//   claim. A launch that resolves to eight bits with that archive among its sinks is refused here, in the
//   sinks' side's words.
//
//   The frame a rink mask keeps. Where the game's mask is of a selected time it keeps the stitched frame
//   it was made from, in the format of the stitch that made it (KeptFrameFormat.h). The configurator makes
//   the mask again, in passes of their own, where that format is not the launch's precision
//   (Configurator::finalize_rink_mask_input_precision), and the pass replaces the kept frame and the mask's
//   files. A game the AMD launcher calibrated keeps a ten-bit frame whatever its cameras, so every launch of
//   the one application on a game of eight-bit cameras with such a mask is one. Here the launch is seen to
//   make its mask (SeenCalibration::masks), and goes the way of a launch that does: what unit 30a opens of
//   one is opened, and what it refuses is refused, by its own words.
//
// What this reads, and when. The mode reads no file. The kept frame's manifest is read on a line that makes
// a mask of a selected time, where the game names a kept frame and nothing shows yet that the launch makes
// its alignment or its mask. The saved chapters' headers are read under `auto`, and only where the stitched
// archive is on the line or a kept frame that reads stands to be compared: with the configurator's own
// reader, which remembers a header for the process, so the application's ask opens no chapter a second time.
//
// What it leaves as it was. A mode that does not read: the configurator ends such a launch before a mask is
// made, and the window's rule refuses the line that names it itself (WindowLine.h). A kept frame that does
// not read (its manifest changed, of another version or format, a payload of another length): it has no
// precision to see; the start-up holds a kept frame by its files (CalibrationLaunch.h), and the
// configurator's load finds such a frame once the game is claimed and makes the mask again. A launch whose
// own word gives the precision another mode than the launch has without it: the window's second rule holds
// that word to the kept frame and refuses the launch by name (WindowLine.h, LaunchMovesTheStitchPrecision).
// Under `auto`, cameras whose depth is not known here (a game that saves no cameras yet, a chapter whose
// header gives none) with the stitched archive: the configurator asks a decoder once the game is claimed,
// and the sinks' side refuses an eight-bit panorama there, as before.
//
// ONE SWITCH. The sources' side reads the stitcher's precision too, once the game is claimed: the stitcher's
// typed property as the stitcher's bin reads it (Sources.cpp, TenBitStitch: `high-bit-depth` or
// `high_bit_depth` among the stitcher's properties, the last one said, read as the plugin properties' parser
// reads a switch), and the stitcher itself takes the same two names among its private properties
// (stitcher.cpp). The two readings meet in one statement of the configurator, which writes the precision it
// decided over the stitcher's `high-bit-depth` as 1 or 0 (kStitchPrecisionStatements holds it to the
// source): the mode this file reads is the mode that statement's value comes from, and 1 and 0 are what the
// side reads as ten bits and eight. That holds while the configurator's key is the only name of the switch
// in the stitcher's section, so a launch whose settings name it any other way is refused here by name, on
// every line: no launch is opened whose start-up reads one precision and whose side would read another.
// (A launch's own options and overlay are the tables' to refuse, key by key, and are.)
//
// What is written here a second time is the configurator's, as in WindowLine.h, whose reader of a mode
// this uses: the two keys, the mode's words and the automatic decision.
// docs/gpu-backend-one-application-plan.md, unit 30k.
namespace hm::application::amd {

// The names of the stitcher's precision that the configurator does not decide by and the stitcher's bin, the
// sources' side or the stitcher reads all the same.
inline constexpr const char* kOtherNamesOfTheStitchPrecision[] = {
    "pipeline.hmstitcher.properties.high_bit_depth",
    "pipeline.hmstitcher.private-properties.high-bit-depth",
    "pipeline.hmstitcher.private-properties.high_bit_depth",
};

// The precision a launch stitches at.
struct LaunchPrecision {
  // The mode all the launch's layers resolve to.
  StitchPrecisionMode mode = StitchPrecisionMode::kAuto;
  // Ten bits or eight. Nothing where the mode is `auto` and the cameras' depth is not known here: the game
  // saves no cameras, or a saved chapter's header gives no depth; the configurator then finds the cameras
  // or asks a decoder, once the game is claimed.
  std::optional<bool> ten_bits;
  // Under `auto`: the saved chapters whose headers were read, the least depth among them, and why the
  // depth is not known where it is not.
  size_t chapters = 0;
  int least_depth = 0;
  std::string unknown;
  // The key the mode was taken from, and its value as it is written; empty where no layer names one.
  std::string key;
  std::string value;
};

// Reads it, from the launch as the configurator resolves it (ProgramLaunch::Restored) and, for `auto`, from
// the header of every chapter the game's settings save for its two cameras, with the configurator's own
// reader (hm::stitching::ReadCameraTrackFormat). A forced mode reads no file.
// An error where the chosen key's value names no mode, in the configurator's words.
absl::StatusOr<LaunchPrecision> PrecisionOfTheLaunch(const ProgramLaunch& launch);

// What the start-up does with the precision of a launch. `seen` is what unit 30a's reader saw of the
// launch's calibration; where the game's rink mask keeps a frame of another precision than the launch's and
// nothing shows yet that the launch calibrates, it is made a launch that makes its mask, in passes of their
// own, with why. A benchmark's line is asked the first refusal alone.
// Returns why the launch is not opened, as the words of a refusal:
//   - "a stitch precision under another name than the configurator's: ..." where a layer under the launch's
//     own names the switch by one of kOtherNamesOfTheStitchPrecision;
//   - "a stitched archive from a panorama that is not the stitcher's ten-bit one (...)", the sinks' side's
//     words, for an eight-bit stitch with the stitched archive among the line's sinks: the sentence the
//     window's rule says of a line that names eight bits itself;
//   - "making the rink mask again at another precision: ..." where the mode is `auto`, a kept frame stands
//     to be compared and a saved chapter's header gives no depth;
// and nothing otherwise, eight bits included.
std::optional<std::string> PrecisionNotPlayed(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    SeenCalibration* seen);

} // namespace hm::application::amd
