// What the AMD start-up reads of a launch's scoreboard before the game is claimed (ScoreboardLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 30d.
#include "src/apps/hstream-cli/amd_sides/ScoreboardLaunch.h"

#include "src/apps/hstream-cli/amd_sides/ScoreboardCameraLaunch.h"
#include "src/apps/hstream-cli/amd_sides/StitchPrecision.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <system_error>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"
#include "hstream/src/libs/scoreboard/Reading.h"

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

constexpr char kLayoutFrameVariable[] = "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR";
constexpr char kLaunchers[] = "a Program launch the AMD launcher refuses: ";
constexpr char kApplications[] = "a launch the application refuses once the game is claimed: ";

std::optional<std::string> Variable(const char* name) {
  const char* value = std::getenv(name);
  return value ? std::optional<std::string>(value) : std::nullopt;
}

// The selector's own test of the host a browser is told (ScoreboardSelector.cpp, valid_public_host).
bool ValidPublicHost(const std::string& host) {
  if (host.empty() || host.size() > 253 || host == "0.0.0.0" || host == "127.0.0.1" || host == "localhost" ||
      host.front() == '.' || host.back() == '.') {
    return false;
  }
  size_t label_length = 0;
  bool label_starts_with_hyphen = false;
  char previous = '\0';
  for (unsigned char character : host) {
    if (character == '.') {
      if (label_length == 0 || label_length > 63 || label_starts_with_hyphen || previous == '-')
        return false;
      label_length = 0;
      label_starts_with_hyphen = false;
    } else if (std::isalnum(character) || character == '-') {
      if (label_length == 0)
        label_starts_with_hyphen = character == '-';
      ++label_length;
    } else {
      return false;
    }
    previous = static_cast<char>(character);
  }
  return label_length > 0 && label_length <= 63 && !label_starts_with_hyphen && previous != '-';
}

// Corners as a document writes them, as their eight numbers: the cropper's own text ("x,y,x,y,x,y,x,y") and
// the canonical key's four [x, y] points. Nothing for what is neither.
using Corners = std::vector<double>;

std::optional<Corners> CornersAsText(const std::optional<YAML::Node>& node) {
  if (!node || !node->IsScalar())
    return std::nullopt;
  Corners corners;
  const std::string text = node->Scalar();
  for (size_t begin = 0; begin <= text.size();) {
    const size_t end = std::min(text.find(',', begin), text.size());
    const std::string number = text.substr(begin, end - begin);
    char* rest = nullptr;
    const double value = std::strtod(number.c_str(), &rest);
    if (rest == number.c_str() || *rest != '\0')
      return std::nullopt;
    corners.push_back(value);
    begin = end + 1;
  }
  return corners.size() == 8 ? std::optional<Corners>(corners) : std::nullopt;
}

std::optional<Corners> CornersAsPairs(const std::optional<YAML::Node>& node) {
  if (!node || !node->IsSequence() || node->size() != 4)
    return std::nullopt;
  Corners corners;
  for (const YAML::Node& point : *node) {
    if (!point.IsSequence() || point.size() != 2)
      return std::nullopt;
    for (const YAML::Node& number : point)
      corners.push_back(number.as<double>());
  }
  return corners;
}

// Corners a board is drawn at: not the four zeros, which switch it off.
bool NotAllNought(const std::optional<Corners>& corners) {
  return corners && !std::all_of(corners->begin(), corners->end(), [](double number) { return number == 0.0; });
}

