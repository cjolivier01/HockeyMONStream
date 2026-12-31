#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of a launch's rotation of the stitched output before the application claims
// its game: the angle, what the application's configurator does with the game's saved output for it, and
// what the game's saved settings hold of a rotation that was authorized while the game played. Every
// function here reads and writes nothing.
//
// A game's rink mask, its stitched still and its scoreboard corners are of one stitched output, and that
// output's rotation is part of its name. The application's configurator, as on NVIDIA, drops them at a
// launch of another rotation, once the game is claimed and before the models are prepared and a bin is
// built (Configurator::invalidate_rotation_dependent_cache_if_needed), whether the launch then makes a mask
// or not. So what a launch turns is read here first, with the configurator's own rule and its own readers
// where the stitching library publishes them, and what an AMD side would refuse of such a launch can be
// asked before the game is written.
// docs/gpu-backend-one-application-plan.md, unit 30c.
namespace hm::application::amd::turned {

// The two settings `--stitch-rotate-degrees` writes, in both programs' option tables (PipelineApp.cpp;
// AmdPipelineOptions.cpp).
inline constexpr const char* kRotationOptionSettings[] = {
    "stitching.post_stitch_rotate_degrees",
    "pipeline.hmstitcher.post-stitch-rotate-degrees",
};

// The value of `--stitch-rotate-degrees` as both option tables read it.
struct RotationOption {
  // The number both read from the text.
  double read = 0;
  // The text both write into the option's two settings: the number with six decimals (std::to_string).
  std::string setting;
  // The angle those settings hold, which is the launch's: the number at six decimals.
  double degrees = 0;
};

// Reads the option's value where it is a plain decimal: an optional minus sign, digits, and optionally a
// point with digits behind it, of at most 32 characters. Nothing for any other text.
//
// Both tables read the number with the C library's strtod and take what it takes: a sign, a blank before
// it, an exponent, a hexadecimal number. Both then print it with six decimals into the two settings, so
// the launch's angle is the number at six decimals: 2.4999999 is 2.5 there. A line is held to the plain
// form, as the progress screen's numbers and a window's are held to decimal digits: what the two tables
// make of every other spelling is not asked.
std::optional<RotationOption> ReadRotationOption(std::string_view text);

// The angle a launch gives its stitched output.
struct Angle {
  // As the launch's settings resolve it: the AMD launcher's resolver (hm::program::ResolveCalibrationRotation),
  // which reads the spellings the configurator's own mapping reads.
  double configured = 0;
  // The angle the application's stitcher is given for it: the float at six significant digits
  // (hm::gst::HmStitcherRotationGiven, the conversion the shared bin's builder writes with).
  double given = 0;
  // Whether six digits hold the configured angle: the stitcher then turns by the angle the launch names.
  bool Named() const {
    return given == configured;
  }
};

// The launch's angle. An error where the launcher's resolver refuses the launch's settings (a value that
// is no number, a rotation among the stitcher's own maps that is another angle), in its words.
absl::StatusOr<Angle> AngleOf(const ProgramLaunch& launch);

// What the application's own reader of the rotation ends a launch with where an option of the line gives
// one of the rotation's two keys (kRotationOptionSettings) a text that is no number, `null` and `~` among
// them; nothing where the line's options name neither key, or the key the application reads holds a number.
// The launcher's resolver, which AngleOf asks, takes those two words for a rotation that is cleared: no
// rotation at the canonical key, and at the stitcher's own key the canonical one's.
// The application keeps an option's value as the text it is (Configurator::apply_config_options), and its
// reader of the rotation takes a text that is no number for an error: its mapping where an option names the
// canonical key alone (Configurator::map_common_config_keys), and behind it the reader of the stitcher's own
// key (configurator_internal::effective_stitch_output_rotation), which a line's option at that key leaves
// the only one read. The launch ends behind its claim. "Invalid KEY: ..." with the conversion's own words,
// as that reader says it, for the key the application converts: the stitcher's where an option names it,
// else the canonical one.
std::optional<std::string> RotationOptionIsNoNumber(const ProgramLaunch& launch);

// Why a launch is not opened for an angle that six digits do not hold, as the words of a refusal; nothing
// where they hold it. The application's stitcher is given the six digits and names the output it makes by
// them, where the launch's settings name the output of the angle itself: what an NVIDIA launch makes of
// such an angle is in program/ProgramOutputRotation.h (ValidateMaskRotation), which refuses a mask for one.
// "turning the stitched output by an angle of more than six digits: ..." with the launch's angle and the
// one the stitcher would be given.
std::optional<std::string> AngleNotNamed(const Angle& angle);

// What the configurator does with the game's saved output at a launch.
enum class Turn {
  // Nothing: the saved mask, still and corners stay.
  kKeeps,
  // It drops them by its own record of the rotation the last mask was made for
  // (`stitching.generated_field_mask_post_stitch_rotate_degrees`), and says nothing.
  kDropsByRecord,
  // It drops them because the saved output's own name is of another rotation, and says so.
  kDropsByName,
};

// What the start-up sees of a launch's turn.
struct Seen {
  Angle angle;
  Turn turn = Turn::kKeeps;
  // The record's angle, where the saved settings hold one.
  std::optional<double> record;
  // The rotation of the saved output, where the saved settings name one in a form that reads.
  std::optional<double> saved;
  // The saved output is of another rotation, and a rotation of the running game that is authorized keeps it:
  // the configurator leaves the output of a rotation in progress to the process that authorized it. Its
  // mask is that output's and not the launch's: a line that makes a mask then needs one, which the start-up
  // counts among the masks the launch makes (CalibrationLaunch.h, SeeCalibration), so that such a launch
  // is one that writes its game and is refused for the rotation in progress.
  bool kept_for_a_rotation_in_progress = false;