// `game_holds_corners`: the game's own file holds corners as the cropper reads them there, once the line has
// done with them what it does (a new alignment retires them).
absl::StatusOr<ScoreboardUse> UseOf(const hm::config::ProgramConfiguration& configuration, bool game_holds_corners) {
  ScoreboardUse use;
  // The board's own camera supplies the picture and needs no corners (unit 31i). A switch that does not
  // read is the launcher's own readers' to refuse, below, as is what else they refuse of a camera's launch:
  // its crop, its size, a filter the AMD scoreboard does not have.
  use.camera = HasScoreboardCamera(configuration);
  try {
    const auto unselected = hm::program::ProgramScoreboardUnselected(configuration);
    if (!unselected.ok())
      return unselected.status();
    use.unselected = *unselected;
    const auto readings = hm::scoreboard::ResolveReadingSettings(configuration.values);
    if (!readings.ok())
      return readings.status();
    use.read = !readings->profile.empty();
    // Program's size, as the launcher resolves it by the layers that name it: the board's placement is
    // resolved against it. The placement is resolved for what the launcher refuses of it and nothing else.
    const auto size = hm::program::ResolveProgramOutputConfig(configuration);
    if (!size.ok())
      return size.status();
    const auto board = hm::program::ResolveProgramScoreboardConfig(
        configuration, size->width, size->height, hm::program::ScoreboardSizes::kSharedCropper, &*readings);
    if (!board.ok())
      return board.status();
    // What the cropper will find decides. The configurator hands it the launch's corners where they are four
    // points that are not all nought. For a null and for the four zeros, whichever layer they are of, it
    // hands none, and the cropper then reads the game's own file: four points there, the zeros among them,
    // and nobody is asked; none there, and the cropper asks.
    if (*board && (*board)->corners != hm::program::ScoreboardCorners::kSaved)
      use.unselected = !game_holds_corners;
    // A camera's cropper never asks for corners.
    if (use.camera)
      use.unselected = false;
    return use;
  } catch (const std::exception& error) {
    // What the loader makes of a document it cannot read a key of.
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
}

// The use of a line's launch: without its corners where the line retires them.
absl::StatusOr<ScoreboardUse> UseOn(const ProgramLaunch& launch, const ScoreboardLine& line) {
  return line.retires_corners ? ReadScoreboardUseWithoutCorners(launch) : ReadScoreboardUse(launch);
}

} // namespace

bool GameHoldsCorners(const ProgramLaunch& launch) {
  try {
    const auto polygon = get_node(launch.saved, "rink.scoreboard.perspective_polygon");
    return polygon && polygon->IsSequence() && polygon->size() == 4;
  } catch (const std::exception&) {
    return false;
  }
}

absl::StatusOr<ScoreboardUse> ReadScoreboardUse(const ProgramLaunch& launch) {
  return UseOf(launch.configuration, GameHoldsCorners(launch));
}

bool ResolvesRealCorners(const ProgramLaunch& launch) {
  try {
    const hm::config::ProgramConfiguration& configuration = launch.configuration;
    if (HasScoreboardCamera(configuration))
      return false;
    // The place the launch's layers give the corners from, by the selection of the launcher's resolver
    // (hm::program::ResolveProgramScoreboardConfig): the canonical key, then the cropper's own, typed or in
    // one of its two groups, under either spelling; the highest layer's, and within one layer the last of
    // this order. That resolver is not asked: it answers nothing of a board that is neither drawn nor read
    // unless asked as for the layout's capture, and it then refuses corners of a game that names no saved
    // output, and a filter, a scale or a position it does not take, behind its reading of the corners. A
    // refusal taken for no corners would open the launch these corners are asked for.
    std::optional<YAML::Node> selected;
    int rank = -1;
    const auto offer = [&](const std::string& path) {
      const auto value = get_node(configuration.values, path);
      const auto found = configuration.ranks.find(path);
      const int its = found == configuration.ranks.end() ? 0 : found->second;
      if (value && its >= rank) {
        // A handle of its own each time: an assignment to a handle that is held would give the launch's own
        // document, at the place held, the content of the place offered.
        selected.emplace(*value);
        rank = its;
      }
    };
    offer("rink.scoreboard.perspective_polygon");
    for (const char* group : {"", "properties.", "private-properties."})
      for (const char* name : {"scoreboard_perspective_polygon", "scoreboard-perspective-polygon"})
        offer(std::string("pipeline.hmplaycropper.") + group + name);
    if (!selected || selected->IsNull())
      return false;
    return NotAllNought(selected->IsScalar() ? CornersAsText(selected) : CornersAsPairs(selected));
  } catch (const std::exception&) {
    return false;
  }
}

bool ReadsWithALayout(const ProgramLaunch& launch) {
  try {
    const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values);
    return readings.ok() && !readings->profile.empty();
  } catch (const std::exception&) {
    return false;
  }
}

std::optional<std::string> CornersTheLaunchNames(const ProgramLaunch& launch) {
  // The rank of the launch's own layer, which its options and its overlay share (hm::config::LeafRanks).
  constexpr int kLaunchRank = 3;
  const auto of_the_line = [&](const char* path) {
    const auto found = launch.configuration.ranks.find(path);
    return found != launch.configuration.ranks.end() && found->second >= kLaunchRank;
  };
  try {
    static constexpr char kCroppers[] = "pipeline.hmplaycropper.scoreboard-perspective-polygon";
    static constexpr char kCanonical[] = "rink.scoreboard.perspective_polygon";
    // The cropper's own key of the launch's rank stands, whatever it holds, over a canonical key of any rank.
    if (of_the_line(kCroppers)) {
      if (NotAllNought(CornersAsText(get_node(launch.configuration.values, kCroppers))))
        return std::string(kCroppers);
      return std::nullopt;
    }
    if (of_the_line(kCanonical) && NotAllNought(CornersAsPairs(get_node(launch.configuration.values, kCanonical))))
      return std::string(kCanonical);
  } catch (const std::exception&) {
    // Corners that do not read are the launcher's resolvers' to refuse.
  }
  return std::nullopt;
}

std::string DrawnAtCornersOfTheOutputLeft(
    const std::string& leaves,
    const std::string& key,
    const std::string& retiring,
    const std::string& game,
    const std::string& why) {
  return "drawing a scoreboard at corners of the output " + leaves +
      " leaves: the launch's options or overlay name them (" + key + "); " + retiring + " retires the corners of " +
      game + "'s own file" + (why.empty() ? std::string() : " (" + why + ")") +
      " and leaves the line's, and nothing holds those to the stitched output the launch makes";
}

std::optional<std::string> CameraSettingsNotRead(const ProgramLaunch& launch, bool editor) {
  const std::string what =
      "a launch whose scoreboard camera's settings the application cannot read once the game is claimed: ";
  // The configurator's own reads, in its order (Configurator::apply_scoreboard_perspective).
  try {
    const auto camera = get_node(launch.Restored().values, "rink.scoreboard.camera");
    if (!camera || !camera->IsMap() || !(*camera)["enabled"].IsScalar())
      return kApplications + std::string("Effective baseline is missing rink.scoreboard.camera.enabled");
    if (editor) {
      try {
        (void)(*camera)["preview_max_dimension"].as<int>();
      } catch (const std::exception& failure) {
        return what + "rink.scoreboard.camera.preview_max_dimension is no whole number (" + failure.what() + ")";
      }
    }
    try {
      (void)(*camera)["enabled"].as<bool>();
    } catch (const std::exception& failure) {
      return what + "rink.scoreboard.camera.enabled is no boolean (" + failure.what() + ")";
    }
  } catch (const std::exception& failure) {
    return what + failure.what();
  }
  return std::nullopt;
}

hm::config::ProgramConfiguration WithoutCorners(const ProgramLaunch& launch) {
  // A copy of the document of its own: an assignment to the copied handle would give the launch's own
  // document the copy's content, and what is taken out below would be gone from the launch.
  hm::config::ProgramConfiguration bare = launch.configuration;
  bare.values.reset(YAML::Clone(launch.configuration.values));
  // In a resolved document neither section is left empty by this, so neither is taken away.
  hm::remove_yaml_key_path(bare.values, {"rink", "scoreboard", "perspective_polygon"});
  hm::remove_yaml_key_path(bare.values, {"pipeline", "hmplaycropper", "scoreboard-perspective-polygon"});
  return bare;
}