  bool Drops() const {
    return turn != Turn::kKeeps;
  }
};

// Reads it, by the configurator's rule, statement for statement. The record first: where the saved settings
// hold one, the launch's angle is compared with it, within the configurator's tolerance; where they hold
// none, a rotated launch finds the game stale, and an unrotated one does where the game's own setting is a
// rotation. Where the record keeps the saved output, the output's own name: one that reads, and is of
// neither the launch's configured angle nor the angle the stitcher is given for it, is dropped, unless a
// rotation of the running game is authorized and its process runs. Both comparisons of the name are exact.
//
// The readers are the stitching library's and the configurator's, as the configurator calls them: the
// launch's angle is AngleOf's; the record and the game's own rotation are read as its get_optional_double
// reads them (absent or null is none; anything else has to convert to a number); the saved output's
// rotation is hm::stitching::stitched_output_generation_rotation over the name's own Hugin generation,
// stepped over by its length, as its saved_mask_output_rotation reads it; a rotation in progress is an
// authorization whose process runs, read as SeeAuthorization reads the saved settings: the configurator's
// load settles what nobody holds before its rule asks, a pending generation with no authorization beside it
// among that, so such a game's output is dropped by its name. amd_turned_launch_test holds every row to
// the configurator's own function on the same game.
//
// An error where the launch's angle does not resolve, where the record or the game's own rotation is no
// number, or where the saved authorization does not read: the configurator ends such a launch.
absl::StatusOr<Seen> SeeTurn(const ProgramLaunch& launch);

// What a game's saved settings hold of a rotation that was authorized while the game played.
enum class Authorization {
  // Nothing: `rink` holds neither `stitched_output_pending_generation` nor
  // `stitched_output_pending_authorization_id`.
  kNone,
  // An authorization nobody holds: its process is gone, or it names none. The configurator settles it when
  // it loads the game (Configurator::load_private_config,
  // hm::stitching::reconcile_inactive_live_stitched_output_authorization): it puts the corners the
  // authorization retired back where it can, takes the authorization out and publishes the game's settings.
  kLeft,
  // An authorization whose process runs: a desktop that is turning the game now. The configurator leaves it
  // alone, and keeps a saved output of another rotation for it.
  kLive,
};

// What the start-up sees of it.
struct SeenAuthorization {
  Authorization state = Authorization::kNone;
  // The key the saved settings hold of it (`rink.stitched_output_pending_generation`: settings that name an
  // authorization without it do not read), for a refusal's words; empty for none.
  std::string key;
};

// Reads it as the configurator's settling reads the saved settings
// (hm::stitching::reconcile_inactive_live_stitched_output_locked). An error, in the library's words, where
// the settling would end the launch: a `rink` that is no map, a pending generation or authorization that
// is no text or is empty, an owner process that does not read.
absl::StatusOr<SeenAuthorization> SeeAuthorization(const ProgramLaunch& launch);

// Why a launch is not opened for an authorization whose process runs, as the words of a refusal; nothing
// for any other state. A desktop that is turning the game owns its stitched output until the turned
// output's mask is published or the authorization is taken back; a launch that would write the game
// (`writes`: it turns the saved output, makes the alignment again or makes a rink mask) is refused: "a
// rotation of the stitched output that is in progress: ..." with the game's name and the key the settings
// hold. A launch that writes nothing of the game is opened: the configurator leaves such an authorization
// alone.
std::optional<std::string> RotationInProgress(
    const ProgramLaunch& launch,
    const SeenAuthorization& authorization,
    bool writes);

// Why a launch that turns the saved output is not opened for a recording it replays, as the words of a
// refusal; nothing where it turns nothing or replays nothing. A recording's detections and tracks are of
// the stitched output the recording was made on: the application holds a replay's recording to the
// launch's output once it has opened it, behind the claim and behind the configurator's drop. "turning
// the stitched output before a recording's replay: ..." with the replay's mode. An error where the
// replay's selection does not read, in the reader's words.
absl::StatusOr<std::optional<std::string>> TurnBeforeAReplay(const ProgramLaunch& launch, const Seen& seen);

// Whether a Program launch draws or reads a scoreboard at corners of the stitched output, with no camera
// of the board's own: the launcher's own question for the selector
// (hm::program::ProgramScoreboardUnselected), asked of the launch with its corners taken out, as a turn
// leaves them. An error in that question's words.
absl::StatusOr<bool> BoardNeedsCorners(const ProgramLaunch& launch);

// Why a Program launch that turns the saved output is not opened for its scoreboard, as the words of a
// refusal; nothing where it turns nothing, or draws and reads no board at corners. The turn retires the
// corners with the output they were chosen on, and the launch's cropper then asks for them at its first
// picture: "selecting the scoreboard's corners behind a turn: ..." with the game's name. Asked of
// Program's line alone: the panorama's has no cropper. An error where the board's settings do not read.
absl::StatusOr<std::optional<std::string>> TurnRetiresCornersInUse(const ProgramLaunch& launch, const Seen& seen);

// The rotation a stitched output's name holds, as the configurator reads a saved one: the name's Hugin
// generation is stepped over by its length and handed to the library's reader
// (hm::stitching::stitched_output_generation_rotation) as the generation to expect. Nothing for a name
// that does not read.
std::optional<double> RotationOfOutput(const std::string& name);

// The shortest text that reads back as an angle, so that two angles that differ never print alike.
std::string Degrees(double angle);

} // namespace hm::application::amd::turned