absl::StatusOr<ScoreboardUse> ReadScoreboardUseWithoutCorners(const ProgramLaunch& launch) {
  try {
    // The corners are retired in the game's own file too.
    return UseOf(WithoutCorners(launch), false);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
}

SelectorEnvironment ReadSelectorEnvironment() {
  SelectorEnvironment environment;
  environment.prompts_disabled = Variable("HM_NO_SCOREBOARD") == std::string("1");
  environment.detached = Variable("HSTREAM_PROGRAM_BATCH") == std::string("1");
  environment.bind_host = Variable("HM_SCOREBOARD_BIND_HOST");
  environment.allow_remote = Variable("HM_SCOREBOARD_ALLOW_REMOTE");
  environment.public_host = Variable("HM_SCOREBOARD_PUBLIC_HOST");
  return environment;
}

FirstPictureAnswer AtTheFirstPicture(bool read, const SelectorEnvironment& environment) {
  // The cropper, where it would ask (PlayCropperPriv::EnsureScoreboardPerspectiveConfigured): a run that
  // reads its board needs corners, and has nobody to ask for them.
  if (read && (environment.detached || environment.prompts_disabled))
    return {
        FirstPicture::kEnds,
        "Scoreboard readings require saved scoreboard corners. Select the board before running with prompts "
        "disabled."};
  if (environment.detached)
    return {FirstPicture::kAsksNobody, {}};
  // The selector (ScoreboardSelector::Run), asked by the cropper and not by a request.
  if (environment.prompts_disabled)
    return {FirstPicture::kSavesTheZeros, {}};
  std::string bind_host = "127.0.0.1";
  if (environment.bind_host && !environment.bind_host->empty())
    bind_host = *environment.bind_host;
  if (bind_host != "127.0.0.1" && bind_host != "0.0.0.0")
    return {FirstPicture::kEnds, "HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0"};
  if (bind_host != "127.0.0.1") {
    if (!environment.allow_remote || *environment.allow_remote != "1")
      return {FirstPicture::kEnds, "Non-loopback scoreboard binding requires HM_SCOREBOARD_ALLOW_REMOTE=1"};
  }
  if (bind_host == "0.0.0.0") {
    if (!environment.public_host || !ValidPublicHost(*environment.public_host))
      return {
          FirstPicture::kEnds,
          "Remote scoreboard binding requires a valid, non-loopback HM_SCOREBOARD_PUBLIC_HOST hostname or IPv4 "
          "address"};
  }
  return {FirstPicture::kAsks, {}};
}

std::optional<std::string> FirstPictureEndsTheLaunch(
    const ScoreboardUse& use,
    const SelectorEnvironment& environment,
    const std::string& game) {
  // A board from its own camera needs no corners, and a launch whose board has them asks for none.
  if (use.camera || !use.unselected)
    return std::nullopt;
  const FirstPictureAnswer answer = AtTheFirstPicture(use.read, environment);
  if (answer.does != FirstPicture::kEnds)
    return std::nullopt;
  return "a launch that would end at its first picture: the launch draws or reads a scoreboard, " + game +
      " has no corners for it, and the scoreboard's selection would end there (" + answer.sentence + ")";
}

std::optional<std::string> ReadLayoutFrameVariable() {
  return Variable(kLayoutFrameVariable);
}

std::optional<std::string> LayoutFrameNotKept(
    const std::optional<std::string>& variable,
    bool kept_archived_or_managed,
    bool kept_turned_under_a_preview,
    bool kept_alignment_over_corners) {
  if (!variable)
    return std::nullopt;
  const std::string what =
      std::string("the picture a paused run keeps for the scoreboard's layout (") + kLayoutFrameVariable + ")";
  // The application takes the variable for a request where its value begins with `/`, and for none
  // otherwise; here any value that is no absolute path of a directory is refused.
  std::error_code error;
  if (variable->empty() || variable->front() != '/' || !fs::is_directory(*variable, error))
    return what + ": its value is no absolute path of a directory";
  if (kept_archived_or_managed)
    return what +
        " on a launch that calibrates in a graph the application keeps, with an archive on it or in a "
        "managed run: no launch has paused such a graph";
  if (kept_turned_under_a_preview)
    return what +
        " on a launch that turns the saved output in a graph the application keeps, under a preview: no "
        "launch has paused such a graph";
  if (kept_alignment_over_corners)
    return what +
        " on a launch that makes its alignment in a graph the application keeps, under a preview, where the "
        "launch's settings hold four real corners of its scoreboard: the cropper and the stitcher of that "
        "graph may be handed corners of the output the launch replaces; which new alignments retire them "
        "first is not asked here, and no launch has played one";
  return std::nullopt;
}

std::optional<std::string> TimelineDirectoryNotResolved(const ProgramLaunch& launch, bool editor) {
  const std::string what = "a launch whose scoreboard timeline's directory does not resolve: ";
  try {
    const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values);
    if (!readings.ok())
      return std::nullopt;
    const std::string game_id = launch.game.filename().string();
    if (!((!readings->profile.empty() || editor) && readings->record_timeline && !game_id.empty()))
      return std::nullopt;
    // The timeline is written where the run's telemetry goes: the managed run's directory, or the game's
    // working output.
    const auto root = hm::user_config::output_root(launch.configuration.values);
    if (!root.ok())
      return what + std::string(root.status().message());
    // The confinement makes the game's state directory where the work lies inside the game: asked only of
    // a game that has one.
    std::error_code error;
    if (!fs::is_directory(hm::game_storage::StateDirectory(launch.game), error))
      return std::nullopt;
    const auto managed_work = hm::publication::EnvironmentWorkingDirectory();
    const auto confined = hm::game_storage::ConfineWorkDirectory(
        launch.game, managed_work.empty() ? (*root / game_id).string() : managed_work.string());
    if (!confined.ok())
      return what + std::string(confined.status().message());
  } catch (const std::exception& failure) {
    return what + failure.what();
  }
  return std::nullopt;
}

namespace {

// What every refusal over the corners of the output a new alignment replaces ends with: what to do instead.
constexpr char kMadeInPassesOrWithoutCorners[] =
    "; make the alignment with a rink mask of a selected time, which is made in passes, or from settings that "
    "hold no corners";

// THE CORNERS OF THE OUTPUT A NEW ALIGNMENT REPLACES, read behind it where the board is neither drawn nor
// read, or on the panorama's line: a new alignment that is made in the graph the launch asks for, ahead of
// which the configurator does not take the saved output out of its document, over four real corners of the
// launch's settings. The configurator writes those corners into the cropper's section of every graph it
// configures from that document, whatever the board's use, and a graph made again is built from the same
// document. Two readers take them from there beside the board itself, and each is refused by name, in the
// words the same two have behind a view framed again in the launch's own graph (CalibrationLaunch.cpp,
// CornersOfTheViewReplaced) but for what is made:
//   - THE CROPPER'S LAYOUT PICTURE, on Program's line, where the scoreboard layout's variable is a request
//     (its value begins with `/`; the desktop sets it for every launch): the cropper keeps the picture
//     inside the corners it holds for the layout's editor (PlayCropperPriv, ObserveLayoutPanorama), so a
//     pause of the process would keep the region the old corners enclose on the new output, and a layout
//     saved at that pause would be read there. The application without this refusal keeps that picture:
//     a launch has shown it behind a new alignment with the graph made again (the plan's section for unit
//     30d), as one has behind a view framed again in a graph the application keeps (unit 30m's second part).
//   - THE STITCHER'S UNTONED CORNERS, on either line, where a reading layout is in use and the stitch is in
//     high bit depth: the configurator gives the stitcher those corners to leave untoned for the reader
//     (Configurator::configure_source_bit_depth; Configurator::stitcher_leaves_scoreboard_untoned is a
//     reading layout in use and the flag the variable also sets), and the stitcher keeps the region for the
//     rotation the corners were given under, not for the output they were chosen on. By reading: no launch
//     has shown the region. An eight-bit stitch tones in the cropper, behind the reader, and goes on; a
//     depth that is not known before the claim is asked as ten bits is, and the cameras' headers are read
//     for it here and nowhere earlier, by a launch that has come this far.
// On Program's line a board that is drawn or read is refused ahead of both, in the sentence of a board in
// use: the second is reached on the panorama's line, which has no cropper and reads with a layout all the
// same. Without the variable and without a layout nothing reads the corners of a board that is off. The
// order is the view's: there the board in use is answered in the calibration's question, and the two other
// readers behind it; here all three are the scoreboard's question's, in that order. The corners are read by
// the one reader both have (ResolvesRealCorners), and a layout in use by ReadsWithALayout.
//
// EACH SENTENCE SAYS OF ITS LAUNCH WHAT IS SO OF IT. A launch has shown the hand-over for one form of such an
// alignment (ScoreboardLine::shown_to_keep_the_saved_output: a calibration saved as complete under an owner,
// none of its six mapping files left, at the game's own reference and the saved maps' own canvas width, on a
// launch that does not turn the saved output): of it the sentences say that the cropper is handed the
// corners, and the stitcher given them. Of every other form they say that it may be, and that no launch has
// played one. For some of those the configurator's code takes the saved output out first, and the page would
// come: a line's other reference, for which it publishes the calibration as pending under a new owner and
// cleans; a calibration pending under its owner that also lacks its mapping files; maps of another canvas
// width while a mapping file is left; and a new alignment on a launch that also turns, by its rotation rule.
// And the stitcher's sentence says "where the stitch is of ten bits" of a depth the start-up has not read
// before the claim.
std::optional<std::string> CornersOfTheOutputReplaced(const ProgramLaunch& launch, const ScoreboardLine& line) {
  if (!line.solves_in_its_own_graph || line.retires_the_saved_output_first || !ResolvesRealCorners(launch))
    return std::nullopt;
  const bool shown = line.shown_to_keep_the_saved_output;
  const std::string made = launch.game.filename().string() +
      "'s alignment would be made in the graph the launch asks for (" + line.why + "), and the ";
  if (!line.calibration_only && hm::scoreboard::PausedLayoutFrame::Requested())
    return "the picture a paused run keeps for the scoreboard's layout behind a new alignment made in the "
           "launch's own graph: " +
        made +
        (shown ? "cropper of that graph is handed, at the launch, the corners the launch's settings hold for the "
                 "output it replaces: a pause would keep the picture inside them, of the output the launch makes"
               : "cropper of that graph may be handed, at the launch, the corners the launch's settings hold for "
                 "the output it replaces, and a pause would then keep the picture inside them, of the output the "
                 "launch makes: no launch has played such an alignment over four real corners") +
        kMadeInPassesOrWithoutCorners;
  // The depth is asked last: under `auto` it reads the cameras' headers.
  if (!ReadsWithALayout(launch))
    return std::nullopt;
  const auto precision = PrecisionOfTheLaunch(launch);
  if (precision.ok() && precision->ten_bits && !*precision->ten_bits)
    return std::nullopt;
  // A depth that is read is ten bits here; one that is not is said as the condition it is.
  const bool ten_bits = precision.ok() && precision->ten_bits;
  const std::string given = std::string(shown ? "is given" : "may be given") + ", at the launch" +
      (ten_bits ? "" : " and where the stitch is of ten bits") +
      ", the corners the launch's settings hold for the output it replaces, to leave untoned for the reader of its "
      "scoreboard";
  return "leaving the corners of the output a launch replaces untoned on the output it makes: " + made +
      "stitcher of that graph " + given +
      (shown ? ": their region of the new output would stay untoned"
             : ", and their region of the new output would then stay untoned: no launch has played such an "
               "alignment over four real corners") +
      kMadeInPassesOrWithoutCorners;
}

} // namespace

std::optional<std::string> ScoreboardLaunchNotOpened(const ProgramLaunch& launch, const ScoreboardLine& line) {
  // What the configurator reads of the camera's settings on every line, whatever the board's use.
  if (const auto unread = CameraSettingsNotRead(launch, hm::scoreboard::PausedLayoutFrame::Requested()))
    return *unread;
  if (!line.calibration_only) {
    const auto use = UseOn(launch, line);
    if (!use.ok())
      return kLaunchers + std::string(use.status().message());
    // The board's own camera (ScoreboardCameraLaunch.h, unit 31i): what would end its launch behind the
    // claim, and what no launch has played. The camera's line is filled by name: three of its four members
    // are truth values, and a value given by position can land in another member unseen.
    if (use->camera) {
      CameraLine camera;
      camera.calibrates = line.calibrates;
      camera.outputs = line.outputs;
      camera.start_ns = line.start_ns;
      camera.reframes = line.reframes;
      camera.editor = hm::scoreboard::PausedLayoutFrame::Requested();
      if (const auto refused = ScoreboardCameraNotOpened(launch, camera))
        return *refused;
    }
    const SelectorEnvironment environment = ReadSelectorEnvironment();
    const std::string game = launch.game.filename().string();
    // Corners the launch's own layer names, on a launch that makes its alignment or turns the saved output:
    // the game's own are retired with the output they were chosen on, and the line's are of no output the
    // launch makes. Behind a calibration's passes the configurator hands the cropper the line's in the graph
    // that plays: nobody would be asked, and the board would be drawn at them. Where the graph the line asks
    // for calibrates the application draws at them too, or takes them out of its document and asks, by what
    // its configurator retires there (CornersTheLaunchNames). Refused alike, ahead of the calibration's
    // closed table, which opens neither key and would refuse the same launch by the key's name alone. The
    // AMD launcher plays such a launch and draws the board at the line's corners.
    if (line.retires_corners && use->unselected)
      if (const auto key = CornersTheLaunchNames(launch))
        return line.turns ? DrawnAtCornersOfTheOutputLeft("a turn", *key, "the turn", game)
                          : DrawnAtCornersOfTheOutputLeft("a new alignment", *key, "the new alignment", game);
    // A NEW ALIGNMENT MADE IN THE GRAPH THE LAUNCH ASKS FOR (a rink mask of the first frame: no pass of its
    // own), ahead of which the configurator does not take the saved output out of its document. The
    // configurator hands the cropper the corners of that document
    // (Configurator::apply_scoreboard_perspective), and a graph made again is built from the same document.
    // Where a forced line's clean, the cleanup of a calibration pending under its owner or the canvas check
    // with a mapping file left has taken the saved output out first, the cropper is handed none and asks,
    // which a launch of each has shown. Where none has, four real points there, the game's own or a lower
    // layer's, are of the output the launch replaces: the cropper asks nobody and draws or reads the board
    // at them, and where they lie outside the new output the launch ends at its first picture, its
    // alignment committed (a launch of each has shown it, of a game whose six mapping files were gone: no
    // page). Refused by name. The launcher removes what depends on the alignment first, solves, and asks.
    if (line.solves_in_its_own_graph && !line.retires_the_saved_output_first && use->unselected &&
        ResolvesRealCorners(launch))
      return "selecting the scoreboard's corners behind a new alignment made in the launch's own graph: " + game +
          "'s alignment would be made in the graph the launch asks for (" + line.why +
          "), and the cropper of that graph " +
          (line.shown_to_keep_the_saved_output
               ? "is handed, at the launch, the corners the launch's settings hold for the output it replaces: it "
                 "would ask nobody, and draw or read the scoreboard at them"
               : "may be handed, at the launch, the corners the launch's settings hold for the output it replaces, "
                 "and would then ask nobody and draw or read the scoreboard at them: no launch has played such an "
                 "alignment over four real corners") +
          kMadeInPassesOrWithoutCorners;
    // What else reads those corners behind such an alignment, with the board neither drawn nor read: the
    // cropper's picture for the layout's editor, and the stitcher's untoned region.
    if (const auto read = CornersOfTheOutputReplaced(launch, line))
      return *read;
    if (const auto ends = FirstPictureEndsTheLaunch(*use, environment, game))
      return *ends;
    // What the first picture behind a calibration does for a board without corners; nothing where the launch
    // calibrates nothing or its board has corners.
    std::optional<FirstPicture> behind;
    if (line.calibrates && use->unselected)
      behind = AtTheFirstPicture(use->read, environment).does;
    // What such a launch makes before that first picture, in the two sentences below that name it: a turn
    // of the saved output makes the turned output's rink mask, and nothing else of a calibration.
    const std::string made = line.turns ? "a turn of the saved output" : "a calibration";
    const std::string once = line.turns ? "once the turned output's rink mask is made" : "once the game is calibrated";
    // An exported job whose board has no corners behind a calibration, with nobody to ask: run detached it
    // would ask nobody and save nothing, and with prompts disabled its selector would save the four zeros. A
    // job of a game that plays has played both (unit 31j). Behind the mask's passes or a turn no launch with
    // the job's flag has come to a first picture without corners: refused by the job's name. With both
    // variables set the run is detached, as the cropper decides it, and the sentence names that variable.
    if (line.job && (behind == FirstPicture::kAsksNobody || behind == FirstPicture::kSavesTheZeros))
      return "an encode job whose scoreboard has no corners behind " + made +
          ", with nobody to ask (--encode-job with " +
          (behind == FirstPicture::kAsksNobody ? "HSTREAM_PROGRAM_BATCH=1" : "HM_NO_SCOREBOARD=1") +
          "): the launch draws or reads a scoreboard, and Program of " + game +
          " would come to its first picture without corners " + once + "; no launch has played a job there";
    if (behind == FirstPicture::kAsks) {
      // The selector's page behind a calibration that is made in a graph the application keeps, under an
      // archive or a preview (unit 30m): the page would open at that graph's first picture, with the launch's
      // outputs on the graph that calibrated. No launch of the one application has played one: unit 30m's
      // launches of a kept graph under outputs draw and read no board, and the page on a kept graph was
      // played into the sink that discards alone. Asked ahead of the managed run's question below; unit
      // 30b's question of a kept graph answered these launches until unit 30m took it out.
      if (line.kept_under_outputs)
        return "selecting the scoreboard's corners behind a calibration made in a graph the application keeps, "
               "with an archive or a preview on the launch: the launch draws or reads a scoreboard, and Program of " +
            game +
            " would ask for its corners at the first picture of the graph that calibrated, with the launch's "
            "outputs on it";
      // The selector's page behind a calibration in a managed run. Under a manifest the page is played under
      // a preview, alone or beside the Program archive and with a channel shown or none, behind a calibration
      // made in passes: the window's first Play of a new game and its Play behind a saved view edit (unit
      // 30n), and, beside the Program archive, behind a turn of the saved output (unit 30c), whose rink mask
      // is made in passes too: the desktop's Play with an export on behind a Rotation control that was moved
      // (the scoreboard's case turn_page_managed). No launch of the one application has played it under a
      // manifest anywhere else: into archives alone, into the sink that discards alone, or behind a
      // calibration made in the graph the launch asks for, a turn whose mask is of the first frame among
      // them. Behind a calibration, a turn among them, the page is played on every set of sinks a launch that
      // is no managed run may have: into the sink that discards, under a preview, beside an archive and into
      // archives alone. The sentence says which of the two it refuses: a launch with no preview, or one that
      // calibrates in the graph it asks for.
      if (line.managed && !(line.preview && line.in_passes))
        return "selecting the scoreboard's corners behind " + made +
            " in a managed run: the launch draws or reads a scoreboard, and Program of " + game +
            " would ask for its corners at its first picture " + once +
            (line.preview
                 ? "; the launch calibrates in the graph it asks for, and no launch of the one application has "
                   "played that page under a manifest behind such a calibration"
                 : "; the launch has no preview, and no launch of the one application has played that page under a "
                   "manifest without one");
    }
  } else if (const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values);
             !readings.ok()) {
    // A stitched playback reads no board, and the configurator resolves the reading settings of every line.
    return kApplications + std::string(readings.status().message());
  } else if (const auto read = CornersOfTheOutputReplaced(launch, line)) {
    // It has no cropper, and its stitcher is given the launch's corners all the same where a reading layout
    // is in use: the corners of the output a new alignment made in its own graph replaces.
    return *read;
  }
  // A turn in a kept graph under an output is the line's two members together: the start-up fills each for
  // its own question, the page's. A new alignment in a kept graph under a preview alone is three of them, and
  // its corners are read where the variable is set.
  const std::optional<std::string> variable = ReadLayoutFrameVariable();
  const bool kept_under_a_preview = line.kept_under_outputs && !line.kept_archived_or_managed;
  if (const auto frame = LayoutFrameNotKept(
          variable,
          line.kept_archived_or_managed,
          line.kept_under_outputs && line.turns,
          variable && kept_under_a_preview && line.solves && ResolvesRealCorners(launch)))
    return *frame;
  return TimelineDirectoryNotResolved(launch, hm::scoreboard::PausedLayoutFrame::Requested());
}

bool AsksAtTheFirstPicture(const ProgramLaunch& launch, const ScoreboardLine& line) {
  if (line.calibration_only)
    return false;
  const auto use = UseOn(launch, line);
  return use.ok() && !use->camera && use->unselected &&
      AtTheFirstPicture(use->read, ReadSelectorEnvironment()).does == FirstPicture::kAsks;
}

} // namespace hm::application::amd
